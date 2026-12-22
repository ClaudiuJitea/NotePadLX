// This file is part of Notepad++ project
// Copyright (C)2025 Don HO <don.h@free.fr>

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

// NPLX: upstream's WinHTTP client on QNetworkAccessManager. Each call runs a local event loop on the calling worker
//       thread (Qt adopts the std::thread). Same behaviour: no redirects, the system proxy (or none for the loopback
//       services: bypassProxy), the timeout (default 30 s) as an inactivity timeout, 1 MiB (loopback) or 4 MiB
//       response caps, invalid UTF-8 rejected, the same transport phases for the connection log. Qt reports a
//       QNetworkReply::NetworkError number where upstream reported a WinHTTP error code.

#include "HttpClient.h"

#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStringDecoder>
#include <QUrl>

#include <limits>
#include <memory>
#include <utility>

// Static member initialization
DWORD HttpClient::_timeoutMs = HttpClient::DEFAULT_TIMEOUT_MS;
thread_local HttpClient::TransportObserver HttpClient::_threadTransportObserver;

void HttpClient::setThreadTransportObserver(TransportObserver observer) {
  _threadTransportObserver = std::move(observer);
}

void HttpClient::notifyTransportPhase(HttpTransportPhase phase,
                                      DWORD statusCode, DWORD winHttpError) {
  if (_threadTransportObserver) {
    try {
      _threadTransportObserver(phase, statusCode, winHttpError);
    } catch (...) {
      // Diagnostics must never change request behavior.
    }
  }
}

namespace {
class SystemProxyFactory : public QNetworkProxyFactory {
public:
  QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery &query) override {
    return systemProxyForQuery(query);
  }
};
} // namespace

std::wstring HttpClient::utf8ToWide(const std::string &utf8) {
  if (utf8.empty())
    return L"";
  QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
  const QString text = decoder.decode(QByteArrayView(utf8.data(), static_cast<qsizetype>(utf8.size())));
  if (decoder.hasError())
    return L"";
  return text.toStdWString();
}

std::string HttpClient::wideToUtf8(const std::wstring &wide) {
  if (wide.empty())
    return "";
  for (wchar_t ch : wide) {
    const unsigned long code = static_cast<unsigned long>(ch);
    if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
      return "";
  }
  return QString::fromStdWString(wide).toStdString();
}

std::wstring HttpClient::sanitizeUrl(const std::wstring &url) {
  std::wstring sanitized = url;

  const std::wstring keyMarker = L"key=";
  size_t markerPos = sanitized.find(keyMarker);
  while (markerPos != std::wstring::npos) {
    size_t valueStart = markerPos + keyMarker.size();
    size_t valueEnd = sanitized.find_first_of(L"&#", valueStart);
    if (valueEnd == std::wstring::npos) {
      valueEnd = sanitized.size();
    }
    sanitized.replace(valueStart, valueEnd - valueStart, L"<redacted>");
    markerPos = sanitized.find(keyMarker, valueStart + 10);
  }

  return sanitized;
}

