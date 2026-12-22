// Graph Builder 1.3.9 - plots of the formulas in the editor, for NotePadLX (Linux).
// Copyright (c) 2006-2026 Yuriy Pisarev, MIT license (see LICENSE). https://github.com/pisarev/graphbuilder-npp
//
// A rewrite in C++/Qt of upstream's Delphi plugin, its web page (the panel) and its two engines (pascal-mathparser,
// pascal-crossgraph): the same menu and shortcuts, the formula under the mouse or the selection as a live curve, tables
// of numbers as series with fitted formulas, intersections, extrema, tracing, bookmarks, settings, the Markdown report
// with an SVG curve, and the same state links as upstream's web demo. syntax.xml is upstream's reference.
// Expr.cpp is the formula language, Graph.cpp the calculation, Report.cpp the report, GraphPanel.cpp the panel.
//
// NPLX: the panel is made of Qt widgets, not of a web page in WebView2; it follows the application's theme, so there is
//       no theme button.
// NPLX: the line of the caret is used when the mouse is not over the text (upstream: only the mouse), and only a formula
//       with X (or T) is picked up from a line: the numbers and words of a text are no curves.
// NPLX: the settings, the last state, the history and the ten bookmarks are in GraphBuilder.json in the plugins' config
//       folder (upstream: a binary file in %APPDATA% and the browser's storage). Its state has the format of the page.
// NPLX: the derivative (deriv) is numeric; every variable of a script is a floating point number.
// NPLX: left out: the page's "Search depth" (intersections are found by halving), the point table dialog of the web demo.

#include "GraphPanel.h"
#include "NplxPluginKit.h"
#include "NplxIcons.h"
#include "NplxTheme.h"
#include "PluginDockingQt.h"

#include <QCursor>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QTimer>

#include <dlfcn.h>

using nplx::host;

namespace
{

QPointer<gb::GraphPanel> g_panel;
QTimer* g_timer = nullptr;
DockedWidgetData g_dock;

enum Item { kShow, kAdopt, kSeparator, kAbout, kItemCount };
FuncItem g_items[kItemCount];
ShortcutKey g_showKey { false, true, false, 'B' }, g_adoptKey { false, true, true, 'B' };

const std::string& pluginDir()
{
	static const std::string dir = [] {
		Dl_info i {};
		dladdr(reinterpret_cast<void*>(&pluginDir), &i);
		const std::string p = i.dli_fname ? i.dli_fname : "";
		return p.substr(0, p.find_last_of('/'));
	}();
	return dir;
}

bool chooseMarkdown(QMenu* menu) // the user defined language for Markdown, as in the Language menu
{
	QAction* found = nullptr;
	std::function<void(QMenu*)> walk = [&](QMenu* m) {
		for (QAction* a : m->actions())
		{
			if (a->menu())
				walk(a->menu());
			else if (a->isCheckable() && a->text().remove(QLatin1Char('&')).startsWith(QLatin1String("markdown"), Qt::CaseInsensitive))
			{
				const bool dark = a->text().contains(QLatin1String("dark"), Qt::CaseInsensitive);
				if (!found || dark == nplx::darkTheme())
					found = a;
			}
		}
	};
	walk(menu);
	if (found)
		found->trigger();
	return found != nullptr;
}

void toEditor(const QString& text, bool newDocument)
{
	if (newDocument)
	{
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		if (auto* bar = reinterpret_cast<QMenuBar*>(host().npp(NPPM_GETMENUHANDLE, NPPMAINMENU)))
			for (QAction* a : bar->actions())
				if (a->menu() && chooseMarkdown(a->menu()))
					break;
	}
	QString s = text;
	const int eol = static_cast<int>(host().sci(SCI_GETEOLMODE));
	if (eol != SC_EOL_LF)
		s.replace(QLatin1Char('\n'), eol == SC_EOL_CRLF ? QStringLiteral("\r\n") : QStringLiteral("\r"));
	host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(s.toUtf8().constData()));
}

