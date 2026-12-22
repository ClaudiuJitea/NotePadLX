#include "core/Strings.h"

#include <algorithm>
#include <cwctype>
#include <sstream>
#include <stdexcept>
#include <QString> // NPLX: the conversions with Qt (upstream: WideCharToMultiByte / MultiByteToWideChar)

namespace nmf {

std::wstring ToLower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

bool EndsWithMarkdownExtension(const std::wstring& path, const std::vector<std::wstring>& extensions) {
    const auto lowerPath = ToLower(path);
    for (auto ext : extensions) {
        ext = ToLower(Trim(ext));
        if (ext.empty()) {
            continue;
        }
        if (ext.front() != L'.') {
            ext.insert(ext.begin(), L'.');
        }
        if (lowerPath.size() >= ext.size() && lowerPath.compare(lowerPath.size() - ext.size(), ext.size(), ext) == 0) {
            return true;
        }
    }
    return false;
}

std::string WideToUtf8(const std::wstring& value) {
    return QString::fromStdWString(value).toStdString();
}

std::wstring Utf8ToWide(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size())).toStdWString();
}

// NPLX: the "ANSI" code page is the locale's (UTF-8 on current Linux systems)
std::string WideToAnsiBytes(const std::wstring& value) {
    return QString::fromStdWString(value).toLocal8Bit().toStdString();
}

std::wstring Trim(const std::wstring& value) {
    const auto begin = std::find_if_not(value.begin(), value.end(), [](wchar_t ch) { return std::iswspace(ch); });
    const auto end = std::find_if_not(value.rbegin(), value.rend(), [](wchar_t ch) { return std::iswspace(ch); }).base();
    if (begin >= end) {
        return {};
    }
    return std::wstring(begin, end);
}

std::vector<std::wstring> SplitExtensions(const std::wstring& value) {
    std::vector<std::wstring> extensions;
    std::wstring current;
    std::wstringstream stream(value);
    while (std::getline(stream, current, L',')) {
        current = Trim(current);
        if (!current.empty()) {
            if (current.front() != L'.') {
                current.insert(current.begin(), L'.');
            }
            extensions.push_back(ToLower(current));
        }
    }
    if (extensions.empty()) {
        extensions = {L".md", L".markdown"};
    }
    return extensions;
}

std::wstring JoinExtensions(const std::vector<std::wstring>& extensions) {
    std::wstring result;
    for (size_t i = 0; i < extensions.size(); ++i) {
        if (i > 0) {
            result += L", ";
        }
        result += extensions[i];
    }
    return result;
}

}  // namespace nmf
