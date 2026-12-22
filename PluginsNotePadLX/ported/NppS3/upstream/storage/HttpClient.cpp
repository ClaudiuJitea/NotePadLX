// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: the blocking request of upstream's WinHTTP client, on QNetworkAccessManager: each Execute runs a local event
//       loop on the calling (worker) thread. Same behaviour: no redirects, the system proxy (http_proxy etc.), a
//       60 s inactivity timeout, request bodies from memory or a file range with upload progress, 2xx bodies
//       streamed to the sink file with download progress, other bodies in memory (64 MiB cap), lower-cased response
//       headers, cancel checked while waiting. "Accept-Encoding: identity" keeps Qt from decoding bodies.

#include "HttpClient.h"

#include "../util/StringUtil.h"

#include <QEventLoop>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cerrno>
#include <memory>

namespace npps3 {
namespace {

constexpr uint64_t kMaxMemoryBody = 64ull * 1024 * 1024; // sanity cap for in-memory bodies

class SystemProxyFactory : public QNetworkProxyFactory
{
public:
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& query) override
    {
        return systemProxyForQuery(query);
    }
};

struct Session
{
    QNetworkAccessManager* nam = nullptr;
    QThread* thread = nullptr;
};

StorageError NetworkError(const char* stage, QNetworkReply::NetworkError err, const QString& text)
{
    StorageError e;
    e.kind = ErrorKind::Network;
    e.win32 = static_cast<unsigned long>(err);
    e.message = std::string("Network error during ") + stage + " (" + text.toStdString() + ")";
    switch (err)
    {
    case QNetworkReply::TimeoutError:
    case QNetworkReply::OperationCanceledError: // the transfer timeout aborts the reply
        e.detail = ErrorDetail::Timeout;
        e.message = std::string("Timeout during ") + stage;
        break;
    case QNetworkReply::HostNotFoundError:
        e.detail = ErrorDetail::DnsFailed;
        e.message = "DNS name could not be resolved";
        break;
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::ProxyConnectionRefusedError:
    case QNetworkReply::ProxyNotFoundError:
        e.detail = ErrorDetail::ConnectFailed;
        e.message = "Connection could not be established";
        break;
    case QNetworkReply::SslHandshakeFailedError:
        e.detail = ErrorDetail::TlsFailed;
        e.message = "TLS certificate/security failure";
        break;
    default:
        break;
    }
    return e;
}

StorageError CancelledError()
{
    StorageError e;
    e.kind = ErrorKind::Cancelled;
    e.message = "Cancelled";
    return e;
}

StorageError LocalError(ErrorDetail detail, const char* message)
{
    StorageError e;
    e.kind = ErrorKind::LocalIo;
    e.win32 = static_cast<unsigned long>(errno);
    e.detail = detail;
    e.message = message;
    return e;
}

bool IsCancelled(const HttpRequest& req)
{
    return req.cancel && req.cancel->load(std::memory_order_relaxed);
}

// a byte range of a file as a sequential device
class RangeDevice : public QIODevice
{
public:
    RangeDevice(const QString& path, qint64 offset, qint64 length) : m_file(path), m_offset(offset), m_length(length) {}

    bool openRange()
    {
        if (!m_file.open(QIODevice::ReadOnly) || !m_file.seek(m_offset))
            return false;
        return open(QIODevice::ReadOnly);
    }
    bool isSequential() const override { return false; }
    qint64 size() const override { return m_length; }
    bool seek(qint64 pos) override
    {
        if (pos < 0 || pos > m_length || !m_file.seek(m_offset + pos))
            return false;
        return QIODevice::seek(pos);
    }
    bool readFailed() const { return m_failed; }

protected:
    qint64 readData(char* data, qint64 maxSize) override
    {
        const qint64 left = m_length - pos();
        if (left <= 0)
            return 0;
        const qint64 got = m_file.read(data, std::min(maxSize, left));
        if (got < 0)
            m_failed = true;
        return got;
    }
    qint64 writeData(const char*, qint64) override { return -1; }

private:
    QFile m_file;
    qint64 m_offset;
    qint64 m_length;
    bool m_failed = false;
};

} // namespace

HttpClient::HttpClient() = default;

HttpClient::~HttpClient()
{
    auto* session = static_cast<Session*>(m_session);
    if (!session)
        return;
    if (session->thread == QThread::currentThread())
        delete session->nam;
    else
        session->nam->deleteLater();
    delete session;
}

