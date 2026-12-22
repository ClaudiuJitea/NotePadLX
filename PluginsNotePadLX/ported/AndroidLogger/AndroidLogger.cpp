/*
  AndroidLogger: Android Logger plugin for Notepad++
  Copyright (C) 2015 Simbaba at Najing <zhaoxi.du@gmail.com>

  This program is free software; you can redistribute it and/or
  modify it under the terms of the GNU General Public License
  as published by the Free Software Foundation; either version 2
  of the License, or (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.
*/
// AndroidLogger for NotePadLX: upstream Source/Plugin.cpp and its device clients on the NotePadLX plugin kit.
//
// NPLX: upstream talks to the adb server over its own socket client (Socket.cpp, DeviceBase.cpp: the host:transport,
// shell:, sync: and framebuffer: services, and the monkey port for MonkeyRunner). Here the adb program (on the PATH,
// or the one set in Settings) does that, run by QProcess:
//  - App Log, Radio Log, Android Shell: "adb shell" fed with upstream's commands (logcat -v time TAG:LEVEL *:S,
//    logcat -b radio -v time *:LEVEL, or the "> command" lines at the top of the document); the output is appended
//    to the document that started it while it is the current one, as upstream, "---- exit ----" at the end, at most
//    200000 lines. The item stays checked while it runs; choosing it again stops it.
//  - Capture: "adb exec-out screencap -p", saved as device.png in the working directory (upstream: device.bmp from
//    the framebuffer) and opened when AutoShowCapture is set.
//  - Filer: the dockable file browser of the device (/sdcard/, /storage/, Up, Refresh, Read, Detail, Push, Pull,
//    Delete), on "adb shell ls -la", "adb pull", "adb push" and "rm -rf".
//  - MonkeyRunner (beta): the PRESS / TOUCH / TYPE / WAIT lines of the document (MonkeyRunner's recorder format) as
//    "input keyevent", "input tap" and "input text" commands (upstream sent "press", "tap" and "type" to monkey).
// The logcat lexer is LogLexer.cpp; its styles and keywords are AndroidLogger.xml. Settings: AndroidLogger.ini,
// section [AndroidLogger]: WorkingDirectory, LogcatLevel, LogcatTag, AutoShowCapture (and Adb, the adb program).

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "menuCmdID.h"
#include "PluginDockingQt.h"

namespace
{
	using nplx::host;

	const char* const PLUGIN_NAME = "AndroidLogger";
	constexpr int MAX_LOG_LINES = 200000;

	enum
	{
		M_APP_LOG, M_RADIO_LOG, M_SHELL, M_CAPTURE, M_FILER, M_SETTINGS, M_ABOUT, M_UPDATE, M_MONKEY, MAX_MENU_ITEMS
	};
	FuncItem g_menuFuncs[MAX_MENU_ITEMS];

	struct PluginSettings
	{
		QString workingDirectory;
		QString logcatLevel = QStringLiteral("V");
		QString logcatTag = QStringLiteral("*");
		bool autoShowCapture = true;
		QString adb = QStringLiteral("adb");
	} g_pluginSettings;

	bool isValidLevel(const QString& l)
	{
		return !l.isEmpty() && QStringLiteral("VDIWE").contains(l[0]);
	}

	void loadSettings()
	{
		nplx::Settings ini("AndroidLogger");
		ini.load();
		g_pluginSettings.workingDirectory = QString::fromStdString(ini.get(PLUGIN_NAME, "WorkingDirectory", (QDir::homePath() + QStringLiteral("/AndroidLogger")).toStdString()));
		g_pluginSettings.logcatLevel = QString::fromStdString(ini.get(PLUGIN_NAME, "LogcatLevel", "V")).left(1);
		g_pluginSettings.logcatTag = QString::fromStdString(ini.get(PLUGIN_NAME, "LogcatTag", "*")).left(63);
		g_pluginSettings.autoShowCapture = ini.getInt(PLUGIN_NAME, "AutoShowCapture", 1) != 0;
		g_pluginSettings.adb = QString::fromStdString(ini.get(PLUGIN_NAME, "Adb", "adb"));
		if (g_pluginSettings.adb.trimmed().isEmpty())
			g_pluginSettings.adb = QStringLiteral("adb");
	}