HttpResponse HttpClient::send(const char *verb [[maybe_unused]], const std::wstring &url, const std::string *body,
                              const std::map<std::wstring, std::wstring> &headers, DWORD timeoutMs,
                              bool bypassProxy) {
  HttpResponse response;
  const QUrl qurl(QString::fromStdWString(url), QUrl::StrictMode);
  const QString scheme = qurl.scheme().toLower();
  if (!qurl.isValid() || qurl.host().isEmpty() || (scheme != QLatin1String("http") && scheme != QLatin1String("https"))) {
    response.errorMessage = L"Failed to parse URL: " + sanitizeUrl(url);
    notifyTransportPhase(HttpTransportPhase::Failed);
    return response;
  }

  QNetworkAccessManager nam;
  if (bypassProxy)
    nam.setProxy(QNetworkProxy::NoProxy);
  else
    nam.setProxyFactory(new SystemProxyFactory);
  nam.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);

  const DWORD requestTimeout = timeoutMs == 0 ? _timeoutMs : timeoutMs;
  QNetworkRequest request(qurl);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  request.setTransferTimeout(static_cast<int>(std::min<DWORD>(requestTimeout, std::numeric_limits<int>::max())));
  request.setRawHeader("User-Agent", "Notepad++ AI Assistant/1.0");
  for (const auto &header : headers)
    request.setRawHeader(QString::fromStdWString(header.first).toUtf8(), QString::fromStdWString(header.second).toUtf8());

  notifyTransportPhase(HttpTransportPhase::Connecting);
  notifyTransportPhase(HttpTransportPhase::Sending);
  std::unique_ptr<QNetworkReply> reply(
      body ? nam.post(request, QByteArray(body->data(), static_cast<qsizetype>(body->size()))) : nam.get(request));

  const size_t maxResponseBytes = bypassProxy ? 1024 * 1024 : 4 * 1024 * 1024;
  std::string responseBody;
  bool tooLarge = false;
  bool receiving = false;
  QEventLoop loop;
  QObject::connect(reply.get(), &QNetworkReply::uploadProgress, &loop, [&](qint64 sent, qint64 total) {
    if (total > 0 && sent >= total && !receiving)
      notifyTransportPhase(HttpTransportPhase::AwaitingResponse);
  });
  QObject::connect(reply.get(), &QNetworkReply::metaDataChanged, &loop, [&] {
    if (receiving)
      return;
    receiving = true;
    response.statusCode = static_cast<DWORD>(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
    notifyTransportPhase(HttpTransportPhase::Receiving, response.statusCode);
  });
  QObject::connect(reply.get(), &QNetworkReply::readyRead, &loop, [&] {
    const QByteArray chunk = reply->readAll();
    if (responseBody.size() + static_cast<size_t>(chunk.size()) > maxResponseBytes) {
      tooLarge = true;
      reply->abort();
      return;
    }
    responseBody.append(chunk.constData(), static_cast<size_t>(chunk.size()));
  });
  QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
  if (!reply->isFinished())
    loop.exec();

  const QNetworkReply::NetworkError error = reply->error();
  const QByteArray rest = tooLarge ? QByteArray() : reply->readAll();
  if (!tooLarge && responseBody.size() + static_cast<size_t>(rest.size()) > maxResponseBytes)
    tooLarge = true;
  else
    responseBody.append(rest.constData(), static_cast<size_t>(rest.size()));
  response.statusCode = static_cast<DWORD>(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());

  if (tooLarge) {
    response.errorMessage = L"HTTP response exceeded bounded size limit";
  } else if (response.statusCode == 0) {
    // no HTTP response at all: the connection, TLS or the timeout failed
    const bool timedOut = error == QNetworkReply::TimeoutError || error == QNetworkReply::OperationCanceledError;
    response.errorMessage = timedOut
        ? L"Timed out while waiting for the HTTP response after " + std::to_wstring(requestTimeout) + L" ms."
        : L"Failed to send request. Error: " + reply->errorString().toStdWString();
    notifyTransportPhase(HttpTransportPhase::ConnectionFailed, 0, static_cast<DWORD>(error));
    return response;
  } else if (error == QNetworkReply::TimeoutError || error == QNetworkReply::OperationCanceledError) {
    response.errorMessage = L"Timed out while reading HTTP response data after " + std::to_wstring(requestTimeout) + L" ms.";
  } else if (error == QNetworkReply::RemoteHostClosedError) {
    response.errorMessage = L"HTTP response body ended before completion";
  }

  response.body = utf8ToWide(responseBody);
  if (!responseBody.empty() && response.body.empty() && response.errorMessage.empty())
    response.errorMessage = L"HTTP response contains invalid UTF-8";
  response.success = response.errorMessage.empty() && response.statusCode >= 200 && response.statusCode < 300;
  notifyTransportPhase(response.success ? HttpTransportPhase::Completed : HttpTransportPhase::Failed,
                       response.statusCode, response.success ? 0 : static_cast<DWORD>(error));
  return response;
}

HttpResponse HttpClient::post(const std::wstring &url, const std::wstring &body,
                              const std::map<std::wstring, std::wstring> &headers, DWORD timeoutMs,
                              bool bypassProxy) {
  const std::string utf8Body = wideToUtf8(body);
  if (!body.empty() && utf8Body.empty()) {
    HttpResponse response;
    response.errorMessage = L"HTTP request body contains invalid Unicode";
    notifyTransportPhase(HttpTransportPhase::Failed);
    return response;
  }
  return send("POST", url, &utf8Body, headers, timeoutMs, bypassProxy);
}

HttpResponse HttpClient::get(const std::wstring &url) {
  std::map<std::wstring, std::wstring> emptyHeaders;
  return get(url, emptyHeaders);
}

HttpResponse HttpClient::get(const std::wstring &url, const std::map<std::wstring, std::wstring> &headers,
                             DWORD timeoutMs, bool bypassProxy) {
  return send("GET", url, nullptr, headers, timeoutMs, bypassProxy);
}
