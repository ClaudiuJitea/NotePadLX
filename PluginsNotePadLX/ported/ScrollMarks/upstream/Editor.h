// ScrollMarks - occurrence markers next to the Notepad++ scrollbar
// Copyright (C) 2026 Hong-Seungmin
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version. See the LICENSE file for details.

#pragma once

#include <string>

#include "ScrollMarksWin.h"
#include "Scintilla.h"

// Thin wrapper around one Scintilla view.
// NPLX: the calls go through NotePadLX's plugin entry (NppData::_sciSend) in place of Scintilla's direct function.
class Editor {
public:
	Editor() = default;
	explicit Editor(HWND hwnd) { attach(hwnd); }

	void attach(HWND hwnd) { m_hwnd = hwnd; }

	HWND hwnd() const { return m_hwnd; }

	sptr_t call(unsigned int message, uptr_t wParam = 0, sptr_t lParam = 0) const {
		return m_hwnd ? static_cast<sptr_t>(nplx::host().sciOn(m_hwnd, message, wParam, lParam)) : 0;
	}

	template <typename T>
	sptr_t call(unsigned int message, uptr_t wParam, T* pointer) const {
		return call(message, wParam, reinterpret_cast<sptr_t>(pointer));
	}

	Sci_Position length() const { return call(SCI_GETLENGTH); }
	Sci_Position lineCount() const { return call(SCI_GETLINECOUNT); }
	Sci_Position lineFromPosition(Sci_Position position) const { return call(SCI_LINEFROMPOSITION, position); }
	Sci_Position displayLineFromDocLine(Sci_Position line) const { return call(SCI_VISIBLEFROMDOCLINE, line); }
	sptr_t document() const { return call(SCI_GETDOCPOINTER); }

	// Bytes of the document between start and end.
	std::string text(Sci_Position start, Sci_Position end) const {
		std::string result;
		if (end <= start)
			return result;
		result.assign(static_cast<size_t>(end - start) + 1, '\0');
		Sci_TextRangeFull range{ { start, end }, result.data() };
		const sptr_t copied = call(SCI_GETTEXTRANGEFULL, 0, &range);
		if (copied > 0)
			result.resize(static_cast<size_t>(copied));
		else
			result.clear();
		return result;
	}

private:
	HWND m_hwnd = nullptr;
};
