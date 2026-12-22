/*
This file is part of Papyrus Plugin for Notepad++.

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

// NPLX: std::filesystem in place of GetFileAttributes.

#pragma once

#include <string>

#include "nplx_win32.hpp"

#include <filesystem>
#include <system_error>

namespace utility {

  inline bool fileExists(const std::wstring& filePath) {
    std::error_code ec;
    const std::filesystem::path path(nplx::narrow(filePath));
    return std::filesystem::exists(path, ec) && !std::filesystem::is_directory(path, ec);
  }

} // namespace
