/*
 * This file is part of ComparePlus plugin for Notepad++
 * Copyright (C) 2016-2026 Pavel Nedev (pg.nedev@gmail.com)
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

#pragma once

// NPLX: the Linux versions of upstream's tools: DelayedWork runs on a QTimer (upstream: SetTimer), the clipboard is
// QClipboard, the file dialogs are QFileDialog, and the Win32 window helpers (fonts, themes, control resizing, the
// message queue flush) are gone with the Win32 dialogs.

#include <cstdint>
#include <unordered_map>
#include <string>
#include <vector>
#include <fstream>
#include <wchar.h>

#include "compat.h"

class QTimer;

template <typename T>
struct ScopedIncrementer
{
	ScopedIncrementer(T& useCount) : _useCount(useCount)
	{
		++_useCount;
	}

	~ScopedIncrementer()
	{
		--_useCount;
	}

	ScopedIncrementer& operator=(const ScopedIncrementer&) = delete;

private:
	T&	_useCount;
};


using ScopedIncrementerInt = ScopedIncrementer<int>;


class DelayedWork
{
public:
	bool post(UINT delay_ms);
	void cancel();

	bool isPending() const
	{
		return _pending;
	}

	explicit operator bool() const
	{
		return _pending;
	}

	bool operator!() const
	{
		return !_pending;
	}

protected:
	DelayedWork() = default;
	DelayedWork(const DelayedWork&) = delete;
	DelayedWork& operator=(const DelayedWork&) = delete;

	virtual ~DelayedWork();

	virtual void operator()() = 0;

private:
	void fire();

	QTimer*	_timer {nullptr};
	bool	_pending {false};
};

class IFStreamLineGetter
{
public:
	IFStreamLineGetter(std::ifstream& ifs);
	~IFStreamLineGetter() {}

	std::string get();

private:
	static constexpr size_t cBuffSize {2048};

	IFStreamLineGetter(const IFStreamLineGetter&) = delete;
	IFStreamLineGetter(IFStreamLineGetter&&) = delete;
	IFStreamLineGetter& operator=(const IFStreamLineGetter&) = delete;

	std::ifstream& 		_ifs;

	std::vector<char>	_readBuf;
	size_t				_readPos	{0};
	size_t				_countRead	{0};
};


/**
 *  \class
 *  \brief	Calculates SHA256 - Original code is borrowed from Notepad++ Sha256 calculation function and modified
 *			into a class that is intended to be able to calculate SHA256 from different data sources
 */
class SHA256
{
public:
	SHA256() {}
	~SHA256() {}

	// Calculate from vector
	std::vector<uint8_t> operator()(const std::vector<char>& vec);

private:
	static constexpr int CHUNK_SIZE = 64;
	static constexpr int TOTAL_LEN_LEN = 8;

	static const uint32_t k[64];

	SHA256(const SHA256&) = delete;
	SHA256(SHA256&&) = delete;
	SHA256& operator=(const SHA256&) = delete;

	// Rotate right
	inline uint32_t rotr(uint32_t value, unsigned int count)
	{
		return value >> count | value << (32 - count);
	};

	void process_chunk(const uint8_t* p, uint32_t* h);
};


// NPLX: a right-to-left layout of the application (upstream: WS_EX_LAYOUTRTL of the window)
bool isRTLwindow(const void* hWin = nullptr);

inline bool fileExists(const wchar_t* filePath)
{
	return filePath && PathFileExistsW(filePath) && !PathIsDirectoryW(filePath);
}

// NPLX: the folder of ComparePlus.so (upstream: getModulePathByName / getModulePathByAddress)
std::wstring getPluginDir();

std::vector<wchar_t> getFromClipboard(bool addLeadingNewLine = false);
bool setToClipboard(const std::vector<wchar_t>& txt);

void toLowerCase(std::vector<char>& text, int codepage = CP_UTF8);

std::wstring MBtoWC(const char* mb, int len = -1, int codepage = CP_UTF8);
std::string WCtoMB(const wchar_t* wc, int len = -1, int codepage = CP_UTF8);

// NPLX: a file dialog filter (upstream: COMDLG_FILTERSPEC of shtypes.h); pszSpec is "*.diff;*.patch"
struct COMDLG_FILTERSPEC
{
	const wchar_t* pszName;
	const wchar_t* pszSpec;
};

std::wstring OpenFileDialogCID(const void* hWnd, const wchar_t* title, const COMDLG_FILTERSPEC* filters,
	UINT filtersSize, const wchar_t* defaultExt);
std::wstring SaveFileDialogCID(const void* hwnd, const wchar_t* title, const COMDLG_FILTERSPEC* filters,
	UINT filtersSize, const wchar_t* defaultExt);

// NPLX: ::MessageBoxW on top of NotePadLX (QMessageBox): MB_OK, MB_OKCANCEL, MB_YESNO, MB_YESNOCANCEL, the MB_ICON*
// and MB_DEFBUTTON2 flags; returns IDOK, IDCANCEL, IDYES or IDNO
int nplxMessageBox(const wchar_t* text, const wchar_t* title, UINT type);