QString selection()
{
	const Sci_Position from = host().sci(SCI_GETSELECTIONSTART), to = host().sci(SCI_GETSELECTIONEND);
	if (to - from > 4 * 1024 * 1024)
		return {};
	return QString::fromStdString(host().selectedText()).replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
}

void look() // at the editor, after a pause
{
	if (!g_panel || !g_panel->isVisible() || !g_panel->live())
		return;
	const QString selected = selection();
	g_panel->preview(selected);
	if (!selected.trimmed().isEmpty())
		return;
	Sci_Position line = host().sci(SCI_LINEFROMPOSITION, host().sci(SCI_GETCURRENTPOS));
	if (auto* view = static_cast<QWidget*>(host().currentView()); view && view->isVisible())
	{
		const QPoint at = view->mapFromGlobal(QCursor::pos());
		if (view->rect().contains(at))
			if (const Sci_Position pos = host().sci(SCI_POSITIONFROMPOINTCLOSE, static_cast<WPARAM>(at.x()), at.y()); pos >= 0)
				line = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos));
	}
	if (host().sci(SCI_LINELENGTH, static_cast<WPARAM>(line)) > 400)
		return;
	g_panel->suggest(QString::fromStdString(gb::findFormula(host().lineText(line))));
}

void show()
{
	if (!g_panel)
	{
		gb::GraphPanel::Host h;
		h.toEditor = toEditor;
		h.configFile = QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/GraphBuilder.json");
		h.referenceFile = QString::fromStdString(pluginDir()) + QStringLiteral("/syntax.xml");
		g_panel = new gb::GraphPanel(std::move(h));
		g_dock.hClient = static_cast<QWidget*>(g_panel);
		g_dock.pszName = "Graph Builder";
		g_dock.dlgID = kShow;
		g_dock.uMask = DWS_DF_CONT_RIGHT;
		g_dock.pszModuleName = "GraphBuilder.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_dock));
		g_timer = new QTimer(g_panel);
		g_timer->setSingleShot(true);
		g_timer->setInterval(250);
		QObject::connect(g_timer, &QTimer::timeout, g_timer, look);
	}
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_panel)));
	g_panel->typeFormula(selection());
	g_timer->start();
}

void adopt()
{
	const QString s = selection();
	if (!g_panel || !g_panel->isVisible())
		show();
	g_panel->adopt(s);
}

void about() { nplx::showAbout(NPLX_PORT_INFO, "Formulas: ** is the power, // the root, ^ is exclusive or. The Syntax button of the panel lists all signs and functions."); }

const bool g_init = [] {
	const auto set = [](int i, const char* name, void (*fn)(), ShortcutKey* key = nullptr) {
		nplx::setItemName(g_items[i], name);
		g_items[i]._pFunc = fn;
		g_items[i]._pShKey = key;
	};
	set(kShow, "Graph Builder", show, &g_showKey);
	set(kAdopt, "Plot the selection", adopt, &g_adoptKey);
	set(kAbout, "About", about);
	return true;
}();

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_TBMODIFICATION:
		{
			nplx::addToolbarIcon(g_items[kShow]._cmdID, QStringLiteral("graph"));
			break;
		}
		case SCN_UPDATEUI:
			if (!(n->updated & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT)))
				break;
			[[fallthrough]];
		case NPPN_BUFFERACTIVATED:
			if (g_timer && g_panel)
				g_timer->start();
			break;
		case NPPN_DARKMODECHANGED:
			if (g_panel)
				nplx::post([] {
					if (g_panel)
						g_panel->themeChanged();
				});
			break;
		case NPPN_SHUTDOWN:
			if (g_panel)
			{
				g_timer->stop();
				g_panel->save();
			}
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return 1; }

}

NPLX_PLUGIN_ENTRY_POINTS("Graph Builder", g_items, kItemCount, onNotify, onMessage)
