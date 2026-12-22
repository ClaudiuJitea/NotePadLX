// The icons of the ports: line icons in the style of NotePadLX's own, drawn in the colors of the current theme (they
// follow a change of the theme by themselves). Used instead of the bitmaps of the Windows plugins. GPL v3 or later.
#pragma once

#include <QIcon>
#include <QString>

namespace nplx
{
// an icon of NplxIconSet.inc for a widget of a plugin; a null icon for an unknown name
QIcon icon(const QString& name);

// the same icon as an image file, for DockedWidgetData::pszIconTab and the toolbar messages. NotePadLX 1.7 finds the
// template next to the file and draws the icon itself; older versions show the file, made for the light or dark theme.
// The text stays valid as long as the plugin is loaded.
const char* iconFile(const QString& name, bool dark);
const char* iconFile(const QString& name);

// NPPM_ADDTOOLBARICON_FORDARKMODE with such an icon (in NPPN_TBMODIFICATION)
void addToolbarIcon(int cmdID, const QString& name);
}
