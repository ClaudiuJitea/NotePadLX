// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: SHA-256 and HMAC-SHA256 through QCryptographicHash / QMessageAuthenticationCode (upstream: Windows CNG).

#include "Hash.h"
#include "StringUtil.h"

#include <QCryptographicHash>
#include <QFile>
#include <QMessageAuthenticationCode>

#include <cstring>
#include <vector>

namespace npps3 {
namespace {

Sha256Digest ToDigest(const QByteArray& bytes)
{
    Sha256Digest out{};
    if (bytes.size() == static_cast<qsizetype>(out.size()))
        std::memcpy(out.data(), bytes.constData(), out.size());
    return out;
}

} // namespace

Sha256Digest Sha256(const void* data, size_t len)
{
    return ToDigest(QCryptographicHash::hash(QByteArrayView(static_cast<const char*>(data), static_cast<qsizetype>(len)),
                                             QCryptographicHash::Sha256));
}

Sha256Digest Sha256(std::string_view data)
{
    return Sha256(data.data(), data.size());
}

bool Sha256File(const std::wstring& path, Sha256Digest& out)
{
    QFile file(QString::fromStdWString(path));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&file))
        return false;
    out = ToDigest(h.result());
    return true;
}

bool Sha256FileRange(const std::wstring& path, uint64_t offset, uint64_t length,
                     Sha256Digest& out)
{
    QFile file(QString::fromStdWString(path));
    if (!file.open(QIODevice::ReadOnly) || !file.seek(static_cast<qint64>(offset)))
        return false;
    QCryptographicHash h(QCryptographicHash::Sha256);
    std::vector<char> buf(64 * 1024);
    uint64_t remaining = length;
    while (remaining > 0)
    {
        const qint64 want = static_cast<qint64>(remaining < buf.size() ? remaining : buf.size());
        const qint64 read = file.read(buf.data(), want);
        if (read <= 0)
            return false; // a short read means the file no longer covers the requested range
        h.addData(QByteArrayView(buf.data(), read));
        remaining -= static_cast<uint64_t>(read);
    }
    out = ToDigest(h.result());
    return true;
}

Sha256Digest HmacSha256(const void* key, size_t keyLen, std::string_view data)
{
    return ToDigest(QMessageAuthenticationCode::hash(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())),
                                                     QByteArrayView(static_cast<const char*>(key), static_cast<qsizetype>(keyLen)),
                                                     QCryptographicHash::Sha256));
}

std::string Sha256Hex(std::string_view data)
{
    Sha256Digest d = Sha256(data);
    return HexLower(d.data(), d.size());
}

} // namespace npps3
