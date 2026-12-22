// This file is part of the MultiReplace plugin for Notepad++ (GPL-3.0-or-later), Copyright (C) 2023 Thomas Knoefel.
// NPLX: rewritten for Qt. The screen's scale is Qt's business; what is left to follow is the font of the desktop,
// for which the layout (made for the 11 pixel dialog font of Windows) grows.
#include "DPIManager.h"

#include <QApplication>
#include <QFontInfo>
#include <QFontMetrics>

DPIManager::DPIManager(HWND hwnd) : _hwnd(hwnd), _dpiX(96), _dpiY(96), _customScaleFactor(1.0f)
{
    init();
}

DPIManager::~DPIManager() = default;

void DPIManager::init()
{
    const QFont font = QApplication::font();
    const double px = std::max(QFontInfo(font).pixelSize(), 8);
    // the labels were measured with MS Shell Dlg 2, 5.6 pixels a character at 11
    const QString sample = QStringLiteral("Replace All in All Opened Documents");
    const double width = QFontMetrics(font).horizontalAdvance(sample) / (sample.size() * 5.0 * px / 11.0);
    _dpiY = static_cast<int>(96 * px / 11.0 + 0.5);
    _dpiX = static_cast<int>(_dpiY * std::clamp(width, 1.0, 1.3) + 0.5);
}

int DPIManager::getCustomMetricOrFallback(int nIndex, UINT, int fallbackValue) const
{
    const int v = GetSystemMetrics(nIndex);
    return v > 0 ? v : fallbackValue;
}

void DPIManager::updateDPI(HWND hwnd)
{
    _hwnd = hwnd;
    init();
}

void DPIManager::scaleRect(RECT* r) const
{
    if (r)
        *r = RECT{ scaleX(r->left), scaleY(r->top), scaleX(r->right), scaleY(r->bottom) };
}

void DPIManager::scalePoint(POINT* p) const
{
    if (p)
        *p = POINT{ scaleX(p->x), scaleY(p->y) };
}

void DPIManager::scaleSize(SIZE* s) const
{
    if (s)
        *s = SIZE{ scaleX(s->cx), scaleY(s->cy) };
}