VoidResult HttpClient::Execute(const HttpRequest& req, HttpResponse& resp)
{
    resp = HttpResponse{};
    if (IsCancelled(req))
        return VoidResult::Failure(CancelledError());

    auto* session = static_cast<Session*>(m_session);
    if (!session || session->thread != QThread::currentThread())
    {
        if (session)
        {
            session->nam->deleteLater();
            delete session;
        }
        session = new Session;
        session->nam = new QNetworkAccessManager;
        session->nam->setProxyFactory(new SystemProxyFactory);
        session->nam->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
        session->thread = QThread::currentThread();
        m_session = session;
    }

    QString url = QString::fromLatin1(req.https ? "https://" : "http://") + QString::fromStdWString(req.host);
    if (req.port != (req.https ? 443 : 80))
        url += QLatin1Char(':') + QString::number(req.port);
    url += QString::fromStdWString(req.pathAndQuery);
    QNetworkRequest request(QUrl::fromEncoded(url.toUtf8(), QUrl::StrictMode));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setTransferTimeout(60000);
    request.setRawHeader("User-Agent", "NppS3/1.0");
    request.setRawHeader("Accept-Encoding", "identity");
    for (const auto& [name, value] : req.headers)
    {
        const QByteArray n = QString::fromStdWString(name).toUtf8();
        if (n.compare("host", Qt::CaseInsensitive) == 0)
            continue; // from the URL, as WinHTTP does
        request.setRawHeader(n, QString::fromStdWString(value).toUtf8());
    }

    // the body
    std::unique_ptr<RangeDevice> fileBody;
    QByteArray memBody;
    uint64_t bodyLen = 0;
    if (!req.bodyFile.empty())
    {
        QFile probe(QString::fromStdWString(req.bodyFile));
        if (!probe.exists() || !probe.open(QIODevice::ReadOnly))
            return VoidResult::Failure(LocalError(ErrorDetail::LocalOpenFailed, "Cannot open local file for upload"));
        const uint64_t fileSize = static_cast<uint64_t>(probe.size());
        probe.close();
        if (req.bodyFileOffset > fileSize)
        {
            StorageError e;
            e.kind = ErrorKind::LocalIo;
            e.detail = ErrorDetail::LocalRangeMissing;
            e.message = "Local file is shorter than the requested upload range";
            return VoidResult::Failure(e);
        }
        const uint64_t available = fileSize - req.bodyFileOffset;
        bodyLen = req.bodyFileLength == 0 ? available : std::min<uint64_t>(req.bodyFileLength, available);
        fileBody = std::make_unique<RangeDevice>(QString::fromStdWString(req.bodyFile), static_cast<qint64>(req.bodyFileOffset),
                                                 static_cast<qint64>(bodyLen));
        if (!fileBody->openRange())
            return VoidResult::Failure(LocalError(ErrorDetail::LocalRangeMissing, "Cannot seek to the requested upload range"));
    }
    else if (req.bodyMem)
    {
        memBody = QByteArray::fromRawData(req.bodyMem->data(), static_cast<qsizetype>(req.bodyMem->size()));
        bodyLen = req.bodyMem->size();
    }
    if (bodyLen > 0xFFFFFFFFull)
    {
        StorageError e;
        e.kind = ErrorKind::Internal;
        e.detail = ErrorDetail::RequestTooLarge;
        e.message = "Request body exceeds the 4 GiB limit of a single HTTP request";
        return VoidResult::Failure(e);
    }
    const bool hasBody = fileBody || req.bodyMem || req.method == "PUT" || req.method == "POST";
    if (hasBody)
        request.setHeader(QNetworkRequest::ContentLengthHeader, QVariant::fromValue<qulonglong>(bodyLen));

    const QByteArray verb = QByteArray::fromStdString(req.method);
    QNetworkReply* reply = nullptr;
    if (fileBody)
        reply = session->nam->sendCustomRequest(request, verb, fileBody.get());
    else if (hasBody)
        reply = session->nam->sendCustomRequest(request, verb, memBody);
    else if (verb == "HEAD")
        reply = session->nam->head(request); // a custom HEAD would wait for a body of Content-Length bytes
    else if (verb == "GET")
        reply = session->nam->get(request);
    else if (verb == "DELETE")
        reply = session->nam->deleteResource(request);
    else
        reply = session->nam->sendCustomRequest(request, verb);
    std::unique_ptr<QNetworkReply> replyGuard(reply);

    QEventLoop loop;
    bool cancelled = false;
    bool sinkFailed = false;
    bool tooLarge = false;
    bool sinkOpened = false;
    QFile sink;
    uint64_t total = 0;

    auto status = [reply] { return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); };
    auto toFile = [&] { return !req.sinkFile.empty() && status() >= 200 && status() < 300; };

    QObject::connect(reply, &QNetworkReply::uploadProgress, &loop, [&](qint64 sent, qint64) {
        if (bodyLen > 0 && req.progress && !req.progress(static_cast<uint64_t>(sent), bodyLen))
        {
            cancelled = true;
            reply->abort();
        }
    });
    QObject::connect(reply, &QNetworkReply::metaDataChanged, &loop, [&] {
        total = reply->header(QNetworkRequest::ContentLengthHeader).toULongLong();
    });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        resp.bodyBytes += static_cast<uint64_t>(chunk.size());
        if (toFile())
        {
            if (!sinkOpened)
            {
                sinkOpened = true;
                sink.setFileName(QString::fromStdWString(req.sinkFile));
                if (!sink.open(QIODevice::WriteOnly | QIODevice::Truncate))
                {
                    sinkFailed = true;
                    reply->abort();
                    return;
                }
            }
            if (sink.write(chunk) != chunk.size())
            {
                sinkFailed = true;
                reply->abort();
                return;
            }
            if (req.progress && !req.progress(resp.bodyBytes, total))
            {
                cancelled = true;
                reply->abort();
            }
        }
        else
        {
            if (resp.bodyBytes > kMaxMemoryBody)
            {
                tooLarge = true;
                reply->abort();
                return;
            }
            resp.body.append(chunk.constData(), static_cast<size_t>(chunk.size()));
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer cancelPoll;
    QObject::connect(&cancelPoll, &QTimer::timeout, &loop, [&] {
        if (IsCancelled(req))
        {
            cancelled = true;
            reply->abort();
        }
    });
    cancelPoll.start(50);
    if (!reply->isFinished())
        loop.exec();
    cancelPoll.stop();

    if (cancelled || IsCancelled(req))
        return VoidResult::Failure(CancelledError());
    if (fileBody && fileBody->readFailed())
        return VoidResult::Failure(LocalError(ErrorDetail::LocalReadFailed, "Local file read failed during upload"));
    if (sinkFailed)
        return VoidResult::Failure(LocalError(sinkOpened && sink.isOpen() ? ErrorDetail::LocalWriteFailed : ErrorDetail::LocalCreateFailed,
                                              sinkOpened && sink.isOpen() ? "Local file write failed during download"
                                                                          : "Cannot create local file for download"));
    if (tooLarge)
    {
        StorageError e;
        e.kind = ErrorKind::Internal;
        e.detail = ErrorDetail::ResponseTooLarge;
        e.message = "Response body too large for in-memory handling";
        return VoidResult::Failure(e);
    }
    resp.status = status();
    if (resp.status == 0)
        return VoidResult::Failure(NetworkError(hasBody && bodyLen > 0 ? "upload" : "receive response", reply->error(), reply->errorString()));
    for (const QNetworkReply::RawHeaderPair& header : reply->rawHeaderPairs())
        resp.headers[ToLowerAscii(header.first.trimmed().toStdString())] = Trim(header.second.toStdString());
    if (toFile())
    {
        if (!sinkOpened)
        {
            // an empty object: the file still has to exist
            sink.setFileName(QString::fromStdWString(req.sinkFile));
            if (!sink.open(QIODevice::WriteOnly | QIODevice::Truncate))
                return VoidResult::Failure(LocalError(ErrorDetail::LocalCreateFailed, "Cannot create local file for download"));
        }
        if (!sink.flush())
            return VoidResult::Failure(LocalError(ErrorDetail::LocalCloseFailed, "Closing downloaded file failed"));
        sink.close();
    }
    if (reply->error() != QNetworkReply::NoError && resp.status >= 200 && resp.status < 300)
        return VoidResult::Failure(NetworkError("download", reply->error(), reply->errorString()));
    return VoidResult::Success();
}

} // namespace npps3
