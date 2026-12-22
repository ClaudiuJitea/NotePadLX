// This file is part of the NotePadLX port of NppExec (GPL-3.0-or-later).
// NPLX: Qt helpers of the port (strings, colours, fonts, the parent of dialogs).

#ifndef NPLX_QT_H
#define NPLX_QT_H

#include "base.h"
#include "cpp/CStrT.h"

#include <QColor>
#include <QFont>
#include <QString>

class QWidget;

inline QString qs(const TCHAR* s)
{
	return s ? QString::fromWCharArray(s) : QString();
}

inline QString qs(const tstr& s)
{
	return QString::fromWCharArray(s.c_str(), s.length());
}

inline tstr ts(const QString& s)
{
	const std::wstring w = s.toStdWString();
	return tstr(w.c_str(), static_cast<int>(w.size()));
}

inline QColor colorOf(COLORREF c)
{
	return QColor(GetRValue(c), GetGValue(c), GetBValue(c));
}

inline COLORREF colorRefOf(const QColor& c)
{
	return RGB(c.red(), c.green(), c.blue());
}

// a LOGFONT's height in pixels (96 per inch) <-> a QFont's points
QFont fontFromLogFont(const LOGFONTW& lf);
LOGFONTW logFontFromFont(const QFont& font);

// the window dialogs are centred on: the active window or NotePadLX's
QWidget* nplxDialogParent();

#endif
