// NppFTP for NotePadLX: the plugin. GPL v3 or later.
// After NppFTP 0.30.23 by Harry, Ashish Kulkarni and contributors (https://github.com/ashkulz/NppFTP), GPL v3.
//
// NPLX: a rewrite with Qt that keeps the menus, the dialogs, the texts and the files of the original (NppFTP.xml with
//       its encrypted passwords, Certificates.xml, known_hosts, the Cache folder), so a Windows configuration works.
// NPLX: FTP, FTPES and FTPS use Qt's sockets; SFTP uses the system's ssh program (see FtpClient.cpp, SftpClient.cpp).
// NPLX: a saved file is matched with the cache maps of the profiles, not with a "user@host" in its path; saving a
//       cached file connects to its server when there is no connection, like in the original.
// NPLX: a remote file can't be dragged out of the tree (the original has that switched off too).

#include "Crypt.h"
#include "Dialogs.h"
#include "FtpWindow.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include <QEvent>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QPointer>

using namespace nppftp;
using nplx::host;

namespace
{
enum { CmdShow, CmdFocus, CmdAbout, CmdUpload, CmdCount };
FuncItem funcItem[CmdCount];
constexpr int kOutputPanel = 99; // like the original: no menu command

struct Plugin
{
	Settings settings;
	QPointer<FtpWindow> window;
	QPointer<QPlainTextEdit> output;
	QByteArray info = "Disconnected";
	DockedWidgetData dock, outputDock;
	bool ready = false, wanted = false;
};
Plugin& plugin()
{
	static Plugin p;
	return p;
}

void showPanel(QWidget* w, bool show) { host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(w)); }

class VisibilityWatch : public QObject // the user may close the panels with their own buttons
{
	bool eventFilter(QObject* o, QEvent* e) override
	{
		Plugin& p = plugin();
		if (o == p.output && p.window && (e->type() == QEvent::Show || e->type() == QEvent::Hide) && !_ignore)
			p.window->outputVisible(e->type() == QEvent::Show);
		return false;
	}

public:
	bool _ignore = false;
};
VisibilityWatch* watch = nullptr;

void showWindow(bool show)
{
	Plugin& p = plugin();
	showPanel(p.window, show);
	host().setMenuCheck(funcItem[CmdShow], show);
	if (p.settings.outputShown)
	{
		watch->_ignore = true; // it goes and comes with the main panel
		showPanel(p.output, show);
		watch->_ignore = false;
	}
}

void create()
{
	Plugin& p = plugin();
	if (p.window)
		return;
	p.settings.load(QString::fromStdString(host().pluginsConfigDir()), [](bool again) {
		QString pass;
		if (!askText(nullptr, QStringLiteral("NppFTP: Master password required"),
				again ? QStringLiteral("Wrong password.\nPlease enter master password") : QStringLiteral("Please enter master password"), pass, true))
			return QString();
		return pass.isEmpty() ? QStringLiteral("") : pass;
	}, [] {
		nplx::messageBox("NppFTP", "Incorrect password entered.\nThe passwords will most likely be corrupted and you have to reenter them", true);
	});
	auto* w = new FtpWindow(p.settings);
	p.window = w;
	p.output = w->output();
	w->currentFile = [] { return QString::fromStdString(host().currentPath()); };
	w->onOpen = [](const QString& file) { host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(file.toUtf8().constData())); };
	w->onOutput = [](bool on) { showPanel(plugin().output, on); };
	w->onNeedPanel = [] {
		if (!plugin().window->isVisible())
			showWindow(true);
		showPanel(plugin().output, true);
	};
	w->onInfo = [](const QString& text) {
		plugin().info = text.toUtf8();
		plugin().dock.pszAddInfo = plugin().info.constData();
		host().npp(NPPM_DMMUPDATEDISPINFO, 0, reinterpret_cast<LPARAM>(plugin().window.data()));
	};

	p.dock.hClient = w;
	p.dock.pszName = "NppFTP";
	p.dock.dlgID = CmdShow;
	p.dock.uMask = DWS_DF_CONT_RIGHT | DWS_ADDINFO;
	p.dock.pszAddInfo = p.info.constData();
	p.dock.pszModuleName = "NppFTP.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&p.dock));

	p.outputDock.hClient = p.output;
	p.outputDock.pszName = "NppFTP";
	p.outputDock.dlgID = kOutputPanel;
	p.outputDock.uMask = DWS_DF_CONT_BOTTOM | DWS_ADDINFO;
	p.outputDock.pszAddInfo = "Output";
	p.outputDock.pszModuleName = "NppFTP.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&p.outputDock));
	watch = new VisibilityWatch;
	watch->setParent(w);
	p.output->installEventFilter(watch);
	w->outputVisible(p.settings.outputShown);
	w->updateToolbar();
}

void showCommand()
{
	Plugin& p = plugin();
	if (!p.ready) // the panel was open at the last exit
	{
		p.wanted = !p.wanted;
		return;
	}
	create();
	showWindow(!p.window->isVisible());
}

void focusCommand()
{
	if (!plugin().ready)
		return;
	create();
	if (!plugin().window->isVisible())
		showWindow(true);
	plugin().window->focusTree();
}

void aboutCommand() { nplx::showAbout(NPLX_PORT_INFO, "SFTP uses the OpenSSH client of the system (ssh)."); }

void uploadCommand()
{
	if (plugin().window)
		plugin().window->uploadCurrentFile();
}

void notify(SCNotification* n)
{
	Plugin& p = plugin();
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			p.ready = true;
			nplx::post([] { // with a configuration, saved files may have to be uploaded: load it now, like the original
				if (QFileInfo::exists(QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/NppFTP/NppFTP.xml")))
					create();
				if (plugin().wanted)
					showCommand();
			});
			break;
		case NPPN_FILESAVED:
		{
			const QString file = QString::fromStdString(host().pathOfBuffer(n->nmhdr.idFrom));
			if (p.window)
				nplx::post([file] {
					if (plugin().window)
						plugin().window->fileSaved(file);
				});
			break;
		}
		case NPPN_BUFFERACTIVATED:
			if (p.window)
				p.window->updateToolbar();
			break;
		case NPPN_SHUTDOWN:
			if (p.window)
				p.window->shutDown();
			break;
		default:
			break;
	}
}

LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }

const bool initialized = [] {
	const std::pair<const char*, PFUNCPLUGINCMD> items[CmdCount] = { { "Show NppFTP Window", showCommand }, { "Focus NppFTP Window", focusCommand },
		{ "About NppFTP", aboutCommand }, { "Upload Current File", uploadCommand } };
	for (int i = 0; i < CmdCount; ++i)
	{
		nplx::setItemName(funcItem[i], items[i].first);
		funcItem[i]._pFunc = items[i].second;
	}
	return true;
}();
}

NPLX_PLUGIN_ENTRY_POINTS("NppFTP", funcItem, CmdCount, notify, message)
