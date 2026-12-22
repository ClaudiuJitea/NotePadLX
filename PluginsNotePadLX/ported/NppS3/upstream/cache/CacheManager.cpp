// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: Linux paths: '/' separators, std::filesystem for directories and the sweep; a component loses only '/', NUL and
//       control characters, plus the leading dot of "." and ".." (upstream also replaced the characters and device
//       names Windows rejects); no \\?\ long-path form. Times are compared as file_time_type.

#include "CacheManager.h"

#include "../util/Hash.h"
#include "../util/StringUtil.h"

#include <chrono>
#include <filesystem>
#include <system_error>
#include <vector>

namespace npps3 {

std::wstring CacheManager::SanitizeComponent(const std::wstring& name, size_t maxLen)
{
    std::wstring out;
    out.reserve(name.size());
    for (wchar_t c : name)
    {
        if (c < 32 || c == L'/')
            out.push_back(L'_');
        else
            out.push_back(c);
    }
    if (out.empty() || out == L"." || out == L"..")
        out = L"_" + out;

    if (out.size() > maxLen)
    {
        // Keep the extension when truncating so the editor still picks the lexer.
        std::wstring ext;
        size_t d = out.find_last_of(L'.');
        if (d != std::wstring::npos && out.size() - d <= 12)
            ext = out.substr(d);
        if (ext.size() >= maxLen)
            ext.clear();
        out = out.substr(0, maxLen - ext.size()) + ext;
    }
    return out;
}

std::wstring CacheManager::LocalPathFor(const std::string& profileId,
                                        const std::string& bucket,
                                        const std::string& key) const
{
    // Hash disambiguates keys that sanitize to the same local name and keeps
    // the mapping stable across sessions.
    std::string hashInput = profileId + "\n" + bucket + "\n" + key;
    std::string hash = Sha256Hex(hashInput).substr(0, 16);

    std::string leaf = key;
    size_t slash = leaf.find_last_of('/');
    if (slash != std::string::npos)
        leaf = leaf.substr(slash + 1);
    if (leaf.empty())
        leaf = "object";

    std::wstring profileDir = SanitizeComponent(Utf8ToWide(profileId).substr(0, 8), 8);
    std::wstring bucketDir = SanitizeComponent(Utf8ToWide(bucket), 60);
    std::wstring fileName = Utf8ToWide(hash) + L"-" + SanitizeComponent(Utf8ToWide(leaf), 60);

    std::wstring path = m_root;
    if (!path.empty() && path.back() != L'/')
        path.push_back(L'/');
    path += profileDir;
    path.push_back(L'/');
    path += bucketDir;
    path.push_back(L'/');
    path += fileName;
    return path;
}

bool CacheManager::EnsureParentDirs(const std::wstring& filePath)
{
    size_t pos = filePath.find_last_of(L'/');
    if (pos == std::wstring::npos)
        return false;
    return EnsureDirectoryTree(pos == 0 ? std::wstring(L"/") : filePath.substr(0, pos));
}

bool CacheManager::EnsureDirectoryTree(const std::wstring& dir)
{
    if (dir.empty())
        return false;
    std::error_code ec;
    std::filesystem::create_directories(FsPath(dir), ec);
    return !ec && std::filesystem::is_directory(FsPath(dir), ec);
}

std::wstring CacheManager::RelativePathForKey(const std::string& key)
{
    // SplitKey drops empty segments, so "a//b/" yields "a/b" and a trailing
    // slash (a folder marker) yields the directory path with no file name.
    std::wstring out;
    for (const std::string& segment : SplitKey(key, '/'))
    {
        if (!out.empty())
            out.push_back(L'/');
        out += SanitizeComponent(Utf8ToWide(segment), 100);
    }
    return out;
}

std::wstring CacheManager::ExtendedPath(const std::wstring& absolutePath)
{
    return absolutePath; // NPLX: no MAX_PATH limit to work around
}

int CacheManager::CleanupStale(int days,
                               const std::function<bool(const std::wstring&)>& keepPredicate) const
{
    if (days <= 0)
        return 0;
    const auto cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24) * days;
    return Sweep(static_cast<unsigned long long>(cutoff.time_since_epoch().count()), keepPredicate);
}

int CacheManager::RemoveAll(const std::function<bool(const std::wstring&)>& keepPredicate) const
{
    return Sweep(~0ull, keepPredicate);
}

int CacheManager::Sweep(unsigned long long cutoffFileTime,
                        const std::function<bool(const std::wstring&)>& keepPredicate) const
{
    if (m_root.empty())
        return 0;

    int removed = 0;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(FsPath(m_root), ec), end; !ec && it != end; it.increment(ec))
    {
        std::error_code fileError;
        if (!it->is_regular_file(fileError))
            continue;
        const auto written = it->last_write_time(fileError);
        if (fileError)
            continue;
        const auto ticks = written.time_since_epoch().count();
        if (cutoffFileTime != ~0ull && (ticks < 0 ? false : static_cast<unsigned long long>(ticks) >= cutoffFileTime))
            continue;
        const std::wstring path = Utf8ToWide(it->path().string());
        if (keepPredicate && keepPredicate(path))
            continue;
        if (std::filesystem::remove(it->path(), fileError))
            ++removed;
    }
    return removed;
}

} // namespace npps3
