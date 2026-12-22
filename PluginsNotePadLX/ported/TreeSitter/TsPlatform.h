// The few Win32 names the TreeSitter sources use, on the NotePadLX plugin kit. GPL v2 or later.
#pragma once

#include <dlfcn.h>

#include <filesystem>
#include <string>
#include <system_error>

#include "NplxPluginKit.h"

using HWND = NppHandle;

namespace ts
{
namespace fs = std::filesystem;

// a message to NotePadLX (its handle) or to a Scintilla view (any other)
inline LRESULT send(HWND to, UINT msg, WPARAM w = 0, LPARAM l = 0)
{
	const NppData& d = nplx::host().data();
	return to == d._nppHandle ? nplx::host().npp(msg, w, l) : d._sciSend(to, msg, w, l);
}

inline std::wstring moduleDir()
{
	static const int here = 0;
	Dl_info info{};
	if (!::dladdr(&here, &info) || !info.dli_fname)
		return {};
	return nplx::widen(fs::path(info.dli_fname).parent_path().string());
}

inline fs::path path(const std::wstring& p) { return fs::path(nplx::narrow(p)); }

inline bool fileExists(const std::wstring& p)
{
	std::error_code ec;
	return fs::is_regular_file(path(p), ec);
}

inline bool copyFile(const std::wstring& from, const std::wstring& to)
{
	std::error_code ec;
	return fileExists(from) && fs::copy_file(path(from), path(to), fs::copy_options::overwrite_existing, ec);
}

// where the grammars are installed: the plugin folder may be read-only, so in the plugins config folder
inline std::wstring grammarDir()
{
	return nplx::widen(nplx::host().pluginsConfigDir()) + L"/TreeSitterGrammars";
}
}
