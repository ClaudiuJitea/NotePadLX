/*
 * This file is part of ComparePlus plugin for Notepad++
 * Copyright (C)2017-2025 Pavel Nedev (pg.nedev@gmail.com)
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

// NPLX: the navigation bar is a QWidget docked by NotePadLX (DockedWidgetData, PluginDockingQt.h); upstream is a
// Win32 docking dialog drawing GDI bitmaps.

#pragma once

#include "Compare.h"
#include "UserSettings.h"


class NavWidget;


class NavDialog
{
public:
	NavDialog() = default;
	~NavDialog() = default;

	NavDialog(const NavDialog&) = delete;
	NavDialog& operator=(const NavDialog&) = delete;

	void init();
	void destroy() {}

	void Show();
	void Hide();

	bool isVisible() const;

	bool SetColors(const ColorSettings& colors, bool isDarkMode = false)
	{
		m_clr = colors;
		m_isDarkMode = isDarkMode;

		if (isVisible())
		{
			Show();
			return true;
		}

		return false;
	}

	void Update();

private:
	friend class NavWidget;

	void doDialog();

	ColorSettings	m_clr {};
	bool			m_isDarkMode {false};
	bool			m_hiding {false};

	NavWidget*		m_widget {nullptr};
	int				m_viewIds[2] {MAIN_VIEW, SUB_VIEW};
};
