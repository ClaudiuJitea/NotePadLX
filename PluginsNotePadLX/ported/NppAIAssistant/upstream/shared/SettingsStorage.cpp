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

// NPLX: upstream's INI file through GetPrivateProfileString/WritePrivateProfileString, rewritten for Linux: the same
//       NppAIAssistant.ini, [Settings] section and escaped values (UTF-8), in NotePadLX's plugins config folder, or
//       in $NPPAI_CONFIG_DIR (an invalid override fails closed, as upstream). Values are read the Windows way
//       (trimmed, surrounding quotes removed, at most 65534 characters). A write batch keeps its changes in memory
//       and writes the file once at the end with QSaveFile, so a failed batch leaves the file as it was (upstream:
//       a backup copy restored on failure); a QLockFile beside the INI stands for upstream's named mutex.

#include "SettingsStorage.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QSaveFile>
#include <QString>

#include <climits>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <unistd.h>
#include <vector>

namespace {

constexpr wchar_t kSettingsSection[] = L"Settings";
constexpr wchar_t kSchemaVersionKey[] = L"schema_version";
constexpr wchar_t kSettingsFileName[] = L"NppAIAssistant.ini";
constexpr size_t kSettingsBufferSize = 65535;
std::wstring g_defaultConfigDirectory;

// the INI file as lines; keys are matched case-insensitively, as Windows does
struct IniFile {
  std::vector<QString> lines;
  bool load(const QString &path) {
    lines.clear();
    QFile file(path);
    if (!file.exists()) return true;
    if (!file.open(QIODevice::ReadOnly)) return false;
    QByteArray data = file.readAll();
    if (data.startsWith("\xEF\xBB\xBF")) data.remove(0, 3);
    const QString text = QString::fromUtf8(data);
    for (QString line : text.split(QLatin1Char('\n'))) {
      if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
      lines.push_back(line);
    }
    while (!lines.empty() && lines.back().isEmpty()) lines.pop_back();
    return true;
  }
  static bool isSection(const QString &line, QString *name = nullptr) {
    const QString t = line.trimmed();
    if (!t.startsWith(QLatin1Char('[')) || !t.contains(QLatin1Char(']'))) return false;
    if (name) *name = t.mid(1, t.indexOf(QLatin1Char(']')) - 1).trimmed();
    return true;
  }
  // [begin, end) of the section's lines, begin = the header line; -1 if missing
  std::pair<int, int> section(const QString &name) const {
    int begin = -1;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
      QString current;
      if (!isSection(lines[i], &current)) continue;
      if (begin >= 0) return {begin, i};
      if (current.compare(name, Qt::CaseInsensitive) == 0) begin = i;
    }
    return {begin, static_cast<int>(lines.size())};
  }
  int find(const QString &sectionName, const QString &key) const {
    const auto [begin, end] = section(sectionName);
    if (begin < 0) return -1;
    for (int i = begin + 1; i < end; ++i) {
      const int eq = lines[i].indexOf(QLatin1Char('='));
      if (eq > 0 && lines[i].left(eq).trimmed().compare(key, Qt::CaseInsensitive) == 0) return i;
    }
    return -1;
  }
  bool get(const QString &sectionName, const QString &key, QString &value) const {
    const int i = find(sectionName, key);
    if (i < 0) return false;
    value = lines[i].mid(lines[i].indexOf(QLatin1Char('=')) + 1).trimmed();
    if (value.size() >= 2 && (value.front() == QLatin1Char('"') || value.front() == QLatin1Char('\'')) &&
        value.back() == value.front())
      value = value.mid(1, value.size() - 2);
    return true;
  }
  void set(const QString &sectionName, const QString &key, const QString &value) {
    const QString line = key + QLatin1Char('=') + value;
    const int i = find(sectionName, key);
    if (i >= 0) {
      lines[i] = line;
      return;
    }
    auto [begin, end] = section(sectionName);
    if (begin < 0) {
      lines.push_back(QLatin1Char('[') + sectionName + QLatin1Char(']'));
      lines.push_back(line);
      return;
    }
    while (end > begin + 1 && lines[end - 1].trimmed().isEmpty()) --end;
    lines.insert(lines.begin() + end, line);
  }
  bool save(const QString &path) const {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    QByteArray data;
    for (const QString &line : lines) data += line.toUtf8() + "\n";
    return file.write(data) == data.size() && file.commit();
  }
};

