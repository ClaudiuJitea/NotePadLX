// NPLX: upstream's util.cpp on Qt (was MultiByteToWideChar and Win32 files)
#include "util.h"
#include <QFile>
#include <QString>

std::wstring widen(const std::string& s) { return QString::fromStdString(s).toStdWString(); }

std::string narrow(const std::wstring& w) { return QString::fromStdWString(w).toStdString(); }

bool write_file(const std::wstring& path, const std::string& bytes) {
    QFile f(QString::fromStdWString(path));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return f.write(bytes.data(), (qint64)bytes.size()) == (qint64)bytes.size();
}

std::string read_file(const std::wstring& path) {
    QFile f(QString::fromStdWString(path));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.readAll().toStdString();
}
