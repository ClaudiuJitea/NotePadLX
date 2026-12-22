// NMD - Modern Markdown Viewer (https://github.com/VioletTape/notepad_md_plugin), Copyright (c) 2026 VioletTape.
// MIT License (LICENSE).
//
// NPLX: ported to NotePadLX (Linux). The preview is a NotePadLX panel (dockable, or floating like upstream's window)
// with the Qt Markdown renderer (nplx::MarkdownPreview: CommonMark and GitHub Flavored Markdown, YAML front matter as
// a table) in place of WebView2 with marked.js; Shiki highlighting, Mermaid and KaTeX need a browser engine and are not
// part of the port (their blocks show as code). The preview follows the editor as it is typed and scrolled, and
// scrolling the preview moves the editor (both directions, as upstream).

#include <QApplication>
#include <QScrollBar>
#include <QTimer>

#include <dlfcn.h>

#include <string>

#include "MarkdownPreview.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	FuncItem funcItem[1];
	nplx::MarkdownPreview* g_preview = nullptr;
	bool g_visible = false;
	bool g_syncing = false; // a scroll made by the sync itself

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		std::string p = info.dli_fname;
		return p.substr(0, p.find_last_of('/'));
	}

	QString currentDir()
	{
		const std::string path = nplx::host().currentPath();
		const size_t slash = path.find_last_of('/');
		return slash == std::string::npos ? QString() : QString::fromStdString(path.substr(0, slash));
	}

	void syncScrollFromEditor()
	{
		if (!g_preview || !g_visible || g_syncing)
			return;
		const nplx::Host& h = nplx::host();
		const double lines = static_cast<double>(h.sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(h.sci(SCI_GETLINECOUNT))));
		const double onScreen = static_cast<double>(h.sci(SCI_LINESONSCREEN));
		const double first = static_cast<double>(h.sci(SCI_GETFIRSTVISIBLELINE));
		const double range = lines - onScreen;
		g_syncing = true;
		g_preview->scrollToFraction(range > 0 ? first / range : 0.0);
		g_syncing = false;
	}

	void syncScrollFromPreview(int value)
	{
		if (!g_preview || g_syncing)
			return;
		QScrollBar* bar = g_preview->verticalScrollBar();
		if (bar->maximum() <= 0)
			return;
		const nplx::Host& h = nplx::host();
		const double lines = static_cast<double>(h.sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(h.sci(SCI_GETLINECOUNT))));
		const double range = lines - static_cast<double>(h.sci(SCI_LINESONSCREEN));
		if (range <= 0)
			return;
		g_syncing = true;
		h.sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(static_cast<double>(value) / bar->maximum() * range + 0.5));
		g_syncing = false;
	}

	void render()
	{
		if (!g_preview || !g_visible)
			return;
		g_syncing = true;
		g_preview->setMarkdownText(QString::fromStdString(nplx::host().text()), currentDir());
		g_syncing = false;
		syncScrollFromEditor();
	}

	QTimer* renderTimer()
	{
		static QTimer* t = nullptr;
		if (!t)
		{
			t = new QTimer(qApp);
			t->setSingleShot(true);
			t->setInterval(250); // while typing, one update after a pause
			QObject::connect(t, &QTimer::timeout, t, render);
		}
		return t;
	}

	class Panel : public nplx::MarkdownPreview
	{
	public:
		Panel()
		{
			connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [](int v) { syncScrollFromPreview(v); });
		}

	protected:
		void showEvent(QShowEvent* e) override
		{
			nplx::MarkdownPreview::showEvent(e);
			g_visible = true;
			nplx::host().setMenuCheck(funcItem[0], true);
			::render();
		}
		void hideEvent(QHideEvent* e) override
		{
			nplx::MarkdownPreview::hideEvent(e);
			g_visible = false;
			nplx::host().setMenuCheck(funcItem[0], false);
		}
	};

	void CmdTogglePreview()
	{
		if (!g_preview)
		{
			g_preview = new Panel;
			static DockedWidgetData data;
			static const std::string icon = pluginDir() + "/nmd.png";
			data.hClient = g_preview;
			data.pszName = "Markdown Preview";
			data.dlgID = 0;
			data.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
			data.pszIconTab = icon.c_str();
			data.pszModuleName = "ModernMarkdownViewer.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
			nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_preview));
			return;
		}
		nplx::host().npp(g_visible ? NPPM_DMMHIDE : NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_preview));
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Toggle Preview");
			funcItem[0]._pFunc = CmdTogglePreview;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_TBMODIFICATION:
			{
				static const std::string icon = pluginDir() + "/nmd.png";
				toolbarIconsWithDarkMode tbIcons{ nullptr, icon.c_str(), icon.c_str() };
				nplx::host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, funcItem[0]._cmdID, reinterpret_cast<LPARAM>(&tbIcons));
				break;
			}
			case NPPN_BUFFERACTIVATED:
				render();
				break;
			case SCN_MODIFIED:
				if (g_visible && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
					&& n->nmhdr.hwndFrom == nplx::host().currentView())
					renderTimer()->start();
				break;
			case SCN_UPDATEUI:
				if (n->updated & SC_UPDATE_V_SCROLL)
					syncScrollFromEditor();
				break;
			case NPPN_SHUTDOWN:
				g_preview = nullptr; // NotePadLX owns the docked widget
				g_visible = false;
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return FALSE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NMD - Markdown Preview", funcItem, 1, notify, message)

// for the tests: the preview widget
NPLX_PLUGIN_EXPORT void* nplxMarkdownPreviewWidget() { return static_cast<QWidget*>(g_preview); }
