#include "TextEncoding.h"

// NPLX: Qt's UTF-8 conversions in place of MultiByteToWideChar/WideCharToMultiByte
#include <QString>

std::wstring utf82ws(std::string utf8) {
	return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size())).toStdWString();
}

std::string ws2utf8(std::wstring ws) {
	return QString::fromStdWString(ws).toStdString();
}
