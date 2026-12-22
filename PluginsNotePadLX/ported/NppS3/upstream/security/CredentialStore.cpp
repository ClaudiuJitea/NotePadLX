// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: the Secret Access Keys go to the Secret Service (GNOME Keyring, KWallet...) through libsecret, loaded at run
//       time (upstream: Windows Credential Manager). Without libsecret or a running service, or with
//       NPLX_NPPS3_NO_KEYRING=1, they go to <plugins config>/NppS3/Credentials, readable only by the user.

#include "CredentialStore.h"

#include "../util/StringUtil.h"

#include <QByteArray>
#include <QFile>
#include <QSaveFile>
#include <QString>
#include <QStringList>

#include <dlfcn.h>

#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

namespace npps3 {
namespace {

// the parts of libsecret's SecretSchema this uses (secret/secret-schema.h)
struct SchemaAttribute
{
    const char* name;
    int type; // SECRET_SCHEMA_ATTRIBUTE_STRING = 0
};
struct Schema
{
    const char* name;
    int flags; // SECRET_SCHEMA_NONE = 0
    SchemaAttribute attributes[32];
    int reserved;
    void* reserved1;
    void* reserved2;
    void* reserved3;
    void* reserved4;
    void* reserved5;
    void* reserved6;
    void* reserved7;
};

using StoreFn = int (*)(const Schema*, const char*, const char*, const char*, void*, void**, ...);
using LookupFn = char* (*)(const Schema*, void*, void**, ...);
using ClearFn = int (*)(const Schema*, void*, void**, ...);
using FreeFn = void (*)(char*);

struct Secret
{
    StoreFn store = nullptr;
    LookupFn lookup = nullptr;
    ClearFn clear = nullptr;
    FreeFn free = nullptr;
    bool ok = false;
};

const Schema kSchema = { "org.notepadlx.NppS3", 0, { { "target", 0 }, { nullptr, 0 } }, 0,
                         nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };

const Secret& SecretService()
{
    static Secret s = [] {
        Secret r;
        const char* off = std::getenv("NPLX_NPPS3_NO_KEYRING");
        if (off && *off && std::strcmp(off, "0") != 0)
            return r;
        void* lib = ::dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!lib)
            return r;
        r.store = reinterpret_cast<StoreFn>(::dlsym(lib, "secret_password_store_sync"));
        r.lookup = reinterpret_cast<LookupFn>(::dlsym(lib, "secret_password_lookup_sync"));
        r.clear = reinterpret_cast<ClearFn>(::dlsym(lib, "secret_password_clear_sync"));
        r.free = reinterpret_cast<FreeFn>(::dlsym(lib, "secret_password_free"));
        r.ok = r.store && r.lookup && r.clear && r.free;
        return r;
    }();
    return s;
}

// the fallback: target=base64(secret) lines, mode 0600
std::mutex g_fileMutex;
std::wstring g_file;

std::map<QString, QByteArray> ReadFile()
{
    std::map<QString, QByteArray> out;
    QFile f(QString::fromStdWString(g_file));
    if (!f.open(QIODevice::ReadOnly))
        return out;
    for (const QByteArray& line : f.readAll().split('\n'))
    {
        const qsizetype eq = line.indexOf('='); // the targets (NppS3/<profile id>) have no '='
        if (eq > 0)
            out[QString::fromUtf8(line.left(eq))] = QByteArray::fromBase64(line.mid(eq + 1));
    }
    return out;
}

bool WriteFile(const std::map<QString, QByteArray>& values)
{
    if (g_file.empty())
        return false;
    QSaveFile f(QString::fromStdWString(g_file));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    for (const auto& [target, secret] : values)
        f.write(target.toUtf8() + '=' + secret.toBase64() + '\n');
    return f.commit();
}

} // namespace

void CredentialStore::SetFallbackFile(const std::wstring& path)
{
    std::lock_guard<std::mutex> lock(g_fileMutex);
    g_file = path;
}

bool CredentialStore::Save(const std::wstring& targetName, const std::string& secret)
{
    const std::string target = WideToUtf8(targetName);
    const Secret& s = SecretService();
    if (s.ok && s.store(&kSchema, "default", ("NppS3 " + target).c_str(), secret.c_str(), nullptr, nullptr,
                        "target", target.c_str(), nullptr))
    {
        // the keyring has it: no copy left in the file
        std::lock_guard<std::mutex> lock(g_fileMutex);
        std::map<QString, QByteArray> values = ReadFile();
        if (values.erase(QString::fromStdString(target)))
            WriteFile(values);
        return true;
    }
    std::lock_guard<std::mutex> lock(g_fileMutex);
    std::map<QString, QByteArray> values = ReadFile();
    values[QString::fromStdString(target)] = QByteArray::fromStdString(secret);
    return WriteFile(values);
}

std::optional<std::string> CredentialStore::Load(const std::wstring& targetName)
{
    const std::string target = WideToUtf8(targetName);
    const Secret& s = SecretService();
    if (s.ok)
    {
        if (char* found = s.lookup(&kSchema, nullptr, nullptr, "target", target.c_str(), nullptr))
        {
            std::string secret(found);
            std::memset(found, 0, secret.size());
            s.free(found);
            return secret;
        }
    }
    std::lock_guard<std::mutex> lock(g_fileMutex);
    const std::map<QString, QByteArray> values = ReadFile();
    const auto it = values.find(QString::fromStdString(target));
    if (it == values.end())
        return std::nullopt;
    return it->second.toStdString();
}

bool CredentialStore::Remove(const std::wstring& targetName)
{
    const std::string target = WideToUtf8(targetName);
    bool removed = false;
    const Secret& s = SecretService();
    if (s.ok)
        removed = s.clear(&kSchema, nullptr, nullptr, "target", target.c_str(), nullptr) != 0;
    std::lock_guard<std::mutex> lock(g_fileMutex);
    std::map<QString, QByteArray> values = ReadFile();
    if (values.erase(QString::fromStdString(target)))
        removed = WriteFile(values) || removed;
    return removed;
}

std::wstring CredentialStore::TargetForProfile(const std::wstring& profileId)
{
    return L"NppS3/" + profileId;
}

} // namespace npps3