	void saveSettings()
	{
		nplx::Settings ini("AndroidLogger");
		ini.load();
		ini.set(PLUGIN_NAME, "WorkingDirectory", g_pluginSettings.workingDirectory.toStdString());
		ini.set(PLUGIN_NAME, "LogcatLevel", g_pluginSettings.logcatLevel.toStdString());
		ini.set(PLUGIN_NAME, "LogcatTag", g_pluginSettings.logcatTag.toStdString());
		ini.setInt(PLUGIN_NAME, "AutoShowCapture", g_pluginSettings.autoShowCapture ? 1 : 0);
		ini.set(PLUGIN_NAME, "Adb", g_pluginSettings.adb.toStdString());
		ini.save();
	}

	QString workingDirectory()
	{
		QDir().mkpath(g_pluginSettings.workingDirectory);
		return g_pluginSettings.workingDirectory;
	}

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sci(m, w, l); }
	UINT_PTR currentBufferId() { return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)); }

	// ---- the lexer (upstream: tryApplyLexer, hideFoldMargin)
	int logLangType()
	{
		for (int i = 0; i < 30; ++i)
		{
			char name[64] = {};
			host().npp(NPPM_GETLANGUAGENAME_UTF8, static_cast<WPARAM>(L_EXTERNAL + i), reinterpret_cast<LPARAM>(name));
			if (std::strcmp(name, PLUGIN_NAME) == 0)
				return L_EXTERNAL + i;
		}
		return -1;
	}

	void hideFoldMargin()
	{
		host().sciOn(host().data()._scintillaMainHandle, SCI_SETMARGINWIDTHN, 2, 0);
		host().sciOn(host().data()._scintillaSecondHandle, SCI_SETMARGINWIDTHN, 2, 0);
	}

	void tryApplyLexer()
	{
		const int lang = logLangType();
		if (lang >= 0 && host().npp(NPPM_GETCURRENTLANGTYPE) != lang)
			host().npp(NPPM_SETCURRENTLANGTYPE, 0, lang);
		hideFoldMargin();
	}

	// ---- adb
	QStringList adbProgram()
	{
		return QProcess::splitCommand(g_pluginSettings.adb);
	}

	QProcess* startAdb(const QStringList& args, QObject* parent)
	{
		QStringList cmd = adbProgram();
		auto* p = new QProcess(parent);
		p->setProgram(cmd.takeFirst());
		p->setArguments(cmd + args);
		return p;
	}

	// synchronous, for the short commands of the filer (ls, rm, pull, push)
	bool runAdb(const QStringList& args, QByteArray* out, QString* error, int timeoutMs = 60000)
	{
		QProcess p;
		QStringList cmd = adbProgram();
		p.setProgram(cmd.takeFirst());
		p.setArguments(cmd + args);
		p.start();
		if (!p.waitForStarted(5000))
		{
			if (error)
				*error = QStringLiteral("adb could not be started (%1). Install the Android platform tools or set the adb program in Settings.").arg(p.program());
			return false;
		}
		p.closeWriteChannel();
		if (!p.waitForFinished(timeoutMs))
		{
			p.kill();
			if (error)
				*error = QStringLiteral("adb did not answer.");
			return false;
		}
		if (out)
			*out = p.readAllStandardOutput();
		if (p.exitCode() != 0)
		{
			if (error)
				*error = QString::fromUtf8(p.readAllStandardError()).trimmed();
			return false;
		}
		return true;
	}

	// ---- the shell client (upstream AndroidShell: the output streamed to the document that started it)
	class Shell : public QObject
	{
	public:
		bool running() const { return _proc != nullptr; }

		bool start(const std::vector<std::string>& cmds, int menuIndex)
		{
			stop();
			_buffer = currentBufferId();
			_menu = menuIndex;
			_lines = 0;
			_pending.clear();
			_proc = startAdb({ QStringLiteral("shell") }, this);
			_proc->setProcessChannelMode(QProcess::MergedChannels);
			connect(_proc, &QProcess::readyRead, this, [this] { read(); });
			connect(_proc, &QProcess::finished, this, [this] { exited(); });
			_proc->start();
			if (!_proc->waitForStarted(5000))
			{
				const QString prog = _proc->program();
				delete _proc;
				_proc = nullptr;
				nplx::messageBox(PLUGIN_NAME,
					QStringLiteral("adb could not be started (%1).\nInstall the Android platform tools or set the adb program in Settings.").arg(prog).toStdString(), true);
				return false;
			}
			for (const std::string& c : cmds)
				_proc->write(QByteArray::fromStdString(c) + '\n');
			_proc->write("exit\n");
			host().setMenuCheck(g_menuFuncs[_menu], true);
			_flush.setInterval(50);
			connect(&_flush, &QTimer::timeout, this, [this] { flush(); }, Qt::UniqueConnection);
			_flush.start();
			return true;
		}

		void stop()
		{
			if (!_proc)
				return;
			QProcess* p = _proc;
			_proc = nullptr;
			p->disconnect(this);
			p->kill();
			p->waitForFinished(2000);
			p->deleteLater();
			flush();
			append("\n---- exit ----");
			_flush.stop();
			uncheck();
		}

		int menu() const { return _menu; }

	private:
		void read()
		{
			if (!_proc)
				return;
			QByteArray data = _proc->readAll();
			data.replace("\r\r\n", "\n"); // upstream's \r\r\n fix
			data.replace("\r\n", "\n");
			_lines += static_cast<int>(data.count('\n'));
			_pending += data;
			if (_lines > MAX_LOG_LINES) // too many lines!
				QTimer::singleShot(0, this, [this] { stop(); });
		}

		void flush()
		{
			if (_pending.isEmpty())
				return;
			if (!append(_pending.toStdString()))
			{
				// the document is not the current one any more: upstream stops
				_pending.clear();
				QTimer::singleShot(0, this, [this] { stop(); });
				return;
			}
			_pending.clear();
		}

		bool append(const std::string& log)
		{
			if (log.empty())
				return true;
			if (currentBufferId() != _buffer)
				return false;
			sci(SCI_APPENDTEXT, log.size(), reinterpret_cast<LPARAM>(log.data()));
			sci(SCI_SCROLLTOEND);
			return true;
		}

		void exited()
		{
			if (!_proc)
				return;
			read();
			QProcess* p = _proc;
			_proc = nullptr;
			p->deleteLater();
			flush();
			append("\n---- exit ----");
			_flush.stop();
			uncheck();
		}

		void uncheck()
		{
			host().setMenuCheck(g_menuFuncs[M_APP_LOG], false);
			host().setMenuCheck(g_menuFuncs[M_RADIO_LOG], false);
			host().setMenuCheck(g_menuFuncs[M_SHELL], false);
		}

		QPointer<QProcess> _proc;
		QByteArray _pending;
		QTimer _flush;
		UINT_PTR _buffer = 0;
		int _menu = M_SHELL;
		int _lines = 0;
	};

	Shell& shell()
	{
		static Shell* s = new Shell;
		return *s;
	}

	bool toggleShell(int menuIndex, const std::vector<std::string>& cmds)
	{
		if (shell().running())
		{
			const bool same = shell().menu() == menuIndex;
			shell().stop();
			if (same)
				return false;
		}
		return shell().start(cmds, menuIndex);
	}

	// main & system: logcat -v time TAG:E *:S
	void onMenuLogApp()
	{
		if (shell().running() && shell().menu() == M_APP_LOG)
		{
			shell().stop();
			return;
		}
		tryApplyLexer();
		std::string cmd = "logcat -v time ";
		if (isValidLevel(g_pluginSettings.logcatLevel))
		{
			const QString tag = g_pluginSettings.logcatTag.isEmpty() ? QStringLiteral("*") : g_pluginSettings.logcatTag;
			cmd += tag.toStdString() + ":" + g_pluginSettings.logcatLevel.toStdString();
			if (tag[0] != QLatin1Char('*'))
				cmd += " *:S";
		}
		toggleShell(M_APP_LOG, { cmd });
	}

	// radio
	void onMenuLogRadio()
	{
		if (shell().running() && shell().menu() == M_RADIO_LOG)
		{
			shell().stop();
			return;
		}
		tryApplyLexer();
		std::string cmd = "logcat -b radio -v time ";
		if (isValidLevel(g_pluginSettings.logcatLevel))
			cmd += "*:" + g_pluginSettings.logcatLevel.toStdString();
		toggleShell(M_RADIO_LOG, { cmd });
	}

	// all the shell commands line by line, until an invalid line: commands start with '>', '#' is a comment, empty
	// lines are skipped
	std::vector<std::string> getCurAllAdbCmds()
	{
		std::vector<std::string> cmds;
		const LRESULT lines = sci(SCI_GETLINECOUNT);
		for (LRESULT i = 0; i < lines; ++i)
		{
			std::string line = host().lineText(static_cast<intptr_t>(i));
			if (line.empty())
				break;
			if (line[0] == '>')
			{
				while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
					line.pop_back();
				if (line.find("logcat") != std::string::npos)
					tryApplyLexer();
				cmds.push_back(line.substr(1));
			}
			else if (line[0] == '#' || line[0] == '\r' || line[0] == '\n')
				continue;
			else
				break;
		}
		return cmds;
	}

	void onMenuAdbCmd()
	{
		if (shell().running() && shell().menu() == M_SHELL)
		{
			shell().stop();
			return;
		}
		const std::vector<std::string> cmds = getCurAllAdbCmds();
		if (cmds.empty())
		{
			nplx::messageBox(PLUGIN_NAME, "Write the shell commands at the top of the document, one per line, each after a '>':\n\n> getprop ro.product.model\n> logcat -d\n\n('#' starts a comment.)");
			return;
		}
		toggleShell(M_SHELL, cmds);
	}

	// ---- capture (upstream AndroidCapture: the framebuffer as device.bmp)
	void onMenuCapture()
	{
		QByteArray png;
		QString error;
		QApplication::setOverrideCursor(Qt::WaitCursor);
		const bool ok = runAdb({ QStringLiteral("exec-out"), QStringLiteral("screencap"), QStringLiteral("-p") }, &png, &error, 30000);
		QApplication::restoreOverrideCursor();
		if (!ok || !png.startsWith("\x89PNG"))
		{
			nplx::messageBox(PLUGIN_NAME, ("The screen could not be captured.\n" + (error.isEmpty() ? QStringLiteral("Is a device connected?") : error)).toStdString(), true);
			return;
		}
		const QString capture = workingDirectory() + QStringLiteral("/device.png");
		QFile f(capture);
		if (!f.open(QIODevice::WriteOnly) || f.write(png) != png.size())
		{
			nplx::messageBox(PLUGIN_NAME, "The capture could not be saved to " + capture.toStdString(), true);
			return;
		}
		f.close();
		host().setStatus(("AndroidLogger: screen saved to " + capture).toStdString());
		if (g_pluginSettings.autoShowCapture)
			QDesktopServices::openUrl(QUrl::fromLocalFile(capture));
	}

	// ---- monkey (upstream AndroidMonkey: getMonkeyCmd)
	QString between(const QString& s, const QString& key, int skip, QChar end)
	{
		const qsizetype k = s.indexOf(key);
		if (k < 0)
			return {};
		const qsizetype a = k + key.size() + skip;
		const qsizetype b = s.indexOf(end, a);
		return b < 0 ? s.mid(a).trimmed() : s.mid(a, b - a).trimmed();
	}

	void onMenuMonkeyRunner()
	{
		std::vector<std::string> cmds;
		const LRESULT lines = sci(SCI_GETLINECOUNT);
		for (LRESULT i = 0; i < lines; ++i)
		{
			const QString line = QString::fromStdString(host().lineText(static_cast<intptr_t>(i))).trimmed();
			if (line.startsWith(QLatin1String("PRESS")))
			{
				// PRESS|{'name':'KEYCODE_HOME','type':'downAndUp',}
				const QString name = between(line, QStringLiteral("name"), 3, QLatin1Char('\''));
				if (!name.isEmpty())
					cmds.push_back(("input keyevent " + name).toStdString());
			}
			else if (line.startsWith(QLatin1String("TOUCH")))
			{
				// TOUCH|{'x':100,'y':200,'type':'downAndUp',}
				const QString x = between(line, QStringLiteral("'x'"), 1, QLatin1Char(','));
				const QString y = between(line, QStringLiteral("'y'"), 1, QLatin1Char(','));
				if (!x.isEmpty() && !y.isEmpty())
					cmds.push_back(("input tap " + x + " " + y).toStdString());
			}
			else if (line.startsWith(QLatin1String("TYPE")))
			{
				// TYPE|{'message':'hello',}
				QString msg = between(line, QStringLiteral("message"), 3, QLatin1Char('\''));
				msg.replace(QLatin1Char(' '), QStringLiteral("%s"));
				cmds.push_back(("input text '" + msg.replace(QLatin1Char('\''), QStringLiteral("'\\''")) + "'").toStdString());
			}
			else if (line.startsWith(QLatin1String("WAIT")))
			{
				// WAIT|{'seconds':1.0,}
				const double s = between(line, QStringLiteral("seconds"), 2, QLatin1Char(',')).toDouble();
				if (s > 0)
					cmds.push_back("sleep " + QString::number(s, 'f', 1).toStdString());
			}
			// DRAG: not supported (as upstream)
		}
		if (cmds.empty())
		{
			nplx::messageBox(PLUGIN_NAME, "No MonkeyRunner commands (PRESS, TOUCH, TYPE, WAIT) in the document.");
			return;
		}
		std::string script;
		for (const std::string& c : cmds)
			script += c + "; ";
		QString error;
		QApplication::setOverrideCursor(Qt::WaitCursor);
		const bool ok = runAdb({ QStringLiteral("shell"), QString::fromStdString(script) }, nullptr, &error, 600000);
		QApplication::restoreOverrideCursor();
		if (!ok)
			nplx::messageBox(PLUGIN_NAME, "MonkeyRunner: " + error.toStdString(), true);
	}

	// ---- the filer (upstream FilerPanel / AndroidFiler / AndroidFile)
	struct FileEntry
	{
		QString name, perm, size, date, detail;
		bool dir = false, link = false;
	};

	QString shellQuote(const QString& s)
	{
		QString q = s;
		q.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
		return QLatin1Char('\'') + q + QLatin1Char('\'');
	}

	std::vector<FileEntry> parseLs(const QString& out)
	{
		std::vector<FileEntry> files;
		// toybox: drwxrwx--x  4 root sdcard_rw 4096 2024-01-01 12:00 name; old toolbox: drwxr-xr-x root root 2024-01-01 12:00 name
		static const QRegularExpression re(QStringLiteral("^([-dlcbps][-rwxsStT]{9}\\S*)\\s+(.*?)\\s*(\\d+)?\\s+(\\d{4}-\\d{2}-\\d{2}\\s+\\d{2}:\\d{2})\\s+(.+)$"));
		for (const QString& raw : out.split(QLatin1Char('\n')))
		{
			const QString line = raw.trimmed();
			const auto m = re.match(line);
			if (!m.hasMatch())
				continue;
			FileEntry e;
			e.perm = m.captured(1);
			e.size = m.captured(3);
			e.date = m.captured(4);
			e.name = m.captured(5);
			e.detail = line;
			e.dir = e.perm.startsWith(QLatin1Char('d'));
			e.link = e.perm.startsWith(QLatin1Char('l'));
			if (e.link)
			{
				const qsizetype arrow = e.name.indexOf(QStringLiteral(" -> "));
				if (arrow > 0)
				{
					e.dir = !e.name.mid(arrow + 4).contains(QLatin1Char('.'));
					e.name = e.name.left(arrow);
				}
			}
			if (e.name == QLatin1String(".") || e.name == QLatin1String(".."))
				continue;
			files.push_back(e);
		}
		std::sort(files.begin(), files.end(), [](const FileEntry& a, const FileEntry& b) {
			if (a.dir != b.dir)
				return a.dir;
			return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
		});
		return files;
	}

	class Filer : public QWidget
	{
	public:
		Filer()
		{
			setObjectName(QStringLiteral("AndroidLoggerFiler"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(2, 2, 2, 2);
			auto* bar = new QToolBar;
			auto* profile = new QToolButton;
			profile->setText(QStringLiteral("Go"));
			profile->setPopupMode(QToolButton::InstantPopup);
			auto* menu = new QMenu(profile);
			menu->addAction(QStringLiteral("/sdcard/"), this, [this] { show(QStringLiteral("/sdcard/")); });
			menu->addAction(QStringLiteral("/storage/"), this, [this] { show(QStringLiteral("/storage/")); });
			menu->addAction(QStringLiteral("/"), this, [this] { show(QStringLiteral("/")); });
			profile->setMenu(menu);
			bar->addWidget(profile);
			bar->addAction(QStringLiteral("Up"), this, [this] { up(); });
			bar->addAction(QStringLiteral("Refresh"), this, [this] { show(_dir); });
			bar->addSeparator();
			bar->addAction(QStringLiteral("Read"), this, [this] { read(); });
			bar->addAction(QStringLiteral("Detail"), this, [this] { detail(); });
			bar->addAction(QStringLiteral("Push"), this, [this] { push(); });
			bar->addAction(QStringLiteral("Pull"), this, [this] { pull(); });
			bar->addAction(QStringLiteral("Delete"), this, [this] { remove(); });
			layout->addWidget(bar);
			path = new QLineEdit;
			path->setObjectName(QStringLiteral("filerPath"));
			layout->addWidget(path);
			list = new QTreeWidget;
			list->setObjectName(QStringLiteral("filerList"));
			list->setRootIsDecorated(false);
			list->setHeaderLabels({ QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Date"), QStringLiteral("Permission") });
			list->header()->setStretchLastSection(false);
			list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
			layout->addWidget(list, 1);
			status = new QLabel;
			layout->addWidget(status);
			connect(path, &QLineEdit::returnPressed, this, [this] {
				QString p = path->text().trimmed();
				if (!p.endsWith(QLatin1Char('/')))
					p += QLatin1Char('/');
				show(p);
			});
			connect(list, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* it) {
				const FileEntry* e = entry(it);
				if (e && e->dir)
					show(_dir + e->name + QLatin1Char('/'));
				else if (e)
					read();
			});
		}

		void show(const QString& dir)
		{
			QByteArray out;
			QString error;
			QApplication::setOverrideCursor(Qt::WaitCursor);
			const bool ok = runAdb({ QStringLiteral("shell"), QStringLiteral("ls -la ") + shellQuote(dir) }, &out, &error, 20000);
			QApplication::restoreOverrideCursor();
			if (!ok)
			{
				status->setText(error.isEmpty() ? QStringLiteral("No device.") : error);
				return;
			}
			_dir = dir;
			path->setText(dir);
			_files = parseLs(QString::fromUtf8(out));
			list->clear();
			for (size_t i = 0; i < _files.size(); ++i)
			{
				const FileEntry& e = _files[i];
				auto* it = new QTreeWidgetItem({ e.dir ? e.name + QLatin1Char('/') : e.name, e.size, e.date, e.perm });
				it->setData(0, Qt::UserRole, static_cast<int>(i));
				list->addTopLevelItem(it);
			}
			status->setText(QStringLiteral("%1 items").arg(_files.size()));
		}

		QString dir() const { return _dir; }

		QLineEdit* path;
		QTreeWidget* list;
		QLabel* status;

	private:
		const FileEntry* entry(QTreeWidgetItem* it) const
		{
			if (!it)
				return nullptr;
			const int i = it->data(0, Qt::UserRole).toInt();
			return i >= 0 && i < static_cast<int>(_files.size()) ? &_files[i] : nullptr;
		}
		const FileEntry* selected() const { return entry(list->currentItem()); }

		void up()
		{
			if (_dir.size() <= 1)
				return;
			QString d = _dir.left(_dir.size() - 1);
			d = d.left(d.lastIndexOf(QLatin1Char('/')) + 1);
			show(d.isEmpty() ? QStringLiteral("/") : d);
		}

		// upstream: "cat" into Notepad++
		void read()
		{
			const FileEntry* e = selected();
			if (!e || e->dir)
				return;
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
			toggleShell(M_SHELL, { "cat " + shellQuote(_dir + e->name).toStdString() });
		}

		void detail()
		{
			const FileEntry* e = selected();
			if (e)
				nplx::messageBox(PLUGIN_NAME, e->detail.toStdString());
		}

		void push()
		{
			const QString local = QFileDialog::getOpenFileName(this, QStringLiteral("Push a file to ") + _dir);
			if (local.isEmpty())
				return;
			QString error;
			QApplication::setOverrideCursor(Qt::WaitCursor);
			const bool ok = runAdb({ QStringLiteral("push"), local, _dir + QFileInfo(local).fileName() }, nullptr, &error, 600000);
			QApplication::restoreOverrideCursor();
			if (!ok)
				nplx::messageBox(PLUGIN_NAME, "Push failed: " + error.toStdString(), true);
			show(_dir);
		}

		void pull()
		{
			const FileEntry* e = selected();
			if (!e || e->dir)
				return;
			const QString local = workingDirectory() + QLatin1Char('/') + e->name;
			QString error;
			QApplication::setOverrideCursor(Qt::WaitCursor);
			const bool ok = runAdb({ QStringLiteral("pull"), _dir + e->name, local }, nullptr, &error, 600000);
			QApplication::restoreOverrideCursor();
			if (!ok)
				nplx::messageBox(PLUGIN_NAME, "Pull failed: " + error.toStdString(), true);
			else
				status->setText(QStringLiteral("Pulled to ") + local);
		}

		void remove()
		{
			const FileEntry* e = selected();
			if (!e)
				return;
			if (!nplx::askYesNo(PLUGIN_NAME, ("Delete the file " + e->name + "?").toStdString()))
				return;
			QString error;
			if (!runAdb({ QStringLiteral("shell"), QStringLiteral("rm -rf ") + shellQuote(_dir + e->name) }, nullptr, &error))
				nplx::messageBox(PLUGIN_NAME, "Delete failed: " + error.toStdString(), true);
			show(_dir);
		}

		QString _dir = QStringLiteral("/sdcard/");
		std::vector<FileEntry> _files;
	};

	QPointer<Filer> g_filer;

	void onMenuFiler()
	{
		if (!g_filer)
		{
			g_filer = new Filer;
			static DockedWidgetData dock;
			dock.hClient = g_filer;
			dock.pszName = "Android Filer";
			dock.dlgID = M_FILER;
			dock.uMask = DWS_DF_CONT_LEFT;
			dock.pszModuleName = "AndroidLogger.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_filer.data()));
		g_filer->show(g_filer->dir());
	}

	// ---- settings (upstream SettingsDialog: working directory, logcat level and tag, show the capture)
	void onMenuSettings()
	{
		QDialog d(QApplication::activeWindow());
		d.setObjectName(QStringLiteral("AndroidLoggerSettings"));
		d.setWindowTitle(QStringLiteral("AndroidLogger Settings"));
		auto* form = new QFormLayout(&d);
		auto* dirRow = new QHBoxLayout;
		auto* dir = new QLineEdit(g_pluginSettings.workingDirectory);
		auto* browse = new QPushButton(QStringLiteral("..."));
		dirRow->addWidget(dir, 1);
		dirRow->addWidget(browse);
		auto* level = new QComboBox;
		level->addItems({ QStringLiteral("V"), QStringLiteral("D"), QStringLiteral("I"), QStringLiteral("W"), QStringLiteral("E") });
		level->setCurrentIndex(std::max(0, level->findText(g_pluginSettings.logcatLevel)));
		auto* tag = new QLineEdit(g_pluginSettings.logcatTag);
		tag->setMaxLength(63);
		auto* show = new QCheckBox(QStringLiteral("Show the capture"));
		show->setChecked(g_pluginSettings.autoShowCapture);
		auto* adb = new QLineEdit(g_pluginSettings.adb);
		form->addRow(QStringLiteral("Working directory:"), dirRow);
		form->addRow(QStringLiteral("Logcat level:"), level);
		form->addRow(QStringLiteral("Logcat tag:"), tag);
		form->addRow(show);
		form->addRow(QStringLiteral("adb program:"), adb);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		form->addRow(buttons);
		QObject::connect(browse, &QPushButton::clicked, &d, [&] {
			const QString f = QFileDialog::getExistingDirectory(&d, QStringLiteral("Working directory"), dir->text());
			if (!f.isEmpty())
				dir->setText(f);
		});
		QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		if (d.exec() != QDialog::Accepted)
			return;
		g_pluginSettings.workingDirectory = dir->text().trimmed().isEmpty() ? QDir::homePath() + QStringLiteral("/AndroidLogger") : dir->text().trimmed();
		g_pluginSettings.logcatLevel = level->currentText();
		g_pluginSettings.logcatTag = tag->text().trimmed().isEmpty() ? QStringLiteral("*") : tag->text().trimmed();
		g_pluginSettings.autoShowCapture = show->isChecked();
		g_pluginSettings.adb = adb->text().trimmed().isEmpty() ? QStringLiteral("adb") : adb->text().trimmed();
		saveSettings();
	}

	void onMenuAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Logcat lexer, App and Radio logs, Android shell, screen capture, device file browser and MonkeyRunner.\nUses the adb program.\nGNU General Public License, version 2 or later.");
	}

	void onMenuUpdate() { nplx::openUrl(nplx::portUrl(NPLX_PORT_FOLDER)); }

	struct Init
	{
		Init()
		{
			const struct
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			} items[MAX_MENU_ITEMS] = { { "App Log", onMenuLogApp }, { "Radio Log", onMenuLogRadio }, { "Android Shell", onMenuAdbCmd }, { "Capture", onMenuCapture },
				{ "Filer", onMenuFiler }, { "Settings", onMenuSettings }, { "About", onMenuAbout }, { "Update", onMenuUpdate }, { "MonkeyRunner(beta)", onMenuMonkeyRunner } };
			for (int i = 0; i < MAX_MENU_ITEMS; ++i)
			{
				nplx::setItemName(g_menuFuncs[i], items[i].name);
				g_menuFuncs[i]._pFunc = items[i].fn;
			}
		}
	} init;

	void onNotify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY: loadSettings(); break;
			case NPPN_BUFFERACTIVATED:
			case NPPN_LANGCHANGED:
			case NPPN_WORDSTYLESUPDATED:
			{
				const int lang = static_cast<int>(host().npp(NPPM_GETCURRENTLANGTYPE));
				if (lang >= L_EXTERNAL && lang == logLangType())
					hideFoldMargin();
				break;
			}
			case NPPN_SHUTDOWN:
				if (shell().running())
					shell().stop();
				break;
			default: break;
		}
	}

	LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

// for the tests: the adb program
NPLX_PLUGIN_EXPORT void nplxAndroidLoggerSetAdb(const char* adb)
{
	g_pluginSettings.adb = QString::fromUtf8(adb);
	g_pluginSettings.workingDirectory = QDir::tempPath() + QStringLiteral("/nplx-androidlogger");
	g_pluginSettings.autoShowCapture = false;
}

NPLX_PLUGIN_EXPORT int nplxAndroidLoggerParseLs(const char* out, char* names, int size)
{
	std::string r;
	for (const FileEntry& e : parseLs(QString::fromUtf8(out)))
		r += (e.dir ? "d:" : "f:") + e.name.toStdString() + ":" + e.size.toStdString() + "\n";
	if (names && size > 0)
	{
		std::strncpy(names, r.c_str(), static_cast<size_t>(size) - 1);
		names[size - 1] = '\0';
	}
	return static_cast<int>(r.size());
}

NPLX_PLUGIN_ENTRY_POINTS(PLUGIN_NAME, g_menuFuncs, MAX_MENU_ITEMS, onNotify, onMessage)
