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

// NPLX: rewritten for Linux, see SecureStorage.h.

#include "SecureStorage.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QString>

#include <dlfcn.h>

#include <cstdlib>
#include <cstring>
#include <mutex>

namespace {

// the parts of libsecret's SecretSchema this uses (secret/secret-schema.h)
struct SchemaAttribute {
  const char *name;
  int type; // SECRET_SCHEMA_ATTRIBUTE_STRING = 0
};
struct Schema {
  const char *name;
  int flags; // SECRET_SCHEMA_NONE = 0
  SchemaAttribute attributes[32];
  int reserved;
  void *reserved1, *reserved2, *reserved3, *reserved4, *reserved5, *reserved6, *reserved7;
};

using StoreFn = int (*)(const Schema *, const char *, const char *, const char *, void *, void **, ...);
using LookupFn = char *(*)(const Schema *, void *, void **, ...);
using ClearFn = int (*)(const Schema *, void *, void **, ...);
using FreeFn = void (*)(char *);

struct Secret {
  StoreFn store = nullptr;
  LookupFn lookup = nullptr;
  ClearFn clear = nullptr;
  FreeFn free = nullptr;
  bool ok = false;
};

const Schema kSchema = {"org.notepadlx.NppAIAssistant", 0, {{"key", 0}, {nullptr, 0}}, 0,
                        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};

const char *testRoot() {
  const char *root = std::getenv("NPPAI_SECURE_STORAGE_ROOT");
  return root && *root ? root : nullptr;
}

const Secret &secretService() {
  static Secret s = [] {
    Secret r;
    void *lib = ::dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return r;
    r.store = reinterpret_cast<StoreFn>(::dlsym(lib, "secret_password_store_sync"));
    r.lookup = reinterpret_cast<LookupFn>(::dlsym(lib, "secret_password_lookup_sync"));
    r.clear = reinterpret_cast<ClearFn>(::dlsym(lib, "secret_password_clear_sync"));
    r.free = reinterpret_cast<FreeFn>(::dlsym(lib, "secret_password_free"));
    r.ok = r.store && r.lookup && r.clear && r.free;
    return r;
  }();
  return s;
}

// the keyring is used unless tests isolate the storage, and only when a service answers
bool useKeyring() {
  if (testRoot() || !secretService().ok) return false;
  static int answers = -1;
  if (answers < 0) {
    void *error = nullptr;
    char *probe = secretService().lookup(&kSchema, nullptr, &error, "key", "__nppai_probe__", nullptr);
    if (probe) secretService().free(probe);
    answers = error ? 0 : 1; // the GError is leaked once; a missing service makes the fallback permanent
  }
  return answers == 1;
}

std::mutex g_mutex;
std::wstring g_fallbackDirectory;

bool isSafeKeyName(const std::wstring &keyName) {
  if (keyName.empty() || keyName.size() > 128) return false;
  for (wchar_t ch : keyName)
    if (!((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-'))
      return false;
  return true;
}

QString fallbackDirectory() {
  if (const char *root = testRoot()) return QDir(QString::fromLocal8Bit(root)).filePath(QStringLiteral("Local"));
  return QString::fromStdWString(g_fallbackDirectory);
}

QString keyFile(const std::wstring &keyName) {
  const QString dir = fallbackDirectory();
  if (dir.isEmpty() || !isSafeKeyName(keyName)) return {};
  return QDir(dir).filePath(QString::fromStdWString(keyName) + QStringLiteral(".key"));
}

} // namespace

void SecureStorage::setFallbackDirectory(const std::wstring &directory) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_fallbackDirectory = directory;
}

std::wstring SecureStorage::getStoragePath() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (useKeyring()) return L"";
  const QString dir = fallbackDirectory();
  if (dir.isEmpty() || !QDir().mkpath(dir)) return L"";
  QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  return dir.toStdWString();
}

bool SecureStorage::saveApiKey(const std::wstring &keyName, const std::wstring &value) {
  if (!isSafeKeyName(keyName)) return false;
  if (value.empty()) return deleteApiKey(keyName);
  const QByteArray utf8 = QString::fromStdWString(value).toUtf8();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (useKeyring()) {
    const QByteArray key = QString::fromStdWString(keyName).toUtf8();
    const QByteArray label = "NppAIAssistant " + key;
    return secretService().store(&kSchema, "default", label.constData(), utf8.constData(), nullptr, nullptr,
                                 "key", key.constData(), nullptr) != 0;
  }
  const QString path = keyFile(keyName);
  if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath())) return false;
  QFile::setPermissions(QFileInfo(path).absolutePath(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  const QByteArray data = utf8.toBase64();
  return file.write(data) == data.size() && file.commit();
}

std::wstring SecureStorage::loadApiKey(const std::wstring &keyName) {
  if (!isSafeKeyName(keyName)) return L"";
  std::lock_guard<std::mutex> lock(g_mutex);
  if (useKeyring()) {
    const QByteArray key = QString::fromStdWString(keyName).toUtf8();
    char *found = secretService().lookup(&kSchema, nullptr, nullptr, "key", key.constData(), nullptr);
    if (!found) return L"";
    std::wstring value = QString::fromUtf8(found).toStdWString();
    std::memset(found, 0, std::strlen(found));
    secretService().free(found);
    return value;
  }
  QFile file(keyFile(keyName));
  if (!file.open(QIODevice::ReadOnly)) return L"";
  return QString::fromUtf8(QByteArray::fromBase64(file.readAll().trimmed())).toStdWString();
}

bool SecureStorage::deleteApiKey(const std::wstring &keyName) {
  if (!isSafeKeyName(keyName)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (useKeyring()) {
    const QByteArray key = QString::fromStdWString(keyName).toUtf8();
    void *error = nullptr;
    secretService().clear(&kSchema, nullptr, &error, "key", key.constData(), nullptr);
    return error == nullptr;
  }
  const QString path = keyFile(keyName);
  return path.isEmpty() || !QFile::exists(path) || QFile::remove(path);
}

bool SecureStorage::hasApiKey(const std::wstring &keyName) {
  if (!isSafeKeyName(keyName)) return false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!useKeyring()) {
      const QString path = keyFile(keyName);
      return !path.isEmpty() && QFile::exists(path);
    }
  }
  return !loadApiKey(keyName).empty();
}

std::wstring SecureStorage::loadLegacyValue(const std::wstring &) {
  return L"";
}
