// NppTranslator
// Copyright (C) 2026 AndyD
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#pragma once

// NPLX: the UTF-8 <-> wide conversions on Qt (upstream: MultiByteToWideChar / WideCharToMultiByte)
#include <QString>
#include <string>

inline std::wstring Utf8ToWide(const std::string& utf8) { return QString::fromStdString(utf8).toStdWString(); }

inline std::string WideToUtf8(const std::wstring& wide) { return QString::fromStdWString(wide).toStdString(); }

inline std::string UrlEncode(const std::string& value)
{
	static const char* hex = "0123456789ABCDEF";
	std::string out;
	out.reserve(value.size() * 3);
	for (unsigned char c : value)
	{
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
			|| c == '-' || c == '_' || c == '.' || c == '~')
		{
			out.push_back(static_cast<char>(c));
		}
		else if (c == ' ')
		{
			out.push_back('+');
		}
		else
		{
			out.push_back('%');
			out.push_back(hex[c >> 4]);
			out.push_back(hex[c & 0x0F]);
		}
	}
	return out;
}
