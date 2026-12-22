// This file is part of the MultiReplace plugin for Notepad++.
// Copyright (C) 2025 Thomas Knoefel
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

#include "NppStyleKit.h"
#include "DocScope.h"
#include "NplxTheme.h"
#include "Notepad_plus_msgs.h"
#include "Scintilla.h"
#include "menuCmdID.h"

#include <QAction>
#include <QIcon>
#include <QImage>
#include <QMenu>
#include <QPointer>
#include <QWidget>

#include <functional>

namespace NppStyleKit {

    // ---------- ThemeUtils ----------
    bool ThemeUtils::isDarkMode(HWND)
    {
        return nplx::darkTheme();   // NPLX: a dark desktop palette counts too
    }

    COLORREF ThemeUtils::linkTextColor(HWND)
    {
        const QColor c = nplx::infoColor();   // NPLX
        return RGB(c.red(), c.green(), c.blue());
    }

    COLORREF ThemeUtils::disabledTextColor(HWND)
    {
        return ::GetSysColor(COLOR_GRAYTEXT);
    }

    EditorPalette::Theme ThemeUtils::editorTheme(HWND hSci)
    {
        if (!hSci) return EditorPalette::makeTheme(RGB(0xFF, 0xFF, 0xFF), RGB(0, 0, 0));
        const auto back = static_cast<EditorPalette::Color>(::SendMessage(hSci, SCI_STYLEGETBACK, STYLE_DEFAULT, 0));
        const auto text = static_cast<EditorPalette::Color>(::SendMessage(hSci, SCI_STYLEGETFORE, STYLE_DEFAULT, 0));

        // The current line counts when it is filled; as a frame it leaves the background as it is
        EditorPalette::Color caretLine = EditorPalette::NO_COLOR;
        if (::SendMessage(hSci, SCI_GETELEMENTISSET, SC_ELEMENT_CARET_LINE_BACK, 0) && ::SendMessage(hSci, SCI_GETCARETLINEFRAME, 0, 0) == 0) {
            const auto argb = static_cast<EditorPalette::Color>(::SendMessage(hSci, SCI_GETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, 0));
            caretLine = EditorPalette::blend(argb & 0xFFFFFF, back, static_cast<int>(argb >> 24));
        }
        return EditorPalette::makeTheme(back, text, caretLine);
    }

    // ---------- ColorTools ----------
    // NPLX: the colour samples are the icons of the Apply Color actions
    std::vector<COLORREF> ColorTools::nppTabColors(HWND hNpp)
    {
        std::vector<COLORREF> colors;
        auto* bar = reinterpret_cast<QWidget*>(::SendMessage(hNpp, NPPM_GETMENUHANDLE, NPPMAINMENU, 0));
        if (!bar) return colors;
        static QList<QPointer<QAction>> actions;
        if (actions.isEmpty() || actions.contains(nullptr)) {
            actions.clear();
            const std::function<void(const QList<QAction*>&, int)> collect = [&](const QList<QAction*>& all, int depth) {
                for (QAction* a : all) {
                    if (a->menu()) {
                        if (depth < 4) collect(a->menu()->actions(), depth + 1);
                    }
                    else if (const int id = a->data().toInt(); id >= IDM_VIEW_TAB_COLOUR_1 && id <= IDM_VIEW_TAB_COLOUR_5)
                        actions.push_back(a);
                }
            };
            collect(bar->actions(), 0);
        }
        for (const auto& a : actions) {
            const QImage sample = a->icon().pixmap(16, 16).toImage();
            const QColor c = sample.isNull() ? QColor() : sample.pixelColor(sample.width() / 2, sample.height() / 2);
            colors.push_back(c.isValid() && c.alpha() > 0 ? RGB(c.red(), c.green(), c.blue()) : CLR_INVALID);
        }
        return colors;
    }

} // namespace NppStyleKit
