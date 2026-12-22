// LogRAM for NotePadLX: a read-only viewer of large logs in place of the editor.
// Original: LogRAM by HBZHSN, https://github.com/HBZHSN/LogRAM (MIT license, C++ and C#/.NET).
//
// NPLX: the original hooks the file functions of Notepad++ so that a .log is opened as an empty, read-only tab. There
//       are no such hooks here: the tab has the text of the log, and the workspace is shown over it. "Return to
//       NotePadLX" shows that text, which can be edited like any file.
// NPLX: the workspace covers the view of the log, not both views.
// NPLX: there is no worker process: "Restart LogRAM worker" ends what runs, frees the logs and opens the current one
//       again.

#include "Viewer.h"

#include "NplxPluginKit.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QPointer>

#include <dlfcn.h>
#include <map>
#include <set>

using nplx::host;

namespace
{
enum { kToggle, kOpen, kOpenSsh, kOpenCurrent, kReturn, kClose, kRestart, kAbout, kItemCount };
FuncItem g_items[kItemCount];
ShortcutKey g_shortcut { true, true, false, 'L' };

QPointer<logram::Viewer> g_viewer;
QPointer<QWidget> g_editor; // the view that the workspace covers
UINT_PTR g_buffer = 0;      // the document that it is shown for
std::map<UINT_PTR, QString> g_routed;
std::set<UINT_PTR> g_restored; // tabs with unsaved text of the last session
bool g_ready = false;
int g_generation = 0;

UINT_PTR currentBuffer() { return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)); }
bool isShown() { return g_viewer && !g_viewer->isHidden(); }

// keeps the workspace over its view
class Placer : public QObject
{
public:
	using QObject::QObject;

protected:
	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (o == g_editor && isShown())
		{
			if (e->type() == QEvent::Resize || e->type() == QEvent::Show)
				place();
			else if (e->type() == QEvent::FocusIn)
				nplx::post([] {
					if (isShown() && g_editor && g_editor->hasFocus())
						g_viewer->focusQuery();
				});
		}
		return QObject::eventFilter(o, e);
	}

public:
	static void place()
	{
		g_viewer->setGeometry(g_editor->rect());
		g_viewer->raise();
	}
};
QPointer<Placer> g_placer;

void returnToEditor()
{
	++g_generation;
	if (!g_viewer)
		return;
	const bool focused = g_viewer->isAncestorOf(QApplication::focusWidget());
	g_viewer->hide();
	host().setMenuCheck(g_items[kToggle], false);
	if (focused && g_editor)
		g_editor->setFocus();
}

void activateSshTab(const QString& uri, const QString& title);

QString pluginDir() // where ssh_agent.py is
{
	Dl_info info {};
	return dladdr(reinterpret_cast<const void*>(&g_generation), &info) && info.dli_fname ? QFileInfo(QFile::decodeName(info.dli_fname)).absolutePath() : QString();
}

void setLanguage()
{
	char file[256] {};
	host().npp(NPPM_GETNATIVELANGFILENAME, sizeof(file), reinterpret_cast<LPARAM>(file));
	g_viewer->setChinese(QByteArray(file).toLower().contains("chinese"));
}

