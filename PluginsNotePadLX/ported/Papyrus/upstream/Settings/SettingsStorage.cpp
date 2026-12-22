/*
This file is part of Papyrus Plugin for Notepad++.

Copyright (C) 2016 - 2017 Tschilkroete <tschilkroete@gmail.com> (original author)
Copyright (C) 2021 blu3mania <blu3mania@hotmail.com>

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// NPLX: the same key=value file, read and written as UTF-8 bytes (codecvt_utf8 is deprecated and was the only use).


#include "SettingsStorage.hpp"

#include "../Common/StringUtil.hpp"

#include "nplx_win32.hpp"

#include <fstream>


namespace papyrus {

  constexpr wchar_t VERSION_KEY[] = L"version";

  bool SettingsStorage::load() {
    if (!settingsPath.empty()) {
      std::ifstream settingsFile(nplx::narrow(settingsPath)); // NPLX: UTF-8 bytes, widened per line (was codecvt_utf8)
      std::string utf8Line;
      while (std::getline(settingsFile, utf8Line)) {
        if (!utf8Line.empty() && utf8Line.back() == '\r') {
          utf8Line.pop_back();
        }
        std::wstring line = nplx::widen(utf8Line);
        size_t equalsIndex = line.find_first_of(L'=');
        std::wstring key = line.substr(0, equalsIndex);
        std::wstring value;
        if (equalsIndex != std::wstring::npos && equalsIndex != line.length() - 1) {
          value = line.substr(equalsIndex + 1);
        }
        if (utility::compare(key, VERSION_KEY)) {
          version = utility::Version(value);
        } else {
          data.push_back(key_value_t(key, value));
        }
      }
      settingsFile.close();
      return (data.size() > 0);
    }

    return false;
  }

  void SettingsStorage::save() const {
    if (!settingsPath.empty()) {
      std::ofstream settingsFile(nplx::narrow(settingsPath), std::ofstream::trunc); // NPLX: UTF-8 (was codecvt_utf8)
      auto autoCleanup = gsl::finally([&] { settingsFile.close(); });
      settingsFile << nplx::narrow(VERSION_KEY) << '=' << version.toString() << '\n';
      for (const auto& p : data) {
        settingsFile << nplx::narrow(p.first) << '=' << nplx::narrow(p.second) << '\n';
      }
    }
  }

  bool SettingsStorage::getString(const std::wstring& key, std::wstring& value) const {
    for (const auto& p : data) {
      if (p.first == key) {
        value = p.second;
        return true;
      }
    }
    return false;
  }

  void SettingsStorage::putString(const std::wstring& key, const std::wstring& value) {
    for (auto& p : data) {
      if (p.first == key) {
        p.second = value;
        return;
      }
    }
    data.push_back(key_value_t(key, value));
  }

  bool SettingsStorage::renameKey(const std::wstring& oldKey, const std::wstring& newKey) {
    for (auto& p : data) {
      if (p.first == oldKey) {
        p.first = newKey;
        return true;
      }
    }
    return false;
  }

} // namespace
