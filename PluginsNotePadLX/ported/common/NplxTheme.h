// Colors of the ports that must be readable in both NotePadLX themes. GPL v3 or later.
// The windows of a plugin follow the application theme by themselves (NplxStyle sets the palette and stylesheet of the
// whole application): use these only where a port colors a text by its meaning.
#pragma once

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QString>

namespace nplx
{
inline bool darkTheme()
{
	return QApplication::palette().color(QPalette::Window).lightness() < 128;
}

inline QColor errorColor() { return darkTheme() ? QColor(0xff, 0x7b, 0x72) : QColor(0xc0, 0x00, 0x00); }
inline QColor successColor() { return darkTheme() ? QColor(0x56, 0xd3, 0x64) : QColor(0x00, 0x80, 0x00); }
inline QColor infoColor() { return darkTheme() ? QColor(0x79, 0xb8, 0xff) : QColor(0x00, 0x00, 0xa0); }

inline QString textColorSheet(const QColor& c) { return QStringLiteral("color: %1;").arg(c.name()); }
}
