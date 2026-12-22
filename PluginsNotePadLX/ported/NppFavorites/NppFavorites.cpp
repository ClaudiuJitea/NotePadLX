//this file is part of NppFavorites (https://github.com/heldersepu/nppfavorites), by Helder Sepulveda.
//
//This program is free software; you can redistribute it and/or
//modify it under the terms of the GNU General Public License
//as published by the Free Software Foundation; either
//version 2 of the License, or (at your option) any later version.
//
//This program is distributed in the hope that it will be useful,
//but WITHOUT ANY WARRANTY; without even the implied warranty of
//MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//GNU General Public License for more details.
//
// NPLX: ported to NotePadLX (Linux). The INI is nplx::Settings (<plugins config>/NppFavorites.ini, same section and
// keys); its first defaults are Linux files; an empty favorite shows "(empty)".

#include <QDir>

#include <string>

#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 8;
	constexpr int MAX_LEN_MENU = 50;
	const char sectionName[] = "Favorites";
	FuncItem funcItem[nbFunc];
	ShortcutKey keys[nbFunc - 1];

	nplx::Settings& settings()
	{
		static nplx::Settings s("NppFavorites");
		return s;
	}

	void OpenFavFile(int n)
	{
		settings().load(); // "Manage Favorites" edits the file in NotePadLX
		const std::string file = settings().get(sectionName, "favFile" + std::to_string(n));
		if (!file.empty())
			nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(file.c_str()));
	}
	void OpenFile0() { OpenFavFile(0); }
	void OpenFile1() { OpenFavFile(1); }
	void OpenFile2() { OpenFavFile(2); }
	void OpenFile3() { OpenFavFile(3); }
	void OpenFile4() { OpenFavFile(4); }
	void OpenFile5() { OpenFavFile(5); }

	void ManageFavorites()
	{
		settings().save(); // make sure the file exists
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(settings().path().c_str()));
	}

	// upstream: names longer than 50 characters keep their start and end around "..."
	std::string menuName(const std::string& name)
	{
		if (name.empty())
			return "(empty)";
		if (name.size() <= MAX_LEN_MENU)
			return name;
		const size_t snip = MAX_LEN_MENU / 2 - 2;
		return name.substr(0, snip) + "..." + name.substr(name.size() - snip);
	}

	void commandMenuInit()
	{
		nplx::Settings& s = settings();
		if (s.get(sectionName, "favFile0").empty() && s.get(sectionName, "favFile1").empty())
		{
			s.set(sectionName, "favFile0", "/etc/hosts");
			s.set(sectionName, "favFile1", QDir::homePath().toStdString() + "/.bashrc");
			for (int i = 2; i < 6; ++i)
				s.set(sectionName, "favFile" + std::to_string(i), "");
			s.save();
		}
		const PFUNCPLUGINCMD fns[6] = { OpenFile0, OpenFile1, OpenFile2, OpenFile3, OpenFile4, OpenFile5 };
		for (int i = 0; i < 6; ++i)
		{
			nplx::setItemName(funcItem[i], menuName(s.get(sectionName, "favFile" + std::to_string(i))).c_str());
			funcItem[i]._pFunc = fns[i];
			keys[i] = { true, true, false, static_cast<UCHAR>('1' + i) }; // Ctrl+Alt+1 .. 6
			funcItem[i]._pShKey = &keys[i];
		}
		// funcItem[6]: separator
		nplx::setItemName(funcItem[nbFunc - 1], "Manage Favorites");
		funcItem[nbFunc - 1]._pFunc = ManageFavorites;
		keys[6] = { true, true, false, 'B' };
		funcItem[nbFunc - 1]._pShKey = &keys[6];
	}
}

NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	nplx::host().setInfo(data);
	commandMenuInit();
}
NPLX_PLUGIN_EXPORT const char* getName() { return "NppFavorites"; }
NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = nbFunc;
	return funcItem;
}
NPLX_PLUGIN_EXPORT void beNotified(SCNotification*) {}
NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }
