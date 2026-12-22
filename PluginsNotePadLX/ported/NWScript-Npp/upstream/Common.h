/** @file Common.h
 * NPLX: the part of upstream's Common.h/Common.cpp that the kept sources use, for Linux.
 * Strings stay std::wstring (generic_string) as upstream; file names are UTF-8 on disk (Qt conversions; NplxPluginKit.h is kept out of here,
 * as its win32compat.h types clash with NscLib's).
 * Directory names are canonicalized without a trailing '/' (upstream: without a trailing '\').
 **/
 // Copyright (C) 2022 - Leonardo Silva
 // The License.txt file describes the conditions under which this software may be distributed.

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <strings.h>
#include <vector>

#include <QString>

namespace nplxs {
	inline std::wstring widen(const std::string& utf8) { return QString::fromStdString(utf8).toStdWString(); }
	inline std::string narrow(const std::wstring& wide) { return QString::fromStdWString(wide).toStdString(); }
}

namespace fs = std::filesystem;

typedef std::wstring generic_string;
typedef std::wstringstream generic_stringstream;

#ifndef TEXT
#define NPLX_WIDEN_(x) L##x
#define TEXT(x) NPLX_WIDEN_(x)
#endif

#ifndef ZeroMemory
#define ZeroMemory(p, n) std::memset((p), 0, (n))
#endif

const std::string textScriptSuffix = ".nss";
const std::string compiledScriptSuffix = ".ncs";
const std::string disassembledScriptSuffix = ".ncs.pcode";
const std::string dependencyFileSuffix = ".d";
const std::string debugSymbolsFileSuffix = ".ndb";

namespace NWScriptPlugin {

	inline std::wstring str2wstr(const std::string& s) { return nplxs::widen(s); }
	inline std::wstring str2wstr(const char* s) { return nplxs::widen(s ? s : ""); }
	inline std::wstring str2wstr(const fs::path& p) { return nplxs::widen(p.string()); }
	inline std::string wstr2str(const std::wstring& s) { return nplxs::narrow(s); }
	inline std::string wstr2str(const wchar_t* s) { return nplxs::narrow(s ? s : L""); }
	inline std::string wstr2str(const fs::path& p) { return p.string(); }

	inline fs::path toPath(const generic_string& s) { return fs::path(nplxs::narrow(s)); }

	inline std::string toLowerCase(const std::string& str)
	{
		std::string result = str;
		std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return result;
	}

	// Replaces every %VARIABLE% key of the map (plain text, as upstream's regex keys had no special characters)
	inline std::string replaceStringsA(const std::string& input, std::map<std::string, std::string>& replaceStrings)
	{
		std::string output = input;
		for (const auto& [key, value] : replaceStrings)
		{
			for (size_t pos = output.find(key); pos != std::string::npos; pos = output.find(key, pos + value.size()))
				output.replace(pos, key.size(), value);
		}
		return output;
	}

	inline std::wstring replaceStringsW(const std::wstring& input, std::map<std::wstring, std::wstring>& replaceStrings)
	{
		std::wstring output = input;
		for (const auto& [key, value] : replaceStrings)
		{
			for (size_t pos = output.find(key); pos != std::wstring::npos; pos = output.find(key, pos + value.size()))
				output.replace(pos, key.size(), value);
		}
		return output;
	}

	inline std::string properDirNameA(const std::string& dirName)
	{
		std::string retval = dirName;
		while (retval.size() > 1 && retval.back() == '/')
			retval.pop_back();
		return retval;
	}

	inline std::wstring properDirNameW(const std::wstring& dirName)
	{
		std::wstring retval = dirName;
		while (retval.size() > 1 && retval.back() == L'/')
			retval.pop_back();
		return retval;
	}

	inline bool PathFileExists(const generic_string& path)
	{
		std::error_code ec;
		return !path.empty() && fs::exists(toPath(path), ec);
	}

	inline bool isValidDirectory(const generic_string& path)
	{
		std::error_code ec;
		return !path.empty() && fs::is_directory(toPath(path), ec);
	}

	inline bool isValidDirectoryS(const generic_string& path) { return isValidDirectory(path); }

	// NPLX: no shell links on Linux; symbolic links are followed by the file functions
	inline void resolveLinkFile(generic_string&) {}

	inline bool fileToBuffer(const generic_string& filePath, std::string& sContents)
	{
		std::ifstream file(toPath(filePath), std::ios::binary);
		if (!file.is_open())
			return false;
		std::ostringstream buffer;
		buffer << file.rdbuf();
		sContents = buffer.str();
		return true;
	}

	inline char* fileToNullTermBuffer(const generic_string& filePath, size_t* pBufferSize)
	{
		*pBufferSize = 0;
		std::string contents;
		if (!fileToBuffer(filePath, contents))
			return nullptr;
		char* buffer = new char[contents.size() + 1];
		std::memcpy(buffer, contents.data(), contents.size());
		buffer[contents.size()] = 0;
		*pBufferSize = contents.size();
		return buffer;
	}

	inline bool bufferToFile(const generic_string& filePath, const std::string& sContents)
	{
		std::ofstream s(toPath(filePath), std::ios::out | std::ios::binary | std::ios::trunc);
		if (!s.is_open())
			return false;
		s.write(sContents.data(), static_cast<std::streamsize>(sContents.size()));
		return s.good();
	}

	// NPLX: Neverwinter Nights: Enhanced Edition keeps its user folder in ~/.local/share/Neverwinter Nights on Linux
	// (upstream: Documents\Neverwinter Nights); the 1.69 home came from the Windows registry and has no Linux
	// equivalent, so it is left empty there.
	inline generic_string getNwnHomePath(int CompilerVersion)
	{
		if (CompilerVersion < 174)
			return generic_string();
		std::string dataHome;
		if (const char* xdg = ::getenv("XDG_DATA_HOME"); xdg && *xdg)
			dataHome = xdg;
		else if (const char* home = ::getenv("HOME"); home && *home)
			dataHome = std::string(home) + "/.local/share";
		return nplxs::widen(dataHome + "/Neverwinter Nights/");
	}

} // namespace NWScriptPlugin

using namespace NWScriptPlugin;