thread_local bool g_writeBatchActive = false;
thread_local bool g_writeBatchSucceeded = true;
thread_local bool g_writeBatchTouchedFile = false;
thread_local std::wstring g_writeBatchFilePath;
thread_local std::unique_ptr<IniFile> g_writeBatchFile;
thread_local std::unique_ptr<QLockFile> g_writeBatchLock;

constexpr char kConfigDirectoryEnvironmentVariable[] = "NPPAI_CONFIG_DIR";

std::wstring ensureLocalConfigDirectory(const std::wstring &value) {
  if (value.empty()) return L"";

  std::filesystem::path directory(value);
  if (!directory.is_absolute()) return L"";
  directory = directory.lexically_normal();
  if (directory == directory.root_path() || directory.filename().empty()) {
    directory = directory.parent_path();
    if (directory == directory.root_path()) return L"";
  }

  std::error_code error;
  std::filesystem::create_directories(directory, error);
  if (error) return L"";

  if (!std::filesystem::is_directory(directory, error) || error) {
    return L"";
  }

  return directory.wstring();
}

std::wstring getConfigDirectory() {
  if (const char *overrideDirectory = std::getenv(kConfigDirectoryEnvironmentVariable);
      overrideDirectory && *overrideDirectory) {
    // A configured but invalid override fails closed; never fall back to the
    // user's settings directory and defeat test isolation.
    return ensureLocalConfigDirectory(QString::fromLocal8Bit(overrideDirectory).toStdWString());
  }
  return ensureLocalConfigDirectory(g_defaultConfigDirectory);
}

std::wstring readRawValue(const std::wstring &keyName) {
  if (g_writeBatchActive && g_writeBatchFile) {
    QString value;
    if (!g_writeBatchFile->get(QString::fromWCharArray(kSettingsSection), QString::fromStdWString(keyName), value))
      return L"";
    return value.left(static_cast<qsizetype>(kSettingsBufferSize - 1)).toStdWString();
  }
  const std::wstring filePath = SettingsStorage::getConfigFilePath();
  if (filePath.empty()) {
    return L"";
  }
  IniFile ini;
  QString value;
  if (!ini.load(QString::fromStdWString(filePath)) ||
      !ini.get(QString::fromWCharArray(kSettingsSection), QString::fromStdWString(keyName), value))
    return L"";
  return value.left(static_cast<qsizetype>(kSettingsBufferSize - 1)).toStdWString();
}

} // namespace

void SettingsStorage::setDefaultConfigDirectory(const std::wstring &directory) {
  g_defaultConfigDirectory = directory;
}

std::wstring SettingsStorage::getConfigFilePath() {
  const std::wstring configDirectory = getConfigDirectory();
  if (configDirectory.empty()) {
    return L"";
  }

  return configDirectory + L"/" + kSettingsFileName;
}

bool SettingsStorage::backupLegacyPromptOverride(
    const std::wstring &content, std::wstring &backupPath) {
  backupPath.clear();
  const std::wstring configFile = getConfigFilePath();
  if (configFile.empty() || content.empty() ||
      content.size() > static_cast<size_t>(INT_MAX))
    return false;
  const QByteArray utf8 = QString::fromStdWString(content).toUtf8();
  if (utf8.isEmpty()) return false;

  const std::filesystem::path parent =
      std::filesystem::path(configFile).parent_path();
  if (parent.empty()) return false;
  const std::wstring stem = L"NppAIAssistant-LegacyOverride-" +
      std::to_wstring(static_cast<unsigned long long>(time(nullptr))) + L"-" +
      std::to_wstring(static_cast<long>(::getpid())) + L"-";

  for (int attempt = 0; attempt < 8; ++attempt) {
    const std::wstring candidate =
        (parent / (stem + std::to_wstring(attempt) + L".txt")).wstring();
    QFile file(QString::fromStdWString(candidate));
    if (file.exists()) continue;
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
    const bool written = file.write(utf8) == utf8.size() && file.flush();
    file.close();
    if (!written) {
      file.remove();
      return false;
    }
    backupPath = candidate;
    return true;
  }
  return false;
}

