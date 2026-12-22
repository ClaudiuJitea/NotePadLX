// NPLX: the Win32 and Notepad++ helper names the upstream sources in this folder use, on the NotePadLX plugin kit.
// Upstream included <windows.h>, gsl/util and the copies of Notepad++'s Common.h / NppDarkMode.h; this header is
// included in their place. It is not a Win32 emulation: SendMessage only routes a message to the host (when the
// handle is the main window) or to the Scintilla view the handle names, which is what upstream used it for.

#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include "NplxPluginKit.h"
#include "Notepad_plus_msgs.h"
#include "Scintilla.h"

using HWND = NppHandle;
using TCHAR = wchar_t;

inline LRESULT SendMessage(HWND handle, UINT message, WPARAM wParam = 0, LPARAM lParam = 0)
{
	const nplx::Host& host = nplx::host();
	if (!handle)
		return 0;
	if (handle == host.data()._nppHandle)
		return host.npp(message, wParam, lParam);
	return host.sciOn(handle, message, wParam, lParam);
}

// npp/Common.h (only UTF-8 is used upstream)
inline std::wstring string2wstring(const std::string& text, UINT /*codepage*/) { return nplx::widen(text); }
inline std::string wstring2string(const std::wstring& text, UINT /*codepage*/) { return nplx::narrow(text); }

// npp/NppDarkMode.h
namespace NppDarkMode
{
	inline bool isEnabled() { return nplx::host().npp(NPPM_ISDARKMODEENABLED) != 0; }
}

// gsl/util
namespace gsl
{
	template <class F>
	class final_action
	{
	public:
		explicit final_action(F f) : f_(std::move(f)) {}
		final_action(const final_action&) = delete;
		final_action& operator=(const final_action&) = delete;
		~final_action() { f_(); }

	private:
		F f_;
	};

	template <class F>
	[[nodiscard]] final_action<F> finally(F f) { return final_action<F>(std::move(f)); }
}