void show()
{
	auto* view = static_cast<QWidget*>(host().currentView());
	if (!g_viewer)
	{
		g_viewer = new logram::Viewer(QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/LogRAM.Npp.json"), pluginDir());
		g_viewer->hideRequested = returnToEditor;
		g_viewer->sshOpened = activateSshTab;
		g_viewer->hide();
		setLanguage();
	}
	if (!g_placer)
		g_placer = new Placer(g_viewer);
	if (g_editor != view)
	{
		if (g_editor)
			g_editor->removeEventFilter(g_placer);
		g_editor = view;
		view->installEventFilter(g_placer);
		g_viewer->hide();
		g_viewer->setParent(view);
	}
	const bool focused = view->hasFocus();
	Placer::place();
	g_viewer->show();
	g_buffer = currentBuffer();
	host().setMenuCheck(g_items[kToggle], true);
	if (focused)
		g_viewer->focusQuery();
}

QString pathOf(UINT_PTR buffer) { return QString::fromStdString(host().pathOfBuffer(buffer)); }

void openCurrent()
{
	++g_generation;
	const UINT_PTR buffer = currentBuffer();
	const auto it = g_routed.find(buffer);
	QString target;
	if (it != g_routed.end() && it->second.startsWith(QLatin1String("ssh://")))
		target = it->second;
	else
	{
		target = pathOf(buffer);
		if (!QFileInfo(target).isFile())
		{
			nplx::messageBox("LogRAM", "The current document must be saved before opening its on-disk content in LogRAM.", true);
			return;
		}
	}
	show();
	g_viewer->openPath(target);
}

void routeCurrent()
{
	const UINT_PTR buffer = currentBuffer();
	if (isShown() && g_editor && host().currentView() != static_cast<NppHandle>(g_editor.data()))
	{
		// the other view got the focus: the log stays, unless that view shows a log too
		const QString p = pathOf(buffer);
		if (!p.endsWith(QLatin1String(".log"), Qt::CaseInsensitive) && g_routed.count(buffer) == 0)
			return;
	}
	const auto it = g_routed.find(buffer);
	if (it != g_routed.end() && it->second.startsWith(QLatin1String("ssh://")))
		return openCurrent();
	const QString path = pathOf(buffer);
	// unsaved text of the last session, or typed since, is never covered
	if (g_restored.count(buffer) || host().sci(SCI_GETMODIFY) || !path.endsWith(QLatin1String(".log"), Qt::CaseInsensitive) || !QFileInfo(path).isFile())
	{
		if (isShown())
			returnToEditor();
		return;
	}
	g_routed[buffer] = path;
	openCurrent();
}

void routeSoon()
{
	const int generation = g_generation;
	const UINT_PTR buffer = currentBuffer();
	nplx::post([generation, buffer] {
		if (g_ready && generation == g_generation && buffer == currentBuffer())
			routeCurrent();
	});
}

void activateSshTab(const QString& uri, const QString& title)
{
	for (const auto& [id, path] : g_routed)
		if (path == uri)
		{
			const LRESULT pos = host().npp(NPPM_GETPOSFROMBUFFERID, id, 0);
			if (pos != -1)
				host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>((pos >> 30) & 3), pos & 0x3FFFFFFF);
			return routeCurrent();
		}
	UINT_PTR buffer = currentBuffer();
	const bool reuse = !g_routed.count(buffer) && !g_restored.count(buffer) && !QFileInfo::exists(pathOf(buffer))
		&& host().sci(SCI_GETLENGTH) == 0 && !host().sci(SCI_GETMODIFY);
	if (!reuse)
	{
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		buffer = currentBuffer();
	}
	host().npp(NPPM_SETUNTITLEDNAME_UTF8, buffer, reinterpret_cast<LPARAM>(title.toUtf8().constData()));
	host().sci(SCI_SETREADONLY, 1); // a remote view: there is nothing to save here
	g_routed[buffer] = uri;
	routeCurrent();
}

// ---- commands ----

void toggle()
{
	++g_generation;
	if (isShown())
		returnToEditor();
	else
	{
		show();
		g_viewer->focusQuery();
	}
}

void openLog() { host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_OPEN); }

void openSsh()
{
	++g_generation;
	const bool visible = isShown();
	show();
	g_viewer->openSsh(!visible);
}

void closeLogs()
{
	if (g_viewer)
		g_viewer->closeAll();
}

void destroyViewer()
{
	if (g_editor && g_placer)
		g_editor->removeEventFilter(g_placer);
	g_editor.clear();
	delete g_viewer.data();
}

void restart()
{
	const bool visible = isShown();
	const UINT_PTR buffer = g_buffer;
	destroyViewer();
	if (!visible)
		return;
	if (buffer == currentBuffer() && (g_routed.count(buffer) || QFileInfo(pathOf(buffer)).isFile()))
		openCurrent();
	else
		show();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO,
		"Read-only large-log viewer, multicore search, and SSH remote Linux log browsing. MIT license.\n"
		".log files automatically open in LogRAM.\nThe current saved file command reads the disk file, not unsaved edits.\n\n"
		"Ctrl+F: Search   Ctrl+G: Go to line   F3 / Shift+F3: Results\nUTF-8 / GBK; in(error,warning);notin(retry); SSH remote logs");
}

const bool g_init = [] {
	const std::pair<const char*, PFUNCPLUGINCMD> items[kItemCount] = { { "Toggle LogRAM workspace", toggle }, { "Open log...", openLog },
		{ "Open SSH log...", openSsh }, { "Open current saved file", openCurrent }, { "Return to NotePadLX", returnToEditor },
		{ "Close all logs / release memory", closeLogs }, { "Restart LogRAM worker", restart }, { "About", about } };
	for (int i = 0; i < kItemCount; ++i)
	{
		nplx::setItemName(g_items[i], items[i].first);
		g_items[i]._pFunc = items[i].second;
	}
	g_items[kToggle]._pShKey = &g_shortcut;
	return true;
}();

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			g_ready = true;
			routeSoon();
			break;
		case NPPN_SNAPSHOTDIRTYFILELOADED:
			g_restored.insert(n->nmhdr.idFrom);
			break;
		case NPPN_FILEOPENED:
		case NPPN_BUFFERACTIVATED:
			if (g_ready)
				routeSoon();
			break;
		case NPPN_FILECLOSED:
		{
			g_restored.erase(n->nmhdr.idFrom);
			const auto it = g_routed.find(n->nmhdr.idFrom);
			if (it != g_routed.end())
			{
				if (g_viewer)
					g_viewer->closePath(it->second);
				g_routed.erase(it);
			}
			break;
		}
		case NPPN_NATIVELANGCHANGED:
			if (g_viewer)
				setLanguage();
			break;
		case NPPN_SHUTDOWN:
			g_ready = false;
			destroyViewer();
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return 1; }
}

NPLX_PLUGIN_ENTRY_POINTS("LogRAM", g_items, kItemCount, onNotify, onMessage)
