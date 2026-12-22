#include "../include/Config.h"
#include "../include/ThemeCatalog.h"
#include <sstream>
#include <algorithm>
#include <iterator>

namespace {
int ReadingChoice(int value, std::initializer_list<int> choices, int fallback) {
    return std::find(choices.begin(), choices.end(), value) != choices.end() ? value : fallback;
}
}

std::wstring PluginConfig::ThemeId() const {
    if (theme == ReaderTheme::Bearded && !beardedVariant.empty()) {
        if (const auto* entry = FindTheme(L"bearded-v-" + beardedVariant)) return std::wstring(entry->id);
    }
    const auto* entry = FindTheme(theme);
    return entry ? std::wstring(entry->id) : L"follow";
}

bool PluginConfig::SetThemeId(const std::wstring& id) {
    const auto* entry = FindTheme(id);
    if (!entry) return false;
    theme = entry->theme;
    constexpr std::wstring_view prefix = L"bearded-v-";
    beardedVariant = entry->id.starts_with(prefix) ? std::wstring(entry->id.substr(prefix.size())) : L"";
    return true;
}

bool PluginConfig::IsExtensionSupported(const std::wstring& ext) const {
    if (ext.empty()) return false;

    std::wstring lowerExt = ext;
    std::transform(lowerExt.begin(), lowerExt.end(), lowerExt.begin(), ::towlower);
    if (lowerExt.front() != L'.') lowerExt.insert(0, 1, L'.');

    std::wstring lowerSupported = supportedExtensions;
    std::transform(lowerSupported.begin(), lowerSupported.end(), lowerSupported.begin(), ::towlower);

    std::wstringstream ss(lowerSupported);
    std::wstring item;
    while (std::getline(ss, item, L',')) {
        while (!item.empty() && (item.front() == L' ' || item.front() == L'\t')) item.erase(0, 1);
        while (!item.empty() && (item.back() == L' ' || item.back() == L'\t')) item.pop_back();

        if (!item.empty()) {
            if (item.front() != L'.') item.insert(0, 1, L'.');
            if (item == lowerExt) return true;
        }
    }
    return false;
}

