// What CalcStudio does in the editor and in NotePadLX's window. GPL v3, see CalcStudioEPM.cpp.

#pragma once

#include "NplxPluginKit.h"
#include "Validation.h"

class QAction;

namespace calc
{

std::optional<Connection> connectionOf(const QString& path); // whose folder has the file

namespace editor
{
inline LRESULT sci(NppHandle view, unsigned int msg, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sciOn(view, msg, w, l); }
QString range(NppHandle view, Sci_Position start, Sci_Position end);
void replace(NppHandle view, Sci_Position start, Sci_Position end, const QString& text);
QString text(NppHandle view);
} // namespace editor

namespace autoComplete { void notify(const SCNotification* n); }

namespace comments { void attach(); }            // Ctrl+K... in .csc files

namespace workspace                              // the Folder as Workspace panel
{
bool contains(const QString& folder);
bool add(const QString& folder);
bool remove(const QString& folder);
} // namespace workspace

namespace toolbar
{
struct Item { QString text; bool checked = false; };
QAction* action(int cmdId);                      // of the plugin's menu
void addMenu(int cmdId, const std::function<QList<Item>()>& items, const std::function<void(int)>& pick, const QString& emptyText, bool separatorBefore);
} // namespace toolbar

void showConnectionInStatusBar(const QString& name); // after the language

} // namespace calc