int SettingsStorage::loadSchemaVersion() {
  const std::wstring rawValue = readRawValue(kSchemaVersionKey);
  if (rawValue.empty()) {
    return 0;
  }

  try {
    return std::stoi(rawValue);
  } catch (...) {
    return 0;
  }
}

bool SettingsStorage::saveSchemaVersion(int version) {
  return saveString(kSchemaVersionKey, std::to_wstring(version));
}

void SettingsStorage::beginWriteBatch() {
  g_writeBatchActive = true;
  g_writeBatchSucceeded = true;
  g_writeBatchTouchedFile = false;
  g_writeBatchFilePath = getConfigFilePath();
  g_writeBatchFile = std::make_unique<IniFile>();
  if (g_writeBatchFilePath.empty()) {
    g_writeBatchSucceeded = false;
    return;
  }
  g_writeBatchLock = std::make_unique<QLockFile>(QString::fromStdWString(g_writeBatchFilePath) + QStringLiteral(".lock"));
  if (!g_writeBatchLock->lock() || !g_writeBatchFile->load(QString::fromStdWString(g_writeBatchFilePath)))
    g_writeBatchSucceeded = false;
}

bool SettingsStorage::endWriteBatch() {
  if (!g_writeBatchActive) return true;
  if (g_writeBatchSucceeded && g_writeBatchTouchedFile)
    g_writeBatchSucceeded = g_writeBatchFile->save(QString::fromStdWString(g_writeBatchFilePath));
  const bool succeeded = g_writeBatchSucceeded;
  g_writeBatchActive = false;
  g_writeBatchSucceeded = true;
  g_writeBatchTouchedFile = false;
  g_writeBatchFilePath.clear();
  g_writeBatchFile.reset();
  g_writeBatchLock.reset();
  return succeeded;
}

std::wstring SettingsStorage::loadString(const std::wstring &keyName) {
  return unescapeValue(readRawValue(keyName));
}

bool SettingsStorage::saveString(const std::wstring &keyName,
                                 const std::wstring &value) {
  if (g_writeBatchActive && !g_writeBatchSucceeded) return false;
  const std::wstring filePath = getConfigFilePath();
  if (filePath.empty() ||
      (g_writeBatchActive && filePath != g_writeBatchFilePath)) {
    if (g_writeBatchActive) g_writeBatchSucceeded = false;
    return false;
  }

  const QString escaped = QString::fromStdWString(escapeValue(value));
  if (g_writeBatchActive) {
    g_writeBatchFile->set(QString::fromWCharArray(kSettingsSection), QString::fromStdWString(keyName), escaped);
    g_writeBatchTouchedFile = true;
    return true;
  }
  QLockFile lock(QString::fromStdWString(filePath) + QStringLiteral(".lock"));
  if (!lock.lock()) return false;
  IniFile ini;
  if (!ini.load(QString::fromStdWString(filePath))) return false;
  ini.set(QString::fromWCharArray(kSettingsSection), QString::fromStdWString(keyName), escaped);
  return ini.save(QString::fromStdWString(filePath));
}

std::wstring SettingsStorage::escapeValue(const std::wstring &value) {
  std::wstring escaped;
  escaped.reserve(value.size() * 2);

  for (wchar_t ch : value) {
    switch (ch) {
    case L'\\':
      escaped += L"\\\\";
      break;
    case L'\n':
      escaped += L"\\n";
      break;
    case L'\r':
      escaped += L"\\r";
      break;
    case L'\t':
      escaped += L"\\t";
      break;
    default:
      escaped += ch;
      break;
    }
  }

  return escaped;
}

std::wstring SettingsStorage::unescapeValue(const std::wstring &value) {
  std::wstring unescaped;
  unescaped.reserve(value.size());

  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] != L'\\' || i + 1 >= value.size()) {
      unescaped += value[i];
      continue;
    }

    const wchar_t escapedChar = value[++i];
    switch (escapedChar) {
    case L'\\':
      unescaped += L'\\';
      break;
    case L'n':
      unescaped += L'\n';
      break;
    case L'r':
      unescaped += L'\r';
      break;
    case L't':
      unescaped += L'\t';
      break;
    default:
      unescaped += L'\\';
      unescaped += escapedChar;
      break;
    }
  }

  return unescaped;
}
