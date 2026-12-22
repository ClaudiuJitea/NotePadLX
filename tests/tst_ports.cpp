// NotePadLX: functional tests of the Linux plugin ports (PluginsNotePadLX/ported), run inside NotePadLX.
// Built when NPLX_PORTS_DIR names a PluginsNotePadLX build's plugins folder:
//     cmake -S PluginsNotePadLX -B build-plugins -G Ninja && cmake --build build-plugins -j2
//     cmake -B build -DNPLX_PORTS_DIR=$PWD/build-plugins/plugins && cmake --build build --target tst_ports -j2
// A port that was not built is skipped.

#include <QtTest>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCollator>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextFrame>
#include <QMenu>
#include <QMenuBar>
#include <QComboBox>
#include <QDialog>
#include <QDirIterator>
#include <QDockWidget>
#include <QAbstractScrollArea>
#include <QScrollBar>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QListWidget>
#include <QRadioButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTabBar>
#include <QHostAddress>
#include <QMimeData>
#include <QImage>
#include <QTcpServer>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTcpSocket>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QHeaderView>
#include <QTableView>
#include <QTextBlock>
#include <QStatusBar>
#include <QFileDialog>
#include <QUrlQuery>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QProcess>
#include <QStandardPaths>
#include <QLabel>
#include <QMessageBox>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QLineEdit>
#include <dlfcn.h>
#include <QTreeWidget>
#include <QGroupBox>
#include <QInputDialog>
#include <QToolBar>
#include <QToolButton>
#include <QTabBar>
#include <QScrollArea>
#include <QSysInfo>

#include <cstdlib>
#include <atomic>
#include <mutex>
#include <thread>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "Buffer.h"
#include "Notepad_plus.h"
#include "Parameters.h"
#include "PluginsManager.h"
#include "NplxStyle.h"
#include "QtUiServices.h"
#include "ScintillaEditView.h"
#include "localization.h"
#include "menuCmdID.h"

namespace
{
	class SilentUiServices : public QtUiServices
	{
	public:
		int messageBox(const std::wstring& message, const std::wstring&, unsigned int type) override
		{
			_messages.push_back(message);
			return (type & 0x0F) == MB_YESNO ? IDNO : IDOK;
		}
		int saveOrNotMultiBox(const std::wstring&, const std::wstring&) override { return IDNO; }
		std::vector<std::wstring> _messages;
	};

	// Discord's IPC server (a Unix socket, frames of opcode + length + JSON), on its own thread: the plugin waits for
	// the answers on the GUI thread as it does with the real Discord
	class FakeDiscord
	{
	public:
		~FakeDiscord()
		{
			_stop = true;
			if (_thread.joinable())
				_thread.join();
			if (_listen >= 0)
				::close(_listen);
			::unlink(_path.c_str());
		}

		bool start(const QString& path)
		{
			_path = path.toStdString();
			::unlink(_path.c_str());
			_listen = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
			sockaddr_un addr {};
			addr.sun_family = AF_UNIX;
			std::strncpy(addr.sun_path, _path.c_str(), sizeof(addr.sun_path) - 1);
			if (_listen < 0 || ::bind(_listen, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(_listen, 4) != 0)
				return false;
			_thread = std::thread([this] { run(); });
			return true;
		}

		// (opcode, JSON) of every frame received
		QList<QPair<quint32, QJsonObject>> frames()
		{
			std::lock_guard<std::mutex> lock(_mutex);
			return _frames;
		}
		QJsonObject lastActivity()
		{
			const auto all = frames();
			for (auto it = all.crbegin(); it != all.crend(); ++it)
				if (it->first == 1)
					return it->second.value(QStringLiteral("args")).toObject().value(QStringLiteral("activity")).toObject();
			return {};
		}
		int connections() const { return _connections; }

	private:
		static bool readAll(int fd, char* p, size_t size)
		{
			while (size > 0)
			{
				pollfd pfd { fd, POLLIN, 0 };
				if (::poll(&pfd, 1, 2000) <= 0)
					return false;
				const ssize_t n = ::recv(fd, p, size, 0);
				if (n <= 0)
					return false;
				p += n;
				size -= size_t(n);
			}
			return true;
		}

		static void reply(int fd, const QByteArray& json)
		{
			const quint32 header[2] = { 1, quint32(json.size()) };
			::send(fd, header, sizeof header, MSG_NOSIGNAL);
			::send(fd, json.constData(), size_t(json.size()), MSG_NOSIGNAL);
		}

		void run()
		{
			int client = -1;
			while (!_stop)
			{
				if (client < 0)
				{
					pollfd pfd { _listen, POLLIN, 0 };
					if (::poll(&pfd, 1, 50) > 0)
					{
						client = ::accept(_listen, nullptr, nullptr);
						_connections++;
					}
					continue;
				}
				pollfd pfd { client, POLLIN, 0 };
				if (::poll(&pfd, 1, 50) <= 0)
					continue;
				quint32 header[2] = {};
				if (!readAll(client, reinterpret_cast<char*>(header), sizeof header))
				{
					::close(client);
					client = -1;
					continue;
				}
				QByteArray body(header[0] == 2 ? 0 : int(header[1]), 0); // upstream's close frame names a body it does not send
				if (!body.isEmpty() && !readAll(client, body.data(), header[1]))
				{
					::close(client);
					client = -1;
					continue;
				}
				{
					std::lock_guard<std::mutex> lock(_mutex);
					_frames.append({ header[0], QJsonDocument::fromJson(body).object() });
				}
				if (header[0] == 0)
					reply(client, R"({"cmd":"DISPATCH","evt":"READY","data":{"v":1}})");
				else if (header[0] == 1)
					reply(client, R"({"cmd":"SET_ACTIVITY","evt":null,"data":{}})");
				else
				{
					::close(client);
					client = -1;
				}
			}
			if (client >= 0)
				::close(client);
		}

		std::string _path;
		int _listen = -1;
		std::thread _thread;
		std::atomic<bool> _stop { false };
		std::atomic<int> _connections { 0 };
		std::mutex _mutex;
		QList<QPair<quint32, QJsonObject>> _frames;
	};
}

class TestPorts : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir _tmp;
	int _lppStamp = 0;
	SilentUiServices _ui;
	NativeLangSpeaker _nativeLangSpeaker;
	std::unique_ptr<Notepad_plus> _npp;

	ScintillaEditView* view() { return _npp->getActiveEditView(); }
	LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) { return view()->execute(msg, w, l); }
	QString text() { return QString::fromStdString(view()->getText()); }

	bool loaded(const char* module)
	{
		return _npp->pluginsManager() && _npp->pluginsManager()->findPlugin(QString::fromLatin1(module).toStdWString() + L".so");
	}

	QAction* pluginAction(const QString& pluginName, const QString& itemName)
	{
		for (QAction* a : _npp->menuBar()->actions())
		{
			if (!a->menu() || a->menu()->title() != QStringLiteral("&Plugins"))
				continue;
			for (QAction* p : a->menu()->actions())
			{
				if (p->menu() && p->menu()->title() == pluginName)
				{
					if (QAction* item = findAction(p->menu(), itemName))
						return item;
				}
			}
		}
		return nullptr;
	}

	// an item of a plugin menu, in a submenu too ("Submenu/Item" for one that names its submenu)
	static QAction* findAction(QMenu* menu, const QString& itemName)
	{
		const qsizetype slash = itemName.indexOf(QLatin1Char('/'));
		for (QAction* item : menu->actions())
		{
			if (item->text() == itemName)
				return item;
			if (item->menu() && slash > 0 && item->menu()->title() == itemName.left(slash))
				if (QAction* found = findAction(item->menu(), itemName.mid(slash + 1)))
					return found;
		}
		if (slash < 0)
			for (QAction* item : menu->actions())
				if (item->menu())
					if (QAction* found = findAction(item->menu(), itemName))
						return found;
		return nullptr;
	}

	QString writeFile(const QString& name, const QByteArray& bytes)
	{
		const QString path = _tmp.filePath(name);
		QFile f(path);
		if (f.open(QIODevice::WriteOnly))
			f.write(bytes);
		return path;
	}

	static QByteArray readBytes(const QString& path)
	{
		QFile f(path);
		return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
	}

	// a picture to look at, with NPLX_SHOTS=<folder>
	static void saveShot(QWidget* w, const QByteArray& name)
	{
		if (const QString dir = qEnvironmentVariable("NPLX_SHOTS"); !dir.isEmpty())
			w->grab().save(dir + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
	}

	// a file of the plugins' configuration folder
	static QByteArray readConfig(const QString& name)
	{
		QFile f(QString::fromStdWString(NppParameters::getInstance().getUserPluginConfDir()) + QLatin1Char('/') + name);
		return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
	}

	void open(const QString& path)
	{
		_npp->switchToFile(_npp->doOpen(path.toStdWString()));
		QCoreApplication::processEvents(); // ports apply settings with nplx::post
		QCoreApplication::processEvents();
	}

	// for tests that need room in the editor or the first view: the panels earlier tests have left open are closed
	void tidyWindow()
	{
		for (QDockWidget* d : _npp->findChildren<QDockWidget*>())
			d->close();
		const auto files = [this](int which) {
			return _npp->nppMessage(NPPM_GETNBOPENFILES, 0, which);
		};
		for (int i = 0; i < 200 && files(SECOND_VIEW) > 0; ++i) // the files of the second view, one by one
		{
			if (_npp->currentView() == MAIN_VIEW)
				_npp->command(IDM_VIEW_SWITCHTO_OTHER_VIEW);
			if (_npp->currentView() == MAIN_VIEW)
				break;
			if (files(SECOND_VIEW) == 1 && files(PRIMARY_VIEW) <= 1)
				_npp->command(IDM_FILE_NEW); // the only file of the window can't be moved
			_npp->command(IDM_VIEW_GOTO_ANOTHER_VIEW);
		}
		QCoreApplication::processEvents();
	}

	void newDocument(const QByteArray& content)
	{
		_npp->command(IDM_FILE_NEW);
		view()->execute(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(content.constData()));
		QCoreApplication::processEvents();
	}

	// a lexer plugin: a file with that extension gets the plugin's lexer, which styles its text
	QByteArray lexerOf(const QString& fileName, const QByteArray& content)
	{
		open(writeFile(fileName, content));
		char lexer[64] = {};
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		sci(SCI_COLOURISE, 0, -1);
		return QByteArray(lexer);
	}

	void selectAll() { sci(SCI_SELECTALL); }
	QString currentPath() { return QString::fromWCharArray(_npp->getCurrentBuffer()->getFullPathName()); }
	QString selection()
	{
		QByteArray buf(int(sci(SCI_GETSELTEXT)) + 1, 0);
		sci(SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(buf.data()));
		return QString::fromUtf8(buf.constData());
	}

	// the next message box: answered with button, its text kept in *text
	// the shared NotePadLX About box (nplx::showAbout): "<lowercase name>NotePadLX", our repo folder first, then
	// the credit to the original; returns its text (HTML), or an empty string when it did not show
	QString checkAbout(QAction* action, const QString& folder, const QString& originalName, const QString& upstream)
	{
		if (!action)
			return {};
		QString text, title;
		auto* timer = new QTimer(this);
		timer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(timer, &QTimer::timeout, this, [timer, &text, &title] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (auto* box = qobject_cast<QMessageBox*>(w); box && box->isVisible() && box->objectName() == QStringLiteral("NplxAbout"))
				{
					text = box->text();
					title = box->windowTitle();
					box->button(QMessageBox::Ok)->click();
					timer->stop();
					return;
				}
		});
		timer->start(20);
		action->trigger(); // the box is modal: answered by the timer inside its event loop
		for (int i = 0; i < 150 && text.isEmpty(); ++i)
			QTest::qWait(20);
		const QString ported = folder.toLower() + QStringLiteral("NotePadLX");
		if (title != QStringLiteral("About ") + ported || !text.contains(QStringLiteral("<b>") + ported + QStringLiteral("</b>"))
			|| !text.contains(QStringLiteral("https://github.com/ClaudiuJitea/NotePadLX/tree/main/PluginsNotePadLX/ported/") + folder)
			|| !text.contains(QStringLiteral("Based on ") + originalName.toHtmlEscaped()) || !text.contains(upstream)
			|| text.indexOf(QStringLiteral("ClaudiuJitea")) > text.indexOf(upstream))
		{
			qWarning() << "About:" << title << text;
			return {};
		}
		return text;
	}

	void answerMessageBox(QMessageBox::StandardButton button = QMessageBox::Ok, QString* text = nullptr)
	{
		auto* timer = new QTimer(this);
		timer->setObjectName(QStringLiteral("answerMessageBox")); // deleted when its test ends (cleanup)
		timer->setInterval(20);
		connect(timer, &QTimer::timeout, this, [timer, button, text] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (auto* box = qobject_cast<QMessageBox*>(w); box && box->isVisible())
				{
					if (text)
						*text = box->text();
					if (QAbstractButton* b = box->button(button))
						b->click();
					else
						box->reject();
					timer->deleteLater();
					return;
				}
		});
		timer->start();
	}

private slots:
	void initTestCase()
	{
		QVERIFY(_tmp.isValid());
		::setenv("XDG_CONFIG_HOME", (_tmp.path() + "/config").toUtf8().constData(), 1);
		::setenv("XDG_DATA_HOME", (_tmp.path() + "/share").toUtf8().constData(), 1);
		::setenv("XDG_CACHE_HOME", (_tmp.path() + "/cache").toUtf8().constData(), 1);
		::setenv("NPLX_NPPS3_NO_KEYRING", "1", 1); // NppS3 keeps its test secrets in a file, never in the desktop keyring
		::setenv("NPLX_CALCSTUDIO_NO_KEYRING", "1", 1);
		::setenv("NPLX_CALCSTUDIO_POLL_MS", "30", 1);
		::setenv("NPPAI_SECURE_STORAGE_ROOT", (_tmp.path() + "/aikeys").toUtf8().constData(), 1); // NppAIAssistant: likewise
		::setenv("NPLX_DATA_DIR", NPLX_TEST_SOURCE_DATA_DIR, 1);
		::setenv("NPLX_PLUGIN_PATH", NPLX_PORTS_DIR, 1);
		::setenv("NPLX_JSONVIEWER_QUIET", "1", 1); // no message boxes
		// Discord Rich Presence: its IPC socket searched in the temp dir only (its test starts a fake Discord there)
		QDir().mkpath(_tmp.path() + QStringLiteral("/discord"));
		::setenv("NPLX_DISCORD_IPC_DIR", (_tmp.path() + "/discord").toUtf8().constData(), 1);
		{
			// WakaTime: its own home with an API key and a stand-in wakatime-cli that records its arguments and input
			const QString waka = _tmp.path() + QStringLiteral("/waka");
			QDir().mkpath(waka + QStringLiteral("/.wakatime"));
			::setenv("WAKATIME_HOME", waka.toUtf8().constData(), 1);
			QFile cfg(waka + QStringLiteral("/.wakatime.cfg"));
			if (cfg.open(QIODevice::WriteOnly))
				cfg.write("[settings]\n; a comment kept\napi_key = waka_12345678-1234-1234-1234-123456789abc\n");
			const QString arch = QSysInfo::currentCpuArchitecture() == QLatin1String("arm64") ? QStringLiteral("arm64") : QStringLiteral("amd64");
			QFile cli(waka + QStringLiteral("/.wakatime/wakatime-cli-linux-") + arch);
			if (cli.open(QIODevice::WriteOnly))
				cli.write("#!/bin/sh\nprintf '%s\\n' \"$@\" >> \"$WAKATIME_HOME/args.txt\"\necho --- >> \"$WAKATIME_HOME/args.txt\"\ncat >> \"$WAKATIME_HOME/stdin.txt\"\n");
			cli.close();
			cli.setPermissions(cli.permissions() | QFileDevice::ExeOwner);
		}

		nplx::setUiServices(&_ui);
		NppParameters& nppParam = NppParameters::getInstance();
		nppParam.load();
		_nativeLangSpeaker.init(nppParam.getNativeLang());
		nppParam.setNativeLangSpeaker(&_nativeLangSpeaker);
		::setenv("NPLX_THEME", "dark", 1);
		nplx::style::apply(*qApp); // the plugins in the application theme, as in the app
		{
			// Language Selector: no language dialog on every new tab of the other tests (its test turns it on)
			const QString conf = QString::fromWCharArray(nppParam.getPluginConfDir());
			QDir().mkpath(conf);
			QFile ini(conf + QStringLiteral("/LanguageSelector.ini"));
			if (ini.open(QIODevice::WriteOnly))
				ini.write("MaxFavorites=2\nAutoShowOnNewTab=0\nFavoriteIDs=\n");
			// XBrackets Lite: no autocompleted brackets in the other tests' typing (its test turns it on)
			QFile xbrDefault(QStringLiteral(NPLX_PORTS_DIR "/XBracketsLite/XBrackets_Config.json"));
			QFile xbrUser(conf + QStringLiteral("/XBrackets_UserConfig.json"));
			if (xbrDefault.open(QIODevice::ReadOnly) && xbrUser.open(QIODevice::WriteOnly))
				xbrUser.write(xbrDefault.readAll().replace("\"AutoComplete\": true", "\"AutoComplete\": false"));
			// Code::Stats: a token (no token prompt at start) and an API URL nobody listens on, so the other tests' typing
			// sends nothing out
			QFile codeStats(conf + QStringLiteral("/CodeStats.ini"));
			if (codeStats.open(QIODevice::WriteOnly))
				codeStats.write("[settings]\napi_key=token-1\napi_url=http://127.0.0.1:9/api/\n");
			// DSpellCheck: no checking in the other tests (its test turns it on), en_US from the system dictionaries
			QFile dspellcheck(conf + QStringLiteral("/DSpellCheck.ini"));
			if (dspellcheck.open(QIODevice::WriteOnly))
				dspellcheck.write("[SpellCheck]\nAutocheck=0\nHunspell_Language=en_US\nSystem_Hunspell_Path=/usr/share/hunspell\n"
								  "Server_Address[0]=" + _tmp.filePath(QStringLiteral("dics")).toUtf8() + "\nLast_Used_Address_Index=100\n");
			// (a local folder as its last download address: its download dialog lists that, not GitHub)
			// folderpad++: its panel hidden in the other tests (its test shows it)
			QFile folderpad(conf + QStringLiteral("/folderpad++.ini"));
			if (folderpad.open(QIODevice::WriteOnly))
				folderpad.write("[Settings]\nVisible=0\n");
			// XML Tools: no tag auto-close in the other tests (Plugin Demo's is tested), nor the 19 toolbar icons
			QFile xmlTools(conf + QStringLiteral("/XMLTools.ini"));
			if (xmlTools.open(QIODevice::WriteOnly))
				xmlTools.write("[XML Tools]\ndoCloseTag=0\ntbEnabled=0\n");
			// HiddenLexers: no extension mapped in the other tests (upstream's default maps .md to Lexilla's markdown;
			// its test writes the default)
			QDir().mkpath(conf + QStringLiteral("/HiddenLexers"));
			QFile hiddenLexers(conf + QStringLiteral("/HiddenLexers/HiddenLexers.json"));
			if (hiddenLexers.open(QIODevice::WriteOnly))
				hiddenLexers.write("{ \"extensions\": {}, \"lexers\": {} }\n");
			// Virtual Folders: no settings nor tree from a previous run
			QFile::remove(conf + QStringLiteral("/VirtualFolders.json"));
			QDir(conf + QStringLiteral("/VirtualFolders")).removeRecursively();
			// RDMD: no first-run message (both localizations share rdmd/rdmd.ini)
			QDir().mkpath(conf + QStringLiteral("/rdmd"));
			QFile rdmdIni(conf + QStringLiteral("/rdmd/rdmd.ini"));
			if (rdmdIni.open(QIODevice::WriteOnly))
				rdmdIni.write("[rdmd_for_npp]\nfirst_message=true\nenable_startup_console=false\n");
			QFile::remove(conf + QStringLiteral("/rdmd/hello/hello.rb"));
			// FingerText2: an empty snippet database and this version's ini (no welcome document)
			QDir(conf + QStringLiteral("/FingerText2")).removeRecursively();
			QDir().mkpath(conf + QStringLiteral("/FingerText2"));
			QFile ft2Ini(conf + QStringLiteral("/FingerText2/FingerText2.ini"));
			if (ft2Ini.open(QIODevice::WriteOnly))
				ft2Ini.write("[FingerText2]\r\nversion=260615000\r\n");
			// NppOpenAI: upstream's default ini, with a key (no warning at startup); no instructions
			QFile::remove(conf + QStringLiteral("/NppOpenAI_instructions"));
			QFile openAiIni(conf + QStringLiteral("/NppOpenAI.ini"));
			if (openAiIni.open(QIODevice::WriteOnly))
				openAiIni.write("[INFO]\n; NppOpenAI Configuration File=\n[API]\nsecret_key=k3y\napi_url=https://api.openai.com/v1/chat/completions\n"
								"response_type=openai\nmodel=gpt-4o-mini\ntemperature=0.7\nmax_tokens=0\ntop_p=0.8\nfrequency_penalty=0\n"
								"presence_penalty=0\nstreaming=1\nkeep_alive=5m\nshow_reasoning=0\n[PLUGIN]\ntotal_tokens_used=0\nkeep_question=1\n"
								"is_chat=0\nchat_limit=10\n");
			// CalcStudio: no language installed (and announced) at the start; its test installs it
			QDir(conf + QStringLiteral("/CalcStudioEPM")).removeRecursively();
			QDir().mkpath(conf + QStringLiteral("/CalcStudioEPM"));
			QFile calcStudio(conf + QStringLiteral("/CalcStudioEPM/settings.json"));
			if (calcStudio.open(QIODevice::WriteOnly))
				calcStudio.write("{ \"InstallCalcScriptLanguage\": false }\n");
			// Compose: off, upstream's defaults, from a previous run too
			QFile::remove(conf + QStringLiteral("/Compose.json"));
			// NppEventExec: upstream's sample rule (disabled, "false" booleans) and a background rule on saves
			QFile eventExecRules(conf + QStringLiteral("/NppEventExec_rules.csv"));
			if (eventExecRules.open(QIODevice::WriteOnly))
				eventExecRules.write("Event,Enabled?,Name,Regex,Command,Background?\r\n"
									 "NPPN_FILEBEFORESAVE,false,Format C/C++ source,.*[^.]\\.(c|cpp|h|hpp),Format C/C++ source,false\r\n"
									 "NPPN_FILESAVED, Yes ,\"Echo \"\"saved\"\"\",.*/evexec\\.txt,"
									 + writeFile(QStringLiteral("evexec_bg.nppexec"), "echo EVEXEC-BG[$(ARGV[2])]\n").toUtf8() + ",true\r\n");
			// NppTags: the tree closed in the other tests (upstream's default shows it; its test opens it)
			QFile nppTagsIni(conf + QStringLiteral("/NppTags.ini"));
			if (nppTagsIni.open(QIODevice::WriteOnly))
				nppTagsIni.write("[Options]\nShow=0\n");
			// Snippets: the panel closed in the other tests (upstream's default shows it; its test opens it)
			QFile snippetsIni(conf + QStringLiteral("/NppSnippets.ini"));
			if (snippetsIni.open(QIODevice::WriteOnly))
				snippetsIni.write("[Options]\nShow=0\n");
			// CustomLineNumbers: off in the other tests (its test turns it on)
			QFile clnIni(conf + QStringLiteral("/CustomLineNumbers.ini"));
			if (clnIni.open(QIODevice::WriteOnly))
				clnIni.write("[Settings]\nenabled=0\n");
			// ActivityWatch: no heartbeats to a real local server (its test turns tracking on)
			QFile awJson(conf + QStringLiteral("/AwWatcherNPP.json"));
			if (awJson.open(QIODevice::WriteOnly))
				awJson.write("{\"Enabled\": false}");
			// NppVim: Vim mode off in the other tests (its test turns it on); no nppvim.rc mappings
			QDir(conf).mkpath(QStringLiteral("NppVim"));
			QFile vimIni(conf + QStringLiteral("/NppVim/config.ini"));
			if (vimIni.open(QIODevice::WriteOnly))
				vimIni.write("[General]\nenabled=0\nrc_file=" + (conf + QStringLiteral("/NppVim/nppvim.rc")).toUtf8() + "\n");
			QFile vimRc(conf + QStringLiteral("/NppVim/nppvim.rc"));
			if (vimRc.open(QIODevice::WriteOnly))
				vimRc.write("\" test\nset hlsearch\n");
			// LuaScript's startup script: a menu shortcut, and a handler of the ready notification
			QFile startup(conf + QStringLiteral("/startup.lua"));
			if (startup.open(QIODevice::WriteOnly))
				startup.write("lua_started = true\n"
							  "npp.AddShortcut(\"Uppercase Document\", \"\", function() editor:SetText(editor:GetText():upper()) end)\n"
							  "npp.AddEventHandler(\"OnReady\", function() ready_seen = true end)\n");
		}

		_npp = std::make_unique<Notepad_plus>();
		_npp->init();
		_npp->resize(1100, 700);
		_npp->show();
		QVERIFY(QTest::qWaitForWindowExposed(_npp.get()));
		_npp->notifyReady();
		QCoreApplication::processEvents();
	}

	// a message box that never came: its answer must not outlive the test (it writes to the test's variables)
	void cleanup()
	{
		for (QTimer* t : findChildren<QTimer*>(QStringLiteral("answerMessageBox"), Qt::FindDirectChildrenOnly))
			delete t;
	}

	void cleanupTestCase()
	{
		// as the app's close: NPPN_SHUTDOWN before the window goes (NppExec stops its threads there)
		if (PluginsManager* pm = _npp->pluginsManager())
		{
			SCNotification scn {};
			scn.nmhdr.code = NPPN_SHUTDOWN;
			scn.nmhdr.hwndFrom = static_cast<NppHandle>(_npp.get());
			pm->notify(&scn);
		}
		_npp.reset();
		nplx::setUiServices(nullptr);
	}

	void autoDetectIndent()
	{
		if (!loaded("AutoDetectIndent"))
			QSKIP("AutoDetectIndent not built");

		open(writeFile("two.py", "def f():\n  if x:\n    return 1\n  return 2\n"));
		QCOMPARE(sci(SCI_GETUSETABS), 0);
		QCOMPARE(sci(SCI_GETINDENT), 2);

		open(writeFile("tabs.c", "int f()\n{\n\tif (x)\n\t\treturn 1;\n\treturn 2;\n}\n"));
		QCOMPARE(sci(SCI_GETUSETABS), 1);

		open(writeFile("four.js", "function f() {\n    if (x) {\n        return 1;\n    }\n}\n"));
		QCOMPARE(sci(SCI_GETUSETABS), 0);
		QCOMPARE(sci(SCI_GETINDENT), 4);

		QVERIFY(pluginAction(QStringLiteral("Auto Detect Indention"), QStringLiteral("Disable plugin")));
	}
	void betterMultiSelection()
	{
		if (!loaded("BetterMultiSelection"))
			QSKIP("BetterMultiSelection not built");

		newDocument("alpha one\nbeta two\ngamma three\n");
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(view()->hasFocus());
		// carets after "alpha", "beta", "gamma"
		sci(SCI_SETSELECTION, 5, 5);
		sci(SCI_ADDSELECTION, 14, 14);
		sci(SCI_ADDSELECTION, 24, 24);
		QCOMPARE(sci(SCI_GETSELECTIONS), 3);

		// Ctrl+Right: every caret moves a word (plain Scintilla keeps only the main one)
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right, Qt::ControlModifier);
		QCOMPARE(sci(SCI_GETSELECTIONS), 3);
		QCOMPARE(sci(SCI_GETSELECTIONNCARET, 0), 6);
		QCOMPARE(sci(SCI_GETSELECTIONNCARET, 1), 15);
		QCOMPARE(sci(SCI_GETSELECTIONNCARET, 2), 25);

		// Shift+End then Ctrl+C: one line per selection, marked as a multi-selection copy
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_End, Qt::ShiftModifier);
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("one\ntwo\nthree\n"));
		QVERIFY(QApplication::clipboard()->mimeData()->hasFormat(QStringLiteral("BMSMultiSelect")));

		// Backspace deletes in every selection, Ctrl+V pastes one line per caret
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backspace);
		QCOMPARE(text(), QStringLiteral("alpha \nbeta \ngamma \n"));
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_V, Qt::ControlModifier);
		QCOMPARE(text(), QStringLiteral("alpha one\nbeta two\ngamma three\n"));

		// Escape leaves the main caret
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
		QCOMPARE(sci(SCI_GETSELECTIONS), 1);
	}
	void commentToggler()
	{
		if (!loaded("CommentToggler"))
			QSKIP("CommentToggler not built");
		QAction* toggle = pluginAction(QStringLiteral("Comment Toggler"), QStringLiteral("Toggle comment"));
		QVERIFY(toggle);

		open(writeFile("comment.cpp", "int main()\n{\n\tint x = 1;\n\treturn x;\n}\n"));

		// no selection: a line comment at the indentation, and back
		sci(SCI_GOTOPOS, sci(SCI_POSITIONFROMLINE, 2) + 3);
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\t//int x = 1;\n\treturn x;\n}\n"));
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\tint x = 1;\n\treturn x;\n}\n"));

		// whole lines: a line comment on each, at the smallest indentation
		sci(SCI_SETSELECTION, sci(SCI_POSITIONFROMLINE, 4), sci(SCI_POSITIONFROMLINE, 2));
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\t//int x = 1;\n\t//return x;\n}\n"));
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\tint x = 1;\n\treturn x;\n}\n"));

		// part of a line: a block comment, and back
		const Sci_Position one = sci(SCI_POSITIONFROMLINE, 2) + 9; // "1"
		sci(SCI_SETSELECTION, one + 1, one);
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\tint x = /*1*/;\n\treturn x;\n}\n"));
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\tint x = 1;\n\treturn x;\n}\n"));

		// Python: '#'
		open(writeFile("comment.py", "x = 1\n"));
		sci(SCI_GOTOPOS, 0);
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("#x = 1\n"));
	}
	void surroundSelection()
	{
		if (!loaded("SurroundSelection"))
			QSKIP("SurroundSelection not built");
		newDocument("one two three");
		QWidget* w = QApplication::focusWidget();
		QVERIFY(w);

		// one selection: ( makes (...), the selection kept inside
		sci(SCI_SETSEL, 4, 7);
		QTest::keyClicks(w, QStringLiteral("("));
		QCOMPARE(text(), QStringLiteral("one (two) three"));
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 5);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 8);
		QTest::keyClicks(w, QStringLiteral("\""));
		QCOMPARE(text(), QStringLiteral("one (\"two\") three"));

		// all selections, one undo step
		sci(SCI_SETSELECTION, 3, 0);
		sci(SCI_ADDSELECTION, 17, 12);
		QTest::keyClicks(w, QStringLiteral("]"));
		QCOMPARE(text(), QStringLiteral("[one] (\"two\") [three]"));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("one (\"two\") three"));

		// no selection: the character is typed
		sci(SCI_SETEMPTYSELECTION, 0);
		QTest::keyClicks(w, QStringLiteral("<"));
		QCOMPARE(text(), QStringLiteral("<one (\"two\") three"));
	}

	void stripIpAndHost()
	{
		if (!loaded("NppStripIpAndHost"))
			QSKIP("NppStripIpAndHost not built");
		newDocument("server 10.1.2.3 at db.example.com, ::1 ok");
		pluginAction(QStringLiteral("NppStripIpAndHost"), QStringLiteral("Strip IPs and Hostnames"))->trigger();
		QCOMPARE(text(), QStringLiteral("server qqq.xxx.yyy.zzz at hostname.com, 2001:db8:0:0:0:0:0:1 ok"));
		pluginAction(QStringLiteral("NppStripIpAndHost"), QStringLiteral("Undo Last Strip"))->trigger();
		QCOMPARE(text(), QStringLiteral("server 10.1.2.3 at db.example.com, ::1 ok"));
	}

	void reverseLines()
	{
		if (!loaded("ReverseLines"))
			QSKIP("ReverseLines not built");
		newDocument("one\ntwo\nthree");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		pluginAction(QStringLiteral("Reverse Lines"), QStringLiteral("Document"))->trigger();
		QCOMPARE(text(), QStringLiteral("three\ntwo\none"));
		newDocument("a\r\nb\r\nc\r\nd");
		sci(SCI_SETEOLMODE, SC_EOL_CRLF);
		sci(SCI_SETSEL, 0, 7); // "a\r\nb\r\nc"
		pluginAction(QStringLiteral("Reverse Lines"), QStringLiteral("Selection"))->trigger();
		QCOMPARE(text(), QStringLiteral("c\r\nb\r\na\r\nd"));
	}

	void visualStudioLineCopy()
	{
		if (!loaded("VisualStudioLineCopy"))
			QSKIP("VisualStudioLineCopy not built");
		newDocument("one\ntwo\nthree\n");
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(view()->hasFocus());
		sci(SCI_GOTOPOS, 5); // in "two"
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("two\n"));
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_X, Qt::ControlModifier);
		QCOMPARE(text(), QStringLiteral("one\nthree\n"));
		// with a selection: NotePadLX's own Copy
		sci(SCI_SETSEL, 0, 2);
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("on"));
	}

	void inputSequence()
	{
		if (!loaded("InputSequence"))
			QSKIP("InputSequence not built");
		void* lib = ::dlopen(NPLX_PORTS_DIR "/InputSequence/InputSequence.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		using ValueFn = const char* (*)(const char*, int);
		auto value = reinterpret_cast<ValueFn>(::dlsym(lib, "nplxInputSequenceValue"));
		QVERIFY(value);
		auto v = [&](const char* in, int n) { return QString::fromUtf8(value(in, n)); };
		QCOMPARE(v("1", 2), QStringLiteral("3"));
		QCOMPARE(v("0+5", 2), QStringLiteral("10"));
		QCOMPARE(v("10-1", 3), QStringLiteral("7"));
		QCOMPARE(v("1:3", 0), QStringLiteral("001"));
		QCOMPARE(v("ff+1::16", 1), QStringLiteral("100"));
		QCOMPARE(v("a", 26), QStringLiteral("aa"));
		QCOMPARE(v("X+2", 1), QStringLiteral("Z"));
		QCOMPARE(v("ID-1+1;", 1), QStringLiteral("ID-2;"));
		QCOMPARE(v("-5+2", 3), QStringLiteral("1"));
		QCOMPARE(v("", 0), QString());
		::dlclose(lib);
	}

	void hlasmLexer()
	{
		if (!loaded("HLASMLexer"))
			QSKIP("HLASMLexer not built");
		// the language is in the Language menu
		QAction* hlasm = nullptr;
		for (QAction* a : _npp->findChildren<QAction*>())
			if (a->text() == QStringLiteral("HLASM") && a->data().toInt() >= IDM_LANG_EXTERNAL && a->data().toInt() <= IDM_LANG_EXTERNAL_LIMIT)
				hlasm = a;
		QVERIFY(hlasm);

		// a .mlc file is HLASM by its extension (HLASMLexer.xml: ext="mlc mac cpy"), lexed by the plugin
		open(writeFile(QStringLiteral("hello.mlc"), "* A COMMENT\nHELLO    CSECT\n         BR    14\n"));
		char lexer[32] = {};
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		QCOMPARE(QByteArray(lexer), QByteArray("HLASM"));
		sci(SCI_COLOURISE, 0, -1);
		QCOMPARE(sci(SCI_GETSTYLEAT, 2), 4);  // S_COMMENT
		QCOMPARE(sci(SCI_GETSTYLEAT, 13), 1); // S_LABEL ("HELLO")

		// chosen from the menu on another document
		newDocument("* X\n");
		hlasm->trigger();
		std::memset(lexer, 0, sizeof lexer);
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		QCOMPARE(QByteArray(lexer), QByteArray("HLASM"));
		// its styles were copied to the plugins config folder (Style Configurator edits are saved there)
		QVERIFY(QFile::exists(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/HLASMLexer.xml")));
	}

	void ocamlLexer()
	{
		if (!loaded("OCamlLexer"))
			QSKIP("OCamlLexer not built");
		QCOMPARE(lexerOf(QStringLiteral("hello.ml"), "(* comment *)\nlet x = 1\n"), QByteArray("OCaml"));
		QVERIFY(sci(SCI_GETSTYLEAT, 2) != sci(SCI_GETSTYLEAT, 15)); // the comment and "let" are styled apart
	}

	void pluginDemo()
	{
		if (!loaded("NppPluginDemo"))
			QSKIP("NppPluginDemo not built");
		// Close HTML/XML tag automatically
		open(writeFile(QStringLiteral("demo.xml"), ""));
		pluginAction(QStringLiteral("Notepad++ Plugin Demo"), QStringLiteral("Close HTML/XML tag automatically"))->trigger();
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(view()->hasFocus());
		QTest::keyClicks(QApplication::focusWidget(), QStringLiteral("<item a=\"1\">"));
		QCOMPARE(text(), QStringLiteral("<item a=\"1\"></item>"));
		pluginAction(QStringLiteral("Notepad++ Plugin Demo"), QStringLiteral("Close HTML/XML tag automatically"))->trigger();
		// Current File Name
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		pluginAction(QStringLiteral("Notepad++ Plugin Demo"), QStringLiteral("Current File Name"))->trigger();
		QCOMPARE(text(), QStringLiteral("demo.xml"));
	}

	void nppFavorites()
	{
		if (!loaded("NppFavorites"))
			QSKIP("NppFavorites not built");
		// the first favorite is /etc/hosts (the defaults written at the first start)
		QAction* hosts = pluginAction(QStringLiteral("NppFavorites"), QStringLiteral("/etc/hosts"));
		QVERIFY(hosts);
		QVERIFY(pluginAction(QStringLiteral("NppFavorites"), QStringLiteral("Manage Favorites")));
		if (QFile::exists(QStringLiteral("/etc/hosts")))
		{
			hosts->trigger();
			QCOMPARE(QString::fromWCharArray(view()->getCurrentBuffer()->getFullPathName()), QStringLiteral("/etc/hosts"));
		}
	}

	void simplifyJson()
	{
		if (!loaded("SimplifyJson"))
			QSKIP("SimplifyJson not built");
		newDocument("{\"a\": [1, 2.50, {\"b\": null}], \"s\": \"x\\\"y\"}");
		pluginAction(QStringLiteral("Simplify JSON"), QStringLiteral("Minify JSON"))->trigger();
		QCOMPARE(text(), QStringLiteral("{\"a\":[1,2.50,{\"b\":null}],\"s\":\"x\\\"y\"}"));
		pluginAction(QStringLiteral("Simplify JSON"), QStringLiteral("Beautify JSON"))->trigger();
		QVERIFY(text().startsWith(QStringLiteral("{\n  \"a\": [\n    1,\n    2.50,")));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("{\"a\":[1,2.50,{\"b\":null}],\"s\":\"x\\\"y\"}"));
		// escape / unescape the selection only
		newDocument("say: he said \"hi\"\tthen");
		sci(SCI_SETSEL, 5, 26);
		pluginAction(QStringLiteral("Simplify JSON"), QStringLiteral("Escape JSON String"))->trigger();
		QCOMPARE(text(), QStringLiteral("say: \"he said \\\"hi\\\"\\tthen\""));
		sci(SCI_SETSEL, 5, sci(SCI_GETLENGTH));
		pluginAction(QStringLiteral("Simplify JSON"), QStringLiteral("Unescape JSON String"))->trigger();
		QCOMPARE(text(), QStringLiteral("say: he said \"hi\"\tthen"));
	}

	void pluginKeyClash()
	{
		if (!loaded("SimplifyJson") || !loaded("NppFavorites"))
			QSKIP("SimplifyJson or NppFavorites not built");
		// a key held by two commands works for neither: NotePadLX keeps its own (Ctrl+Alt+B selects between braces),
		// the plugin commands that ask for it (NppFavorites, Simplify JSON) have none
		const QKeySequence key(QStringLiteral("Ctrl+Alt+B"));
		QVERIFY(pluginAction(QStringLiteral("NppFavorites"), QStringLiteral("Manage Favorites"))->shortcuts().isEmpty());
		QVERIFY(pluginAction(QStringLiteral("Simplify JSON"), QStringLiteral("Beautify JSON"))->shortcuts().isEmpty());
		QTest::keyClick(view(), Qt::Key_B, Qt::ControlModifier | Qt::AltModifier); // no ambiguity
		// between plugins, the first loaded keeps the key (they load in their folders' order): Ctrl+Alt+M is asked for
		// by JSTool's JSFormat, Location Navigate's Mark Changed Line, Markdown_with_Mermaid's preview and Simplify
		// JSON's Minify
		struct Asker { const char* folder; const char* plugin; const char* item; };
		const Asker askers[] = { { "ComparePlus", "ComparePlus", "Compare file/selection to Clipboard" }, { "JSTool", "&JSTool", "JS&Format" }, { "LocationNavigate", "Location Navigate", "Mark Changed Line" },
			{ "MarkdownWithMermaid", "Markdown_with_Mermaid", "Markdown_with_Mermaid: show/hide preview" },
			{ "SimplifyJson", "Simplify JSON", "Minify JSON" } };
		bool held = false;
		for (const Asker& asker : askers)
		{
			if (!loaded(asker.folder))
				continue;
			QAction* action = pluginAction(QString::fromLatin1(asker.plugin), QString::fromLatin1(asker.item));
			QVERIFY2(action, asker.item);
			if (!held)
				QCOMPARE(action->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+M")));
			else
				QVERIFY2(action->shortcuts().isEmpty(), asker.item);
			held = true;
		}
		// the keys nobody else has stay
		// (Ctrl+Alt+1: ComparePlus's Set as First to Compare, loaded before NppFavorites' first favorite)
		if (loaded("ComparePlus"))
		{
			QCOMPARE(pluginAction(QStringLiteral("ComparePlus"), QStringLiteral("Set as First to Compare"))->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+1")));
			QVERIFY(pluginAction(QStringLiteral("NppFavorites"), QStringLiteral("/etc/hosts"))->shortcuts().isEmpty());
		}
		else
			QCOMPARE(pluginAction(QStringLiteral("NppFavorites"), QStringLiteral("/etc/hosts"))->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+1")));
	}

	void selectToClipboard()
	{
		if (!loaded("SelectToClipboard"))
			QSKIP("SelectToClipboard not built");
		QAction* toggle = pluginAction(QStringLiteral("SelectToClipboard"), QStringLiteral("Auto copy selection to clipboard"));
		QVERIFY(toggle && !toggle->isChecked());
		newDocument("alpha beta gamma");
		QGuiApplication::clipboard()->setText(QStringLiteral("before"));
		sci(SCI_SETSEL, 0, 5);
		QTest::qWait(250);
		QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("before")); // off: nothing copied
		toggle->trigger();
		QVERIFY(toggle->isChecked());
		sci(SCI_SETSEL, 6, 10);
		view()->repaint(); // Scintilla reports the new selection (SCN_UPDATEUI) when it paints
		QTRY_COMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("beta"));
		toggle->trigger();
		QVERIFY(!toggle->isChecked());
	}

	void colorPicker()
	{
		if (!loaded("ColorPicker"))
			QSKIP("ColorPicker not built");
		void* lib = ::dlopen(NPLX_PORTS_DIR "/ColorPicker/ColorPicker.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		using ParseFn = unsigned (*)(const char*);
		using ReformatFn = int (*)(const char*, int, int, int, int, int, char*, int);
		using NotifyFn = void (*)(SCNotification*);
		auto parse = reinterpret_cast<ParseFn>(::dlsym(lib, "nplxColorPickerParse"));
		auto reformat = reinterpret_cast<ReformatFn>(::dlsym(lib, "nplxColorPickerReformat"));
		auto notify = reinterpret_cast<NotifyFn>(::dlsym(lib, "beNotified"));
		QVERIFY(parse && reformat && notify);
		QCOMPARE(parse("#fff"), 0xFFFFFFFFu);
		QCOMPARE(parse("#12345678"), 0x12345678u);
		QCOMPARE(parse("#1234"), 0x11223344u);
		QCOMPARE(parse("#12345"), 0u);
		QCOMPARE(parse("#ggg"), 0u);
		char out[16];
		const auto fmt = [&](const char* like, int r, int g, int b, int a, int alpha) {
			return reformat(like, r, g, b, a, alpha, out, sizeof(out)) ? QString::fromLatin1(out) : QString();
		};
		QCOMPARE(fmt("#abc", 0x11, 0x22, 0x33, 255, 0), QStringLiteral("#123"));     // short form, lower case kept
		QCOMPARE(fmt("#abc", 0x12, 0x22, 0x33, 255, 0), QStringLiteral("#122233"));  // no short form
		QCOMPARE(fmt("#ABCDEF", 1, 2, 255, 128, 1), QStringLiteral("#0102FF80"));    // alpha added
		QCOMPARE(fmt("#ABCDEF80", 1, 2, 255, 255, 1), QStringLiteral("#0102FFFF")); // alpha kept
		// resting the mouse on a code shows the swatch; on other text it does not
		newDocument("color: #FF8000; width: 10px");
		SCNotification n{};
		n.nmhdr.hwndFrom = view();
		n.nmhdr.code = SCN_DWELLSTART;
		n.position = 20; // "width"
		notify(&n);
		QWidget* swatch = nullptr;
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->objectName() == QStringLiteral("ColorPickerSwatch"))
				swatch = w;
		QVERIFY(!swatch || !swatch->isVisible());
		n.position = 10; // in "#FF8000"
		notify(&n);
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->objectName() == QStringLiteral("ColorPickerSwatch"))
				swatch = w;
		QVERIFY(swatch && swatch->isVisible());
		swatch->hide();
	}

	void editorConfig()
	{
		if (!loaded("EditorConfig"))
			QSKIP("EditorConfig not built");
		QDir(_tmp.path()).mkpath(QStringLiteral("ec/sub"));
		writeFile(QStringLiteral("ec/.editorconfig"),
			"root = true\n[*]\nindent_style = space\nindent_size = 3\n"
			"[*.{c,h}]\nindent_style = tab\ntab_width = 6\n"
			"[sub/**.txt]\ntrim_trailing_whitespace = true\ninsert_final_newline = true\nend_of_line = crlf\n");
		// opened: indentation and tab width
		open(writeFile(QStringLiteral("ec/main.c"), "int x;\n"));
		QCOMPARE(sci(SCI_GETUSETABS), 1);
		QCOMPARE(sci(SCI_GETTABWIDTH), 6);
		QCOMPARE(sci(SCI_GETINDENT), 3); // indent_size from [*]
		open(writeFile(QStringLiteral("ec/notes.md"), "x\n"));
		QCOMPARE(sci(SCI_GETUSETABS), 0);
		QCOMPARE(sci(SCI_GETINDENT), 3);
		QCOMPARE(sci(SCI_GETTABWIDTH), 3);
		// saved: trailing whitespace, final newline, line endings
		const QString txt = writeFile(QStringLiteral("ec/sub/a.txt"), "one  \ntwo\t");
		open(txt);
		sci(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("3"));
		_npp->command(IDM_FILE_SAVE);
		QFile f(txt);
		QVERIFY(f.open(QIODevice::ReadOnly));
		QCOMPARE(f.readAll(), QByteArray("one\r\ntwo\t3\r\n"));
		// .editorconfig files are INI
		open(_tmp.filePath(QStringLiteral("ec/.editorconfig")));
		QCOMPARE(int(_npp->getCurrentBuffer()->getLangType()), int(L_INI));
	}

	void selectNLaunch()
	{
		if (!loaded("SelectNLaunch"))
			QSKIP("SelectNLaunch not built");
		// the default commands of SelectNLaunch.ini, in the file's order, then the base commands
		QStringList items;
		for (QAction* a : _npp->menuBar()->actions())
			if (a->menu() && a->menu()->title() == QStringLiteral("&Plugins"))
				for (QAction* p : a->menu()->actions())
					if (p->menu() && p->menu()->title() == QStringLiteral("Select 'N' Launch"))
						for (QAction* item : p->menu()->actions())
							items << (item->isSeparator() ? QStringLiteral("-") : item->text());
		QCOMPARE(items, QStringList({ QStringLiteral("Selection to PDF"), QStringLiteral("Base64 to PDF"),
			QStringLiteral("Selection to Certificate"), QStringLiteral("Selection to CRL"), QStringLiteral("-"),
			QStringLiteral("Edit User Commands"), QStringLiteral("About") }));
	}

	void vscodeKeymap()
	{
		if (!loaded("VSCodeKeymap"))
			QSKIP("VSCodeKeymap not built");
		QAction* toggle = pluginAction(QStringLiteral("VSCode Keymap NPP"), QStringLiteral("Toggle VSCode Strict Keymap"));
		QVERIFY(toggle && toggle->isChecked()); // on once installed
		newDocument("one\ntwo  \nthree\n");
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(view()->hasFocus());
		QWidget* w = QApplication::focusWidget();
		const auto key = [&](Qt::Key k, Qt::KeyboardModifiers m) { QTest::keyClick(w, k, m); };
		// Alt+Down: move line down; Ctrl+Shift+K: delete line
		sci(SCI_GOTOPOS, 0);
		key(Qt::Key_Down, Qt::AltModifier);
		QCOMPARE(text(), QStringLiteral("two  \none\nthree\n"));
		key(Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
		QCOMPARE(text(), QStringLiteral("two  \nthree\n"));
		// the chord Ctrl+K, Ctrl+X: trim trailing whitespace
		key(Qt::Key_K, Qt::ControlModifier);
		key(Qt::Key_X, Qt::ControlModifier);
		QCOMPARE(text(), QStringLiteral("two\nthree\n"));
		// Ctrl+L: select the line, then the next
		sci(SCI_GOTOPOS, 0);
		key(Qt::Key_L, Qt::ControlModifier);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 4);
		key(Qt::Key_L, Qt::ControlModifier);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 10);
		// Shift+Alt+Down: copy line down (no selection)
		sci(SCI_GOTOPOS, 0);
		key(Qt::Key_Down, Qt::ShiftModifier | Qt::AltModifier);
		QCOMPARE(text(), QStringLiteral("two\ntwo\nthree\n"));
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 1);
		// Ctrl+Shift+] arrives as Ctrl+Shift+} on a US keyboard: Ctrl+] indents
		key(Qt::Key_BracketRight, Qt::ControlModifier);
		QVERIFY(text().startsWith(QStringLiteral("two\n")) && sci(SCI_GETLINEINDENTATION, 1) > 0);
		// a reserved key does nothing; typing is untouched
		key(Qt::Key_F12, Qt::NoModifier);
		QTest::keyClicks(w, QStringLiteral("(x)"));
		QVERIFY(text().contains(QStringLiteral("(x)")));
		// off: Ctrl+Shift+K is no longer "delete line"
		toggle->trigger();
		QVERIFY(!toggle->isChecked());
		const QString before = text();
		key(Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
		QCOMPARE(text(), before);
		toggle->trigger();
	}

	void bplist()
	{
		if (!loaded("NppBplistPlugin"))
			QSKIP("NppBplistPlugin not built");
		void* lib = ::dlopen("libplist-2.0.so.4", RTLD_NOW);
		if (!lib)
			QSKIP("libplist not installed");
		::dlclose(lib);
		// {"name": "café", "n": 42} as a binary plist (Python plistlib)
		static const char bin[] = "\x62\x70\x6c\x69\x73\x74\x30\x30\xd2\x01\x02\x03\x04\x51\x6e\x54\x6e\x61\x6d\x65\x10\x2a\x64\x00\x63\x00\x61\x00\x66\x00\xe9\x08\x0d\x0f\x14\x16\x00\x00\x00\x00\x00\x00\x01\x01\x00\x00\x00\x00\x00\x00\x00\x05\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x1f";
		const QString path = writeFile(QStringLiteral("test.plist"), QByteArray(bin, sizeof(bin) - 1));
		open(path);
		QVERIFY(text().contains(QStringLiteral("<key>name</key>")));
		QVERIFY(text().contains(QStringLiteral("<string>café</string>")));
		QVERIFY(text().contains(QStringLiteral("<integer>42</integer>")));
		QCOMPARE(sci(SCI_GETMODIFY), 0);
		// edited and saved: binary on disk, XML in the editor
		QString xml = text();
		xml.replace(QStringLiteral("<integer>42</integer>"), QStringLiteral("<integer>43</integer>"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(xml.toUtf8().constData()));
		_npp->command(IDM_FILE_SAVE);
		QFile f(path);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray saved = f.readAll();
		QVERIFY(saved.startsWith("bplist00"));
		QVERIFY(saved.contains(char(43)));
		QVERIFY(text().contains(QStringLiteral("<integer>43</integer>")));
		QCOMPARE(sci(SCI_GETMODIFY), 0);
		_npp->command(IDM_FILE_CLOSE);
	}

	void modernMarkdownViewer()
	{
		if (!loaded("ModernMarkdownViewer"))
			QSKIP("ModernMarkdownViewer not built");
		void* lib = ::dlopen(NPLX_PORTS_DIR "/ModernMarkdownViewer/ModernMarkdownViewer.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto widget = reinterpret_cast<void* (*)()>(::dlsym(lib, "nplxMarkdownPreviewWidget"));
		QVERIFY(widget);
		open(writeFile(QStringLiteral("readme.md"),
			"---\ntitle: \"My doc\"\n---\n# Heading\n\n| a | b |\n|---|---|\n| 1 | 2 |\n\n- [x] done\n\n`code` and **bold**\n"));
		QAction* toggle = pluginAction(QStringLiteral("NMD - Markdown Preview"), QStringLiteral("Toggle Preview"));
		QVERIFY(toggle);
		toggle->trigger();
		auto* preview = static_cast<QTextBrowser*>(widget());
		QVERIFY(preview);
		QTRY_VERIFY(preview->isVisible());
		QVERIFY(toggle->isChecked());
		const QString shown = preview->document()->toPlainText();
		QVERIFY(shown.contains(QStringLiteral("Heading")));
		QVERIFY(shown.contains(QStringLiteral("My doc")));     // front matter, as a table
		QVERIFY(!shown.contains(QStringLiteral("---")));
		QVERIFY(shown.contains(QStringLiteral("done")));
		QVERIFY(!shown.contains(QStringLiteral("**")));
		QCOMPARE(preview->document()->rootFrame()->childFrames().size() > 0, true); // the tables
		// typing updates it
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 12, reinterpret_cast<LPARAM>("\nNew line!\n"));
		QTRY_VERIFY(preview->document()->toPlainText().contains(QStringLiteral("New line!")));
		toggle->trigger();
		QTRY_VERIFY(!preview->isVisible());
		QVERIFY(!toggle->isChecked());
		_npp->command(IDM_FILE_CLOSE);
	}

	void chineseConverter()
	{
		if (!loaded("ChineseConverter"))
			QSKIP("ChineseConverter not built");
		void* lib = ::dlopen("libopencc.so.1.1", RTLD_NOW);
		if (!lib || !QFile::exists(QStringLiteral("/usr/share/opencc/s2t.json")))
			QSKIP("OpenCC not installed");
		::dlclose(lib);
		newDocument("汉字 简体 abc");
		selectAll();
		pluginAction(QStringLiteral("Chinese Converter"), QStringLiteral("簡體到繁體"))->trigger();
		QCOMPARE(text(), QStringLiteral("漢字 簡體 abc"));
		selectAll();
		pluginAction(QStringLiteral("Chinese Converter"), QStringLiteral("繁體到簡體"))->trigger();
		QCOMPARE(text(), QStringLiteral("汉字 简体 abc"));
		// only the selection
		sci(SCI_SETSEL, 0, 6); // "汉字" (UTF-8: 3 bytes each)
		pluginAction(QStringLiteral("Chinese Converter"), QStringLiteral("簡體到繁體"))->trigger();
		QCOMPARE(text(), QStringLiteral("漢字 简体 abc"));
	}

	void nppCrossCheck()
	{
		if (!loaded("NppCrossCheck"))
			QSKIP("NppCrossCheck not built");
		newDocument("Berlin\nRome // capital\nTokyo\nrome\nOslo\n\nROME\nTokyo\nLima\n");
		pluginAction(QStringLiteral("NppCrossCheck"), QStringLiteral("CrossCheck"))->trigger();
		const QString out = text();
		QVERIFY(out.contains(QStringLiteral("     COMMON (2)\n=====================\n L1  L2\n---------\n 02   1   Rome // capital\n  1   1   Tokyo\n")));
		QVERIFY(out.contains(QStringLiteral("   LIST 1 ONLY (2)\n=====================\n  #\n-----\n  1   Berlin\n  1   Oslo\n")));
		QVERIFY(out.contains(QStringLiteral("   LIST 2 ONLY (1)\n=====================\n  #\n-----\n  1   Lima\n")));
		QVERIFY(out.contains(QStringLiteral("[Info]: Content after \"//\"")));
		QVERIFY(!out.contains(QLatin1Char('\r'))); // the document's line ending
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("Berlin\nRome // capital\nTokyo\nrome\nOslo\n\nROME\nTokyo\nLima\n"));
		// its Alt+L is the Language menu's key: left off
		QVERIFY(pluginAction(QStringLiteral("NppCrossCheck"), QStringLiteral("CrossCheck"))->shortcuts().isEmpty());
	}

	void tcSyslogFinder()
	{
		if (!loaded("TCSyslogFinder"))
			QSKIP("TCSyslogFinder not built");
		QDir(_tmp.path()).mkpath(QStringLiteral("tclogs"));
		const QString older = writeFile(QStringLiteral("tclogs/tcserver1.syslog"), "old\n");
		const QString newer = writeFile(QStringLiteral("tclogs/tcserver2.syslog"),
			"start\nMYAPP INFO ready\nother line\nMYAPP ERROR failed\nend\n");
		writeFile(QStringLiteral("tclogs/other.txt"), "not a syslog\n");
		{
			QFile f(older);
			QVERIFY(f.open(QIODevice::ReadWrite));
			QVERIFY(f.setFileTime(QDateTime::currentDateTime().addDays(-1), QFileDevice::FileModificationTime));
		}
		const QString ini = QString::fromStdWString(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/TCSyslogFinder.ini");
		QDir().mkpath(QFileInfo(ini).absolutePath());
		QFile conf(ini);
		QVERIFY(conf.open(QIODevice::WriteOnly));
		conf.write(QStringLiteral("[Settings]\nSyslogPath=%1\nCustomPrefix=MYAPP\n").arg(_tmp.filePath(QStringLiteral("tclogs"))).toUtf8());
		conf.close();
		pluginAction(QStringLiteral("TC Syslog Finder"), QStringLiteral("Open Latest TC Syslog"))->trigger();
		QCOMPARE(QString::fromWCharArray(_npp->getCurrentBuffer()->getFullPathName()), newer);
		QTRY_COMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), sci(SCI_GETLINECOUNT) - 1); // at its end
		// the lines with the prefix, by level
		const auto indicators = _npp->pluginsManager()->swapIndicatorsForTests(); // the other ports took them all
		pluginAction(QStringLiteral("TC Syslog Finder"), QStringLiteral("Highlight Lines Containing Prefix by Level"))->trigger();
		_npp->pluginsManager()->swapIndicatorsForTests(indicators);
		const auto indicatorsAt = [&](Sci_Position pos) { return sci(SCI_INDICATORALLONFOR, pos); };
		const Sci_Position infoLine = sci(SCI_POSITIONFROMLINE, 1), otherLine = sci(SCI_POSITIONFROMLINE, 2), errorLine = sci(SCI_POSITIONFROMLINE, 3);
		QVERIFY(indicatorsAt(infoLine) != 0);
		QVERIFY(indicatorsAt(errorLine) != 0);
		QVERIFY(indicatorsAt(infoLine) != indicatorsAt(errorLine)); // another color
		QCOMPARE(indicatorsAt(otherLine), 0);
		// again: cleared
		pluginAction(QStringLiteral("TC Syslog Finder"), QStringLiteral("Highlight Lines Containing Prefix by Level"))->trigger();
		QCOMPARE(indicatorsAt(errorLine), 0);
		if (_npp->getCurrentBuffer()->isMonitoringOn())
			_npp->command(IDM_VIEW_MONITORING);
		_npp->command(IDM_FILE_CLOSE);
	}

	void sqlColumnHighlighter()
	{
		if (!loaded("SQLColumnHighlighter"))
			QSKIP("SQLColumnHighlighter not built");
		const QByteArray sql = "INSERT INTO users (id, name, email) VALUES (1, 'Alice', 'a@example.com'), (2, 'Bob', 'b@x');";
		newDocument(sql);
		const auto at = [&](const char* what, int nth = 0) {
			int from = 0, pos = -1;
			for (int i = 0; i <= nth; ++i)
				from = (pos = sql.indexOf(what, from)) + 1;
			return pos;
		};
		// the caret in the column "name": its values are highlighted
		sci(SCI_GOTOPOS, at("name") + 1);
		view()->repaint();
		QTRY_VERIFY(sci(SCI_INDICATORALLONFOR, at("'Alice'") + 1) != 0);
		QVERIFY(sci(SCI_INDICATORALLONFOR, at("'Bob'") + 1) != 0); // every row
		QCOMPARE(sci(SCI_INDICATORALLONFOR, at("'a@example.com'") + 1), 0);
		// a value selected (double-click): its column
		sci(SCI_SETSEL, at("'b@x'"), at("'b@x'") + 5);
		pluginAction(QStringLiteral("SQL Column Highlighter"), QStringLiteral("Highlight at caret"))->trigger();
		QVERIFY(sci(SCI_INDICATORALLONFOR, at("email") + 1) != 0);
		// the caret elsewhere: cleared
		sci(SCI_GOTOPOS, 2);
		view()->repaint();
		QTRY_COMPARE(sci(SCI_INDICATORALLONFOR, at("email") + 1), 0);
	}

	void pork2Sausage()
	{
		if (!loaded("Pork2Sausage"))
			QSKIP("Pork2Sausage not built");
		// the default commands: gzip + base64 and back, with quotes and $ in the text
		const QString original = QStringLiteral("say \"hi\" $HOME `x` 'q' \u00e9t\u00e9");
		newDocument(("before " + original + " after").toUtf8());
		sci(SCI_SETSEL, 7, 7 + original.toUtf8().size());
		pluginAction(QStringLiteral("Pork to Sausage"), QStringLiteral("zip selected text && to base64"))->trigger();
		const QByteArray zipped = text().mid(7, text().size() - 13).toUtf8();
		QVERIFY(!zipped.isEmpty());
		QVERIFY(zipped != original);
		QVERIFY(!QByteArray::fromBase64(zipped, QByteArray::AbortOnBase64DecodingErrors).isEmpty());
		QVERIFY(text().startsWith("before ") && text().endsWith(" after"));
		pluginAction(QStringLiteral("Pork to Sausage"), QStringLiteral("decode selected base64 text && unzip"))->trigger();
		QCOMPARE(text(), "before " + original + " after");
	}

	void selectQuotedText()
	{
		if (!loaded("SelectQuotedText"))
			QSKIP("SelectQuotedText not built");
		open(writeFile(QStringLiteral("quoted.cpp"), "int x = f(\"hello world\", other);\n"));
		sci(SCI_COLOURISE, 0, -1);
		QAction* select = pluginAction(QStringLiteral("SelectQuotedText"), QStringLiteral("Select quoted text"));
		QCOMPARE(select->shortcut(), QKeySequence(QStringLiteral("Alt+'")));
		sci(SCI_GOTOPOS, 14); // in "hello world"
		select->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 11);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 22);
		sci(SCI_GOTOPOS, 26); // in other: the word
		select->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 25);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 30);
		_npp->command(IDM_FILE_CLOSE);
	}

	void languageSelector()
	{
		if (!loaded("LanguageSelector"))
			QSKIP("LanguageSelector not built");
		auto dialogOf = reinterpret_cast<QDialog* (*)()>(dlsym(dlopen(NPLX_PORTS_DIR "/LanguageSelector/LanguageSelector.so", RTLD_NOW | RTLD_NOLOAD), "nplxLanguageSelectorDialog"));
		QVERIFY(dialogOf);
		newDocument("print('hi')\n");
		QVERIFY(!dialogOf()); // auto-show is off (initTestCase)
		pluginAction(QStringLiteral("Language Selector"), QStringLiteral("Select Language"))->trigger();
		QDialog* dlg = dialogOf();
		QVERIFY(dlg && dlg->isVisible());
		auto* combo = dlg->findChild<QComboBox*>();
		auto* favorite = dlg->findChild<QCheckBox*>();
		QCOMPARE(combo->itemText(0), QStringLiteral("All languages")); // no favourites yet
		QVERIFY(combo->count() > 90);
		// pin three: at most two (MaxFavorites=2), the oldest goes
		for (const char* name : { "Rust", "Go", "Python" })
		{
			combo->setCurrentIndex(combo->findText(QString::fromLatin1(name)));
			favorite->click();
			QVERIFY(favorite->isChecked());
		}
		QCOMPARE(combo->itemText(0), QStringLiteral("Favourites"));
		QCOMPARE(combo->itemText(1), QStringLiteral("Python"));
		QCOMPARE(combo->itemText(2), QStringLiteral("Go"));
		QCOMPARE(combo->itemText(3), QStringLiteral("All languages"));
		QCOMPARE(combo->currentText(), QStringLiteral("Python"));
		dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
		QTRY_VERIFY(!dialogOf());
		QCOMPARE(_npp->getCurrentBuffer()->getLangType(), L_PYTHON);
		const QString ini = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/LanguageSelector.ini");
		QFile f(ini);
		QVERIFY(f.open(QIODevice::ReadOnly));
		QVERIFY(f.readAll().contains(QByteArray("FavoriteIDs=") + QByteArray::number(L_PYTHON) + "," + QByteArray::number(L_GOLANG)));
		f.close();
		// auto-show on: a new tab asks for its language; an opened file does not
		QTimer::singleShot(0, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("LanguageSelectorSettings"))
				{
					w->findChild<QCheckBox*>()->setChecked(true);
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
				}
		});
		pluginAction(QStringLiteral("Language Selector"), QStringLiteral("Settings"))->trigger();
		open(writeFile(QStringLiteral("langsel.py"), "x = 1\n"));
		QVERIFY(!dialogOf());
		_npp->command(IDM_FILE_NEW);
		QTRY_VERIFY(dialogOf());
		dialogOf()->reject();
		QTRY_VERIFY(!dialogOf());
		QTimer::singleShot(0, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("LanguageSelectorSettings"))
				{
					w->findChild<QCheckBox*>()->setChecked(false);
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
				}
		});
		pluginAction(QStringLiteral("Language Selector"), QStringLiteral("Settings"))->trigger();
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
	}

	void gitScm()
	{
		if (!loaded("GitSCM"))
			QSKIP("GitSCM not built");
		if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
			QSKIP("git not installed");
		auto panelOf = reinterpret_cast<QWidget* (*)()>(dlsym(dlopen(NPLX_PORTS_DIR "/GitSCM/GitSCM.so", RTLD_NOW | RTLD_NOLOAD), "nplxGitScmPanel"));
		QVERIFY(panelOf);
		const QString repo = _tmp.filePath(QStringLiteral("gitrepo"));
		QDir().mkpath(repo);
		auto git = [&](const QStringList& args) {
			QProcess p;
			p.setWorkingDirectory(repo);
			p.start(QStringLiteral("git"), QStringList{ QStringLiteral("-c"), QStringLiteral("user.name=t"), QStringLiteral("-c"), QStringLiteral("user.email=t@t") } + args);
			p.waitForFinished();
			return QString::fromUtf8(p.readAllStandardOutput());
		};
		git({ QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("trunk") });
		writeFile(QStringLiteral("gitrepo/a file.txt"), "one\n");
		git({ QStringLiteral("add"), QStringLiteral(".") });
		git({ QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("first") });
		const QString file = writeFile(QStringLiteral("gitrepo/a file.txt"), "one\ntwo\n");
		writeFile(QStringLiteral("gitrepo/new.txt"), "new\n");
		open(file);
		pluginAction(QStringLiteral("Git SCM"), QStringLiteral("Git Docking Panel"))->trigger();
		QWidget* panel = panelOf();
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* list = panel->findChild<QTreeWidget*>();
		auto* branch = panel->findChildren<QLineEdit*>().value(0);
		QTRY_COMPARE(list->topLevelItemCount(), 2);
		QCOMPARE(branch->text(), QStringLiteral("trunk"));
		QTreeWidgetItem* modified = list->findItems(QStringLiteral("a file.txt"), Qt::MatchExactly, 2).value(0);
		QVERIFY(modified);
		QCOMPARE(modified->text(0), QStringLiteral(" "));
		QCOMPARE(modified->text(1), QStringLiteral("M"));
		QVERIFY(!list->findItems(QStringLiteral("new.txt"), Qt::MatchExactly, 2).isEmpty());
		QCOMPARE(list->findItems(QStringLiteral("new.txt"), Qt::MatchExactly, 2).value(0)->text(0), QStringLiteral("?"));
		// double-click in W: git add; in I: unstage
		modified->setSelected(true);
		emit list->itemDoubleClicked(modified, 1);
		QTRY_COMPARE(git({ QStringLiteral("status"), QStringLiteral("--porcelain"), QStringLiteral("--"), QStringLiteral("a file.txt") }), QStringLiteral("M  \"a file.txt\"\n"));
		QTRY_VERIFY(list->findItems(QStringLiteral("a file.txt"), Qt::MatchExactly, 2).value(0)
			&& list->findItems(QStringLiteral("a file.txt"), Qt::MatchExactly, 2).value(0)->text(0) == QLatin1String("M"));
		modified = list->findItems(QStringLiteral("a file.txt"), Qt::MatchExactly, 2).value(0);
		list->clearSelection();
		modified->setSelected(true);
		emit list->itemDoubleClicked(modified, 0);
		QTRY_COMPARE(git({ QStringLiteral("status"), QStringLiteral("--porcelain"), QStringLiteral("--"), QStringLiteral("a file.txt") }), QStringLiteral(" M \"a file.txt\"\n"));
		// the menu's Add File: the current file
		pluginAction(QStringLiteral("Git SCM"), QStringLiteral("&Add File"))->trigger();
		QTRY_COMPARE(git({ QStringLiteral("status"), QStringLiteral("--porcelain"), QStringLiteral("--"), QStringLiteral("a file.txt") }), QStringLiteral("M  \"a file.txt\"\n"));
		pluginAction(QStringLiteral("Git SCM"), QStringLiteral("Git Docking Panel"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSE);
	}

	void indentByFold()
	{
		if (!loaded("IndentByFold"))
			QSKIP("IndentByFold not built");
		open(writeFile(QStringLiteral("ibf.c"), "int f()\n{\nint x;\nif (x) {\nx++;\n}\nreturn x;\n}\n"));
		sci(SCI_SETTABWIDTH, 4);
		sci(SCI_COLOURISE, 0, -1);
		pluginAction(QStringLiteral("&Indent By Fold"), QStringLiteral("Reindent File"))->trigger();
		QList<int> indents;
		for (int line = 0; line < 8; ++line)
			indents << int(sci(SCI_GETLINEINDENTATION, line));
		QCOMPARE(indents, (QList<int>{ 0, 0, 4, 4, 8, 4, 4, 0 }));
		sci(SCI_UNDO); // one undo action
		QCOMPARE(text(), QStringLiteral("int f()\n{\nint x;\nif (x) {\nx++;\n}\nreturn x;\n}\n"));
		_npp->command(IDM_FILE_CLOSE);
	}

	void tidyText()
	{
		if (!loaded("TidyText"))
			QSKIP("TidyText not built");
		const QString dirty = QStringLiteral("a\u00a0b x\u200by z\u00adw It\x19s \u201cq\u201d"); // curly quotes stay
		newDocument(dirty.toUtf8());
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(QStringLiteral("TidyText"), QStringLiteral("Highlight Non-Printing Characters"))->trigger();
		// TidyText stops without a message when NPPM_ALLOCATEINDICATOR has none left: the plugin range is 9-20, as in
		// Notepad++, and the ports loaded here ask for more than that together (the first users keep theirs)
		if (message.isEmpty())
			QSKIP("no plugin indicator left for TidyText (the other ports loaded in this test took 9-20)");
		QVERIFY2(message.startsWith(QStringLiteral("Found and highlighted 4 ")), qPrintable(message));
		// Next Match: the first one
		sci(SCI_GOTOPOS, 0);
		pluginAction(QStringLiteral("TidyText"), QStringLiteral("Next Match"))->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 1);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 3); // NBSP, 2 bytes
		sci(SCI_GOTOPOS, 0); // no selection: the whole document (else only the selection)
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(QStringLiteral("TidyText"), QStringLiteral("Replace Non-Printing Characters"))->trigger();
		QCOMPARE(message, QStringLiteral("Replaced 4 non-printing/mis-encoded character(s)."));
		QCOMPARE(text(), QStringLiteral("a b xy zw It\u2019s \u201cq\u201d")); // the chopped quote is restored
		sci(SCI_UNDO);
		QCOMPARE(text(), dirty);
		// the right-click menu entries
		const QString ctx = QString::fromStdWString(NppParameters::getInstance().getContextMenuPath());
		answerMessageBox();
		pluginAction(QStringLiteral("TidyText"), QStringLiteral("Add TidyText to Right-Click Menu"))->trigger();
		QFile f(ctx);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray xml = f.readAll();
		QCOMPARE(xml.count("PluginEntryName=\"TidyText\""), 8);
		QVERIFY(xml.contains("</ScintillaContextMenu>"));
		f.close();
		answerMessageBox();
		pluginAction(QStringLiteral("TidyText"), QStringLiteral("Add TidyText to Right-Click Menu"))->trigger();
		QVERIFY(f.open(QIODevice::ReadOnly));
		QCOMPARE(f.readAll().count("PluginEntryName=\"TidyText\""), 8); // not twice
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppConverter()
	{
		if (!loaded("NppConverter"))
			QSKIP("NppConverter not built");
		newDocument("x ABC\u00e9 y");
		sci(SCI_SETSEL, 2, 7);
		pluginAction(QStringLiteral("Converter"), QStringLiteral("ASCII -> HEX"))->trigger();
		QCOMPARE(text(), QStringLiteral("x 414243C3A9 y")); // converter.ini: uppercase, no spaces
		QCOMPARE(sci(SCI_GETSELECTIONEND) - sci(SCI_GETSELECTIONSTART), 10);
		pluginAction(QStringLiteral("Converter"), QStringLiteral("HEX -> ASCII"))->trigger();
		QCOMPARE(text(), QStringLiteral("x ABC\u00e9 y"));
		newDocument("41 42 43");
		selectAll();
		pluginAction(QStringLiteral("Converter"), QStringLiteral("HEX -> ASCII"))->trigger();
		QCOMPARE(text(), QStringLiteral("ABC"));
		_npp->command(IDM_FILE_CLOSE);
		// the panel
		auto panelOf = reinterpret_cast<QWidget* (*)()>(dlsym(dlopen(NPLX_PORTS_DIR "/NppConverter/NppConverter.so", RTLD_NOW | RTLD_NOLOAD), "nplxConverterPanel"));
		pluginAction(QStringLiteral("Converter"), QStringLiteral("Conversion Panel"))->trigger();
		QWidget* panel = panelOf();
		QVERIFY(panel);
		auto field = [&](const char* name) { return panel->findChild<QLineEdit*>(QString::fromLatin1(name)); };
		field("Decimal")->setText(QString());
		QTest::keyClicks(field("Decimal"), QStringLiteral("65"));
		QCOMPARE(field("Hexadecimal")->text(), QStringLiteral("41"));
		QCOMPARE(field("ASCII")->text(), QStringLiteral("A"));
		QCOMPARE(field("Binary")->text(), QStringLiteral("1000001"));
		QCOMPARE(field("Octal")->text(), QStringLiteral("101"));
		field("Hexadecimal")->clear();
		QTest::keyClicks(field("Hexadecimal"), QStringLiteral("zA"));  // z is refused
		QCOMPARE(field("Decimal")->text(), QStringLiteral("10"));
		bool lf = false;
		for (QLabel* l : panel->findChildren<QLabel*>())
			lf = lf || l->text() == QLatin1String("LF");
		QVERIFY(lf);
		_npp->command(IDM_FILE_CLOSE);
	}

	void securePad()
	{
		if (!loaded("SecurePad"))
			QSKIP("SecurePad not built");
		auto crypt = reinterpret_cast<void (*)(const char*, const char*, bool, std::string*)>(dlsym(dlopen(NPLX_PORTS_DIR "/SecurePad/SecurePad.so", RTLD_NOW | RTLD_NOLOAD), "nplxSecurePadCrypt"));
		QVERIFY(crypt);
		std::string out;
		crypt("BLOWFISH", "abcdefghijklmnopqrstuvwxyz", true, &out); // the Blowfish test vector, then the NUL block
		QCOMPARE(QString::fromStdString(out).left(16), QStringLiteral("324ED0FEF413A203"));
		QCOMPARE(out.size(), size_t(32));
		auto answerKey = [this](const QString& key) {
			QTimer::singleShot(0, this, [key] {
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->objectName() == QLatin1String("SecurePadKey") && w->isVisible())
					{
						w->findChild<QLineEdit*>(QStringLiteral("key"))->setText(key);
						w->findChild<QLineEdit*>(QStringLiteral("confirm"))->setText(key);
						w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
					}
			});
		};
		const QString secret = QStringLiteral("line one\nl\u00efne two \u20ac\n");
		newDocument(secret.toUtf8());
		answerKey(QStringLiteral("s3cret key"));
		pluginAction(QStringLiteral("SecurePad"), QStringLiteral("Encrypt Document"))->trigger();
		QVERIFY(text() != secret);
		QVERIFY(QRegularExpression(QStringLiteral("^[0-9A-F]+$")).match(text()).hasMatch());
		QCOMPARE(text().size() % 16, 0);
		answerKey(QStringLiteral("s3cret key"));
		pluginAction(QStringLiteral("SecurePad"), QStringLiteral("Decrypt Document"))->trigger();
		QCOMPARE(text(), secret);
		// the selection
		newDocument("keep [hide me] keep");
		sci(SCI_SETSEL, 6, 13);
		answerKey(QStringLiteral("k"));
		pluginAction(QStringLiteral("SecurePad"), QStringLiteral("Encrypt Selected Text"))->trigger();
		const QString enc = text();
		QVERIFY(enc.startsWith(QStringLiteral("keep [")) && enc.endsWith(QStringLiteral("] keep")));
		sci(SCI_SETSEL, 6, enc.size() - 6);
		answerKey(QStringLiteral("k"));
		pluginAction(QStringLiteral("SecurePad"), QStringLiteral("Decrypt Selected Text"))->trigger();
		QCOMPARE(text(), QStringLiteral("keep [hide me] keep"));
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
	}

	void quickText()
	{
		if (!loaded("QuickText"))
			QSKIP("QuickText not built");
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile ini(conf + QStringLiteral("/QuickText.ini"));
		QVERIFY(ini.open(QIODevice::WriteOnly | QIODevice::Truncate));
		ini.write("[0]\r\n#LANGUAGE_NAME=Normal text\r\nlnk=<a href=\"$\">$</a>\r\nblk={\\n\t$\\n}\r\n\r\n[255]\r\n#LANGUAGE_NAME=GLOBAL\r\nmoney=cost \\$$ \\\\n\r\n");
		ini.close();
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		pluginAction(QStringLiteral("QuickText"), QStringLiteral("Re&fresh Configuration"))->trigger();
		QVERIFY(shown.contains(QStringLiteral("reloaded")));
		newDocument("x lnk");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		sci(SCI_GOTOPOS, 5);
		QAction* replace = pluginAction(QStringLiteral("QuickText"), QStringLiteral("&Replace Snip"));
		replace->trigger();
		QCOMPARE(text(), QStringLiteral("x <a href=\"\"></a>"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 11); // the first hotspot
		sci(SCI_REPLACESEL, 0, reinterpret_cast<sptr_t>("url"));
		replace->trigger(); // to the next hotspot
		QCOMPARE(sci(SCI_GETCURRENTPOS), 16);
		sci(SCI_REPLACESEL, 0, reinterpret_cast<sptr_t>("name"));
		QCOMPARE(text(), QStringLiteral("x <a href=\"url\">name</a>"));
		// line breaks keep the line's indentation; a global snip with \$ and \\n
		newDocument("    blk");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		sci(SCI_SETUSETABS, 0);
		sci(SCI_GOTOPOS, 7);
		replace->trigger();
		QCOMPARE(text(), QStringLiteral("    {\n    \t\n    }"));
		newDocument("money");
		sci(SCI_GOTOPOS, 5);
		replace->trigger();
		QCOMPARE(text(), QStringLiteral("cost $ \\n"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 6);
		// no snip: nothing changes
		newDocument("nosuchsnip");
		sci(SCI_GOTOPOS, 10);
		replace->trigger();
		sci(SCI_AUTOCCANCEL);
		QCOMPARE(text(), QStringLiteral("nosuchsnip"));
		for (int i = 0; i < 4; ++i)
			_npp->command(IDM_FILE_CLOSE);
	}

	void nppTextViz()
	{
		if (!loaded("NppTextViz"))
			QSKIP("NppTextViz not built");
		auto visible = [this] {
			QList<int> v;
			for (int l = 0; l < sci(SCI_GETLINECOUNT); ++l)
				if (sci(SCI_GETLINEVISIBLE, l))
					v << l;
			return v;
		};
		auto act = [this](const char* item) { pluginAction(QStringLiteral("TextViz"), QString::fromLatin1(item))->trigger(); };
		newDocument("alpha\nbeta ERR\ngamma\ndelta err\nepsilon");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		sci(SCI_GOTOPOS, 0);
		QGuiApplication::clipboard()->setText(QStringLiteral("ERR"));
		act("Hide lines without clipboard text"); // case-insensitive by default
		QCOMPARE(visible(), (QList<int>{ 0, 1, 3 }));
		selectAll();
		act("Copy visible selection");
		QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("alpha\nbeta ERR\ndelta err\n"));
		act("Copy hidden selection");
		QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("gamma\nepsilon"));
		// the sequence: shown, reset, replayed
		sci(SCI_GOTOPOS, 0);
		act("Paste Hide/Show sequence");
		QCOMPARE(text(), QStringLiteral("-:!^:ERR\r\nalpha\nbeta ERR\ngamma\ndelta err\nepsilon"));
		sci(SCI_UNDO);
		sci(SCI_GOTOPOS, 0);
		act("Hide/Show sequence run all steps");
		QCOMPARE(visible(), (QList<int>{ 0, 1, 3 }));
		act("Show selected or reset all lines"); // no selection: reset
		QCOMPARE(visible().size(), 5);
		// a selected range: the lines inside it are hidden
		sci(SCI_SETSEL, 0, sci(SCI_POSITIONFROMLINE, 3));
		act("Hide selected or hide all lines");
		QCOMPARE(visible(), (QList<int>{ 0, 3, 4 }));
		selectAll();
		act("Delete hidden selection");
		QCOMPARE(text(), QStringLiteral("alpha\ndelta err\nepsilon"));
		act("Sequence Box");
		QWidget* box = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QLatin1String("TextVizSequenceBox"))
				box = w;
		QVERIFY(box);
		QVERIFY(box->findChild<QPlainTextEdit*>(QStringLiteral("sequence"))->toPlainText().contains(QStringLiteral("-[1-4]")));
		_npp->command(IDM_FILE_CLOSE);
	}

	void restApiToText()
	{
		if (!loaded("RestApiToText"))
			QSKIP("RestApiToText not built");
		// a one-shot HTTP server: answers with JSON, and keeps the request it got
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		QByteArray request;
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* sock = server.nextPendingConnection();
			connect(sock, &QTcpSocket::readyRead, sock, [sock, &request] {
				request += sock->readAll();
				const qsizetype headEnd = request.indexOf("\r\n\r\n");
				if (headEnd < 0)
					return;
				const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("Content-Length: (\\d+)"), QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(request));
				if (m.hasMatch() && request.size() < headEnd + 4 + m.captured(1).toInt())
					return;
				const QByteArray body = request.startsWith("POST") ? QByteArray("{\"ok\":true,\"list\":[1,\"a,b\"]}") : QByteArray("missing");
				const QByteArray status = request.startsWith("POST") ? QByteArray("201 Created") : QByteArray("404 Not Found");
				const QByteArray type = request.startsWith("POST") ? QByteArray("application/json") : QByteArray("text/plain");
				sock->write("HTTP/1.1 " + status + "\r\nContent-Type: " + type + "\r\nContent-Length: " + QByteArray::number(body.size())
					+ "\r\nConnection: close\r\n\r\n" + body);
				sock->disconnectFromHost();
			});
		});
		qputenv("NPLX_REST_TEST_KEY", "s3cr3t");
		const QByteArray call = "POST localhost:" + QByteArray::number(server.serverPort()) + "/api/items?q=a b\n"
			"**Headers**\nX-Api-Key: $(env:NPLX_REST_TEST_KEY)\nContent-Type: application/json\n"
			"**Body**\n{\"name\": \"$(env:NPLX_REST_TEST_KEY)\"}\n";
		newDocument(call);
		pluginAction(QStringLiteral("REST API To Text"), QStringLiteral("&Make REST Call"))->trigger();
		QVERIFY(request.startsWith("POST /api/items?q=a%20b HTTP/1.1\r\n"));
		QVERIFY(request.contains("X-Api-Key: s3cr3t\r\n"));
		QVERIFY(request.endsWith("\r\n\r\n{\"name\": \"s3cr3t\"}"));
		QCOMPARE(text(), QStringLiteral("{\n\t\"ok\":true,\n\t\"list\":[\n\t\t1,\n\t\t\"a,b\"\n\t]\n}")); // a new tab, the JSON formatted
		_npp->command(IDM_FILE_CLOSE);
		QCOMPARE(text(), QString::fromLatin1(call));
		// an HTTP error, on the same page
		request.clear();
		newDocument("GET http://localhost:" + QByteArray::number(server.serverPort()) + "/nothing\n**RestApiToTextOptions**\nShowResponseOnSamePage\n");
		const int len = int(sci(SCI_GETLENGTH));
		pluginAction(QStringLiteral("REST API To Text"), QStringLiteral("&Make REST Call"))->trigger();
		QVERIFY(request.startsWith("GET /nothing HTTP/1.1"));
		QCOMPARE(text().mid(len), QStringLiteral("404 - Not Found\n\nmissing"));
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
		qunsetenv("NPLX_REST_TEST_KEY");
	}

	void nppExport()
	{
		if (!loaded("NppExport"))
			QSKIP("NppExport not built");
		auto render = reinterpret_cast<void (*)(bool, std::string*)>(dlsym(dlopen(NPLX_PORTS_DIR "/NppExport/NppExport.so", RTLD_NOW | RTLD_NOLOAD), "nplxNppExportRender"));
		QVERIFY(render);
		open(writeFile(QStringLiteral("export.cpp"), "int a = 1; // <\xc3\xa9> {x}\n\treturn a;\n"));
		std::string html, rtf;
		render(true, &html);
		QVERIFY(html.find("<meta charset=\"UTF-8\">") != std::string::npos);
		QVERIFY(html.find("<span class=\"sc5\">return</span>") != std::string::npos); // SCE_C_WORD
		QVERIFY(html.find("// &lt;\xc3\xa9&gt; {x}") != std::string::npos);
		QVERIFY(html.find(".sc5 {") != std::string::npos);
		render(false, &rtf);
		QVERIFY(rtf.rfind("{\\rtf1", 0) == 0);
		QVERIFY(rtf.find("\\u233?") != std::string::npos);
		QVERIFY(rtf.find("\\{x\\}\\par\n") != std::string::npos);
		QVERIFY(rtf.find("\\tab ") != std::string::npos);
		QVERIFY(rtf.find("{\\colortbl;") != std::string::npos);
		// the selection only, on the clipboard in all formats
		sci(SCI_SETSEL, 0, 3);
		pluginAction(QStringLiteral("NppExport"), QStringLiteral("&Copy all formats to clipboard"))->trigger();
		const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
		QCOMPARE(mime->text(), QStringLiteral("int"));
		QVERIFY(mime->html().contains(QStringLiteral("\">int</span></pre>")));
		QVERIFY(mime->data(QStringLiteral("text/rtf")).startsWith("{\\rtf1"));
		_npp->command(IDM_FILE_CLOSE);
	}

	void bunyanLogViewer()
	{
		if (!loaded("BunyanLogViewer"))
			QSKIP("BunyanLogViewer not built");
		newDocument("not json\n"
					"{\"name\":\"app\",\"level\":30,\"msg\":\"started\",\"time\":\"2026-12-19T10:11:12.345Z\",\"method\":\"init\"}\n"
					"2026-12-19 prefix {\"level\":50,\"msg\":\"boom {x}\",\"time\":\"2026-12-19T10:11:13.000Z\",\"caseId\":\"c-7\"}\n"
					"{\"level\":20,\"msg\":\"detail\"}\n");
		pluginAction(QStringLiteral("Bunyan Log Viewer"), QStringLiteral("Toggle Short Preview"))->trigger();
		QPlainTextEdit* pane = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QLatin1String("BunyanPreview"))
				pane = qobject_cast<QPlainTextEdit*>(w);
		QVERIFY(pane);
		QCOMPARE(pane->toPlainText(), QStringLiteral("10:11:12 INFO: started (method=init)\n10:11:13 ERROR: boom {x} (caseId=c-7)\nDEBUG: detail\n"));
		// the levels: ERROR and DEBUG
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("BunyanLevels") && w->isVisible())
				{
					w->findChild<QCheckBox*>(QStringLiteral("INFO"))->setChecked(false);
					w->findChild<QCheckBox*>(QStringLiteral("ERROR"))->setChecked(true);
					w->findChild<QCheckBox*>(QStringLiteral("DEBUG"))->setChecked(true);
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		pluginAction(QStringLiteral("Bunyan Log Viewer"), QStringLiteral("Filter Log Levels..."))->trigger();
		QCOMPARE(pane->toPlainText(), QStringLiteral("10:11:13 ERROR: boom {x} (caseId=c-7)\nDEBUG: detail\n"));
		// it follows the document
		sci(SCI_DOCUMENTEND);
		sci(SCI_REPLACESEL, 0, reinterpret_cast<sptr_t>("{\"level\":50,\"msg\":\"again\"}\n"));
		QTRY_COMPARE(pane->toPlainText(), QStringLiteral("10:11:13 ERROR: boom {x} (caseId=c-7)\nDEBUG: detail\nERROR: again\n"));
		pluginAction(QStringLiteral("Bunyan Log Viewer"), QStringLiteral("Close Preview"))->trigger();
		_npp->command(IDM_FILE_CLOSE);
	}

	void urlPlugin()
	{
		if (!loaded("URLPlugin"))
			QSKIP("URLPlugin not built");
		const QString ini = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/URLPlugin.ini");
		QFile::remove(ini);
		newDocument("https://ex.com/p?q=a b&x=\xc3\xa9\n");
		sci(SCI_SETSEL, 0, sci(SCI_GETLINEENDPOSITION, 0));
		pluginAction(QStringLiteral("URL Plugin"), QStringLiteral("&Encode URL"))->trigger(); // to a new tab
		QCOMPARE(text(), QStringLiteral("https://ex.com/p?q=a%20b&x=%C3%A9"));
		// the settings: in place, the query broken at &
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("URLPluginSettings") && w->isVisible())
				{
					w->findChild<QCheckBox*>(QStringLiteral("sameFile"))->setChecked(true);
					w->findChild<QCheckBox*>(QStringLiteral("breakLines"))->setChecked(true);
					w->findChild<QLineEdit*>(QStringLiteral("delimiter"))->setText(QStringLiteral("&"));
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		pluginAction(QStringLiteral("URL Plugin"), QStringLiteral("URL Plugin &Settings"))->trigger();
		QVERIFY(QFile::exists(ini));
		selectAll();
		pluginAction(QStringLiteral("URL Plugin"), QStringLiteral("&Decode URL"))->trigger();
		QCOMPARE(text(), QStringLiteral("https://ex.com/p?q=a b\r\n&x=\u00e9"));
		// nothing to do: a message
		QString shown;
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("plain"));
		selectAll();
		answerMessageBox(QMessageBox::Ok, &shown);
		pluginAction(QStringLiteral("URL Plugin"), QStringLiteral("&Decode URL"))->trigger();
		QVERIFY(shown.contains(QStringLiteral("already decoded")));
		QFile::remove(ini);
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
	}

	void emojiDescription()
	{
		if (!loaded("EmojiDescription"))
			QSKIP("EmojiDescription not built");
		auto describe = reinterpret_cast<void (*)(uint32_t, bool, std::string*)>(dlsym(dlopen(NPLX_PORTS_DIR "/EmojiDescription/EmojiDescription.so", RTLD_NOW | RTLD_NOLOAD), "nplxEmojiDescribe"));
		QVERIFY(describe);
		auto line = [&](uint32_t cp) {
			std::string s;
			describe(cp, false, &s);
			return QString::fromStdString(s);
		};
		QCOMPARE(line(0x422), QStringLiteral("U+0422 | (html) &#1058; | CYRILLIC CAPITAL LETTER TE"));
		QCOMPARE(line(0x1F600), QStringLiteral("U+1F600 | (html) &#128512; | GRINNING FACE"));
		QCOMPARE(line(0x4E00), QStringLiteral("U+4E00 | (html) &#19968; | CJK UNIFIED IDEOGRAPH-4E00"));
		QCOMPARE(line(0xAC01), QStringLiteral("U+AC01 | (html) &#44033; | HANGUL SYLLABLE GAG"));
		// the menu toggles a field
		QAction* hex = pluginAction(QStringLiteral("Emoji Description"), QStringLiteral("Show: (hex) UTF-8 bytes  (0xD0 0xA2)"));
		hex->trigger();
		QCOMPARE(line(0x422), QStringLiteral("U+0422 | (html) &#1058; | (hex) 0xD0 0xA2 | CYRILLIC CAPITAL LETTER TE"));
		hex->trigger();
		std::string details;
		describe('A', true, &details);
		QVERIFY(details.find("UTF-8 bytes (oct)  \\101\n") != std::string::npos);
		QVERIFY(details.find("Description        LATIN CAPITAL LETTER A") != std::string::npos);
		// the details dialog, for the character at the caret
		newDocument("x\xf0\x9f\x98\x80y");
		sci(SCI_GOTOPOS, 1);
		QString shown;
		QTimer::singleShot(0, this, [&shown] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("EmojiDescriptionDetails") && w->isVisible())
				{
					shown = w->findChild<QPlainTextEdit*>(QStringLiteral("details"))->toPlainText();
					w->findChild<QPushButton*>(QStringLiteral("copy"))->click();
				}
		});
		pluginAction(QStringLiteral("Emoji Description"), QStringLiteral("Copy character details..."))->trigger();
		QVERIFY(shown.contains(QStringLiteral("GRINNING FACE")));
		QCOMPARE(QGuiApplication::clipboard()->text(), shown);
		_npp->command(IDM_FILE_CLOSE);
	}

	void newFileBrowser()
	{
		if (!loaded("NewFileBrowser"))
			QSKIP("NewFileBrowser not built");
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile tpl(conf + QStringLiteral("/template2.dat"));
		QVERIFY(tpl.exists()); // the defaults are written at start
		pluginAction(QStringLiteral("Newfile&&Browser"), QStringLiteral("Create JAVA file 2, "))->trigger();
		QVERIFY(text().startsWith(QStringLiteral("class  \n{")));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 6); // where ^! was
		const QString path = QString::fromStdWString(_npp->getCurrentBuffer()->getFullPathName());
		QVERIFY(path.contains(QStringLiteral("/NPPPlugin/NFB")) && path.endsWith(QStringLiteral(".java")));
		QCOMPARE(_npp->getCurrentBuffer()->getLangType(), L_JAVA);
		QCOMPARE(sci(SCI_GETMODIFY), 0);
		_npp->command(IDM_FILE_CLOSE);
		// the browser pane shows the current file
		open(writeFile(QStringLiteral("page.html"), "<html><body><h1>Hello pane</h1></body></html>"));
		pluginAction(QStringLiteral("Newfile&&Browser"), QStringLiteral("Show in Browser"))->trigger();
		QTextBrowser* view = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QLatin1String("NewFileBrowserPane"))
				view = w->findChild<QTextBrowser*>(QStringLiteral("view"));
		QVERIFY(view);
		QVERIFY(view->toPlainText().contains(QStringLiteral("Hello pane")));
		_npp->command(IDM_FILE_CLOSE);
	}

	void ldapFormatter()
	{
		if (!loaded("LDAPFormatter"))
			QSKIP("LDAPFormatter not built");
		newDocument("(&(cn=John Doe)(|(sn=\\28x\\29)(uid=a)))");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		pluginAction(QStringLiteral("LDAP Formatter"), QStringLiteral("Format LDAP (Pretty)"))->trigger();
		QCOMPARE(text(), QStringLiteral("(&\n  (cn=John Doe)\n  (|\n    (sn=\\28x\\29)\n    (uid=a)\n  )\n)"));
		pluginAction(QStringLiteral("LDAP Formatter"), QStringLiteral("Format LDAP (Compact)"))->trigger();
		QCOMPARE(text(), QStringLiteral("(&(cn=John Doe)(|(sn=\\28x\\29)(uid=a)))"));
		sci(SCI_UNDO); // one step each
		QVERIFY(text().startsWith(QStringLiteral("(&\n  (cn")));
		// an error: a message, the text kept
		newDocument("before (&) after");
		sci(SCI_SETSEL, 7, 10);
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		pluginAction(QStringLiteral("LDAP Formatter"), QStringLiteral("Format LDAP (Pretty)"))->trigger();
		QVERIFY(shown.contains(QStringLiteral("group is empty")));
		QVERIFY(shown.contains(QStringLiteral("byte 9")));
		QCOMPARE(text(), QStringLiteral("before (&) after"));
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
	}

	void fixParser()
	{
		if (!loaded("FixParser"))
			QSKIP("FixParser not built");
		// two messages on one line, pipe delimited
		newDocument("8=FIX.4.4|9=5|35=D|49=A|56=B|11=ID1|54=1|10=000|8=FIX.4.4|9=5|35=0|49=A|56=B|10=000|");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		pluginAction(QStringLiteral("FixParser"), QStringLiteral("Pretty-print FIX log"))->trigger();
		const QStringList lines = text().split(QLatin1Char('\n'));
		QCOMPARE(lines.size(), 2);
		QVERIFY(lines[0].startsWith(QStringLiteral("8=FIX.4.4|9=5|35=D|")));
		QVERIFY(lines[1].startsWith(QStringLiteral("8=FIX.4.4|9=5|35=0|")));
		sci(SCI_UNDO);
		QVERIFY(!text().contains(QLatin1Char('\n'))); // one undo step
		sci(SCI_REDO);
		// double-click a FIX line: the panel, with the dictionary's names
		SCNotification scn{};
		scn.nmhdr.code = SCN_DOUBLECLICK;
		scn.nmhdr.hwndFrom = view();
		scn.line = 0;
		scn.position = 0;
		void* lib = dlopen(NPLX_PORTS_DIR "/FixParser/FixParser.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto beNotified = reinterpret_cast<void (*)(SCNotification*)>(dlsym(lib, "beNotified"));
		beNotified(&scn);
		QTreeWidget* tree = nullptr;
		QListWidget* history = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QLatin1String("FixParserPanel"))
			{
				tree = w->findChild<QTreeWidget*>(QStringLiteral("fields"));
				history = w->findChild<QListWidget*>(QStringLiteral("history"));
			}
		QVERIFY(tree && history);
		QCOMPARE(history->item(0)->text(), QStringLiteral("Line 1: 35=D NewOrderSingle"));
		QVERIFY(tree->topLevelItem(0)->text(0).contains(QStringLiteral("NewOrderSingle")));
		bool side = false;
		for (int i = 0; i < tree->topLevelItem(1)->childCount(); i++)
			side = side || tree->topLevelItem(1)->child(i)->text(0) == QStringLiteral("54  Side = 1 (BUY)");
		QVERIFY(side);
		dlclose(lib);
		_npp->command(IDM_FILE_CLOSE);
	}

	void markdownWithMermaid()
	{
		if (!loaded("MarkdownWithMermaid"))
			QSKIP("MarkdownWithMermaid not built");
		// auto-show for a Markdown file
		open(writeFile(QStringLiteral("mermaid.md"), "# Title\n\nSome *text*.\n\n```mermaid\ngraph TD;\nA-->B\n```\n\n## Second\n"));
		QWidget* panel = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QLatin1String("MarkdownWithMermaidPanel"))
				panel = w;
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* preview = panel->findChild<QTextBrowser*>(QStringLiteral("preview"));
		QVERIFY(preview->toPlainText().contains(QStringLiteral("Some text.")));
		pluginAction(QStringLiteral("Markdown_with_Mermaid"), QStringLiteral("Toggle outline"))->trigger();
		auto* outline = panel->findChild<QListWidget*>(QStringLiteral("outline"));
		QCOMPARE(outline->count(), 2);
		QCOMPARE(outline->item(1)->text(), QStringLiteral("  Second"));
		pluginAction(QStringLiteral("Markdown_with_Mermaid"), QStringLiteral("Toggle outline"))->trigger();
		// the exported page: Mermaid blocks for the browser
		void* lib = dlopen(NPLX_PORTS_DIR "/MarkdownWithMermaid/MarkdownWithMermaid.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto html = reinterpret_cast<void (*)(const char*, std::string*)>(dlsym(lib, "nplxMermaidHtml"));
		std::string page;
		html("# T\n\n```mermaid\ngraph TD;\nA-->B\n```\n\ntext\n", &page);
		const QString p = QString::fromStdString(page);
		QVERIFY(p.contains(QStringLiteral("<pre class=\"mermaid\">graph TD;\nA--&gt;B</pre>")));
		QVERIFY(p.contains(QStringLiteral("mermaid.min.js")));
		QVERIFY(p.contains(QStringLiteral("mermaid.initialize")));
		QVERIFY(!p.contains(QStringLiteral("NPLXMERMAID")));
		html("no diagram\n", &page);
		QVERIFY(!QString::fromStdString(page).contains(QStringLiteral("mermaid.initialize")));
		dlclose(lib);
		// auto-hide for another file
		newDocument("plain");
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
	}

	void llmAssistant()
	{
		if (!loaded("LLMAssistant"))
			QSKIP("LLMAssistant not built");
		// a fake chat completions endpoint: the answer, or an error for a request without the key
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		QByteArray request;
		int served = 0;
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* sock = server.nextPendingConnection();
			request.clear();
			connect(sock, &QTcpSocket::readyRead, sock, [sock, &request, &served] {
				request += sock->readAll();
				const qsizetype headEnd = request.indexOf("\r\n\r\n");
				if (headEnd < 0)
					return;
				const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("Content-Length: (\\d+)"), QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(request));
				if (m.hasMatch() && request.size() < headEnd + 4 + m.captured(1).toInt())
					return;
				const bool keyed = request.contains("Authorization: Bearer k3y\r\n");
				const QByteArray body = keyed ? QByteArray("{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"Hello, world.\"}}]}")
											  : QByteArray("{\"error\":{\"message\":\"Invalid API key\"}}");
				sock->write(QByteArray("HTTP/1.1 ") + (keyed ? "200 OK" : "401 Unauthorized") + "\r\nContent-Type: application/json\r\nContent-Length: "
					+ QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				sock->disconnectFromHost();
				served++;
			});
		});
		void* lib = dlopen(NPLX_PORTS_DIR "/LLMAssistant/LLMAssistant.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto configure = reinterpret_cast<void (*)(const char*, const char*, const char*)>(dlsym(lib, "nplxLlmConfigure"));
		const QByteArray url = "http://127.0.0.1:" + QByteArray::number(server.serverPort()) + "/v1/chat/completions";
		configure(url.constData(), "k3y", "test-model");
		newDocument("helo wrld");
		pluginAction(QStringLiteral("LLM Assistant"), QStringLiteral("Check Grammar"))->trigger();
		QTRY_COMPARE(text(), QStringLiteral("Hello, world."));
		QVERIFY(request.startsWith("POST /v1/chat/completions HTTP/1.1\r\n"));
		const QJsonObject sent = QJsonDocument::fromJson(request.mid(request.indexOf("\r\n\r\n") + 4)).object();
		QCOMPARE(sent.value(QStringLiteral("model")).toString(), QStringLiteral("test-model"));
		QVERIFY(sent.value(QStringLiteral("messages")).toArray().first().toObject().value(QStringLiteral("content")).toString().endsWith(QStringLiteral("helo wrld")));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("helo wrld"));
		// Complete Text adds after the text
		sci(SCI_SETSEL, 0, 4);
		pluginAction(QStringLiteral("LLM Assistant"), QStringLiteral("Complete Text"))->trigger();
		QTRY_COMPARE(text(), QStringLiteral("heloHello, world. wrld"));
		// an error: a message, the text kept
		configure(url.constData(), "wrong", "test-model");
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		pluginAction(QStringLiteral("LLM Assistant"), QStringLiteral("Enhance Text"))->trigger();
		QTRY_VERIFY(shown.contains(QStringLiteral("HTTP 401: Invalid API key")));
		QCOMPARE(text(), QStringLiteral("heloHello, world. wrld"));
		QCOMPARE(served, 3);
		configure("", "", "");
		dlclose(lib);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppImagePreview()
	{
		if (!loaded("NppImagePreview"))
			QSKIP("NppImagePreview not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppImagePreview/NppImagePreview.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto extract = reinterpret_cast<void (*)(const char*, std::string*)>(dlsym(lib, "nplxImagePreviewExtract"));
		std::string path;
		extract("<img class=\"x\" src=\"images/a.PNG\">", &path);
		QCOMPARE(QString::fromStdString(path), QStringLiteral("images/a.PNG"));
		extract("background: url(../bg.jpg) no-repeat;", &path);
		QCOMPARE(QString::fromStdString(path), QStringLiteral("../bg.jpg"));
		extract("![alt](pics/x.svg)", &path);
		QCOMPARE(QString::fromStdString(path), QStringLiteral("pics/x.svg"));
		extract("no image here.txt", &path);
		QVERIFY(path.empty());
		dlclose(lib);
		// a real image next to the document: the popup at the cursor, and the panel
		QImage img(400, 200, QImage::Format_RGB32);
		img.fill(Qt::red);
		const QString dir = QFileInfo(writeFile(QStringLiteral("page.html"), "<p>\n<img src=\"red.png\">\n")).absolutePath();
		QVERIFY(img.save(dir + QStringLiteral("/red.png")));
		open(dir + QStringLiteral("/page.html"));
		sci(SCI_GOTOLINE, 1);
		pluginAction(QStringLiteral("Image Preview"), QStringLiteral("Preview Image at Cursor"))->trigger();
		QWidget* popup = nullptr;
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->objectName() == QLatin1String("ImagePreviewPopup"))
				popup = w;
		QVERIFY(popup && popup->isVisible());
		QCOMPARE(popup->findChild<QLabel*>(QStringLiteral("name"))->text(), QStringLiteral("red.png"));
		QVERIFY(popup->findChild<QLabel*>(QStringLiteral("info"))->text().startsWith(QStringLiteral("400 x 200 px\n")));
		QCOMPARE(popup->findChild<QLabel*>(QStringLiteral("image"))->pixmap().size(), QSize(240, 120)); // thumbnail
		popup->hide();
		pluginAction(QStringLiteral("Image Preview"), QStringLiteral("Show Image Panel"))->trigger();
		QWidget* panel = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QLatin1String("ImagePreviewPanel"))
				panel = w;
		QVERIFY(panel && panel->isVisible());
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("image"))->pixmap().size(), QSize(400, 200));
		sci(SCI_GOTOLINE, 0);
		QCoreApplication::processEvents();
		QTRY_COMPARE(panel->findChild<QLabel*>(QStringLiteral("image"))->text(), QStringLiteral("No image path on this line."));
		pluginAction(QStringLiteral("Image Preview"), QStringLiteral("Show Image Panel"))->trigger();
		_npp->command(IDM_FILE_CLOSE);
	}

	void javaPlugin()
	{
		if (!loaded("JavaPlugin"))
			QSKIP("JavaPlugin not built");
		if (QStandardPaths::findExecutable(QStringLiteral("javac")).isEmpty() && qEnvironmentVariableIsEmpty("JAVA_HOME"))
			QSKIP("no JDK");
		qputenv("NPLX_JAVA_PLUGIN_NO_TERMINAL", "1");
		QPlainTextEdit* console = nullptr;
		auto findConsole = [&] {
			for (QWidget* w : QApplication::allWidgets())
				if (w->objectName() == QLatin1String("JavaConsole"))
					console = qobject_cast<QPlainTextEdit*>(w);
			return console != nullptr;
		};
		// not a .java file
		newDocument("x");
		pluginAction(QStringLiteral("Java Plugin"), QStringLiteral("Compile"))->trigger();
		QVERIFY(findConsole());
		QVERIFY(console->toPlainText().contains(QStringLiteral("is not saved to disk, compilation will not be performed.")));
		_npp->command(IDM_FILE_CLOSE);
		// compile and run
		open(writeFile(QStringLiteral("Hello.java"), "public class Hello { public static void main(String[] a) { System.out.println(\"Hi from Java\"); } }\n"));
		pluginAction(QStringLiteral("Java Plugin"), QStringLiteral("Clear Java Console"))->trigger();
		pluginAction(QStringLiteral("Java Plugin"), QStringLiteral("Compile and Run"))->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(console->toPlainText().contains(QStringLiteral("finished execution")), 60000);
		QVERIFY(console->toPlainText().contains(QStringLiteral("File \"Hello.java\" compiled successfully.")));
		QVERIFY(console->toPlainText().contains(QStringLiteral("Hi from Java")));
		QVERIFY(console->toPlainText().contains(QStringLiteral("exit code = 0.")));
		// a compile error: the javac output and the exit code
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("public class Hello { int x = ; }\n"));
		pluginAction(QStringLiteral("Java Plugin"), QStringLiteral("Clear Java Console"))->trigger();
		pluginAction(QStringLiteral("Java Plugin"), QStringLiteral("Compile"))->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(console->toPlainText().contains(QStringLiteral("Failed to compile file \"Hello.java\", exit code = 1")), 60000);
		QVERIFY(console->toPlainText().contains(QStringLiteral("error:")));
		qunsetenv("NPLX_JAVA_PLUGIN_NO_TERMINAL");
		_npp->command(IDM_FILE_CLOSE);
	}

	void pycalc()
	{
		if (!loaded("pycalc"))
			QSKIP("pycalc not built");
		if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
			QSKIP("no python3");
		newDocument("");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		QWidget* w = view();
		w->setFocus();
		QTest::keyClicks(w, QStringLiteral("x = 6 * 7"));
		QTest::keyClick(w, Qt::Key_Return);
		QTest::keyClicks(w, QStringLiteral("x + 1"));
		QTest::keyClick(w, Qt::Key_Return);
		QTRY_COMPARE(text(), QStringLiteral("x = 6 * 7\nx + 1\n43\n"));
		// a selection runs as a block; an error shows in the error window
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("for i in range(3):\n    print(i * x)"));
		selectAll();
		pluginAction(QStringLiteral("pycalc"), QStringLiteral("selected"))->trigger();
		QTRY_COMPARE(text(), QStringLiteral("for i in range(3):\n    print(i * x)\n0\n42\n84\n"));
		sci(SCI_DOCUMENTEND);
		QTest::keyClicks(w, QStringLiteral("1/0"));
		QTest::keyClick(w, Qt::Key_Return);
		QPlainTextEdit* err = nullptr;
		QTRY_VERIFY([&] {
			for (QWidget* t : QApplication::topLevelWidgets())
				if (t->objectName() == QLatin1String("pycalcError") && t->isVisible())
					err = t->findChild<QPlainTextEdit*>(QStringLiteral("text"));
			return err != nullptr;
		}());
		QVERIFY(err->toPlainText().contains(QStringLiteral("ZeroDivisionError")));
		err->window()->close();
		// off: Enter is only Enter
		pluginAction(QStringLiteral("pycalc"), QStringLiteral("enabled"))->trigger();
		const QString before = text();
		QTest::keyClicks(w, QStringLiteral("2+2"));
		QTest::keyClick(w, Qt::Key_Return);
		QTest::qWait(300);
		QCOMPARE(text(), before + QStringLiteral("2+2\n"));
		pluginAction(QStringLiteral("pycalc"), QStringLiteral("enabled"))->trigger();
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppFoldTail()
	{
		if (!loaded("NppFoldTail"))
			QSKIP("NppFoldTail not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppFoldTail/NppFoldTail.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto tailOf = reinterpret_cast<void (*)(int, std::string*)>(dlsym(lib, "nplxFoldTailText"));
		open(writeFile(QStringLiteral("fold.js"), "setTimeout(() => {\n  run();\n  more();\n}, 1000); // done\nfunction f() {\n  return 1;\n}\n"));
		sci(SCI_COLOURISE, 0, -1);
		std::string t;
		tailOf(0, &t);
		QCOMPARE(QString::fromStdString(t), QStringLiteral("\u2026 }, 1000);")); // the comment left out
		tailOf(4, &t);
		QCOMPARE(QString::fromStdString(t), QStringLiteral("\u2026 }"));
		// folding line 1 shows the text; the fold stays as it was
		sci(SCI_FOLDLINE, 0, SC_FOLDACTION_CONTRACT);
		QTRY_COMPARE(sci(SCI_GETFOLDEXPANDED, 0), 0);
		QTest::qWait(100);
		QCOMPARE(sci(SCI_GETFOLDEXPANDED, 0), 0);
		QCOMPARE(sci(SCI_GETLINEVISIBLE, 2), 0);
		QCOMPARE(sci(SCI_FOLDDISPLAYTEXTGETSTYLE), SC_FOLDDISPLAYTEXT_STANDARD);
		sci(SCI_FOLDALL, SC_FOLDACTION_EXPAND);
		_npp->command(IDM_FILE_CLOSE);
		// Python: an ellipsis only; HTML: the closing tag
		open(writeFile(QStringLiteral("fold.py"), "def f():\n    return 1\n\nx = 2\n"));
		sci(SCI_COLOURISE, 0, -1);
		tailOf(0, &t);
		QCOMPARE(QString::fromStdString(t), QStringLiteral("\u2026"));
		_npp->command(IDM_FILE_CLOSE);
		open(writeFile(QStringLiteral("fold.html"), "<div class=\"a\">\n  <p>x</p>\n</div>\n"));
		sci(SCI_COLOURISE, 0, -1);
		tailOf(0, &t);
		QCOMPARE(QString::fromStdString(t), QStringLiteral("\u2026 </div>"));
		_npp->command(IDM_FILE_CLOSE);
		dlclose(lib);
	}

	void mimeTools()
	{
		if (!loaded("MimeTools"))
			QSKIP("MimeTools not built");
		auto run = [this](const char* before, const char* item) {
			newDocument(before);
			selectAll();
			pluginAction(QStringLiteral("MIME Tools"), QString::fromLatin1(item))->trigger();
			const QString after = text();
			_npp->command(IDM_FILE_CLOSE);
			return after;
		};
		QCOMPARE(run("Hello, world!", "Base64 Encode with padding"), QStringLiteral("SGVsbG8sIHdvcmxkIQ=="));
		QCOMPARE(run("Hello, world!", "Base64 Encode"), QStringLiteral("SGVsbG8sIHdvcmxkIQ"));
		QCOMPARE(run("SGVsbG8sIHdvcmxkIQ==", "Base64 Decode"), QStringLiteral("Hello, world!"));
		QCOMPARE(run("caf\xC3\xA9 = 1", "Quoted-printable Encode"), QStringLiteral("caf=C3=A9 =3D 1"));
		QCOMPARE(run("caf=C3=A9 =3D 1", "Quoted-printable Decode"), QStringLiteral("caf\u00e9 = 1"));
		QCOMPARE(run("a b&c/d", "URL Encode (Full)"), QStringLiteral("%61%20%62%26%63%2F%64")); // every character
		QCOMPARE(run("a%20b%26c", "URL Decode"), QStringLiteral("a b&c"));
		QCOMPARE(run("sylOzM0psHIsLcnIC0otLE0tLlHwdLFVSkxKVtK3AwA%3D", "SAML Decode"), QStringLiteral("<samlp:AuthnRequest ID=\"abc\"/>"));
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		QCOMPARE(run("%zz", "URL Decode"), QStringLiteral("%zz"));
		QCOMPARE(shown, QStringLiteral("Encoding Invalid!"));
	}

	void columnTools()
	{
		if (!loaded("ColumnTools"))
			QSKIP("ColumnTools not built");
		newDocument("abcdef\nxy\n");
		auto* v = qobject_cast<QAbstractScrollArea*>(view());
		QVERIFY(v);
		// the highlight: the edge line on the caret's column
		pluginAction(QStringLiteral("Column Tools"), QStringLiteral("Column &highlight"))->trigger();
		sci(SCI_GOTOPOS, 4);
		QTRY_COMPARE(sci(SCI_GETEDGECOLUMN), 4);
		QCOMPARE(sci(SCI_GETEDGEMODE), EDGE_LINE);
		// the ruler: above the text, a click there sets the edge line
		pluginAction(QStringLiteral("Column Tools"), QStringLiteral("&Ruler"))->trigger();
		QWidget* ruler = v->findChild<QWidget*>(QStringLiteral("ColumnToolsRuler"));
		QVERIFY(ruler && ruler->isVisible());
		QVERIFY(v->viewport()->geometry().top() >= ruler->height());
		QVERIFY(pluginAction(QStringLiteral("Column Tools"), QStringLiteral("&Enable all"))->isChecked());
		pluginAction(QStringLiteral("Column Tools"), QStringLiteral("Column &highlight"))->trigger();
		int left = 0;
		for (int m = 0; m < 5; ++m)
			left += int(sci(SCI_GETMARGINWIDTHN, m));
		left += int(sci(SCI_GETMARGINLEFT)) - int(sci(SCI_GETXOFFSET));
		const int cw = int(sci(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<sptr_t>("P")));
		QTest::mouseClick(ruler, Qt::LeftButton, {}, QPoint(left + 7 * cw + cw / 2, ruler->height() / 2));
		QCOMPARE(sci(SCI_GETEDGECOLUMN), 7);
		QCOMPARE(sci(SCI_GETEDGEMODE), EDGE_LINE);
		QTest::mouseClick(ruler, Qt::LeftButton, {}, QPoint(left + 7 * cw + cw / 2, ruler->height() / 2));
		QCOMPARE(sci(SCI_GETEDGEMODE), EDGE_NONE);
		// both off: the edge as it was, the view's full height back
		pluginAction(QStringLiteral("Column Tools"), QStringLiteral("&Ruler"))->trigger();
		QVERIFY(!ruler->isVisible());
		QCOMPARE(v->viewport()->geometry().top(), v->frameWidth());
		// the edge settings found at start back (upstream), no longer following the caret
		const sptr_t col = sci(SCI_GETEDGECOLUMN);
		sci(SCI_GOTOPOS, 2);
		QTest::qWait(20);
		QCOMPARE(sci(SCI_GETEDGECOLUMN), col);
		_npp->command(IDM_FILE_CLOSE);
	}

	void bigFiles()
	{
		if (!loaded("BigFiles"))
			QSKIP("BigFiles not built");
		// 3 pages of 100000 bytes, a 2-byte character across the first boundary
		QByteArray data(99999, 'a');
		data += "\xC3\xA9";
		data += QByteArray(100000, 'b');
		data += "end";
		const QString path = writeFile(QStringLiteral("big.txt"), data);
		void* lib = dlopen(NPLX_PORTS_DIR "/BigFiles/BigFiles.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto openBig = reinterpret_cast<void (*)(const char*)>(dlsym(lib, "nplxBigFilesOpen"));
		openBig(path.toUtf8().constData());
		QCOMPARE(sci(SCI_GETLENGTH), 99999); // the character goes to the next page
		QCOMPARE(sci(SCI_GETMODIFY), 0);
		QVERIFY(QString::fromWCharArray(_npp->getCurrentBuffer()->getFullPathName()) != path); // a new document
		pluginAction(QStringLiteral("BigFiles"), QStringLiteral("Forward"))->trigger();
		QVERIFY(text().startsWith(QStringLiteral("\u00e9bbb")));
		QCOMPARE(sci(SCI_GETLENGTH), 100001); // bytes 99999 to 200000
		pluginAction(QStringLiteral("BigFiles"), QStringLiteral("Move to End"))->trigger();
		QCOMPARE(text(), QStringLiteral("bend")); // bytes 200000 to the end
		pluginAction(QStringLiteral("BigFiles"), QStringLiteral("Move to Start"))->trigger();
		QCOMPARE(sci(SCI_GETLENGTH), 99999);
		pluginAction(QStringLiteral("BigFiles"), QStringLiteral("Backward"))->trigger(); // already first: stays
		QCOMPARE(sci(SCI_GETLENGTH), 99999);
		dlclose(lib);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppZenHankaku()
	{
		if (!loaded("NppZenHankaku"))
			QSKIP("NppZenHankaku not built");
		const QString plugin = QStringLiteral("全角半角変換");
		// no selection: the whole document
		newDocument(QStringLiteral("ＡＢＣ１２３　ｶﾞｷﾞ！").toUtf8());
		pluginAction(plugin, QStringLiteral("全角 → 半角（英数字）"))->trigger();
		QCOMPARE(text(), QStringLiteral("ABC123　ｶﾞｷﾞ！"));
		pluginAction(plugin, QStringLiteral("半角 → 全角（カタカナ）"))->trigger();
		QCOMPARE(text(), QStringLiteral("ABC123　ガギ！"));
		pluginAction(plugin, QStringLiteral("全角 → 半角（すべて）"))->trigger();
		QCOMPARE(text(), QStringLiteral("ABC123 ｶﾞｷﾞ!"));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("ABC123　ガギ！")); // one undo step
		// a selection: only it
		sci(SCI_SETSEL, 0, 3);
		pluginAction(plugin, QStringLiteral("半角 → 全角（すべて）"))->trigger();
		QCOMPARE(text(), QStringLiteral("ＡＢＣ123　ガギ！"));
		QCOMPARE(sci(SCI_GETSELECTIONEND), 9); // the selection follows the wider text
		_npp->command(IDM_FILE_CLOSE);
	}

	void pythonIndent()
	{
		if (!loaded("PythonIndent"))
			QSKIP("PythonIndent not built");
		open(writeFile(QStringLiteral("indent.py"), "def f(x):\n\tif x:"));
		QAction* enable = pluginAction(QStringLiteral("Python Indent"), QStringLiteral("Enable"));
		if (!enable->isChecked())
			enable->trigger();
		QVERIFY(enable->isChecked());
		sci(SCI_SETTABWIDTH, 4);
		sci(SCI_SETUSETABS, 0);
		// a new line, then SCN_CHARADDED to this plugin alone (the editor's own Python indentation and Indent By Fold
		// also indent a typed new line)
		void* lib = dlopen(NPLX_PORTS_DIR "/PythonIndent/PythonIndent.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto notify = reinterpret_cast<void (*)(SCNotification*)>(dlsym(lib, "beNotified"));
		auto newLine = [&] {
			sci(SCI_DOCUMENTEND);
			sci(SCI_ADDTEXT, 1, reinterpret_cast<sptr_t>("\n"));
			SCNotification n{};
			n.nmhdr.hwndFrom = view();
			n.nmhdr.code = SCN_CHARADDED;
			n.ch = '\n';
			notify(&n);
		};
		newLine();
		QTRY_COMPARE(text(), QStringLiteral("def f(x):\n\tif x:\n        ")); // a clause: one level more (columns)
		sci(SCI_ADDTEXT, 5, reinterpret_cast<sptr_t>("y = 1"));
		sci(SCI_SETUSETABS, 1);
		newLine();
		QTRY_VERIFY(text().endsWith(QStringLiteral("y = 1\n        "))); // the same indentation, spaces kept
		QCOMPARE(sci(SCI_GETCURRENTPOS), sci(SCI_GETLENGTH));
		// off: nothing
		enable->trigger();
		QVERIFY(!enable->isChecked());
		newLine();
		QTest::qWait(50);
		QVERIFY(text().endsWith(QStringLiteral("y = 1\n        \n")));
		dlclose(lib);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void dualScrollbars()
	{
		if (!loaded("DualScrollbars"))
			QSKIP("DualScrollbars not built");
		QByteArray doc;
		for (int i = 1; i <= 300; ++i)
			doc += "line " + QByteArray::number(i) + "\n";
		newDocument(doc);
		auto* v = qobject_cast<QAbstractScrollArea*>(view());
		QVERIFY(v);
		QAction* toggle = pluginAction(QStringLiteral("Dual Scrollbars"), QStringLiteral("Displays a double scrollbar"));
		if (!toggle->isChecked())
			toggle->trigger();
		auto* left = v->findChild<QScrollBar*>(QStringLiteral("DualScrollbarsLeft"));
		QWidget* mirror = v->findChild<QWidget*>(QStringLiteral("DualScrollbarsMirror"));
		QVERIFY(left && mirror);
		// beside the text: the scrollbar left, the mirror right
		QTRY_VERIFY(left->isVisible() && mirror->isVisible());
		QVERIFY(left->geometry().right() < v->viewport()->geometry().left());
		QVERIFY(mirror->geometry().left() > v->viewport()->geometry().right());
		QWidget* nativeBar = v->verticalScrollBar()->parentWidget(); // its container, in the scroll area
		QTRY_VERIFY(mirror->geometry().right() < nativeBar->geometry().left());
		// in step, both ways
		sci(SCI_SETFIRSTVISIBLELINE, 100);
		QTRY_COMPARE(left->value(), v->verticalScrollBar()->value());
		QCOMPARE(left->maximum(), v->verticalScrollBar()->maximum());
		left->setValue(20);
		QCOMPARE(sci(SCI_GETFIRSTVISIBLELINE), 20);
		// the mirror: a click on a number selects its line, on the right a bookmark
		const int lh = int(sci(SCI_TEXTHEIGHT, 0));
		QTest::mouseClick(mirror, Qt::LeftButton, {}, QPoint(mirror->width() / 2, lh * 2 + lh / 2));
		QCOMPARE(sci(SCI_GETSELECTIONSTART), sci(SCI_POSITIONFROMLINE, 22));
		QCOMPARE(sci(SCI_GETSELECTIONEND), sci(SCI_POSITIONFROMLINE, 23));
		QTest::mouseClick(mirror, Qt::LeftButton, {}, QPoint(mirror->width() - 3, lh / 2));
		QVERIFY(sci(SCI_MARKERGET, 20) & (1 << 20));
		// off: gone, the margins back
		toggle->trigger();
		QTRY_VERIFY(!v->findChild<QWidget*>(QStringLiteral("DualScrollbarsMirror")));
		QCOMPARE(v->viewport()->geometry().left(), v->frameWidth());
		toggle->trigger();
		QVERIFY(v->findChild<QWidget*>(QStringLiteral("DualScrollbarsMirror")));
		_npp->command(IDM_FILE_CLOSE);
	}

	void htmlTag()
	{
		if (!loaded("HTMLTag"))
			QSKIP("HTMLTag not built");
		const QString plugin = QStringLiteral("HTML Tag");
		open(writeFile(QStringLiteral("tags.html"), "<div class=\"a\">\n  <p>one <br> two</p>\n</div>"));
		// from inside <div ...>: the matching tag
		sci(SCI_GOTOPOS, 2);
		pluginAction(plugin, QStringLiteral("&Find matching tag"))->trigger();
		const QByteArray doc = text().toUtf8();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), doc.indexOf("</div>"));
		QCOMPARE(sci(SCI_GETSELECTIONEND), doc.indexOf("</div>") + 6);
		// both tag names: two selections
		sci(SCI_GOTOPOS, doc.indexOf("<p>") + 1);
		pluginAction(plugin, QStringLiteral("Select &matching tags"))->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONS), 2);
		QCOMPARE(sci(SCI_GETSELECTIONNSTART, 0), doc.indexOf("<p>") + 1);
		QCOMPARE(sci(SCI_GETSELECTIONNEND, 0), doc.indexOf("<p>") + 2);
		QCOMPARE(sci(SCI_GETSELECTIONNSTART, 1), doc.indexOf("</p>") + 2);
		// the contents only, whitespace left out
		sci(SCI_GOTOPOS, doc.indexOf("<p>") + 1);
		pluginAction(plugin, QStringLiteral("Select tag &contents only"))->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), doc.indexOf("one"));
		QCOMPARE(sci(SCI_GETSELECTIONEND), doc.indexOf("</p>"));
		// <br> is void: no match needed
		sci(SCI_GOTOPOS, doc.indexOf("<br>") + 1);
		pluginAction(plugin, QStringLiteral("&Find matching tag"))->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), doc.indexOf("<br>"));
		QCOMPARE(sci(SCI_GETSELECTIONEND), doc.indexOf("<br>") + 4);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// entities, both ways; an astral character as a hex reference
		newDocument(QStringLiteral("caf\u00e9 & \U0001F921").toUtf8());
		sci(SCI_SELECTALL);
		pluginAction(plugin, QStringLiteral("&Encode entities"))->trigger();
		QCOMPARE(text(), QStringLiteral("caf&eacute; &amp; &#x01F921;"));
		sci(SCI_SELECTALL);
		pluginAction(plugin, QStringLiteral("&Decode entities"))->trigger();
		QCOMPARE(text(), QStringLiteral("caf\u00e9 & \U0001F921"));
		// Unicode escapes, both ways
		sci(SCI_SELECTALL);
		pluginAction(plugin, QStringLiteral("Encode &Unicode characters"))->trigger();
		QCOMPARE(text(), QStringLiteral("caf\\u00E9 & \\u01F921"));
		sci(SCI_SELECTALL);
		pluginAction(plugin, QStringLiteral("Dec&ode Unicode characters"))->trigger();
		QCOMPARE(text(), QStringLiteral("caf\u00e9 & \U0001F921"));
		// nothing selected: the entity before the caret
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("x &lt; y"));
		sci(SCI_GOTOPOS, 6);
		pluginAction(plugin, QStringLiteral("&Decode entities"))->trigger();
		QCOMPARE(text(), QStringLiteral("x < y"));
		// an emoji shortcode
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>(":clown_face:"));
		sci(SCI_SELECTALL);
		pluginAction(plugin, QStringLiteral("&Decode entities"))->trigger();
		QCOMPARE(text(), QStringLiteral("\U0001F921"));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppRestoreCursorPosition()
	{
		if (!loaded("NppRestoreCursorPosition"))
			QSKIP("NppRestoreCursorPosition not built");
		QAction* save = pluginAction(QStringLiteral("NppRestoreCursorPosition"), QStringLiteral("Save cursor position"));
		QVERIFY(save->isChecked());
		QByteArray doc;
		for (int i = 1; i <= 400; ++i)
			doc += "line " + QByteArray::number(i) + "\n";
		const QString path = writeFile(QStringLiteral("restore.txt"), doc);
		open(path);
		const sptr_t pos = sci(SCI_POSITIONFROMLINE, 250) + 3;
		sci(SCI_GOTOPOS, pos);
		sci(SCI_SETFIRSTVISIBLELINE, 240);
		QTest::qWait(20);
		_npp->command(IDM_FILE_CLOSE);
		// opened again: the caret and the first line back
		open(path);
		QTRY_COMPARE(sci(SCI_GETCURRENTPOS), pos);
		QCOMPARE(sci(SCI_GETFIRSTVISIBLELINE), 240);
		// off: not recorded
		sci(SCI_GOTOPOS, 0);
		save->trigger();
		QVERIFY(!save->isChecked());
		_npp->command(IDM_FILE_CLOSE);
		save->trigger();
		open(path);
		QTRY_COMPARE(sci(SCI_GETCURRENTPOS), pos); // the earlier record
		_npp->command(IDM_FILE_CLOSE);
		// cleared
		answerMessageBox(QMessageBox::Yes);
		pluginAction(QStringLiteral("NppRestoreCursorPosition"), QStringLiteral("Clear history"))->trigger();
		open(path);
		QTest::qWait(50);
		QCOMPARE(sci(SCI_GETCURRENTPOS), 0);
		_npp->command(IDM_FILE_CLOSE);
	}

	void queryFiles()
	{
		if (!loaded("QueryFiles"))
			QSKIP("QueryFiles not built");
		// a stand-in for duckdb on the PATH: markers, a view, rows (CSV or a box), an error
		const QString bin = _tmp.path() + QStringLiteral("/fakebin");
		QDir().mkpath(bin);
		const QString fake = bin + QStringLiteral("/duckdb");
		{
			QFile f(fake);
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write(R"PY(#!/usr/bin/env python3
import sys
mode = 'duckbox'
stmt = ''
for line in sys.stdin:
    l = line.rstrip('\n')
    if not stmt and l.startswith('.'):
        cmd = l.split(' ', 1)
        if cmd[0] == '.print':
            print(cmd[1])
        elif cmd[0] == '.mode':
            mode = cmd[1]
        continue
    stmt += l + '\n'
    if l.strip().endswith(';'):
        s = stmt.strip().rstrip(';').strip()
        stmt = ''
        if not s or s.lower().startswith('create or replace temp view'):
            continue
        if 'boom' in s:
            print('Parser Error: syntax error at or near "boom"\n\nLINE 1: boom\n        ^')
            sys.exit(1)
        if mode == 'csv':
            print('id,name\n1,alpha\n2,\x01')
        else:
            print('| ' + ' '.join(s.split()) + ' |')
)PY");
			f.close();
			f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
		}
		const QByteArray oldPath = qgetenv("PATH");
		qputenv("PATH", bin.toUtf8() + ":" + oldPath);
		const QString plugin = QStringLiteral("Datamodder Query Files");

		// Query this file: a SQL tab for the data file
		const QString data = writeFile(QStringLiteral("orders.csv"), "id,name\n1,alpha\n2,\n");
		open(data);
		pluginAction(plugin, QStringLiteral("Query this file"))->trigger();
		QCOMPARE(text(), QStringLiteral("-- this: ") + data + QStringLiteral("\nselect *\nfrom this\nlimit 100;\n"));
		// run: a text tab, THIS named back
		pluginAction(plugin, QStringLiteral("Run query"))->trigger();
		QTRY_VERIFY(text().contains(QStringLiteral("THIS = orders.csv")));
		QVERIFY(text().contains(QStringLiteral("| select * from THIS ")));
		_npp->command(IDM_FILE_CLOSE); // the result tab
		_npp->command(IDM_FILE_CLOSE); // the SQL tab
		sci(SCI_SETSAVEPOINT);

		// as a table, in the panel: NULL shown as set
		QAction* asTable = pluginAction(plugin, QStringLiteral("Results as table"));
		asTable->trigger();
		QVERIFY(asTable->isChecked());
		newDocument(("-- this: " + data + "\nselect * from this;").toUtf8());
		pluginAction(plugin, QStringLiteral("Run query"))->trigger();
		QWidget* panel = nullptr;
		QTRY_VERIFY((panel = _npp->findChild<QWidget*>(QStringLiteral("QueryFilesResults"))) != nullptr);
		QTableWidget* table = nullptr;
		QTRY_VERIFY((table = panel->findChild<QTableWidget*>(QStringLiteral("table"))) != nullptr);
		QCOMPARE(table->rowCount(), 2);
		QCOMPARE(table->horizontalHeaderItem(1)->text(), QStringLiteral("name"));
		QCOMPARE(table->item(0, 1)->text(), QStringLiteral("alpha"));
		QCOMPARE(table->item(1, 1)->text(), QStringLiteral("NULL"));
		// an error: where it is
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("select 1;\nboom;"));
		pluginAction(plugin, QStringLiteral("Run query"))->trigger();
		auto* message = panel->findChild<QPlainTextEdit*>(QStringLiteral("message"));
		QTRY_VERIFY(message->isVisible() && message->toPlainText().contains(QStringLiteral("Error in statement 2, line 2")));
		// THIS as a name: refused before running
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("select * from orders as this;"));
		pluginAction(plugin, QStringLiteral("Run query"))->trigger();
		QTRY_VERIFY(message->toPlainText().contains(QStringLiteral("THIS is reserved")));
		asTable->trigger();
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
		qputenv("PATH", oldPath);
	}

	void nppTranslator()
	{
		if (!loaded("NppTranslator"))
			QSKIP("NppTranslator not built");
		// fake Google gtx and DeepL endpoints: the text upper-cased
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		QList<QByteArray> requests;
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* sock = server.nextPendingConnection();
			auto* buf = new QByteArray;
			connect(sock, &QObject::destroyed, [buf] { delete buf; });
			connect(sock, &QTcpSocket::readyRead, sock, [sock, buf, &requests] {
				*buf += sock->readAll();
				const qsizetype headEnd = buf->indexOf("\r\n\r\n");
				if (headEnd < 0)
					return;
				const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("Content-Length: (\\d+)"), QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(*buf));
				if (m.hasMatch() && buf->size() < headEnd + 4 + m.captured(1).toInt())
					return;
				requests << *buf;
				QByteArray body;
				QByteArray status = "200 OK";
				if (buf->startsWith("GET "))
				{
					const QUrlQuery q(QUrl(QString::fromLatin1(buf->split(' ').at(1))).query());
					const QString text = q.queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded).replace(QLatin1Char('+'), QLatin1Char(' '));
					body = "[[[\"" + text.toUpper().toUtf8() + "\",\"x\",null,null,10]],null,\"en\"]";
				}
				else if (!buf->contains("Authorization: DeepL-Auth-Key k3y"))
					status = "403 Forbidden";
				else
				{
					QList<QByteArray> parts;
					for (const QString& item : QUrlQuery(QString::fromLatin1(buf->mid(headEnd + 4)).replace(QLatin1Char('+'), QLatin1Char(' '))).allQueryItemValues(QStringLiteral("text"), QUrl::FullyDecoded))
						parts << "{\"detected_source_language\":\"EN\",\"text\":\"" + item.toUpper().toUtf8() + "\"}";
					body = "{\"translations\":[" + parts.join(',') + "]}";
				}
				sock->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				sock->disconnectFromHost();
			});
		});
		void* lib = dlopen(NPLX_PORTS_DIR "/NppTranslator/NppTranslator.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto configure = reinterpret_cast<void (*)(const char*, const char*, int, const char*, const char*, const char*)>(dlsym(lib, "nplxTranslatorConfigure"));
		const QByteArray base = "http://127.0.0.1:" + QByteArray::number(server.serverPort());
		configure(base.constData(), "", 0, "", "auto", "it");
		const QString plugin = QStringLiteral("NppTranslator");

		// Google: two selections, one undo
		newDocument("hello there\ngood morning\n");
		sci(SCI_SETSELECTION, 6, 11);
		sci(SCI_ADDSELECTION, 17, 24);
		pluginAction(plugin, QStringLiteral("Translate and replace"))->trigger();
		QCOMPARE(text(), QStringLiteral("hello THERE\ngood MORNING\n"));
		QVERIFY(requests.first().contains("sl=auto&tl=it&dt=t&q=there"));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("hello there\ngood morning\n"));
		// nothing selected: the current line
		sci(SCI_SETEMPTYSELECTION, 2);
		pluginAction(plugin, QStringLiteral("Translate and replace"))->trigger();
		QCOMPARE(text(), QStringLiteral("HELLO THERE\ngood morning\n"));

		// DeepL: one request for both, the key sent; a wrong key, upstream's message
		configure("", base.constData(), 1, "k3y", "en", "de");
		requests.clear();
		newDocument("one two");
		sci(SCI_SETSELECTION, 0, 3);
		sci(SCI_ADDSELECTION, 4, 7);
		pluginAction(plugin, QStringLiteral("Translate and replace"))->trigger();
		QCOMPARE(text(), QStringLiteral("ONE TWO"));
		QCOMPARE(requests.size(), 1);
		QVERIFY(requests.first().startsWith("POST /v2/translate "));
		QVERIFY(requests.first().endsWith("text=one&text=two&target_lang=DE&source_lang=EN"));
		configure("", base.constData(), 1, "bad", "en", "de");
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		pluginAction(plugin, QStringLiteral("Translate and replace"))->trigger();
		QVERIFY(shown.contains(QStringLiteral("DeepL rejected the API key (HTTP 403)")));

		// into a CSV column: the cell, then the same column on the next row
		configure("", "", 0, "", "auto", "it");
		newDocument("id,en,it\n1,Hello,\n2,\"Good, morning\",\n");
		sci(SCI_SETSEL, 11, 16);
		pluginAction(plugin, QStringLiteral("Translate into column"))->trigger();
		QCOMPARE(text(), QStringLiteral("id,en,it\n1,Hello,HELLO\n2,\"Good, morning\",\n"));
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 25);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 40);
		pluginAction(plugin, QStringLiteral("Translate into column"))->trigger();
		QCOMPARE(text(), QStringLiteral("id,en,it\n1,Hello,HELLO\n2,\"Good, morning\",\"GOOD, MORNING\"\n"));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void fileTools()
	{
		if (!loaded("FileTools"))
			QSKIP("FileTools not built");
		const QString plugin = QStringLiteral("Datamodder File Tools");
		// regrouped into submenus as upstream does
		QVERIFY(pluginAction(plugin, QStringLiteral("JSON/Pretty-print")));
		QVERIFY(pluginAction(plugin, QStringLiteral("Format on Save/On")));
		QVERIFY(!pluginAction(plugin, QStringLiteral("JSON: Pretty-print")));
		QCOMPARE(pluginAction(plugin, QStringLiteral("Reindent / tidy"))->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+Y")));

		// upstream's golden files (tests/)
		const QByteArray jsonIn = R"({"z":1,"a":{"n":3,"m":2},"list":[3,1,{"y":true,"x":null}],"s":"tab\there"})";
		newDocument(jsonIn);
		pluginAction(plugin, QStringLiteral("JSON/Sort keys"))->trigger();
		QCOMPARE(text(), QStringLiteral("{\n  \"a\": {\n    \"m\": 2,\n    \"n\": 3\n  },\n  \"list\": [\n    3,\n    1,\n    {\n      \"x\": null,\n      \"y\": true\n    }\n  ],\n  \"s\": \"tab\\there\",\n  \"z\": 1\n}"));
		pluginAction(plugin, QStringLiteral("JSON/Minify"))->trigger();
		QCOMPARE(text(), QStringLiteral(R"({"a":{"m":2,"n":3},"list":[3,1,{"x":null,"y":true}],"s":"tab\there","z":1})"));
		pluginAction(plugin, QStringLiteral("JSON/JSON \u2192 YAML"))->trigger();
		QVERIFY(text().startsWith(QStringLiteral("a:\n  m: 2\n  n: 3\nlist:\n- 3\n")));

		newDocument("name: demo\nport: 8080\ntags: [a, b]\nnested:\n  k: \"1\"\n  flag: true\n  empty:\n");
		pluginAction(plugin, QStringLiteral("YAML/YAML \u2192 JSON"))->trigger();
		QCOMPARE(text(), QStringLiteral("{\n  \"name\": \"demo\",\n  \"port\": 8080,\n  \"tags\": [\n    \"a\",\n    \"b\"\n  ],\n  \"nested\": {\n    \"k\": \"1\",\n    \"flag\": true,\n    \"empty\": null\n  }\n}"));

		// YAML validation and tidy
		QString shown;
		newDocument("a: [1, 2\nb: 3\n");
		answerMessageBox(QMessageBox::Ok, &shown);
		pluginAction(plugin, QStringLiteral("YAML/Validate"))->trigger();
		QVERIFY(shown.startsWith(QStringLiteral("Ongeldige YAML:")));
		newDocument("root:\n   child:\n\t  deep: 1   \n\n\n\nnext: 2");
		pluginAction(plugin, QStringLiteral("Reindent / tidy"))->trigger();
		QCOMPARE(text(), QStringLiteral("root:\n  child:\n    deep: 1\n\nnext: 2\n"));

		// CSV
		const QByteArray csvIn = "name;age;city\nAlice;30;Amsterdam\nBob;5;\"Den Haag\"\nCarol;12;Delft\n";
		newDocument(csvIn);
		pluginAction(plugin, QStringLiteral("CSV/Align columns"))->trigger();
		QCOMPARE(text(), QStringLiteral("name ; age; city\nAlice; 30 ; Amsterdam\nBob  ; 5  ; Den Haag\nCarol; 12 ; Delft\n"));
		newDocument(csvIn);
		sci(SCI_GOTOPOS, 6 + 14); // the age of Alice
		pluginAction(plugin, QStringLiteral("CSV/Sort by column at cursor"))->trigger();
		QCOMPARE(text(), QStringLiteral("name;age;city\nBob;5;Den Haag\nCarol;12;Delft\nAlice;30;Amsterdam\n"));

		// Parquet: through a stand-in duckdb on the PATH
		const QString bin = _tmp.path() + QStringLiteral("/ftbin");
		QDir().mkpath(bin);
		const QString log = _tmp.path() + QStringLiteral("/ftduck.log");
		{
			QFile f(bin + QStringLiteral("/duckdb"));
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("#!/bin/sh\nprintf '%s\\n' \"$@\" >> '" + log.toUtf8() + "'\nif [ \"$1\" = \"-json\" ]; then echo '[{\"id\":1,\"name\":\"x\"}]'; fi\nexit 0\n");
			f.close();
			f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
		}
		const QByteArray oldPath = qgetenv("PATH");
		qputenv("PATH", bin.toUtf8() + ":" + oldPath);
		const QString csvPath = writeFile(QStringLiteral("people.csv"), csvIn);
		open(csvPath);
		answerMessageBox(QMessageBox::Ok, &shown);
		pluginAction(plugin, QStringLiteral("CSV/CSV \u2192 Parquet  (file)"))->trigger();
		QVERIFY(shown.startsWith(QStringLiteral("Parquet geschreven:")));
		QVERIFY(shown.contains(_tmp.filePath(QStringLiteral("people.parquet"))));
		QFile logFile(log);
		QVERIFY(logFile.open(QIODevice::ReadOnly));
		const QString args = QString::fromUtf8(logFile.readAll());
		QVERIFY(args.startsWith(QStringLiteral("-c\nCOPY (SELECT * FROM read_csv_auto('")));
		QVERIFY(args.contains(QStringLiteral(")) TO '") + _tmp.filePath(QStringLiteral("people.parquet")) + QStringLiteral("' (FORMAT PARQUET)")));
		_npp->command(IDM_FILE_CLOSE);
		const QString pq = writeFile(QStringLiteral("t.parquet"), "PAR1");
		open(pq);
		pluginAction(plugin, QStringLiteral("Parquet/Parquet \u2192 YAML  (preview)"))->trigger();
		QCOMPARE(text(), QStringLiteral("- id: 1\n  name: x\n"));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
		qputenv("PATH", oldPath);
		for (int i = 0; i < 6; ++i)
		{
			sci(SCI_SETSAVEPOINT);
			_npp->command(IDM_FILE_CLOSE);
		}
	}

	void markdownReader()
	{
		if (!loaded("MarkdownReader"))
			QSKIP("MarkdownReader not built");
		const QString plugin = QStringLiteral("MarkdownReader");
		// a Markdown file: the panel opens by itself
		open(writeFile(QStringLiteral("reader.md"), "# Title\n\nSome **bold** text.\n\n```mermaid\ngraph TD; A-->B\n```\n"));
		QWidget* panel = nullptr;
		QTRY_VERIFY((panel = _npp->findChild<QWidget*>(QStringLiteral("MarkdownReaderPanel"))) != nullptr && panel->isVisible());
		auto* preview = panel->findChild<QTextBrowser*>(QStringLiteral("preview"));
		QTRY_VERIFY(preview->toPlainText().contains(QStringLiteral("Some bold text.")));
		// typing renders again
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 6, reinterpret_cast<sptr_t>("\nMore."));
		QTRY_VERIFY(preview->toPlainText().contains(QStringLiteral("More.")));

		// reading mode: the page over the editor, and gone again
		QAction* readingAction = pluginAction(plugin, QStringLiteral("Toggle Reading Mode"));
		readingAction->trigger();
		auto* page = view()->findChild<QTextBrowser*>(QStringLiteral("MarkdownReaderReading"));
		QVERIFY(page && page->isVisible());
		QCOMPARE(page->geometry(), view()->rect());
		QVERIFY(page->toPlainText().contains(QStringLiteral("Title")));
		QVERIFY(readingAction->isChecked());

		// export to HTML: the page with the Mermaid block for the browser
		const QString html = _tmp.filePath(QStringLiteral("reader.html"));
		auto* poll = new QTimer(this);
		connect(poll, &QTimer::timeout, this, [html, poll] {
			if (auto* dlg = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
			{
				poll->deleteLater();
				dlg->selectFile(html);
				static_cast<QDialog*>(dlg)->accept();
			}
		});
		poll->start(50);
		pluginAction(plugin, QStringLiteral("Export to HTML..."))->trigger();
		QFile out(html);
		QVERIFY(out.open(QIODevice::ReadOnly));
		const QString page1 = QString::fromUtf8(out.readAll());
		QVERIFY(page1.contains(QStringLiteral("<title>reader</title>")));
		QVERIFY(page1.contains(QStringLiteral("<pre class=\"mermaid\">graph TD; A--&gt;B</pre>")));

		readingAction->trigger();
		QVERIFY(!page->isVisible());
		QVERIFY(!readingAction->isChecked());

		// closing the panel by hand: not opened again for the next Markdown file
		pluginAction(plugin, QStringLiteral("Toggle Preview Panel"))->trigger();
		QVERIFY(!panel->isVisible());
		open(writeFile(QStringLiteral("reader2.md"), "two\n"));
		QVERIFY(!panel->isVisible());
		// a document that is not Markdown: export asks for the page first
		newDocument("plain");
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		pluginAction(plugin, QStringLiteral("Copy Rendered HTML"))->trigger();
		QCOMPARE(shown, QStringLiteral("Open the preview panel or reading mode for this document first."));
		for (int i = 0; i < 3; ++i)
		{
			sci(SCI_SETSAVEPOINT);
			_npp->command(IDM_FILE_CLOSE);
		}
	}

	void nppTaskList()
	{
		if (!loaded("NppTaskList"))
			QSKIP("NppTaskList not built");
		// shown at start-up
		QWidget* panel = _npp->findChild<QWidget*>(QStringLiteral("NppTaskList"));
		QVERIFY(panel && panel->isVisible());
		auto* list = panel->findChild<QListWidget*>(QStringLiteral("tasks"));
		// the installed configuration: TODO:, BUG:, FIX:, ... keyword by keyword, whole word, case sensitive
		newDocument("int a; // TODO: rename\n// BUG: off by one\n// todo: not this\n// XTODO: nor this\n/* TODO: second */\n");
		QTRY_COMPARE(list->count(), 3);
		QCOMPARE(list->item(0)->text(), QStringLiteral("TODO: rename"));
		QCOMPARE(list->item(1)->text(), QStringLiteral("TODO: second */"));
		QCOMPARE(list->item(2)->text(), QStringLiteral("BUG: off by one"));
		// a double click selects it in the editor
		emit list->itemDoubleClicked(list->item(2));
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 26);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 41);
		// edits rescan
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 14, reinterpret_cast<sptr_t>("# DONE: tests\n"));
		QTRY_COMPARE(list->count(), 4);
		QCOMPARE(list->item(3)->text(), QStringLiteral("DONE: tests"));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void linter()
	{
		if (!loaded("Linter"))
			QSKIP("Linter not built");
		// a stand-in linter: checkstyle errors at line 2 column 3, and at line 1 column 5 when run on stdin
		const QString script = _tmp.filePath(QStringLiteral("fakelint.sh"));
		{
			QFile f(script);
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("#!/bin/sh\n"
					"if [ \"$1\" = \"--stdin\" ]; then cat > /dev/null; echo '<?xml version=\"1.0\"?><checkstyle><file><error line=\"1\" column=\"5\" message=\"from stdin\"/></file></checkstyle>'; exit 0; fi\n"
					"test -f \"$1\" || exit 1\n"
					"echo '<?xml version=\"1.0\"?><checkstyle><file name=\"x\"><error line=\"2\" column=\"3\" severity=\"error\" message=\"Unexpected &quot;x&quot;\" source=\"fake\"/></file></checkstyle>'\n");
			f.close();
			f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
		}
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		auto writeConfig = [&](const QByteArray& linters) {
			QFile f(conf + QStringLiteral("/linter.xml"));
			QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
			f.write("<?xml version=\"1.0\" encoding=\"utf-8\" ?>\n<NotepadPlus>\n" + linters + "</NotepadPlus>\n");
		};
		writeConfig("  <linter extension=\".lnt\" command=\"&quot;" + script.toUtf8() + "&quot;\"/>\n");
		void* lib = dlopen(NPLX_PORTS_DIR "/Linter/Linter.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto reload = reinterpret_cast<void (*)()>(dlsym(lib, "nplxLinterReload"));
		reload();
		const int indicator = reinterpret_cast<int (*)()>(dlsym(lib, "nplxLinterIndicator"))();
		QVERIFY(indicator >= 0); // reserved from the editor (NPPM_ALLOCATEINDICATOR), not upstream's fixed number
		if (void* lpp = dlopen(NPLX_PORTS_DIR "/LinterPP/LinterPP.so", RTLD_NOW | RTLD_NOLOAD))
			QVERIFY(indicator != reinterpret_cast<int (*)()>(dlsym(lpp, "nplxLinterPPIndicator"))());
		open(writeFile(QStringLiteral("code.lnt"), "first\nséx = 1\n"));
		// line 2, column 3: the 'x' after the two-byte é
		QTRY_VERIFY(sci(SCI_INDICATORVALUEAT, indicator, 9) != 0);
		QCOMPARE(sci(SCI_INDICATORVALUEAT, indicator, 8), 0);
		QCOMPARE(sci(SCI_INDICATORVALUEAT, indicator, 10), 0);
		QVERIFY(!QFile::exists(_tmp.filePath(QStringLiteral("code.lnt.temp.linter.file.tmp"))));
		// the message at the caret, in the status bar
		sci(SCI_GOTOPOS, 9);
		QTRY_COMPARE(_npp->statusBar()->findChildren<QLabel*>().first()->text(), QStringLiteral(" - Unexpected \"x\""));
		// stdin linters get the text, not a file
		writeConfig("  <linter stdin=\"1\" extension=\".lnt\" command=\"&quot;" + script.toUtf8() + "&quot; --stdin\"/>\n  <style color=\"00FF00\" alpha=\"100\"/>\n");
		reload();
		QTRY_VERIFY(sci(SCI_INDICATORVALUEAT, indicator, 4) != 0);
		QCOMPARE(sci(SCI_INDICATORVALUEAT, indicator, 9), 0);
		QCOMPARE(sci(SCI_INDICGETSTYLE, indicator), INDIC_ROUNDBOX);
		QCOMPARE(sci(SCI_INDICGETFORE, indicator), 0x00FF00);
		writeConfig("");
		reload();
		_npp->command(IDM_FILE_CLOSE);
	}

	void commentWrap()
	{
		if (!loaded("CommentWrap"))
			QSKIP("CommentWrap not built");
		const QString plugin = QStringLiteral("Comment Wrap");
		const QString c = writeFile(QStringLiteral("wrap.cpp"), "int a;\n");
		open(c);
		sci(SCI_SETEDGECOLUMN, 20);
		// a long // comment: the words past column 20 go to a new comment line, with the same indentation
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("  // one two three four five six\nint b;\n"));
		sci(SCI_GOTOPOS, 5);
		pluginAction(plugin, QStringLiteral("Wrap Current or Selected Lines"))->trigger();
		QCOMPARE(text(), QStringLiteral("  // one two three\n  // four five six\nint b;\n"));
		// one undo step
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("  // one two three four five six\nint b;\n"));
		// into the next comment line when it has text, and that one wrapped in turn
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("/* alpha beta gamma delta\n * epsilon zeta eta theta\n */\n"));
		sci(SCI_SETSEL, 0, 52);
		pluginAction(plugin, QStringLiteral("Wrap Current or Selected Lines"))->trigger();
		QCOMPARE(text(), QStringLiteral("/* alpha beta gamma\n * delta epsilon\n * zeta eta theta\n */\n"));
		// code is not touched
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("int someVeryLongName = otherLongName + more;\n"));
		sci(SCI_GOTOPOS, 0);
		pluginAction(plugin, QStringLiteral("Wrap Current or Selected Lines"))->trigger();
		QCOMPARE(text(), QStringLiteral("int someVeryLongName = otherLongName + more;\n"));

		// Insert New Comment Line: the prefix of the comment, aligned
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("    ///  doc\nint c;\n"));
		sci(SCI_GOTOPOS, 12);
		pluginAction(plugin, QStringLiteral("Insert New Comment Line"))->trigger();
		QCOMPARE(text(), QStringLiteral("    ///  doc\n    ///  \nint c;\n"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 22);
		// outside a comment: a plain new line
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("int d;"));
		sci(SCI_GOTOPOS, 6);
		pluginAction(plugin, QStringLiteral("Insert New Comment Line"))->trigger();
		QCOMPARE(text(), QStringLiteral("int d;\n"));

		// Automatically Insert New Comment Lines: Enter inside a /* comment goes on with " * "
		QAction* autoComment = pluginAction(plugin, QStringLiteral("Automatically Insert New Comment Lines"));
		autoComment->trigger();
		QVERIFY(autoComment->isChecked());
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("/* first"));
		sci(SCI_DOCUMENTEND);
		QTest::keyClick(view(), Qt::Key_Return);
		QTRY_COMPARE(text(), QStringLiteral("/* first\n * "));
		autoComment->trigger();
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void locationNavigate()
	{
		if (!loaded("LocationNavigate"))
			QSKIP("LocationNavigate not built");
		const QString plugin = QStringLiteral("Location Navigate");
		QByteArray body;
		for (int i = 0; i < 40; ++i)
			body += QByteArray("line ").append(QByteArray::number(i).rightJustified(2, '0')).append(QByteArray(43, '.')).append('\n'); // 50 a line
		const QString a = writeFile(QStringLiteral("nav_a.txt"), body);
		open(a);
		pluginAction(plugin, QStringLiteral("Show List and Option"))->trigger();
		auto* list = _npp->findChild<QListWidget*>(QStringLiteral("locations"));
		QVERIFY(list);
		pluginAction(plugin, QStringLiteral("Clear All Records"))->trigger(); // the tab of the start
		auto moveTo = [&](int pos) {
			sci(SCI_GOTOPOS, pos);
			QTest::qWait(60);
			QCoreApplication::processEvents();
		};
		moveTo(5);
		moveTo(500);
		moveTo(1000);
		moveTo(1030); // closer than Offset (100): no record
		QStringList items;
		for (int i = 0; i < list->count(); ++i)
			items << list->item(i)->text();
		QCOMPARE(items, QStringList({ QStringLiteral("=,6,") + a, QStringLiteral("=,501,") + a, QStringLiteral("=,1001,") + a }));

		pluginAction(plugin, QStringLiteral("Previous Location"))->trigger();
		QTest::qWait(30);
		QCOMPARE(sci(SCI_GETCURRENTPOS), 500);
		pluginAction(plugin, QStringLiteral("Previous Location"))->trigger();
		QTest::qWait(30);
		QCOMPARE(sci(SCI_GETCURRENTPOS), 5);
		QCOMPARE(list->currentRow(), 0);
		pluginAction(plugin, QStringLiteral("Next Location"))->trigger();
		QTest::qWait(30);
		QCOMPARE(sci(SCI_GETCURRENTPOS), 500);
		QCOMPARE(list->count(), 3); // jumping records nothing

		// the records follow the text; the last one is a changed one
		sci(SCI_INSERTTEXT, 10, reinterpret_cast<sptr_t>("XXXXX"));
		QTest::qWait(30);
		QCOMPARE(list->item(1)->text(), QStringLiteral("=,506,") + a);
		QCOMPARE(list->item(2)->text(), QStringLiteral("!,1006,") + a);
		// the changed line is marked, and once saved with the save marker
		const auto marker = reinterpret_cast<int (*)(int)>(dlsym(dlopen(NPLX_PORTS_DIR "/LocationNavigate/LocationNavigate.so", RTLD_NOW | RTLD_NOLOAD), "nplxLocationNavigateMarker"));
		QVERIFY(marker);
		const int changed = marker(0), saved = marker(1);
		QVERIFY(changed >= 0);
		QVERIFY(sci(SCI_MARKERGET, 0) & (1 << changed));
		QVERIFY(!(sci(SCI_MARKERGET, 1) & (1 << changed)));
		_npp->command(IDM_FILE_SAVE);
		QTest::qWait(30);
		QVERIFY(!(sci(SCI_MARKERGET, 0) & (1 << changed)));
		QVERIFY(sci(SCI_MARKERGET, 0) & (1 << saved));
		// Previous Changed: the '!' record
		pluginAction(plugin, QStringLiteral("Next Changed"))->trigger();
		QTest::qWait(30);
		QCOMPARE(sci(SCI_GETCURRENTPOS), 1005);

		// another file: a record there, and back across files
		const QString b = writeFile(QStringLiteral("nav_b.txt"), "other file\n");
		open(b);
		QTest::qWait(60);
		QCOMPARE(list->item(list->count() - 1)->text(), QStringLiteral("=,1,") + b);
		pluginAction(plugin, QStringLiteral("Previous Location"))->trigger();
		QTest::qWait(60);
		QCOMPARE(QString::fromWCharArray(_npp->getCurrentBuffer()->getFullPathName()), a);
		QCOMPARE(sci(SCI_GETCURRENTPOS), 1005);

		pluginAction(plugin, QStringLiteral("Clear All Records"))->trigger();
		QCOMPARE(list->count(), 0);
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
	}

	void elasticTabstops()
	{
		if (!loaded("ElasticTabstops"))
			QSKIP("ElasticTabstops not built");
		const QString plugin = QStringLiteral("Elastic Tabstops");
		open(writeFile(QStringLiteral("elastic.txt"), "a\tb\tz\nlonger\tc\nx\n"));
		QAction* enable = pluginAction(plugin, QStringLiteral("Enable"));
		QVERIFY(!enable->isChecked()); // no extension is on by default
		// the whole file
		QAction* selOnly = pluginAction(plugin, QStringLiteral("Selection only"));
		QVERIFY(selOnly->isChecked());
		enable->trigger();
		QVERIFY(enable->isChecked());
		selOnly->trigger();
		QVERIFY(!selOnly->isChecked());
		QTest::qWait(50);
		QCoreApplication::processEvents();
		// the tabs of column 0 line up past the widest cell
		const sptr_t space = sci(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<sptr_t>(" "));
		const sptr_t stop0 = sci(SCI_GETNEXTTABSTOP, 0, 0), stop1 = sci(SCI_GETNEXTTABSTOP, 1, 0);
		QVERIFY(stop0 > 0);
		QCOMPARE(stop0, stop1);
		QVERIFY(stop0 >= sci(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<sptr_t>("longer")) + space);

		// to spaces: the cells keep their columns
		pluginAction(plugin, QStringLiteral("Convert Elastic Tabs to Spaces"))->trigger();
		const QStringList lines = text().split(QLatin1Char('\n'));
		QVERIFY2(QRegularExpression(QStringLiteral("^a +b +z$")).match(lines[0]).hasMatch(), qPrintable(lines[0]));
		QCOMPARE(lines[1], QStringLiteral("longer c"));
		// and back
		pluginAction(plugin, QStringLiteral("Convert Spaces to Elastic Tabs"))->trigger();
		QCOMPARE(text(), QStringLiteral("a\tb\tz\nlonger\tc\nx\n"));

		enable->trigger();
		QTest::qWait(20);
		QCOMPARE(sci(SCI_GETNEXTTABSTOP, 0, 0), 0);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void doxyIt()
	{
		if (!loaded("DoxyIt"))
			QSKIP("DoxyIt not built");
		const QString plugin = QStringLiteral("DoxyIt");
		open(writeFile(QStringLiteral("doxy.cpp"), "\nint add(int a, int b)\n{\n}\n"));
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		sci(SCI_GOTOPOS, 0);
		pluginAction(plugin, QStringLiteral("Comment Function"))->trigger();
		QCOMPARE(text(), QStringLiteral("/**\n"
										" *  \\brief Brief description\n"
										" *  \n"
										" *  \\param [in] a Description for a\n"
										" *  \\param [in] b Description for b\n"
										" *  \\return Return description\n"
										" *  \n"
										" *  \\details More details\n"
										" */\n"
										"int add(int a, int b)\n{\n}\n"));
		// the first field is selected, and marked; Tab goes to the next
		auto selected = [&] {
			const QByteArray all = text().toUtf8();
			return QString::fromUtf8(all.mid(sci(SCI_GETSELECTIONSTART), sci(SCI_GETSELECTIONEND) - sci(SCI_GETSELECTIONSTART)));
		};
		QCOMPARE(selected(), QStringLiteral("Brief description"));
		const auto indicator = reinterpret_cast<int (*)()>(dlsym(dlopen(NPLX_PORTS_DIR "/DoxyIt/DoxyIt.so", RTLD_NOW | RTLD_NOLOAD), "nplxDoxyItIndicator"));
		QVERIFY(indicator);
		QVERIFY(sci(SCI_INDICATORVALUEAT, indicator(), sci(SCI_GETSELECTIONSTART)));
		_npp->activateWindow(); // a dialog closed by an earlier test may have left another window active
		view()->setFocus();
		QTRY_VERIFY(view()->hasFocus());
		QTest::keyClick(view(), Qt::Key_Tab);
		QCOMPARE(selected(), QStringLiteral("Description for a"));
		QTest::keyClick(view(), Qt::Key_Escape);
		QTest::keyClick(view(), Qt::Key_Tab); // no more fields: a tab
		QVERIFY2(text().contains(QStringLiteral(" *  \\param [in] a \t\n")), qPrintable(text())); // the selected field replaced
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// active commenting: "/**" and Enter open a block
		open(writeFile(QStringLiteral("doxy2.cpp"), ""));
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		_npp->activateWindow(); // a dialog closed by an earlier test may have left another window active
		view()->setFocus();
		QTRY_VERIFY(view()->hasFocus());
		QTest::keyClicks(view(), QStringLiteral("/**"));
		QTest::keyClick(view(), Qt::Key_Return);
		QTRY_COMPARE(text(), QStringLiteral("/**\n *  \n */"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 8);
		// Enter in the block: the next line goes on
		QTest::keyClicks(view(), QStringLiteral("text"));
		sci(SCI_AUTOCCANCEL); // NotePadLX's word completion
		QTest::keyClick(view(), Qt::Key_Return);
		QTRY_COMPARE(text(), QStringLiteral("/**\n *  text\n *  \n */"));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void regexViewer()
	{
		if (!loaded("RegexViewer"))
			QSKIP("RegexViewer not built");
		const QString plugin = QStringLiteral("Datamodder Regex Viewer");
		open(writeFile(QStringLiteral("regex.txt"), "2024-01-02 x\n2025-03-04 y\nno date\n"));
		pluginAction(plugin, QStringLiteral("Show Regex Viewer"))->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("RegexViewerPanel"));
		QVERIFY(panel);
		auto* paste = panel->findChild<QPlainTextEdit*>(QStringLiteral("paste"));
		QVERIFY(paste);
		paste->setPlainText(QStringLiteral("pattern = re.compile(r\"(\\d{4})-(\\d{2})\")"));
		auto* found = panel->findChild<QLabel*>(QStringLiteral("found"));
		auto* status = panel->findChild<QLabel*>(QStringLiteral("status"));
		QTRY_VERIFY(found->text().contains(QStringLiteral("Python")));
		QTRY_VERIFY2(status->text().contains(QStringLiteral("2 matches")), qPrintable(status->text()));
		// the pattern as Notepad++ Find takes it, each group coloured in the document
		const auto first = reinterpret_cast<int (*)()>(dlsym(dlopen(NPLX_PORTS_DIR "/RegexViewer/RegexViewer.so", RTLD_NOW | RTLD_NOLOAD), "nplxRegexViewerIndicator"));
		QVERIFY(first && first() > 0);
		// the colours cycle when fewer indicators were left than groups
		const auto colors = reinterpret_cast<int (*)()>(dlsym(dlopen(NPLX_PORTS_DIR "/RegexViewer/RegexViewer.so", RTLD_NOW | RTLD_NOLOAD), "nplxRegexViewerColors"));
		QVERIFY(colors && colors() >= 1);
		QTRY_VERIFY(sci(SCI_INDICATORVALUEAT, first() + 1, 0));  // group 1: 2024 (coloured once the search has run)
		if (colors() > 1)
			QVERIFY(!sci(SCI_INDICATORVALUEAT, first() + 1, 5)); // not the month
		QTRY_VERIFY2(sci(SCI_INDICATORVALUEAT, first() + 1 + (1 % colors()), 5), qPrintable(QStringLiteral("first %1, colours %2, at 5: %3").arg(first()).arg(colors()).arg(sci(SCI_INDICATORALLONFOR, 5)) + QStringLiteral(" at 0: %1, view %2, text %3").arg(sci(SCI_INDICATORALLONFOR, 0)).arg(int(_npp->currentView())).arg(text())));  // group 2: 01
		QVERIFY(sci(SCI_INDICATORVALUEAT, first(), 4));      // the match box
		QVERIFY(!sci(SCI_INDICATORVALUEAT, first(), 8));
		auto* table = panel->findChild<QTableView*>(QStringLiteral("matches"));
		QCOMPARE(table->model()->rowCount(), 2);
		QCOMPARE(table->model()->index(1, 2).data().toString(), QStringLiteral("2025-03"));
		QCOMPARE(table->model()->index(1, 1).data().toInt(), 2); // its line
		QVERIFY(panel->findChild<QTextBrowser*>(QStringLiteral("explanation"))->toPlainText().contains(QStringLiteral("digit")));

		// Next match selects in the document
		sci(SCI_GOTOPOS, 0);
		pluginAction(plugin, QStringLiteral("Next match"))->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 0);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 7);
		pluginAction(plugin, QStringLiteral("Next match"))->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 13);

		// a Python replacement, converted; Replace all in one undo step
		auto* replace = panel->findChild<QLineEdit*>(QStringLiteral("replace"));
		replace->setText(QStringLiteral("\\2/\\1"));
		emit replace->textEdited(replace->text());
		QTRY_VERIFY(panel->findChild<QLabel*>(QStringLiteral("replNpp"))->text().contains(QStringLiteral("${2}/${1}")));
		QTRY_VERIFY(table->model()->columnCount() == 6); // #, Line, Match, 2 groups, Result
		pluginAction(plugin, QStringLiteral("Replace all"))->trigger();
		QCOMPARE(text(), QStringLiteral("01/2024-02 x\n03/2025-04 y\nno date\n"));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("2024-01-02 x\n2025-03-04 y\nno date\n"));

		// the flags and the flavour: a bad pattern says why
		paste->setPlainText(QStringLiteral("(unclosed"));
		QTRY_VERIFY(panel->findChild<QTextBrowser*>(QStringLiteral("explanation"))->toPlainText().contains(QStringLiteral("\u2716")));
		pluginAction(plugin, QStringLiteral("Clear highlights"))->trigger();
		QVERIFY(!sci(SCI_INDICATORVALUEAT, first(), 4));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppMarkdownNext()
	{
		if (!loaded("NppMarkdownNext"))
			QSKIP("NppMarkdownNext not built");
		const QString plugin = QStringLiteral("NppMarkdownNext");
		open(writeFile(QStringLiteral("reader.md"),
			"# Title\n\nSome **bold** text.\n\n- [ ] first task\n- [x] done task\n\n> [!NOTE]\n> A note\n\n```cpp\nint main() { return 0; }\n```\n\n## Second\n\n| a | b |\n|---|---|\n| 1 | 2 |\n"));
		// shown for Markdown files (AutoShowPanel)
		auto* reader = _npp->findChild<QTextBrowser*>(QStringLiteral("reader"));
		QTRY_VERIFY(reader && reader->isVisible());
		QTRY_VERIFY(reader->toPlainText().contains(QStringLiteral("Title")));
		const QString shown = reader->toPlainText();
		QVERIFY(shown.contains(QStringLiteral("bold")));
		QVERIFY(!shown.contains(QStringLiteral("**")));
		QVERIFY(shown.contains(QStringLiteral("\u2610")) && shown.contains(QStringLiteral("\u2611")));
		QVERIFY(shown.contains(QStringLiteral("A note")));
		QVERIFY(shown.contains(QStringLiteral("int main()")));
		QStringList anchors;
		for (QTextBlock b = reader->document()->begin(); b.isValid(); b = b.next())
			for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it)
				anchors += it.fragment().charFormat().anchorNames();
		QVERIFY2(anchors.contains(QStringLiteral("L14")), qPrintable(anchors.join(u','))); // "## Second": its source line
		QVERIFY(anchors.contains(QStringLiteral("L16")));													// the table

		// a task box edits the document
		emit reader->anchorClicked(QUrl(QStringLiteral("task:4: ")));
		QVERIFY(text().contains(QStringLiteral("- [x] first task")));
		emit reader->anchorClicked(QUrl(QStringLiteral("task:5:x")));
		QVERIFY(text().contains(QStringLiteral("- [ ] done task")));
		QTRY_VERIFY(reader->toPlainText().count(QStringLiteral("\u2611")) == 1);

		// typing re-renders
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 9, reinterpret_cast<sptr_t>("\nnew text"));
		QTRY_VERIFY(reader->toPlainText().contains(QStringLiteral("new text")));

		// the outline
		auto* outline = _npp->findChild<QListWidget*>(QStringLiteral("outline"));
		QVERIFY(outline);
		QCOMPARE(outline->count(), 2);
		QCOMPARE(outline->item(1)->text().trimmed(), QStringLiteral("Second"));

		// the theme
		pluginAction(plugin, QStringLiteral("Theme: Dark"))->trigger();
		QVERIFY(reader->palette().color(QPalette::Base).lightness() < 80);
		pluginAction(plugin, QStringLiteral("Theme: Light"))->trigger();
		QVERIFY(reader->palette().color(QPalette::Base).lightness() > 200);
		pluginAction(plugin, QStringLiteral("Theme: Follow Notepad++"))->trigger();

		// Copy rendered HTML
		pluginAction(plugin, QStringLiteral("Copy rendered HTML to clipboard"))->trigger();
		const QMimeData* mime = QApplication::clipboard()->mimeData();
		QVERIFY(mime->html().contains(QStringLiteral("<h1")));
		QVERIFY(mime->text().contains(QStringLiteral("Title")));

		// the panel toggles; a text file hides it
		pluginAction(plugin, QStringLiteral("Toggle Markdown Reader (Kelk)"))->trigger();
		QTRY_VERIFY(!reader->isVisible());
		pluginAction(plugin, QStringLiteral("Toggle Markdown Reader (Kelk)"))->trigger();
		QTRY_VERIFY(reader->isVisible());
		open(writeFile(QStringLiteral("plain.txt"), "plain\n"));
		QTRY_VERIFY(!reader->isVisible());
		_npp->command(IDM_FILE_CLOSE);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		pluginAction(plugin, QStringLiteral("Toggle Markdown Reader (Kelk)"))->trigger();
		if (reader->isVisible())
			pluginAction(plugin, QStringLiteral("Toggle Markdown Reader (Kelk)"))->trigger();
	}

	void androidLogger()
	{
		if (!loaded("AndroidLogger"))
			QSKIP("AndroidLogger not built");
		const QString plugin = QStringLiteral("AndroidLogger");
		void* so = dlopen(NPLX_PORTS_DIR "/AndroidLogger/AndroidLogger.so", RTLD_NOW | RTLD_NOLOAD);
		const auto setAdb = reinterpret_cast<void (*)(const char*)>(dlsym(so, "nplxAndroidLoggerSetAdb"));
		const auto parseLs = reinterpret_cast<int (*)(const char*, char*, int)>(dlsym(so, "nplxAndroidLoggerParseLs"));
		QVERIFY(setAdb && parseLs);
		// a fake adb: "adb shell" runs what it reads, logcat prints two lines
		const QString adb = writeFile(QStringLiteral("fake-adb.sh"),
			"#!/bin/sh\n"
			"if [ \"$1\" = shell ] && [ $# -eq 1 ]; then\n"
			"  while read l; do case \"$l\" in exit) exit 0;; logcat*) printf 'I/ActivityManager( 123): Start\\r\\nE/AndroidRuntime(  99): crash\\r\\n';; *) echo \"out:$l\";; esac; done\n"
			"elif [ \"$1\" = exec-out ]; then printf '\\211PNG\\r\\n\\032\\nxx'\n"
			"fi\n");
		QFile::setPermissions(adb, QFile::permissions(adb) | QFileDevice::ExeOwner);
		setAdb(adb.toUtf8().constData());

		// App Log: the lexer, then the log streamed into the document
		newDocument("");
		pluginAction(plugin, QStringLiteral("App Log"))->trigger();
		QTRY_VERIFY2(text().contains(QStringLiteral("---- exit ----")), qPrintable(text()));
		QVERIFY(text().startsWith(QStringLiteral("I/ActivityManager( 123): Start\nE/AndroidRuntime(  99): crash\n")));
		char lexer[32] = {};
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		QCOMPARE(QByteArray(lexer), QByteArray("AndroidLogger"));
		sci(SCI_COLOURISE, 0, -1);
		QCOMPARE(sci(SCI_GETSTYLEAT, 5), 2);  // COLOR_INFO
		QCOMPARE(sci(SCI_GETSTYLEAT, 35), 4); // COLOR_ERROR
		QVERIFY(!pluginAction(plugin, QStringLiteral("App Log"))->isChecked());
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// Android Shell: the "> command" lines at the top
		newDocument("> getprop ro.x\n# a comment\n> echo y\nnot a command\n");
		pluginAction(plugin, QStringLiteral("Android Shell"))->trigger();
		QTRY_VERIFY(text().contains(QStringLiteral("---- exit ----")));
		QVERIFY(text().contains(QStringLiteral("out:getprop ro.x\nout:echo y\n")));
		QVERIFY(!text().contains(QStringLiteral("out:not")));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// Capture
		QFile::remove(QDir::tempPath() + QStringLiteral("/nplx-androidlogger/device.png"));
		pluginAction(plugin, QStringLiteral("Capture"))->trigger();
		QVERIFY(QFile::exists(QDir::tempPath() + QStringLiteral("/nplx-androidlogger/device.png")));

		// the filer's listing (toybox and old toolbox ls)
		char out[512] = {};
		parseLs("total 12\n"
				"drwxrwx--x  4 root sdcard_rw 4096 2024-01-01 12:00 .\n"
				"drwxrwx--x  2 root sdcard_rw 4096 2024-01-01 12:00 Download\n"
				"-rw-rw----  1 root sdcard_rw 1234 2024-01-02 13:00 my file.txt\n"
				"lrwxrwxrwx root root 2024-01-01 12:00 sdcard -> /storage/self/primary\n",
			out, sizeof out);
		QCOMPARE(QString::fromUtf8(out), QStringLiteral("d:Download:4096\nd:sdcard:\nf:my file.txt:1234\n"));
	}

	void scrollMarks()
	{
		if (!loaded("ScrollMarks"))
			QSKIP("ScrollMarks not built");
		const QString plugin = QStringLiteral("ScrollMarks");
		QByteArray doc;
		for (int i = 1; i <= 300; ++i)
			doc += (i == 10 || i == 150 || i == 290) ? "call foo here\n" : "line " + QByteArray::number(i) + "\n";
		newDocument(doc);
		auto* v = qobject_cast<QAbstractScrollArea*>(view());
		QVERIFY(v);
		QAction* show = pluginAction(plugin, QStringLiteral("Show Markers"));
		QVERIFY(show->isChecked());
		// the bar: between the text and the native scrollbar, in the right viewport margin (after Dual Scrollbars' strip)
		QWidget* bar = v->findChild<QWidget*>(QStringLiteral("ScrollMarksBar"));
		QVERIFY(bar);
		QTRY_VERIFY(bar->isVisible());
		QWidget* nativeBar = v->verticalScrollBar()->parentWidget();
		QTRY_VERIFY(bar->geometry().left() > v->viewport()->geometry().right());
		QTRY_VERIFY2(bar->geometry().right() < nativeBar->geometry().left(),
			qPrintable(QStringLiteral("bar %1-%2, scrollbar %3, viewport %4").arg(bar->geometry().left()).arg(bar->geometry().right())
				.arg(nativeBar->geometry().left()).arg(v->viewport()->geometry().right())));
		if (QWidget* mirror = v->findChild<QWidget*>(QStringLiteral("DualScrollbarsMirror")); mirror && mirror->isVisible())
			QVERIFY(mirror->geometry().right() < bar->geometry().left());
		const int textRight = v->viewport()->geometry().right();

		// select foo on line 10: three markers
		const sptr_t first = sci(SCI_POSITIONFROMLINE, 9) + 5;
		sci(SCI_SETSEL, first, first + 3);
		auto runs = [&] {
			const QImage image = bar->grab().toImage();
			const int x = image.width() / 2;
			const QRgb back = image.pixel(x, image.height() - 1);
			QList<QPair<int, int>> found;
			for (int y = 0; y < image.height(); ++y)
				if (image.pixel(x, y) != back)
				{
					if (!found.isEmpty() && found.last().second == y - 1)
						found.last().second = y;
					else
						found.append({ y, y });
				}
			return found;
		};
		QTRY_VERIFY(runs().size() >= 3);
		const auto marks = runs();

		// Next Occurrence goes to line 150, then 290, and wraps to 10
		QAction* next = pluginAction(plugin, QStringLiteral("Next Occurrence"));
		next->trigger();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETSELECTIONSTART)), 149);
		QCOMPARE(sci(SCI_GETSELECTIONEND) - sci(SCI_GETSELECTIONSTART), 3);
		next->trigger();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETSELECTIONSTART)), 289);
		next->trigger();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETSELECTIONSTART)), 9);
		pluginAction(plugin, QStringLiteral("Previous Occurrence"))->trigger();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETSELECTIONSTART)), 289);

		// a click on the middle marker shows line 150 (the caret stays: "move the caret" is off by default)
		sci(SCI_SETFIRSTVISIBLELINE, 0);
		const auto middle = marks[marks.size() / 2];
		QTest::mouseClick(bar, Qt::LeftButton, {}, QPoint(bar->width() / 2, (middle.first + middle.second) / 2));
		const sptr_t top = sci(SCI_GETFIRSTVISIBLELINE);
		QVERIFY2(top > 100 && top < 150 && top + sci(SCI_LINESONSCREEN) > 149, qPrintable(QString::number(top)));

		// hover a marker: the preview shows its lines, styled like the editor, with a caption
		{
			const QPoint at(bar->width() / 2, (marks.last().first + marks.last().second) / 2);
			QMouseEvent move(QEvent::MouseMove, QPointF(at), QPointF(bar->mapToGlobal(at)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(bar, &move);
			QWidget* preview = nullptr;
			QTRY_VERIFY((preview = [] {
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->objectName() == QLatin1String("ScrollMarksPreview") && w->isVisible())
						return w;
				return static_cast<QWidget*>(nullptr);
			}()) != nullptr);
			auto* caption = preview->findChild<QLabel*>(QStringLiteral("ScrollMarksPreviewCaption"));
			QVERIFY(caption);
			QVERIFY2(caption->text().startsWith(QStringLiteral("Line 290")) && caption->text().contains(QStringLiteral("3 / 3")), qPrintable(caption->text()));
			QEvent leave(QEvent::Leave);
			QApplication::sendEvent(bar, &leave);
			QTRY_VERIFY(!preview->isVisible());
		}

		// off: the bar and its margin go
		show->trigger();
		QVERIFY(!show->isChecked());
		QTRY_VERIFY(!bar->isVisible());
		QCOMPARE(v->viewport()->geometry().right(), textRight + bar->width());
		show->trigger();
		QTRY_VERIFY(bar->isVisible());
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void sqlFormatter()
	{
		if (!loaded("SqlFormatter"))
			QSKIP("SqlFormatter not built");
		const QString plugin = QStringLiteral("Datamodder SQL Formatter");
		// regrouped into submenus as upstream does
		QVERIFY(pluginAction(plugin, QStringLiteral("Format on Save/On")));
		QVERIFY(pluginAction(plugin, QStringLiteral("Dialects/Snowflake")));
		QVERIFY(!pluginAction(plugin, QStringLiteral("Dialect: from Snowflake")));
		QAction* format = pluginAction(plugin, QStringLiteral("Format SQL")); // its Ctrl+Alt+Shift+F is taken in NotePadLX
		QVERIFY(format);

		// upstream's golden file, default settings
		auto slurp = [](const QString& name) {
			QFile f(QStringLiteral(NPLX_TEST_SOURCE_DATA_DIR "/../PluginsNotePadLX/ported/SqlFormatter/tests/") + name);
			return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
		};
		const QByteArray queries = slurp(QStringLiteral("basic_test_queries.sql"));
		QVERIFY(!queries.isEmpty());
		newDocument(queries);
		format->trigger();
		QCOMPARE(text(), QString::fromUtf8(slurp(QStringLiteral("golden_default.txt"))));

		// the selection only
		newDocument("keep;\nSELECT a,b FROM t WHERE x=1");
		sci(SCI_SETSEL, 6, sci(SCI_GETLENGTH));
		format->trigger();
		QCOMPARE(text(), QStringLiteral("keep;\nselect a\n     , b\n  from t\n where x = 1"));
		// minify
		pluginAction(plugin, QStringLiteral("Minify SQL"))->trigger();
		QVERIFY2(!text().mid(6).contains(QLatin1Char('\n')), qPrintable(text()));

		// paste list, from the clipboard
		newDocument("");
		QApplication::clipboard()->setText(QStringLiteral("alpha\tbeta\n42\nx y\n")); // a row and a column of a spreadsheet
		pluginAction(plugin, QStringLiteral("Paste List/Comma + space  (a, b, c)"))->trigger();
		QCOMPARE(text(), QStringLiteral("'alpha', 'beta', 42, 'x y'"));

		// boolean, casing and comments keep string literals
		newDocument("where a = TRUE and b='true' -- note");
		pluginAction(plugin, QStringLiteral("Boolean/TRUE/FALSE \u2192 1/0"))->trigger();
		QCOMPARE(text(), QStringLiteral("where a = 1 and b='true' -- note"));
		pluginAction(plugin, QStringLiteral("Change Casing (excl. string literals)/UPPERCASE"))->trigger();
		QCOMPARE(text(), QStringLiteral("WHERE A = 1 AND B='true' -- NOTE"));
		pluginAction(plugin, QStringLiteral("Comment Style/-- \u2192 /* */"))->trigger();
		QCOMPARE(text(), QStringLiteral("WHERE A = 1 AND B='true' /* NOTE */"));
		// numbers
		newDocument("select 1,234.56");
		pluginAction(plugin, QStringLiteral("Number Format/EN \u2192 NL  (1,234.56 \u2192 1.234,56)"))->trigger();
		QCOMPARE(text(), QStringLiteral("select 1.234,56"));

		// a dialect: from MS SQL to the one in Settings (ANSI by default)
		newDocument("SELECT ISNULL(a, 0) FROM t");
		pluginAction(plugin, QStringLiteral("Dialects/MS SQL  (T-SQL)"))->trigger();
		QVERIFY2(text().contains(QStringLiteral("COALESCE"), Qt::CaseInsensitive), qPrintable(text()));

		// the settings dialog: its pages, and Save writes FormatSQL.ini
		QTimer::singleShot(0, [] {
			QTRY_VERIFY_WITH_TIMEOUT(QApplication::activeModalWidget(), 3000);
			QWidget* dlg = QApplication::activeModalWidget();
			QCOMPARE(dlg->objectName(), QStringLiteral("SqlFormatterSettings"));
			QCOMPARE(dlg->findChild<QListWidget*>(QStringLiteral("nav"))->count(), 9);
			dlg->findChild<QRadioButton*>(QStringLiteral("kw2"))->setChecked(true); // keywords uppercase
			dlg->findChild<QPushButton*>(QStringLiteral("save"))->click();
		});
		pluginAction(plugin, QStringLiteral("Settings..."))->trigger();
		newDocument("select a from t");
		format->trigger();
		QVERIFY2(text().startsWith(QStringLiteral("SELECT a")), qPrintable(text()));
		QFile ini(QString::fromStdWString(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/FormatSQL.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		QVERIFY(ini.readAll().contains("Keywords=upper"));
		ini.close();
		ini.remove();
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppNetNote()
	{
		if (!loaded("NppNetNote"))
			QSKIP("NppNetNote not built");
		const QString plugin = QStringLiteral("NppNetNote");
		newDocument("hello world");
		pluginAction(plugin, QStringLiteral("Show Dialog"))->trigger();
		QWidget* panel = nullptr;
		QTRY_VERIFY((panel = _npp->findChild<QWidget*>(QStringLiteral("NppNetNotePanel"))) != nullptr);
		const quint16 port = 47321;
		panel->findChild<QSpinBox*>(QStringLiteral("port"))->setValue(port);
		auto* status = panel->findChild<QLineEdit*>(QStringLiteral("status"));
		panel->findChild<QPushButton*>(QStringLiteral("serve"))->click();
		QCOMPARE(status->text(), QStringLiteral("Listening..."));

		// the test is the other side, speaking upstream's protocol: "NDS", int type, unsigned size, payload
		QTcpSocket peer;
		peer.connectToHost(QHostAddress::LocalHost, port);
		QVERIFY(peer.waitForConnected(3000));
		QTRY_COMPARE(status->text(), QStringLiteral("Connected"));
		QByteArray in;
		auto nextPacket = [&](int& type) -> QByteArray {
			type = 0;
			QDeadlineTimer deadline(3000);
			quint32 size = 0;
			while (!deadline.hasExpired())
			{
				in += peer.readAll();
				if (in.size() >= 11)
				{
					std::memcpy(&size, in.constData() + 7, 4);
					if (in.size() >= 11 + qsizetype(size))
						break;
				}
				QTest::qWait(10);
			}
			if (in.size() < 11 + qsizetype(size) || in.size() < 11)
				return {};
			std::memcpy(&type, in.constData() + 3, 4);
			const QByteArray payload = in.mid(11, size);
			in.remove(0, 11 + size);
			return payload;
		};
		auto send = [&](int type, const QByteArray& payload) {
			QByteArray b("NDS");
			const quint32 size = quint32(payload.size());
			b.append(reinterpret_cast<const char*>(&type), 4).append(reinterpret_cast<const char*>(&size), 4).append(payload);
			peer.write(b);
			peer.flush();
		};
		auto ints = [](std::initializer_list<quint32> v) {
			QByteArray b;
			for (quint32 x : v)
				b.append(reinterpret_cast<const char*>(&x), 4);
			return b;
		};
		// the server: version, token, file (name as UTF-16), the document
		int type = 0;
		QByteArray p = nextPacket(type);
		QCOMPARE(type, 0x040);
		QCOMPARE(p, ints({ 0, 2 }));
		p = nextPacket(type);
		QCOMPARE(type, 0x080);
		p = nextPacket(type);
		QCOMPARE(type, 0x100);
		const QString name = QString::fromUtf16(reinterpret_cast<const char16_t*>(p.constData() + 16), (p.size() - 16) / 2);
		QVERIFY2(name.startsWith(QStringLiteral("new ")), qPrintable(name));
		p = nextPacket(type);
		QCOMPARE(type, 0x004);
		QCOMPARE(p.mid(12), QByteArray("hello world"));

		// the other side's version, then an insertion: in the document, acknowledged
		send(0x040, ints({ 0, 2 }));
		send(0x001, ints({ 4, 0, 0 }) + "abc ");
		QTRY_COMPARE(text(), QStringLiteral("abc hello world"));
		p = nextPacket(type);
		QCOMPARE(type, 0x020);
		// a local change goes to the other side
		sci(SCI_INSERTTEXT, 15, reinterpret_cast<LPARAM>("!"));
		p = nextPacket(type);
		QCOMPARE(type, 0x001);
		QCOMPARE(p.mid(12), QByteArray("!"));
		quint32 pos = 0;
		std::memcpy(&pos, p.constData() + 4, 4);
		QCOMPARE(pos, 15u);
		// and a deletion by the other side
		send(0x002, ints({ 4, 0, 1 }));
		QTRY_COMPARE(text(), QStringLiteral("hello world!"));
		nextPacket(type);
		QCOMPARE(type, 0x020);

		// chat, UTF-16 on the network
		const QString hi = QStringLiteral("hi \u00fc");
		send(0x008, ints({ quint32(hi.size()) }) + QByteArray(reinterpret_cast<const char*>(hi.utf16()), hi.size() * 2));
		auto* history = panel->findChild<QPlainTextEdit*>(QStringLiteral("history"));
		QTRY_VERIFY2(history->toPlainText().contains(QStringLiteral(">> hi \u00fc")), qPrintable(history->toPlainText()));

		// the other side leaves
		peer.disconnectFromHost();
		QTRY_COMPARE(status->text(), QStringLiteral("Disconnected"));
		QTRY_VERIFY(panel->findChild<QPushButton*>(QStringLiteral("serve"))->isEnabled());
		sci(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("x")); // not shared any more
		QCOMPARE(text(), QStringLiteral("xhello world!"));
		pluginAction(plugin, QStringLiteral("Show Dialog"))->trigger();
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void gotoLineCol()
	{
		if (!loaded("GotoLineCol"))
			QSKIP("GotoLineCol not built");
		const QString plugin = QStringLiteral("Goto Line, Column");
		const QString ini = QString::fromStdWString(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/GotoLineCol.ini");
		QFile::remove(ini);
		// line 2: a TAB, then "é" (2 bytes) and "€" (3 bytes)
		newDocument("first line\n\t\xC3\xA9x\xE2\x82\xACyz\nthird");
		pluginAction(plugin, QStringLiteral("&Show GotoLineCol Panel"))->trigger();
		QWidget* panel = nullptr;
		QTRY_VERIFY((panel = _npp->findChild<QWidget*>(QStringLiteral("GotoLineColPanel"))) != nullptr);
		auto* line = panel->findChild<QSpinBox*>(QStringLiteral("line"));
		auto* column = panel->findChild<QSpinBox*>(QStringLiteral("column"));
		auto* go = panel->findChild<QPushButton*>(QStringLiteral("go"));
		auto* useByte = panel->findChild<QCheckBox*>(QStringLiteral("useByteCol"));
		auto* info = panel->findChild<QLabel*>(QStringLiteral("cursorPosData"));
		QVERIFY(line && column && go && useByte && info);
		QVERIFY(useByte->isChecked()); // upstream default: byte columns
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("lineRange"))->text(), QStringLiteral("[Max for file: 3]"));

		// byte column 5 of line 2: TAB (1), é (2-3), x (4), the euro sign's first byte (5)
		line->setValue(2);
		column->setValue(5);
		go->click();
		QCOMPARE(sci(SCI_GETCURRENTPOS), 11 + 4);
		QVERIFY2(info->text().contains(QStringLiteral("UTF-8 Bytes: <0xE2> 0x82 0xAC")), qPrintable(info->text()));
		QVERIFY(info->text().contains(QStringLiteral("Unicode: U+20AC")));
		QVERIFY2(info->text().contains(QStringLiteral("Currency Symbols")), qPrintable(info->text()));
		QVERIFY(info->text().contains(QStringLiteral("EURO SIGN")));
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("colRange"))->text(), QStringLiteral("[Max for line: 10]"));
		// the destination's call tip, and the caret flashed as a block
		QTRY_VERIFY(sci(SCI_CALLTIPACTIVE));
		QCOMPARE(sci(SCI_GETCARETSTYLE) & CARETSTYLE_BLOCK, CARETSTYLE_BLOCK);

		// character columns: the TAB counts as the tab width, the é as one
		useByte->setChecked(false);
		QCOMPARE(QSettings(ini, QSettings::IniFormat).value(QStringLiteral("Preferences/UseByteCol")).toInt(), 0);
		const int tabWidth = int(sci(SCI_GETTABWIDTH));
		line->setValue(2);
		column->setValue(tabWidth + 2); // x
		go->click();
		QCOMPARE(sci(SCI_GETCHARAT, sci(SCI_GETCURRENTPOS)), LRESULT('x'));
		QVERIFY2(info->text().contains(QStringLiteral("LATIN SMALL LETTER X")), qPrintable(info->text()));

		// the spin arrows: down is the next column, up the previous
		const int col = column->value();
		column->stepBy(-1);
		QCOMPARE(column->value(), col + 1);
		QVERIFY(info->text().contains(QStringLiteral("EURO SIGN")));
		column->stepBy(1);
		QCOMPARE(column->value(), col);
		line->stepBy(-1);
		QCOMPARE(line->value(), 3);
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 2);

		// moving the caret refreshes the cursor data
		sci(SCI_GOTOPOS, 0);
		QTRY_VERIFY2(info->text().contains(QStringLiteral("LATIN SMALL LETTER F")), qPrintable(info->text()));
		QTRY_VERIFY(!sci(SCI_CALLTIPACTIVE));

		// preferences
		QTimer::singleShot(0, [] {
			auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			if (!dlg || dlg->objectName() != QLatin1String("GotoLineColPreferences"))
				return;
			dlg->findChild<QCheckBox*>(QStringLiteral("showCalltip"))->setChecked(false);
			dlg->findChild<QSpinBox*>(QStringLiteral("caretFlash"))->setValue(1);
			dlg->accept();
		});
		pluginAction(plugin, QStringLiteral("&Preferences"))->trigger();
		QSettings settings(ini, QSettings::IniFormat);
		QCOMPARE(settings.value(QStringLiteral("Preferences/ShowCallTip")).toInt(), 0);
		QCOMPARE(settings.value(QStringLiteral("Preferences/FlashSeconds")).toInt(), 1);

		pluginAction(plugin, QStringLiteral("&Show GotoLineCol Panel"))->trigger();
		QTest::qWait(3200); // the flash timers end
		QFile::remove(ini);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void linterPP()
	{
		if (!loaded("LinterPP"))
			QSKIP("Linter++ not built");
		const QString plugin = QStringLiteral("Linter++");
		// stand-in linters: one reads stdin, one the temporary copy (%%) and reports the variable MYVAR
		const QString stdinLint = _tmp.filePath(QStringLiteral("lpp_stdin.sh"));
		const QString fileLint = _tmp.filePath(QStringLiteral("lpp_file.sh"));
		auto script = [](const QString& path, const QByteArray& body) {
			QFile f(path);
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("#!/bin/sh\n" + body);
			f.close();
			f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
		};
		script(stdinLint, "n=$(wc -l)\n"
						  "echo \"<?xml version='1.0'?><checkstyle><file><error line='1' column='2' severity='warning' message='lines: $n' source='stdlint.rule1'/>"
						  "<error line='3' column='1' severity='error' message='bad thing' source='stdlint.rule2'/></file></checkstyle>\"\n"
						  "echo 'a note' >&2\n");
		script(fileLint, "case \"$1\" in *.linter.tmp.lpp) ;; *) echo \"wrong target $1\" >&2; exit 3;; esac\n"
						 "test -f \"$1\" || { echo 'no temp file' >&2; exit 2; }\n"
						 "echo \"<?xml version='1.0'?><checkstyle><file><error line='2' column='3' message='var=$MYVAR env=$TARGET_EXT' source='filelint'/></file></checkstyle>\"\n");
		const QString conf = QString::fromStdWString(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/Linter++.xml");
		auto writeConfig = [&](const QByteArray& xml) {
			QFile f(conf);
			QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
			f.write(xml);
			f.flush();
			// a new modification time for the refresh check
			f.setFileTime(QDateTime::currentDateTime().addSecs(++_lppStamp), QFileDevice::FileModificationTime);
		};
		writeConfig("<?xml version=\"1.0\" encoding=\"utf-8\" ?>\n<LinterPP>\n"
					"  <messages><warning><red>0</red><green>0</green><blue>255</blue></warning></messages>\n"
					"  <indicator><style>squiggle</style><colour><as_message/></colour></indicator>\n"
					"  <variables><variable><name>MYVAR</name><command><program>/bin/echo</program><args>hello $TARGET_FILENAME</args></command></variable></variables>\n"
					"  <linters><linter><extensions><extension>.lpp</extension></extensions><commands>\n"
					"    <command><program>" + stdinLint.toUtf8() + "</program><args></args></command>\n"
					"    <command><program>" + fileLint.toUtf8() + "</program><args>\n   %%</args></command>\n"
					"    <command><program>/nonexistent/linter</program><args>-x</args></command>\n"
					"  </commands></linter></linters>\n</LinterPP>\n");
		void* lib = dlopen(NPLX_PORTS_DIR "/LinterPP/LinterPP.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto busy = reinterpret_cast<bool (*)()>(dlsym(lib, "nplxLinterPPBusy"));
		auto indicatorOf = reinterpret_cast<int (*)()>(dlsym(lib, "nplxLinterPPIndicator"));
		const QString code = writeFile(QStringLiteral("code.lpp"), "one\ntwo x\nthree\n");
		open(code);
		QTRY_VERIFY_WITH_TIMEOUT(!busy(), 10000);
		QTest::qWait(400);
		QTRY_VERIFY_WITH_TIMEOUT(!busy(), 10000);

		pluginAction(plugin, QStringLiteral("Show linter results"))->trigger();
		QWidget* dlg = nullptr;
		QTRY_VERIFY((dlg = _npp->findChild<QWidget*>(QStringLiteral("LinterPPOutput"))) != nullptr);
		auto* tabs = dlg->findChild<QTabWidget*>(QStringLiteral("tabs"));
		auto* lints = dlg->findChild<QTreeWidget*>(QStringLiteral("lints"));
		auto* system = dlg->findChild<QTreeWidget*>(QStringLiteral("systemErrors"));
		QVERIFY(tabs && lints && system);
		QCOMPARE(lints->topLevelItemCount(), 3);
		QCOMPARE(tabs->tabText(0), QStringLiteral("Lint Errors (3)"));
		// sorted by line; tool = the first word of source; the variable reached the file linter
		QCOMPARE(lints->topLevelItem(0)->text(3), QStringLiteral("lines: 3"));
		QCOMPARE(lints->topLevelItem(0)->text(2), QStringLiteral("stdlint"));
		QCOMPARE(lints->topLevelItem(1)->text(3), QStringLiteral("var=hello code.lpp env=.lpp"));
		QCOMPARE(lints->topLevelItem(2)->text(3), QStringLiteral("bad thing"));
		// the warning in the configured colour
		QCOMPARE(lints->topLevelItem(0)->foreground(3).color(), QColor(0, 0, 255));
		// system errors: the stderr note, the program that does not exist
		QCOMPARE(system->topLevelItemCount(), 2);
		QStringList sys;
		for (int i = 0; i < 2; ++i)
			sys << system->topLevelItem(i)->text(3);
		QVERIFY2(sys.join(QLatin1Char('|')).contains(QStringLiteral("a note")), qPrintable(sys.join(QLatin1Char('|'))));
		QVERIFY2(sys.join(QLatin1Char('|')).contains(QStringLiteral("Can't execute command: /nonexistent/linter -x")), qPrintable(sys.join(QLatin1Char('|'))));
		QVERIFY(!QFile::exists(code + QStringLiteral(".linter.tmp.lpp"))); // removed after the run

		// the indicator, taken with the first marks: squiggle, coloured by message, at line 2 column 3
		const int indicator = indicatorOf();
		QVERIFY(indicator >= 0);
		QCOMPARE(sci(SCI_INDICGETSTYLE, indicator), INDIC_SQUIGGLE);
		const Sci_Position at = sci(SCI_POSITIONFROMLINE, 1) + 2;
		QCOMPARE(sci(SCI_INDICATORVALUEAT, indicator, at) & 0xFFFFFF, 0xFFFF00); // no severity: the default colour, cyan (BGR)
		QCOMPARE(sci(SCI_INDICATORVALUEAT, indicator, sci(SCI_POSITIONFROMLINE, 2)) & 0xFFFFFF, 0x0000FF); // error: red
		QVERIFY(sci(SCI_INDICATORALLONFOR, at) & (1 << indicator));

		// next / previous message moves the caret
		sci(SCI_GOTOPOS, 0);
		pluginAction(plugin, QStringLiteral("Show next message"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS), 1);
		pluginAction(plugin, QStringLiteral("Show next message"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS), at);
		pluginAction(plugin, QStringLiteral("Show previous message"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS), 1);

		// disabled: no marks, "Linting disabled"
		pluginAction(plugin, QStringLiteral("Enabled"))->trigger();
		QTRY_COMPARE_WITH_TIMEOUT(lints->topLevelItemCount() == 1 ? lints->topLevelItem(0)->text(3) : QString(), QStringLiteral("Linting disabled"), 5000);
		QVERIFY(!(sci(SCI_INDICATORALLONFOR, at) & (1 << indicator)));
		pluginAction(plugin, QStringLiteral("Enabled"))->trigger();
		QTRY_COMPARE_WITH_TIMEOUT(lints->topLevelItemCount(), 3, 10000);

		// a broken configuration is reported
		writeConfig("<LinterPP><linters>");
		sci(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>(" "));
		QTRY_VERIFY_WITH_TIMEOUT(system->topLevelItemCount() == 1, 10000);
		QTRY_VERIFY_WITH_TIMEOUT(!busy(), 10000);
		QCOMPARE(lints->topLevelItemCount(), 0);

		QFile::remove(conf);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		QTRY_VERIFY_WITH_TIMEOUT(!busy(), 10000);
	}

	void raScript()
	{
		if (!loaded("RAScript"))
			QSKIP("RAScript not built");
		// the grammar, written to the plugins config folder at start-up as upstream does
		const QString conf = QString::fromStdWString(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/RAScript.xml");
		QVERIFY(QFile::exists(conf));
		const QByteArray code = "// #ID = 123\nif (x == 1) { return \"a{0}\" }\nfunction f(p) { caf\xC3\xA9 = 0x1F }\n";
		open(writeFile(QStringLiteral("code.rascript"), code));
		char lexer[32] = {};
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		QCOMPARE(QByteArray(lexer), QByteArray("RAScript"));
		sci(SCI_COLOURISE, 0, -1);
		auto styleAt = [&](const char* needle, int offset = 0) {
			const int at = int(code.indexOf(needle)) + offset;
			return int(sci(SCI_GETSTYLEAT, at));
		};
		const bool dark = _npp->nppMessage(NPPM_ISDARKMODEENABLED, 0, 0) != 0;
		auto st = [dark](int light) { return dark ? light + 1 : light; };
		QCOMPARE(styleAt("//"), st(25));         // header line: a comment
		QCOMPARE(styleAt("#ID"), st(29));        // its key
		QCOMPARE(styleAt("123"), dark ? 41 : 40); // its value
		QCOMPARE(styleAt("if"), st(3));          // control
		QCOMPARE(styleAt("x =="), st(1));        // variable
		QCOMPARE(styleAt("1)"), st(9));          // number
		QCOMPARE(styleAt("\"a"), st(23));        // string
		QCOMPARE(styleAt("{0}"), st(46));        // placeholder
		QCOMPARE(styleAt("{0}", 1), st(1));
		QCOMPARE(styleAt("function"), st(17));
		QCOMPARE(styleAt("f(p"), st(21));        // function name
		QCOMPARE(styleAt("p)"), st(52));         // parameter
		QCOMPARE(styleAt("caf"), st(50));        // assignment, the non-ASCII letter included
		QCOMPARE(styleAt("\xC3\xA9"), st(50));
		QCOMPARE(styleAt("0x1F"), st(11));       // hexadecimal
		// the styles' backgrounds follow the editor's
		QCOMPARE(sci(SCI_STYLEGETBACK, st(3)), sci(SCI_STYLEGETBACK, STYLE_DEFAULT));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void sessionMgr()
	{
		if (!loaded("SessionMgr"))
			QSKIP("SessionMgr not built");
		const QString plugin = QStringLiteral("Session Manager");
		const QString conf = QString::fromStdWString(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/SessionMgr/");
		const QString sesDir = conf + QStringLiteral("sessions/");
		// the files upstream makes at start-up
		QVERIFY(QFile::exists(conf + QStringLiteral("settings.xml")));
		QVERIFY(QFile::exists(conf + QStringLiteral("global.xml")));
		QVERIFY(QFile::exists(sesDir + QStringLiteral("Default.npp-session")));
		QVERIFY(QFile::exists(conf + QStringLiteral("backup/settings.xml")));

		// the P2P API (SessionMgrApi.h)
		struct ApiData
		{
			long message;
			const wchar_t* caller;
			int iData;
			wchar_t wData[260];
		};
		auto api = [this](long msg, int iData = 0, const QString& w = QString()) {
			ApiData d{};
			d.message = 0x8000 + msg;
			d.iData = iData;
			w.toWCharArray(d.wData);
			_npp->nppMessage(NPPM_MSGTOPLUGIN, reinterpret_cast<WPARAM>(L"SessionMgr.so"), reinterpret_cast<LPARAM>(&d));
			return std::make_pair(d.iData, QString::fromWCharArray(d.wData));
		};
		QCOMPARE(api(5), std::make_pair(-1, QStringLiteral("Default"))); // SMM_SES_GET_NAME
		QCOMPARE(api(9, 13).second, QStringLiteral(".npp-session"));     // SMM_CFG_GET_STR sessionExtension
		QCOMPARE(api(99).first, -4);                                       // SM_INVMSG
		QCOMPARE(api(7, 0).first, -1);                                     // SMM_CFG_GET_INT automaticSave
		api(8, 0, QString(QChar(0)));                                     // automatic save off for the rest of the test
		QCOMPARE(api(7, 0).second.size(), 0);

		// save: the session file, and the global properties with the bookmark
		const QString a = writeFile(QStringLiteral("sesA.txt"), "one\ntwo\nthree\n");
		const QString b = writeFile(QStringLiteral("sesB.txt"), "bee\n");
		open(a);
		sci(SCI_GOTOLINE, 1);
		_npp->command(IDM_SEARCH_TOGGLE_BOOKMARK);
		QVERIFY(sci(SCI_MARKERGET, 1) != 0);
		open(b);
		pluginAction(plugin, QStringLiteral("Sa&ve current"))->trigger();
		auto readAll = [](const QString& f) {
			QFile file(f);
			return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
		};
		const QString def = readAll(sesDir + QStringLiteral("Default.npp-session"));
		QVERIFY2(def.contains(QStringLiteral("sesA.txt")) && def.contains(QStringLiteral("sesB.txt")), qPrintable(def));
		const QString global = readAll(conf + QStringLiteral("global.xml"));
		QVERIFY2(global.contains(QStringLiteral("sesA.txt")) && global.contains(QStringLiteral("<Mark line=\"1\"")), qPrintable(global));

		// the Sessions dialog: a new empty session "Work", made a favorite, then loaded
		auto sessionsDialog = [] { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); };
		auto listNames = [](QDialog* dlg) {
			QStringList out;
			auto* list = dlg->findChild<QListWidget*>(QStringLiteral("sessions"));
			for (int i = 0; i < list->count(); ++i)
				out << list->item(i)->text().section(QLatin1Char('\t'), 1);
			return out;
		};
		auto select = [](QDialog* dlg, const QString& name) {
			auto* list = dlg->findChild<QListWidget*>(QStringLiteral("sessions"));
			for (int i = 0; i < list->count(); ++i)
				if (list->item(i)->text().section(QLatin1Char('\t'), 1) == name)
					list->setCurrentRow(i);
		};
		auto answerName = [](const char* dialog, const QString& name) {
			QTimer::singleShot(0, [dialog, name] {
				auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
				if (!d || d->objectName() != QLatin1String(dialog))
					return;
				d->findChild<QLineEdit*>(QStringLiteral("name"))->setText(name);
				d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
			});
		};
		QStringList seen;
		QTimer::singleShot(0, [&] {
			QDialog* dlg = sessionsDialog();
			if (!dlg || dlg->objectName() != QLatin1String("SessionMgrSessions"))
				return;
			auto click = [dlg](const char* name) { dlg->findChild<QPushButton*>(QString::fromLatin1(name))->click(); };
			answerName("SessionMgrNew", QStringLiteral("Work"));
			click("new");
			seen = listNames(dlg);
			select(dlg, QStringLiteral("Work"));
			click("favorite");
			click("load");
		});
		pluginAction(plugin, QStringLiteral("&Sessions..."))->trigger();
		QVERIFY2(seen.contains(QStringLiteral("Default")) && seen.contains(QStringLiteral("Work")), qPrintable(seen.join(',')));
		QCOMPARE(api(5).second, QStringLiteral("Work"));
		QVERIFY(text().isEmpty()); // the empty session: everything closed
		auto flush = reinterpret_cast<void (*)()>(dlsym(dlopen(NPLX_PORTS_DIR "/SessionMgr/SessionMgr.so", RTLD_NOW | RTLD_NOLOAD), "nplxSessionMgrFlush"));
		QVERIFY(flush);
		flush();
		QString settings = readAll(conf + QStringLiteral("settings.xml"));
		QVERIFY2(settings.contains(QStringLiteral("<Favorites>\n        <item value=\"Work\"/>")) || settings.contains(QStringLiteral("<item value=\"Work\"/>")), qPrintable(settings));
		QVERIFY(settings.contains(QStringLiteral("<currentSession value=\"Work\"/>")));
		QVERIFY(settings.contains(QStringLiteral("<previousSession value=\"Default\"/>")));

		// Load previous: the files back, the bookmark from the global properties
		pluginAction(plugin, QStringLiteral("Load &previous"))->trigger();
		QCOMPARE(api(5).second, QStringLiteral("Default"));
		QVERIFY(_npp->nppMessage(NPPM_GETNBOPENFILES, 0, ALL_OPEN_FILES) >= 2);
		const auto opened = _npp->nppMessage(NPPM_GETNBOPENFILES, 0, ALL_OPEN_FILES);
		open(a); // already open: activated, not opened again
		QCOMPARE(_npp->nppMessage(NPPM_GETNBOPENFILES, 0, ALL_OPEN_FILES), opened);
		QVERIFY(sci(SCI_MARKERGET, 1) != 0);
		QCOMPARE(sci(SCI_MARKERGET, 0), 0);

		// rename Work to Job (the favorite follows), then delete it
		QTimer::singleShot(0, [&] {
			QDialog* dlg = sessionsDialog();
			if (!dlg || dlg->objectName() != QLatin1String("SessionMgrSessions"))
				return;
			auto click = [dlg](const char* name) { dlg->findChild<QPushButton*>(QString::fromLatin1(name))->click(); };
			select(dlg, QStringLiteral("Work"));
			answerName("SessionMgrRename", QStringLiteral("Job"));
			click("rename");
			seen = listNames(dlg);
			flush();
			select(dlg, QStringLiteral("Job"));
			QTimer::singleShot(0, [] {
				if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
					box->button(QMessageBox::Ok)->click();
			});
			click("delete");
			seen << QStringLiteral("|") << listNames(dlg);
			click("close");
		});
		pluginAction(plugin, QStringLiteral("&Sessions..."))->trigger();
		QCOMPARE(seen.join(','), QStringLiteral("Default,Job,|,Default"));
		QVERIFY(!QFile::exists(sesDir + QStringLiteral("Job.npp-session")));
		flush();
		settings = readAll(conf + QStringLiteral("settings.xml"));
		QVERIFY2(!settings.contains(QStringLiteral("\"Job\"")) && !settings.contains(QStringLiteral("\"Work\"")), qPrintable(settings));

		// the favorites are in the menu from the next start, as upstream; the API toggles them
		QCOMPARE(api(12, 1, QStringLiteral("Default")).first, -1); // SMM_FAV_SET
		flush();
		QVERIFY(readAll(conf + QStringLiteral("settings.xml")).contains(QStringLiteral("<item value=\"Default\"/>")));
		QCOMPARE(api(11).first, -1); // SMM_FAV_CLR
		api(8, 0, QString(QChar(1))); // automatic save back on
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void xsvViewer()
	{
		if (!loaded("xsvViewer"))
			QSKIP("xsvViewer not built");
		const QString plugin = QStringLiteral("xsvViewer++");
		auto tableOf = reinterpret_cast<QWidget* (*)(int)>(dlsym(dlopen(NPLX_PORTS_DIR "/xsvViewer/xsvViewer.so", RTLD_NOW | RTLD_NOLOAD), "nplxXsvViewerTable"));
		QVERIFY(tableOf);
		auto viewIndex = [this] { return int(_npp->nppMessage(NPPM_GETCURRENTVIEW, 0, 0)); };

		// a .csv file opens as a table over the text, which is locked
		const QString csv = writeFile(QStringLiteral("xsv.csv"), "name,value,flag\nb,10,x\na,2.5,y\nc,NA,z\n");
		_npp->activateWindow(); // the table takes the focus: in the active window
		open(csv);
		QWidget* table = tableOf(viewIndex());
		QVERIFY(table);
		QTRY_VERIFY(table->isVisible());
		QCOMPARE(sci(SCI_GETREADONLY), 1);
		auto* left = table->findChild<QLabel*>(QStringLiteral("statusLeft"));
		QVERIFY2(left->text().startsWith(QStringLiteral("3 rows  \u00B7  3 columns  \u00B7  Comma  \u00B7  UTF-8")), qPrintable(left->text()));
		auto* grid = table->findChild<QAbstractScrollArea*>(QStringLiteral("grid"));
		QVERIFY(grid);
		QTRY_VERIFY(grid->hasFocus());

		auto copyCell = [&](int row, int column) {
			QTest::keyClick(grid, Qt::Key_Home, Qt::ControlModifier);
			for (int i = 0; i < row; ++i)
				QTest::keyClick(grid, Qt::Key_Down);
			for (int i = 0; i < column; ++i)
				QTest::keyClick(grid, Qt::Key_Right);
			QTest::keyClick(grid, Qt::Key_C, Qt::ControlModifier);
			QString copied = QApplication::clipboard()->text();
			if (copied.endsWith(QLatin1Char('\n'))) // every row copied ends its line
				copied.chop(1);
			return copied;
		};
		QCOMPARE(copyCell(0, 0), QStringLiteral("b"));
		auto* filter = table->findChild<QLineEdit*>(QStringLiteral("filter"));
		QVERIFY(filter);
		QTest::keyClick(grid, Qt::Key_F, Qt::ControlModifier); // Ctrl+F: the row filter
		QTRY_VERIFY(filter->hasFocus());
		QTest::keyClicks(filter, QStringLiteral(">5"));
		QTest::keyClick(filter, Qt::Key_Return);
		QTRY_VERIFY2(left->text().startsWith(QStringLiteral("1 of 3 rows")), qPrintable(left->text()));
		QTRY_VERIFY(grid->hasFocus());
		QCOMPARE(copyCell(0, 0), QStringLiteral("b"));
		QTest::keyClick(grid, Qt::Key_Escape); // clears the filters
		QTRY_VERIFY2(left->text().startsWith(QStringLiteral("3 rows")), qPrintable(left->text()));
		QTRY_COMPARE(filter->text(), QString());

		// Ctrl+Shift+C copies with the header; a whole column's statistics in the status bar
		QTest::keyClick(grid, Qt::Key_Home, Qt::ControlModifier);
		QTest::keyClick(grid, Qt::Key_Right);
		QTest::keyClick(grid, Qt::Key_Down, Qt::ShiftModifier | Qt::ControlModifier);
		QTest::keyClick(grid, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("value\n10\n2.5\nNA\n"));
		auto* right = table->findChild<QLabel*>(QStringLiteral("statusRight"));
		QVERIFY2(right->text().contains(QStringLiteral("n 2")) && right->text().contains(QStringLiteral("sum 12.5")), qPrintable(right->text()));

		// Enter shows the cell in the text: the table goes, the caret is on the cell
		QTest::keyClick(grid, Qt::Key_Home, Qt::ControlModifier);
		QTest::keyClick(grid, Qt::Key_Down);
		QTest::keyClick(grid, Qt::Key_Right);
		QTest::keyClick(grid, Qt::Key_Return);
		QTRY_VERIFY(!table->isVisible());
		QCOMPARE(sci(SCI_GETREADONLY), 0);
		QCOMPARE(int(sci(SCI_GETCURRENTPOS)), int(QByteArray("name,value,flag\nb,10,x\na,").size()));

		// edited text, then the table again: it reads the new text
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 7, reinterpret_cast<LPARAM>("d,40,w\n"));
		pluginAction(plugin, QStringLiteral("Table / Text"))->trigger();
		QTRY_VERIFY(table->isVisible());
		QVERIFY2(left->text().startsWith(QStringLiteral("4 rows")), qPrintable(left->text()));

		// sorting from the header: the "value" column, descending after a second click
		auto columnX = reinterpret_cast<int (*)(int, int)>(dlsym(dlopen(NPLX_PORTS_DIR "/xsvViewer/xsvViewer.so", RTLD_NOW | RTLD_NOLOAD), "nplxXsvViewerColumnX"));
		QVERIFY(columnX);
		const int clicked = columnX(viewIndex(), 1);
		QVERIFY(clicked > 0);
		auto* gridHeaderClick = grid->viewport();
		const int headerY = 8;
		QTest::mouseClick(gridHeaderClick, Qt::LeftButton, Qt::NoModifier, QPoint(clicked, headerY));
		QCOMPARE(copyCell(0, 1), QStringLiteral("2.5"));
		QCOMPARE(copyCell(3, 1), QStringLiteral("NA")); // missing values stay last
		QTest::mouseClick(gridHeaderClick, Qt::LeftButton, Qt::NoModifier, QPoint(clicked, headerY));
		QCOMPARE(copyCell(0, 1), QStringLiteral("40"));
		QCOMPARE(copyCell(3, 1), QStringLiteral("NA"));
		QTest::mouseClick(gridHeaderClick, Qt::LeftButton, Qt::NoModifier, QPoint(clicked, headerY)); // unsorted
		QCOMPARE(copyCell(0, 0), QStringLiteral("b"));

		// Export View as TSV: a new tab
		pluginAction(plugin, QStringLiteral("Export View as TSV"))->trigger();
		QCOMPARE(text(), QStringLiteral("name\tvalue\tflag\nb\t10\tx\na\t2.5\ty\nc\tNA\tz\nd\t40\tw\n"));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		QTRY_VERIFY(tableOf(viewIndex()));

		// the Columns dialog hides "flag"; the layout is remembered when the file closes
		table = tableOf(viewIndex());
		QTimer::singleShot(0, [] {
			auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			if (!dlg || dlg->objectName() != QLatin1String("xsvViewerColumns"))
				return;
			auto* list = dlg->findChild<QListWidget*>(QStringLiteral("columns"));
			list->item(2)->setCheckState(Qt::Unchecked);
			dlg->findChild<QPushButton*>(QStringLiteral("close"))->click();
		});
		table->findChild<QPushButton*>(QStringLiteral("columns"))->click();
		QVERIFY2(left->text().contains(QStringLiteral("2 of 3 columns")), qPrintable(left->text()));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		const QString conf = QString::fromStdWString(NppParameters::getInstance().getPluginConfDir());
		QFile layouts(conf + QStringLiteral("/xsvViewer.layouts.ini"));
		QVERIFY(layouts.open(QIODevice::ReadOnly));
		const QString saved = QString::fromUtf8(layouts.readAll());
		QVERIFY2(saved.contains(QLatin1Char('[') + csv + QLatin1Char(']')) && saved.contains(QStringLiteral("hidden=0,0,1")), qPrintable(saved));
		open(csv); // the layout comes back
		QTRY_VERIFY(tableOf(viewIndex()));
		left = tableOf(viewIndex())->findChild<QLabel*>(QStringLiteral("statusLeft"));
		QVERIFY2(left->text().contains(QStringLiteral("2 of 3 columns")), qPrintable(left->text()));
		pluginAction(plugin, QStringLiteral("Reset Layout of This File"))->trigger();
		QVERIFY2(left->text().contains(QStringLiteral("3 columns")) && !left->text().contains(QStringLiteral(" of 3 columns")), qPrintable(left->text()));

		// Options: thousands separators, kept in xsvViewer.ini
		QTimer::singleShot(0, [] {
			auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			if (!dlg || dlg->objectName() != QLatin1String("xsvViewerOptions"))
				return;
			dlg->findChild<QCheckBox*>(QStringLiteral("Thousandsseparators"))->setChecked(true);
			dlg->accept();
		});
		pluginAction(plugin, QStringLiteral("Options..."))->trigger();
		QFile ini(conf + QStringLiteral("/xsvViewer.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		QVERIFY(QString::fromUtf8(ini.readAll()).contains(QStringLiteral("thousands=1")));
		QTimer::singleShot(0, [] {
			auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			if (!dlg || dlg->objectName() != QLatin1String("xsvViewerOptions"))
				return;
			dlg->findChild<QPushButton*>(QStringLiteral("reset"))->click();
			dlg->accept();
		});
		pluginAction(plugin, QStringLiteral("Options..."))->trigger();

		// a plain text file is left alone; the command makes a table of it all the same
		_npp->command(IDM_FILE_CLOSE);
		newDocument("x;y\n1;2\n");
		QVERIFY(!tableOf(viewIndex()));
		pluginAction(plugin, QStringLiteral("Table / Text"))->trigger();
		QTRY_VERIFY(tableOf(viewIndex()));
		left = tableOf(viewIndex())->findChild<QLabel*>(QStringLiteral("statusLeft"));
		QVERIFY2(left->text().startsWith(QStringLiteral("1 rows  \u00B7  2 columns  \u00B7  Semicolon")), qPrintable(left->text()));
		pluginAction(plugin, QStringLiteral("Table / Text"))->trigger();
		QTRY_VERIFY(!tableOf(viewIndex()));
		QCOMPARE(sci(SCI_GETREADONLY), 0);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void luaScript()
	{
		if (!loaded("LuaScript"))
			QSKIP("LuaScript not built");
		const QString plugin = QStringLiteral("LuaScript");
		void* lib = dlopen(NPLX_PORTS_DIR "/LuaScript/LuaScript.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto run = reinterpret_cast<void (*)(const char*)>(dlsym(lib, "nplxLuaScriptRun"));
		auto consoleOf = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxLuaScriptConsole"));
		QVERIFY(run && consoleOf);

		// the console: an output and an input view, docked
		pluginAction(plugin, QStringLiteral("Show Console"))->trigger();
		QWidget* console = consoleOf();
		QVERIFY(console);
		QTRY_VERIFY(console->isVisible());
		QVERIFY(pluginAction(plugin, QStringLiteral("Show Console"))->isChecked());
		auto* output = static_cast<ScintillaEditView*>(console->findChild<QWidget*>(QStringLiteral("output")));
		auto* input = static_cast<ScintillaEditView*>(console->findChild<QWidget*>(QStringLiteral("input")));
		QVERIFY(output && input);
		auto outText = [&] { return QString::fromStdString(output->getText()); };
		QVERIFY(outText().contains(QStringLiteral("Lua 5.3")));

		// the startup script ran, its shortcut is in the menu, its ready handler was called
		output->execute(SCI_SETREADONLY, 0);
		output->execute(SCI_CLEARALL);
		run("print(lua_started, ready_seen)");
		QVERIFY2(outText().contains(QStringLiteral("true\ttrue")), qPrintable(outText()));
		newDocument("mixed Case");
		pluginAction(plugin, QStringLiteral("Uppercase Document"))->trigger();
		QCOMPARE(text(), QStringLiteral("MIXED CASE"));

		// the editor and npp objects: Scintilla and NotePadLX messages
		newDocument("abc");
		run("editor:AppendText('def')");
		QCOMPARE(text(), QStringLiteral("abcdef"));
		run("editor.CurrentPos = 2; print('pos', editor.CurrentPos, editor.Length)");
		QCOMPARE(sci(SCI_GETCURRENTPOS), 2);
		QVERIFY2(outText().contains(QStringLiteral("pos\t2\t6")), qPrintable(outText()));
		const QString file = writeFile(QStringLiteral("lua.txt"), "x\n");
		open(file);
		run("print('path', npp:GetFullCurrentPath())"); // a wide-string result
		QVERIFY2(outText().contains(QStringLiteral("path\t") + file), qPrintable(outText()));
		run("print('mode', winfile.attributes(npp:GetFullCurrentPath(), 'mode'))");
		QVERIFY(outText().contains(QStringLiteral("mode\tfile")));

		// an error is written to the console
		run("error('boom')");
		QVERIFY(outText().contains(QStringLiteral("boom")));

		// callbacks and timers
		run("npp.AddEventHandler('OnSave', function(f) saved = f end)");
		sci(SCI_APPENDTEXT, 1, reinterpret_cast<sptr_t>("y"));
		_npp->command(IDM_FILE_SAVE);
		run("print('saved', saved)");
		QVERIFY2(outText().contains(QStringLiteral("saved\t") + file), qPrintable(outText()));
		run("hits = 0; npp.StartTimer(10, function(id) hits = hits + 1; if hits == 3 then npp.StopTimer(id) end end)");
		QTest::qWait(200);
		run("print('hits', hits)");
		QVERIFY2(outText().contains(QStringLiteral("hits\t3")), qPrintable(outText()));

		// the input: Enter runs it, Up recalls it, Escape clears
		_npp->activateWindow();
		input->setFocus();
		QTRY_VERIFY(input->hasFocus());
		QTest::keyClicks(input, QStringLiteral("40+2"));
		QTest::keyClick(input, Qt::Key_Return);
		QTRY_VERIFY2(outText().contains(QStringLiteral("40+2\n42")), qPrintable(outText()));
		QCOMPARE(QString::fromStdString(input->getText()), QString());
		QTest::keyClick(input, Qt::Key_Up);
		QCOMPARE(QString::fromStdString(input->getText()), QStringLiteral("40+2"));
		QTest::keyClick(input, Qt::Key_Escape);
		QCOMPARE(QString::fromStdString(input->getText()), QString());

		// other plugins run statements (NPPM_MSGTOPLUGIN, NppLuaScript.h)
		struct LuaScriptInfo { int structVersion; int flags; const char* script; } info{ 1, 0, "from_plugin = 7" };
		CommunicationInfo ci{ WM_USER + 3500 + 1, L"Test.so", &info };
		_npp->nppMessage(NPPM_MSGTOPLUGIN, reinterpret_cast<WPARAM>(L"LuaScript.so"), reinterpret_cast<LPARAM>(&ci));
		run("print('from', from_plugin)");
		QVERIFY(outText().contains(QStringLiteral("from\t7")));

		pluginAction(plugin, QStringLiteral("Show Console"))->trigger();
		QTRY_VERIFY(!console->isVisible());
		QVERIFY(!pluginAction(plugin, QStringLiteral("Show Console"))->isChecked());
		_npp->command(IDM_FILE_CLOSE);
	}

	void markdownFeatures()
	{
		if (!loaded("MarkdownFeatures"))
			QSKIP("MarkdownFeatures not built");
		const QString plugin = QStringLiteral("Markdown Features");
		void* lib = dlopen(NPLX_PORTS_DIR "/MarkdownFeatures/MarkdownFeatures.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto viewOf = reinterpret_cast<QWidget* (*)(int)>(dlsym(lib, "nplxMarkdownFeaturesView"));
		auto outlineOf = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxMarkdownFeaturesOutline"));
		QVERIFY(viewOf && outlineOf);
		_npp->activateWindow();
		open(writeFile(QStringLiteral("features.md"),
			"# Guide\n\nSome words here.\n\n## Setup *fast*\n\n| a | bb |\n|---|---|\n| ccc | d |\n\nSub\n---\n\n```\n# not a heading\n```\n"));

		// the rendered view over the editor, and back
		QAction* toggle = pluginAction(plugin, QStringLiteral("Toggle Rendered View"));
		toggle->trigger();
		auto* rendered = qobject_cast<QTextBrowser*>(viewOf(0));
		QVERIFY(rendered && rendered->isVisible());
		QCOMPARE(rendered->geometry(), view()->rect());
		QVERIFY(rendered->toPlainText().contains(QStringLiteral("Some words here.")));
		QVERIFY(toggle->isChecked());
		toggle->trigger();
		QVERIFY(!rendered->isVisible());
		QVERIFY(!toggle->isChecked());

		// the outline: the headings in their tree, not the one in the code block; a click goes to the line
		pluginAction(plugin, QStringLiteral("Document Outline"))->trigger();
		QWidget* outline = outlineOf();
		QVERIFY(outline && outline->isVisible());
		auto* tree = outline->findChild<QTreeWidget*>(QStringLiteral("headings"));
		QCOMPARE(tree->topLevelItemCount(), 1);
		QTreeWidgetItem* guide = tree->topLevelItem(0);
		QCOMPARE(guide->text(0), QStringLiteral("Guide"));
		QCOMPARE(guide->childCount(), 2);
		QCOMPARE(guide->child(0)->text(0), QStringLiteral("Setup fast"));
		QCOMPARE(guide->child(1)->text(0), QStringLiteral("Sub"));
		emit tree->itemClicked(guide->child(1), 0);
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 10);
		outline->findChild<QLineEdit*>(QStringLiteral("filter"))->setText(QStringLiteral("set"));
		QCOMPARE(tree->topLevelItemCount(), 1);
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("Setup fast"));
		outline->findChild<QLineEdit*>(QStringLiteral("filter"))->clear();
		// a new heading: the outline follows after a pause
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 10, reinterpret_cast<sptr_t>("\n# Second\n"));
		QTRY_COMPARE(tree->topLevelItemCount(), 2);
		// the status bar: the words and where the caret is
		QTRY_VERIFY(_npp->statusBar()->findChildren<QLabel*>().first()->text().contains(QStringLiteral("words")));

		// format the table: its lines as wide as each other
		sci(SCI_GOTOLINE, 7);
		pluginAction(plugin, QStringLiteral("Format Table"))->trigger();
		const QStringList lines = text().split(QLatin1Char('\n'));
		QCOMPARE(lines[6].size(), lines[8].size());
		QCOMPARE(lines[7].size(), lines[8].size());
		QVERIFY(lines[8].startsWith(QStringLiteral("| ccc ")));
		// Tab moves to the next cell
		view()->setFocus();
		sci(SCI_GOTOPOS, sci(SCI_POSITIONFROMLINE, 6) + 2);
		QTest::keyClick(view(), Qt::Key_Tab);
		const auto cell = sci(SCI_GETSELECTIONSTART) - sci(SCI_POSITIONFROMLINE, 6);
		QVERIFY(cell > 2);
		QVERIFY(text().split(QLatin1Char('\n'))[6] == lines[6]); // no tab typed

		// bold around the selection
		const auto word = text().indexOf(QStringLiteral("words"));
		sci(SCI_SETSEL, word, word + 5);
		pluginAction(plugin, QStringLiteral("Bold"))->trigger();
		QVERIFY(text().contains(QStringLiteral("Some **words** here.")));
		// a list goes on after Enter
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 7, reinterpret_cast<sptr_t>("- first"));
		QTest::keyClick(view(), Qt::Key_Return);
		QVERIFY(text().endsWith(QStringLiteral("- first\n- ")));

		// the paste of a URL over a selection makes a link
		const auto at = text().indexOf(QStringLiteral("Some"));
		sci(SCI_SETSEL, at, at + 4);
		QGuiApplication::clipboard()->setText(QStringLiteral("https://example.org"));
		QTest::keyClick(view(), Qt::Key_V, Qt::ControlModifier);
		QVERIFY(text().contains(QStringLiteral("[Some](https://example.org) **words**")));

		// copy as HTML: the selection rendered, as HTML on the clipboard
		const auto boldAt = text().indexOf(QStringLiteral("**words**"));
		sci(SCI_SETSEL, boldAt, boldAt + 9);
		pluginAction(plugin, QStringLiteral("Copy as HTML"))->trigger();
		const QMimeData* copied = QGuiApplication::clipboard()->mimeData();
		QVERIFY(copied->hasHtml());
		QVERIFY(copied->html().contains(QStringLiteral("words")));
		QVERIFY(copied->html().contains(QStringLiteral("font-weight")) || copied->html().contains(QStringLiteral("<strong")));

		// the table of contents at the caret
		sci(SCI_DOCUMENTSTART);
		pluginAction(plugin, QStringLiteral("Insert/Update TOC"))->trigger();
		QVERIFY(text().contains(QStringLiteral("(#setup-fast)")));

		// the settings are kept
		QFile settings(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppMarkdownFeatures/settings.json"));
		pluginAction(plugin, QStringLiteral("Document Outline"))->trigger();
		QVERIFY(!outline->isVisible());
		QTRY_VERIFY(settings.exists());
		QVERIFY(settings.open(QIODevice::ReadOnly));
		QVERIFY(settings.readAll().contains("\"outline\""));

		// a document that is not Markdown: the commands leave it as it is
		newDocument("plain words");
		sci(SCI_SETSEL, 0, 5);
		pluginAction(plugin, QStringLiteral("Bold"))->trigger();
		QCOMPARE(text(), QStringLiteral("plain words"));
	}

	void nppMenuScripts()
	{
		if (!loaded("NppMenuScripts"))
			QSKIP("NppMenuScripts not built");
		const QString plugin = QStringLiteral("NppMenuScripts");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppMenuScripts/NppMenuScripts.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto busy = reinterpret_cast<bool (*)()>(dlsym(lib, "nplxMenuScriptsBusy"));
		auto outputOf = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxMenuScriptsOutput"));
		QVERIFY(busy && outputOf);

		// the workspace made at start with the examples and the Node.js helper; its menu before the help menu
		const QString ws = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppMenuScripts/workspace");
		QVERIFY(QFileInfo::exists(ws + QStringLiteral("/menu.json")));
		QVERIFY(QFileInfo::exists(ws + QStringLiteral("/menu-helper.js")));
		QVERIFY(QFileInfo::exists(ws + QStringLiteral("/script/hello-world.py")));
		auto menuNamed = [this](const QString& title) -> QMenu* {
			for (QAction* a : _npp->menuBar()->actions())
				if (a->menu() && a->menu()->title() == title)
					return a->menu();
			return nullptr;
		};
		QVERIFY(menuNamed(QStringLiteral("Sample(&1)")));
		const QList<QAction*> bar = _npp->menuBar()->actions();
		QCOMPARE(bar.last()->text().remove(QLatin1Char('&')), QStringLiteral("?"));
		QCOMPARE(bar[bar.size() - 2]->menu()->title(), QStringLiteral("Sample(&1)"));
		auto* toolbar = _npp->findChild<QToolBar*>(QStringLiteral("NppMenuScriptsToolbar"));
		QVERIFY(toolbar);
		QCOMPARE(toolbar->actions().size(), 3);

		// a menu of our own: a Python script with the Helper API, a Perl one, a command, a menu command
		QFile py(ws + QStringLiteral("/script/edit.py"));
		QVERIFY(py.open(QIODevice::WriteOnly));
		py.write("import menu_helper as npp\n"
				 "print('from python \\x1b[31mred\\x1b[0m')\n"
				 "name = npp.prompt('Name?', 'x')\n"
				 "npp.setLine(npp.getLine().upper() + ' ' + name)\n"
				 "c = npp.getCursor()\n"
				 "print('cursor', c['line'], c['column'])\n"
				 "print('has selection', npp.hasSelection())\n"
				 "npp.setStatusBarText('python was here')\n"
				 "npp.setOutputPaneTitle('Python output')\n");
		py.close();
		QFile pl(ws + QStringLiteral("/script/sleep.pl"));
		QVERIFY(pl.open(QIODevice::WriteOnly));
		pl.write("use MenuHelper ();\nmy $npp = MenuHelper->new();\nprint 'file: ' . $npp->getFileName() . \"\\n\";\nsleep 30;\n");
		pl.close();
		QFile json(ws + QStringLiteral("/menu.json"));
		QVERIFY(json.open(QIODevice::WriteOnly | QIODevice::Truncate));
		json.write(
			"{\n"
			"  \"script_folder\": \"./script\",\n"
			"  \"icon_folder\": \"./icon\",\n"
			"  \"menu\": {\n"
			"    \"Zeta\": [\n"
			"      { \"title\": \"Edit Line\\tCtrl+Alt+Shift+F9\", \"script\": \"edit.py\" },\n"
			"      { \"title\": \"Sleep\", \"script\": \"sleep.pl\" },\n"
			"      {},\n"
			"      { \"title\": \"Deeper\", \"sub\": [ { \"title\": \"Echo\", \"execute\": { \"command\": \"echo \\\"cmd $NMS_NAME\\\"\", \"run_in\": \"output_pane\", \"env\": { \"NMS_NAME\": \"{FILE_NAME}\" } } } ] }\n"
			"    ],\n"
			"    \"Alpha\": [ { \"title\": \"New Document\", \"action\": \"MENU:File/New\" } ]\n"
			"  },\n"
			"  \"toolbar\": [ { \"title\": \"Stop\", \"icon\": \"stop.ico\", \"action\": \"STOP_SCRIPT\" } ]\n"
			"}\n");;
		json.close();
		pluginAction(plugin, QStringLiteral("Rebuild Menu && Toolbar"))->trigger();
		QVERIFY(!menuNamed(QStringLiteral("Sample(&1)")));
		QMenu* zeta = menuNamed(QStringLiteral("Zeta"));
		QMenu* alpha = menuNamed(QStringLiteral("Alpha"));
		QVERIFY(zeta && alpha);
		const QList<QAction*> bar2 = _npp->menuBar()->actions();
		QCOMPARE(bar2[bar2.size() - 3]->menu(), zeta); // in the file's order
		QCOMPARE(zeta->actions().size(), 4);
		QVERIFY(zeta->actions()[2]->isSeparator());
		QCOMPARE(zeta->actions()[0]->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+Shift+F9")));
		toolbar = _npp->findChild<QToolBar*>(QStringLiteral("NppMenuScriptsToolbar"));
		QCOMPARE(toolbar->actions().size(), 1);
		QVERIFY(!toolbar->actions()[0]->icon().isNull());

		// the Python script: a prompt, the line changed, its output in the pane (no Ctrl held from an earlier test's
		// keys: Ctrl+click opens the script instead)
		QTest::keyRelease(view(), Qt::Key_Control);
		const QString doc = writeFile(QStringLiteral("menuscripts.txt"), "first line\nsecond\n");
		open(doc);
		auto* answer = new QTimer(this);
		answer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(answer, &QTimer::timeout, this, [answer] {
			if (auto* dialog = QApplication::activeModalWidget(); dialog && dialog->objectName() == QLatin1String("NppMenuScriptsPrompt"))
			{
				static_cast<QInputDialog*>(dialog)->setTextValue(QStringLiteral("Ünï"));
				static_cast<QDialog*>(dialog)->accept();
				answer->deleteLater();
			}
		});
		answer->start(20);
		zeta->actions()[0]->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(!busy(), 15000);
		QCOMPARE(text(), QStringLiteral("FIRST LINE Ünï\nsecond\n"));
		auto* output = outputOf()->findChild<QPlainTextEdit*>(QStringLiteral("output"));
		QVERIFY(outputOf()->isVisible());
		const QString shown = output->toPlainText();
		QVERIFY2(shown.contains(QStringLiteral("from python red")), qPrintable(shown));
		QVERIFY(shown.contains(QStringLiteral("cursor 0 14")));
		QVERIFY(shown.contains(QStringLiteral("has selection False")));
		QVERIFY(shown.contains(QStringLiteral("[Script completed]")));
		QVERIFY(!shown.contains(QStringLiteral("NPPMENUSCRIPTS"))); // the requests are not shown
		QCOMPARE(_npp->statusBar()->findChildren<QLabel*>().first()->text(), QStringLiteral("Script completed"));

		// the Perl script, stopped from the toolbar
		zeta->actions()[1]->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(output->toPlainText().contains(QStringLiteral("file: ") + doc), 15000);
		QVERIFY(busy());
		toolbar->actions()[0]->trigger();
		QTRY_VERIFY(!busy());
		QVERIFY(output->toPlainText().contains(QStringLiteral("[Script stopped]")));

		// a command in the pane, with its environment
		zeta->actions()[3]->menu()->actions()[0]->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(!busy(), 15000);
		QVERIFY(output->toPlainText().contains(QStringLiteral("cmd menuscripts.txt")));
		QVERIFY(output->toPlainText().contains(QStringLiteral("[External command completed]")));

		// a NotePadLX menu command by its path
		const auto before = sci(SCI_GETDOCPOINTER);
		alpha->actions()[0]->trigger();
		QVERIFY(sci(SCI_GETDOCPOINTER) != before);
		QCOMPARE(text(), QString());

		// the configuration editor: a new menu with a script, saved in order
		auto* edit = new QTimer(this);
		edit->setObjectName(QStringLiteral("answerMessageBox"));
		connect(edit, &QTimer::timeout, this, [edit] {
			auto* dialog = QApplication::activeModalWidget();
			if (!dialog || dialog->objectName() != QLatin1String("NppMenuScriptsConfig"))
				return;
			edit->deleteLater();
			auto* tree = dialog->findChild<QTreeWidget*>(QStringLiteral("items"));
			QTreeWidgetItem* menus = tree->topLevelItem(0);
			if (menus->childCount() != 2 || menus->child(0)->text(0) != QLatin1String("Zeta"))
				return;
			dialog->findChild<QPushButton*>(QStringLiteral("newMenu"))->click();
			dialog->findChild<QLineEdit*>(QStringLiteral("title"))->setText(QStringLiteral("Omega"));
			dialog->findChild<QAction*>(QStringLiteral("newScript"))->trigger();
			dialog->findChild<QLineEdit*>(QStringLiteral("title"))->setText(QStringLiteral("Hello"));
			dialog->findChild<QLineEdit*>(QStringLiteral("value"))->setText(QStringLiteral("hello-world.py"));
			dialog->findChild<QPushButton*>(QStringLiteral("save"))->click();
		});
		edit->start(20);
		pluginAction(plugin, QStringLiteral("Configure Menu..."))->trigger();
		QMenu* omega = menuNamed(QStringLiteral("Omega"));
		QVERIFY(omega);
		QCOMPARE(omega->actions().size(), 1);
		QCOMPARE(omega->actions()[0]->text(), QStringLiteral("Hello"));
		QVERIFY(json.open(QIODevice::ReadOnly));
		const QByteArray saved = json.readAll();
		json.close();
		QVERIFY(saved.indexOf("\"Zeta\"") < saved.indexOf("\"Alpha\""));
		QVERIFY(saved.indexOf("\"Alpha\"") < saved.indexOf("\"Omega\""));
		QVERIFY(saved.contains("\"title\": \"Edit Line\\tCtrl+Alt+Shift+F9\""));
		QVERIFY(saved.contains("\"NMS_NAME\": \"{FILE_NAME}\""));

		// the examples back for the other tests
		QFile::remove(ws + QStringLiteral("/menu.json"));
		QFile::copy(QStringLiteral(NPLX_PORTS_DIR "/NppMenuScripts/workspace-template/menu.json"), ws + QStringLiteral("/menu.json"));
		pluginAction(plugin, QStringLiteral("Rebuild Menu && Toolbar"))->trigger();
		QVERIFY(menuNamed(QStringLiteral("Sample(&1)")));
		pluginAction(plugin, QStringLiteral("Output Pane"))->trigger();
		QVERIFY(!outputOf()->isVisible());
	}

	void jsTool()
	{
		if (!loaded("JSTool"))
			QSKIP("JSTool not built");
		const QString plugin = QStringLiteral("&JSTool");
		void* lib = dlopen(NPLX_PORTS_DIR "/JSTool/JSTool.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto viewerOf = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxJSToolViewer"));
		QVERIFY(viewerOf);

		// format: indented, the language set to JSON
		newDocument("{\"b\":1,\"a\":[true,\"x\"],\"c\":{\"d\":null}}");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		pluginAction(plugin, QStringLiteral("JS&Format"))->trigger();
		QCOMPARE(text(), QStringLiteral("{\n    \"b\": 1,\n    \"a\": [true, \"x\"],\n    \"c\": {\n        \"d\": null\n    }\n}\n"));
		// minify, into a new document
		const auto before = sci(SCI_GETDOCPOINTER);
		pluginAction(plugin, QStringLiteral("JSMin (&New file)"))->trigger();
		QVERIFY(sci(SCI_GETDOCPOINTER) != before);
		QCOMPARE(text(), QStringLiteral("{\"b\":1,\"a\":[true,\"x\"],\"c\":{\"d\":null}}"));
		// sort the keys
		pluginAction(plugin, QStringLiteral("JSON So&rt"))->trigger();
		QVERIFY(text().indexOf(QStringLiteral("\"a\"")) < text().indexOf(QStringLiteral("\"b\"")));
		QVERIFY(text().indexOf(QStringLiteral("\"b\"")) < text().indexOf(QStringLiteral("\"c\"")));

		// the viewer: the tree, a click on a node goes to its line and shows its path
		pluginAction(plugin, QStringLiteral("JSON &Viewer"))->trigger();
		QWidget* viewer = viewerOf();
		QVERIFY(viewer && viewer->isVisible());
		auto* tree = viewer->findChild<QTreeWidget*>(QStringLiteral("tree"));
		QTreeWidgetItem* root = tree->topLevelItem(0);
		QCOMPARE(root->text(0), QStringLiteral("$"));
		QCOMPARE(root->childCount(), 3);
		QCOMPARE(root->child(0)->text(0), QStringLiteral("a: [Array]"));
		QCOMPARE(root->child(0)->child(1)->text(0), QStringLiteral("[1]: \"x\""));
		emit tree->itemClicked(root->child(2)->child(0), 0);
		QCOMPARE(viewer->findChild<QLineEdit*>(QStringLiteral("path"))->text(), QStringLiteral("$.c.d"));
		QVERIFY(text().split(QLatin1Char('\n'))[sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS))].contains(QStringLiteral("\"d\"")));
		// search from the selection
		tree->setCurrentItem(root);
		viewer->findChild<QLineEdit*>(QStringLiteral("search"))->setText(QStringLiteral("x"));
		viewer->findChild<QPushButton*>(QStringLiteral("find"))->click();
		QCOMPARE(tree->currentItem(), root->child(0)->child(1));
		QCOMPARE(viewer->findChild<QLineEdit*>(QStringLiteral("path"))->text(), QStringLiteral("$.a[1]"));
		pluginAction(plugin, QStringLiteral("JSON &Viewer"))->trigger();
		QVERIFY(!viewer->isVisible());

		// the options: tabs, kept in JSMinNpp.ini
		auto* poll = new QTimer(this);
		poll->setObjectName(QStringLiteral("answerMessageBox"));
		connect(poll, &QTimer::timeout, this, [poll] {
			auto* dialog = QApplication::activeModalWidget();
			if (!dialog || dialog->objectName() != QLatin1String("JSToolOptions"))
				return;
			poll->deleteLater();
			dialog->findChild<QCheckBox*>(QStringLiteral("spaces"))->setChecked(false);
			static_cast<QDialog*>(dialog)->accept();
		});
		poll->start(20);
		pluginAction(plugin, QStringLiteral("&Options..."))->trigger();
		QFile ini(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/JSMinNpp.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		QVERIFY(ini.readAll().contains("Indent char=tab"));
		newDocument("{\"k\":1}");
		pluginAction(plugin, QStringLiteral("JS&Format"))->trigger();
		QCOMPARE(text(), QStringLiteral("{\n\t\"k\": 1\n}\n"));
		ini.remove();
		poll = new QTimer(this);
		poll->setObjectName(QStringLiteral("answerMessageBox"));
		connect(poll, &QTimer::timeout, this, [poll] {
			auto* dialog = QApplication::activeModalWidget();
			if (!dialog || dialog->objectName() != QLatin1String("JSToolOptions"))
				return;
			poll->deleteLater();
			dialog->findChild<QCheckBox*>(QStringLiteral("spaces"))->setChecked(true);
			static_cast<QDialog*>(dialog)->accept();
		});
		poll->start(20);
		pluginAction(plugin, QStringLiteral("&Options..."))->trigger();
	}

	void xBracketsLite()
	{
		if (!loaded("XBracketsLite"))
			QSKIP("XBracketsLite not built");
		const QString plugin = QStringLiteral("XBrackets Lite");
		void* lib = dlopen(NPLX_PORTS_DIR "/XBracketsLite/XBracketsLite.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto indicatorOf = reinterpret_cast<int (*)()>(dlsym(lib, "nplxXBracketsIndicator"));
		QVERIFY(indicatorOf);
		QAction* autocomplete = pluginAction(plugin, QStringLiteral("Autocomplete brackets"));
		QVERIFY(!autocomplete->isChecked()); // off for the other tests (initTestCase)
		autocomplete->trigger();
		QVERIFY(autocomplete->isChecked());

		// a C file: '(' gets its ')', typing ')' steps over it, quotes too
		open(writeFile(QStringLiteral("brackets.c"), "int f\n"));
		_npp->activateWindow();
		view()->setFocus();
		sci(SCI_GOTOPOS, 5);
		QTest::keyClicks(view(), QStringLiteral("("));
		QCOMPARE(text(), QStringLiteral("int f()\n"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 6);
		QTest::keyClicks(view(), QStringLiteral("x)"));
		QCOMPARE(text(), QStringLiteral("int f(x)\n"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 8);
		QTest::keyClicks(view(), QStringLiteral(" \"a"));
		QCOMPARE(text(), QStringLiteral("int f(x) \"a\"\n"));
		// the selection enclosed in brackets
		sci(SCI_SETSEL, 6, 7);
		QTest::keyClicks(view(), QStringLiteral("["));
		QCOMPARE(text(), QStringLiteral("int f([x]) \"a\"\n"));

		// go to and select the matching bracket
		sci(SCI_GOTOPOS, 5);
		pluginAction(plugin, QStringLiteral("Go To Matching Bracket"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS), 10);
		pluginAction(plugin, QStringLiteral("Select To Matching Bracket"))->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 5);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 10);
		// the nearest brackets around the caret
		sci(SCI_GOTOPOS, 7);
		pluginAction(plugin, QStringLiteral("Select To Nearest Brackets"))->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 7);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 8);

		// the brackets at the caret highlighted with an indicator of the editor's
		sci(SCI_GOTOPOS, 6);
		// (-2: none left, with all the ported plugins loaded the editor's indicators for plugins are all taken)
		QTRY_VERIFY(indicatorOf() != -1); // reserved from the editor with the first highlight
		if (const int indicator = indicatorOf(); indicator >= 0)
		{
			// inside "(": the ( ) pair
			QTRY_VERIFY(sci(SCI_INDICATORVALUEAT, indicator, 5) != 0);
			QVERIFY(sci(SCI_INDICATORVALUEAT, indicator, 9) != 0);
			QCOMPARE(sci(SCI_INDICATORVALUEAT, indicator, 6), 0);
		}

		// off: typed as it is
		autocomplete->trigger();
		sci(SCI_DOCUMENTEND);
		QTest::keyClicks(view(), QStringLiteral("{"));
		QVERIFY(text().endsWith(QStringLiteral("\n{")));
		QVERIFY(!autocomplete->isChecked());
		sci(SCI_SETSAVEPOINT);
	}

	void xmlTools()
	{
		if (!loaded("XMLTools"))
			QSKIP("XMLTools not built");
		const QString plugin = QStringLiteral("XML Tools");
		void* lib = dlopen(NPLX_PORTS_DIR "/XMLTools/XMLTools.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto setSchema = reinterpret_cast<void (*)(const wchar_t*, const wchar_t*)>(dlsym(lib, "nplxXMLToolsSchema"));
		auto errorCount = reinterpret_cast<int (*)()>(dlsym(lib, "nplxXMLToolsErrorCount"));
		auto setOption = reinterpret_cast<void (*)(const char*, const char*)>(dlsym(lib, "nplxXMLToolsSetOption"));
		auto transform = reinterpret_cast<int (*)(const char*, const char*)>(dlsym(lib, "nplxXMLToolsXslTransform"));
		QVERIFY(setSchema && errorCount && setOption && transform);
		auto annotation = [this](int line) {
			const int length = static_cast<int>(sci(SCI_ANNOTATIONGETTEXT, line));
			QByteArray buffer(length + 1, '\0');
			sci(SCI_ANNOTATIONGETTEXT, line, reinterpret_cast<sptr_t>(buffer.data()));
			buffer.truncate(length);
			return QString::fromUtf8(buffer);
		};

		// a syntax error: an annotation under its line (libxml2)
		open(writeFile(QStringLiteral("broken.xml"), "<?xml version=\"1.0\"?>\n<root>\n  <a>text</b>\n</root>\n"));
		pluginAction(plugin, QStringLiteral("Check XML syntax now"))->trigger();
		QVERIFY(errorCount() >= 1);
		QVERIFY2(annotation(2).contains(QStringLiteral("mismatch")), qPrintable(annotation(2)));
		// typing clears the errors
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 1, reinterpret_cast<sptr_t>(" "));
		QTRY_COMPARE(errorCount(), 0);
		QCOMPARE(annotation(2), QString());
		sci(SCI_SETSAVEPOINT);

		// pretty print and linearize, QuickXml then the two other engines
		open(writeFile(QStringLiteral("pretty.xml"), "<a><b x=\"1\">t</b><c></c></a>"));
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		sci(SCI_SETUSETABS, 1);
		pluginAction(plugin, QStringLiteral("Pretty print"))->trigger();
		QCOMPARE(text(), QStringLiteral("<a>\n\t<b x=\"1\">t</b>\n\t<c/>\n</a>"));
		pluginAction(plugin, QStringLiteral("Linearize"))->trigger();
		QCOMPARE(text(), QStringLiteral("<a><b x=\"1\">t</b><c/></a>"));
		for (const char* engine : { "SimpleXml", "StringXml" })
		{
			setOption("formatingEngine", engine);
			pluginAction(plugin, QStringLiteral("Pretty print"))->trigger();
			QVERIFY2(text().contains(QStringLiteral("\n\t<b x=\"1\">t</b>")), qPrintable(QString::fromLatin1(engine) + QStringLiteral(": ") + text()));
			pluginAction(plugin, QStringLiteral("Linearize"))->trigger();
			QVERIFY2(!text().contains(QLatin1Char('\n')), qPrintable(text()));
		}
		setOption("formatingEngine", "QuickXml");
		// the current path
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("<a><b id=\"k\">t</b></a>"));
		sci(SCI_GOTOPOS, 15);
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(plugin, QStringLiteral("Current XML Path"))->trigger();
		QTRY_VERIFY(message.startsWith(QStringLiteral("/a/b")));
		QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("/a/b"));

		// escape, unescape, comment, uncomment in the selection
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("x <b>&'</b> y"));
		sci(SCI_SETSEL, 2, 11);
		pluginAction(plugin, QStringLiteral("Escape characters in selection (<> → &&lt;&&gt;)"))->trigger();
		QCOMPARE(text(), QStringLiteral("x &lt;b&gt;&amp;&apos;&lt;/b&gt; y"));
		pluginAction(plugin, QStringLiteral("Unescape characters in selection (&&lt;&&gt; → <>)"))->trigger();
		QCOMPARE(text(), QStringLiteral("x <b>&'</b> y"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("<a/><!-- c --><b/>"));
		selectAll();
		pluginAction(plugin, QStringLiteral("Comment selection"))->trigger();
		QCOMPARE(text(), QStringLiteral("<!--<a/><!{1}** c **{1}><b/>-->"));
		selectAll();
		pluginAction(plugin, QStringLiteral("Uncomment selection"))->trigger();
		QCOMPARE(text(), QStringLiteral("<a/><!-- c --><b/>"));

		// tag auto-close in an XML document (off for the other tests: initTestCase)
		QAction* closeTag = pluginAction(plugin, QStringLiteral("Tag auto-close"));
		QVERIFY(!closeTag->isChecked());
		closeTag->trigger();
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(view()->hasFocus());
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("<?xml version=\"1.0\"?>\n"));
		sci(SCI_DOCUMENTEND);
		QTest::keyClicks(view(), QStringLiteral("<item a=\"1\">"));
		QCOMPARE(text(), QStringLiteral("<?xml version=\"1.0\"?>\n<item a=\"1\"></item>"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 34);
		closeTag->trigger();
		QVERIFY(!closeTag->isChecked());
		sci(SCI_SETSAVEPOINT);

		// validation: a schema the document names, relative to it
		writeFile(QStringLiteral("note.xsd"), "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"note\">"
			"<xs:complexType><xs:sequence><xs:element name=\"to\" type=\"xs:string\"/></xs:sequence></xs:complexType></xs:element></xs:schema>");
		open(writeFile(QStringLiteral("note.xml"), "<note xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:noNamespaceSchemaLocation=\"note.xsd\">\n"
			"  <from>x</from>\n</note>\n"));
		pluginAction(plugin, QStringLiteral("Validate now"))->trigger();
		QCOMPARE(errorCount(), 1);
		QVERIFY2(annotation(1).contains(QStringLiteral("from")), qPrintable(annotation(1)));
		// valid once fixed
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("<note xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:noNamespaceSchemaLocation=\"note.xsd\">\n  <to>x</to>\n</note>\n"));
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(plugin, QStringLiteral("Validate now"))->trigger();
		QTRY_COMPARE(message, QStringLiteral("No error detected."));
		QCOMPARE(errorCount(), 0);
		// a schema given (the dialog's choice), for a document naming none
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("<note>\n  <cc/>\n</note>\n"));
		const std::wstring xsd = _tmp.filePath(QStringLiteral("note.xsd")).toStdWString();
		setSchema(xsd.c_str(), L"");
		pluginAction(plugin, QStringLiteral("Validate now"))->trigger();
		QCOMPARE(errorCount(), 1);
		QVERIFY2(annotation(1).contains(QStringLiteral("cc")), qPrintable(annotation(1)));
		setSchema(nullptr, nullptr);
		// a DTD
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("<?xml version=\"1.0\"?>\n<!DOCTYPE r [<!ELEMENT r (s)><!ELEMENT s EMPTY>]>\n<r><t/></r>\n"));
		pluginAction(plugin, QStringLiteral("Validate now"))->trigger();
		QVERIFY(errorCount() >= 1);
		QVERIFY2(annotation(2).contains(QStringLiteral("t")), qPrintable(annotation(2)));
		sci(SCI_ANNOTATIONCLEARALL);
		sci(SCI_SETSAVEPOINT);

		// XPath evaluation
		open(writeFile(QStringLiteral("xpath.xml"), "<r xmlns:n=\"urn:n\"><i k=\"1\">one</i><i k=\"2\">two</i><n:j>three</n:j></r>"));
		pluginAction(plugin, QStringLiteral("Evaluate XPath expression..."))->trigger();
		auto* dlg = _npp->findChild<QDialog*>(QStringLiteral("XMLToolsXPath"));
		QVERIFY(dlg);
		auto* expression = dlg->findChild<QLineEdit*>(QStringLiteral("expression"));
		auto* results = dlg->findChild<QTableWidget*>(QStringLiteral("results"));
		expression->setText(QStringLiteral("/r/i/@k"));
		dlg->findChild<QPushButton*>(QStringLiteral("evaluate"))->click();
		QCOMPARE(results->rowCount(), 2);
		QCOMPARE(results->item(1, 0)->text(), QStringLiteral("attribute"));
		QCOMPARE(results->item(1, 2)->text(), QStringLiteral("2"));
		expression->setText(QStringLiteral("//x:j"));
		dlg->findChild<QLineEdit*>(QStringLiteral("namespace"))->setText(QStringLiteral("xmlns:x='urn:n'"));
		dlg->findChild<QPushButton*>(QStringLiteral("evaluate"))->click();
		QCOMPARE(results->rowCount(), 1);
		QCOMPARE(results->item(0, 1)->text(), QStringLiteral("n:j"));
		QCOMPARE(results->item(0, 2)->text(), QStringLiteral("three"));
		expression->setText(QStringLiteral("count(//i)"));
		dlg->findChild<QPushButton*>(QStringLiteral("evaluate"))->click();
		QCOMPARE(results->item(0, 0)->text(), QStringLiteral("number"));
		QCOMPARE(results->item(0, 2)->text(), QStringLiteral("2"));
		dlg->close();

		// XSL transformation, a parameter given: the result in a new document
		const QString xsl = writeFile(QStringLiteral("t.xsl"), "<xsl:stylesheet version=\"1.0\" xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
			"<xsl:output method=\"text\"/><xsl:param name=\"sep\" select=\"','\"/>"
			"<xsl:template match=\"/\"><xsl:for-each select=\"//i\"><xsl:value-of select=\".\"/><xsl:value-of select=\"$sep\"/></xsl:for-each></xsl:template>"
			"</xsl:stylesheet>");
		QCOMPARE(transform(xsl.toUtf8().constData(), "sep=;"), 1);
		QCOMPARE(text(), QStringLiteral("one;two;"));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppGTags()
	{
		if (!loaded("NppGTags"))
			QSKIP("NppGTags not built");
		// GNU Global: the system's, or the folder NPLX_TEST_GLOBAL names
		QString bin = qEnvironmentVariable("NPLX_TEST_GLOBAL");
		if (bin.isEmpty() && !QStandardPaths::findExecutable(QStringLiteral("global")).isEmpty())
			bin = QFileInfo(QStandardPaths::findExecutable(QStringLiteral("global"))).absolutePath();
		if (bin.isEmpty() || !QFileInfo(bin + QStringLiteral("/gtags")).isExecutable())
			QSKIP("GNU Global not installed (set NPLX_TEST_GLOBAL to its bin folder)");
		const QString plugin = QStringLiteral("NppGTags");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppGTags/NppGTags.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto busy = reinterpret_cast<int (*)()>(dlsym(lib, "nplxGTagsBusy"));
		auto results = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxGTagsResults"));
		auto create = reinterpret_cast<void (*)(const char*)>(dlsym(lib, "nplxGTagsCreateDatabase"));
		auto reload = reinterpret_cast<void (*)()>(dlsym(lib, "nplxGTagsReloadSettings"));
		QVERIFY(busy && results && create && reload);
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile cfg(conf + QStringLiteral("/NppGTags.cfg"));
		QVERIFY(cfg.open(QIODevice::WriteOnly));
		cfg.write("BinariesPath = " + bin.toUtf8() + "\nAutoUpdate = yes\n");
		cfg.close();
		reload();

		// a project, its database created
		QDir(_tmp.path()).mkpath(QStringLiteral("proj/src"));
		const QString root = _tmp.filePath(QStringLiteral("proj"));
		writeFile(QStringLiteral("proj/src/a.c"), "int helper(int x)\n{\n\treturn x;\n}\n");
		const QString b = writeFile(QStringLiteral("proj/src/b.c"), "int helper(int x);\nint main(void)\n{\n\treturn helper(1);\n}\n");
		create(root.toUtf8().constData());
		QTRY_COMPARE_WITH_TIMEOUT(busy(), 0, 20000);
		QVERIFY(QFileInfo::exists(root + QStringLiteral("/GTAGS")));
		QVERIFY(QFileInfo::exists(root + QStringLiteral("/NppGTags.cfg")));

		// Find Definition of the word at the caret: the results, a line activated goes there
		open(b);
		sci(SCI_GOTOPOS, static_cast<uptr_t>(text().indexOf(QStringLiteral("helper(1)")) + 2));
		pluginAction(plugin, QStringLiteral("Find Definition"))->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(results() && results()->isVisible(), 10000);
		auto* tabs = results()->findChild<QTabWidget*>(QStringLiteral("tabs"));
		QTRY_COMPARE(tabs->count(), 1);
		auto* tree = tabs->currentWidget()->findChild<QTreeWidget*>(QStringLiteral("results"));
		QCOMPARE(tree->topLevelItemCount(), 1);
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("src/a.c"));
		QVERIFY2(tabs->currentWidget()->findChild<QLabel*>(QStringLiteral("header"))->text().startsWith(QStringLiteral("Find Definition \"helper\" (1 hit in 1 file)")),
			qPrintable(tabs->currentWidget()->findChild<QLabel*>(QStringLiteral("header"))->text()));
		QTreeWidgetItem* line = tree->topLevelItem(0)->child(0);
		QVERIFY(line->text(0).startsWith(QStringLiteral("line 1:")));
		emit tree->itemActivated(line, 0);
		QVERIFY(currentPath().endsWith(QStringLiteral("src/a.c")));
		QCOMPARE(selection(), QStringLiteral("helper"));
		// back where the search started, and forward again
		pluginAction(plugin, QStringLiteral("Go Back"))->trigger();
		QVERIFY(currentPath().endsWith(QStringLiteral("src/b.c")));
		pluginAction(plugin, QStringLiteral("Go Forward"))->trigger();
		QVERIFY(currentPath().endsWith(QStringLiteral("src/a.c")));

		// Find Reference: the call in b.c
		sci(SCI_GOTOPOS, 6);
		pluginAction(plugin, QStringLiteral("Find Reference"))->trigger();
		QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 10000);
		tree = tabs->currentWidget()->findChild<QTreeWidget*>(QStringLiteral("results"));
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("src/b.c"));
		QCOMPARE(tree->topLevelItem(0)->childCount(), 2); // the declaration and the call
		// Search in Source Files, through the search window (nothing selected, the caret on no word)
		sci(SCI_DOCUMENTEND);
		pluginAction(plugin, QStringLiteral("Search in Source Files"))->trigger();
		auto* search = _npp->findChild<QDialog*>(QStringLiteral("NppGTagsSearch"));
		QVERIFY(search);
		search->findChild<QComboBox*>(QStringLiteral("search"))->setEditText(QStringLiteral("return"));
		search->findChild<QPushButton*>(QStringLiteral("ok"))->click();
		QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 3, 10000);
		tree = tabs->currentWidget()->findChild<QTreeWidget*>(QStringLiteral("results"));
		QCOMPARE(tree->topLevelItemCount(), 2);

		// auto-completion from the database
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 4, reinterpret_cast<sptr_t>("\nhel"));
		pluginAction(plugin, QStringLiteral("AutoComplete"))->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(sci(SCI_AUTOCACTIVE), 10000);
		sci(SCI_AUTOCCOMPLETE);
		QVERIFY(text().endsWith(QStringLiteral("\nhelper")));

		// saved: the database updated (AutoUpdate), the new function found
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("int helper(int x)\n{\n\treturn x;\n}\nint added(void)\n{\n\treturn 0;\n}\n"));
		_npp->command(IDM_FILE_SAVE);
		QTRY_COMPARE_WITH_TIMEOUT(busy(), 0, 10000);
		open(b);
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("int x = added();\n"));
		sci(SCI_GOTOPOS, 10);
		pluginAction(plugin, QStringLiteral("Find Definition"))->trigger();
		QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 4, 10000);
		tree = tabs->currentWidget()->findChild<QTreeWidget*>(QStringLiteral("results"));
		QCOMPARE(tree->topLevelItem(0)->child(0)->text(0), QStringLiteral("line 5:\tint added(void)"));
		sci(SCI_SETSAVEPOINT);

		// Delete Database
		answerMessageBox(QMessageBox::Yes);
		QString message;
		QTimer::singleShot(300, this, [this, &message] { answerMessageBox(QMessageBox::Ok, &message); });
		pluginAction(plugin, QStringLiteral("Delete Database"))->trigger();
		QTRY_COMPARE(message, QStringLiteral("GTags database deleted"));
		QVERIFY(!QFileInfo::exists(root + QStringLiteral("/GTAGS")));
		while (tabs->count())
			emit tabs->tabCloseRequested(0);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void explorer()
	{
		if (!loaded("Explorer"))
			QSKIP("Explorer not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/Explorer/Explorer.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto panelOf = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxExplorerPanel"));
		auto favesOf = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxExplorerFaves"));
		auto setPath = reinterpret_cast<void (*)(const char*)>(dlsym(lib, "nplxExplorerSetPath"));
		auto reload = reinterpret_cast<void (*)()>(dlsym(lib, "nplxExplorerReload"));
		QVERIFY(panelOf && favesOf && setPath && reload);
		const QString plugin = QStringLiteral("Explorer");
		QDir(_tmp.path()).mkpath(QStringLiteral("ex/sub"));
		const QString root = _tmp.filePath(QStringLiteral("ex"));
		const QString a = writeFile(QStringLiteral("ex/a.txt"), "alpha\n");
		writeFile(QStringLiteral("ex/b.cpp"), "int b;\n");
		writeFile(QStringLiteral("ex/sub/c.txt"), "c\n");

		// the panel, shown from the menu
		pluginAction(plugin, QStringLiteral("&Explorer..."))->trigger();
		QWidget* panel = panelOf();
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		QVERIFY(pluginAction(plugin, QStringLiteral("&Explorer..."))->isChecked());
		setPath(root.toUtf8().constData());
		auto* list = panel->findChild<QTreeWidget*>(QStringLiteral("files"));
		auto names = [list] {
			QStringList n;
			for (int i = 0; i < list->topLevelItemCount(); ++i)
				n << list->topLevelItem(i)->text(0) + QLatin1Char('|') + list->topLevelItem(i)->text(1);
			return n;
		};
		QCOMPARE(names(), (QStringList{ QStringLiteral("..|"), QStringLiteral("[sub]|"), QStringLiteral("a|txt"), QStringLiteral("b|cpp") }));

		// the filter, an exclusion
		auto* filter = panel->findChild<QComboBox*>(QStringLiteral("filter"));
		filter->setEditText(QStringLiteral("*.txt"));
		emit filter->lineEdit()->returnPressed();
		QCOMPARE(names(), (QStringList{ QStringLiteral("..|"), QStringLiteral("[sub]|"), QStringLiteral("a|txt") }));
		filter->setEditText(QStringLiteral("*.*[^a*]"));
		emit filter->lineEdit()->returnPressed();
		QCOMPARE(names(), (QStringList{ QStringLiteral("..|"), QStringLiteral("[sub]|"), QStringLiteral("b|cpp") }));
		pluginAction(plugin, QStringLiteral("&Clear Filter"))->trigger();
		QCOMPARE(filter->currentText(), QStringLiteral("*.*"));
		QCOMPARE(list->topLevelItemCount(), 4);

		// a file activated is opened; a folder entered, then back
		emit list->itemActivated(list->topLevelItem(2), 0);
		QCOMPARE(currentPath(), a);
		emit list->itemActivated(list->topLevelItem(1), 0);
		QCOMPARE(names(), (QStringList{ QStringLiteral("..|"), QStringLiteral("c|txt") }));
		for (QAction* act : panel->findChild<QToolBar*>(QStringLiteral("toolbar"))->actions())
			if (act->text() == QStringLiteral("Previous Folder"))
				act->trigger();
		QCOMPARE(list->topLevelItemCount(), 4);
		// auto update: a new file appears
		writeFile(QStringLiteral("ex/d.txt"), "d\n");
		QTRY_COMPARE_WITH_TIMEOUT(list->topLevelItemCount(), 5, 5000);

		// Favorites: read from Favorites.dat (UTF-16), a link added, written back
		const QString dat = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/Favorites.dat");
		const QString content = QStringLiteral("[Folders]\nExpand=1\n\n#GROUP\n\tName=Work\n\tExpand=1\n\n#LINK\n\tName=Ex\n\tLink=%1\n\n#END\n\n"
											   "[Files]\nExpand=0\n\n[Web]\nExpand=0\n\n#LINK\n\tName=Home\n\tLink=https://example.org/\n\n[Sessions]\nExpand=0\n\n").arg(root + QStringLiteral("/sub"));
		{
			QFile f(dat);
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("\xFF\xFE", 2);
			f.write(reinterpret_cast<const char*>(content.utf16()), content.size() * 2);
		}
		pluginAction(plugin, QStringLiteral("&Favorites..."))->trigger();
		QWidget* faves = favesOf();
		QVERIFY(faves);
		reload();
		auto* tree = faves->findChild<QTreeWidget*>(QStringLiteral("favorites"));
		QCOMPARE(tree->topLevelItemCount(), 4);
		QTreeWidgetItem* work = tree->topLevelItem(0)->child(0);
		QCOMPARE(work->text(0), QStringLiteral("Work"));
		QVERIFY(work->isExpanded());
		QCOMPARE(work->child(0)->text(0), QStringLiteral("Ex"));
		QCOMPARE(tree->topLevelItem(2)->child(0)->toolTip(0), QStringLiteral("https://example.org/"));
		// a folder link opens the folder in Explorer
		emit tree->itemActivated(work->child(0), 0);
		QCOMPARE(names(), (QStringList{ QStringLiteral("..|"), QStringLiteral("c|txt") }));
		// Link Current File (a.txt): the dialog accepted with a name of its own
		QTimer::singleShot(200, this, [this] {
			auto* dlg = _npp->findChild<QDialog*>(QStringLiteral("ExplorerLinkDlg"));
			if (!dlg)
				return;
			dlg->findChild<QLineEdit*>(QStringLiteral("name"))->setText(QStringLiteral("Alpha"));
			dlg->accept();
		});
		for (QAction* act : faves->findChild<QToolBar*>(QStringLiteral("toolbar"))->actions())
			if (act->text() == QStringLiteral("Link Current File..."))
				act->trigger();
		QCOMPARE(tree->topLevelItem(1)->childCount(), 1);
		QCOMPARE(tree->topLevelItem(1)->child(0)->text(0), QStringLiteral("Alpha"));
		QFile saved(dat);
		QVERIFY(saved.open(QIODevice::ReadOnly));
		const QByteArray bytes = saved.readAll();
		QVERIFY(bytes.startsWith("\xFF\xFE"));
		const QString text = QString::fromUtf16(reinterpret_cast<const char16_t*>(bytes.constData() + 2), (bytes.size() - 2) / 2);
		QVERIFY2(text.contains(QStringLiteral("[Files]\nExpand=1\n\n#LINK\n\tName=Alpha\n\tLink=%1\n\n").arg(a)), qPrintable(text));
		QVERIFY(text.contains(QStringLiteral("#GROUP\n\tName=Work\n\tExpand=1\n\n#LINK\n\tName=Ex\n")));
		saved.close();
		QFile::remove(dat);
		reload();

		pluginAction(plugin, QStringLiteral("&Favorites..."))->trigger();
		pluginAction(plugin, QStringLiteral("&Explorer..."))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		QVERIFY(!faves->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void nppVim()
	{
		if (!loaded("NppVim"))
			QSKIP("NppVim not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppVim/NppVim.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto mode = reinterpret_cast<int (*)()>(dlsym(lib, "nplxVimMode"));
		QVERIFY(mode);
		QCOMPARE(mode(), -1); // off (config.ini)
		const QString plugin = QStringLiteral("NppVim");
		newDocument("one two three\nfour five\n");
		QWidget* editor = view();
		editor->setFocus();
		sci(SCI_GOTOPOS, 0);
		pluginAction(plugin, QStringLiteral("Toggle Vim Mode"))->trigger();
		QCOMPARE(mode(), 0); // Normal
		QVERIFY(pluginAction(plugin, QStringLiteral("Toggle Vim Mode"))->isChecked());
		QCOMPARE(int(sci(SCI_GETCARETSTYLE)), int(CARETSTYLE_BLOCK));

		// motions and operators: w, dw, x, u
		QTest::keyClicks(editor, QStringLiteral("w"));
		QCOMPARE(int(sci(SCI_GETCURRENTPOS)), 4);
		QTest::keyClicks(editor, QStringLiteral("dw"));
		QCOMPARE(text(), QStringLiteral("one three\nfour five\n"));
		QTest::keyClicks(editor, QStringLiteral("x"));
		QCOMPARE(text(), QStringLiteral("one hree\nfour five\n"));
		QTest::keyClicks(editor, QStringLiteral("u"));
		QCOMPARE(text(), QStringLiteral("one three\nfour five\n"));
		// insert mode, Escape back to Normal
		QTest::keyClicks(editor, QStringLiteral("i"));
		QCOMPARE(mode(), 1);
		QTest::keyClicks(editor, QStringLiteral("X"));
		QTest::keyClick(editor, Qt::Key_Escape);
		QCOMPARE(mode(), 0);
		QCOMPARE(text(), QStringLiteral("one Xthree\nfour five\n"));
		// yy p, then j and dd
		QTest::keyClicks(editor, QStringLiteral("ggyyp"));
		QCOMPARE(text(), QStringLiteral("one Xthree\none Xthree\nfour five\n"));
		QTest::keyClicks(editor, QStringLiteral("jdd"));
		QCOMPARE(text(), QStringLiteral("one Xthree\none Xthree\n"));
		// an Ex command: the whole buffer substituted
		QTest::keyClicks(editor, QStringLiteral(":%s/one/ONE/g"));
		QTest::keyClick(editor, Qt::Key_Return);
		QCOMPARE(text(), QStringLiteral("ONE Xthree\nONE Xthree\n"));
		QCOMPARE(mode(), 0);
		// visual line mode, then > indent
		QTest::keyClicks(editor, QStringLiteral("ggVj"));
		QCOMPARE(mode(), 2);
		QTest::keyClicks(editor, QStringLiteral(">"));
		QVERIFY2(text().startsWith(QStringLiteral("\tONE")) || text().startsWith(QStringLiteral("    ONE")), qPrintable(text()));
		// the Ctrl keys stay NotePadLX's shortcuts unless the settings take them (Ctrl+A: select all); Ctrl+Q is Vim's
		QTest::keyClick(editor, Qt::Key_Escape);
		QKeyEvent ctrlA(QEvent::ShortcutOverride, Qt::Key_A, Qt::ControlModifier);
		ctrlA.ignore();
		QApplication::sendEvent(editor, &ctrlA);
		QVERIFY(!ctrlA.isAccepted());
		QKeyEvent ctrlQ(QEvent::ShortcutOverride, Qt::Key_Q, Qt::ControlModifier);
		ctrlQ.ignore();
		QApplication::sendEvent(editor, &ctrlQ);
		QVERIFY(ctrlQ.isAccepted());

		pluginAction(plugin, QStringLiteral("Toggle Vim Mode"))->trigger();
		QCOMPARE(mode(), -1);
		QCOMPARE(int(sci(SCI_GETCARETSTYLE)), int(CARETSTYLE_LINE));
		QTest::keyClicks(editor, QStringLiteral("w"));
		QVERIFY(text().contains(QLatin1Char('w')));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void fwDataViz()
	{
		if (!loaded("FWDataViz"))
			QSKIP("FWDataViz not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/FWDataViz/FWDataViz.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto panelOf = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxFWVizPanel"));
		auto visualize = reinterpret_cast<void (*)(const char*)>(dlsym(lib, "nplxFWVizVisualize"));
		auto caretField = reinterpret_cast<int (*)()>(dlsym(lib, "nplxFWVizCaretField"));
		QVERIFY(panelOf && visualize && caretField);
		const QString plugin = QStringLiteral("Fixed-width Data Visualizer");
		// three weather stations: the file type found by its ADFT lines
		QByteArray data;
		for (int i = 0; i < 3; ++i)
			data += QStringLiteral("ACW0000%1 %2 %3 %4 %5 %6 %7 %8 %9\n")
						.arg(1000 + i).arg(QStringLiteral("17.1167"), 8).arg(QStringLiteral("-61.7833"), 9).arg(QStringLiteral("10.1"), 6)
						.arg(QStringLiteral("  ")).arg(QStringLiteral("ST JOHNS COOLIDGE FLD"), -30).arg(QStringLiteral("GSN")).arg(QStringLiteral("   "))
						.arg(QStringLiteral("78862")).toLatin1();
		QCOMPARE(data.indexOf('\n'), 85);
		open(writeFile(QStringLiteral("stations.txt"), data));
		pluginAction(plugin, QStringLiteral("Show FWData&Viz Panel"))->trigger();
		QWidget* panel = panelOf();
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* fileType = panel->findChild<QComboBox*>(QStringLiteral("fileType"));
		QCOMPARE(fileType->currentText(), QStringLiteral("⌂ Weather Stations List"));
		QCOMPARE(panel->findChild<QComboBox*>(QStringLiteral("theme"))->currentText(), QStringLiteral("Spectrum"));
		// a style per field: the ID, the space, the latitude
		auto styleAt = [this](int pos) { return static_cast<int>(sci(SCI_GETSTYLEAT, static_cast<WPARAM>(pos))); };
		QVERIFY(styleAt(0) > STYLE_LASTPREDEFINED);
		QCOMPARE(styleAt(5), styleAt(0));
		QVERIFY(styleAt(12) != styleAt(0));
		QVERIFY(styleAt(12) > STYLE_LASTPREDEFINED);

		// the caret in the latitude: its field on the panel
		sci(SCI_GOTOPOS, 14);
		QTRY_COMPARE(caretField(), 2);
		auto* info = panel->findChild<QLabel*>(QStringLiteral("fieldInfo"));
		QTRY_VERIFY(info->text().contains(QStringLiteral("Field Label: LATITUDE")));
		QVERIFY(info->text().contains(QStringLiteral("Field Start: 13")));
		QVERIFY(info->text().contains(QStringLiteral("Field Width: 8")));
		QVERIFY(info->text().contains(QStringLiteral("Field Column: 3")));
		// hop to the right edge, to the left edge
		pluginAction(plugin, QStringLiteral("Hop to &Right edge of the Field"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS), 19);
		pluginAction(plugin, QStringLiteral("Hop to &Left edge of the Field"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS), 12);
		// field copy, the padding kept; field paste, padded to the width
		pluginAction(plugin, QStringLiteral("Field &Copy"))->trigger();
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral(" 17.1167"));
		QApplication::clipboard()->setText(QStringLiteral("1.5"));
		pluginAction(plugin, QStringLiteral("Field &Paste"))->trigger();
		QCOMPARE(text().mid(12, 8), QStringLiteral("1.5     "));
		QCOMPARE(text().indexOf(QLatin1Char('\n')), 85);

		// clear: the default style back
		panel->findChild<QPushButton*>(QStringLiteral("clear"))->click();
		QCOMPARE(fileType->currentIndex(), 0);
		QVERIFY(styleAt(12) <= STYLE_LASTPREDEFINED);

		// a sample with fold structures: folded at once
		const QString sample = QStringLiteral(NPLX_PORTS_DIR "/FWDataViz/samples/Ouroboros.txt");
		QVERIFY(QFileInfo::exists(sample));
		open(sample);
		visualize("FT012_OUROBOROS_FOLD_LEVELS");
		QCOMPARE(fileType->currentText(), QStringLiteral("§ Ouroboros Fold Levels"));
		QVERIFY(sci(SCI_GETFOLDLEVEL, 0) & SC_FOLDLEVELHEADERFLAG);
		QVERIFY(panel->findChild<QPushButton*>(QStringLiteral("foldRemove"))->isEnabled());
		panel->findChild<QPushButton*>(QStringLiteral("foldRemove"))->click();
		QCOMPARE(sci(SCI_GETFOLDLEVEL, 0), SC_FOLDLEVELBASE);

		pluginAction(plugin, QStringLiteral("Show FWData&Viz Panel"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void nestedDSV()
	{
		if (!loaded("NestedDSV"))
			QSKIP("NestedDSV not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NestedDSV/NestedDSV.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto panelOf = reinterpret_cast<QWidget* (*)()>(dlsym(lib, "nplxNestedDSVPanel"));
		auto caretField = reinterpret_cast<int (*)()>(dlsym(lib, "nplxNestedDSVCaretField"));
		QVERIFY(panelOf && caretField);
		const QString plugin = QStringLiteral("NestedDSV Data Visualizer");
		// the sample: found by its header line, folded by missions
		const QString sample = QStringLiteral(NPLX_PORTS_DIR "/NestedDSV/samples/ApolloMissions-pipe.dsv");
		QFile::copy(sample, _tmp.filePath(QStringLiteral("apollo.dsv")));
		open(_tmp.filePath(QStringLiteral("apollo.dsv")));
		pluginAction(plugin, QStringLiteral("Show Nested DSV &Viewer Panel"))->trigger();
		QWidget* panel = panelOf();
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* fileType = panel->findChild<QComboBox*>(QStringLiteral("fileType"));
		QCOMPARE(fileType->currentText(), QStringLiteral("Apollo Missions - Crewed (Pipe)"));
		auto styleAt = [this](intptr_t pos) { return static_cast<int>(sci(SCI_GETSTYLEAT, static_cast<WPARAM>(pos))); };
		QVERIFY(styleAt(0) > STYLE_LASTPREDEFINED);
		QVERIFY(styleAt(2) > STYLE_LASTPREDEFINED);
		QVERIFY(styleAt(2) != styleAt(0));
		QVERIFY(styleAt(1) != styleAt(0)); // the delimiter
		QVERIFY(sci(SCI_GETFOLDLEVEL, 0) & SC_FOLDLEVELHEADERFLAG);
		QVERIFY(sci(SCI_GETFOLDLEVEL, 1) & SC_FOLDLEVELHEADERFLAG);
		QCOMPARE(sci(SCI_GETFOLDLEVEL, 2) & SC_FOLDLEVELNUMBERMASK, SC_FOLDLEVELBASE + 2);

		// the caret in the crew member's name
		const intptr_t line2 = sci(SCI_POSITIONFROMLINE, 2);
		sci(SCI_GOTOPOS, static_cast<WPARAM>(line2 + 15));
		QTRY_COMPARE(caretField(), 2);
		auto* info = panel->findChild<QLabel*>(QStringLiteral("fieldInfo"));
		QTRY_VERIFY(info->text().contains(QStringLiteral("Field Label: Full Name")));
		QVERIFY(info->text().contains(QStringLiteral("Record Type: Crew Record")));
		QVERIFY(info->text().contains(QStringLiteral("Record Field#: 3/8")));
		QVERIFY(info->text().contains(QStringLiteral("Field Start: 13")));
		QVERIFY(info->text().contains(QStringLiteral("Field Width: 14")));
		// hops, copy, paste
		pluginAction(plugin, QStringLiteral("Hop to &Right edge of the Field"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS), line2 + 25);
		pluginAction(plugin, QStringLiteral("Hop to &Left edge of the Field"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS), line2 + 12);
		pluginAction(plugin, QStringLiteral("Field &Copy"))->trigger();
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("Neil Armstrong"));
		QApplication::clipboard()->setText(QStringLiteral("N. Armstrong"));
		pluginAction(plugin, QStringLiteral("Field &Paste"))->trigger();
		QVERIFY(text().contains(QStringLiteral("C|Apollo 11|N. Armstrong|Commander|")));

		pluginAction(plugin, QStringLiteral("Show Nested DSV &Viewer Panel"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void bracketsCheck()
	{
		if (!loaded("BracketsCheck"))
			QSKIP("BracketsCheck not built");
		const QString plugin = QStringLiteral("BracketsCheck");
		newDocument("f(a[1], {b});\n  x = (y;\n");
		auto setText = [this](const char* s) { sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(s)); };
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(plugin, QStringLiteral("Check Brackets: All text"))->trigger();
		QTRY_COMPARE(message, QStringLiteral("Brackets unbalanced at row 2 and character 7"));
		QCOMPARE(selection(), QStringLiteral("("));
		// a closing bracket of another kind: reported where the bracket opens
		setText("a[b)c]");
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(plugin, QStringLiteral("Check Brackets: All text"))->trigger();
		QTRY_COMPARE(message, QStringLiteral("Brackets unbalanced at row 1 and character 2"));
		// round brackets left out: balanced
		pluginAction(plugin, QStringLiteral("Check round brackets"))->trigger();
		QVERIFY(!pluginAction(plugin, QStringLiteral("Check round brackets"))->isChecked());
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(plugin, QStringLiteral("Check Brackets: All text"))->trigger();
		QTRY_COMPARE(message, QStringLiteral("All brackets in your file are balanced"));
		pluginAction(plugin, QStringLiteral("Check round brackets"))->trigger();
		// the selection: rows and columns of the document
		setText("ok\n  {x}} y\n");
		sci(SCI_SETSEL, 5, 9);
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(plugin, QStringLiteral("Check Brackets: Selected text"))->trigger();
		QTRY_COMPARE(message, QStringLiteral("Brackets unbalanced at row 2 and character 6"));
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void randomStringGenerator()
	{
		if (!loaded("RandomStringGenerator"))
			QSKIP("RandomStringGenerator not built");
		const QString plugin = QStringLiteral("nppRandomStringGenerator");
		auto withDialog = [this](const char* name, std::function<void(QWidget*)> fn) {
			QTimer::singleShot(0, this, [name, fn] {
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->objectName() == QLatin1String(name) && w->isVisible())
						fn(w);
			});
		};
		// 5 strings of 12 lower case letters and digits, without look-alikes, to a new document
		withDialog("RandomStringGenerator", [](QWidget* w) {
			w->findChild<QTabWidget*>(QStringLiteral("tabs"))->setCurrentIndex(0);
			w->findChild<QSpinBox*>(QStringLiteral("length"))->setValue(12);
			w->findChild<QSpinBox*>(QStringLiteral("quantity"))->setValue(5);
			w->findChild<QCheckBox*>(QStringLiteral("doRandom"))->setChecked(false);
			w->findChild<QCheckBox*>(QStringLiteral("upper"))->setChecked(false);
			w->findChild<QCheckBox*>(QStringLiteral("symbols"))->setChecked(false);
			w->findChild<QCheckBox*>(QStringLiteral("similar"))->setChecked(true);
			w->findChild<QLineEdit*>(QStringLiteral("prefix"))->setText(QStringLiteral("p_"));
			w->findChild<QLineEdit*>(QStringLiteral("suffix"))->clear();
			w->findChild<QRadioButton*>(QStringLiteral("toNew"))->setChecked(true);
			w->findChild<QCheckBox*>(QStringLiteral("closeNoMessage"))->setChecked(true);
			w->findChild<QPushButton*>(QStringLiteral("generate"))->click();
		});
		pluginAction(plugin, QStringLiteral("Config && Generate"))->trigger();
		QStringList lines = text().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
		QCOMPARE(lines.size(), 5);
		static const QRegularExpression re(QStringLiteral("^p_[a-km-np-z2-9]{12}$"));
		for (const QString& l : lines)
			QVERIFY2(re.match(l).hasMatch() && !l.contains(QLatin1Char('i')) && !l.contains(QLatin1Char('j')), qPrintable(l));
		QCOMPARE(lines[0].at(2).isLetter(), true); // begins with a letter

		// GUIDs in place of a placeholder, each its own
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("a={{REPLACE}}\nb={{REPLACE}}\n"));
		withDialog("RandomStringGenerator", [](QWidget* w) {
			w->findChild<QTabWidget*>(QStringLiteral("tabs"))->setCurrentIndex(1);
			w->findChild<QComboBox*>(QStringLiteral("guidFormat"))->setCurrentText(QStringLiteral("B"));
			w->findChild<QRadioButton*>(QStringLiteral("toReplace"))->setChecked(true);
			w->findChild<QPushButton*>(QStringLiteral("generate"))->click();
		});
		pluginAction(plugin, QStringLiteral("Config && Generate"))->trigger();
		static const QRegularExpression guidB(QStringLiteral("^a=(\\{[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\})\nb=(\\{[^}]+\\})\n$"));
		const auto m = guidB.match(text());
		QVERIFY2(m.hasMatch(), qPrintable(text()));
		QVERIFY(m.captured(1) != m.captured(2));

		// a string appended to each line: the settings kept (the GUID tab)
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("x\ny"));
		withDialog("RandomStringGenerator", [](QWidget* w) {
			QCOMPARE(w->findChild<QTabWidget*>(QStringLiteral("tabs"))->currentIndex(), 1);
			w->findChild<QComboBox*>(QStringLiteral("guidFormat"))->setCurrentText(QStringLiteral("N"));
			w->findChild<QRadioButton*>(QStringLiteral("toLines"))->setChecked(true);
			QCOMPARE(w->findChild<QSpinBox*>(QStringLiteral("guidQuantity"))->value(), 2);
			w->findChild<QLineEdit*>(QStringLiteral("separator"))->setText(QStringLiteral(";"));
			w->findChild<QPushButton*>(QStringLiteral("generate"))->click();
		});
		pluginAction(plugin, QStringLiteral("Config && Generate"))->trigger();
		QVERIFY2(QRegularExpression(QStringLiteral("^x;[0-9a-f]{32}\ny;[0-9a-f]{32}$")).match(text()).hasMatch(), qPrintable(text()));

		// a GUID at the cursor
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("id: "));
		sci(SCI_DOCUMENTEND);
		withDialog("InsertGuid", [](QWidget* w) {
			w->findChild<QRadioButton*>(QStringLiteral("radioUE"))->setChecked(true);
			w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
		});
		pluginAction(plugin, QStringLiteral("Insert GUID at cursor"))->trigger();
		QVERIFY2(QRegularExpression(QStringLiteral("^id: \\(ID=[0-9a-f]{32}\\)$")).match(text()).hasMatch(), qPrintable(text()));
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void autoEolFormatAndCodepage()
	{
		if (!loaded("AutoEolFormat") || !loaded("AutoCodepage"))
			QSKIP("AutoEolFormat or AutoCodepage not built");
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		auto reloadOf = [](const char* so, const char* fn) {
			void* lib = dlopen(so, RTLD_NOW | RTLD_NOLOAD);
			return lib ? reinterpret_cast<void (*)()>(dlsym(lib, fn)) : nullptr;
		};
		auto eolReload = reloadOf(NPLX_PORTS_DIR "/AutoEolFormat/AutoEolFormat.so", "nplxAutoEolFormatReload");
		auto cpReload = reloadOf(NPLX_PORTS_DIR "/AutoCodepage/AutoCodepage.so", "nplxAutoCodepageReload");
		QVERIFY(eolReload && cpReload);
		auto writeIni = [&conf](const char* name, const QByteArray& text) {
			QFile f(conf + QLatin1Char('/') + QLatin1String(name));
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write(text);
		};
		writeIni("AutoEolFormat.ini", "[Header]\nVersion=1.0\n\n[Groups]\nScripts=active\n\n[Scripts]\nEolFormat="
			+ QByteArray::number(IDM_FORMAT_TOUNIX) + "\nExt1=.sh\nExt2=.BAT\n");
		writeIni("AutoCodepage.ini", "[Header]\nVersion=1.0\n\n[Groups]\nDos=active\n\n[Dos]\nCodepage="
			+ QByteArray::number(IDM_FORMAT_DOS_850) + "\nLanguage=-1\nExt1=.cmd\n");
		eolReload();
		cpReload();
		// a .bat file: converted to LF
		open(writeFile(QStringLiteral("run.bat"), "echo a\r\necho b\r\n"));
		QTRY_COMPARE(sci(SCI_GETEOLMODE), SC_EOL_LF);
		QCOMPARE(text(), QStringLiteral("echo a\necho b\n"));
		// a .txt file: left alone
		open(writeFile(QStringLiteral("keep.txt"), "a\r\nb\r\n"));
		QCOMPARE(sci(SCI_GETEOLMODE), SC_EOL_CRLF);
		// a .cmd file: OEM 850
		open(writeFile(QStringLiteral("dos.cmd"), "echo \x81" "ber\r\n"));
		QTRY_COMPARE(view()->getCurrentBuffer()->getEncoding(), 850);
		QCOMPARE(text(), QStringLiteral("echo über\r\n"));

		// the settings dialog: a class added, saved in upstream's format
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("AutoEolFormatSettings") && w->isVisible())
				{
					QCOMPARE(w->findChild<QListWidget*>(QStringLiteral("classes"))->count(), 1);
					w->findChild<QLineEdit*>(QStringLiteral("name"))->setText(QStringLiteral("Windows"));
					w->findChild<QPushButton*>(QStringLiteral("add"))->click();
					w->findChild<QComboBox*>(QStringLiteral("value"))->setCurrentIndex(0);
					w->findChild<QLineEdit*>(QStringLiteral("newExtension"))->setText(QStringLiteral("ps1"));
					w->findChild<QPushButton*>(QStringLiteral("addExtension"))->click();
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		pluginAction(QStringLiteral("AutoEolFormat"), QStringLiteral("Settings"))->trigger();
		QFile ini(conf + QStringLiteral("/AutoEolFormat.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QByteArray saved = ini.readAll();
		QVERIFY2(saved.contains("[Groups]\nScripts=active\nWindows=active\n"), saved.constData());
		QVERIFY2(saved.contains("[Windows]\nEolFormat=" + QByteArray::number(IDM_FORMAT_TODOS) + "\nExt1=.ps1\n"), saved.constData());
		open(writeFile(QStringLiteral("x.ps1"), "a\nb\n"));
		QTRY_COMPARE(sci(SCI_GETEOLMODE), SC_EOL_CRLF);
		QFile::remove(conf + QStringLiteral("/AutoEolFormat.ini"));
		QFile::remove(conf + QStringLiteral("/AutoCodepage.ini"));
		eolReload();
		cpReload();
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void customLineNumbers()
	{
		if (!loaded("CustomLineNumbers"))
			QSKIP("CustomLineNumbers not built");
		const QString plugin = QStringLiteral("CustomLineNumbers");
		newDocument("a\nb\nc\nd\ne\nf\ng\nh\ni\nj\nk\nl\n");
		auto marginText = [this](int line) {
			char buf[64] = {};
			sci(SCI_MARGINGETTEXT, static_cast<WPARAM>(line), reinterpret_cast<LPARAM>(buf));
			return QString::fromLatin1(buf);
		};
		QCOMPARE(sci(SCI_GETMARGINTYPEN, 0), SC_MARGIN_NUMBER);
		QVERIFY(!pluginAction(plugin, QStringLiteral("Active"))->isChecked());
		// on: hex from 0, as upstream's defaults
		pluginAction(plugin, QStringLiteral("Active"))->trigger();
		QVERIFY(pluginAction(plugin, QStringLiteral("Active"))->isChecked());
		QCOMPARE(sci(SCI_GETMARGINTYPEN, 0), SC_MARGIN_RTEXT);
		QCOMPARE(marginText(0), QStringLiteral("00"));
		QCOMPARE(marginText(11), QStringLiteral("0b"));
		// relative, from the current line
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("CustomLineNumbersSettings") && w->isVisible())
				{
					w->findChild<QCheckBox*>(QStringLiteral("relativeNumbers"))->setChecked(true);
					w->findChild<QSpinBox*>(QStringLiteral("lineOffset"))->setValue(1);
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		pluginAction(plugin, QStringLiteral("Settings"))->trigger();
		sci(SCI_GOTOLINE, 4);
		QTRY_COMPARE(marginText(0), QStringLiteral("4"));
		QCOMPARE(marginText(4), QStringLiteral("5"));
		QCOMPARE(sci(SCI_MARGINGETSTYLE, 4), STYLE_MAX);
		QCOMPARE(marginText(6), QStringLiteral("2"));
		// off: the plain numbers back, the setting saved
		pluginAction(plugin, QStringLiteral("Active"))->trigger();
		QCOMPARE(sci(SCI_GETMARGINTYPEN, 0), SC_MARGIN_NUMBER);
		QFile ini(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/CustomLineNumbers.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QByteArray saved = ini.readAll();
		QVERIFY(saved.contains("enabled=0") && saved.contains("relativeNumbers=1") && saved.contains("lineOffset=1"));
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void extSettings()
	{
		if (!loaded("ExtSettings"))
			QSKIP("ExtSettings not built");
		const QString plugin = QStringLiteral("ExtSettings");
		newDocument("one\ntwo\n");
		auto setUp = [this](int spacing, bool beyond, int wrapMode, int indicStyle) {
			QTimer::singleShot(0, this, [=] {
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->objectName() == QLatin1String("ExtSettings") && w->isVisible())
					{
						w->findChild<QSpinBox*>(QStringLiteral("UpperLineSpacing"))->setValue(spacing);
						w->findChild<QCheckBox*>(QStringLiteral("CursorBeyondLineEndings"))->setChecked(beyond);
						auto* wrap = w->findChild<QComboBox*>(QStringLiteral("LineWrappingMode"));
						wrap->setCurrentIndex(wrap->findData(wrapMode));
						w->findChild<QComboBox*>(QStringLiteral("MatchHighlightingStyle"))->setCurrentIndex(indicStyle);
						w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
					}
			});
		};
		const int indic = static_cast<int>(sci(SCI_INDICGETSTYLE, 29));
		QCOMPARE(sci(SCI_GETWRAPMODE), SC_WRAP_NONE);
		setUp(3, true, SC_WRAP_CHAR, INDIC_BOX);
		pluginAction(plugin, QStringLiteral("Settings..."))->trigger();
		QCOMPARE(sci(SCI_GETEXTRAASCENT), 3);
		QVERIFY(sci(SCI_GETVIRTUALSPACEOPTIONS) & SCVS_USERACCESSIBLE);
		QCOMPARE(sci(SCI_GETWRAPMODE), SC_WRAP_CHAR);
		QCOMPARE(sci(SCI_INDICGETSTYLE, 29), INDIC_BOX);
		// the View menu's Word wrap in step
		QAction* wrapAction = nullptr;
		for (QAction* a : _npp->findChildren<QAction*>())
			if (a->data().toInt() == IDM_VIEW_WRAP || a->property("cmdId").toInt() == IDM_VIEW_WRAP)
				wrapAction = a;
		if (wrapAction && wrapAction->isCheckable())
			QVERIFY(wrapAction->isChecked());
		QFile ini(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/ExtSettings.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QByteArray saved = ini.readAll();
		QVERIFY2(saved.contains("UpperLineSpacing=3") && saved.contains("LineWrappingMode=2") && saved.contains("CursorBeyondLineEndings=1"), saved.constData());
		ini.close();
		// back as before, the file removed
		setUp(0, false, SC_WRAP_NONE, indic);
		pluginAction(plugin, QStringLiteral("Settings..."))->trigger();
		QCOMPARE(sci(SCI_GETWRAPMODE), SC_WRAP_NONE);
		QCOMPARE(sci(SCI_GETEXTRAASCENT), 0);
		QVERIFY(!(sci(SCI_GETVIRTUALSPACEOPTIONS) & SCVS_USERACCESSIBLE));
		if (wrapAction && wrapAction->isCheckable())
			QVERIFY(!wrapAction->isChecked());
		QFile::remove(ini.fileName());
		void* lib = dlopen(NPLX_PORTS_DIR "/ExtSettings/ExtSettings.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		reinterpret_cast<void (*)()>(dlsym(lib, "nplxExtSettingsApply"))();
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void nppQrCode()
	{
		if (!loaded("NppQrCode"))
			QSKIP("NppQrCode not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppQrCode/NppQrCode.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto matrixOf = reinterpret_cast<const char* (*)(const char*, int, int)>(dlsym(lib, "nplxQrMatrix"));
		QVERIFY(matrixOf);
		const QStringList rows = QString::fromLatin1(matrixOf("HELLO WORLD", 2, 1)).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
		if (rows.isEmpty())
			QSKIP("libqrencode not installed");
		// version 1: 21 modules, the finder patterns in three corners
		QCOMPARE(rows.size(), 21);
		QCOMPARE(rows[0].left(7), QStringLiteral("#######"));
		QCOMPARE(rows[0].right(7), QStringLiteral("#######"));
		QCOMPARE(rows[1].left(7), QStringLiteral("#     #"));
		QCOMPARE(rows[2].left(7), QStringLiteral("# ### #"));
		QCOMPARE(rows[20].left(7), QStringLiteral("#######"));
		QCOMPARE(rows[20].right(7).trimmed().size() < 7 || rows[20].right(7) != QStringLiteral("#######"), true);
		// alphanumeric: lower case refused
		QCOMPARE(QString::fromLatin1(matrixOf("hello", 2, 1)), QString());
		// a longer text: a larger version
		QVERIFY(QString::fromLatin1(matrixOf("https://example.org/a/rather/long/path?with=query&and=more", 0, 3)).split(QLatin1Char('\n'), Qt::SkipEmptyParts).size() > 21);

		// the dialog: the selection saved as PNG and SVG
		newDocument("Hello QR  \n");
		sci(SCI_SELECTALL);
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("NppQrCode") && w->isVisible())
				{
					QVERIFY(w->findChild<QLabel*>(QStringLiteral("metrics"))->text().startsWith(QStringLiteral("Version 1:")));
					w->findChild<QSpinBox*>(QStringLiteral("scale"))->setValue(4);
					w->findChild<QSpinBox*>(QStringLiteral("quietZone"))->setValue(2);
					QVERIFY(w->findChild<QPlainTextEdit*>(QStringLiteral("encodedData"))->toPlainText().startsWith(QStringLiteral("48 65 6c 6c 6f")));
					w->findChild<QPushButton*>(QStringLiteral("copy"))->click();
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Close)->click();
				}
		});
		pluginAction(QStringLiteral("NppQrCode"), QStringLiteral("&Encode selection to QR code"))->trigger();
		// copied: (21 + 2 * 2) * 4 pixels
		const QImage copied = QApplication::clipboard()->image();
		QCOMPARE(copied.width(), 100);
		QCOMPARE(copied.pixelColor(0, 0), QColor(Qt::white));
		QCOMPARE(copied.pixelColor(8, 8), QColor(Qt::black));
		// the settings kept
		QFile ini(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppQrCode.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QByteArray saved = ini.readAll();
		QVERIFY2(saved.contains("ScaleToSave=4") && saved.contains("QuietZone=2"), saved.constData());
		// nothing selected: a message
		sci(SCI_SETEMPTYSELECTION, 0);
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(QStringLiteral("NppQrCode"), QStringLiteral("&Encode selection to QR code"))->trigger();
		QTRY_COMPARE(message, QStringLiteral("Please, select text before using"));
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void previewHTML()
	{
		if (!loaded("PreviewHTML"))
			QSKIP("PreviewHTML not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/PreviewHTML/PreviewHTML.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto previewText = reinterpret_cast<const char* (*)()>(dlsym(lib, "nplxPreviewHTMLText"));
		QVERIFY(previewText);
		const QString cfg = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/PreviewHTML");
		QDir(cfg).removeRecursively();
		open(writeFile(QStringLiteral("page.html"), "<html><body><h1>Title here</h1><p>Some <b>bold</b> text</p></body></html>"));
		pluginAction(QStringLiteral("Preview HTML"), QStringLiteral("&Preview HTML"))->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("PreviewHTMLPanel"));
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		QString shown = QString::fromUtf8(previewText());
		QVERIFY2(shown.contains(QStringLiteral("Title here")) && shown.contains(QStringLiteral("Some bold text")) && !shown.contains(QLatin1Char('<')), qPrintable(shown));
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("status"))->text(), QStringLiteral("HTML"));
		// the settings made from the samples
		QVERIFY(QFileInfo::exists(cfg + QStringLiteral("/Filters.ini")));
		// edited: refreshed as the document changes (1 s)
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 14, reinterpret_cast<sptr_t>("<p>Added</p>\n\n"));
		QTRY_VERIFY_WITH_TIMEOUT(panel->findChild<QTextBrowser*>(QStringLiteral("browser"))->toPlainText().contains(QStringLiteral("Added")), 5000);
		// Markdown
		open(writeFile(QStringLiteral("notes.md"), "# Heading\n\n* one\n* two\n"));
		shown = QString::fromUtf8(previewText());
		QVERIFY2(shown.contains(QStringLiteral("Heading")) && !shown.contains(QLatin1Char('#')), qPrintable(shown));
		// filters: by extension on standard input, by file name on %1 with the output in %2
		QFile filters(cfg + QStringLiteral("/Filters.ini"));
		QVERIFY(filters.open(QIODevice::WriteOnly));
		filters.write("[-Off]\nExtension=.up\nCommand=false\n\n[Upper]\nExtension=.up, .upper\nCommand=tr a-z A-Z\n\n"
					  "[Copy]\nFilename=*.cp.txt\nCommand=cp \"%1\" \"%2\"\n");
		filters.close();
		open(writeFile(QStringLiteral("shout.up"), "<p>quiet words</p>"));
		shown = QString::fromUtf8(previewText());
		QVERIFY2(shown.contains(QStringLiteral("QUIET WORDS")), qPrintable(shown));
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("status"))->text(), QStringLiteral("Upper"));
		open(writeFile(QStringLiteral("doc.cp.txt"), "<i>copied through</i>"));
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 4, reinterpret_cast<sptr_t>(" new"));
		shown = QString::fromUtf8(previewText());
		QVERIFY2(shown.contains(QStringLiteral("copied through new")), qPrintable(shown));
		// no preview for other files
		open(writeFile(QStringLiteral("plain.txt"), "x"));
		QVERIFY(QString::fromUtf8(previewText()).startsWith(QStringLiteral("No preview")));
		pluginAction(QStringLiteral("Preview HTML"), QStringLiteral("&Preview HTML"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		QDir(cfg).removeRecursively();
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void fsInteractive()
	{
		if (!loaded("NppFSIPlugin"))
			QSKIP("NppFSIPlugin not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppFSIPlugin/NppFSIPlugin.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto delimited = reinterpret_cast<const char* (*)(const char*)>(dlsym(lib, "nplxFSIDelimited"));
		QCOMPARE(QString::fromUtf8(delimited("1 + 1")), QStringLiteral("1 + 1 ;;"));
		QCOMPARE(QString::fromUtf8(delimited("1 + 1;")), QStringLiteral("1 + 1;;"));
		QCOMPARE(QString::fromUtf8(delimited("1 + 1;;\n")), QStringLiteral("1 + 1;;"));
		// "FSI" played by cat: what is sent comes back
		const QString iniPath = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NPPFSIPlugin.ini");
		QFile ini(iniPath);
		QVERIFY(ini.open(QIODevice::WriteOnly));
		ini.write("[FSI]\nUSE_DOTNET_FSI=0\nBINARY=cat\n[FSI_EDITOR]\nECHO_NPP_TEXT=0\nTAB_LENGTH=2\n[LEXER_PROPERTIES]\nFOLD_OPEN_STATEMENTS=0\n");
		ini.close();
		open(writeFile(QStringLiteral("script.fsx"), "let x =\n\t42\nprintfn \"%d\" x\n"));
		const QString plugin = QStringLiteral("F# Interactive");
		pluginAction(plugin, QStringLiteral("Start FSI"))->trigger();
		auto* console = _npp->findChild<QWidget*>(QStringLiteral("FSIConsole"));
		QVERIFY(console);
		QTRY_VERIFY(console->isVisible());
		auto* output = console->findChild<QPlainTextEdit*>(QStringLiteral("output"));
		sci(SCI_SETSEL, 0, 12);
		pluginAction(plugin, QStringLiteral("Send text"))->trigger();
		QTRY_COMPARE(output->toPlainText(), QStringLiteral("let x =\n  42 ;;\n"));
		// the current line when nothing is selected
		sci(SCI_GOTOLINE, 2);
		pluginAction(plugin, QStringLiteral("Send text"))->trigger();
		QTRY_VERIFY(output->toPlainText().endsWith(QStringLiteral("printfn \"%d\" x ;;\n")));
		// the console's input line
		auto* input = console->findChild<QLineEdit*>(QStringLiteral("input"));
		input->setText(QStringLiteral("x * 2"));
		QTest::keyClick(input, Qt::Key_Return);
		QTRY_VERIFY(output->toPlainText().endsWith(QStringLiteral("x * 2 ;;\nx * 2 ;;\n")));
		pluginAction(plugin, QStringLiteral("Load current file in FSI"))->trigger();
		QTRY_VERIFY(output->toPlainText().contains(QStringLiteral("#load @\"") + currentPath() + QStringLiteral("\" ;;")));
		// F#: the folding options set
		if (sci(SCI_GETLEXER) == 132)
		{
			char value[8] = {};
			sci(SCI_GETPROPERTY, reinterpret_cast<uptr_t>("fold.fsharp.imports"), reinterpret_cast<sptr_t>(value));
			QCOMPARE(QByteArray(value), QByteArray("0"));
			sci(SCI_GETPROPERTY, reinterpret_cast<uptr_t>("fold.fsharp.comment.stream"), reinterpret_cast<sptr_t>(value));
			QCOMPARE(QByteArray(value), QByteArray("1"));
		}
		pluginAction(plugin, QStringLiteral("Start FSI"))->trigger();
		QTRY_VERIFY(!console->isVisible());
		QFile::remove(iniPath);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void nppESPHome()
	{
		if (!loaded("NppESPHome"))
			QSKIP("NppESPHome not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppESPHome/NppESPHome.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto parse = reinterpret_cast<const char* (*)(const char*)>(dlsym(lib, "nplxESPHomeParse"));
		auto add = reinterpret_cast<bool (*)(const char*)>(dlsym(lib, "nplxESPHomeAdd"));
		auto argsOf = reinterpret_cast<const char* (*)(int)>(dlsym(lib, "nplxESPHomeArgs"));
		auto runIn = reinterpret_cast<void (*)(const char*, const char*)>(dlsym(lib, "nplxESPHomeRunIn"));
		QVERIFY(parse && add && argsOf && runIn);
		const QString iniPath = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppESPHome.ini");
		QFile::remove(iniPath);
		QDir(_tmp.path()).mkpath(QStringLiteral("common"));
		writeFile(QStringLiteral("common/wifi.yaml"), "wifi:\n  ssid: !secret ssid\n");
		const QString base = writeFile(QStringLiteral("common/base.yaml"), "logger:\nsensor:\n  - platform: uptime\n    name: ${room} uptime\n");
		writeFile(QStringLiteral("my_comp.h"), "// c\n");
		const QString main = writeFile(QStringLiteral("living.yaml"),
			"substitutions:\n  devname: living-room\n  room: Living\n\n"
			"esphome:\n  name: ${devname}\n  friendly_name: \"$room Room\"\n  includes:\n    - my_comp.h\n\n"
			"esp32:\n  board: esp32dev\n\n"
			"packages:\n  base: !include common/base.yaml\n\n"
			"<<: !include common/wifi.yaml\n"
			"api:\n  key: !secret api_key\n");
		const QStringList info = QString::fromUtf8(parse(main.toUtf8().constData())).split(QLatin1Char('\n'));
		QCOMPARE(info.mid(0, 5), (QStringList{ QStringLiteral("valid"), QStringLiteral("living-room"), QStringLiteral("Living Room"), QStringLiteral("esp32"), QStringLiteral("esp32dev") }));
		QCOMPARE(info.mid(5), (QStringList{ base, _tmp.filePath(QStringLiteral("common/wifi.yaml")), _tmp.filePath(QStringLiteral("my_comp.h")) }));
		// not a project: no platform; a missing include
		QVERIFY(QString::fromUtf8(parse(writeFile(QStringLiteral("bad.yaml"), "esphome:\n  name: x\n").toUtf8().constData())).startsWith(QStringLiteral("invalid: No supported platform")));
		QVERIFY(QString::fromUtf8(parse(writeFile(QStringLiteral("bad2.yaml"), "esphome:\n  name: x\nesp8266:\n<<: !include nothere.yaml\n").toUtf8().constData())).startsWith(QStringLiteral("invalid: Missing file")));
		// added: current, its dependencies registered
		QVERIFY(add(main.toUtf8().constData()));
		QCOMPARE(QString::fromUtf8(argsOf(0)), QStringLiteral("run ") + main);
		// configured: the options in the command line
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("ESPHomeConfiguration") && w->isVisible())
				{
					QVERIFY(w->findChild<QLabel*>(QStringLiteral("header"))->text().contains(QStringLiteral("Living Room")));
					QCOMPARE(w->findChild<QListWidget*>(QStringLiteral("dependencies"))->count(), 3);
					w->findChild<QComboBox*>(QStringLiteral("logLevel"))->setCurrentIndex(4);
					w->findChild<QComboBox*>(QStringLiteral("target"))->setCurrentText(QStringLiteral("OTA"));
					w->findChild<QCheckBox*>(QStringLiteral("RunNoLogs"))->setChecked(true);
					w->findChild<QLineEdit*>(QStringLiteral("logsExtra"))->setText(QStringLiteral("--verbose"));
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		pluginAction(QStringLiteral("NppESPHome"), QStringLiteral("Configure Project..."))->trigger();
		QCOMPARE(QString::fromUtf8(argsOf(0)), QStringLiteral("-l DEBUG run --device OTA --no-logs ") + main);
		QCOMPARE(QString::fromUtf8(argsOf(4)), QStringLiteral("-l DEBUG logs --device OTA --verbose ") + main);
		QCOMPARE(QString::fromUtf8(argsOf(2)), QStringLiteral("-l DEBUG config ") + main);
		// the console: ANSI colours, the status
		runIn("printf", "\"\\033[32mINFO ok\\033[0m\\r\\nplain\\n\"");
		auto* console = _npp->findChild<QWidget*>(QStringLiteral("ESPHomeConsole"));
		QVERIFY(console);
		auto* status = console->findChild<QLabel*>(QStringLiteral("status"));
		QTRY_VERIFY(status->text().startsWith(QStringLiteral("Completed")));
		auto* output = console->findChild<QPlainTextEdit*>(QStringLiteral("output"));
		QVERIFY2(output->toPlainText().endsWith(QStringLiteral("INFO ok\nplain\n")), qPrintable(output->toPlainText()));
		QTextCursor c(output->document()->findBlockByNumber(1));
		c.movePosition(QTextCursor::Right);
		QCOMPARE(c.charFormat().foreground().color(), QColor(13, 188, 121));
		runIn("false", "");
		QTRY_VERIFY(status->text().startsWith(QStringLiteral("Exit code 1")));
		runIn("sleep", "30");
		QTRY_VERIFY(status->text().startsWith(QStringLiteral("Running")));
		console->findChild<QToolButton*>(QStringLiteral("stop"))->click();
		QTRY_VERIFY(status->text().startsWith(QStringLiteral("Stopped")));
		// the window: the project tree, a template inserted
		pluginAction(QStringLiteral("NppESPHome"), QStringLiteral("Hide/Show ESPHome plugin window"))->trigger();
		auto* window = _npp->findChild<QWidget*>(QStringLiteral("ESPHomeProjects"));
		QVERIFY(window);
		auto* projects = window->findChild<QTreeWidget*>(QStringLiteral("projectTree"));
		QCOMPARE(projects->topLevelItemCount(), 1);
		QCOMPARE(projects->topLevelItem(0)->text(0), QStringLiteral("Living Room"));
		QCOMPARE(projects->topLevelItem(0)->childCount(), 3);
		auto* templates = window->findChild<QTreeWidget*>(QStringLiteral("templateTree"));
		QVERIFY(templates->topLevelItemCount() > 10);
		window->findChild<QLineEdit*>(QStringLiteral("search"))->setText(QStringLiteral("1-Wire Bus via GPIO"));
		QCOMPARE(templates->topLevelItemCount(), 1);
		QTreeWidgetItem* item = templates->topLevelItem(0)->child(0);
		QCOMPARE(item->text(0), QStringLiteral("1-Wire Bus via GPIO"));
		newDocument("");
		emit templates->itemDoubleClicked(item, 0);
		QCOMPARE(text(), QByteArray("# Example configuration entry\none_wire:\n  - platform: gpio\n    pin: GPIOXX\n"));
		pluginAction(QStringLiteral("NppESPHome"), QStringLiteral("Hide/Show ESPHome plugin window"))->trigger();
		pluginAction(QStringLiteral("NppESPHome"), QStringLiteral("Hide/Show ESPHome console window"))->trigger();
		QTRY_VERIFY(!console->isVisible());
		QFile::remove(iniPath);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void dbgp()
	{
		if (!loaded("DBGp"))
			QSKIP("DBGp not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/DBGp/DBGp.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto listen = reinterpret_cast<int (*)()>(dlsym(lib, "nplxDBGpListen"));
		auto breakpointCount = reinterpret_cast<int (*)()>(dlsym(lib, "nplxDBGpBreakpointCount"));
		auto arrowMarker = reinterpret_cast<int (*)()>(dlsym(lib, "nplxDBGpMarkerArrow"));
		auto breakMarker = reinterpret_cast<int (*)()>(dlsym(lib, "nplxDBGpMarkerBreak"));
		const QString iniPath = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/dbgp.ini");
		QFile ini(iniPath);
		QVERIFY(ini.open(QIODevice::WriteOnly));
		ini.write("[Misc]\nlisten_port=0\n");
		ini.close();
		const QString script = writeFile(QStringLiteral("index.php"), "<?php\n$a = 5;\n$arr = [1, 2];\necho $a;\n");
		const QString uri = QUrl::fromLocalFile(script).toString(QUrl::FullyEncoded);
		open(script);
		sci(SCI_GOTOLINE, 2);
		pluginAction(QStringLiteral("DBGp"), QStringLiteral("Toggle &Breakpoint"))->trigger();
		QCOMPARE(breakpointCount(), 1);
		QVERIFY(sci(SCI_MARKERGET, 2) & (1 << breakMarker()));
		const int port = listen();
		QVERIFY(port > 0);
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("DBGpPanel"));
		QVERIFY(panel);
		auto* status = panel->findChild<QLabel*>(QStringLiteral("status"));
		QVERIFY(status->text().startsWith(QStringLiteral("Listening")));

		// the engine
		QTcpSocket engine;
		QStringList commands;
		QByteArray inbox;
		connect(&engine, &QTcpSocket::readyRead, this, [&] {
			inbox += engine.readAll();
			qsizetype nul;
			while ((nul = inbox.indexOf('\0')) >= 0)
			{
				commands << QString::fromUtf8(inbox.left(nul));
				inbox.remove(0, nul + 1);
			}
		});
		auto packet = [&](const QString& xml) {
			const QByteArray body = "<?xml version=\"1.0\" encoding=\"iso-8859-1\"?>\n" + xml.toUtf8();
			engine.write(QByteArray::number(body.size()) + '\0' + body + '\0');
			engine.flush();
		};
		// waits for a command, answers it; gives the command line
		auto answer = [&](const QString& name, const QString& inner, const QString& attrs = QString()) -> QString {
			if (!QTest::qWaitFor([&] { return !commands.isEmpty(); }, 5000))
				return QStringLiteral("(timeout waiting for %1)").arg(name);
			const QString line = commands.takeFirst();
			const QString id = QRegularExpression(QStringLiteral("-i (\\d+)")).match(line).captured(1);
			packet(QStringLiteral("<response xmlns=\"urn:debugger_protocol_v1\" xmlns:xdebug=\"https://xdebug.org/dbgp/xdebug\" command=\"%1\" transaction_id=\"%2\" %3>%4</response>")
					   .arg(name, id, attrs, inner));
			return line;
		};
		engine.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(port));
		QVERIFY(engine.waitForConnected(3000));
		packet(QStringLiteral("<init xmlns=\"urn:debugger_protocol_v1\" appid=\"1\" idekey=\"TEST\" language=\"PHP\" protocol_version=\"1.0\" fileuri=\"%1\"/>").arg(uri));
		QVERIFY(answer(QStringLiteral("feature_set"), QString()).startsWith(QStringLiteral("feature_set -i 1 -n max_depth -v 3")));
		QVERIFY(answer(QStringLiteral("feature_set"), QString()).contains(QStringLiteral("max_children")));
		QVERIFY(answer(QStringLiteral("feature_set"), QString()).contains(QStringLiteral("max_data")));
		QCOMPARE(answer(QStringLiteral("breakpoint_set"), QString(), QStringLiteral("id=\"7\"")), QStringLiteral("breakpoint_set -i 4 -t line -f %1 -n 3").arg(uri));
		QCOMPARE(answer(QStringLiteral("run"), QStringLiteral("<xdebug:message filename=\"%1\" lineno=\"3\"/>").arg(uri), QStringLiteral("status=\"break\" reason=\"ok\"")),
			QStringLiteral("run -i 5"));
		QCOMPARE(answer(QStringLiteral("stack_get"), QStringLiteral("<stack where=\"{main}\" level=\"0\" type=\"file\" filename=\"%1\" lineno=\"3\"/>").arg(uri)), QStringLiteral("stack_get -i 6"));
		QCOMPARE(answer(QStringLiteral("context_get"),
					 QStringLiteral("<property name=\"$a\" fullname=\"$a\" type=\"int\"><![CDATA[5]]></property>"
									"<property name=\"$arr\" fullname=\"$arr\" type=\"array\" children=\"1\" numchildren=\"2\"></property>"
									"<property name=\"$s\" fullname=\"$s\" type=\"string\" encoding=\"base64\"><![CDATA[aMOpbGxv]]></property>")),
			QStringLiteral("context_get -i 7 -d 0 -c 0"));
		QCOMPARE(answer(QStringLiteral("context_get"), QString()), QStringLiteral("context_get -i 8 -d 0 -c 1"));
		// stopped at line 3: the arrow, the stack, the variables
		QTRY_VERIFY(sci(SCI_MARKERGET, 2) & (1 << arrowMarker()));
		auto* stackTree = panel->findChild<QTreeWidget*>(QStringLiteral("stack"));
		QCOMPARE(stackTree->topLevelItemCount(), 1);
		QCOMPARE(stackTree->topLevelItem(0)->text(1), QStringLiteral("{main}"));
		auto* local = panel->findChild<QTreeWidget*>(QStringLiteral("local"));
		QTRY_COMPARE(local->topLevelItemCount(), 3);
		QCOMPARE(local->topLevelItem(0)->text(2), QStringLiteral("5"));
		QCOMPARE(local->topLevelItem(1)->text(2), QStringLiteral("[2]"));
		QCOMPARE(local->topLevelItem(2)->text(2), QStringLiteral("héllo"));
		// opened: its children fetched
		local->topLevelItem(1)->setExpanded(true);
		QCOMPARE(answer(QStringLiteral("property_get"),
					 QStringLiteral("<property name=\"$arr\" fullname=\"$arr\" type=\"array\" numchildren=\"2\"><property name=\"0\" fullname=\"$arr[0]\" type=\"int\"><![CDATA[1]]></property>"
									"<property name=\"1\" fullname=\"$arr[1]\" type=\"int\"><![CDATA[2]]></property></property>")),
			QStringLiteral("property_get -i 9 -d 0 -c 0 -n \"$arr\""));
		QTRY_COMPARE(local->topLevelItem(1)->childCount(), 2);
		QCOMPARE(local->topLevelItem(1)->child(1)->text(2), QStringLiteral("2"));
		// the breakpoint removed: from the engine too
		pluginAction(QStringLiteral("DBGp"), QStringLiteral("Toggle &Breakpoint"))->trigger();
		QCOMPARE(breakpointCount(), 0);
		QCOMPARE(answer(QStringLiteral("breakpoint_remove"), QString()), QStringLiteral("breakpoint_remove -i 10 -d 7"));
		// stepped to the end: stop, the session over
		pluginAction(QStringLiteral("DBGp"), QStringLiteral("Step &Over"))->trigger();
		QCOMPARE(answer(QStringLiteral("step_over"), QString(), QStringLiteral("status=\"stopping\" reason=\"ok\"")), QStringLiteral("step_over -i 11"));
		QCOMPARE(answer(QStringLiteral("stop"), QString(), QStringLiteral("status=\"stopped\" reason=\"ok\"")), QStringLiteral("stop -i 12"));
		QTRY_VERIFY(status->text().startsWith(QStringLiteral("Listening")));
		QVERIFY(!(sci(SCI_MARKERGET, 2) & (1 << arrowMarker())));
		QCOMPARE(local->topLevelItemCount(), 0);
		pluginAction(QStringLiteral("DBGp"), QStringLiteral("&Debugger"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		QFile::remove(iniPath);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void jsFunctionViewer()
	{
		if (!loaded("JSFunctionViewer"))
			QSKIP("JSFunctionViewer not built");
		writeFile(QStringLiteral("lib.js"), "function helper(x) {\n    if (x) { return 1; }\n    return 2;\n}\n");
		open(writeFile(QStringLiteral("page.html"), "<script src=\"lib.js\"></script>\n<script>\n    function greet(name) {\n        alert(name);\n    }\n    greet('a');\n    helper(1);\n</script>\n"));
		const QString plugin = QStringLiteral("JSFunctionViewer");
		pluginAction(plugin, QStringLiteral("Toggle Function Viewer"))->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("JSFunctionViewer"));
		QVERIFY(panel);
		auto* function = panel->findChild<QPlainTextEdit*>(QStringLiteral("function"));
		auto select = [this](const char* word, int nth) {
			const QString t = text();
			qsizetype at = -1;
			for (int i = 0; i <= nth; ++i)
				at = t.indexOf(QLatin1String(word), at + 1);
			sci(SCI_SETSEL, at, at + qstrlen(word));
			QCoreApplication::processEvents();
		};
		// a call of a function of this document
		select("greet", 1);
		QTRY_VERIFY(panel->isVisible());
		QCOMPARE(function->toPlainText(), QStringLiteral("function greet(name) {\n    alert(name);\n}"));
		QVERIFY(panel->findChild<QPushButton*>(QStringLiteral("up"))->isVisible());
		// Up: the previous use (the definition)
		panel->findChild<QPushButton*>(QStringLiteral("up"))->click();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), text().indexOf(QStringLiteral("greet")));
		// of the external script
		select("helper", 0);
		QTRY_VERIFY(function->toPlainText().startsWith(QStringLiteral("function helper(x) {")));
		QVERIFY(panel->findChild<QLabel*>(QStringLiteral("source"))->text().contains(QStringLiteral("lib.js")));
		QVERIFY(!panel->findChild<QPushButton*>(QStringLiteral("up"))->isVisible());
		panel->findChild<QPushButton*>(QStringLiteral("goTo"))->click();
		QVERIFY(currentPath().endsWith(QStringLiteral("lib.js")));
		QCOMPARE(text().mid(sci(SCI_GETSELECTIONSTART), 6), QStringLiteral("helper"));
		// not a function: hidden
		sci(SCI_SETSEL, 0, 3);
		QCoreApplication::processEvents();
		QTRY_VERIFY(!panel->isVisible());
		pluginAction(plugin, QStringLiteral("Toggle Function Viewer"))->trigger();
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void activityWatch()
	{
		if (!loaded("ActivityWatch"))
			QSKIP("ActivityWatch not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/ActivityWatch/ActivityWatch.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto start = reinterpret_cast<void (*)()>(dlsym(lib, "nplxActivityWatchStart"));
		auto status = reinterpret_cast<const char* (*)()>(dlsym(lib, "nplxActivityWatchStatus"));
		// the ActivityWatch server
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		struct Request { QByteArray method, path, body; };
		QList<Request> requests;
		bool offline = true;
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* s = server.nextPendingConnection();
			auto buffer = std::make_shared<QByteArray>();
			connect(s, &QTcpSocket::readyRead, s, [&, s, buffer] {
				*buffer += s->readAll();
				const qsizetype end = buffer->indexOf("\r\n\r\n");
				if (end < 0)
					return;
				const QByteArray head = buffer->left(end);
				const qsizetype lenAt = head.toLower().indexOf("content-length:");
				const int length = lenAt < 0 ? 0 : head.mid(lenAt + 15, head.indexOf('\r', lenAt) - lenAt - 15).trimmed().toInt();
				if (buffer->size() < end + 4 + length)
					return;
				const QList<QByteArray> first = head.left(head.indexOf('\r')).split(' ');
				requests << Request{ first.value(0), first.value(1), buffer->mid(end + 4, length) };
				buffer->remove(0, end + 4 + length);
				const QByteArray reply = offline ? "HTTP/1.1 503 Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
												 : "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{}";
				s->write(reply);
				s->disconnectFromHost();
			});
			connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
		});
		const QString config = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/AwWatcherNPP.json");
		QFile f(config);
		QVERIFY(f.open(QIODevice::WriteOnly));
		f.write(QStringLiteral("{\"Port\": %1, \"FrequencySeconds\": 1, \"PulseTimeSeconds\": 5, \"IdleSeconds\": 60, \"PayloadMode\": \"extended\", \"IncludeFilename\": true, "
							   "\"Languages\": {\"tpl\": \"Template\"}}").arg(server.serverPort()).toUtf8());
		f.close();
		QDir(_tmp.path()).mkpath(QStringLiteral("repo/.git"));
		QDir(_tmp.path()).mkpath(QStringLiteral("repo/src"));
		const QString file = writeFile(QStringLiteral("repo/src/page.tpl"), "x");
		open(file);
		start();
		// the server away: retried
		QTRY_VERIFY_WITH_TIMEOUT(QString::fromUtf8(status()).startsWith(QStringLiteral("ActivityWatch unavailable")), 5000);
		offline = false;
		QTRY_VERIFY_WITH_TIMEOUT(std::count_if(requests.begin(), requests.end(), [](const Request& r) { return r.body.contains("Template"); }) >= 1, 8000);
		Request bucket;
		for (const Request& r : requests)
			if (!r.path.contains("heartbeat"))
				bucket = r;
		QVERIFY(bucket.path.startsWith("/api/0/buckets/aw-watcher-notepadpp_"));
		QVERIFY(bucket.body.contains("\"type\":\"app.editor.activity\""));
		Request beat;
		for (const Request& r : requests)
			if (r.path.contains("heartbeat") && r.body.contains("Template") && beat.path.isEmpty())
				beat = r;
		QVERIFY2(beat.path.endsWith("/heartbeat?pulsetime=0") || beat.path.endsWith("/heartbeat?pulsetime=5"), beat.path.constData());
		const QJsonObject json = QJsonDocument::fromJson(beat.body).object();
		QCOMPARE(json.value(QStringLiteral("duration")).toInt(), 0);
		const QJsonObject data = json.value(QStringLiteral("data")).toObject();
		QCOMPARE(data.value(QStringLiteral("file")).toString(), file);
		QCOMPARE(data.value(QStringLiteral("language")).toString(), QStringLiteral("Template"));
		QCOMPARE(data.value(QStringLiteral("title")).toString(), QStringLiteral("page.tpl"));
		QCOMPARE(data.value(QStringLiteral("filename")).toString(), QStringLiteral("page.tpl"));
		QCOMPARE(data.value(QStringLiteral("project")).toString(), QString()); // the project path is not sent by default
		QVERIFY(beat.body.startsWith("{\"timestamp\":\""));
		// the settings dialog: tracking stopped
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("ActivityWatchSettings") && w->isVisible())
				{
					w->findChild<QCheckBox*>(QStringLiteral("enabled"))->setChecked(false);
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		pluginAction(QStringLiteral("ActivityWatch"), QStringLiteral("Settings..."))->trigger();
		QVERIFY(QString::fromUtf8(status()).startsWith(QStringLiteral("Tracking stopped by settings")));
		QVERIFY(f.open(QIODevice::ReadOnly));
		QCOMPARE(QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("Enabled")).toBool(true), false);
		f.close();
		QFile::remove(config);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void wakaTime()
	{
		if (!loaded("WakaTime"))
			QSKIP("WakaTime not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/WakaTime/WakaTime.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto flush = reinterpret_cast<void (*)()>(dlsym(lib, "nplxWakaTimeFlush"));
		auto queued = reinterpret_cast<int (*)()>(dlsym(lib, "nplxWakaTimeQueued"));
		const QString waka = _tmp.path() + QStringLiteral("/waka");
		flush();
		QFile::remove(waka + QStringLiteral("/args.txt"));
		QFile::remove(waka + QStringLiteral("/stdin.txt"));
		const QString file = writeFile(QStringLiteral("code.py"), "a = 1\nb = 2\n");
		open(file);
		sci(SCI_GOTOLINE, 1);
		sci(SCI_ADDTEXT, 1, reinterpret_cast<sptr_t>("x"));
		sci(SCI_ADDTEXT, 1, reinterpret_cast<sptr_t>("y")); // the same file within 2 minutes: no second heartbeat
		QCOMPARE(queued(), 1);
		_npp->command(IDM_FILE_SAVE); // a save always is one
		QCOMPARE(queued(), 2);
		flush();
		QFile args(waka + QStringLiteral("/args.txt"));
		QVERIFY(args.open(QIODevice::ReadOnly));
		const QStringList a = QString::fromUtf8(args.readAll()).split(QLatin1Char('\n'));
		QCOMPARE(a.mid(0, 10), (QStringList{ QStringLiteral("--key"), QStringLiteral("waka_12345678-1234-1234-1234-123456789abc"), QStringLiteral("--entity"), file,
								  QStringLiteral("--lines-in-file"), QStringLiteral("3"), QStringLiteral("--lineno"), QStringLiteral("2"), QStringLiteral("--time"), a.value(9) }));
		QVERIFY(QRegularExpression(QStringLiteral("^\\d{10}\\.\\d{6}$")).match(a.value(9)).hasMatch());
		QCOMPARE(a.value(10), QStringLiteral("--plugin"));
		QVERIFY(a.value(11).startsWith(QStringLiteral("notepadlx/")) && a.value(11).endsWith(QStringLiteral(" notepadpp-wakatime/5.1.2")));
		QCOMPARE(a.value(12), QStringLiteral("--extra-heartbeats"));
		QFile in(waka + QStringLiteral("/stdin.txt"));
		QVERIFY(in.open(QIODevice::ReadOnly));
		const QJsonArray extra = QJsonDocument::fromJson(in.readAll()).array();
		QCOMPARE(extra.size(), 1);
		QCOMPARE(extra[0].toObject().value(QStringLiteral("entity")).toString(), file);
		QCOMPARE(extra[0].toObject().value(QStringLiteral("is_write")).toBool(), true);
		// the settings: written into ~/.wakatime.cfg, its other lines kept
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("WakaTimeSettings") && w->isVisible())
				{
					w->findChild<QLineEdit*>(QStringLiteral("proxy"))->setText(QStringLiteral("http://proxy:3128"));
					w->findChild<QCheckBox*>(QStringLiteral("debug"))->setChecked(true);
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		pluginAction(QStringLiteral("WakaTime"), QStringLiteral("Settings"))->trigger();
		QFile cfg(waka + QStringLiteral("/.wakatime.cfg"));
		QVERIFY(cfg.open(QIODevice::ReadOnly));
		QCOMPARE(QString::fromUtf8(cfg.readAll()), QStringLiteral("[settings]\n; a comment kept\napi_key = waka_12345678-1234-1234-1234-123456789abc\nproxy = http://proxy:3128\ndebug = true\n"));
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void multiSearch()
	{
		if (!loaded("MultiSearch"))
			QSKIP("Multi-Search not built");
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile::remove(conf + QStringLiteral("/NppMultiSearch.ini"));
		_npp->command(IDM_FILE_NEW);
		const QByteArray doc = "INFO MOVIL 12 ok\nERROR MOVIL 8 fail\nINFO MOVIL 12 retry\nINFO other\nWARN MOVIL 12 slow\n";
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>(doc.constData()));
		pluginAction(QStringLiteral("Multi-Search"), QStringLiteral("Search with several fields..."))->trigger();
		QDialog* w = nullptr;
		for (QWidget* top : QApplication::topLevelWidgets())
			if (top->objectName() == QLatin1String("MultiSearch"))
				w = qobject_cast<QDialog*>(top);
		QVERIFY(w && w->isVisible());
		auto* status = w->findChild<QLabel*>(QStringLiteral("status"));
		auto* results = w->findChild<QTableView*>(QStringLiteral("results"));
		// must MOVIL, must not ERROR, count by MOVIL (\d+)
		w->findChild<QLineEdit*>(QStringLiteral("term0"))->setText(QStringLiteral("movil"));
		w->findChild<QLineEdit*>(QStringLiteral("term1"))->setText(QString());
		w->findChild<QLineEdit*>(QStringLiteral("term2"))->setText(QStringLiteral("ERROR"));
		w->findChild<QLineEdit*>(QStringLiteral("group"))->setText(QStringLiteral("MOVIL (\\d+)"));
		w->findChild<QPushButton*>(QStringLiteral("search"))->click();
		QTRY_VERIFY(status->text().contains(QStringLiteral("3 matches in 1 file(s)")));
		QCOMPARE(results->model()->rowCount(), 3);
		QCOMPARE(results->model()->index(1, 1).data().toInt(), 3);
		QCOMPARE(results->model()->index(2, 2).data().toString(), QStringLiteral("WARN MOVIL 12 slow"));
		auto* counts = w->findChild<QTreeWidget*>(QStringLiteral("counts"));
		QCOMPARE(counts->topLevelItemCount(), 1);
		QCOMPARE(counts->topLevelItem(0)->text(0), QStringLiteral("12"));
		QCOMPARE(counts->topLevelItem(0)->text(1), QStringLiteral("3"));
		// "any of" with whole words: INFO or WARN, but not the word "MOV"
		w->findChild<QComboBox*>(QStringLiteral("mode0"))->setCurrentIndex(2);
		w->findChild<QLineEdit*>(QStringLiteral("term0"))->setText(QStringLiteral("WARN"));
		w->findChild<QComboBox*>(QStringLiteral("mode1"))->setCurrentIndex(2);
		w->findChild<QLineEdit*>(QStringLiteral("term1"))->setText(QStringLiteral("other"));
		w->findChild<QLineEdit*>(QStringLiteral("term2"))->setText(QString());
		w->findChild<QLineEdit*>(QStringLiteral("group"))->setText(QString());
		w->findChild<QCheckBox*>(QStringLiteral("wholeWord"))->setChecked(true);
		w->findChild<QPushButton*>(QStringLiteral("search"))->click();
		QTRY_VERIFY(status->text().contains(QStringLiteral("2 matches")));
		// a result opened at its line
		results->setFocus();
		results->setCurrentIndex(results->model()->index(1, 0));
		QTest::keyClick(results, Qt::Key_Return);
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 4);
		// a folder search, by filters
		QDir(_tmp.path()).mkpath(QStringLiteral("ms/sub"));
		writeFile(QStringLiteral("ms/a.log"), "alpha beta\nbeta\n");
		writeFile(QStringLiteral("ms/sub/b.log"), "beta alpha gamma\n");
		writeFile(QStringLiteral("ms/c.txt"), "alpha beta\n");
		w->findChild<QRadioButton*>(QStringLiteral("scopeFolder"))->setChecked(true);
		w->findChild<QLineEdit*>(QStringLiteral("folder"))->setText(_tmp.path() + QStringLiteral("/ms"));
		w->findChild<QLineEdit*>(QStringLiteral("filters"))->setText(QStringLiteral("*.log"));
		w->findChild<QComboBox*>(QStringLiteral("mode0"))->setCurrentIndex(0);
		w->findChild<QLineEdit*>(QStringLiteral("term0"))->setText(QStringLiteral("alpha"));
		w->findChild<QComboBox*>(QStringLiteral("mode1"))->setCurrentIndex(0);
		w->findChild<QLineEdit*>(QStringLiteral("term1"))->setText(QStringLiteral("beta"));
		w->findChild<QPushButton*>(QStringLiteral("search"))->click();
		QTRY_VERIFY(status->text().contains(QStringLiteral("2 matches in 2 file(s)")));
		w->close();
		QFile ini(conf + QStringLiteral("/NppMultiSearch.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QString saved = QString::fromUtf8(ini.readAll());
		QVERIFY(saved.contains(QStringLiteral("scopeFolder=1\n")) && saved.contains(QStringLiteral("filters=*.log\n")) && saved.contains(QStringLiteral("term=Must|alpha\n")));
		w->findChild<QRadioButton*>(QStringLiteral("scopeDoc"))->setChecked(true);
		w->close();
		_npp->command(IDM_FILE_CLOSEALL);
	}

	static QByteArray gzipTool(const QByteArray& in, bool decompress)
	{
		QProcess p;
		p.start(QStringLiteral("gzip"), decompress ? QStringList{ QStringLiteral("-dc") } : QStringList{ QStringLiteral("-c") });
		p.write(in);
		p.closeWriteChannel();
		p.waitForFinished(10000);
		return p.readAllStandardOutput();
	}

	void compressedFileViewer()
	{
		if (!loaded("CompressedFileViewer"))
			QSKIP("CompressedFileViewer not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/CompressedFileViewer/CompressedFileViewer.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto roundTrip = reinterpret_cast<int (*)(const char*, const char*)>(dlsym(lib, "nplxCompressedRoundTrip"));
		auto reload = reinterpret_cast<void (*)()>(dlsym(lib, "nplxCompressedReload"));
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile::remove(conf + QStringLiteral("/CompressedFileViewer.config"));
		reload();
		const QByteArray sample = QByteArray("the same line again and again\n").repeated(100);
		for (const char* alg : { "gzip", "bzip2", "zstd", "xz", "brotli" })
		{
			const int n = roundTrip(alg, sample.constData());
			QVERIFY2(n > 0 && n < sample.size() / 4, alg);
		}
		// a .gz file opened decompressed, saved compressed
		const QString gz = writeFile(QStringLiteral("notes.txt.gz"), gzipTool("h\xC3\xA9llo\nworld\n", false));
		open(gz);
		QCOMPARE(text(), QString::fromUtf8("h\xC3\xA9llo\nworld\n"));
		QCOMPARE(sci(SCI_GETMODIFY), 0);
		QCOMPARE(sci(SCI_CANUNDO), 0);
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 4, reinterpret_cast<sptr_t>("more"));
		_npp->command(IDM_FILE_SAVE);
		QFile f(gz);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray onDisk = f.readAll();
		f.close();
		QVERIFY(onDisk.startsWith("\x1F\x8B"));
		QCOMPARE(gzipTool(onDisk, true), QByteArray("h\xC3\xA9llo\nworld\nmore"));
		QCOMPARE(text(), QString::fromUtf8("h\xC3\xA9llo\nworld\nmore"));
		QCOMPARE(sci(SCI_GETMODIFY), 0);
		// the file's modification time as NotePadLX recorded it: no "changed by another program"
		Buffer* buf = _npp->getCurrentBuffer();
		QVERIFY(!buf->checkFileState());
		_npp->command(IDM_FILE_CLOSE);
		// UTF-16LE inside: the document in UTF-16LE, saved so again
		const QString gz16 = writeFile(QStringLiteral("wide.gz"), gzipTool(QByteArray("\xFF\xFE" "a\0b\0", 6), false));
		open(gz16);
		QCOMPARE(text(), QStringLiteral("ab"));
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 1, reinterpret_cast<sptr_t>("c"));
		_npp->command(IDM_FILE_SAVE);
		QFile f16(gz16);
		QVERIFY(f16.open(QIODevice::ReadOnly));
		QCOMPARE(gzipTool(f16.readAll(), true), QByteArray("\xFF\xFE" "a\0b\0c\0", 8));
		_npp->command(IDM_FILE_CLOSE);
		// Toggle Compression on a plain file: the first active algorithm (bzip2), off again with its own item
		const QString plain = writeFile(QStringLiteral("plain.txt"), "plain text\n");
		open(plain);
		pluginAction(QStringLiteral("CompressedFileViewer"), QStringLiteral("Toggle Compression"))->trigger();
		QVERIFY(pluginAction(QStringLiteral("CompressedFileViewer"), QStringLiteral("Toggle Compression"))->isChecked());
		QVERIFY(pluginAction(QStringLiteral("CompressedFileViewer"), QStringLiteral("bzip2"))->isChecked());
		_npp->command(IDM_FILE_SAVE);
		QFile fp(plain);
		QVERIFY(fp.open(QIODevice::ReadOnly));
		QVERIFY(fp.readAll().startsWith("BZh"));
		fp.close();
		pluginAction(QStringLiteral("CompressedFileViewer"), QStringLiteral("bzip2"))->trigger();
		QVERIFY(!pluginAction(QStringLiteral("CompressedFileViewer"), QStringLiteral("Toggle Compression"))->isChecked());
		_npp->command(IDM_FILE_SAVE);
		QVERIFY(fp.open(QIODevice::ReadOnly));
		QCOMPARE(fp.readAll(), QByteArray("plain text\n"));
		fp.close();
		_npp->command(IDM_FILE_CLOSE);
		// the settings: "decompress all", then a gzip file without the suffix opened decompressed
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("CompressedFileViewerSettings") && w->isVisible())
				{
					w->findChild<QCheckBox*>(QStringLiteral("decompressAll"))->setChecked(true);
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		pluginAction(QStringLiteral("CompressedFileViewer"), QStringLiteral("Settings"))->trigger();
		QFile cfg(conf + QStringLiteral("/CompressedFileViewer.config"));
		QVERIFY(cfg.open(QIODevice::ReadOnly));
		const QJsonObject o = QJsonDocument::fromJson(cfg.readAll()).object();
		QCOMPARE(o.value(QStringLiteral("decompressAll")).toBool(), true);
		QCOMPARE(o.value(QStringLiteral("gZipSettings")).toObject().value(QStringLiteral("extensions")).toArray().first().toString(), QStringLiteral(".gz"));
		const QString bin = writeFile(QStringLiteral("data.bin"), gzipTool("hidden\n", false));
		open(bin);
		QCOMPARE(text(), QStringLiteral("hidden\n"));
		QVERIFY(pluginAction(QStringLiteral("CompressedFileViewer"), QStringLiteral("gzip"))->isChecked());
		_npp->command(IDM_FILE_CLOSEALL);
		QFile::remove(conf + QStringLiteral("/CompressedFileViewer.config"));
		reload();
	}

	void webEdit()
	{
		if (!loaded("WebEdit"))
			QSKIP("WebEdit not built");
		const QString ini = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/WebEdit/WebEdit.ini");
		QVERIFY(QFileInfo::exists(ini));
		auto run = [this](const char* item) {
			QAction* a = pluginAction(QStringLiteral("WebEdit"), QString::fromUtf8(item));
			QVERIFY2(a, item);
			a->trigger();
		};
		// a command: the selection wrapped, and selected again
		_npp->command(IDM_FILE_NEW);
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("say x now"));
		sci(SCI_SETSEL, 4, 5);
		run("WebEdit - &Strong");
		QCOMPARE(text(), QStringLiteral("say <strong>x</strong> now"));
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 12);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 13);
		// in each selection of a multiple selection
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("a b"));
		sci(SCI_SETSELECTION, 1, 0);
		sci(SCI_ADDSELECTION, 3, 2);
		run("WebEdit - &Em");
		QCOMPARE(text(), QStringLiteral("<em>a</em> <em>b</em>"));
		QCOMPARE(sci(SCI_GETSELECTIONS), 2);
		// a tag: the indentation of its line after each line break, the caret at "|"
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("    if"));
		sci(SCI_DOCUMENTEND);
		run("&Replace Tag");
		QCOMPARE(text(), QStringLiteral("    if ()\n    {\n    }"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 8);
		// \i: an indentation there, the caret after it
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("e"));
		sci(SCI_DOCUMENTEND);
		run("&Replace Tag");
		QVERIFY2(QRegularExpression(QStringLiteral("^else \\{\n(\t| +)\n\\}$")).match(text()).hasMatch(), qPrintable(text()));
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 1);
		QCOMPARE(sci(SCI_GETCURRENTPOS), sci(SCI_GETLINEENDPOSITION, 1));
		// a tag of one's own: the date, the file name, an escaped sequence
		QFile f(ini);
		QVERIFY(f.open(QIODevice::ReadOnly));
		QByteArray data = f.readAll();
		f.close();
		data.replace("[Tags]\r\n", "[Tags]\r\nzz=\\d:\"yyyy\"-\\x-\\\\c|!\r\n");
		data.replace("[Tags]\n", "[Tags]\nzz=\\d:\"yyyy\"-\\x-\\\\c|!\n");
		QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
		f.write(data);
		f.close();
		const QString file = writeFile(QStringLiteral("page.html"), "zz");
		open(file);
		sci(SCI_DOCUMENTEND);
		run("&Replace Tag");
		QCOMPARE(text(), QStringLiteral("%1-page.html-\\c!").arg(QDate::currentDate().year()));
		QCOMPARE(sci(SCI_GETCURRENTPOS), sci(SCI_GETLENGTH) - 1);
		_npp->command(IDM_FILE_CLOSE);
		// an unknown tag: the similar ones offered, with "Add ... to WebEdit.ini"
		_npp->command(IDM_FILE_NEW);
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("ifx"));
		sci(SCI_DOCUMENTEND);
		run("&Replace Tag");
		QVERIFY(sci(SCI_AUTOCACTIVE));
		sci(SCI_AUTOCCANCEL);
		QCOMPARE(text(), QStringLiteral("ifx"));
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void hugeFiles()
	{
		if (!loaded("HugeFiles"))
			QSKIP("HugeFiles not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/HugeFiles/HugeFiles.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto openFile = reinterpret_cast<void (*)(const char*)>(dlsym(lib, "nplxHugeFilesOpen"));
		auto chunks = reinterpret_cast<int (*)(long long*, long long*, int)>(dlsym(lib, "nplxHugeFilesChunks"));
		auto run = [this](const char* item) { pluginAction(QStringLiteral("HugeFiles"), QString::fromUtf8(item))->trigger(); };
		// small chunks: 40 to 60 bytes, a preview of 5
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("HugeFilesSettings") && w->isVisible())
				{
					w->findChild<QSpinBox*>(QStringLiteral("minChunk"))->setValue(40);
					w->findChild<QSpinBox*>(QStringLiteral("maxChunk"))->setValue(60);
					w->findChild<QSpinBox*>(QStringLiteral("previewLength"))->setValue(5);
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		run("&Settings");
		QByteArray lines;
		for (int i = 0; i < 30; ++i)
			lines += QStringLiteral("line %1 xxxxxxxx\n").arg(i, 2, 10, QLatin1Char('0')).toUtf8();
		const QString txt = writeFile(QStringLiteral("big.log"), lines);
		openFile(txt.toUtf8().constData());
		run("&First chunk");
		const QString first = text();
		QVERIFY(first.startsWith(QStringLiteral("line 00")) && first.endsWith(QLatin1Char('\n')));
		QVERIFY(first.toUtf8().size() >= 40 && first.toUtf8().size() <= 60);
		const QString chunkDoc = currentPath();
		run("&Next chunk");
		QVERIFY(text().startsWith(QStringLiteral("line 0")) && text() != first);
		run("&Previous chunk");
		QCOMPARE(text(), first);
		run("&Last chunk");
		QVERIFY(text().endsWith(QStringLiteral("line 29 xxxxxxxx\n")));
		long long starts[100], ends[100];
		const int n = chunks(starts, ends, 100);
		QVERIFY(n > 5);
		QCOMPARE(starts[0], 0LL);
		for (int i = 1; i < n; ++i)
		{
			QCOMPARE(starts[i], ends[i - 1]);
			QCOMPARE(lines.at(static_cast<int>(ends[i - 1]) - 1), '\n'); // each chunk ends at a line end
		}
		QCOMPARE(ends[n - 1], static_cast<long long>(lines.size()));
		// the chunk panel: each chunk with its start and preview, the current one in bold
		run("&Open chunk form");
		QTreeWidget* tree = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QLatin1String("chunkTree"))
				tree = qobject_cast<QTreeWidget*>(w);
		QVERIFY(tree);
		QTRY_VERIFY(tree->isVisible());
		QCOMPARE(tree->topLevelItem(0)->childCount(), n);
		QCOMPARE(tree->topLevelItem(0)->child(0)->text(0), QStringLiteral("0: line ..."));
		QVERIFY(tree->topLevelItem(0)->child(n - 1)->font(0).bold());
		// search: the matches by chunk; a replacement written to another file ("$1" as .NET)
		run("Searc&h for text in file");
		QWidget* form = nullptr;
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->objectName() == QLatin1String("HugeFilesFindReplace") && w->isVisible())
				form = w;
		QVERIFY(form);
		form->findChild<QLineEdit*>(QStringLiteral("pattern"))->setText(QStringLiteral("line 2"));
		form->findChild<QPushButton*>(QStringLiteral("search"))->click();
		QCOMPARE(form->findChild<QLabel*>(QStringLiteral("count"))->text(), QStringLiteral("Found 10 results"));
		form->findChild<QLineEdit*>(QStringLiteral("pattern"))->setText(QStringLiteral("line (\\d+) "));
		form->findChild<QCheckBox*>(QStringLiteral("regex"))->setChecked(true);
		form->findChild<QLineEdit*>(QStringLiteral("replacement"))->setText(QStringLiteral("L$1:"));
		const QString out = _tmp.path() + QStringLiteral("/replaced.log");
		form->findChild<QLineEdit*>(QStringLiteral("target"))->setText(out);
		answerMessageBox();
		form->findChild<QPushButton*>(QStringLiteral("replace"))->click();
		QFile f(out);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray replaced = f.readAll();
		QVERIFY(replaced.startsWith("L00:xxxxxxxx\nL01:xxxxxxxx\n"));
		QCOMPARE(replaced.count('\n'), 30);
		form->close();
		// a JSON array: each chunk valid JSON, all the elements once
		QByteArray json = "[";
		for (int i = 1; i <= 50; ++i)
			json += QByteArray::number(i) + (i < 50 ? ", " : "");
		json += "]";
		const QString js = writeFile(QStringLiteral("big.json"), json);
		openFile(js.toUtf8().constData());
		run("&Last chunk");
		const int jn = chunks(starts, ends, 100);
		QVERIFY(jn > 2);
		QList<int> all;
		for (int i = 0; i < jn; ++i)
		{
			if (i == 0)
				run("&First chunk");
			else
				run("&Next chunk");
			QJsonParseError err{};
			const QJsonDocument d = QJsonDocument::fromJson(text().toUtf8(), &err);
			QVERIFY2(err.error == QJsonParseError::NoError && d.isArray(), qPrintable(text()));
			for (const QJsonValue v : d.array())
				all << v.toInt();
		}
		QCOMPARE(all.size(), 50);
		QCOMPARE(all.first(), 1);
		QCOMPARE(all.last(), 50);
		run("E&xit file");
		Q_UNUSED(chunkDoc);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void markdownPanels()
	{
		for (const char* folder : { "NppMarkdownPanel", "AnotherMarkdown" })
		{
			if (!loaded(folder))
				QSKIP("Markdown Panel not built");
			const bool full = QLatin1String(folder) == QLatin1String("NppMarkdownPanel");
			const QString menu = full ? QStringLiteral("Markdown Panel") : QStringLiteral("AnotherMarkdown");
			void* lib = dlopen((QStringLiteral(NPLX_PORTS_DIR "/%1/%1.so").arg(QLatin1String(folder))).toUtf8().constData(), RTLD_NOW | RTLD_NOLOAD);
			QVERIFY(lib);
			auto widget = reinterpret_cast<void* (*)()>(dlsym(lib, "nplxMarkdownPanelWidget"));
			open(writeFile(QStringLiteral("panel.md"), "# Title\n\nSome *text*.\n\n## Tasks\n\n- [ ] first\n- [x] second\n\n```\n# not a heading\n```\n\n## End\n"));
			pluginAction(menu, QStringLiteral("Toggle &Markdown Panel"))->trigger();
			auto* panel = static_cast<QWidget*>(widget());
			QVERIFY(panel);
			QTRY_VERIFY(panel->isVisible());
			auto* preview = panel->findChild<QTextBrowser*>(QStringLiteral("NplxMarkdownPreview"));
			QVERIFY(preview);
			QVERIFY(preview->toPlainText().contains(QStringLiteral("Some text.")));
			// typing updates the preview (after the half second without typing)
			sci(SCI_DOCUMENTEND);
			sci(SCI_ADDTEXT, 9, reinterpret_cast<LPARAM>("\nAdded.\n\n"));
			QTRY_VERIFY_WITH_TIMEOUT(preview->toPlainText().contains(QStringLiteral("Added.")), 3000);
			if (full)
			{
				// the outline: the headings outside code, nested by level
				pluginAction(menu, QStringLiteral("Show &outline"))->trigger();
				auto* outline = panel->findChild<QTreeWidget*>(QStringLiteral("outline"));
				QVERIFY(outline && outline->isVisibleTo(panel));
				QCOMPARE(outline->topLevelItemCount(), 1);
				QCOMPARE(outline->topLevelItem(0)->text(0), QStringLiteral("Title"));
				QCOMPARE(outline->topLevelItem(0)->childCount(), 2);
				QCOMPARE(outline->topLevelItem(0)->child(1)->text(0), QStringLiteral("End"));
				pluginAction(menu, QStringLiteral("Show &outline"))->trigger();
			}
			// a task ticked from the preview's checkbox (the code block's lines are not tasks)
			auto toggleTask = reinterpret_cast<int (*)(int)>(dlsym(lib, "nplxMarkdownPanelToggleTask"));
			QVERIFY(toggleTask(0));
			QVERIFY(text().contains(QStringLiteral("- [x] first")));
			QVERIFY(toggleTask(1));
			QVERIFY(text().contains(QStringLiteral("- [ ] second")));
			QVERIFY(preview->toPlainText().contains(QStringLiteral("second")));
			// the HTML output file (Markdown Panel), written at every update
			if (full)
			{
				const QString out = _tmp.path() + QStringLiteral("/panel-out.html");
				QTimer::singleShot(0, this, [out] {
					for (QWidget* w : QApplication::topLevelWidgets())
						if (w->objectName() == QLatin1String("NppMarkdownPanelSettings") && w->isVisible())
						{
							w->findChild<QLineEdit*>(QStringLiteral("htmlFile"))->setText(out);
							w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
						}
				});
				pluginAction(menu, QStringLiteral("&Settings"))->trigger();
				QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(out), 3000);
				QFile hf(out);
				QVERIFY(hf.open(QIODevice::ReadOnly));
				const QByteArray h = hf.readAll();
				QVERIFY(h.contains("<title>panel.md</title>") && h.contains("Some "));
				QTimer::singleShot(0, this, [] {
					for (QWidget* w : QApplication::topLevelWidgets())
						if (w->objectName() == QLatin1String("NppMarkdownPanelSettings") && w->isVisible())
						{
							w->findChild<QLineEdit*>(QStringLiteral("htmlFile"))->clear();
							w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
						}
				});
				pluginAction(menu, QStringLiteral("&Settings"))->trigger();
			}
			// the exports: HTML with the (light) style sheet, PDF
			auto exportTo = reinterpret_cast<int (*)(const char*, int)>(dlsym(lib, "nplxMarkdownPanelExport"));
			const QString html = _tmp.path() + QStringLiteral("/panel-%1.html").arg(QLatin1String(folder));
			QVERIFY(exportTo(html.toUtf8().constData(), 0));
			QFile hf(html);
			QVERIFY(hf.open(QIODevice::ReadOnly));
			const QByteArray h = hf.readAll();
			QVERIFY(h.contains("<style") && h.contains("h1, h2, h3") && h.contains("first"));
			const QString pdf = _tmp.path() + QStringLiteral("/panel-%1.pdf").arg(QLatin1String(folder));
			QVERIFY(exportTo(pdf.toUtf8().constData(), 1));
			QFile pf(pdf);
			QVERIFY(pf.open(QIODevice::ReadOnly));
			QVERIFY(pf.read(5) == "%PDF-");
			pluginAction(menu, QStringLiteral("Toggle &Markdown Panel"))->trigger();
			QTRY_VERIFY(!panel->isVisible());
			_npp->command(IDM_FILE_CLOSEALL);
		}
	}

	void markdownViewerPlusPlus()
	{
		if (!loaded("MarkdownViewerPlusPlus"))
			QSKIP("MarkdownViewer++ not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/MarkdownViewerPlusPlus/MarkdownViewerPlusPlus.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto widget = reinterpret_cast<void* (*)()>(dlsym(lib, "nplxMarkdownViewerWidget"));
		auto exportTo = reinterpret_cast<int (*)(const char*, int)>(dlsym(lib, "nplxMarkdownViewerExport"));
		const QString menu = QStringLiteral("MarkdownViewer++");
		open(writeFile(QStringLiteral("viewer.md"), "# Viewer\n\nSome **bold** text.\n"));
		pluginAction(menu, QStringLiteral("MarkdownViewer++"))->trigger();
		auto* panel = static_cast<QWidget*>(widget());
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* preview = panel->findChild<QTextBrowser*>(QStringLiteral("NplxMarkdownPreview"));
		QVERIFY(preview->toPlainText().contains(QStringLiteral("Some bold text.")));
		sci(SCI_DOCUMENTEND);
		sci(SCI_ADDTEXT, 8, reinterpret_cast<LPARAM>("\nMore.\n\n"));
		QTRY_VERIFY_WITH_TIMEOUT(preview->toPlainText().contains(QStringLiteral("More.")), 3000);
		// the options: only .txt files; a custom CSS with an @import put first; landscape Letter PDF
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("MarkdownViewerOptions") && w->isVisible())
				{
					w->findChild<QLineEdit*>(QStringLiteral("fileExtensions"))->setText(QStringLiteral("txt"));
					w->findChild<QPlainTextEdit*>(QStringLiteral("htmlCssStyle"))->setPlainText(QStringLiteral("h1 { color: red; }\n@import url(x.css);"));
					w->findChild<QComboBox*>(QStringLiteral("pdfOrientation"))->setCurrentText(QStringLiteral("Landscape"));
					w->findChild<QComboBox*>(QStringLiteral("pdfPageSize"))->setCurrentText(QStringLiteral("Letter"));
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
				}
		});
		pluginAction(menu, QStringLiteral("Options"))->trigger();
		QVERIFY(preview->toPlainText().contains(QStringLiteral("do not include the currently selected file extension")));
		const QString cfg = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile ini(cfg + QStringLiteral("/MarkdownViewerPlusPlus.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QByteArray iniText = ini.readAll();
		QVERIFY(iniText.contains("[MarkdownViewerPlusPlus]") && iniText.contains("fileExtensions=txt") && iniText.contains("htmlCssStyle=h1 { color: red; } \\n @import url(x.css);"));
		const QString html = _tmp.path() + QStringLiteral("/viewer.html");
		QVERIFY(exportTo(html.toUtf8().constData(), 0));
		QFile hf(html);
		QVERIFY(hf.open(QIODevice::ReadOnly));
		const QByteArray h = hf.readAll();
		QVERIFY(h.indexOf("@import url(x.css);") < h.indexOf("page-break-inside") && h.indexOf("page-break-inside") < h.indexOf("h1 { color: red; }"));
		const QString pdf = _tmp.path() + QStringLiteral("/viewer.pdf");
		QVERIFY(exportTo(pdf.toUtf8().constData(), 1));
		QFile pf(pdf);
		QVERIFY(pf.open(QIODevice::ReadOnly));
		const QByteArray p = pf.readAll();
		QVERIFY(p.startsWith("%PDF-"));
		const auto box = QRegularExpression(QStringLiteral("/MediaBox \\[0 0 ([\\d.]+) ([\\d.]+)\\]")).match(QString::fromLatin1(p));
		QVERIFY2(box.hasMatch(), p.left(2000).constData());
		QCOMPARE(qRound(box.captured(1).toDouble()), 792); // Letter, landscape
		QCOMPARE(qRound(box.captured(2).toDouble()), 612);
		// back to all files
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("MarkdownViewerOptions") && w->isVisible())
				{
					w->findChild<QLineEdit*>(QStringLiteral("fileExtensions"))->clear();
					w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
				}
		});
		pluginAction(menu, QStringLiteral("Options"))->trigger();
		QVERIFY(preview->toPlainText().contains(QStringLiteral("More.")));
		pluginAction(menu, QStringLiteral("MarkdownViewer++"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void markLens()
	{
		if (!loaded("MarkLens"))
			QSKIP("MarkLens not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/MarkLens/MarkLens.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto widget = reinterpret_cast<void* (*)()>(dlsym(lib, "nplxMarkLensWidget"));
		auto select = reinterpret_cast<int (*)(const char*, int, int*, int*)>(dlsym(lib, "nplxMarkLensSelect"));
		auto toggleTask = reinterpret_cast<int (*)(int)>(dlsym(lib, "nplxMarkLensToggleTask"));
		const QString menu = QStringLiteral("MarkLens");
		// not Markdown: a placeholder
		open(writeFile(QStringLiteral("lens.txt"), "plain\n"));
		pluginAction(menu, QStringLiteral("Markdown Viewer"))->trigger();
		auto* panel = static_cast<QWidget*>(widget());
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* preview = panel->findChild<QTextBrowser*>(QStringLiteral("NplxMarkdownPreview"));
		QVERIFY(preview->toPlainText().contains(QStringLiteral("\"lens.txt\" is not a Markdown file.")));
		QByteArray md = "# Guide\n\nIntro paragraph\nthat continues here.\n\n## Setup\n\n- [ ] install\n- [ ] configure\n\n## Usage\n\nRun **the** tool.\n";
		open(writeFile(QStringLiteral("lens.md"), md));
		widget();
		QVERIFY(preview->toPlainText().contains(QStringLiteral("Run the tool.")));
		// the table of contents and its filter
		auto* toc = panel->findChild<QListWidget*>(QStringLiteral("toc"));
		QCOMPARE(toc->count(), 3);
		QCOMPARE(toc->item(1)->text(), QStringLiteral("   Setup"));
		panel->findChild<QLineEdit*>(QStringLiteral("tocFilter"))->setText(QStringLiteral("usa"));
		QVERIFY(toc->item(0)->isHidden() && !toc->item(2)->isHidden());
		panel->findChild<QLineEdit*>(QStringLiteral("tocFilter"))->clear();
		// find in the preview: matches counted
		auto* find = panel->findChild<QLineEdit*>(QStringLiteral("find"));
		find->setText(QStringLiteral("in"));
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("findCount"))->text(), QStringLiteral("1 of 3")); // Intro, continues, install
		find->clear();
		// a preview selection's source lines; Edit Selection in Source; Copy as Markdown
		int start = -1, end = -1;
		QVERIFY(select("Intro paragraph", 0, &start, &end));
		QCOMPARE(start, 2);
		QCOMPARE(end, 3);
		QVERIFY(select("Run the tool", 1, &start, &end));
		QCOMPARE(start, 12);
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 12);
		QVERIFY(select("configure", 2, &start, &end));
		QCOMPARE(start, 8);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("- [ ] configure"));
		// a task ticked, and unticked by a second click at once (undo)
		QVERIFY(toggleTask(1));
		QVERIFY(text().contains(QStringLiteral("- [x] configure")));
		QVERIFY(toggleTask(1));
		QVERIFY(text().contains(QStringLiteral("- [ ] configure")));
		QCOMPARE(text(), QString::fromUtf8(md)); // undone, not ticked again
		// Show in Preview: the caret's block highlighted
		sci(SCI_GOTOLINE, 12);
		pluginAction(menu, QStringLiteral("Show in Preview"))->trigger();
		bool marked = false;
		for (const auto& sel : preview->extraSelections())
			marked = marked || sel.cursor.block().text().contains(QStringLiteral("Run the tool"));
		QVERIFY(marked);
		// export
		auto exportHtml = reinterpret_cast<int (*)(const char*)>(dlsym(lib, "nplxMarkLensExportHtml"));
		const QString html = _tmp.path() + QStringLiteral("/lens.html");
		QVERIFY(exportHtml(html.toUtf8().constData()));
		QVERIFY(QFileInfo(html).size() > 100);
		pluginAction(menu, QStringLiteral("Markdown Viewer"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void erpHelper()
	{
		if (!loaded("ERPHelper"))
			QSKIP("ERP Helper not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/ERPHelper/ERPHelper.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto call = reinterpret_cast<int (*)(int, const char*, const char*, char*, int)>(dlsym(lib, "nplxErpHelper"));
		std::vector<char> buf(1 << 16);
		auto run = [&](int what, const char* a, const char* b = "") {
			call(what, a, b, buf.data(), static_cast<int>(buf.size()));
			return QString::fromUtf8(buf.data());
		};
		// XSLT (libxslt), with the stylesheet's output declaration
		const QString out = run(0, "<?xml version=\"1.0\"?><r><i>a</i><i>b</i></r>",
			"<xsl:stylesheet version=\"1.0\" xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\"><xsl:output encoding=\"ISO-8859-1\"/>"
			"<xsl:template match=\"/\"><list><xsl:for-each select=\"r/i\"><e><xsl:value-of select=\".\"/></e></xsl:for-each></list></xsl:template></xsl:stylesheet>");
		if (out.contains(QStringLiteral("libxslt could not be loaded")))
			QSKIP("libxslt not installed");
		QVERIFY2(out.startsWith(QStringLiteral("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>\n<list>")), qPrintable(out));
		QVERIFY(out.contains(QStringLiteral("<e>a</e>")) && out.contains(QStringLiteral("<e>b</e>")));
		QVERIFY(run(0, "<r/>", "<bad").startsWith(QStringLiteral("ERROR: The XSLT document is not well-formed.")));
		// XPath: the matches by line, the document's namespace prefixes usable
		const QString xp = run(1, "<?xml version=\"1.0\"?>\n<wd:r xmlns:wd=\"urn:com.workday/bsvc\">\n  <wd:a>1</wd:a>\n  <wd:a>2</wd:a>\n</wd:r>", "//wd:a");
		QCOMPARE(xp, QStringLiteral("2=<wd:a>1</wd:a>\n3=<wd:a>2</wd:a>\n"));
		// the SOAP wrapper: the request (or a Body's first child) in an envelope with the credentials
		const QString soapOut = run(2, "<?xml version=\"1.0\"?><wd:Get_Workers_Request xmlns:wd=\"urn:com.workday/bsvc\"/>");
		QVERIFY2(soapOut.contains(QStringLiteral("<wsse:Username>user</wsse:Username>")) && soapOut.contains(QStringLiteral("<wsse:Password Type=")), qPrintable(soapOut));
		QVERIFY(soapOut.contains(QStringLiteral("<env:Body")) && soapOut.contains(QStringLiteral("Get_Workers_Request")));
		const QString rewrapped = run(2, soapOut.toUtf8().constData());
		QCOMPARE(rewrapped.count(QStringLiteral("Get_Workers_Request")), 1);
		// the XSLT wrapper; a stylesheet is not wrapped again
		const QString xsl = run(3, "<?xml version=\"1.0\"?><wd:Put_X xmlns:wd=\"urn:com.workday/bsvc\"/>");
		QVERIFY(xsl.contains(QStringLiteral("<xsl:for-each select=\"wd:Report_Data/wd:Report_Entry\">")) && xsl.contains(QStringLiteral("version=\"2.0\"")));
		QVERIFY(run(3, xsl.toUtf8().constData()).startsWith(QStringLiteral("ERROR: An XSLT stylesheet already exists")));
		// a Get_Integration_Systems response made into a Put request
		const QString put = run(4, "<env:Envelope xmlns:env=\"http://schemas.xmlsoap.org/soap/envelope/\"><env:Body>"
								   "<wd:Get_Integration_Systems_Response xmlns:wd=\"urn:com.workday/bsvc\"><wd:Request_References/><wd:Response_Results/>"
								   "<wd:Response_Data><wd:Integration_System><wd:Integration_System_Reference><wd:ID>X</wd:ID></wd:Integration_System_Reference>"
								   "<wd:Integration_System_Data><wd:Name>N</wd:Name></wd:Integration_System_Data></wd:Integration_System></wd:Response_Data>"
								   "</wd:Get_Integration_Systems_Response></env:Body></env:Envelope>");
		QVERIFY2(put.contains(QStringLiteral("Put_Integration_System_Request")) && !put.contains(QStringLiteral("Get_Integration_Systems_Response")), qPrintable(put));
		QVERIFY2(put.contains(QStringLiteral("<wd:Name>N</wd:Name>")) && !put.contains(QStringLiteral("Response_Results")), qPrintable(put));
		// the window (offline): Convert to XSLT makes a new document; the Transform of two open tabs
		qputenv("NPLX_ERPHELPER_OFFLINE", "1");
		qputenv("NPLX_NO_KEYRING", "1");
		const QString xmlFile = writeFile(QStringLiteral("erp.xml"), "<?xml version=\"1.0\"?><r><i>x</i></r>");
		const QString xslFile = writeFile(QStringLiteral("erp.xsl"), "<xsl:stylesheet version=\"1.0\" xmlns:xsl=\"http://www.w3.org/1999/XSL/Transform\">"
																	 "<xsl:template match=\"/\"><out><xsl:value-of select=\"r/i\"/></out></xsl:template></xsl:stylesheet>");
		open(xmlFile);
		open(xslFile);
		open(xmlFile);
		pluginAction(QStringLiteral("ERP Helper"), QStringLiteral("Workday"))->trigger();
		QWidget* form = nullptr;
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->objectName() == QLatin1String("ERPHelperWorkday") && w->isVisible())
				form = w;
		QVERIFY(form);
		QString boxText;
		answerMessageBox(QMessageBox::Ok, &boxText);
		form->findChild<QPushButton*>(QStringLiteral("transform"))->click();
		QVERIFY2(boxText.isEmpty(), qPrintable(boxText));
		QTRY_VERIFY(text().contains(QStringLiteral("<out>x</out>")));
		form->close();
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void plantUmlViewer()
	{
		if (!loaded("PlantUmlViewer"))
			QSKIP("PlantUmlViewer not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/PlantUmlViewer/PlantUmlViewer.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto widget = reinterpret_cast<void* (*)()>(dlsym(lib, "nplxPlantUmlWidget"));
		auto exportTo = reinterpret_cast<int (*)(const char*)>(dlsym(lib, "nplxPlantUmlExport"));
		auto state = reinterpret_cast<int (*)(int*, int*, char*, int)>(dlsym(lib, "nplxPlantUmlState"));
		QVERIFY(widget && exportTo && state);
		// a fake plantuml command on PATH: diagram 1 has two pages, diagram 2 one; "fail" in the text fails
		const QString bin = _tmp.path() + QStringLiteral("/plantumlbin");
		QDir().mkpath(bin);
		const QStringList sizes{ QStringLiteral("d1p1"), QStringLiteral("d1p2"), QStringLiteral("d2p1") };
		for (int i = 0; i < 3; ++i)
		{
			QImage img(40 + 10 * i, 20, QImage::Format_RGB32);
			img.fill(Qt::red);
			QVERIFY(img.save(bin + QLatin1Char('/') + sizes[i] + QStringLiteral(".png")));
			QFile svg(bin + QLatin1Char('/') + sizes[i] + QStringLiteral(".svg"));
			QVERIFY(svg.open(QIODevice::WriteOnly));
			svg.write("<?xml version=\"1.0\"?><svg xmlns=\"http://www.w3.org/2000/svg\" id=\"" + sizes[i].toLatin1() + "\"><rect/></svg>");
		}
		QFile script(bin + QStringLiteral("/plantuml"));
		QVERIFY(script.open(QIODevice::WriteOnly));
		script.write("#!/bin/sh\n"
					 "d=$(dirname \"$0\"); fmt=png; idx=0\n"
					 "echo \"$@\" > \"$d/args.txt\"\n"
					 "while [ $# -gt 0 ]; do case \"$1\" in -tsvg) fmt=svg;; -pipeimageindex) shift; idx=$1;; esac; shift; done\n"
					 "in=$(cat)\n"
					 "case \"$in\" in *fail*) echo 'Syntax Error? (line 2)' >&2; exit 1;; esac\n"
					 "D='|##|##|<PS>|##|##|'\n"
					 "if [ \"$idx\" = 0 ]; then cat \"$d/d1p1.$fmt\"; echo; echo \"$D\"; cat \"$d/d2p1.$fmt\"; echo; echo \"$D\"; fi\n"
					 "if [ \"$idx\" = 1 ]; then cat \"$d/d1p2.$fmt\"; echo; echo \"$D\"; echo; echo \"$D\"; fi\n"
					 "exit 0\n");
		script.close();
		script.setPermissions(script.permissions() | QFileDevice::ExeOwner);
		const QByteArray oldPath = qgetenv("PATH");
		qputenv("PATH", bin.toUtf8() + ':' + oldPath);
		qputenv("NPLX_PLANTUML_NO_DOWNLOAD", "1");
		const QString file = writeFile(QStringLiteral("seq.puml"), "@startuml\nA -> B\nnewpage\nB -> A\n@enduml\n@startuml\nC -> D\n@enduml\n");
		open(file);
		QAction* refresh = pluginAction(QStringLiteral("PlantUML Viewer"), QStringLiteral("Refresh"));
		QVERIFY(refresh);
		refresh->trigger();
		auto* panel = static_cast<QWidget*>(widget());
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		int diagrams = 0, pages = 0;
		char error[512] = {};
		QCOMPARE(state(&diagrams, &pages, error, sizeof error), 1);
		QCOMPARE(diagrams, 2);
		QCOMPARE(pages, 2);
		QFile args(bin + QStringLiteral("/args.txt"));
		QVERIFY(args.open(QIODevice::ReadOnly));
		const QString a = QString::fromUtf8(args.readAll());
		args.close();
		QVERIFY2(a.contains(QStringLiteral("-pipe -charset UTF-8 -tpng -stdrpt:1 -filedir ") + _tmp.path() + QStringLiteral(" -filename seq.puml -pipedelimitor |##|##|<PS>|##|##| -pipeimageindex 2")), qPrintable(a));
		auto* label = panel->findChild<QScrollArea*>(QStringLiteral("diagram"))->widget();
		QCOMPARE(label->size(), QSize(40, 20));
		auto* next = panel->findChild<QToolButton*>(QStringLiteral("nextPage"));
		QVERIFY(next->isEnabled());
		next->click();
		QCOMPARE(label->size(), QSize(50, 20));
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("selectedPage"))->text(), QStringLiteral("2"));
		QVERIFY(!next->isEnabled());
		pluginAction(QStringLiteral("PlantUML Viewer"), QStringLiteral("Next diagram"))->trigger();
		QCOMPARE(label->size(), QSize(60, 20));
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("selectedDiagram"))->text(), QStringLiteral("2"));
		QVERIFY(!panel->findChild<QToolButton*>(QStringLiteral("previousPage"))->isEnabled());
		pluginAction(QStringLiteral("PlantUML Viewer"), QStringLiteral("Zoom in"))->trigger();
		QCOMPARE(panel->findChild<QLabel*>(QStringLiteral("zoom"))->text(), QStringLiteral("125%"));
		QCOMPARE(label->size(), QSize(75, 25));
		pluginAction(QStringLiteral("PlantUML Viewer"), QStringLiteral("Reset zoom"))->trigger();
		// export: PNG of the shown image, SVG regenerated with metadata and the document
		const QString png = _tmp.path() + QStringLiteral("/out.png");
		QVERIFY(exportTo(png.toUtf8().constData()));
		QCOMPARE(QImage(png).size(), QSize(60, 20));
		const QString svg = _tmp.path() + QStringLiteral("/out.svg");
		QVERIFY(exportTo(svg.toUtf8().constData()));
		QFile s(svg);
		QVERIFY(s.open(QIODevice::ReadOnly));
		const QString sv = QString::fromUtf8(s.readAll());
		QVERIFY2(sv.contains(QStringLiteral("id=\"d2p1\"")) && sv.contains(QStringLiteral("<dc:source>seq.puml</dc:source>"))
				&& sv.contains(QStringLiteral("<puv:diagram>2</puv:diagram>")) && sv.contains(QStringLiteral("<desc>@startuml")),
			qPrintable(sv));
		// a failure: the error shown, the status red
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("@startuml\nfail\n@enduml\n"));
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		refresh->trigger();
		QCOMPARE(state(&diagrams, &pages, error, sizeof error), -1);
		QVERIFY2(QString::fromUtf8(error).contains(QStringLiteral("Syntax Error? (line 2)")), error);
		QTRY_VERIFY(shown.contains(QStringLiteral("Syntax Error")));
		qputenv("PATH", oldPath);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSEALL);
		pluginAction(QStringLiteral("PlantUML Viewer"), QStringLiteral("Preview PlantUML"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
	}

	void virtualTabGroups()
	{
		if (!loaded("VirtualTabGroups"))
			QSKIP("VirtualTabGroups not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/VirtualTabGroups/VirtualTabGroups.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto widget = reinterpret_cast<void* (*)()>(dlsym(lib, "nplxVirtualTabGroupsWidget"));
		auto flush = reinterpret_cast<void (*)()>(dlsym(lib, "nplxVirtualTabGroupsFlush"));
		auto reload = reinterpret_cast<void (*)()>(dlsym(lib, "nplxVirtualTabGroupsReload"));
		QVERIFY(widget && flush && reload);
		_npp->command(IDM_FILE_CLOSEALL);
		QDir().mkpath(_tmp.path() + QStringLiteral("/vtga"));
		QDir().mkpath(_tmp.path() + QStringLiteral("/vtgb"));
		const QString a = writeFile(QStringLiteral("vtga/User.php"), "<?php a\n");
		const QString b = writeFile(QStringLiteral("vtgb/User.php"), "<?php b\n");
		open(a);
		open(b);
		pluginAction(QStringLiteral("Virtual Tab Groups"), QStringLiteral("Show Virtual Tab Groups"))->trigger();
		auto* panel = static_cast<QWidget*>(widget());
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("tree"));
		QVERIFY(tree);
		tree->clear();
		tree->setFocus();
		// Ctrl+Shift+Alt+A: every open file at the root, the second User.php aliased
		QTest::keyClick(tree, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
		for (int i = tree->topLevelItemCount() - 1; i >= 0; --i) // the empty "new 1" CLOSEALL leaves
			if (!tree->topLevelItem(i)->text(0).startsWith(QLatin1String("User")))
				delete tree->topLevelItem(i);
		QCOMPARE(tree->topLevelItemCount(), 2);
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("User.php"));
		QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("User(1).php"));
		QCOMPARE(tree->topLevelItem(1)->toolTip(0), b);
		QTest::keyClick(tree, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier); // no duplicates: only "new 1" again
		QCOMPARE(tree->topLevelItemCount(), 3);
		delete tree->topLevelItem(2);
		// Ctrl+N: a new folder, renamed in place; Ctrl+Shift+A adds the active file into the selected folder
		tree->setCurrentItem(nullptr);
		QTest::keyClick(tree, Qt::Key_N, Qt::ControlModifier);
		QCOMPARE(tree->topLevelItemCount(), 3);
		QTreeWidgetItem* folder = tree->topLevelItem(2);
		QCOMPARE(folder->text(0), QStringLiteral("New Folder"));
		tree->closePersistentEditor(folder);
		folder->setText(0, QStringLiteral("Auth Feature"));
		tree->setCurrentItem(folder);
		QTest::keyClick(tree, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
		QCOMPARE(folder->childCount(), 1);
		QCOMPARE(folder->child(0)->text(0), QStringLiteral("User.php")); // its own folder: no alias
		// Enter on a file switches to it
		tree->setCurrentItem(tree->topLevelItem(0));
		QTest::keyClick(tree, Qt::Key_Return);
		QCOMPARE(QString::fromStdWString(_npp->getCurrentBuffer()->getFullPathName()), a);
		// the state file: upstream's schema
		flush();
		const QString state = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/VirtualTabGroups/state.json");
		QFile f(state);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QJsonObject env = QJsonDocument::fromJson(f.readAll()).object();
		f.close();
		QCOMPARE(env.value(QStringLiteral("schemaVersion")).toInt(), 1);
		const QJsonObject root = env.value(QStringLiteral("root")).toObject();
		QCOMPARE(root.value(QStringLiteral("type")).toString(), QStringLiteral("folder"));
		const QJsonArray children = root.value(QStringLiteral("children")).toArray();
		QCOMPARE(children.size(), 3);
		QCOMPARE(children[1].toObject().value(QStringLiteral("name")).toString(), QStringLiteral("User(1).php"));
		QCOMPARE(children[1].toObject().value(QStringLiteral("path")).toString(), b);
		QCOMPARE(children[2].toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Auth Feature"));
		QCOMPARE(children[2].toObject().value(QStringLiteral("expanded")).toBool(), true);
		QCOMPARE(children[2].toObject().value(QStringLiteral("children")).toArray().size(), 1);
		QCOMPARE(env.value(QStringLiteral("lastSelectedId")).toString(), children[0].toObject().value(QStringLiteral("id")).toString());
		// reloaded the same
		reload();
		QCOMPARE(tree->topLevelItemCount(), 3);
		QCOMPARE(tree->topLevelItem(2)->child(0)->toolTip(0), b);
		QVERIFY(tree->topLevelItem(2)->isExpanded());
		// closing a tab removes its entries (here: both of b)
		open(b);
		_npp->command(IDM_FILE_CLOSE);
		QCOMPARE(tree->topLevelItemCount(), 2);
		QCOMPARE(tree->topLevelItem(1)->childCount(), 0);
		// Delete on a non-empty folder asks; an empty one goes
		tree->setCurrentItem(tree->topLevelItem(1));
		QTest::keyClick(tree, Qt::Key_Delete);
		QCOMPARE(tree->topLevelItemCount(), 1);
		// a corrupt state file: backed up, the tree empty
		flush();
		QVERIFY(f.open(QIODevice::WriteOnly));
		f.write("{ not json");
		f.close();
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		reload();
		QCOMPARE(tree->topLevelItemCount(), 0);
		QTRY_VERIFY(shown.contains(QStringLiteral("backed up")));
		const QStringList backups = QDir(QFileInfo(state).absolutePath()).entryList({ QStringLiteral("state.json.corrupt-*") });
		QCOMPARE(backups.size(), 1);
		QVERIFY(QRegularExpression(QStringLiteral("^state\\.json\\.corrupt-\\d{8}-\\d{6}Z-[a-z0-9]{11}$")).match(backups[0]).hasMatch());
		QFile::remove(QFileInfo(state).absolutePath() + QLatin1Char('/') + backups[0]);
		pluginAction(QStringLiteral("Virtual Tab Groups"), QStringLiteral("Show Virtual Tab Groups"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void draftSync()
	{
		if (!loaded("DraftSync"))
			QSKIP("DraftSync not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/DraftSync/DraftSync.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto restart = reinterpret_cast<void (*)()>(dlsym(lib, "nplxDraftSyncRestart"));
		auto poll = reinterpret_cast<void (*)()>(dlsym(lib, "nplxDraftSyncPoll"));
		auto managed = reinterpret_cast<int (*)(const char*)>(dlsym(lib, "nplxDraftSyncManaged"));
		auto saveNow = reinterpret_cast<void (*)()>(dlsym(lib, "nplxDraftSyncSaveNow"));
		QVERIFY(restart && poll && managed && saveNow);
		_npp->command(IDM_FILE_CLOSEALL);
		const QString sync = _tmp.path() + QStringLiteral("/draftsync");
		QDir().mkpath(sync + QStringLiteral("/.draftsync"));
		auto writeText = [](const QString& path, const QByteArray& data) {
			QFile f(path);
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write(data);
		};
		auto readText = [](const QString& path) {
			QFile f(path);
			return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
		};
		auto meta = [&](const QString& name) { return QJsonDocument::fromJson(readText(sync + QStringLiteral("/.draftsync/") + name + QStringLiteral(".meta.json"))).object(); };
		const QString cfg = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/DraftSync");
		QDir().mkpath(cfg);
		writeText(cfg + QStringLiteral("/DraftSync.ini"), ("[DraftSync]\nSyncFolder=" + sync + "\nMachineId=testbox-0001\nStartupDelaySec=0\nPollIntervalSec=60\n").toUtf8());
		QFile::remove(cfg + QStringLiteral("/DraftSync.dismissed.json"));
		// a note made on another machine opens at start-up
		const QString remote = sync + QStringLiteral("/remote-one.txt");
		writeText(remote, "from the laptop\n");
		writeText(sync + QStringLiteral("/.draftsync/remote-one.meta.json"),
			"{\"name\":\"remote-one\",\"createdBy\":\"laptop-1234\",\"createdAt\":\"x\",\"lastModifiedBy\":\"laptop-1234\",\"lastModifiedAt\":\"x\",\"deleted\":false}");
		writeText(sync + QStringLiteral("/gone.txt"), "deleted note\n");
		writeText(sync + QStringLiteral("/.draftsync/gone.meta.json"), "{\"name\":\"gone\",\"createdBy\":\"laptop-1234\",\"deleted\":true}");
		restart();
		QVERIFY(managed(remote.toUtf8().constData()));
		QVERIFY(!managed((sync + QStringLiteral("/gone.txt")).toUtf8().constData()));
		// New Synced Note: adjective-noun.txt, with its meta
		pluginAction(QStringLiteral("DraftSync"), QStringLiteral("New Synced Note"))->trigger();
		const QString note = QString::fromStdWString(_npp->getCurrentBuffer()->getFullPathName());
		QVERIFY2(QRegularExpression(QStringLiteral("/draftsync/[a-z]+-[a-z]+\\.txt$")).match(note).hasMatch(), qPrintable(note));
		QVERIFY(managed(note.toUtf8().constData()));
		const QString name = QFileInfo(note).completeBaseName();
		QCOMPARE(meta(name).value(QStringLiteral("createdBy")).toString(), QStringLiteral("testbox-0001"));
		// typing, then the auto-save
		sci(SCI_ADDTEXT, 6, reinterpret_cast<sptr_t>("hello\n"));
		saveNow();
		QCOMPARE(readText(note), QByteArray("hello\n"));
		QCOMPARE(meta(name).value(QStringLiteral("lastModifiedBy")).toString(), QStringLiteral("testbox-0001"));
		// a change from another machine to the shown note: reloaded silently
		QTest::qWait(2100); // past the echo window of our own save
		writeText(note, "edited on the laptop\n");
		QJsonObject m = meta(name);
		m[QStringLiteral("lastModifiedBy")] = QStringLiteral("laptop-1234");
		writeText(sync + QStringLiteral("/.draftsync/") + name + QStringLiteral(".meta.json"), QJsonDocument(m).toJson());
		QFile(note).setFileTime(QDateTime::currentDateTime().addSecs(5), QFileDevice::FileModificationTime);
		poll();
		QCOMPARE(text(), QStringLiteral("edited on the laptop\n"));
		// a note appearing remotely opens in the background
		const QString another = sync + QStringLiteral("/remote-two.txt");
		writeText(sync + QStringLiteral("/.draftsync/remote-two.meta.json"), "{\"name\":\"remote-two\",\"createdBy\":\"laptop-1234\",\"lastModifiedBy\":\"laptop-1234\",\"deleted\":false}");
		writeText(another, "second\n");
		poll();
		QVERIFY(managed(another.toUtf8().constData()));
		QCOMPARE(QString::fromStdWString(_npp->getCurrentBuffer()->getFullPathName()), note); // still on the same tab
		// Delete This Note Everywhere
		answerMessageBox(QMessageBox::Yes);
		pluginAction(QStringLiteral("DraftSync"), QStringLiteral("Delete This Note Everywhere"))->trigger();
		QVERIFY(!QFileInfo::exists(note));
		QCOMPARE(meta(name).value(QStringLiteral("deleted")).toBool(), true);
		QVERIFY(!managed(note.toUtf8().constData()));
		// closing a note: Dismiss keeps the file and lists the note as dismissed
		open(remote);
		QTimer::singleShot(0, this, [] {
			std::function<void()> click = [&click] {
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->objectName() == QLatin1String("DraftSyncClose") && w->isVisible())
						for (QAbstractButton* b : static_cast<QMessageBox*>(w)->buttons())
							if (b->text() == QLatin1String("Dismiss"))
								return b->click();
				QTimer::singleShot(20, click);
			};
			click();
		});
		_npp->command(IDM_FILE_CLOSE);
		QVERIFY(QFileInfo::exists(remote));
		QVERIFY(!managed(remote.toUtf8().constData()));
		QVERIFY(readText(cfg + QStringLiteral("/DraftSync.dismissed.json")).contains("\"remote-one\""));
		// Save As outside the folder graduates a note
		open(another);
		const QString graduated = _tmp.path() + QStringLiteral("/graduated.txt");
		const std::wstring w = graduated.toStdWString();
		QVERIFY(_npp->nppMessage(NPPM_SAVECURRENTFILEAS, 0, reinterpret_cast<LPARAM>(w.c_str())));
		QVERIFY(!QFileInfo::exists(another));
		QVERIFY(!managed(graduated.toUtf8().constData()));
		_npp->command(IDM_FILE_CLOSEALL);
		QFile::remove(cfg + QStringLiteral("/DraftSync.ini"));
		restart();
	}

	void nppXmlTreeview()
	{
		if (!loaded("NppXmlTreeview"))
			QSKIP("NppXmlTreeview not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppXmlTreeview/NppXmlTreeview.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto widget = reinterpret_cast<void* (*)()>(dlsym(lib, "nplxXmlTreeviewWidget"));
		QVERIFY(widget);
		const QByteArray xml = "<?xml version=\"1.0\"?>\n<catalog>\n  <book id=\"b1\"><title>Ä</title></book>\n  <book id=\"b2\"/>\n</catalog>\n";
		open(writeFile(QStringLiteral("tree.xml"), xml));
		pluginAction(QStringLiteral("Npp Xml Treeview"), QStringLiteral("Npp XML TreeView"))->trigger();
		auto* panel = static_cast<QWidget*>(widget());
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("tree"));
		QCOMPARE(tree->topLevelItemCount(), 1);
		QTreeWidgetItem* root = tree->topLevelItem(0);
		QCOMPARE(root->text(0), QStringLiteral("catalog"));
		QCOMPARE(root->childCount(), 2);
		QCOMPARE(root->child(0)->child(0)->text(0), QStringLiteral("title"));
		// a click selects the element
		emit tree->itemClicked(root->child(0), 0);
		const QByteArray book = "<book id=\"b1\"><title>Ä</title></book>";
		QCOMPARE(sci(SCI_GETSELECTIONEND) - sci(SCI_GETSELECTIONSTART), book.size());
		QCOMPARE(sci(SCI_GETSELECTIONSTART), xml.indexOf("<book"));
		// the caret selects its element
		sci(SCI_GOTOPOS, xml.indexOf("b2"));
		QTRY_COMPARE(tree->currentItem(), root->child(1));
		// Attribute mode
		auto* attr = panel->findChild<QLineEdit*>(QStringLiteral("attributeName"));
		panel->findChild<QToolButton*>(QStringLiteral("nodeName"))->menu()->actions().at(1)->trigger();
		attr->setText(QStringLiteral("id"));
		root = tree->topLevelItem(0);
		QCOMPARE(root->text(0), QStringLiteral("catalog"));
		QCOMPARE(root->child(1)->text(0), QStringLiteral("b2"));
		// collapse / expand
		panel->findChild<QToolButton*>(QStringLiteral("toggle"))->click();
		QVERIFY(!root->isExpanded());
		panel->findChild<QToolButton*>(QStringLiteral("toggle"))->click();
		QVERIFY(root->isExpanded());
		// an edit making it invalid
		sci(SCI_GOTOPOS, 0);
		sci(SCI_ADDTEXT, 1, reinterpret_cast<sptr_t>("<"));
		QTRY_COMPARE(panel->findChild<QLabel*>(QStringLiteral("status"))->text(), QStringLiteral("Document is not valid."));
		sci(SCI_UNDO);
		QTRY_VERIFY(panel->findChild<QLabel*>(QStringLiteral("status"))->text().isEmpty());
		pluginAction(QStringLiteral("Npp Xml Treeview"), QStringLiteral("Npp XML TreeView"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void troiaLens()
	{
		if (!loaded("TroiaLens"))
			QSKIP("TroiaLens not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/TroiaLens/TroiaLens.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto widget = reinterpret_cast<void* (*)()>(dlsym(lib, "nplxTroiaLensWidget"));
		auto analyzeText = reinterpret_cast<void (*)(const char*, int*)>(dlsym(lib, "nplxTroiaLensAnalyze"));
		QVERIFY(widget && analyzeText);
		QByteArray trace = "TROIA CODE EXECUTION TRACE\n\nLOGIN INFORMATION \nUser Name            : [demo] \n-----------------------------------------------\xE2\x96\x8F\n\n"
						   " \tDLG.SAVE.2 \xE2\x96\x8E\n"
						   " [0 ms]    [DLG.SAVE.2 2] : OBJECT: INTEGER ROWCNT; \n"
						   " [1 ms]    [DLG.SAVE.2 6] : LOOP AT ITEMS BEGIN   : TOTAL 6 ROWS\n";
		for (int i = 1; i <= 6; ++i)
			trace += "\t+ACTIVE ROW: " + QByteArray::number(i) + " at ITEMS\n\t->DB [SELECT PRICE FROM IASPRICE WHERE MATERIAL = 'M-" + QByteArray::number(i)
				+ "']\n [7 ms]    [DLG.SAVE.2 7] : SELECT PRICE FROM IASPRICE WHERE MATERIAL = PMAT\n\t[Number of rows : 1]\n";
		trace += "\t-ENDLOOP\n [300 ms]  [DLG.SAVE.2 9] : CALC();\n\tErrors: something failed\n [0 ms]    [DLG.SAVE.2 10] : RETURN 1 \xE2\x96\x8F\n";
		int r[7] = {};
		analyzeText(trace.constData(), r);
		// statements, scopes, SQL groups, score (100 - 15 N+1 - 3 slow line), repeats, issues, total ms (42 in the loop + 300)
		QCOMPARE(QList<int>(r, r + 7), (QList<int>{ 10, 1, 1, 82, 1, 1, 342 }));
		// a .trace document opens the panel by itself
		const QString file = writeFile(QStringLiteral("run.trace"), trace);
		open(file);
		auto* panel = static_cast<QWidget*>(widget());
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("callTree"));
		QCOMPARE(tree->topLevelItemCount(), 1);
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("DLG.SAVE.2"));
		QCOMPARE(tree->topLevelItem(0)->text(1), QStringLiteral("342 ms"));
		QCOMPARE(panel->findChild<QTreeWidget*>(QStringLiteral("sql"))->topLevelItemCount(), 1);
		QCOMPARE(panel->findChild<QTreeWidget*>(QStringLiteral("sql"))->topLevelItem(0)->text(1), QStringLiteral("6"));
		auto* summary = panel->findChild<QTreeWidget*>(QStringLiteral("summary"));
		QCOMPARE(summary->topLevelItem(0)->text(1), QString::fromUtf8("82 (İyi)"));
		// a row goes to its line
		auto* issues = panel->findChild<QTreeWidget*>(QStringLiteral("issues"));
		QCOMPARE(issues->topLevelItemCount(), 1);
		issues->setCurrentItem(issues->topLevelItem(0));
		const int errorLine = static_cast<int>(trace.left(trace.indexOf("\tErrors:")).count('\n'));
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), errorLine);
		// the caret selects its statement in the call tree
		sci(SCI_GOTOLINE, errorLine - 1);
		QTRY_VERIFY(tree->currentItem() && tree->currentItem()->text(0).startsWith(QStringLiteral("9  CALC();")));
		QVERIFY(panel->findChild<QPlainTextEdit*>(QStringLiteral("detail"))->toPlainText().contains(QStringLiteral("something failed")));
		// another document hides it (it was not opened from the menu)
		open(writeFile(QStringLiteral("plain.txt"), "just text\n"));
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void imgTag()
	{
		if (!loaded("ImgTag"))
			QSKIP("ImgTag not built");
		QDir().mkpath(_tmp.path() + QStringLiteral("/imgtag/img"));
		QImage img(40, 20, QImage::Format_RGB32);
		img.fill(Qt::blue);
		QVERIFY(img.save(_tmp.path() + QStringLiteral("/imgtag/img/logo.png")));
		open(writeFile(QStringLiteral("imgtag/page.html"), ""));
		auto run = [&](const char* item) { pluginAction(QStringLiteral("ImgTag"), QString::fromLatin1(item))->trigger(); };
		// Update Image Size on the selected tag (attributes with spaces kept)
		const QByteArray tag = "<img src=\"img/logo.png\" alt=\"a logo\" width=\"1\" height=\"1\" />";
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>(tag.constData()));
		sci(SCI_SELECTALL);
		run("Update Image Size");
		QCOMPARE(text(), QStringLiteral("<img src=\"img/logo.png\" alt=\"a logo\" width=\"40\" height=\"20\" />"));
		// Resize Image with HTML: width 80, Calculate Height
		sci(SCI_SELECTALL);
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("ImgTagResize") && w->isVisible())
				{
					w->findChild<QSpinBox*>(QStringLiteral("width"))->setValue(80);
					w->findChild<QPushButton*>(QStringLiteral("calculateHeight"))->click();
					static_cast<QDialog*>(w)->accept();
				}
		});
		run("Resize Image");
		QCOMPARE(text(), QStringLiteral("<img src=\"img/logo.png\" alt=\"a logo\" width=\"80\" height=\"40\" />"));
		// Rename Image: the file and the src
		sci(SCI_SELECTALL);
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (auto* d = qobject_cast<QInputDialog*>(w); d && d->isVisible())
				{
					d->setTextValue(QStringLiteral("brand.png"));
					d->accept();
				}
		});
		run("Rename Image");
		QCOMPARE(text(), QStringLiteral("<img src=\"img/brand.png\" alt=\"a logo\" width=\"80\" height=\"40\" />"));
		QVERIFY(QFileInfo::exists(_tmp.path() + QStringLiteral("/imgtag/img/brand.png")));
		// not a tag
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("plain"));
		sci(SCI_SELECTALL);
		QString shown;
		answerMessageBox(QMessageBox::Ok, &shown);
		run("Update Image Size");
		QTRY_COMPARE(shown, QStringLiteral("The selected tag is not an img tag valid!"));
		// Image Gallery: two columns of thumbnails linking to the full images
		QDir().mkpath(_tmp.path() + QStringLiteral("/imgtag/thumbs"));
		QDir().mkpath(_tmp.path() + QStringLiteral("/imgtag/full"));
		for (const char* n : { "a.png", "b.png", "c.png" })
		{
			QVERIFY(img.scaled(10, 5).save(_tmp.path() + QStringLiteral("/imgtag/thumbs/") + QLatin1String(n)));
			QVERIFY(img.save(_tmp.path() + QStringLiteral("/imgtag/full/") + QLatin1String(n)));
		}
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>(""));
		const QString root = _tmp.path() + QStringLiteral("/imgtag");
		QTimer::singleShot(0, this, [root] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("ImgTagGallery") && w->isVisible())
				{
					w->findChild<QLineEdit*>(QStringLiteral("thumbnails"))->setText(root + QStringLiteral("/thumbs"));
					w->findChild<QLineEdit*>(QStringLiteral("fullSizeImages"))->setText(root + QStringLiteral("/full"));
					w->findChild<QSpinBox*>(QStringLiteral("columns"))->setValue(2);
					w->findChild<QLineEdit*>(QStringLiteral("linkRel"))->setText(QStringLiteral("lightbox"));
					static_cast<QDialog*>(w)->accept();
				}
		});
		run("Image Gallery");
		const QString g = text();
		QCOMPARE(g.count(QStringLiteral("<tr>")), 2);
		QVERIFY2(g.contains(QStringLiteral("<td align=\"center\"><a href=\"full/a.png\" rel=\"lightbox\" ><img src=\"thumbs/a.png\" alt=\"\" width=\"10\" height=\"5\" border=\"0\" /></a></td>")), qPrintable(g));
		QVERIFY(g.contains(QStringLiteral("<td>&nbsp;</td>")));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void nppHighlighter()
	{
		if (!loaded("NppHighlighter"))
			QSKIP("NppHighlighter not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppHighlighter/NppHighlighter.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto changed = reinterpret_cast<int (*)(int*, int)>(dlsym(lib, "nplxHighlighterChangedLines"));
		auto highlighted = reinterpret_cast<int (*)(int*, int)>(dlsym(lib, "nplxHighlighterIndicatorLines"));
		QVERIFY(changed && highlighted);
		auto list = [](int (*fn)(int*, int)) {
			int buf[512];
			const int n = fn(buf, 512);
			QList<int> out;
			for (int i = 0; i < std::min(n, 512); ++i)
				out << buf[i];
			return out;
		};
		QByteArray doc;
		for (int i = 1; i <= 300; ++i)
			doc += "line " + QByteArray::number(i) + "\n";
		// loading a file records no changes
		open(writeFile(QStringLiteral("highlighter.txt"), doc));
		auto* v = qobject_cast<QAbstractScrollArea*>(view());
		QVERIFY(v);
		QWidget* panel = v->findChild<QWidget*>(QStringLiteral("NppHighlighterPanel"));
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		QTRY_VERIFY(panel->geometry().left() > v->viewport()->geometry().right());
		QCOMPARE(panel->width(), 14);

		// a selection update makes the editor ready, then edits are recorded
		sci(SCI_GOTOLINE, 3);
		QTest::qWait(100);
		QCOMPARE(list(changed), QList<int>());
		sci(SCI_INSERTTEXT, sci(SCI_POSITIONFROMLINE, 4), reinterpret_cast<sptr_t>("x"));
		QCOMPARE(list(changed), QList<int>({4}));
		sci(SCI_INSERTTEXT, sci(SCI_POSITIONFROMLINE, 20), reinterpret_cast<sptr_t>("y"));
		// two new lines before line 10: line 20 moves to 22
		sci(SCI_INSERTTEXT, sci(SCI_POSITIONFROMLINE, 10), reinterpret_cast<sptr_t>("a\nb\n"));
		QCOMPARE(list(changed), QList<int>({4, 10, 11, 12, 22}));
		// delete them again
		sci(SCI_DELETERANGE, sci(SCI_POSITIONFROMLINE, 10), 4);
		QCOMPARE(list(changed), QList<int>({4, 10, 20}));

		// a line with an indicator
		sci(SCI_SETINDICATORCURRENT, 8);
		sci(SCI_INDICATORFILLRANGE, sci(SCI_POSITIONFROMLINE, 50), 3);
		QVERIFY(list(highlighted).contains(50));
		sci(SCI_INDICATORCLEARRANGE, 0, sci(SCI_GETLENGTH));

		// a double click on the panel scrolls there
		sci(SCI_SETFIRSTVISIBLELINE, 0);
		QTest::mouseDClick(panel, Qt::LeftButton, {}, QPoint(7, panel->height() - 20));
		QTRY_VERIFY(sci(SCI_GETFIRSTVISIBLELINE) > 150);
		QVERIFY(!panel->grab().isNull());
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		QCOMPARE(list(changed), QList<int>());
	}

	void codeStats()
	{
		if (!loaded("CodeStats"))
			QSKIP("CodeStats not built");
		void* lib = dlopen(NPLX_PORTS_DIR "/CodeStats/CodeStats.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto state = reinterpret_cast<const char* (*)()>(dlsym(lib, "nplxCodeStatsState"));
		auto processNow = reinterpret_cast<void (*)()>(dlsym(lib, "nplxCodeStatsProcessNow"));
		QVERIFY(state && processNow);
		auto json = [&] { return QJsonDocument::fromJson(QByteArray(state())).object(); };
		processNow(); // whatever the earlier tests typed goes to the dead URL and stays queued
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());

		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		QList<QByteArray> requests;
		QByteArray status = "200 OK";
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* sock = server.nextPendingConnection();
			auto* buf = new QByteArray;
			connect(sock, &QObject::destroyed, [buf] { delete buf; });
			connect(sock, &QTcpSocket::readyRead, sock, [sock, buf, &requests, &status] {
				*buf += sock->readAll();
				const qsizetype headEnd = buf->indexOf("\r\n\r\n");
				if (headEnd < 0)
					return;
				const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("Content-Length: (\\d+)"), QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(*buf));
				if (m.hasMatch() && buf->size() < headEnd + 4 + m.captured(1).toInt())
					return;
				requests << *buf;
				const QByteArray body = status.startsWith("200") ? QByteArray("{\"ok\":\"Great success!\"}") : QByteArray("{\"error\":\"nope\"}");
				sock->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size())
					+ "\r\nConnection: close\r\n\r\n" + body);
				sock->disconnectFromHost();
			});
		});
		const QString url = QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort());

		// the settings: a new API URL asks first (answered Yes)
		bool sawDialog = false;
		QTimer::singleShot(0, this, [&] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("CodeStatsSettings") && w->isVisible())
				{
					sawDialog = true;
					QCOMPARE(w->findChild<QLineEdit*>(QStringLiteral("apiKey"))->text(), QStringLiteral("token-1"));
					QVERIFY(w->findChild<QLabel*>(QStringLiteral("detectionOrder"))->text().startsWith(QLatin1String("Detection order: file extension mapping, lexer language")));
					w->findChild<QLineEdit*>(QStringLiteral("apiUrl"))->setText(url);
					w->findChild<QLineEdit*>(QStringLiteral("apiKey"))->setText(QStringLiteral("token-2"));
					answerMessageBox(QMessageBox::Yes);
					w->findChild<QPushButton*>(QStringLiteral("save"))->click();
					return;
				}
		});
		// the earlier tests' API URL is a custom one already, so the question comes only when it was the default: clear it first
		{
			QFile ini(conf + QStringLiteral("/CodeStats.ini"));
			QVERIFY(ini.open(QIODevice::WriteOnly));
			ini.write("[settings]\napi_key=token-1\napi_url=\n");
		}
		pluginAction(QStringLiteral("Code::Stats"), QStringLiteral("Code::Stats settings"))->trigger();
		QVERIFY(sawDialog);
		{
			QFile ini(conf + QStringLiteral("/CodeStats.ini"));
			QVERIFY(ini.open(QIODevice::ReadOnly));
			const QByteArray saved = ini.readAll();
			QVERIFY2(saved.contains("api_key=token-2") && saved.contains("api_url=" + url.toUtf8()) && saved.contains("use_extension_mapping=true")
				&& saved.contains("priority=0") && saved.contains("guid="), saved.constData());
		}

		// the earlier tests' pulses go to the server now
		processNow();
		QTRY_VERIFY(json().value(QStringLiteral("queue")).toArray().isEmpty() && !json().value(QStringLiteral("sending")).toBool());
		requests.clear();

		// typing in a Python file: 1 XP a character, deletions count too
		open(writeFile(QStringLiteral("stats.py"), "x = 1\n"));
		sci(SCI_DOCUMENTEND);
		_npp->activateWindow();
		view()->setFocus();
		QWidget* w = QApplication::focusWidget() ? QApplication::focusWidget() : static_cast<QWidget*>(view());
		QTest::keyClicks(w, QStringLiteral("abc"));
		sci(SCI_DELETERANGE, 0, 1);
		QJsonObject st = json();
		QCOMPARE(st.value(QStringLiteral("count")).toInt(), 4);
		const QJsonArray xps = st.value(QStringLiteral("current")).toObject().value(QStringLiteral("xps")).toArray();
		QCOMPARE(xps.size(), 1);
		QCOMPARE(xps[0].toObject().value(QStringLiteral("language")).toString(), QStringLiteral("python")); // upstream extension_mapping.json: "py": "python"
		QCOMPARE(xps[0].toObject().value(QStringLiteral("xp")).toInt(), 4);

		processNow();
		QTRY_COMPARE(requests.size(), 1);
		const QByteArray req = requests[0];
		QVERIFY2(req.startsWith("POST /api/my/pulses HTTP/1.1\r\n"), req.constData());
		QVERIFY2(req.toLower().contains("x-api-token: token-2\r\n"), req.constData());
		QVERIFY(req.contains("code-stats-notepadpp/1.1.1"));
		const QJsonObject pulse = QJsonDocument::fromJson(req.mid(req.indexOf("\r\n\r\n") + 4)).object();
		QVERIFY(QRegularExpression(QStringLiteral("^\\d{4}-\\d\\d-\\d\\dT\\d\\d:\\d\\d:\\d\\d[+-]\\d\\d:\\d\\d$")).match(pulse.value(QStringLiteral("coded_at")).toString()).hasMatch());
		QCOMPARE(pulse.value(QStringLiteral("xps")).toArray(), xps);
		QTRY_VERIFY(json().value(QStringLiteral("queue")).toArray().isEmpty());
		QCOMPARE(json().value(QStringLiteral("count")).toInt(), 0);

		// a failed pulse stays queued
		status = "500 Internal Server Error";
		QTest::keyClicks(w, QStringLiteral("d"));
		processNow();
		QTRY_COMPARE(requests.size(), 2);
		QTRY_VERIFY(!json().value(QStringLiteral("sending")).toBool());
		QCOMPARE(json().value(QStringLiteral("queue")).toArray().size(), 1);
		status = "200 OK";
		processNow();
		QTRY_COMPARE(requests.size(), 3);
		QTRY_VERIFY(json().value(QStringLiteral("queue")).toArray().isEmpty());

		// put the dead URL back for the other tests
		QFile ini(conf + QStringLiteral("/CodeStats.ini"));
		QVERIFY(ini.open(QIODevice::WriteOnly));
		ini.write("[settings]\napi_key=token-1\napi_url=http://127.0.0.1:9/api/\n");
		ini.close();
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("CodeStatsSettings") && w->isVisible())
					w->findChild<QPushButton*>(QStringLiteral("save"))->click();
		});
		pluginAction(QStringLiteral("Code::Stats"), QStringLiteral("Code::Stats settings"))->trigger();
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void folderpad()
	{
		if (!loaded("folderpad++"))
			QSKIP("folderpad++ not built");
		const QString plugin = QStringLiteral("folderpad++");
		QAction* toggle = pluginAction(plugin, QStringLiteral("Show / Hide panel | 显示 / 隐藏面板"));
		QVERIFY(!toggle->isChecked());
		toggle->trigger();
		QVERIFY(toggle->isChecked());
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("folderpadPanel"));
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		auto* tabs = panel->findChild<QTabBar*>(QStringLiteral("folderpadTabs"));
		auto* files = panel->findChild<QListWidget*>(QStringLiteral("folderpadFiles"));
		QVERIFY(tabs && files);
		auto tabTexts = [&] {
			QStringList out;
			for (int i = 0; i < tabs->count(); ++i)
				out << tabs->tabText(i);
			return out;
		};
		auto rowTexts = [&] {
			QStringList out;
			for (int i = 0; i < files->count(); ++i)
				out << files->item(i)->text();
			return out;
		};
		_npp->command(IDM_FILE_CLOSEALL);
		QDir().mkpath(_tmp.path() + QStringLiteral("/fp/a/sub"));
		QDir().mkpath(_tmp.path() + QStringLiteral("/fp/b"));
		const QString x = writeFile(QStringLiteral("fp/a/x.txt"), "x");
		const QString y = writeFile(QStringLiteral("fp/a/sub/y.txt"), "y");
		const QString z = writeFile(QStringLiteral("fp/b/z.txt"), "z");
		open(x);
		open(y);
		open(z);
		QTRY_COMPARE(tabTexts(), QStringList({QStringLiteral("Other (3)"), QStringLiteral("Unsaved (0)")}));

		// add folder a: x and sub/y go there, the tab of the current file (z: Other) stays selected
		qputenv("NPLX_FOLDERPAD_PICK", (_tmp.path() + QStringLiteral("/fp/a/")).toUtf8());
		pluginAction(plugin, QStringLiteral("Add folder... | 添加文件夹…"))->trigger();
		QTRY_COMPARE(tabTexts(), QStringList({QStringLiteral("a (2)"), QStringLiteral("Other (1)"), QStringLiteral("Unsaved (0)")}));
		QCOMPARE(tabs->currentIndex(), 0); // the added folder's tab
		QCOMPARE(rowTexts(), QStringList({QStringLiteral("x.txt"), QStringLiteral("sub/y.txt")}));
		// a deeper folder takes sub/y
		qputenv("NPLX_FOLDERPAD_PICK", (_tmp.path() + QStringLiteral("/fp/a/sub")).toUtf8());
		pluginAction(plugin, QStringLiteral("Add folder... | 添加文件夹…"))->trigger();
		QTRY_COMPARE(tabTexts(), QStringList({QStringLiteral("a (1)"), QStringLiteral("sub (1)"), QStringLiteral("Other (1)"), QStringLiteral("Unsaved (0)")}));
		qunsetenv("NPLX_FOLDERPAD_PICK");

		// a click on a row activates its document
		tabs->setCurrentIndex(0); // restores the tab's document: x
		QTRY_COMPARE(currentPath(), x);
		tabs->setCurrentIndex(2);
		QTRY_COMPARE(currentPath(), z);
		tabs->setCurrentIndex(0);
		QTRY_COMPARE(currentPath(), x);
		// the active document's tab follows
		open(y);
		QTRY_COMPARE(tabs->currentIndex(), 1);
		QCOMPARE(rowTexts(), QStringList({QStringLiteral("y.txt")}));

		// a new document goes to Unsaved
		_npp->command(IDM_FILE_NEW);
		QTRY_COMPARE(tabs->currentIndex(), 3);
		QCOMPARE(tabTexts().last(), QStringLiteral("Unsaved (1)"));
		QCOMPARE(files->count(), 1);

		// a right click on a row closes the document
		tabs->setCurrentIndex(2);
		QTRY_COMPARE(rowTexts(), QStringList({QDir::cleanPath(z)}));
		const QRect r = files->visualItemRect(files->item(0));
		QTest::mouseClick(files->viewport(), Qt::RightButton, {}, r.center());
		QTRY_COMPARE(tabTexts().at(2), QStringLiteral("Other (0)"));
		QTRY_VERIFY(tabs->currentIndex() != 2); // the next active document's tab
		tabs->setCurrentIndex(2);
		QTRY_VERIFY(panel->findChild<QLabel*>(QStringLiteral("folderpadEmpty"))->isVisible());

		// Remove tab: sub's file goes back to a
		tabs->setCurrentIndex(1);
		panel->findChild<QPushButton*>(QStringLiteral("folderpadRemove"))->click();
		QTRY_COMPARE(tabTexts().first(), QStringLiteral("a (2)"));
		{
			const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
			QFile ini(conf + QStringLiteral("/folderpad++.ini"));
			QVERIFY(ini.open(QIODevice::ReadOnly));
			const QByteArray saved = ini.readAll();
			QVERIFY2(saved.contains("Count=1") && saved.contains("0=" + QDir::cleanPath(_tmp.path() + QStringLiteral("/fp/a")).toUtf8()) && saved.contains("Visible=1"), saved.constData());
		}
		panel->findChild<QPushButton*>(QStringLiteral("folderpadRemove"))->click(); // folder a too
		QTRY_COMPARE(tabTexts().first(), QStringLiteral("Other (2)"));

		// the settings: Chinese labels
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("folderpadSettings") && w->isVisible())
				{
					w->findChild<QComboBox*>(QStringLiteral("language"))->setCurrentIndex(2);
					w->findChild<QPushButton*>(QStringLiteral("ok"))->click();
				}
		});
		pluginAction(plugin, QStringLiteral("Settings... | 设置…"))->trigger();
		QCOMPARE(panel->findChild<QPushButton*>(QStringLiteral("folderpadAdd"))->text(), QStringLiteral("添加文件夹…"));
		QTRY_COMPARE(tabTexts().first(), QStringLiteral("其它 (2)"));
		QTimer::singleShot(0, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("folderpadSettings") && w->isVisible())
				{
					w->findChild<QComboBox*>(QStringLiteral("language"))->setCurrentIndex(1);
					w->findChild<QPushButton*>(QStringLiteral("ok"))->click();
				}
		});
		pluginAction(plugin, QStringLiteral("Settings... | 设置…"))->trigger();
		QCOMPARE(panel->findChild<QPushButton*>(QStringLiteral("folderpadAdd"))->text(), QStringLiteral("Add folder..."));

		toggle->trigger();
		QVERIFY(!toggle->isChecked());
		QTRY_VERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void toolBucket()
	{
		if (!loaded("ToolBucket"))
			QSKIP("ToolBucket not built");
		const QString plugin = QStringLiteral("ToolBucket");
		sci(SCI_SETEOLMODE, SC_EOL_LF);

		// hashes and Base 64 on the selection
		newDocument("abc");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		selectAll();
		pluginAction(plugin, QStringLiteral("Compute MD5 hash"))->trigger();
		QCOMPARE(text(), QStringLiteral("900150983CD24FB0D6963F7D28E17F72"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("abc"));
		selectAll();
		pluginAction(plugin, QStringLiteral("Compute SHA1 hash"))->trigger();
		QCOMPARE(text(), QStringLiteral("A9993E364706816ABA3E25717850C26C9CD0D89D"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("h\xC3\xA9llo"));
		sci(SCI_SETSEL, 0, 0); // nothing selected: the whole text, inserted at the caret (as upstream)
		pluginAction(plugin, QStringLiteral("Base 64 encode"))->trigger();
		QCOMPARE(text(), QString::fromUtf8("aMOpbGxvh\xC3\xA9llo"));
		sci(SCI_SETSEL, 0, 8);
		pluginAction(plugin, QStringLiteral("Base 64 decode"))->trigger();
		QCOMPARE(text(), QString::fromUtf8("h\xC3\xA9lloh\xC3\xA9llo"));
		selectAll();
		QString msg;
		answerMessageBox(QMessageBox::Ok, &msg);
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("not base64!"));
		selectAll();
		pluginAction(plugin, QStringLiteral("Base 64 decode"))->trigger();
		QTRY_VERIFY(msg.contains(QLatin1String("not a valid Base-64")));
		QCOMPARE(text(), QStringLiteral("not base64!"));

		// Lorem Ipsum
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		pluginAction(plugin, QStringLiteral("Generate Lorem Ipsum"))->trigger();
		QVERIFY(text().startsWith(QLatin1String("Lorem ipsum dolor sit amet")));
		QVERIFY(text().endsWith(QLatin1String("id est laborum.")));

		// GUIDs: 2, uppercase with braces and no hyphens
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		bool sawGuids = false;
		QTimer::singleShot(0, this, [&] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("ToolBucketGuids") && w->isVisible())
				{
					sawGuids = true;
					QVERIFY(w->findChild<QCheckBox*>(QStringLiteral("hyphens"))->isChecked());
					w->findChild<QSpinBox*>(QStringLiteral("howMany"))->setValue(2);
					w->findChild<QCheckBox*>(QStringLiteral("uppercase"))->setChecked(true);
					w->findChild<QCheckBox*>(QStringLiteral("braces"))->setChecked(true);
					w->findChild<QCheckBox*>(QStringLiteral("hyphens"))->setChecked(false);
					w->findChild<QPushButton*>(QStringLiteral("generate"))->click();
					return;
				}
		});
		pluginAction(plugin, QStringLiteral("Generate GUID"))->trigger();
		QVERIFY(sawGuids);
		QVERIFY2(QRegularExpression(QStringLiteral("^\\{[0-9A-F]{32}\\}\n\\{[0-9A-F]{32}\\}$")).match(text()).hasMatch(), qPrintable(text()));

		// indentation: 2-space indents converted to tabs of 4
		newDocument("a\n    b\n        c\n");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		QTimer::singleShot(0, this, [&] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("ToolBucketIndentation") && w->isVisible())
				{
					w->findChild<QLineEdit*>(QStringLiteral("tabSize"))->setText(QStringLiteral("4"));
					w->findChild<QLineEdit*>(QStringLiteral("indentSize"))->setText(QStringLiteral("4"));
					w->findChild<QCheckBox*>(QStringLiteral("useTabs"))->setChecked(true);
					w->findChild<QPushButton*>(QStringLiteral("convert"))->click();
					return;
				}
		});
		pluginAction(plugin, QStringLiteral("Change indentation settings"))->trigger();
		QCOMPARE(text(), QStringLiteral("a\n\tb\n\t\tc\n"));
		QCOMPARE(sci(SCI_GETTABWIDTH), LRESULT(4));
		QCOMPARE(sci(SCI_GETUSETABS), LRESULT(1));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("a\n    b\n        c\n")); // one undo action

		// multiline find and replace
		newDocument("one foo\nbar two\nFoo\nbar foo\nbar\n");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		sci(SCI_SETSEL, 4, 7); // "foo": the find text
		pluginAction(plugin, QStringLiteral("Multiline find and replace"))->trigger();
		QWidget* win = nullptr;
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->objectName() == QLatin1String("ToolBucketFindReplace"))
				win = w;
		QVERIFY(win);
		QTRY_VERIFY(win->isVisible());
		auto* find = win->findChild<QPlainTextEdit*>(QStringLiteral("findText"));
		auto* replace = win->findChild<QPlainTextEdit*>(QStringLiteral("replaceText"));
		auto* searchIn = win->findChild<QComboBox*>(QStringLiteral("searchIn"));
		QCOMPARE(find->toPlainText(), QStringLiteral("foo"));
		QCOMPARE(searchIn->currentIndex(), 1); // Current Document
		find->setPlainText(QStringLiteral("foo\nbar"));
		answerMessageBox(QMessageBox::Ok, &msg);
		win->findChild<QPushButton*>(QStringLiteral("count"))->click();
		QCOMPARE(msg, QStringLiteral("3 matches found")); // case insensitive: "Foo\nbar" too
		win->findChild<QCheckBox*>(QStringLiteral("matchCase"))->setChecked(true);
		win->findChild<QCheckBox*>(QStringLiteral("searchFromBegining"))->setChecked(true);
		win->findChild<QPushButton*>(QStringLiteral("findNext"))->click();
		QCOMPARE(sci(SCI_GETSELECTIONSTART), LRESULT(4));
		QCOMPARE(sci(SCI_GETSELECTIONEND), LRESULT(11));
		QVERIFY(!win->findChild<QCheckBox*>(QStringLiteral("searchFromBegining"))->isChecked());
		// Find All: bookmarks and find marks
		answerMessageBox(QMessageBox::Ok, &msg);
		win->findChild<QPushButton*>(QStringLiteral("findAll"))->click();
		QCOMPARE(msg, QStringLiteral("2 matches found"));
		QVERIFY(sci(SCI_MARKERGET, 0) & (1 << 20));
		QVERIFY(!(sci(SCI_MARKERGET, 2) & (1 << 20)));
		QVERIFY(sci(SCI_MARKERGET, 3) & (1 << 20));
		QVERIFY(sci(SCI_INDICATORALLONFOR, 5) & (1u << 31));
		pluginAction(plugin, QStringLiteral("Clear find all"))->trigger();
		QVERIFY(!(sci(SCI_MARKERGET, 0) & (1 << 20)));
		QVERIFY(!(sci(SCI_INDICATORALLONFOR, 5) & (1u << 31)));
		// Replace All, a multi-line replace text
		replace->setPlainText(QStringLiteral("X\nY"));
		answerMessageBox(QMessageBox::Ok, &msg);
		win->findChild<QPushButton*>(QStringLiteral("replaceAll"))->click();
		QCOMPARE(msg, QStringLiteral("2 matches replaced"));
		QCOMPARE(text(), QStringLiteral("one X\nY two\nFoo\nbar X\nY\n"));
		// regular expressions: no Find All / Count
		win->findChild<QCheckBox*>(QStringLiteral("useRegularExpression"))->setChecked(true);
		QVERIFY(!win->findChild<QPushButton*>(QStringLiteral("count"))->isEnabled());
		win->findChild<QCheckBox*>(QStringLiteral("useRegularExpression"))->setChecked(false);
		// in the selection: "No text selected", then a scope
		searchIn->setCurrentIndex(0);
		sci(SCI_SETSEL, 0, 0);
		answerMessageBox(QMessageBox::Ok, &msg);
		win->findChild<QPushButton*>(QStringLiteral("replaceAll"))->click();
		QCOMPARE(msg, QStringLiteral("No text selected"));
		find->setPlainText(QStringLiteral("o"));
		replace->setPlainText(QStringLiteral("0"));
		sci(SCI_SETSEL, 0, 3); // "one"
		answerMessageBox(QMessageBox::Ok, &msg);
		win->findChild<QPushButton*>(QStringLiteral("replaceAll"))->click();
		QCOMPARE(msg, QStringLiteral("1 matches replaced"));
		QCOMPARE(text(), QStringLiteral("0ne X\nY two\nFoo\nbar X\nY\n"));
		// all open documents
		newDocument("o o\n");
		searchIn->setCurrentIndex(2);
		answerMessageBox(QMessageBox::Ok, &msg);
		win->findChild<QPushButton*>(QStringLiteral("count"))->click();
		bool ok = false;
		QVERIFY(msg.endsWith(QLatin1String(" matches found")));
		QVERIFY(msg.section(QLatin1Char(' '), 0, 0).toInt(&ok) >= 4 && ok); // this document's 2, the other's "two" and "Foo"... at least
		win->findChild<QPushButton*>(QStringLiteral("close"))->click();
		QVERIFY(!win->isVisible());

		// the settings: upstream's ini sections and keys
		void* so = dlopen(NPLX_PORTS_DIR "/ToolBucket/ToolBucket.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(so);
		auto save = reinterpret_cast<void (*)()>(dlsym(so, "nplxToolBucketSave"));
		QVERIFY(save);
		save();
		dlclose(so);
		QFile ini(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppToolBucket.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QString iniText = QString::fromUtf8(ini.readAll());
		QVERIFY2(iniText.contains(QLatin1String("ShowTabBarIcons=True")), qPrintable(iniText));
		QVERIFY(iniText.contains(QLatin1String("MatchCase=True")));
		QVERIFY(iniText.contains(QLatin1String("SearchIn=OpenDocuments")));
		QVERIFY(iniText.contains(QLatin1String("FindHistory=[\"o\",\"foo\\nbar\"]")));
		QVERIFY(iniText.contains(QLatin1String("HowMany=2")));
		QVERIFY(iniText.contains(QLatin1String("IncludeHyphens=False")));
	}

	void nppMenuSearch()
	{
		if (!loaded("NppMenuSearch"))
			QSKIP("NppMenuSearch not built");
		const QString plugin = QStringLiteral("NppMenuSearch");
		auto* toolbar = _npp->findChild<QWidget*>(QStringLiteral("NppMenuSearchToolbar"));
		QVERIFY(toolbar);
		auto* field = toolbar->findChild<QLineEdit*>(QStringLiteral("NppMenuSearchField"));
		QVERIFY(field);
		QVERIFY2(field->placeholderText().startsWith(QLatin1String("Search Notepad++")), qPrintable(field->placeholderText()));
		QAction* repeat = pluginAction(plugin, QStringLiteral("Repeat previous command"));
		QVERIFY(!repeat->isEnabled());

		auto results = [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("NppMenuSearchResults"))
					return w;
			return static_cast<QWidget*>(nullptr);
		};
		auto rows = [&] {
			QStringList out;
			auto* list = results()->findChild<QListWidget*>(QStringLiteral("NppMenuSearchList"));
			for (int i = 0; i < list->count(); ++i)
				out << ((list->item(i)->flags() & Qt::ItemIsSelectable) ? QStringLiteral("  ") : QString()) + list->item(i)->text();
			return out;
		};
		auto current = [&] { return results()->findChild<QListWidget*>(QStringLiteral("NppMenuSearchList"))->currentItem()->text(); };

		// a menu command: Ctrl+F1 selects the field
		newDocument("one two\nthree\n");
		pluginAction(plugin, QStringLiteral("Menu Search..."))->trigger();
		field->setText(QStringLiteral("select all"));
		QVERIFY(results());
		QTRY_VERIFY(results()->isVisible());
		QVERIFY2(current().startsWith(QString::fromUtf8("Edit \xE2\x86\x92 Select All")), qPrintable(rows().join(QLatin1Char('\n'))));
		QCOMPARE(current(), QString::fromUtf8("Edit \xE2\x86\x92 Select All (Ctrl+A)"));
		QVERIFY(rows().first().startsWith(QLatin1String("Menu (")));
		QVERIFY(results()->findChild<QLabel*>(QStringLiteral("NppMenuSearchHelp"))->text().contains(QLatin1String("TAB switches groups")));
		QTest::keyClick(field, Qt::Key_Return);
		QVERIFY(!results()->isVisible());
		QVERIFY(field->text().isEmpty());
		QCOMPARE(sci(SCI_GETSELECTIONSTART), LRESULT(0));
		QCOMPARE(sci(SCI_GETSELECTIONEND), sci(SCI_GETLENGTH));
		// Repeat previous command names it
		QVERIFY(repeat->isEnabled());
		QVERIFY2(repeat->text().contains(QLatin1String("Select All")), qPrintable(repeat->text()));
		sci(SCI_SETSEL, 0, 0);
		repeat->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONEND), sci(SCI_GETLENGTH));

		// Recently Used first; Esc abandons
		field->setFocus();
		field->setText(QStringLiteral("select"));
		QTRY_VERIFY(results()->isVisible());
		QCOMPARE(rows().first(), QStringLiteral("Recently Used"));
		QVERIFY(rows().at(1).contains(QLatin1String("Select All")));
		QTest::keyClick(field, Qt::Key_Escape);
		QVERIFY(!results()->isVisible());

		// open files: TAB to the group, Enter activates the tab
		const QString target = writeFile(QStringLiteral("menusearch-target.txt"), "target\n");
		open(target);
		newDocument("other\n");
		field->setFocus();
		field->setText(QStringLiteral("menusearch-tar"));
		QTRY_VERIFY(results()->isVisible());
		QVERIFY2(rows().contains(QStringLiteral("Open Files (1)")), qPrintable(rows().join(QLatin1Char('\n'))));
		if (!current().startsWith(QLatin1String("menusearch-target.txt")))
			QTest::keyClick(field, Qt::Key_Tab);
		QCOMPARE(current(), QStringLiteral("menusearch-target.txt"));
		QTest::keyClick(field, Qt::Key_Return);
		QCOMPARE(currentPath(), target);

		// Ctrl+Backspace removes the previous word
		field->setFocus();
		field->setText(QStringLiteral("foo bar"));
		field->setCursorPosition(7);
		QTest::keyClick(field, Qt::Key_Backspace, Qt::ControlModifier);
		QCOMPARE(field->text(), QStringLiteral("foo"));
		// a second Ctrl+F1 shows all results (no help line)
		field->setText(QStringLiteral("e"));
		QTRY_VERIFY(results()->isVisible());
		const qsizetype few = rows().size();
		pluginAction(plugin, QStringLiteral("Menu Search..."))->trigger();
		QVERIFY(results()->findChild<QLabel*>(QStringLiteral("NppMenuSearchHelp"))->isHidden());
		QVERIFY(rows().size() > few);
		QTest::keyClick(field, Qt::Key_Escape);

		// a Preferences option: the page opens at the control
		field->setFocus();
		field->setText(QStringLiteral("smart highlighting enable"));
		QTRY_VERIFY(results()->isVisible());
		QVERIFY2(rows().join(QLatin1Char('\n')).contains(QString::fromUtf8("Highlighting \xE2\x86\x92 Smart Highlighting \xE2\x86\x92 Enable")), qPrintable(rows().join(QLatin1Char('\n'))));
		while (!current().contains(QString::fromUtf8("Smart Highlighting \xE2\x86\x92 Enable")))
			QTest::keyClick(field, Qt::Key_Down);
		auto* prefs = _npp->findChild<QWidget*>(QStringLiteral("PreferenceDlg"));
		QVERIFY(prefs); // created hidden for the index
		QTest::keyClick(field, Qt::Key_Return);
		QTRY_VERIFY(prefs->isVisible());
		QWidget* focus = nullptr;
		for (QWidget* w : prefs->findChildren<QWidget*>())
			if (w->property("rcId").toInt() == 6326) // IDC_CHECK_ENABLSMARTHILITE
				focus = w;
		QVERIFY(focus);
		QTRY_VERIFY(focus->isVisible());
		prefs->hide();

		// the settings: upstream's NppMenuSearch.xml
		void* so = dlopen(NPLX_PORTS_DIR "/NppMenuSearch/NppMenuSearch.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(so);
		auto save = reinterpret_cast<void (*)()>(dlsym(so, "nplxMenuSearchSave"));
		QVERIFY(save);
		save();
		dlclose(so);
		QFile xml(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppMenuSearch.xml"));
		QVERIFY(xml.open(QIODevice::ReadOnly));
		const QString xmlText = QString::fromUtf8(xml.readAll());
		QVERIFY2(xmlText.contains(QStringLiteral("<Item id=\"%1\" pageIdx=\"0\"/>").arg(IDM_EDIT_SELECTALL)), qPrintable(xmlText));
		QVERIFY(xmlText.contains(QLatin1String("pageIdx=\"")));
		QVERIFY(xmlText.contains(QLatin1String("<FixedToolbarWidth value=\"0\"/>")));

		// Change Shortcut...: the Shortcut Mapper at the command's row (Select All is a Scintilla command there)
		field->setFocus();
		field->setText(QStringLiteral("begin/end select"));
		QTRY_VERIFY(results()->isVisible());
		QCOMPARE(rows().first(), QStringLiteral("Recently Used")); // "Select All" matches too
		QTest::keyClick(field, Qt::Key_Tab); // the Menu group
		QCOMPARE(current(), QString::fromUtf8("Edit \xE2\x86\x92 Begin/End Select (Ctrl+Shift+B)"));
		QString selectedRow;
		bool chose = false;
		auto* poll = new QTimer(this);
		poll->setObjectName(QStringLiteral("answerMessageBox")); // deleted at cleanup
		poll->setInterval(20);
		connect(poll, &QTimer::timeout, this, [&] {
			if (!chose)
				if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()); menu && menu->objectName() == QLatin1String("NppMenuSearchContextMenu"))
					for (QAction* a : menu->actions())
						if (a->text() == QLatin1String("Change &Shortcut..."))
						{
							chose = true;
							menu->setActiveAction(a);
							QTest::keyClick(menu, Qt::Key_Return);
							return;
						}
			QWidget* modal = QApplication::activeModalWidget();
			auto* grid = modal ? modal->findChild<QTableWidget*>(QStringLiteral("shortcutGrid")) : nullptr;
			static int ticks = 0;
			if (grid && grid->currentItem() && (grid->currentRow() > 0 || ++ticks > 50))
			{
				selectedRow = grid->item(grid->currentRow(), 0)->text();
				poll->stop();
				qobject_cast<QDialog*>(grid->window())->reject();
			}
		});
		poll->start();
		QTest::keyClick(field, Qt::Key_Menu);
		QTRY_VERIFY(chose);
		QTRY_VERIFY2(!selectedRow.isEmpty(), "no Shortcut Mapper row");
		QCOMPARE(QString(selectedRow).remove(QLatin1Char('&')), QStringLiteral("Begin/End Select"));

		// Clear "Recently Used" List
		pluginAction(plugin, QString::fromUtf8("Clear \xE2\x80\x9CRecently Used\xE2\x80\x9D List"))->trigger();
		QVERIFY(!repeat->isEnabled());
		QCOMPARE(repeat->text().section(QLatin1Char('\t'), 0, 0), QStringLiteral("Repeat previous command"));
	}

	void nppTranslatePanel()
	{
		if (!loaded("NppTranslatePanel"))
			QSKIP("NppTranslatePanel not built");
		const QString plugin = QStringLiteral("NppTranslatePanel");
		void* lib = dlopen(NPLX_PORTS_DIR "/NppTranslatePanel/NppTranslatePanel.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto panelText = reinterpret_cast<const char* (*)()>(dlsym(lib, "nplxTranslatePanelText"));
		auto running = reinterpret_cast<int (*)()>(dlsym(lib, "nplxTranslatePanelRunning"));
		QVERIFY(panelText && running);
		// MyMemory: the text upper-cased; 429 while rateLimited
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		QStringList queries;
		bool rateLimited = false;
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* s = server.nextPendingConnection();
			auto buffer = std::make_shared<QByteArray>();
			connect(s, &QTcpSocket::readyRead, s, [&, s, buffer] {
				*buffer += s->readAll();
				const qsizetype end = buffer->indexOf("\r\n\r\n");
				if (end < 0)
					return;
				const QByteArray path = buffer->left(buffer->indexOf('\r')).split(' ').value(1);
				const QUrlQuery query(QUrl(QString::fromLatin1(path)).query(QUrl::FullyEncoded));
				const QString q = query.queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded);
				queries << q + QLatin1Char('|') + query.queryItemValue(QStringLiteral("langpair"), QUrl::FullyDecoded);
				QByteArray body = QJsonDocument(QJsonObject{{QStringLiteral("responseStatus"), 200},
					{QStringLiteral("responseData"), QJsonObject{{QStringLiteral("translatedText"), q.toUpper()}}}}).toJson(QJsonDocument::Compact);
				QByteArray status = "200 OK";
				if (rateLimited)
				{
					status = "429 Too Many Requests";
					body.clear();
				}
				s->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				s->disconnectFromHost();
			});
			connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
		});
		qputenv("NPLX_TRANSLATEPANEL_MYMEMORY_URL", QStringLiteral("http://127.0.0.1:%1/get").arg(server.serverPort()).toUtf8());
		qputenv("NPLX_NO_KEYRING", "1");
		const QString ini = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppTranslatePanel/NppTranslatePanel.ini");
		auto readIni = [&] {
			QFile f(ini);
			return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
		};

		const QString source = writeFile(QStringLiteral("notes.md"), "Hello world.\n\nSecond paragraph.");
		open(source);
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		// declining the privacy confirmation sends nothing
		answerMessageBox(QMessageBox::No);
		pluginAction(plugin, QStringLiteral("Translate &Entire Document"))->trigger();
		QWidget* panel = _npp->findChild<QWidget*>(QStringLiteral("NppTranslatePanel"));
		QVERIFY(panel);
		QTRY_COMPARE(panel->findChild<QLabel*>(QStringLiteral("lblStatus"))->text(), QStringLiteral("Translation cancelled. No document text was sent."));
		QVERIFY(queries.isEmpty());
		QVERIFY(!panel->findChild<QPushButton*>(QStringLiteral("btnSaveAs"))->isEnabled());
		// accepted: both paragraphs, then remembered
		QString question;
		answerMessageBox(QMessageBox::Yes, &question);
		pluginAction(plugin, QStringLiteral("Translate &Entire Document"))->trigger();
		QTRY_COMPARE(QString::fromUtf8(panelText()), QStringLiteral("HELLO WORLD.\n\nSECOND PARAGRAPH."));
		QVERIFY(question.contains(QLatin1String("to MyMemory over the internet")));
		QCOMPARE(queries, (QStringList{QStringLiteral("Hello world.|en|cs"), QStringLiteral("Second paragraph.|en|cs")}));
		QLabel* status = panel->findChild<QLabel*>(QStringLiteral("lblStatus"));
		QTRY_VERIFY(status->text().startsWith(QLatin1String("MyMemory | 31 chars | 2 API requests | 0 cached | ")));
		QVERIFY(readIni().contains(QLatin1String("\n[Privacy]\n; Translation provider for which the user confirmed that requested text may be sent over the internet.\nprivacy_notice_accepted_provider=MyMemory\n")));
		QVERIFY(readIni().startsWith(QLatin1String("; NppTranslatePanel settings file\n\n[Translation]\n")));
		// again: from the cache, without asking
		pluginAction(plugin, QStringLiteral("&Translate"))->trigger();
		QTRY_VERIFY(status->text().startsWith(QLatin1String("MyMemory | 31 chars | 0 API requests | 2 cached | ")));
		QCOMPARE(queries.size(), 2);
		// the selection (Translate uses it when there is one)
		sci(SCI_SETSEL, 14, 20);
		pluginAction(plugin, QStringLiteral("&Translate"))->trigger();
		QTRY_COMPARE(QString::fromUtf8(panelText()), QStringLiteral("SECOND"));
		QTRY_VERIFY(status->text().startsWith(QLatin1String("MyMemory | Selection | 6 chars | 1 API request | 0 cached")));
		// Save As: "<name>.selection.<target>.<ext>" next to the source
		const QString saved = QFileInfo(source).absolutePath() + QStringLiteral("/notes.selection.cs.md");
		qputenv("NPLX_TRANSLATEPANEL_SAVE", saved.toUtf8());
		panel->findChild<QPushButton*>(QStringLiteral("btnSaveAs"))->click();
		qunsetenv("NPLX_TRANSLATEPANEL_SAVE");
		QFile f(saved);
		QVERIFY(f.open(QIODevice::ReadOnly));
		QCOMPARE(f.readAll(), QByteArray("SECOND"));
		f.close();
		QCOMPARE(status->text(), QStringLiteral("Translation saved to ") + saved);
		// Open in New Tab: the translation, with the source's language
		const int sourceLang = _npp->getCurrentBuffer()->getLangType();
		pluginAction(plugin, QStringLiteral("Open Translation in New &Tab"))->trigger();
		QCOMPARE(text(), QStringLiteral("SECOND"));
		QCOMPARE(int(_npp->getCurrentBuffer()->getLangType()), sourceLang);
		QVERIFY(currentPath() != source);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		// the rate limit ends the run with an error
		open(source);
		rateLimited = true;
		sci(SCI_SETSEL, 0, 5);
		pluginAction(plugin, QStringLiteral("Translate &Selection"))->trigger();
		QTRY_VERIFY(status->text().startsWith(QLatin1String("Error: MyMemory rate or daily quota limit was reached (HTTP 429).")));
		QVERIFY(!running());
		rateLimited = false;
		// no selection: Translate Selection says so
		sci(SCI_SETSEL, 3, 3);
		QString msg;
		answerMessageBox(QMessageBox::Ok, &msg);
		pluginAction(plugin, QStringLiteral("Translate &Selection"))->trigger();
		QTRY_COMPARE(msg, QStringLiteral("Select the text to translate, or use Translate Entire Document."));
		// the selection command is kept for the Shortcut Mapper only
		QVERIFY(!pluginAction(plugin, QStringLiteral("Translate &Selection"))->isVisible());

		// Settings: validation, then a new target language and the automatic translation after typing
		bool checked = false;
		QTimer::singleShot(0, this, [&] {
			QTRY_VERIFY(QApplication::activeModalWidget() && QApplication::activeModalWidget()->objectName() == QStringLiteral("NppTranslatePanelSettings"));
			QWidget* dlg = QApplication::activeModalWidget();
			auto* sourceEdit = dlg->findChild<QLineEdit*>(QStringLiteral("sourceLanguage"));
			sourceEdit->clear();
			QString invalid;
			answerMessageBox(QMessageBox::Ok, &invalid);
			dlg->findChild<QPushButton*>(QStringLiteral("save"))->click();
			QTRY_COMPARE(invalid, QStringLiteral("Source and target language codes are required."));
			sourceEdit->setText(QStringLiteral("en"));
			auto* target = dlg->findChild<QComboBox*>(QStringLiteral("targetLanguage"));
			target->setCurrentIndex(target->findData(QStringLiteral("de")));
			dlg->findChild<QCheckBox*>(QStringLiteral("autoTranslate"))->setChecked(true);
			dlg->findChild<QSpinBox*>(QStringLiteral("debounce"))->setValue(200);
			dlg->findChild<QPushButton*>(QStringLiteral("save"))->click();
			checked = true;
		});
		pluginAction(plugin, QStringLiteral("&Settings"))->trigger();
		QVERIFY(checked);
		QVERIFY(readIni().contains(QLatin1String("\ntarget_language=de\n")));
		QVERIFY(readIni().contains(QLatin1String("\nauto_translate_on_edit=True\n")));
		QVERIFY(readIni().contains(QLatin1String("\ndebounce_ms=200\n")));
		queries.clear();
		sci(SCI_SETSEL, 0, 0);
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("Hi. "));
		QTRY_COMPARE(QString::fromUtf8(panelText()), QStringLiteral("HI. HELLO WORLD.\n\nSECOND PARAGRAPH."));
		QCOMPARE(queries, (QStringList{QStringLiteral("Hi. Hello world.|en|de"), QStringLiteral("Second paragraph.|en|de")}));

		// hiding the panel stops the automatic translation
		pluginAction(plugin, QStringLiteral("&Show Translate Panel"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
		queries.clear();
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("More. "));
		QTest::qWait(500);
		QVERIFY(queries.isEmpty());
		// the log keeps counts only
		QFile log(QFileInfo(ini).absolutePath() + QStringLiteral("/NppTranslatePanel.log"));
		QVERIFY(log.open(QIODevice::ReadOnly));
		const QString logText = QString::fromUtf8(log.readAll());
		QVERIFY(logText.contains(QLatin1String("\tcompleted\tprovider=MyMemory\tchars=31\tparagraphs=2\trequests=2\tcacheHits=0\tdurationMs=")));
		QVERIFY(!logText.contains(QLatin1String("Hello")));
		qunsetenv("NPLX_TRANSLATEPANEL_MYMEMORY_URL");
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void markdownTableEditor()
	{
		if (!loaded("MarkdownTableEditor"))
			QSKIP("MarkdownTableEditor not built");
		const QString plugin = QStringLiteral("Markdown Table Editor");
		auto lines = [this] { return text().split(QLatin1Char('\n')); };
		auto caretLine = [this] { return int(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS))); };

		// Align (upstream's golden "unicode width align")
		newDocument("| Word | Value |\n| --- | --- |\n| \xD1\x82\xD0\xB5\xD1\x81\xD1\x82 | 1 |\n| \xE8\xA1\xA8 | 22 |");
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		sci(SCI_GOTOPOS, sci(SCI_POSITIONFROMLINE, 2) + 2);
		QAction* align = pluginAction(plugin, QStringLiteral("Align table (no width change)"));
		QVERIFY(align);
		align->trigger();
		QCOMPARE(lines(), (QStringList{QStringLiteral("| Word | Value |"), QStringLiteral("| ---- | ----- |"), QString::fromUtf8("| \xD1\x82\xD0\xB5\xD1\x81\xD1\x82 | 1     |"), QString::fromUtf8("| \xE8\xA1\xA8   | 22    |")}));
		QCOMPARE(caretLine(), 2);
		// rows and columns
		pluginAction(plugin, QStringLiteral("Insert row below"))->trigger();
		QCOMPARE(lines().size(), 5);
		QCOMPARE(lines().at(3), QStringLiteral("|      |       |"));
		QCOMPARE(caretLine(), 3);
		pluginAction(plugin, QStringLiteral("Delete row"))->trigger();
		QCOMPARE(lines().size(), 4);
		sci(SCI_GOTOPOS, sci(SCI_POSITIONFROMLINE, 2) + 9); // the Value column
		pluginAction(plugin, QStringLiteral("Sort rows descending"))->trigger();
		QCOMPARE(lines().at(2), QString::fromUtf8("| \xE8\xA1\xA8   | 22    |"));
		sci(SCI_GOTOPOS, sci(SCI_POSITIONFROMLINE, 2) + 11); // in "22", after the 3-byte CJK cell
		pluginAction(plugin, QStringLiteral("Move column left"))->trigger();
		QCOMPARE(lines().at(0), QStringLiteral("| Value | Word |"));
		pluginAction(plugin, QStringLiteral("Next cell"))->trigger();
		QCOMPARE(sci(SCI_GETCURRENTPOS) - sci(SCI_POSITIONFROMLINE, caretLine()), LRESULT(10));
		sci(SCI_UNDO);
		QCOMPARE(lines().at(0), QStringLiteral("| Word | Value |"));
		// outside a table
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("plain text"));
		QString msg;
		answerMessageBox(QMessageBox::Ok, &msg);
		align->trigger();
		QTRY_COMPARE(msg, QStringLiteral("Put the caret inside a Markdown pipe table first."));

		// CSV/TSV: the block around the caret
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("intro\n\"Name\",City\nBob,Paris"));
		sci(SCI_GOTOPOS, 8);
		pluginAction(plugin, QStringLiteral("Convert CSV/TSV to table"))->trigger();
		QCOMPARE(lines(), (QStringList{QStringLiteral("intro"), QStringLiteral("| Name | City  |"), QStringLiteral("| ---- | ----- |"), QStringLiteral("| Bob  | Paris |")}));

		// Insert table...: the range check, then 2 x 1
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		int stage = 0;
		QString rangeError;
		auto* timer = new QTimer(this);
		timer->setObjectName(QStringLiteral("answerMessageBox"));
		timer->setInterval(20);
		connect(timer, &QTimer::timeout, this, [&] {
			QWidget* modal = QApplication::activeModalWidget();
			if (!modal)
				return;
			if (auto* box = qobject_cast<QMessageBox*>(modal))
			{
				rangeError = box->text();
				box->button(QMessageBox::Ok)->click();
				return;
			}
			if (modal->objectName() != QStringLiteral("MarkdownTableEditorTableSize"))
				return;
			auto* columns = modal->findChild<QLineEdit*>(QStringLiteral("columns"));
			if (stage == 0)
			{
				QCOMPARE(columns->text(), QStringLiteral("3"));
				columns->setText(QStringLiteral("51"));
				stage = 1;
				// queued: the range error box opens from the click, and this timer cannot run inside itself
				QTimer::singleShot(0, modal->findChild<QPushButton*>(QStringLiteral("ok")), &QPushButton::click);
			}
			else if (stage == 1 && !rangeError.isEmpty())
			{
				columns->setText(QStringLiteral("2"));
				modal->findChild<QLineEdit*>(QStringLiteral("dataRows"))->setText(QStringLiteral("1"));
				stage = 2;
				QTimer::singleShot(0, modal->findChild<QPushButton*>(QStringLiteral("ok")), &QPushButton::click);
			}
		});
		timer->start();
		pluginAction(plugin, QStringLiteral("Insert table..."))->trigger();
		QCOMPARE(stage, 2);
		QCOMPARE(rangeError, QStringLiteral("Use 1-50 columns and 0-200 data rows."));
		QCOMPARE(lines().size(), 3);
		QVERIFY2(lines().at(0).startsWith(QLatin1String("| ")) && lines().at(1).contains(QLatin1String("| --")), qPrintable(text()));

		// Light: automatic alignment after an edit, saved in MarkdownTableEditor.ini; Align is then off
		const QString ini = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/MarkdownTableEditor.ini");
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("| A | B |\n| - | - |\n| x | y |"));
		sci(SCI_GOTOPOS, sci(SCI_GETLENGTH) - 6);
		QAction* light = pluginAction(plugin, QStringLiteral("Light Auto align after edit (no width change)"));
		QVERIFY(light);
		light->trigger();
		QVERIFY(light->isChecked());
		QVERIFY(!align->isEnabled());
		QCOMPARE(lines().at(2), QStringLiteral("| x   | y   |"));
		QTest::qWait(100); // the repaint: its SCN_UPDATEUI belongs to the plugin's own edit (upstream skips it)
		QFile f(ini);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray saved = f.readAll();
		f.close();
		QVERIFY2(saved.contains("[AutoFormat]") && saved.contains("AutoAlign=1") && saved.contains("AutoFit=0"), saved.constData());
		sci(SCI_GOTOPOS, sci(SCI_POSITIONFROMLINE, 2) + 3);
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("longer"));
		QTRY_COMPARE(lines().at(2), QStringLiteral("| xlonger | y   |"));
		QCOMPARE(lines().at(0), QStringLiteral("| A       | B   |"));
		light->trigger();
		QVERIFY(!light->isChecked());
		QVERIFY(align->isEnabled());
		QVERIFY(f.open(QIODevice::ReadOnly));
		QVERIFY(f.readAll().contains("AutoAlign=0"));
		f.close();

		// the toolbar icons: upstream's drawings as PNG files
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppGist()
	{
		if (!loaded("NppGist"))
			QSKIP("NppGist not built");
		const QString plugin = QStringLiteral("NppGist");
		// <Documents> for the local copies
		const QString docs = _tmp.filePath(QStringLiteral("docs"));
		QDir().mkpath(docs);
		{
			QFile dirs(qEnvironmentVariable("XDG_CONFIG_HOME") + QStringLiteral("/user-dirs.dirs"));
			QVERIFY(dirs.open(QIODevice::WriteOnly | QIODevice::Append));
			dirs.write("XDG_DOCUMENTS_DIR=\"" + docs.toUtf8() + "\"\n");
		}
		// api.github.com
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		const QString base = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
		QStringList requests;
		QList<QJsonObject> bodies;
		auto gist = [&](const QString& id, bool isPublic, const QStringList& files) {
			QJsonObject f;
			for (const QString& name : files)
				f.insert(name, QJsonObject{{QStringLiteral("filename"), name}, {QStringLiteral("language"), name.endsWith(QLatin1String(".py")) ? QStringLiteral("Python") : QStringLiteral("Text")},
								   {QStringLiteral("raw_url"), base + QStringLiteral("raw/") + id + QLatin1Char('/') + name}});
			return QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("html_url"), QStringLiteral("https://gist.github.com/") + id}, {QStringLiteral("public"), isPublic},
							   {QStringLiteral("description"), QStringLiteral("about ") + id}, {QStringLiteral("created_at"), QStringLiteral("2026-01-02T03:04:05Z")},
							   {QStringLiteral("updated_at"), QStringLiteral("2026-02-03T04:05:06Z")}, {QStringLiteral("files"), f}};
		};
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* s = server.nextPendingConnection();
			auto buffer = std::make_shared<QByteArray>();
			connect(s, &QTcpSocket::readyRead, s, [&, s, buffer] {
				*buffer += s->readAll();
				const qsizetype end = buffer->indexOf("\r\n\r\n");
				if (end < 0)
					return;
				const QByteArray head = buffer->left(end);
				const qsizetype lenAt = head.toLower().indexOf("content-length:");
				const int length = lenAt < 0 ? 0 : head.mid(lenAt + 15, head.indexOf('\r', lenAt) - lenAt - 15).trimmed().toInt();
				if (buffer->size() < end + 4 + length)
					return;
				const QList<QByteArray> first = head.left(head.indexOf('\r')).split(' ');
				const QString method = QString::fromLatin1(first.value(0)), path = QString::fromLatin1(first.value(1));
				const qsizetype authAt = head.indexOf("Authorization: ");
				const QByteArray auth = authAt < 0 ? QByteArray() : head.mid(authAt + 15, head.indexOf('\r', authAt) - authAt - 15);
				requests << method + QLatin1Char(' ') + path;
				if (length > 0)
					bodies << QJsonDocument::fromJson(buffer->mid(end + 4, length)).object();
				buffer->remove(0, end + 4 + length);
				QByteArray status = "200 OK", extra, body;
				if (path == QLatin1String("/user"))
				{
					body = "{\"login\":\"octo\"}";
					if (auth == "Token good")
						extra = "X-OAuth-Scopes: gist, repo\r\n";
				}
				else if (auth != "Token good")
				{
					status = "401 Unauthorized";
					body = "{\"message\":\"Bad credentials\"}";
				}
				else if (path == QLatin1String("/gists?page=1&per_page=30"))
					body = QJsonDocument(QJsonArray{gist(QStringLiteral("g1"), false, {QStringLiteral("gistfile1.txt")}), gist(QStringLiteral("g2"), true, {QStringLiteral("a.py"), QStringLiteral("b.md")})}).toJson();
				else if (path.startsWith(QLatin1String("/raw/")))
					body = path.endsWith(QLatin1String(".py")) ? "print(1)\n" : "# B\n";
				else if (method == QLatin1String("POST") && path == QLatin1String("/gists"))
					body = QJsonDocument(gist(QStringLiteral("g3"), false, {QStringLiteral("new.txt")})).toJson();
				else if (method == QLatin1String("DELETE"))
					status = "204 No Content";
				else
				{
					status = "404 Not Found";
					body = "{\"message\":\"Not Found\"}";
				}
				s->write("HTTP/1.1 " + status + "\r\n" + extra + "Content-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				s->disconnectFromHost();
			});
			connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
		});
		qputenv("NPLX_NPPGIST_API", base.toUtf8());
		qputenv("NPLX_NO_KEYRING", "1");

		// drives the modal dialogs: `step` is called with the active modal widget until it returns true
		auto drive = [this](std::function<bool(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			timer->setInterval(20);
			connect(timer, &QTimer::timeout, this, [timer, step] {
				if (QWidget* modal = QApplication::activeModalWidget())
					if (step(modal))
						timer->deleteLater();
			});
			timer->start();
		};
		auto click = [](QWidget* parent, const char* name) {
			QPushButton* b = parent->findChild<QPushButton*>(QString::fromLatin1(name));
			QVERIFY(b);
			QTimer::singleShot(0, b, &QPushButton::click);
		};

		// Access Token: a token without the gist scope is refused
		QStringList messages;
		int stage = 0;
		drive([&](QWidget* modal) {
			if (auto* box = qobject_cast<QMessageBox*>(modal))
			{
				messages << box->text();
				QTimer::singleShot(0, box->button(QMessageBox::Ok), &QAbstractButton::click);
				return false;
			}
			if (modal->objectName() != QStringLiteral("NppGistAuthorization"))
				return false;
			auto* token = modal->findChild<QLineEdit*>(QStringLiteral("tbAccessToken"));
			if (stage == 0)
			{
				token->setText(QStringLiteral("norights"));
				click(modal, "btnOK");
				stage = 1;
			}
			else if (stage == 1 && !messages.isEmpty())
			{
				token->setText(QStringLiteral(" good "));
				click(modal, "btnOK");
				stage = 2;
				return true;
			}
			return false;
		});
		pluginAction(plugin, QStringLiteral("Access Token"))->trigger();
		QCOMPARE(stage, 2);
		QCOMPARE(messages, QStringList{QStringLiteral("Entered access token does not contain gist scopes")});
		QFile ini(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppGist.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QByteArray saved = ini.readAll();
		ini.close();
		QVERIFY2(saved.contains("[Settings]") && saved.contains("Login=octo"), saved.constData());

		// Manage Gists: the tree, then Open in a new tab
		newDocument("");
		QString link;
		QStringList tree;
		QColor secret;
		drive([&](QWidget* modal) {
			auto* tv = modal->findChild<QTreeWidget*>(QStringLiteral("tvGists"));
			if (!tv || tv->topLevelItemCount() == 0 || tv->topLevelItem(0)->childCount() < 2)
				return false;
			QTreeWidgetItem* all = tv->topLevelItem(0);
			for (QTreeWidgetItemIterator it(tv); *it; ++it)
				tree << (*it)->text(0);
			secret = all->child(0)->background(0).color();
			tv->setCurrentItem(all->child(1)->child(0)); // a.py
			link = modal->findChild<QLineEdit*>(QStringLiteral("tbGistLink"))->text();
			modal->findChild<QCheckBox*>(QStringLiteral("cbSaveToLocal"))->setChecked(false);
			modal->findChild<QCheckBox*>(QStringLiteral("cbCloseDialog"))->setChecked(true);
			click(modal, "btnOpen");
			return true;
		});
		pluginAction(plugin, QStringLiteral("Manage Gists"))->trigger();
		QCOMPARE(tree, (QStringList{QStringLiteral("All Gists"), QStringLiteral("gist:g1"), QStringLiteral("a.py"), QStringLiteral("a.py"), QStringLiteral("b.md")}));
		QCOMPARE(secret, QColor(248, 238, 199));
		QCOMPARE(link, QStringLiteral("https://gist.github.com/g2#file-a-py"));
		QCOMPARE(text(), QStringLiteral("print(1)\n"));
		QCOMPARE(int(_npp->getCurrentBuffer()->getLangType()), int(L_PYTHON));
		QVERIFY(requests.contains(QStringLiteral("GET /raw/g2/a.py")));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// a new gist from the current document
		newDocument("hello gist");
		bodies.clear();
		drive([&](QWidget* modal) {
			auto* tv = modal->findChild<QTreeWidget*>(QStringLiteral("tvGists"));
			if (!tv || tv->topLevelItemCount() == 0 || tv->topLevelItem(0)->childCount() < 2)
				return false;
			tv->setCurrentItem(tv->topLevelItem(0));
			modal->findChild<QLineEdit*>(QStringLiteral("tbGistName"))->setText(QStringLiteral("new.txt"));
			modal->findChild<QPlainTextEdit*>(QStringLiteral("tbDescription"))->setPlainText(QStringLiteral("my gist"));
			click(modal, "btnSave");
			return true;
		});
		pluginAction(plugin, QStringLiteral("Manage Gists"))->trigger();
		QVERIFY(requests.contains(QStringLiteral("POST /gists")));
		QCOMPARE(bodies.size(), 1);
		QCOMPARE(bodies[0].value(QStringLiteral("description")).toString(), QStringLiteral("my gist"));
		QCOMPARE(bodies[0].value(QStringLiteral("public")).toBool(), false);
		QCOMPARE(bodies[0].value(QStringLiteral("files")).toObject().value(QStringLiteral("new.txt")).toObject().value(QStringLiteral("content")).toString(), QStringLiteral("hello gist"));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// Delete (asked), then Save to Local opens <Documents>/NppGist/<id>/<file>
		QString question;
		bool deleted = false;
		drive([&](QWidget* modal) {
			if (auto* box = qobject_cast<QMessageBox*>(modal))
			{
				if (QAbstractButton* yes = box->button(QMessageBox::Yes))
				{
					question = box->text();
					QTimer::singleShot(0, yes, &QAbstractButton::click);
				}
				else
				{
					messages << box->text();
					QTimer::singleShot(0, box->button(QMessageBox::Ok), &QAbstractButton::click);
				}
				return false;
			}
			auto* tv = modal->findChild<QTreeWidget*>(QStringLiteral("tvGists"));
			if (!tv || tv->topLevelItemCount() == 0 || tv->topLevelItem(0)->childCount() < 1)
				return false;
			if (!deleted)
			{
				tv->setCurrentItem(tv->topLevelItem(0)->child(0)); // gist:g1
				click(modal, "btnDelete");
				deleted = true;
				return false;
			}
			if (question.isEmpty() || tv->topLevelItem(0)->childCount() != 1)
				return false;
			tv->setCurrentItem(tv->topLevelItem(0)->child(0)->child(1)); // b.md
			modal->findChild<QCheckBox*>(QStringLiteral("cbSaveToLocal"))->setChecked(true);
			click(modal, "btnOpen");
			return true;
		});
		pluginAction(plugin, QStringLiteral("Manage Gists"))->trigger();
		QCOMPARE(question, QStringLiteral("Do you want to delete gist \"gistfile1.txt\"?"));
		QVERIFY(requests.contains(QStringLiteral("DELETE /gists/g1")));
		QCOMPARE(messages.size(), 1); // only the scope message of Access Token
		QCOMPARE(currentPath(), docs + QStringLiteral("/NppGist/g2/b.md"));
		QCOMPARE(text(), QStringLiteral("# B\n"));
		QVERIFY(QFile(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppGist.ini")).open(QIODevice::ReadOnly));
		_npp->command(IDM_FILE_CLOSE);
		qunsetenv("NPLX_NPPGIST_API");
	}

	void gedcomLexer()
	{
		if (!loaded("GedcomLexer"))
			QSKIP("GedcomLexer not built");
		// a .ged file is GEDCOM by its extension (GedcomLexer.xml: ext="ged")
		open(writeFile(QStringLiteral("family.ged"), "0 @I1@ INDI\n1 NAME John /Doe/\n2 _MYTAG x\n1 FAMS @F1@\n0 TRLR\n"));
		char lexer[32] = {};
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		QCOMPARE(QByteArray(lexer), QByteArray("GEDCOM"));
		sci(SCI_COLOURISE, 0, -1);
		QCOMPARE(sci(SCI_GETSTYLEAT, 0), 1); // LEVEL
		QCOMPARE(sci(SCI_GETSTYLEAT, 3), 3); // ID "@I1@"
		QCOMPARE(sci(SCI_GETSTYLEAT, 8), 2); // TAG "INDI"
		const int myTag = static_cast<int>(sci(SCI_POSITIONFROMLINE, 2)) + 3;
		QCOMPARE(sci(SCI_GETSTYLEAT, myTag), 8); // USER_TAG "_MYTAG"
		const int pointer = static_cast<int>(sci(SCI_POSITIONFROMLINE, 3)) + 8;
		QCOMPARE(sci(SCI_GETSTYLEAT, pointer), 4); // POINTER "@F1@"
		// level 0 records fold their sub-lines
		QVERIFY(sci(SCI_GETFOLDLEVEL, 0) & SC_FOLDLEVELHEADERFLAG);
		QCOMPARE(sci(SCI_GETLASTCHILD, 0, -1), 3);
		QVERIFY(QFile::exists(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/GedcomLexer.xml")));

		// About (the NotePadLX About box) shows the langID NotePadLX gave GEDCOM
		const QString about = checkAbout(pluginAction(QStringLiteral("GedcomLexer"), QStringLiteral("&About...")), QStringLiteral("GedcomLexer"),
			QStringLiteral("GEDCOM Lexer"), QStringLiteral("https://sourceforge.net/projects/gedcomlexer/"));
		QVERIFY(about.contains(QStringLiteral("langID: %1").arg(_npp->getCurrentBuffer()->getLangType())));

		// shutdown keeps a copy of the styles in GedcomLexer.last
		void* lib = dlopen(NPLX_PORTS_DIR "/GedcomLexer/GedcomLexer.so", RTLD_NOW | RTLD_NOLOAD);
		QVERIFY(lib);
		auto notify = reinterpret_cast<void (*)(SCNotification*)>(dlsym(lib, "beNotified"));
		QVERIFY(notify);
		SCNotification n{};
		n.nmhdr.code = NPPN_SHUTDOWN;
		notify(&n);
		dlclose(lib);
		QFile last(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/GedcomLexer.last"));
		QVERIFY(last.open(QIODevice::ReadOnly));
		QVERIFY(last.readAll().contains("USER_TAG"));
		_npp->command(IDM_FILE_CLOSE);
	}

	void papyrusLexer()
	{
		if (!loaded("Papyrus"))
			QSKIP("Papyrus not built");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QVERIFY(QFile::exists(confDir + QStringLiteral("/Papyrus.xml")));

		// the lexer: a .psc file is Papyrus Script (Papyrus.xml: ext="psc")
		const QString script = writeFile(QStringLiteral("Foo.psc"),
			"Scriptname Foo extends Quest\n"
			"; a comment\n"
			"Function Bar()\n"
			"  If x == 1\n"
			"    x = \"s\"\n"
			"  EndIf\n"
			"EndFunction\n");
		open(script);
		char lexer[32] = {};
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		QCOMPARE(QByteArray(lexer), QByteArray("Papyrus Script"));
		sci(SCI_COLOURISE, 0, -1);
		QCOMPARE(sci(SCI_GETSTYLEAT, 0), 4); // Keyword "Scriptname"
		QCOMPARE(sci(SCI_GETSTYLEAT, static_cast<int>(sci(SCI_POSITIONFROMLINE, 1)) + 2), 9); // Comment
		const int ifPos = static_cast<int>(sci(SCI_POSITIONFROMLINE, 3)) + 2;
		QCOMPARE(sci(SCI_GETSTYLEAT, ifPos), 2); // Flow control "If"
		QCOMPARE(sci(SCI_GETSTYLEAT, static_cast<int>(sci(SCI_POSITIONFROMLINE, 3)) + 10), 12); // Number
		QCOMPARE(sci(SCI_GETSTYLEAT, static_cast<int>(sci(SCI_POSITIONFROMLINE, 4)) + 9), 13); // String
		QVERIFY(sci(SCI_GETFOLDLEVEL, 2) & SC_FOLDLEVELHEADERFLAG); // Function folds
		QCOMPARE(sci(SCI_GETLASTCHILD, 2, -1), 6);

		// keyword matching: the caret on If, Go to matched keyword goes to EndIf
		QAction* goToMatch = pluginAction(QStringLiteral("Papyrus"), QStringLiteral("Go to matched keyword"));
		QVERIFY(goToMatch);
		sci(SCI_GOTOPOS, ifPos + 1);
		QTRY_VERIFY(goToMatch->isEnabled());
		goToMatch->trigger();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 5);
		sci(SCI_GOTOPOS, sci(SCI_POSITIONFROMLINE, 1) + 3); // in the comment
		QTRY_VERIFY(!goToMatch->isEnabled());

		// Advanced > Show langID...
		QAction* advanced = pluginAction(QStringLiteral("Papyrus"), QStringLiteral("Advanced"));
		QVERIFY(advanced && advanced->menu());
		QString shown;
		auto* answer = new QTimer(this);
		answer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(answer, &QTimer::timeout, this, [&, answer] {
			auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
			if (!box)
				return;
			shown = box->text();
			box->button(QMessageBox::Ok)->click();
			answer->stop();
		});
		answer->start(20);
		advanced->menu()->actions().at(1)->trigger();
		QCOMPARE(shown, QStringLiteral("Assigned lexer langIDs are listed below\n\nPapyrus Script: %1").arg(_npp->getCurrentBuffer()->getLangType()));

		// Settings: enable Skyrim with a fake compiler; a hover delay of 0 is refused first
		const QString compiler = writeFile(QStringLiteral("papyrus-compiler.sh"),
			"#!/bin/sh\n"
			"printf '%s\\n' \"$@\" > \"$(dirname \"$0\")/papyrus-args.txt\"\n"
			"if [ -f \"$(dirname \"$0\")/papyrus-fail\" ]; then\n"
			"  echo \"$1(4,6): variable x is undefined\" >&2\n"
			"  echo \"$1(4,6): variable x is undefined\" >&2\n"
			"  exit 1\n"
			"fi\n"
			"echo 'Compilation succeeded.'\n");
		QFile::setPermissions(compiler, QFile::permissions(compiler) | QFileDevice::ExeOwner);
		QString refused;
		int step = 0;
		auto* settingsTimer = new QTimer(this);
		settingsTimer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(settingsTimer, &QTimer::timeout, this, [&, settingsTimer] {
			QWidget* modal = QApplication::activeModalWidget();
			if (!modal)
				return;
			if (step == 0 && modal->objectName() == QStringLiteral("PapyrusSettings")) {
				modal->findChild<QPushButton*>(QStringLiteral("toggleSkyrim"))->click();
				QWidget* tab = modal->findChild<QWidget*>(QStringLiteral("gameTab1"));
				tab->findChild<QLineEdit*>(QStringLiteral("compilerPath"))->setText(compiler);
				tab->findChild<QLineEdit*>(QStringLiteral("outputDirectory"))->setText(_tmp.path());
				modal->findChild<QRadioButton*>(QStringLiteral("radioSkyrim"))->setChecked(true);
				modal->findChild<QLineEdit*>(QStringLiteral("hoverDelay"))->setText(QStringLiteral("0"));
				step = 1;
				QTimer::singleShot(0, modal->findChild<QPushButton*>(QStringLiteral("close")), &QPushButton::click);
			} else if (step == 1 && modal->objectName() == QStringLiteral("PapyrusMessage")) {
				refused = static_cast<QMessageBox*>(modal)->text();
				static_cast<QMessageBox*>(modal)->button(QMessageBox::Ok)->click();
				step = 2;
			} else if (step == 2 && modal->objectName() == QStringLiteral("PapyrusSettings")) {
				modal->findChild<QLineEdit*>(QStringLiteral("hoverDelay"))->setText(QStringLiteral("400"));
				step = 3;
				settingsTimer->stop();
				QTimer::singleShot(0, modal->findChild<QPushButton*>(QStringLiteral("close")), &QPushButton::click);
			}
		});
		settingsTimer->start(20);
		pluginAction(QStringLiteral("Papyrus"), QStringLiteral("Settings..."))->trigger();
		QCOMPARE(step, 3);
		QCOMPARE(refused, QStringLiteral("Hover delay needs to be a positive number (in millisecond)"));
		QFile iniFile(confDir + QStringLiteral("/Papyrus.ini"));
		QVERIFY(iniFile.open(QIODevice::ReadOnly));
		const QByteArray iniText = iniFile.readAll();
		QVERIFY2(iniText.contains("compiler.skyrim.compilerPath=" + compiler.toUtf8()), iniText.constData());
		QVERIFY(iniText.contains("lexer.hoverDelay=400"));
		QVERIFY(iniText.contains("compiler.common.gameMode=skyrim"));

		// Compile with errors: the errors panel, the annotation, jumping to the error
		writeFile(QStringLiteral("papyrus-fail"), "1");
		QAction* compile = pluginAction(QStringLiteral("Papyrus"), QStringLiteral("Compile"));
		compile->trigger();
		// (the status bar text is not checked: other plugins (MarkLens, NppHighlighter) write the same field)
		QWidget* errorsPanel = _npp->findChild<QWidget*>(QStringLiteral("PapyrusErrors"));
		QVERIFY(errorsPanel);
		QTRY_VERIFY(errorsPanel->isVisible());
		auto* list = errorsPanel->findChild<QTreeWidget*>(QStringLiteral("errorsList"));
		QCOMPARE(list->topLevelItemCount(), 1); // the duplicate is dropped
		QCOMPARE(list->topLevelItem(0)->text(0), QStringLiteral("Foo.psc"));
		QCOMPARE(list->topLevelItem(0)->text(1), QStringLiteral("variable x is undefined"));
		QCOMPARE(list->topLevelItem(0)->text(2), QStringLiteral("4"));
		QCOMPARE(list->topLevelItem(0)->text(3), QStringLiteral("6"));
		char annotation[256] = {};
		sci(SCI_ANNOTATIONGETTEXT, 3, reinterpret_cast<LPARAM>(annotation));
		QVERIFY2(QByteArray(annotation).contains("variable x is undefined"), annotation);
		QFile args(_tmp.filePath(QStringLiteral("papyrus-args.txt")));
		QVERIFY(args.open(QIODevice::ReadOnly));
		const QList<QByteArray> argList = args.readAll().split('\n');
		QCOMPARE(argList.value(0), script.toUtf8());
		QVERIFY(argList.value(1).startsWith("-i="));
		QCOMPARE(argList.value(2), "-o=" + _tmp.path().toUtf8());
		QCOMPARE(argList.value(3), QByteArray("-f=TESV_Papyrus_Flags.flg"));
		args.close();
		sci(SCI_GOTOLINE, 0);
		emit list->itemDoubleClicked(list->topLevelItem(0), 0);
		QTRY_COMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 3);

		// Compile without errors: the panel hides, the annotation goes away
		QFile::remove(_tmp.filePath(QStringLiteral("papyrus-fail")));
		QFile::remove(_tmp.filePath(QStringLiteral("papyrus-args.txt")));
		compile->trigger();
		QTRY_VERIFY(QFile::exists(_tmp.filePath(QStringLiteral("papyrus-args.txt"))));
		QTRY_VERIFY(!errorsPanel->isVisible());
		annotation[0] = '\0';
		QCOMPARE(sci(SCI_ANNOTATIONGETTEXT, 3, reinterpret_cast<LPARAM>(annotation)), 0);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nwscriptTools()
	{
		if (!loaded("NWScript-Npp"))
			QSKIP("NWScript Tools not built");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QVERIFY(QFile::exists(confDir + QStringLiteral("/NWScript-Npp.xml")));
		QVERIFY(QFile::exists(confDir + QStringLiteral("/NWScript-Npp-EngineObjects.bin")));
		const QString menu = QStringLiteral("NWScript Tools");

		// a small engine (nwscript.nss) and a script, in their own folder
		QVERIFY(QDir(_tmp.path()).mkpath(QStringLiteral("nws")));
		const QString nwscript = writeFile(QStringLiteral("nws/nwscript.nss"),
			"// engine\n"
			"#define ENGINE_NUM_STRUCTURES 1\n"
			"#define ENGINE_STRUCTURE_0 effect\n"
			"int TRUE = 1;\n"
			"int FALSE = 0;\n"
			"void PrintString(string sString);\n"
			"int GetStringLength(string sString);\n");
		const QByteArray good =
			"// a comment\n"
			"void main()\n"
			"{\n"
			"    int x = GetStringLength(\"abc\");\n"
			"    PrintString(\"a\");\n"
			"}\n";
		const QString script = writeFile(QStringLiteral("nws/test_script.nss"), good);

		// the lexer: .nss is NWScript (NWScript-Npp.xml: ext="nss")
		open(script);
		char lexer[32] = {};
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		QCOMPARE(QByteArray(lexer), QByteArray("NWScript"));
		sci(SCI_COLOURISE, 0, -1);
		auto styleAt = [&](int line, int column) { return int(sci(SCI_GETSTYLEAT, sci(SCI_POSITIONFROMLINE, line) + column)) & 0x3F; };
		QCOMPARE(styleAt(0, 3), 2);  // SCE_C_COMMENTLINE
		QCOMPARE(styleAt(1, 1), 16); // type1 "void"
		QCOMPARE(styleAt(3, 5), 16); // type1 "int"
		QCOMPARE(styleAt(4, 6), 32); // type6 (engine function) "PrintString"
		QVERIFY(sci(SCI_GETFOLDLEVEL, 2) & SC_FOLDLEVELHEADERFLAG);
		// NotePadLX does the (C-like) auto-indentation, so the plugin's item is hidden
		QAction* autoIndent = pluginAction(menu, QStringLiteral("Use auto-identation"));
		QVERIFY(autoIndent && !autoIndent->isVisible());

		// Compile: the compiler settings open first (Beamdog's compiler, no game folder, output next to the script)
		int step = 0;
		auto* settingsTimer = new QTimer(this);
		settingsTimer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(settingsTimer, &QTimer::timeout, this, [&, settingsTimer] {
			QWidget* modal = QApplication::activeModalWidget();
			if (!modal || modal->objectName() != QStringLiteral("NWScriptCompilerSettings"))
				return;
			modal->findChild<QCheckBox*>(QStringLiteral("ignoreInstallPaths"))->setChecked(true);
			modal->findChild<QRadioButton*>(QStringLiteral("useBeamdogCompiler"))->setChecked(true);
			modal->findChild<QCheckBox*>(QStringLiteral("sameOutputDir"))->setChecked(true);
			step = 1;
			settingsTimer->stop();
			QTimer::singleShot(0, modal->findChild<QPushButton*>(QStringLiteral("okButton")), &QPushButton::click);
		});
		settingsTimer->start(20);
		pluginAction(menu, QStringLiteral("Compile NWScript"))->trigger();
		QCOMPARE(step, 1);
		auto* logger = _npp->findChild<QWidget*>(QStringLiteral("NWScriptLogger")); // (Papyrus's panel has the same names)
		QVERIFY(logger);
		auto* console = logger->findChild<QPlainTextEdit*>(QStringLiteral("consoleText"));
		QVERIFY(console);
		QTRY_VERIFY2(console->toPlainText().contains(QStringLiteral("File compiled successfully!")), qPrintable(console->toPlainText()));
		const QString compiled = _tmp.filePath(QStringLiteral("nws/test_script.ncs"));
		QVERIFY(QFile::exists(compiled));
		QFile ini(confDir + QStringLiteral("/NWScript-Npp.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		QByteArray iniText = ini.readAll();
		ini.close();
		QVERIFY2(iniText.contains("compilerSettingsCreated = true"), iniText.constData());
		QVERIFY(iniText.contains("ignoreInstallPaths = true"));
		QVERIFY(iniText.contains("engineFunctionCount = 1036")); // read from the shipped engine objects (.bin)

		// Disassemble: the .ncs.pcode opens
		auto chooseFile = [&](const QString& path) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			auto seen = std::make_shared<bool>(false);
			connect(timer, &QTimer::timeout, this, [timer, path, seen] {
				// tried again until it closes: QFileDialog::accept() declines while the folder is still being read
				if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
				{
					*seen = true;
					dialog->selectFile(path);
					if (auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")))
						name->setText(path);
					static_cast<QDialog*>(dialog)->accept();
				}
				else if (*seen)
					timer->stop();
			});
			timer->start(20);
		};
		chooseFile(compiled);
		pluginAction(menu, QStringLiteral("Disassemble NWScript file..."))->trigger();
		QTRY_VERIFY2(currentPath().endsWith(QStringLiteral("test_script.ncs.pcode")), qPrintable(console->toPlainText()));
		QVERIFY(text().contains(QStringLiteral("JSR")) || text().contains(QStringLiteral("RETN")));
		_npp->command(IDM_FILE_CLOSE);

		// Batch processing: nwscript.nss is refused, the script compiles; Run last batch is enabled after it
		QAction* runLastBatch = pluginAction(menu, QStringLiteral("Run last batch"));
		QVERIFY(runLastBatch && !runLastBatch->isEnabled());
		auto* batchTimer = new QTimer(this);
		batchTimer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(batchTimer, &QTimer::timeout, this, [&, batchTimer] {
			QWidget* modal = QApplication::activeModalWidget();
			if (!modal || modal->objectName() != QStringLiteral("NWScriptBatchProcess"))
				return;
			modal->findChild<QLineEdit*>(QStringLiteral("batchStartDir"))->setText(_tmp.filePath(QStringLiteral("nws")));
			modal->findChild<QLineEdit*>(QStringLiteral("batchFilters"))->setText(QStringLiteral("*.nss"));
			modal->findChild<QRadioButton*>(QStringLiteral("batchCompile"))->setChecked(true);
			modal->findChild<QCheckBox*>(QStringLiteral("batchContinueOnFail"))->setChecked(true);
			modal->findChild<QCheckBox*>(QStringLiteral("batchSameOutputDir"))->setChecked(true);
			batchTimer->stop();
			QTimer::singleShot(0, modal->findChild<QPushButton*>(QStringLiteral("startButton")), &QPushButton::click);
		});
		batchTimer->start(20);
		pluginAction(menu, QStringLiteral("Batch Process NWScript Files..."))->trigger();
		QTRY_VERIFY2(console->toPlainText().contains(QStringLiteral("Finished processing 2 files successfully.")), qPrintable(console->toPlainText()));
		QVERIFY(console->toPlainText().contains(QStringLiteral("nwscript.nss")));
		QTRY_VERIFY(runLastBatch->isEnabled());

		// An error: listed with its line; clicking it goes to the line
		open(script);
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("// a comment\nvoid main()\n{\n    int x = ;\n}\n"));
		pluginAction(menu, QStringLiteral("Compile NWScript"))->trigger();
		auto* errors = logger->findChild<QTreeWidget*>(QStringLiteral("errorsList"));
		QVERIFY(errors);
		QTRY_VERIFY2(errors->topLevelItemCount() >= 1, qPrintable(console->toPlainText()));
		QCOMPARE(errors->topLevelItem(0)->text(2), QStringLiteral("test_script.nss"));
		QCOMPARE(errors->topLevelItem(0)->text(3), QStringLiteral("4"));
		QCOMPARE(logger->findChild<QTabWidget*>(QStringLiteral("loggerTabs"))->currentIndex(), 0);
		QVERIFY(logger->findChild<QToolButton*>(QStringLiteral("errorsToggle"))->text().startsWith(QStringLiteral("(")));
		sci(SCI_GOTOPOS, 0);
		emit errors->itemClicked(errors->topLevelItem(0), 0);
		QTRY_COMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 3);
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(good.constData()));
		_npp->command(IDM_FILE_SAVE);

		// Import NWScript definitions (hidden until the auto-completion file is installed): the parse summary, the
		// keywords in NWScript-Npp.xml, the auto-completion file and the engine objects (.bin) are written
		const QString autoComplete = QStringLiteral(NPLX_TEST_SOURCE_DATA_DIR) + QStringLiteral("/autoCompletion/nwscript.xml");
		QVERIFY(!QFile::exists(autoComplete));
		QAction* import = pluginAction(menu, QStringLiteral("Import NWScript definitions"));
		QVERIFY(import);
		import->setVisible(true);
		QString functions;
		QString restartQuestion;
		auto* importTimer = new QTimer(this);
		importTimer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(importTimer, &QTimer::timeout, this, [&, importTimer] {
			for (QWidget* w : QApplication::topLevelWidgets())
			{
				if (!w->isVisible())
					continue;
				if (auto* box = qobject_cast<QMessageBox*>(w))
				{
					if (box->text().startsWith(QStringLiteral("Warning: this action")))
						box->button(QMessageBox::Yes)->click();
					else
					{
						restartQuestion = box->text();
						importTimer->stop();
						box->button(QMessageBox::No)->click();
					}
					return;
				}
				if (auto* dialog = qobject_cast<QFileDialog*>(w))
				{
					dialog->selectFile(nwscript);
					if (auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")))
						name->setText(nwscript);
					static_cast<QDialog*>(dialog)->accept();
					return;
				}
				if (w->objectName() == QStringLiteral("NWScriptParseResults"))
				{
					functions = w->findChild<QLabel*>(QStringLiteral("functionsCount"))->text();
					QTimer::singleShot(0, w->findChild<QPushButton*>(QStringLiteral("yesButton")), &QPushButton::click);
					return;
				}
			}
		});
		importTimer->start(20);
		import->trigger();
		QTRY_VERIFY(!restartQuestion.isEmpty());
		QCOMPARE(functions, QStringLiteral("2"));
		QCOMPARE(restartQuestion, QStringLiteral("NotePadLX needs to be restarted for the new settings to be reflected. Do it now?"));
		QFile lexerConfig(confDir + QStringLiteral("/NWScript-Npp.xml"));
		QVERIFY(lexerConfig.open(QIODevice::ReadOnly));
		const QByteArray lexerText = lexerConfig.readAll();
		QVERIFY(lexerText.contains("<Keywords name=\"type6\">GetStringLength PrintString</Keywords>"));
		QVERIFY(lexerText.contains("<Keywords name=\"type2\">effect</Keywords>"));
		QFile autoCompleteFile(autoComplete);
		const bool autoCompleteWritten = autoCompleteFile.open(QIODevice::ReadOnly);
		const QByteArray autoCompleteText = autoCompleteFile.readAll();
		autoCompleteFile.close();
		QFile::remove(autoComplete); // in the source data folder
		QVERIFY(autoCompleteWritten);
		QVERIFY2(autoCompleteText.contains("<KeyWord name=\"PrintString\" func=\"yes\">"), autoCompleteText.constData());
		QVERIFY(autoCompleteText.contains("<Param name=\"string sString\"/>"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		iniText = ini.readAll();
		ini.close();
		QVERIFY2(iniText.contains("engineFunctionCount = 2"), iniText.constData());
		QVERIFY(QFileInfo(confDir + QStringLiteral("/NWScript-Npp-EngineObjects.bin")).size() < 1000);
		_npp->command(IDM_FILE_CLOSE);
	}

	void hiddenLexers()
	{
		if (!loaded("HiddenLexers"))
			QSKIP("HiddenLexers not built");
		const QString menu = QStringLiteral("HiddenLexers");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		const QString json = confDir + QStringLiteral("/HiddenLexers/HiddenLexers.json");
		// a missing config is written again (upstream's default, with asciidoc, markdown and stata) by Reread Config
		QFile jsonFile(json);
		QVERIFY(jsonFile.open(QIODevice::ReadOnly));
		const QByteArray empty = jsonFile.readAll(); // initTestCase's
		jsonFile.close();
		QVERIFY(QFile::remove(json));
		pluginAction(menu, QStringLiteral("Reread Config"))->trigger();
		QVERIFY(jsonFile.open(QIODevice::ReadOnly));
		const QByteArray defaults = jsonFile.readAll();
		jsonFile.close();
		QVERIFY(defaults.contains("\"do\": \"stata\""));

		// .do: Lexilla's stata lexer, with the config's keywords and colours
		QCOMPARE(lexerOf(QStringLiteral("analysis.do"), "regress price weight\n* a comment\nbyte x\n"), QByteArray("stata"));
		auto styleAt = [&](Sci_Position pos) { return int(sci(SCI_GETSTYLEAT, pos)); };
		QCOMPARE(styleAt(0), 9);                                   // SCE_STATA_WORD "regress"
		QCOMPARE(styleAt(sci(SCI_POSITIONFROMLINE, 1)), 1);        // SCE_STATA_COMMENT ("* ..." line)
		QCOMPARE(styleAt(sci(SCI_POSITIONFROMLINE, 2)), 8);        // SCE_STATA_TYPE "byte"
		QCOMPARE(sci(SCI_STYLEGETFORE, 9), 0xFF0000);              // "0000FF" (RRGGBB) = blue, BGR 0xFF0000
		QCOMPARE(sci(SCI_STYLEGETFORE, 4), 0x0000FF);              // number "FF0000" = red
		QCOMPARE(sci(SCI_STYLEGETBACK, 9), sci(SCI_STYLEGETBACK, STYLE_DEFAULT)); // empty: the theme's default

		// .adoc: asciidoc, bold/eolFilled header
		QCOMPARE(lexerOf(QStringLiteral("notes.adoc"), "= Title\n\nSome *strong* text\n"), QByteArray("asciidoc"));
		QCOMPARE(styleAt(0), 5);                                   // SCE_ASCIIDOC_HEADER1
		QVERIFY(sci(SCI_STYLEGETBOLD, 5));
		QVERIFY(sci(SCI_STYLEGETEOLFILLED, 5));
		QCOMPARE(sci(SCI_STYLEGETBACK, 5), 0xBFB6A2);              // "A2B6BF"
		QVERIFY(sci(SCI_STYLEGETITALIC, 4) && sci(SCI_STYLEGETUNDERLINE, 4)); // fontStyle 6

		// .md: markdown, with the option
		QCOMPARE(lexerOf(QStringLiteral("readme.md"), "# Head\n\ntext\n"), QByteArray("markdown"));
		QByteArray value(16, 0);
		sci(SCI_GETPROPERTY, reinterpret_cast<WPARAM>("lexer.markdown.header.eolfill"), reinterpret_cast<LPARAM>(value.data()));
		QCOMPARE(QByteArray(value.constData()), QByteArray("1"));

		// another extension keeps the editor's lexer
		QCOMPARE(lexerOf(QStringLiteral("plain.py"), "x = 1\n"), QByteArray("python"));

		// Edit Config File opens the JSON; saving it rereads it (a new extension), the current view too
		pluginAction(menu, QStringLiteral("Edit Config File: HiddenLexers.json"))->trigger();
		QCOMPARE(currentPath(), json);
		QByteArray changed = defaults;
		changed.replace("\"do\": \"stata\"", "\"do\": \"stata\",\n        \"abq\": \"abaqus\",\n        \"json\": \"asciidoc\"");
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(changed.constData()));
		_npp->command(IDM_FILE_SAVE);
		QCoreApplication::processEvents();
		char lexer[64] = {};
		sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
		QCOMPARE(QByteArray(lexer), QByteArray("asciidoc")); // HiddenLexers.json itself is now a .json for asciidoc
		QCOMPARE(lexerOf(QStringLiteral("model.abq"), "*HEADING\n"), QByteArray("abaqus"));

		// a broken file: the JSON error, the previous config stays
		pluginAction(menu, QStringLiteral("Edit Config File: HiddenLexers.json"))->trigger();
		QCOMPARE(currentPath(), json);
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("{ \"extensions\": "));
		QString error;
		answerMessageBox(QMessageBox::Ok, &error);
		_npp->command(IDM_FILE_SAVE);
		QTRY_VERIFY(!error.isEmpty());
		QVERIFY2(error.startsWith(QStringLiteral("JSON Error in HiddenLexers config: [json.exception.parse_error")), qPrintable(error));
		QCOMPARE(lexerOf(QStringLiteral("model2.abq"), "*HEADING\n"), QByteArray("abaqus"));
		// a data error (Reread Config)
		pluginAction(menu, QStringLiteral("Edit Config File: HiddenLexers.json"))->trigger();
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("{ \"extensions\": {} }"));
		error.clear();
		answerMessageBox(QMessageBox::Ok, &error);
		_npp->command(IDM_FILE_SAVE);
		QTRY_COMPARE(error, QStringLiteral("Data Error in HiddenLexers config: JSON must contain 'lexers' object"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(empty.constData())); // as the other tests had it
		_npp->command(IDM_FILE_SAVE);
		_npp->command(IDM_FILE_CLOSE);
		QCOMPARE(lexerOf(QStringLiteral("again.do"), "regress\n"), QByteArray("null"));

		// About
		QVERIFY(!checkAbout(pluginAction(menu, QStringLiteral("About HiddenLexers")), QStringLiteral("HiddenLexers"), QStringLiteral("HiddenLexers"),
			QStringLiteral("https://github.com/pryrt/NppPlugin-HiddenLexers")).isEmpty());
	}

	void discordRichPresence()
	{
		if (!loaded("DiscordRPC"))
			QSKIP("Discord Rich Presence not built");
		const QString menu = QStringLiteral("Discord Rich Presence");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());

		// a git workspace: remote origin over SSH, .gitignore with a private file
		QVERIFY(QDir(_tmp.path()).mkpath(QStringLiteral("ws/.git")) && QDir(_tmp.path()).mkpath(QStringLiteral("ws/src")));
		writeFile(QStringLiteral("ws/.git/config"), "[core]\n\tbare = false\n[remote \"origin\"]\n\turl = git@github.com:someone/project.git\n\tfetch = +refs/heads/*:refs/remotes/origin/*\n");
		writeFile(QStringLiteral("ws/.gitignore"), "# private\nsecret*\n");
		const QString main = writeFile(QStringLiteral("ws/src/main.cpp"), "int main() {}\n");
		const QString secret = writeFile(QStringLiteral("ws/secret.txt"), "password\n");

		FakeDiscord discord;
		QVERIFY(discord.start(qEnvironmentVariable("NPLX_DISCORD_IPC_DIR") + QStringLiteral("/discord-ipc-0")));
		open(main);
		// the worker connects within 2 s (its reconnection interval), with upstream's handshake
		QTRY_VERIFY_WITH_TIMEOUT(discord.connections() >= 1, 10000);
		QTRY_VERIFY_WITH_TIMEOUT(!discord.frames().isEmpty(), 5000);
		const auto handshake = discord.frames().first();
		QCOMPARE(handshake.first, 0u);
		QCOMPARE(handshake.second.value(QStringLiteral("client_id")).toString(), QStringLiteral("938157386068279366"));
		QCOMPARE(handshake.second.value(QStringLiteral("v")).toInt(), 1);
		sci(SCI_GOTOPOS, 3); // an SCN_UPDATEUI
		QTRY_COMPARE_WITH_TIMEOUT(discord.lastActivity().value(QStringLiteral("details")).toString(), QStringLiteral("Editing: main.cpp"), 5000);
		QJsonObject activity = discord.lastActivity();
		QCOMPARE(activity.value(QStringLiteral("state")).toString(), QStringLiteral("Size: 14 bytes"));
		QJsonObject assets = activity.value(QStringLiteral("assets")).toObject();
		QCOMPARE(assets.value(QStringLiteral("large_image")).toString(), QStringLiteral("cpp"));
		QCOMPARE(assets.value(QStringLiteral("large_text")).toString(), QStringLiteral("Editing a C++ file"));
		QCOMPARE(assets.value(QStringLiteral("small_image")).toString(), QStringLiteral("favicon"));
		QCOMPARE(assets.value(QStringLiteral("small_text")).toString(), QStringLiteral("NotePadLX"));
		QVERIFY(activity.value(QStringLiteral("timestamps")).toObject().value(QStringLiteral("start")).toInteger() > 1700000000);
		QVERIFY(!activity.contains(QStringLiteral("buttons")));
		const auto frame = discord.frames().last();
		QCOMPARE(frame.second.value(QStringLiteral("cmd")).toString(), QStringLiteral("SET_ACTIVITY"));
		QCOMPARE(frame.second.value(QStringLiteral("args")).toObject().value(QStringLiteral("pid")).toInteger(), qint64(::getpid()));

		// Options: an invalid ID is refused; new formats, the repository button and private files
		int step = 0;
		QString idError;
		auto* timer = new QTimer(this);
		timer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(timer, &QTimer::timeout, this, [&, timer] {
			QWidget* modal = QApplication::activeModalWidget();
			if (auto* box = qobject_cast<QMessageBox*>(modal))
			{
				idError = box->text();
				box->button(QMessageBox::Ok)->click();
				return;
			}
			if (!modal || modal->objectName() != QStringLiteral("DiscordRPCOptions"))
				return;
			auto* id = modal->findChild<QLineEdit*>(QStringLiteral("clientId"));
			auto* accept = modal->findChild<QPushButton*>(QStringLiteral("acceptButton"));
			if (step == 0)
			{
				QCOMPARE(id->text(), QString()); // the default ID
				QVERIFY(modal->findChild<QCheckBox*>(QStringLiteral("enableRpc"))->isChecked());
				QCOMPARE(modal->findChild<QLineEdit*>(QStringLiteral("detailsFormat"))->text(), QStringLiteral("Editing: %(file)"));
				QCOMPARE(modal->findChild<QComboBox*>(QStringLiteral("variables"))->itemText(0), QStringLiteral("%(column)"));
				id->setText(QStringLiteral("123"));
				step = 1;
				QTimer::singleShot(0, accept, &QPushButton::click);
			}
			else if (step == 1 && !idError.isEmpty())
			{
				id->clear();
				modal->findChild<QLineEdit*>(QStringLiteral("detailsFormat"))->setText(QStringLiteral("%(Lang) in %(workspace) line %(line)"));
				modal->findChild<QCheckBox*>(QStringLiteral("buttonRepository"))->setChecked(true);
				modal->findChild<QCheckBox*>(QStringLiteral("hidePrivateFiles"))->setChecked(true);
				step = 2;
				timer->stop();
				QTimer::singleShot(0, accept, &QPushButton::click);
			}
		});
		timer->start(20);
		pluginAction(menu, QStringLiteral("Options"))->trigger();
		QCOMPARE(step, 2);
		QCOMPARE(idError, QStringLiteral("The ID entered is invalid. The ID must be 17-19 digits"));
		QTRY_COMPARE_WITH_TIMEOUT(discord.lastActivity().value(QStringLiteral("details")).toString(), QStringLiteral("C++ in ws line 1"), 5000);
		activity = discord.lastActivity();
		const QJsonArray buttons = activity.value(QStringLiteral("buttons")).toArray();
		QCOMPARE(buttons.size(), 1);
		QCOMPARE(buttons.at(0).toObject().value(QStringLiteral("label")).toString(), QStringLiteral("View Repository"));
		QCOMPARE(buttons.at(0).toObject().value(QStringLiteral("url")).toString(), QStringLiteral("https://github.com/someone/project.git"));
		// the settings file (upstream's keys, yaml-cpp's quoting)
		QFile yaml(confDir + QStringLiteral("/DiscordRPC.yaml"));
		QVERIFY(yaml.open(QIODevice::ReadOnly));
		const QByteArray yamlText = yaml.readAll();
		yaml.close();
		QVERIFY2(yamlText.contains("detailsFormat: \"%(Lang) in %(workspace) line %(line)\"\n"), yamlText.constData());
		QVERIFY(yamlText.contains("stateFormat: \"Size: %(size)\"\n"));
		QVERIFY(yamlText.contains("largeTextFormat: Editing a %(LANG) file\n"));
		QVERIFY(yamlText.contains("buttonRepository: true\n") && yamlText.contains("hideIfPrivate: true\n"));
		QVERIFY(yamlText.contains("clientId: 938157386068279366\n") && yamlText.contains("idleTime: 300"));

		// a file of .gitignore: "Private File"
		open(secret);
		QTRY_COMPARE_WITH_TIMEOUT(discord.lastActivity().value(QStringLiteral("details")).toString(), QStringLiteral("Private File"), 5000);
		activity = discord.lastActivity();
		QVERIFY(!activity.contains(QStringLiteral("state")));
		QCOMPARE(activity.value(QStringLiteral("assets")).toObject().value(QStringLiteral("large_image")).toString(), QStringLiteral("favicon"));
		_npp->command(IDM_FILE_CLOSE);

		// Edit configuration file
		pluginAction(menu, QStringLiteral("Edit configuration file"))->trigger();
		QCOMPARE(currentPath(), yaml.fileName());
		_npp->command(IDM_FILE_CLOSE);

		// disabled: the connection is closed (OP_CLOSE)
		auto* disable = new QTimer(this);
		disable->setObjectName(QStringLiteral("answerMessageBox"));
		connect(disable, &QTimer::timeout, this, [disable] {
			QWidget* modal = QApplication::activeModalWidget();
			if (!modal || modal->objectName() != QStringLiteral("DiscordRPCOptions"))
				return;
			disable->stop();
			modal->findChild<QCheckBox*>(QStringLiteral("enableRpc"))->setChecked(false);
			QTimer::singleShot(0, modal->findChild<QPushButton*>(QStringLiteral("acceptButton")), &QPushButton::click);
		});
		disable->start(20);
		pluginAction(menu, QStringLiteral("Options"))->trigger();
		QTRY_COMPARE_WITH_TIMEOUT(discord.frames().last().first, 2u, 5000);

		// About
		QVERIFY(!checkAbout(pluginAction(menu, QStringLiteral("About")), QStringLiteral("DiscordRPC"), QStringLiteral("Discord Rich Presence"),
			QStringLiteral("https://github.com/Zukaritasu/notepadpp_rpc")).isEmpty());
		_npp->command(IDM_FILE_CLOSE);
	}

	void gitHubRepoViewer()
	{
		if (!loaded("GitHubRepoViewer"))
			QSKIP("GitHub Repo Viewer not built");
		const QString menu = QStringLiteral("GitHub Repo Viewer");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		qputenv("NPLX_NO_KEYRING", "1"); // the token in the ini, as upstream

		// api.github.com
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		QStringList requests;
		QList<QJsonObject> puts;
		int putCount = 0;
		auto repo = [](const QString& name, const QString& branch) {
			return QJsonObject { { QStringLiteral("full_name"), QStringLiteral("octo/") + name }, { QStringLiteral("name"), name },
				{ QStringLiteral("default_branch"), branch }, { QStringLiteral("owner"), QJsonObject { { QStringLiteral("login"), QStringLiteral("octo") } } } };
		};
		auto entry = [](const QString& name, const QString& path, const QString& type) {
			return QJsonObject { { QStringLiteral("name"), name }, { QStringLiteral("path"), path }, { QStringLiteral("type"), type } };
		};
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* s = server.nextPendingConnection();
			auto buffer = std::make_shared<QByteArray>();
			connect(s, &QTcpSocket::readyRead, s, [&, s, buffer] {
				*buffer += s->readAll();
				const qsizetype end = buffer->indexOf("\r\n\r\n");
				if (end < 0)
					return;
				const QByteArray head = buffer->left(end);
				const qsizetype lenAt = head.toLower().indexOf("content-length:");
				const int length = lenAt < 0 ? 0 : head.mid(lenAt + 15, head.indexOf('\r', lenAt) - lenAt - 15).trimmed().toInt();
				if (buffer->size() < end + 4 + length)
					return;
				const QList<QByteArray> first = head.left(head.indexOf('\r')).split(' ');
				const QString method = QString::fromLatin1(first.value(0)), path = QString::fromLatin1(first.value(1));
				const bool authorized = head.contains("Authorization: Bearer secret\r\n") && head.toLower().contains("x-github-api-version: 2022-11-28");
				requests << method + QLatin1Char(' ') + path;
				const QByteArray payload = buffer->mid(end + 4, length);
				buffer->remove(0, end + 4 + length);
				QByteArray status = "200 OK", body;
				if (!authorized)
				{
					status = "401 Unauthorized";
					body = "{\"message\":\"Bad credentials\"}";
				}
				else if (path.startsWith(QLatin1String("/user/repos?per_page=100&sort=full_name&affiliation=owner,collaborator,organization_member&page=1")))
					body = QJsonDocument(QJsonArray { repo(QStringLiteral("beta"), QStringLiteral("main")), repo(QStringLiteral("alpha"), QStringLiteral("dev")) }).toJson();
				else if (path == QLatin1String("/repos/octo/alpha/contents/?ref=dev"))
					body = QJsonDocument(QJsonArray { entry(QStringLiteral("README.md"), QStringLiteral("README.md"), QStringLiteral("file")),
											 entry(QStringLiteral("src"), QStringLiteral("src"), QStringLiteral("dir")), entry(QStringLiteral("a.txt"), QStringLiteral("a.txt"), QStringLiteral("file")) })
							   .toJson();
				else if (path == QLatin1String("/repos/octo/alpha/contents/src?ref=dev"))
					body = QJsonDocument(QJsonArray { entry(QStringLiteral("main.c"), QStringLiteral("src/main.c"), QStringLiteral("file")) }).toJson();
				else if (method == QLatin1String("GET") && path == QLatin1String("/repos/octo/alpha/contents/src/main.c?ref=dev"))
				{
					QByteArray b64 = QByteArray("int main(){}\n").toBase64();
					b64.insert(8, "\n"); // GitHub wraps its base64
					body = QJsonDocument(QJsonObject { { QStringLiteral("encoding"), QStringLiteral("base64") }, { QStringLiteral("content"), QString::fromLatin1(b64) },
											 { QStringLiteral("sha"), QStringLiteral("sha1") } })
							   .toJson();
				}
				else if (method == QLatin1String("PUT") && path == QLatin1String("/repos/octo/alpha/contents/src/main.c"))
				{
					puts << QJsonDocument::fromJson(payload).object();
					if (++putCount == 1)
						body = "{\"content\":{\"sha\":\"sha2\"}}";
					else
					{
						status = "409 Conflict";
						body = "{\"message\":\"sha does not match\"}";
					}
				}
				else
				{
					status = "404 Not Found";
					body = "{\"message\":\"Not Found\"}";
				}
				s->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				s->disconnectFromHost();
			});
			connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
		});
		qputenv("NPLX_GITHUBREPOVIEWER_API", QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()).toUtf8());

		// no token: the panel shows empty, Refresh asks for the token
		pluginAction(menu, QStringLiteral("Show GitHub Panel"))->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("GitHubRepoViewerPanel"));
		QVERIFY(panel && panel->isVisible());
		auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("githubTree"));
		QVERIFY(requests.isEmpty());
		QString msg;
		answerMessageBox(QMessageBox::Ok, &msg);
		pluginAction(menu, QStringLiteral("Refresh Repositories"))->trigger();
		QCOMPARE(msg, QStringLiteral("Please set your GitHub Personal Access Token first:\nPlugins -> GitHub Repo Viewer -> Settings."));

		// Settings: the token, then the repositories (sorted)
		auto* settings = new QTimer(this);
		settings->setObjectName(QStringLiteral("answerMessageBox"));
		connect(settings, &QTimer::timeout, this, [settings] {
			QWidget* modal = QApplication::activeModalWidget();
			if (!modal || modal->objectName() != QStringLiteral("GitHubRepoViewerSettings"))
				return;
			settings->stop();
			auto* token = modal->findChild<QLineEdit*>(QStringLiteral("githubToken"));
			QCOMPARE(token->echoMode(), QLineEdit::Password);
			token->setText(QStringLiteral(" secret "));
			QTimer::singleShot(0, modal->findChild<QPushButton*>(QStringLiteral("saveButton")), &QPushButton::click);
		});
		settings->start(20);
		pluginAction(menu, QStringLiteral("Settings (Token)..."))->trigger();
		QCOMPARE(tree->topLevelItemCount(), 2);
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("octo/alpha"));
		QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("octo/beta"));
		QFile ini(confDir + QStringLiteral("/GitHubRepoViewer.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		QVERIFY(ini.readAll().startsWith("token=secret\nfilter=\n"));
		ini.close();

		// the filter
		auto* filter = panel->findChild<QLineEdit*>(QStringLiteral("githubFilter"));
		filter->setText(QStringLiteral("ALP"));
		QCOMPARE(tree->topLevelItemCount(), 1);
		filter->setText(QStringLiteral("zzz"));
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("(no repositories match the filter)"));
		filter->clear();

		// a repository, folders first; a folder; a file opened from the cache
		QTreeWidgetItem* alpha = tree->topLevelItem(0);
		alpha->setExpanded(true);
		QCOMPARE(alpha->childCount(), 3);
		QCOMPARE(alpha->child(0)->text(0), QStringLiteral("src"));
		QCOMPARE(alpha->child(1)->text(0), QStringLiteral("a.txt"));
		QCOMPARE(alpha->child(2)->text(0), QStringLiteral("README.md"));
		QCOMPARE(alpha->child(2)->toolTip(0), QStringLiteral("README.md"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		QVERIFY(ini.readAll().contains("expanded=octo/alpha\n"));
		ini.close();
		QTreeWidgetItem* src = alpha->child(0);
		src->setExpanded(true);
		QCOMPARE(src->childCount(), 1);
		QTreeWidgetItem* mainC = src->child(0);
		QCOMPARE(mainC->toolTip(0), QStringLiteral("src/main.c"));
		emit tree->itemDoubleClicked(mainC, 0);
		const QString cached = confDir + QStringLiteral("/GitHubRepoViewerCache/octo/alpha/dev/src/main.c");
		QCOMPARE(currentPath(), cached);
		QCOMPARE(text(), QStringLiteral("int main(){}\n"));

		// Ctrl+S pushes it (the sha, the branch, base64); a second push is refused (409)
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("int main(){ return 0; }\n"));
		msg.clear();
		answerMessageBox(QMessageBox::Ok, &msg);
		_npp->command(IDM_FILE_SAVE);
		QCOMPARE(msg, QStringLiteral("Pushed to octo/alpha:\nsrc/main.c"));
		QCOMPARE(puts.size(), 1);
		QCOMPARE(puts[0].value(QStringLiteral("sha")).toString(), QStringLiteral("sha1"));
		QCOMPARE(puts[0].value(QStringLiteral("branch")).toString(), QStringLiteral("dev"));
		QCOMPARE(QByteArray::fromBase64(puts[0].value(QStringLiteral("content")).toString().toLatin1()), QByteArray("int main(){ return 0; }\n"));
		QCOMPARE(puts[0].value(QStringLiteral("message")).toString(), QStringLiteral("Update src/main.c via NotePadLX GitHub Repo Viewer"));
		sci(SCI_APPENDTEXT, 2, reinterpret_cast<LPARAM>("//"));
		msg.clear();
		answerMessageBox(QMessageBox::Ok, &msg);
		_npp->command(IDM_FILE_SAVE);
		QCOMPARE(puts.size(), 2);
		QCOMPARE(puts[1].value(QStringLiteral("sha")).toString(), QStringLiteral("sha2")); // the sha of the first push
		QCOMPARE(msg, QStringLiteral("Push failed (status 409).\n\n{\"message\":\"sha does not match\"}"));
		_npp->command(IDM_FILE_CLOSE);

		// the context menu: Copy raw URL of a file, Copy GitHub URL of a folder
		auto contextMenu = [&](QTreeWidgetItem* item, const QString& action) {
			auto* t = new QTimer(this);
			t->setObjectName(QStringLiteral("answerMessageBox"));
			connect(t, &QTimer::timeout, this, [t, action] {
				auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
				if (!popup || popup->objectName() != QStringLiteral("githubContextMenu"))
					return;
				t->stop();
				for (QAction* a : popup->actions())
					if (a->text() == action)
					{
						popup->setActiveAction(a);
						QTest::keyClick(popup, Qt::Key_Return);
					}
			});
			t->start(20);
			tree->scrollToItem(item);
			emit tree->customContextMenuRequested(tree->visualItemRect(item).center());
		};
		contextMenu(mainC, QStringLiteral("Copy raw URL"));
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("https://raw.githubusercontent.com/octo/alpha/dev/src/main.c"));
		contextMenu(src, QStringLiteral("Copy GitHub URL"));
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("https://github.com/octo/alpha/tree/dev/src"));
		contextMenu(alpha, QStringLiteral("Copy repo name"));
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("octo/alpha"));

		// About; the panel hidden again
		QVERIFY(checkAbout(pluginAction(menu, QStringLiteral("About")), QStringLiteral("GitHubRepoViewer"), QStringLiteral("GitHub Repo Viewer"),
			QStringLiteral("https://github.com/ufoptg/GitHubRepoViewer")).contains(QStringLiteral("Lists every repository")));
		pluginAction(menu, QStringLiteral("Show GitHub Panel"))->trigger();
		QVERIFY(!panel->isVisible());
		qunsetenv("NPLX_GITHUBREPOVIEWER_API");
	}

	void snippets()
	{
		if (!loaded("Snippets"))
			QSKIP("Snippets not built");
		const QString menu = QStringLiteral("Snippets");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile::remove(confDir + QStringLiteral("/NppSnippets.sqlite"));

		// runs `step` on the modal widget named `name` (once)
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto click = [](QWidget* w, const QString& button) { QTimer::singleShot(0, w->findChild<QPushButton*>(button), &QPushButton::click); };
		// chooses `action` in the popup menu named `name`
		auto choose = [this](const QString& name, const QString& action) {
			auto* t = new QTimer(this);
			t->setObjectName(QStringLiteral("answerMessageBox"));
			connect(t, &QTimer::timeout, this, [t, name, action] {
				auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
				if (!popup || popup->objectName() != name)
					return;
				t->stop();
				for (QAction* a : popup->actions())
					if (a->text() == action)
					{
						QVERIFY2(a->isEnabled(), qPrintable(action));
						popup->setActiveAction(a);
						QTest::keyClick(popup, Qt::Key_Return);
					}
			});
			t->start(20);
		};

		// the panel on a C++ file: the template database copied, the libraries for C++ and for all languages
		const QString cpp = writeFile(QStringLiteral("snip.cpp"), "int x;\n");
		open(cpp);
		pluginAction(menu, QStringLiteral("Snippets"))->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("SnippetsConsole"));
		QVERIFY(panel && panel->isVisible());
		QVERIFY(pluginAction(menu, QStringLiteral("Snippets"))->isChecked());
		QVERIFY(QFile::exists(confDir + QStringLiteral("/NppSnippets.sqlite")));
		auto* combo = panel->findChild<QComboBox*>(QStringLiteral("snippetsLibrary"));
		auto* filter = panel->findChild<QLineEdit*>(QStringLiteral("snippetsFilter"));
		auto* list = panel->findChild<QListWidget*>(QStringLiteral("snippetsList"));
		QStringList libs;
		for (int i = 0; i < combo->count(); i++)
			libs << combo->itemText(i);
		QCOMPARE(libs, (QStringList { QStringLiteral("ANSI-characters"), QStringLiteral("C Commands"), QStringLiteral("C++ Commands"), QStringLiteral("Templates") }));
		QCOMPARE(combo->currentText(), QStringLiteral("C Commands")); // the first one for the language

		// Templates (remembered for C++), the filter, a snippet that starts a new SQL document
		combo->setCurrentIndex(3);
		emit combo->activated(3);
		QVERIFY(list->count() > 5);
		filter->setText(QStringLiteral("SQL"));
		emit filter->textEdited(filter->text());
		QStringList names;
		for (int i = 0; i < list->count(); i++)
			names << list->item(i)->text();
		QCOMPARE(names, (QStringList { QStringLiteral("SQL - DELETE"), QStringLiteral("SQL - INSERT"), QStringLiteral("SQL - SELECT"), QStringLiteral("SQL - UPDATE") }));
		QTest::keyClick(filter, Qt::Key_Down);
		QTest::keyClick(filter, Qt::Key_Down);
		QTest::keyClick(filter, Qt::Key_Down);
		QCOMPARE(list->currentItem()->text(), QStringLiteral("SQL - SELECT"));
		QTest::keyClick(filter, Qt::Key_Return);
		QVERIFY(currentPath() != cpp);
		QCOMPARE(_npp->getCurrentBuffer()->getLangType(), L_SQL);
		QCOMPARE(text(), QStringLiteral("-- Comment\nSELECT *\nFROM Table\nWHERE Col = 1;"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), sci(SCI_GETANCHOR));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 18); // the cursor between before and after
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		QCOMPARE(currentPath(), cpp);
		QCOMPARE(combo->currentText(), QStringLiteral("Templates")); // the panel read again on switching back: the last used one

		// Add... with the edit dialog (the name is required), inserted around the selection
		QString msg;
		onModal(QStringLiteral("SnippetsEditSnippet"), [&](QWidget* dlg) {
			answerMessageBox(QMessageBox::Ok, &msg);
			click(dlg, QStringLiteral("okButton")); // no name
			QTimer::singleShot(200, dlg, [this, dlg, click] {
				dlg->findChild<QLineEdit*>(QStringLiteral("snippetName"))->setText(QStringLiteral("Bold"));
				dlg->findChild<QPlainTextEdit*>(QStringLiteral("beforeSelection"))->setPlainText(QStringLiteral("<b>"));
				dlg->findChild<QPlainTextEdit*>(QStringLiteral("afterSelection"))->setPlainText(QStringLiteral("</b>\n"));
				QVERIFY(!dlg->findChild<QComboBox*>(QStringLiteral("newDocumentLang"))->isEnabled());
				click(dlg, QStringLiteral("okButton"));
			});
		});
		choose(QStringLiteral("snippetsSnippetMenu"), QStringLiteral("&Add..."));
		emit list->customContextMenuRequested(QPoint(1, 1));
		QCOMPARE(msg, QStringLiteral("Name needs to be entered!"));
		QVERIFY(list->findItems(QStringLiteral("Bold"), Qt::MatchExactly).size() == 1);
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("a word b"));
		sci(SCI_SETSEL, 2, 6);
		list->setCurrentItem(list->findItems(QStringLiteral("Bold"), Qt::MatchExactly).first());
		QTest::keyClick(list, Qt::Key_Return);
		QCOMPARE(text(), QStringLiteral("a <b>word</b>\n b"));
		QCOMPARE(sci(SCI_GETANCHOR), 5);
		QCOMPARE(sci(SCI_GETCURRENTPOS), 9); // the selection kept

		// Edit...: Replace selection (the after text is then disabled)
		onModal(QStringLiteral("SnippetsEditSnippet"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QPlainTextEdit*>(QStringLiteral("afterSelection"))->toPlainText(), QStringLiteral("</b>\n"));
			dlg->findChild<QCheckBox*>(QStringLiteral("replaceSelection"))->setChecked(true);
			QVERIFY(!dlg->findChild<QPlainTextEdit*>(QStringLiteral("afterSelection"))->isEnabled());
			dlg->findChild<QPlainTextEdit*>(QStringLiteral("beforeSelection"))->setPlainText(QStringLiteral("X"));
			dlg->findChild<QLineEdit*>(QStringLiteral("snippetName"))->setText(QStringLiteral("Cross"));
			click(dlg, QStringLiteral("okButton"));
		});
		const QRect boldRect = list->visualItemRect(list->findItems(QStringLiteral("Bold"), Qt::MatchExactly).first());
		choose(QStringLiteral("snippetsSnippetMenu"), QStringLiteral("&Edit..."));
		emit list->customContextMenuRequested(boldRect.center());
		QCOMPARE(list->currentItem()->text(), QStringLiteral("Cross"));
		sci(SCI_SETSEL, 5, 9); // "word"
		emit list->itemDoubleClicked(list->currentItem());
		QCOMPARE(text(), QStringLiteral("a <b>X</b>\n</b>\n b")); // as upstream, the after text is still inserted
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("a <b>word</b>\n b"));

		// Duplicate... and Delete...
		answerMessageBox(QMessageBox::Yes);
		choose(QStringLiteral("snippetsSnippetMenu"), QStringLiteral("Dup&licate..."));
		emit list->customContextMenuRequested(list->visualItemRect(list->findItems(QStringLiteral("Cross"), Qt::MatchExactly).first()).center());
		QCOMPARE(list->findItems(QStringLiteral("Cross - Dup"), Qt::MatchExactly).size(), 1);
		const int count = list->count();
		msg.clear();
		answerMessageBox(QMessageBox::Yes, &msg);
		choose(QStringLiteral("snippetsSnippetMenu"), QStringLiteral("&Delete..."));
		emit list->customContextMenuRequested(list->visualItemRect(list->findItems(QStringLiteral("Cross - Dup"), Qt::MatchExactly).first()).center());
		QCOMPARE(msg, QStringLiteral("Are you sure you want to delete the snippet:\nCross - Dup"));
		QCOMPARE(list->count(), count - 1);

		// Add from selection: the name guessed from the first line
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("\n  first line\nsecond\n"));
		sci(SCI_SELECTALL);
		onModal(QStringLiteral("SnippetsEditSnippet"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("snippetName"))->text(), QStringLiteral("first line"));
			QCOMPARE(dlg->findChild<QPlainTextEdit*>(QStringLiteral("beforeSelection"))->toPlainText(), QStringLiteral("\n  first line\nsecond\n"));
			click(dlg, QStringLiteral("cancelButton"));
		});
		choose(QStringLiteral("snippetsSnippetMenu"), QStringLiteral("Add from &selection..."));
		emit list->customContextMenuRequested(QPoint(1, 1));
		QVERIFY(list->findItems(QStringLiteral("first line"), Qt::MatchExactly).isEmpty());

		// a new library (for C++), sorted by Sort: Move up/down
		onModal(QStringLiteral("SnippetsEditLibrary"), [&](QWidget* dlg) {
			dlg->findChild<QLineEdit*>(QStringLiteral("libraryName"))->setText(QStringLiteral("Mine"));
			dlg->findChild<QLineEdit*>(QStringLiteral("createdBy"))->setText(QStringLiteral("me"));
			dlg->findChild<QCheckBox*>(QStringLiteral("sortAlphabetic"))->setChecked(false);
			click(dlg, QStringLiteral("okButton"));
		});
		choose(QStringLiteral("snippetsLibraryMenu"), QStringLiteral("&New library..."));
		emit combo->customContextMenuRequested(QPoint(1, 1));
		QCOMPARE(combo->itemText(combo->count() - 1), QStringLiteral("Mine"));
		combo->setCurrentIndex(combo->count() - 1);
		emit combo->activated(combo->count() - 1);
		QCOMPARE(list->count(), 0);
		for (const QString& name : { QStringLiteral("zeta"), QStringLiteral("alpha") })
		{
			onModal(QStringLiteral("SnippetsEditSnippet"), [&, name](QWidget* dlg) {
				dlg->findChild<QLineEdit*>(QStringLiteral("snippetName"))->setText(name);
				dlg->findChild<QPlainTextEdit*>(QStringLiteral("beforeSelection"))->setPlainText(name);
				click(dlg, QStringLiteral("okButton"));
			});
			choose(QStringLiteral("snippetsSnippetMenu"), QStringLiteral("&Add..."));
			emit list->customContextMenuRequested(QPoint(1, 1));
		}
		QCOMPARE(combo->currentText(), QStringLiteral("Mine"));
		QCOMPARE(list->count(), 2);
		QCOMPARE(list->item(0)->text(), QStringLiteral("zeta")); // by Sort
		choose(QStringLiteral("snippetsSnippetMenu"), QStringLiteral("Move &up..."));
		emit list->customContextMenuRequested(list->visualItemRect(list->item(1)).center());
		QCOMPARE(list->item(0)->text(), QStringLiteral("alpha"));

		// export it, delete it, import it again
		const QString exported = _tmp.filePath(QStringLiteral("mine.sqlite"));
		QFile::remove(exported);
		auto fileDialog = [&](const QString& path) {
			auto* t = new QTimer(this);
			t->setObjectName(QStringLiteral("answerMessageBox"));
			connect(t, &QTimer::timeout, this, [t, path] {
				auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
				if (!dialog)
					return;
				dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(path);
				static_cast<QDialog*>(dialog)->accept();
				if (!dialog->isVisible())
					t->stop();
			});
			t->start(20);
		};
		fileDialog(exported);
		choose(QStringLiteral("snippetsLibraryMenu"), QStringLiteral("&Export library..."));
		emit combo->customContextMenuRequested(QPoint(1, 1));
		QVERIFY(QFileInfo(exported).size() > 0);
		answerMessageBox(QMessageBox::Yes);
		choose(QStringLiteral("snippetsLibraryMenu"), QStringLiteral("&Delete library..."));
		emit combo->customContextMenuRequested(QPoint(1, 1));
		QVERIFY(combo->findText(QStringLiteral("Mine")) < 0);
		fileDialog(exported);
		onModal(QStringLiteral("SnippetsImportLibrary"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QComboBox*>(QStringLiteral("libraryName"))->currentText(), QStringLiteral("Mine"));
			click(dlg, QStringLiteral("okButton"));
		});
		choose(QStringLiteral("snippetsLibraryMenu"), QStringLiteral("&Import library..."));
		emit combo->customContextMenuRequested(QPoint(1, 1));
		const int mine = combo->findText(QStringLiteral("Mine"));
		QVERIFY(mine >= 0);
		combo->setCurrentIndex(mine);
		emit combo->activated(mine);
		QCOMPARE(list->count(), 2);
		QCOMPARE(list->item(0)->text(), QStringLiteral("alpha"));

		// Languages...: only for all languages (a general one with another one is refused)
		onModal(QStringLiteral("SnippetsEditLanguages"), [&](QWidget* dlg) {
			auto* langs = dlg->findChild<QTreeWidget*>(QStringLiteral("languageList"));
			QCOMPARE(langs->topLevelItem(0)->text(0), QStringLiteral("All"));
			QCOMPARE(langs->topLevelItem(2 + L_CPP)->checkState(0), Qt::Checked);
			langs->topLevelItem(0)->setCheckState(0, Qt::Checked);
			answerMessageBox(QMessageBox::Ok, &msg);
			click(dlg, QStringLiteral("okButton"));
			QTimer::singleShot(300, dlg, [langs, dlg, click] {
				langs->topLevelItem(2 + L_CPP)->setCheckState(0, Qt::Unchecked);
				click(dlg, QStringLiteral("okButton"));
			});
		});
		choose(QStringLiteral("snippetsLibraryMenu"), QStringLiteral("&Languages..."));
		emit combo->customContextMenuRequested(QPoint(1, 1));
		QCOMPARE(msg, QStringLiteral("A general language has been choosen,\nbut there is more then one language selected."));
		const QString py = writeFile(QStringLiteral("snip.py"), "x = 1\n");
		open(py);
		QVERIFY(combo->findText(QStringLiteral("Mine")) >= 0); // now for every language
		QVERIFY(combo->findText(QStringLiteral("C Commands")) < 0);
		_npp->command(IDM_FILE_CLOSE);

		// Options: Indent off; the toolbar note
		onModal(QStringLiteral("SnippetsOptions"), [&](QWidget* dlg) {
			QVERIFY(dlg->findChild<QCheckBox*>(QStringLiteral("indentSnippet"))->isChecked());
			dlg->findChild<QCheckBox*>(QStringLiteral("indentSnippet"))->setChecked(false);
			dlg->findChild<QCheckBox*>(QStringLiteral("toolbarIcon"))->setChecked(false);
			answerMessageBox(QMessageBox::Ok, &msg);
			click(dlg, QStringLiteral("okButton"));
		});
		pluginAction(menu, QStringLiteral("Options..."))->trigger();
		QCOMPARE(msg, QStringLiteral("Note that changing the toolbar icon only takes effect after restarting NotePadLX"));
		QFile ini(confDir + QStringLiteral("/NppSnippets.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QByteArray iniText = ini.readAll();
		ini.close();
		QVERIFY(iniText.contains("Indent=0"));
		QVERIFY(iniText.contains("ToolbarIcon=0"));
		QVERIFY(iniText.contains("Version=1.7.1"));

		// the focus commands; About; the panel closed again
		filter->setText(QStringLiteral("abc"));
		pluginAction(menu, QStringLiteral("Focus Filter Snippets"))->trigger();
		QCOMPARE(filter->selectedText(), QStringLiteral("abc"));
		QVERIFY(checkAbout(pluginAction(menu, QStringLiteral("About...")), QStringLiteral("Snippets"), QStringLiteral("Snippets"),
			QStringLiteral("https://www.fesevur.com/nppsnippets")).contains(QStringLiteral("Using SQLite: 3")));
		pluginAction(menu, QStringLiteral("Snippets"))->trigger();
		QVERIFY(!panel->isVisible());
		QVERIFY(!pluginAction(menu, QStringLiteral("Snippets"))->isChecked());
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppTags()
	{
		if (!loaded("NppTags"))
			QSKIP("NppTags not built");
		const QString menu = QStringLiteral("NppTags");
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto click = [](QWidget* w, const QString& button) { QTimer::singleShot(0, w->findChild<QPushButton*>(button), &QPushButton::click); };
		auto choose = [this](const QString& name, const QString& action) {
			auto* t = new QTimer(this);
			t->setObjectName(QStringLiteral("answerMessageBox"));
			connect(t, &QTimer::timeout, this, [t, name, action] {
				auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
				if (!popup || popup->objectName() != name)
					return;
				t->stop();
				for (QAction* a : popup->actions())
					if (a->text() == action)
					{
						popup->setActiveAction(a);
						QTest::keyClick(popup, Qt::Key_Return);
					}
			});
			t->start(20);
		};

		// a project, and a ctags that writes a known tags file
		QDir(_tmp.path()).mkpath(QStringLiteral("tagsproj/sub"));
		const QString proj = _tmp.filePath(QStringLiteral("tagsproj"));
		writeFile(QStringLiteral("tagsproj/geo.h"), "struct Point {\n\tint x;\n};\n");
		const QString geoCpp = writeFile(QStringLiteral("tagsproj/geo.cpp"), "#include \"geo.h\"\n\nint add(int a, int b)\n{\n\treturn a + b + helper();\n}\nstatic int helper()\n{\n\treturn 0;\n}\n");
		writeFile(QStringLiteral("tagsproj/other.py"), "def helper():\n    pass\n");
		const QString deep = writeFile(QStringLiteral("tagsproj/sub/deep.cpp"), "int y = add(1, 2);\n");
		const QString argsFile = _tmp.filePath(QStringLiteral("ctags-args.txt"));
		const QString ctags = writeFile(QStringLiteral("fake-ctags"),
			"#!/bin/sh\n"
			"echo \"$PWD $*\" > '" + argsFile.toUtf8() + "'\n"
			"printf '!_TAG_FILE_FORMAT\\t2\\t/extended format/\\n' > tags\n"
			"printf 'Point\\tgeo.h\\t/^struct Point {$/;\"\\tkind:struct\\tline:1\\tlanguage:C++\\n' >> tags\n"
			"printf 'add\\tgeo.cpp\\t/^int add(int a, int b)$/;\"\\tkind:function\\tline:3\\tlanguage:C++\\tsignature:(int a, int b)\\n' >> tags\n"
			"printf 'helper\\tgeo.cpp\\t/^static int helper()$/;\"\\tkind:function\\tlanguage:C++\\tfile:\\tsignature:()\\n' >> tags\n"
			"printf 'helper\\tother.py\\t/^def helper():$/;\"\\tkind:function\\tline:1\\tlanguage:Python\\n' >> tags\n"
			"printf 'x\\tgeo.h\\t/^\\tint x;$/;\"\\tkind:member\\tline:2\\tlanguage:C++\\tstruct:Point\\taccess:public\\n' >> tags\n");
		QFile(ctags).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

		// the tree without a database
		open(geoCpp);
		pluginAction(menu, QStringLiteral("Show Tags Tree"))->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("NppTagsTree"));
		QVERIFY(panel && panel->isVisible());
		auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("tagsTree"));
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("Tags database not found"));
		QString msg;
		answerMessageBox(QMessageBox::Ok, &msg);
		pluginAction(menu, QStringLiteral("Jump to Tag"))->trigger();
		QCOMPARE(msg, QStringLiteral("Tags database not found!"));

		// Options: the depth is checked; the path to ctags
		onModal(QStringLiteral("NppTagsOptions"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("depth"))->text(), QStringLiteral("3"));
			dlg->findChild<QLineEdit*>(QStringLiteral("depth"))->setText(QStringLiteral("0"));
			dlg->findChild<QLineEdit*>(QStringLiteral("ctagsPath"))->setText(ctags);
			answerMessageBox(QMessageBox::Ok, &msg);
			click(dlg, QStringLiteral("okButton"));
			QTimer::singleShot(300, dlg, [dlg, click] {
				dlg->findChild<QLineEdit*>(QStringLiteral("depth"))->setText(QStringLiteral("3"));
				click(dlg, QStringLiteral("okButton"));
			});
		});
		pluginAction(menu, QStringLiteral("Options..."))->trigger();
		QCOMPARE(msg, QStringLiteral("Depth must be between 1 and 15"));

		// Generate: ctags in the file's folder with upstream's arguments, the tags file converted and deleted
		pluginAction(menu, QStringLiteral("Generate tags database"))->trigger();
		QFile args(argsFile);
		QVERIFY(args.open(QIODevice::ReadOnly));
		QCOMPARE(QString::fromUtf8(args.readAll()).trimmed(), proj + QStringLiteral(" -R -u --fields=+iKSlma geo.cpp geo.h other.py sub"));
		QVERIFY(QFile::exists(proj + QStringLiteral("/tags.sqlite")));
		QVERIFY(!QFile::exists(proj + QStringLiteral("/tags")));
		QCOMPARE(tree->topLevelItemCount(), 2);
		QTreeWidgetItem* cppRoot = tree->topLevelItem(0);
		QCOMPARE(cppRoot->text(0), QStringLiteral("C/C++"));
		QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("Python"));
		QVERIFY(cppRoot->isExpanded()); // the language of the current file
		QCOMPARE(cppRoot->childCount(), 2);
		QCOMPARE(cppRoot->child(0)->text(0), QStringLiteral("function"));
		QCOMPARE(cppRoot->child(1)->text(0), QStringLiteral("struct"));
		cppRoot->child(0)->setExpanded(true);
		QCOMPARE(cppRoot->child(0)->childCount(), 2);
		QCOMPARE(cppRoot->child(0)->child(0)->text(0), QStringLiteral("add(int a, int b)"));
		QTreeWidgetItem* helper = cppRoot->child(0)->child(1);
		QCOMPARE(helper->text(0), QStringLiteral("helper()"));
		cppRoot->child(1)->setExpanded(true);
		QTreeWidgetItem* point = cppRoot->child(1)->child(0);
		QCOMPARE(point->text(0), QStringLiteral("Point"));
		point->setExpanded(true);
		QCOMPARE(point->childCount(), 1);
		QTreeWidgetItem* member = point->child(0);
		QCOMPARE(member->text(0), QStringLiteral("x"));
		tree->topLevelItem(1)->setExpanded(true);
		QCOMPARE(tree->topLevelItem(1)->child(0)->text(0), QStringLiteral("function"));

		// double-click: a tag found by its pattern
		tree->setCurrentItem(helper);
		emit tree->itemDoubleClicked(helper, 0);
		QCOMPARE(currentPath(), geoCpp);
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 6);

		// Tag properties...; Database options...
		msg.clear();
		answerMessageBox(QMessageBox::Ok, &msg);
		choose(QStringLiteral("tagsTreeMenu"), QStringLiteral("&Tag properties..."));
		tree->scrollToItem(member);
		emit tree->customContextMenuRequested(tree->visualItemRect(member).center());
		QCOMPARE(msg, QStringLiteral("Tag Name: x\nLanguage: C/C++\nType: member\nFile: ") + proj + QStringLiteral("/geo.h\nMember of: Point\nDetails: struct:Point access:public"));
		msg.clear();
		answerMessageBox(QMessageBox::Ok, &msg);
		choose(QStringLiteral("tagsTreeMenu"), QStringLiteral("&Database options..."));
		emit tree->customContextMenuRequested(QPoint(1, 1));
		QCOMPARE(msg, QStringLiteral("Not implemented yet!"));

		// Jump to Tag with two tags: the select dialog starts on the one in the current file; Jump Back
		sci(SCI_GOTOPOS, static_cast<WPARAM>(sci(SCI_POSITIONFROMLINE, 4) + 18)); // in "helper" on line 5
		onModal(QStringLiteral("NppTagsSelectTag"), [&](QWidget* dlg) {
			auto* list = dlg->findChild<QTreeWidget*>(QStringLiteral("tagList"));
			QCOMPARE(list->topLevelItemCount(), 2);
			QCOMPARE(list->currentItem()->text(1), geoCpp);
			QCOMPARE(list->currentItem()->text(3), QStringLiteral("file:"));
			click(dlg, QStringLiteral("gotoButton"));
		});
		pluginAction(menu, QStringLiteral("Jump to Tag"))->trigger();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 6);
		pluginAction(menu, QStringLiteral("Jump Back"))->trigger();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 4);

		// from a sub-folder: the database one folder up; a single tag jumps directly
		open(deep);
		sci(SCI_GOTOPOS, 10); // in "add"
		pluginAction(menu, QStringLiteral("Jump to Tag"))->trigger();
		QCOMPARE(currentPath(), geoCpp);
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 2);
		pluginAction(menu, QStringLiteral("Jump Back"))->trigger(); // line 1 of deep.cpp is not stored (as upstream)
		QCOMPARE(currentPath(), geoCpp);
		open(deep);
		sci(SCI_GOTOPOS, 2); // in "int"
		msg.clear();
		answerMessageBox(QMessageBox::Ok, &msg);
		pluginAction(menu, QStringLiteral("Jump to Tag"))->trigger();
		QCOMPARE(msg, QStringLiteral("Tag 'int' not found!"));

		// About; the tree closed
		QVERIFY(checkAbout(pluginAction(menu, QStringLiteral("About...")), QStringLiteral("NppTags"), QStringLiteral("NppTags"),
			QStringLiteral("https://www.fesevur.com/npptags")).contains(QStringLiteral("Using SQLite: 3")));
		pluginAction(menu, QStringLiteral("Show Tags Tree"))->trigger();
		QVERIFY(!panel->isVisible());
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
	}

	void compose()
	{
		if (!loaded("Compose"))
			QSKIP("Compose not built");
		const QString menu = QStringLiteral("Compose");
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto click = [](QWidget* w, const QString& button) { QTimer::singleShot(0, w->findChild<QPushButton*>(button), &QPushButton::click); };
		// clicks a file dialog's button with the file name set, again until the dialog closes
		auto fileDialog = [this](const QString& path, const QString& button) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			auto seen = std::make_shared<bool>(false);
			connect(timer, &QTimer::timeout, this, [timer, path, button, seen] {
				auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
				if (dialog && dialog->objectName() == QLatin1String("ComposeUserDefinitionsDialog"))
				{
					*seen = true;
					if (!path.isEmpty())
						dialog->selectFile(path);
					if (auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")))
						name->setText(path);
					if (button.isEmpty())
						static_cast<QDialog*>(dialog)->accept();
					else
						dialog->findChild<QPushButton*>(button)->click();
					if (!dialog->isVisible())
						timer->stop();
				}
				else if (*seen)
					timer->stop();
			});
			timer->start(20);
		};
		QAction* enabled = pluginAction(menu, QStringLiteral("Enabled"));
		QVERIFY(!enabled->isChecked());
		enabled->trigger();
		QVERIFY(enabled->isChecked());

		newDocument("");
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(QApplication::focusWidget());
		QWidget* w = QApplication::focusWidget();
		auto typed = [&](const QString& keys) {
			sci(SCI_CLEARALL);
			QTest::keyClick(w, Qt::Key_Insert);
			QTest::keyClicks(w, keys);
			return text();
		};
		// explicit sequences, combining marks, an HTML entity, a hexadecimal code point with Enter
		QCOMPARE(typed(QStringLiteral("AE")), QStringLiteral("Æ"));
		QCOMPARE(typed(QStringLiteral("-L")), QStringLiteral("£"));
		QCOMPARE(typed(QStringLiteral("---")), QStringLiteral("—"));
		QCOMPARE(typed(QStringLiteral("&copy;")), QStringLiteral("©"));
		QCOMPARE(typed(QStringLiteral("'e")), QStringLiteral("é"));
		QCOMPARE(typed(QStringLiteral(".-a")), QStringLiteral("ǡ"));
		QCOMPARE(typed(QStringLiteral("&#8364;")), QStringLiteral("€"));
		QCOMPARE(typed(QStringLiteral("020ac\r")), QStringLiteral("€"));
		QCOMPARE(typed(QStringLiteral("&#x1F600;")), QString::fromUtf8("\xF0\x9F\x98\x80"));
		// an implicit combination ended by a key that is not part of it: the key is typed after it
		QCOMPARE(typed(QStringLiteral("'e!")), QStringLiteral("é!"));
		// [Up] and [Down] combining marks: a comma below
		sci(SCI_CLEARALL);
		QTest::keyClick(w, Qt::Key_Insert);
		QTest::keyClick(w, Qt::Key_Down);
		QTest::keyClicks(w, QStringLiteral(",s"));
		QCOMPARE(text(), QStringLiteral("ș"));
		// the compose key again ends a sequence with what it has
		sci(SCI_CLEARALL);
		QTest::keyClick(w, Qt::Key_Insert);
		QTest::keyClicks(w, QStringLiteral("e'")); // a base letter, then marks: more marks could follow
		QCOMPARE(text(), QString());
		QTest::keyClick(w, Qt::Key_Insert);
		QCOMPARE(text(), QStringLiteral("é"));
		// ... and starts the next one (as upstream): the compose key twice does what it does without Compose (overtype)
		QVERIFY(!sci(SCI_GETOVERTYPE));
		QTest::keyClick(w, Qt::Key_Insert);
		QVERIFY(sci(SCI_GETOVERTYPE));
		sci(SCI_SETOVERTYPE, 0);
		QTest::keyClick(w, Qt::Key_Insert);
		QTest::keyClick(w, Qt::Key_Insert);
		QVERIFY(sci(SCI_GETOVERTYPE));
		sci(SCI_SETOVERTYPE, 0);
		// a line edit too
		auto* edit = new QLineEdit;
		edit->setObjectName(QStringLiteral("composeTestEdit"));
		edit->show();
		edit->activateWindow();
		edit->setFocus();
		QTRY_COMPARE(QApplication::focusWidget(), edit);
		QTest::keyClick(edit, Qt::Key_Insert);
		QTest::keyClicks(edit, QStringLiteral("oe"));
		QCOMPARE(edit->text(), QStringLiteral("œ"));
		delete edit;
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(QApplication::focusWidget());
		w = QApplication::focusWidget();

		// Compose key...: Ctrl+Alt+P (upstream's value), then Backspace for none, which turns Compose off
		onModal(QStringLiteral("ComposeKeyDialog"), [&](QWidget* dlg) {
			auto* key = dlg->findChild<QLineEdit*>(QStringLiteral("composeKey"));
			QCOMPARE(key->text(), QKeySequence(Qt::Key_Insert).toString(QKeySequence::NativeText));
			QTest::keyClick(key, Qt::Key_P, Qt::ControlModifier | Qt::AltModifier);
			QCOMPARE(key->text(), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P).toString(QKeySequence::NativeText));
			click(dlg, QStringLiteral("okButton"));
		});
		pluginAction(menu, QStringLiteral("Compose key..."))->trigger();
		sci(SCI_CLEARALL);
		QTest::keyClick(w, Qt::Key_P, Qt::ControlModifier | Qt::AltModifier);
		QTest::keyClicks(w, QStringLiteral("ss"));
		QCOMPARE(text(), QStringLiteral("ß"));
		onModal(QStringLiteral("ComposeKeyDialog"), [&](QWidget* dlg) {
			auto* key = dlg->findChild<QLineEdit*>(QStringLiteral("composeKey"));
			QTest::keyClick(key, Qt::Key_Backspace);
			QCOMPARE(key->text(), QStringLiteral("None"));
			click(dlg, QStringLiteral("okButton"));
		});
		pluginAction(menu, QStringLiteral("Compose key..."))->trigger();
		QVERIFY(!enabled->isChecked());
		// Enabled without a key asks for one; Insert again
		onModal(QStringLiteral("ComposeKeyDialog"), [&](QWidget* dlg) {
			QTest::keyClick(dlg->findChild<QLineEdit*>(QStringLiteral("composeKey")), Qt::Key_Insert);
			click(dlg, QStringLiteral("okButton"));
		});
		enabled->trigger();
		QVERIFY(enabled->isChecked());

		// a user definitions file; an invalid one is refused; None turns them off
		const QString defs = writeFile(QStringLiteral("compose-user.jsonc"), "// mine\n{\n\"rx\" : \"\\u211E\",\n\"wf\" : \"one\\r\\ntwo\"\n}\n");
		const QString bad = writeFile(QStringLiteral("compose-bad.jsonc"), "{ \"rx\" : }\n");
		QAction* userDefs = pluginAction(menu, QStringLiteral("User definitions file..."));
		QVERIFY(!userDefs->isChecked());
		fileDialog(defs, QString());
		userDefs->trigger();
		QVERIFY(userDefs->isChecked());
		QCOMPARE(typed(QStringLiteral("rx")), QStringLiteral("℞"));
		QCOMPARE(typed(QStringLiteral("wf")), QStringLiteral("one\ntwo"));
		QCOMPARE(typed(QStringLiteral("AE")), QStringLiteral("Æ")); // the defaults stay
		QString msg;
		fileDialog(bad, QString());
		answerMessageBox(QMessageBox::Ok, &msg);
		QTimer::singleShot(1500, this, [&] { fileDialog(QString(), QStringLiteral("noneButton")); });
		userDefs->trigger();
		QCOMPARE(msg, QStringLiteral("Invalid JSON file"));
		QVERIFY(!userDefs->isChecked());
		QCOMPARE(typed(QStringLiteral("rx")), QStringLiteral("rx")); // no such sequence: typed as is

		// Edit: the file opens; saving it asks to load it
		fileDialog(defs, QStringLiteral("editButton"));
		userDefs->trigger();
		QCOMPARE(currentPath(), defs);
		msg.clear();
		answerMessageBox(QMessageBox::Yes, &msg);
		sci(SCI_APPENDTEXT, 1, reinterpret_cast<sptr_t>("\n"));
		_npp->command(IDM_FILE_SAVE);
		QCOMPARE(msg, QStringLiteral("Load this file as your user definitions file?"));
		QVERIFY(userDefs->isChecked());
		_npp->command(IDM_FILE_CLOSE);

		// New user definitions file: the model in a new JSON5 document
		pluginAction(menu, QStringLiteral("New user definitions file"))->trigger();
		QVERIFY(text().startsWith(QStringLiteral("// A user definitions file is a JSONC file")));
		QCOMPARE(int(sci(SCI_GETLEXER) != 0), 1);
		LangType lang = L_TEXT;
		_npp->nppMessage(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
		QCOMPARE(lang, L_JSON5);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// About
		onModal(QStringLiteral("ComposeAbout"), [&](QWidget* dlg) {
			const QString header = dlg->findChild<QLabel*>(QStringLiteral("aboutHeader"))->text();
			QVERIFY(header.startsWith(QStringLiteral("<b>composeNotePadLX</b>")));
			QVERIFY(header.indexOf(QStringLiteral("PluginsNotePadLX/ported/Compose")) < header.indexOf(QStringLiteral("https://github.com/Coises/Compose-for-NotepadPlusPlus")));
			QCOMPARE(dlg->windowTitle(), QStringLiteral("About composeNotePadLX"));
			dlg->findChild<QPushButton*>(QStringLiteral("okButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Help/About..."))->trigger();

		enabled->trigger();
		QVERIFY(!enabled->isChecked());
		sci(SCI_CLEARALL);
		QTest::keyClick(w, Qt::Key_Insert); // overtype again: Compose is off
		QVERIFY(sci(SCI_GETOVERTYPE));
		sci(SCI_SETOVERTYPE, 0);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		// the main window active again for the next tests (the line edit window took it)
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(_npp->isActiveWindow() && QApplication::focusWidget());
	}

	void collectionInterface()
	{
		if (!loaded("CollectionInterface"))
			QSKIP("CollectionInterface not built");
		const QString menu = QStringLiteral("CollectionInterface");
		const QString settings = QString::fromStdWString(NppParameters::getInstance().getUserPath());
		const QStringList written { QStringLiteral("/userDefineLangs/Foo_byBar.xml"), QStringLiteral("/autoCompletion/FooAC.xml"),
			QStringLiteral("/functionList/Foo_byBar.xml"), QStringLiteral("/functionList/overrideMap.xml"), QStringLiteral("/themes/Alpha.xml"),
			QStringLiteral("/userDefineLangs/Baz.xml") };
		auto cleanFiles = [&] {
			for (const QString& f : written)
				QFile::remove(settings + f);
		};
		cleanFiles();
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};

		// the collections on a local server
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		const QByteArray base = "http://127.0.0.1:" + QByteArray::number(server.serverPort());
		QStringList requests;
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* sock = server.nextPendingConnection();
			auto buffer = std::make_shared<QByteArray>();
			connect(sock, &QTcpSocket::readyRead, sock, [&, sock, buffer] {
				*buffer += sock->readAll();
				const qsizetype end = buffer->indexOf("\r\n\r\n");
				if (end < 0)
					return;
				const QByteArray head = buffer->left(end);
				const QString path = QString::fromLatin1(head.left(head.indexOf('\r')).split(' ').value(1));
				requests << path;
				QByteArray status = "200 OK", body;
				if (path == QLatin1String("/notepad-plus-plus/nppThemes/master/themes/.toc.json"))
					body = "[\"Zeta.xml\", \"Alpha.xml\"]";
				else if (path == QLatin1String("/notepad-plus-plus/userDefinedLanguages/refs/heads/master/udl-list.json"))
					body = "{\"UDLs\": [{\"id-name\": \"Foo_byBar\", \"display-name\": \"Foo &amp; Bar\", \"repository\": \"\", \"functionList\": true, \"autoCompletion\": \"FooAC\"},"
						   " {\"id-name\": \"Baz\", \"display-name\": \"Baz\", \"repository\": \"" + base + "/custom/Baz.xml\"},"
						   " {\"id-name\": \"NoRepo\", \"display-name\": \"No Repo\"}]}";
				else if (path == QLatin1String("/notepad-plus-plus/userDefinedLanguages/master/UDLs/Foo_byBar.xml"))
					body = "<NotepadPlus><UserLang name=\"Foo &amp; Bar\"/></NotepadPlus>\n";
				else if (path == QLatin1String("/notepad-plus-plus/userDefinedLanguages/master/autoCompletion/FooAC.xml"))
					body = "<NotepadPlus><AutoComplete/></NotepadPlus>\n";
				else if (path == QLatin1String("/notepad-plus-plus/userDefinedLanguages/master/functionList/Foo_byBar.xml"))
					body = "<NotepadPlus><functionList/></NotepadPlus>\n";
				else if (path == QLatin1String("/custom/Baz.xml"))
					body = "<NotepadPlus><UserLang name=\"Baz\"/></NotepadPlus>\n";
				else if (path == QLatin1String("/notepad-plus-plus/nppThemes/main/themes/Alpha.xml"))
					body = "<NotepadPlus><!-- Alpha --></NotepadPlus>\n";
				else
				{
					status = "404 Not Found";
					body = "404: Not Found";
				}
				sock->write("HTTP/1.1 " + status + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				sock->disconnectFromHost();
			});
		});

		// no connection: a message, no dialog
		QTcpServer closed;
		QVERIFY(closed.listen(QHostAddress::LocalHost));
		const quint16 closedPort = closed.serverPort();
		closed.close();
		qputenv("NPLX_COLLECTIONINTERFACE_BASE", "http://127.0.0.1:" + QByteArray::number(closedPort));
		QString msg;
		answerMessageBox(QMessageBox::Ok, &msg);
		pluginAction(menu, QStringLiteral("Collection Interface: Download"))->trigger();
		QVERIFY2(msg.startsWith(QStringLiteral("Could not connect to internet when trying to download\r\nhttp://127.0.0.1:")), qPrintable(msg));
		QVERIFY(msg.endsWith(QStringLiteral("/notepad-plus-plus/nppThemes/master/themes/.toc.json")));

		qputenv("NPLX_COLLECTIONINTERFACE_BASE", base);
		bool shown = false;
		onModal(QStringLiteral("CollectionInterfaceDialog"), [&](QWidget* dlg) {
			shown = true;
			auto* tabs = dlg->findChild<QTabBar*>(QStringLiteral("categoryTabs"));
			auto* list = dlg->findChild<QListWidget*>(QStringLiteral("fileList"));
			auto* alsoAC = dlg->findChild<QCheckBox*>(QStringLiteral("alsoAutoCompletion"));
			auto* alsoFL = dlg->findChild<QCheckBox*>(QStringLiteral("alsoFunctionList"));
			auto* label = dlg->findChild<QLabel*>(QStringLiteral("progressLabel"));
			auto* download = dlg->findChild<QPushButton*>(QStringLiteral("downloadButton"));
			QCOMPARE(label->text(), QStringLiteral("READY"));
			// the UDLs with a repository, sorted, by display name
			QCOMPARE(list->count(), 2);
			QCOMPARE(list->item(0)->text(), QStringLiteral("Baz"));
			QCOMPARE(list->item(1)->text(), QStringLiteral("Foo & Bar"));
			list->clearSelection();
			list->item(0)->setSelected(true);
			QVERIFY(!alsoAC->isEnabled() && !alsoFL->isEnabled());
			list->clearSelection();
			list->item(1)->setSelected(true);
			QVERIFY(alsoAC->isEnabled() && alsoFL->isEnabled());
			alsoAC->setChecked(true);
			alsoFL->setChecked(true);
			// with the FunctionList: overrideMap.xml updated
			QString question;
			answerMessageBox(QMessageBox::Yes, &question);
			download->click();
			QCOMPARE(question, QStringLiteral("You are downloading one or more FunctionList files.\r\n\r\nWould you like to update your overrideMap.xml to reference the new file(s)?"));
			QCOMPARE(label->text(), QStringLiteral("Downloading 100% [DONE]"));
			// the other tabs
			tabs->setCurrentIndex(1);
			QCOMPARE(tabs->tabText(1), QStringLiteral("AutoCompletion"));
			QVERIFY(!alsoAC->isVisible());
			QCOMPARE(list->count(), 1);
			QCOMPARE(list->item(0)->text(), QStringLiteral("Foo & Bar"));
			QCOMPARE(label->text(), QStringLiteral("READY"));
			tabs->setCurrentIndex(2);
			QCOMPARE(list->count(), 1);
			tabs->setCurrentIndex(3);
			QCOMPARE(list->count(), 2);
			QCOMPARE(list->item(0)->text(), QStringLiteral("Alpha.xml"));
			list->clearSelection();
			list->item(0)->setSelected(true);
			download->click();
			QCOMPARE(label->text(), QStringLiteral("Downloading 100% [DONE]"));
			// again: overwrite? No
			QString overwrite;
			answerMessageBox(QMessageBox::No, &overwrite);
			download->click();
			QCOMPARE(overwrite, QStringLiteral("The path\r\n") + settings + QStringLiteral("/themes/Alpha.xml\r\nalready exists.  Should I overwrite it?"));
			// a UDL with its own URL
			tabs->setCurrentIndex(0);
			list->clearSelection();
			list->item(0)->setSelected(true);
			download->click();
			// ?, then Close: restart? No
			bool helped = false;
			onModal(QStringLiteral("CollectionInterfaceHelp"), [&](QWidget* help) {
				helped = help->findChild<QPlainTextEdit*>(QStringLiteral("helpText"))->toPlainText().startsWith(QStringLiteral("Pick the category's tab"));
				help->findChild<QPushButton*>(QStringLiteral("closeButton"))->click();
			});
			dlg->findChild<QPushButton*>(QStringLiteral("helpButton"))->click();
			QVERIFY(helped);
			QString restart;
			answerMessageBox(QMessageBox::No, &restart);
			QTimer::singleShot(0, dlg->findChild<QPushButton*>(QStringLiteral("closeButton")), &QPushButton::click);
			QTRY_COMPARE(restart, QStringLiteral("Would you like to restart now?"));
		});
		pluginAction(menu, QStringLiteral("Collection Interface: Download"))->trigger();
		QVERIFY(shown);
		auto readFile = [](const QString& path) {
			QFile f(path);
			return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
		};
		QCOMPARE(readFile(settings + QStringLiteral("/userDefineLangs/Foo_byBar.xml")), QByteArray("<NotepadPlus><UserLang name=\"Foo &amp; Bar\"/></NotepadPlus>\n"));
		QCOMPARE(readFile(settings + QStringLiteral("/autoCompletion/FooAC.xml")), QByteArray("<NotepadPlus><AutoComplete/></NotepadPlus>\n"));
		QCOMPARE(readFile(settings + QStringLiteral("/functionList/Foo_byBar.xml")), QByteArray("<NotepadPlus><functionList/></NotepadPlus>\n"));
		QCOMPARE(readFile(settings + QStringLiteral("/themes/Alpha.xml")), QByteArray("<NotepadPlus><!-- Alpha --></NotepadPlus>\n"));
		QCOMPARE(readFile(settings + QStringLiteral("/userDefineLangs/Baz.xml")), QByteArray("<NotepadPlus><UserLang name=\"Baz\"/></NotepadPlus>\n"));
		// overrideMap.xml: NotePadLX's copy with the association added
		const QByteArray overrideMap = readFile(settings + QStringLiteral("/functionList/overrideMap.xml"));
		QVERIFY2(overrideMap.contains("<association id=\"Foo_byBar.xml\" userDefinedLangName=\"Foo &amp; Bar\"/>"), overrideMap.constData());
		QVERIFY(overrideMap.contains("langID="));
		QVERIFY(requests.contains(QStringLiteral("/custom/Baz.xml")));

		// Help: Download and About from the menu
		bool helped = false;
		onModal(QStringLiteral("CollectionInterfaceHelp"), [&](QWidget* help) {
			helped = true;
			help->findChild<QPushButton*>(QStringLiteral("closeButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Help: Download"))->trigger();
		QVERIFY(helped);
		QVERIFY(!checkAbout(pluginAction(menu, QStringLiteral("About")), QStringLiteral("CollectionInterface"), QStringLiteral("CollectionInterface"),
			QStringLiteral("https://github.com/pryrt/NppPlugin-CollectionInterface")).isEmpty());
		qunsetenv("NPLX_COLLECTIONINTERFACE_BASE");
		cleanFiles();
	}

	void rdmd()
	{
		if (!loaded("RDMD") || !loaded("RDMD_ja"))
			QSKIP("RDMD not built");
		const QString menu = QStringLiteral("RDMD for Notepad++");
		auto item = [&](const QString& name) {
			QAction* a = pluginAction(menu, name);
			if (!a)
				qWarning() << "no item" << name;
			return a;
		};
		// the submenus of the flat menu; the Japanese menu of the other localization
		QVERIFY(item(QStringLiteral("Web Sites/dlang pages/Downloads/GCC/Cygwin")));
		QVERIFY(pluginAction(QStringLiteral("RDMD for Notepad++ (Japanese)"), QStringLiteral("新しいHelloファイル/Python")));
		QVERIFY(item(QStringLiteral("Default compiler/dmd"))->isChecked());
		QVERIFY(!item(QStringLiteral("Default compiler/ldc2"))->isChecked());
		QVERIFY(item(QStringLiteral("x64"))->isChecked());
		QVERIFY(item(QStringLiteral("Enable rdmd"))->isChecked());
		QVERIFY(item(QStringLiteral("Close project"))->isChecked());

		// hello files: the template, a user's file in <config>/rdmd/hello
		item(QStringLiteral("New hello file/Python"))->trigger();
		QCOMPARE(text(), QStringLiteral("print(\"Hello, World!\")\n"));
		QCOMPARE(static_cast<int>(_npp->getCurrentBuffer()->getLangType()), static_cast<int>(L_PYTHON));
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile user(conf + QStringLiteral("/rdmd/hello/hello.rb"));
		QVERIFY(user.open(QIODevice::WriteOnly));
		user.write("puts 'mine'\n");
		user.close();
		item(QStringLiteral("New hello file/Ruby"))->trigger();
		QCOMPARE(text(), QStringLiteral("puts 'mine'\n"));
		QFile::remove(user.fileName());

		// radio groups; x32 and x64
		item(QStringLiteral("Build type/release"))->trigger();
		QVERIFY(item(QStringLiteral("Build type/release"))->isChecked());
		item(QStringLiteral("Build type/debug"))->trigger();
		QVERIFY(item(QStringLiteral("Build type/debug"))->isChecked());
		QVERIFY(!item(QStringLiteral("Build type/release"))->isChecked());
		item(QStringLiteral("x32"))->trigger();
		QVERIFY(item(QStringLiteral("x32"))->isChecked());
		QVERIFY(!item(QStringLiteral("x64"))->isChecked());

		// a fake dmd and rdmd in the PATH
		QDir(_tmp.path()).mkpath(QStringLiteral("rdmdbin"));
		const QString rdmdFake = writeFile(QStringLiteral("rdmdbin/rdmd"), "#!/bin/sh\necho \"rdmd-args: $*\"\n");
		const QString dmdFake = writeFile(QStringLiteral("rdmdbin/dmd"), "#!/bin/sh\necho \"dmd-args: $*\"\n");
		for (const QString& f : { rdmdFake, dmdFake })
			QFile(f).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
		const QByteArray oldPath = qgetenv("PATH");
		qputenv("PATH", _tmp.filePath(QStringLiteral("rdmdbin")).toLocal8Bit() + ':' + oldPath);
		const QByteArray oldShell = qgetenv("SHELL");
		qputenv("SHELL", "/bin/sh");

		// dmd: the file saved, cd to its folder, rdmd with the options
		QDir(_tmp.path()).mkpath(QStringLiteral("dproj/source"));
		writeFile(QStringLiteral("dproj/dub.json"), "{ \"name\": \"dproj\" }\n");
		const QString app = writeFile(QStringLiteral("dproj/source/app.d"), "void main() {}\n");
		open(app);
		item(QStringLiteral("dmd"))->trigger();
		QWidget* console = nullptr;
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->objectName() == QStringLiteral("RdmdConsole") && w->isVisible()) // (the Japanese build has one too)
				console = w;
		QVERIFY(console && console->isVisible());
		auto* out = console->findChild<QPlainTextEdit*>(QStringLiteral("rdmdConsoleOutput"));
		const QString dir = QFileInfo(app).absolutePath();
		QTRY_VERIFY_WITH_TIMEOUT(out->toPlainText().contains(QStringLiteral("rdmd-args: -m32 -debug -g ") + app), 10000);
		QVERIFY(out->toPlainText().contains(QStringLiteral("> cd \"") + dir + QStringLiteral("\"")));
		QCOMPARE(static_cast<int>(_npp->getCurrentBuffer()->getLangType()), static_cast<int>(L_D));

		// without rdmd: dmd itself; --main, -betterC
		item(QStringLiteral("Enable rdmd"))->trigger();
		item(QStringLiteral("--main"))->trigger();
		item(QStringLiteral("-betterC"))->trigger();
		item(QStringLiteral("dmd"))->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(out->toPlainText().contains(QStringLiteral("dmd-args: -m32 -betterC -debug -g -main ") + app), 10000);
		item(QStringLiteral("Enable rdmd"))->trigger();
		item(QStringLiteral("--main"))->trigger();
		item(QStringLiteral("-betterC"))->trigger();

		// Search and cd dub directory: the project is dub.json, the console in its folder
		item(QStringLiteral("Search and cd dub directory from this file"))->trigger();
		QVERIFY(item(QStringLiteral("Open project"))->isChecked());
		QVERIFY(!item(QStringLiteral("Close project"))->isChecked());
		const QString proj = _tmp.filePath(QStringLiteral("dproj"));
		QTRY_VERIFY_WITH_TIMEOUT(out->toPlainText().contains(QStringLiteral("> cd \"") + proj + QStringLiteral("\"")), 10000);
		item(QStringLiteral("Close project"))->trigger();
		QVERIFY(!item(QStringLiteral("Open project"))->isChecked());
		QVERIFY(item(QStringLiteral("Close project"))->isChecked());

		// Auto run: a shell script runs with bash in the console
		const QString script = writeFile(QStringLiteral("dproj/run.sh"), "echo rdmd-ran-$((40+2))\n");
		open(script);
		item(QStringLiteral("Auto run"))->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(out->toPlainText().contains(QStringLiteral("rdmd-ran-42")), 10000);

		// a typed line
		auto* in = console->findChild<QLineEdit*>(QStringLiteral("rdmdConsoleInput"));
		in->setText(QStringLiteral("echo typed-$((1+1))"));
		QMetaObject::invokeMethod(in, "returnPressed");
		QTRY_VERIFY_WITH_TIMEOUT(out->toPlainText().contains(QStringLiteral("typed-2")), 10000);

		// Close/Exit Console
		item(QStringLiteral("Close/Exit Console"))->trigger();
		QVERIFY(!console->isVisible());

		// About
		QVERIFY(checkAbout(item(QStringLiteral("About")), QStringLiteral("RDMD"), QStringLiteral("RDMD for Notepad++ (English)"),
			QStringLiteral("https://gitlab.com/dokutoku/rdmd-for-npp")).contains(QStringLiteral("License: GPL")));

		item(QStringLiteral("x64"))->trigger();
		item(QStringLiteral("Build type/plain"))->trigger();
		qputenv("PATH", oldPath);
		qputenv("SHELL", oldShell);
		_npp->activateWindow();
	}

	void virtualFolders()
	{
		if (!loaded("VirtualFolders"))
			QSKIP("VirtualFolders not built");
		const QString menu = QStringLiteral("VirtualFolders");
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		QDir(_tmp.path()).mkpath(QStringLiteral("vf"));
		const QString a = writeFile(QStringLiteral("vf/alpha.txt"), "alpha\n");
		const QString b = writeFile(QStringLiteral("vf/beta.txt"), "beta\n");
		const QString c = writeFile(QStringLiteral("vf/gamma.txt"), "gamma\n");
		open(a);
		open(b);
		open(c);

		// the panel: every open document, the current one selected
		pluginAction(menu, QStringLiteral("Show Virtual Folder Panel"))->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("VirtualFoldersPanel"));
		QVERIFY(panel && panel->isVisible());
		auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("virtualFoldersTree"));
		auto find = [tree](const QString& name) -> QTreeWidgetItem* {
			const auto items = tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive);
			return items.isEmpty() ? nullptr : items.first();
		};
		QVERIFY(find(QStringLiteral("alpha.txt")) && find(QStringLiteral("beta.txt")) && find(QStringLiteral("gamma.txt")));
		QCOMPARE(tree->currentItem(), find(QStringLiteral("gamma.txt")));
		QVERIFY(!find(QStringLiteral("gamma.txt"))->parent());

		auto contextMenu = [&](QTreeWidgetItem* item, const QString& action) {
			auto* t = new QTimer(this);
			t->setObjectName(QStringLiteral("answerMessageBox"));
			connect(t, &QTimer::timeout, this, [t, action] {
				auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
				if (!popup || popup->objectName() != QStringLiteral("virtualFoldersMenu"))
					return;
				t->stop();
				for (QAction* act : popup->actions())
					if (act->text() == action)
					{
						popup->setActiveAction(act);
						QTest::keyClick(popup, Qt::Key_Return);
					}
			});
			t->start(20);
			tree->scrollToItem(item);
			emit tree->customContextMenuRequested(tree->visualItemRect(item).center());
		};
		const QString storage = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/VirtualFolders/VFolders-storage.json");
		auto stored = [&] {
			QFile f(storage);
			if (!f.open(QIODevice::ReadOnly))
				return QJsonObject();
			return QJsonDocument::fromJson(f.readAll()).object();
		};

		// Wrap in folder: a "New Folder" in beta's place, beta in it; the file activates beta
		contextMenu(find(QStringLiteral("beta.txt")), QStringLiteral("Wrap in folder"));
		QTreeWidgetItem* folder = find(QStringLiteral("New Folder"));
		QVERIFY(folder);
		QCOMPARE(find(QStringLiteral("beta.txt"))->parent(), folder);
		QVERIFY(folder->isExpanded());
		QCOMPARE(currentPath(), b);
		QJsonObject root = stored();
		QCOMPARE(root.value(QStringLiteral("order")).toInt(), -1);
		QCOMPARE(root.value(QStringLiteral("folderList")).toArray().size(), 1);
		const QJsonObject jf = root.value(QStringLiteral("folderList")).toArray().at(0).toObject();
		QCOMPARE(jf.value(QStringLiteral("name")).toString(), QStringLiteral("New Folder"));
		QCOMPARE(jf.value(QStringLiteral("fileList")).toArray().at(0).toObject().value(QStringLiteral("path")).toString(), b);
		QCOMPARE(jf.value(QStringLiteral("fileList")).toArray().at(0).toObject().value(QStringLiteral("order")).toInt(),
			jf.value(QStringLiteral("order")).toInt() + 1);

		// Rename: an empty name is refused
		onModal(QStringLiteral("VirtualFoldersRename"), [&](QWidget* dlg) {
			auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("newName"));
			QCOMPARE(edit->text(), QStringLiteral("New Folder"));
			edit->setText(QStringLiteral("  "));
			QString msg;
			answerMessageBox(QMessageBox::Ok, &msg);
			dlg->findChild<QPushButton*>(QStringLiteral("okButton"))->click();
			QCOMPARE(msg, QStringLiteral("Name cannot be empty."));
			edit->setText(QStringLiteral("Work"));
			dlg->findChild<QPushButton*>(QStringLiteral("okButton"))->click();
		});
		contextMenu(folder, QStringLiteral("Rename"));
		QCOMPARE(folder->text(0), QStringLiteral("Work"));
		QCOMPARE(stored().value(QStringLiteral("folderList")).toArray().at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Work"));

		// a click goes to the document; the editor's document is selected in the tree
		tree->setCurrentItem(find(QStringLiteral("alpha.txt")));
		QCOMPARE(currentPath(), a);
		open(c);
		QCOMPARE(tree->currentItem(), find(QStringLiteral("gamma.txt")));

		// Override ShortCuts: Next/Previous Tab walk the tree's files
		std::vector<QTreeWidgetItem*> files;
		std::function<void(QTreeWidgetItem*)> walk = [&](QTreeWidgetItem* p) {
			for (int i = 0; i < p->childCount(); i++)
			{
				if (!p->child(i)->data(0, Qt::UserRole + 1).toBool())
					files.push_back(p->child(i));
				walk(p->child(i));
			}
		};
		walk(tree->invisibleRootItem());
		pluginAction(menu, QStringLiteral("Override ShortCuts"))->trigger();
		QVERIFY(pluginAction(menu, QStringLiteral("Override ShortCuts"))->isChecked());
		tree->setCurrentItem(find(QStringLiteral("beta.txt")));
		QCOMPARE(currentPath(), b);
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(QApplication::focusWidget());
		const auto at = std::find(files.begin(), files.end(), find(QStringLiteral("beta.txt"))) - files.begin();
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_PageDown, Qt::ControlModifier);
		QTreeWidgetItem* nextFile = files[static_cast<size_t>((at + 1) % static_cast<long>(files.size()))];
		QCOMPARE(tree->currentItem(), nextFile);
		QCOMPARE(QFileInfo(currentPath()).fileName(), QFileInfo(nextFile->data(0, Qt::UserRole + 2).toString()).fileName());
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_PageUp, Qt::ControlModifier);
		QCOMPARE(currentPath(), b);
		pluginAction(menu, QStringLiteral("Override ShortCuts"))->trigger();
		QVERIFY(!pluginAction(menu, QStringLiteral("Override ShortCuts"))->isChecked());

		// closing a document takes it out, its folder stays; opened again, it comes at the end
		open(b);
		_npp->command(IDM_FILE_CLOSE);
		QVERIFY(!find(QStringLiteral("beta.txt")));
		QVERIFY(find(QStringLiteral("Work")));
		open(b);
		QTreeWidgetItem* again = find(QStringLiteral("beta.txt"));
		QVERIFY(again && !again->parent());
		QCOMPARE(tree->indexOfTopLevelItem(again), tree->topLevelItemCount() - 1);

		// drag and drop's result: gamma into the folder (the tree's own move), then Unwrap puts it back in place
		QTreeWidgetItem* gamma = find(QStringLiteral("gamma.txt"));
		tree->invisibleRootItem()->removeChild(gamma);
		folder->addChild(gamma);
		contextMenu(folder, QStringLiteral("Unwrap"));
		QVERIFY(!find(QStringLiteral("Work")));
		QVERIFY(!find(QStringLiteral("gamma.txt"))->parent());
		QCOMPARE(stored().value(QStringLiteral("folderList")).toArray().size(), 0);

		// font size items
		QAction* bigger = pluginAction(menu, QStringLiteral("Increase Plugin Font Size: 10 px"));
		QVERIFY(bigger);
		bigger->trigger();
		QCOMPARE(bigger->text(), QStringLiteral("Increase Plugin Font Size: 11 px"));
		QCOMPARE(tree->font().pointSize(), 11);
		pluginAction(menu, QStringLiteral("Decrease Plugin Font Size: 11 px"))->trigger();
		QCOMPARE(tree->font().pointSize(), 10);

		// About
		onModal(QStringLiteral("VirtualFoldersAbout"), [&](QWidget* dlg) {
			const QString header = dlg->findChild<QLabel*>(QStringLiteral("aboutHeader"))->text();
			QVERIFY(header.startsWith(QStringLiteral("<b>virtualfoldersNotePadLX</b>")));
			QVERIFY(header.indexOf(QStringLiteral("PluginsNotePadLX/ported/VirtualFolders")) < header.indexOf(QStringLiteral("https://github.com/FatihC/VirtualFolders")));
			QCOMPARE(dlg->windowTitle(), QStringLiteral("About virtualfoldersNotePadLX"));
			dlg->findChild<QPushButton*>(QStringLiteral("okButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Help/About..."))->trigger();

		pluginAction(menu, QStringLiteral("Show Virtual Folder Panel"))->trigger();
		QVERIFY(!panel->isVisible());
		_npp->activateWindow();
	}

	void fingerText2()
	{
		if (!loaded("FingerText2"))
			QSKIP("FingerText2 not built");
		const QString menu = QStringLiteral("FingerText2");
		auto item = [&](const char* name) {
			QAction* a = pluginAction(menu, QString::fromLatin1(name));
			if (!a)
				qWarning() << "no FingerText2 item" << name;
			return a;
		};
		for (const char* name : { "Trigger Snippet/Navigate to Hotspot", "Toggle On/off SnippetDock", "Show Snippet Insertion Dialog",
			"Toggle On/Off FingerText2", "Create Snippet from Selection", "Install Default Snippet Package",
			"Import Snippets from ftd file", "Export All Snippets", "Delete All Snippets", "TriggerText Completion",
			"Insert Previous Snippet", "Settings", "Quick Guide", "About" })
			QVERIFY2(item(name), name);
		QAction* trigger = item("Trigger Snippet/Navigate to Hotspot");
		// the editor has the focus (FingerText2 triggers in the editors only; a closed message box can leave it elsewhere
		// on the offscreen platform)
		auto focusEditor = [&] {
			_npp->activateWindow();
			view()->setFocus();
			QTRY_VERIFY(view()->hasFocus());
		};
		auto typeAndTrigger = [&](const char* typed) {
			focusEditor();
			sci(SCI_ADDTEXT, std::strlen(typed), reinterpret_cast<LPARAM>(typed));
			QCoreApplication::processEvents();
			trigger->trigger();
			QCoreApplication::processEvents();
		};

		// the default package (shipped next to the plugin), into the empty database
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		item("Install Default Snippet Package")->trigger();
		QTRY_VERIFY(!message.isEmpty());
		QCOMPARE(message, QStringLiteral("266 snippets are imported."));
		const QString conf = QString::fromStdWString(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/FingerText2");
		QVERIFY(QFile::exists(conf + QStringLiteral("/FingerText2.db3")));

		// a plain snippet, a keyword hotspot, an evaluation and a command
		open(writeFile(QStringLiteral("ft2.txt"), ""));
		typeAndTrigger("npp");
		QCOMPARE(text(), QStringLiteral("Notepad++\n"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		typeAndTrigger("filename");
		QCOMPARE(text(), QStringLiteral("ft2.txt"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		typeAndTrigger("date");
		QCOMPARE(text(), QDate::currentDate().toString(QStringLiteral("yyyy/MM/dd")));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		typeAndTrigger("evaluate");
		QCOMPARE(selection(), QStringLiteral("{type a math expression (e.g. 1+1) and hit TAB}"));
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("1+2*3"));
		trigger->trigger();
		QCOMPARE(text(), QStringLiteral("7"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		typeAndTrigger("execute");
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("echo ft2-$((40+2))"));
		trigger->trigger();
		QCOMPARE(text(), QStringLiteral("ft2-42\n"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		typeAndTrigger("nosuchtrigger");
		QCOMPARE(text(), QStringLiteral("nosuchtrigger\t")); // no snippet: a tab
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		sci(SCI_SETSAVEPOINT);

		// a scoped snippet (Lang:CPP) and hotspot navigation
		open(writeFile(QStringLiteral("ft2.cpp"), ""));
		// (checked before the events are processed: IndentByFold re-indents on the folding of the new lines, which
		// moves the caret)
		sci(SCI_ADDTEXT, 2, reinterpret_cast<LPARAM>("if"));
		trigger->trigger();
		QCOMPARE(text(), QStringLiteral("if ({condition})\n{\n  $[![{Body 1}]!]\n} else\n{\n  $[![{Body 2}]!]\n}"));
		QCOMPARE(selection(), QStringLiteral("{condition}"));
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("x"));
		trigger->trigger();
		QCOMPARE(selection(), QStringLiteral("{Body 1}"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		sci(SCI_SETSAVEPOINT);

		// a new snippet from the selection, saved from the snippet editor
		open(writeFile(QStringLiteral("ft2b.txt"), "hello $[![world]!]"));
		sci(SCI_SELECTALL);
		item("Create Snippet from Selection")->trigger();
		QTRY_VERIFY(currentPath().endsWith(QStringLiteral("/FingerText2/SnippetEditor.ftb")));
		QCOMPARE(text(), QStringLiteral("------ FingerText2 Snippet Editor View ------\r\ntriggertext\r\nGLOBAL\r\nhello $[![world]!][>END<]"));
		// the TriggerText line (selected): "greet"
		QCOMPARE(selection(), QStringLiteral("triggertext"));
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("greet"));
		message.clear();
		answerMessageBox(QMessageBox::Ok, &message);
		_npp->command(IDM_FILE_SAVE);
		QTRY_COMPARE(message, QStringLiteral("Snippet \"greet\" in scope <GLOBAL> is saved."));
		_npp->command(IDM_FILE_CLOSE);
		QTRY_VERIFY(!currentPath().endsWith(QStringLiteral("SnippetEditor.ftb")));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		typeAndTrigger("greet");
		QCOMPARE(text(), QStringLiteral("hello world"));
		QCOMPARE(selection(), QStringLiteral("world"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		sci(SCI_SETSAVEPOINT);

		// the SnippetDock: the snippets of the current document's scopes
		item("Toggle On/off SnippetDock")->trigger();
		auto* dock = _npp->findChild<QWidget*>(QStringLiteral("FingerText2SnippetDock"));
		QVERIFY(dock && dock->isVisible());
		auto* list = dock->findChild<QListWidget*>(QStringLiteral("snippetList"));
		QVERIFY(list);
		QTRY_VERIFY(!list->findItems(QStringLiteral("greet"), Qt::MatchEndsWith).isEmpty());
		QVERIFY(list->findItems(QStringLiteral("<Lang:CPP>"), Qt::MatchStartsWith).isEmpty()); // a .txt document
		auto* count = dock->findChild<QLabel*>(QStringLiteral("snippetCount"));
		QVERIFY(count && count->text().endsWith(QStringLiteral("/267")));
		// a click previews, a double click (Insert mode) inserts
		QListWidgetItem* greet = list->findItems(QStringLiteral("greet"), Qt::MatchEndsWith).first();
		list->setCurrentItem(greet);
		auto* show = dock->findChild<QPlainTextEdit*>(QStringLiteral("snippetShow"));
		QVERIFY(show && show->toPlainText().startsWith(QStringLiteral("hello $[![world]!]")));
		emit list->itemDoubleClicked(greet);
		QCOMPARE(text(), QStringLiteral("hello world"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		sci(SCI_SETSAVEPOINT);
		item("Toggle On/off SnippetDock")->trigger();
		QVERIFY(!dock->isVisible());

		// the insertion dialog: the TriggerText, then Tab
		_npp->activateWindow();
		item("Show Snippet Insertion Dialog")->trigger();
		auto* insertion = _npp->findChild<QDialog*>(QStringLiteral("FingerText2Insertion"));
		QVERIFY(insertion && insertion->isVisible());
		auto* edit = insertion->findChild<QLineEdit*>(QStringLiteral("insertionEdit"));
		QVERIFY(edit);
		edit->setText(QStringLiteral("npp"));
		QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
		QApplication::sendEvent(edit, &tab);
		QTRY_VERIFY(!insertion->isVisible());
		QCOMPARE(text(), QStringLiteral("Notepad++\n"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		sci(SCI_SETSAVEPOINT);

		// on/off, the quick guide and About
		message.clear();
		answerMessageBox(QMessageBox::Ok, &message);
		item("Toggle On/Off FingerText2")->trigger();
		QTRY_COMPARE(message, QStringLiteral("FingerText2 is disabled"));
		// upstream greys the commands out: Tab is the editor's again
		QVERIFY(!trigger->isEnabled());
		QVERIFY(!item("Toggle On/off SnippetDock")->isEnabled());
		QVERIFY(item("Toggle On/Off FingerText2")->isEnabled());
		message.clear();
		answerMessageBox(QMessageBox::Ok, &message);
		item("Toggle On/Off FingerText2")->trigger();
		QTRY_COMPARE(message, QStringLiteral("FingerText2 is enabled"));
		message.clear();
		answerMessageBox(QMessageBox::Ok, &message);
		item("Quick Guide")->trigger();
		QTRY_VERIFY(message.startsWith(QStringLiteral("FingerText2 Quick Guide:")));
		QVERIFY(!checkAbout(item("About"), QStringLiteral("FingerText2"), QStringLiteral("FingerText2"),
			QStringLiteral("https://github.com/ultimatejimmy/FingerText2")).isEmpty());
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppOpenAI()
	{
		if (!loaded("NppOpenAI"))
			QSKIP("NppOpenAI not built");
		const QString menu = QStringLiteral("NppOpenAI");
		// a fake API: the path picks the answer; /retry fails with 503 once
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		QByteArray request;
		int served = 0;
		int retries = 0;
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* sock = server.nextPendingConnection();
			auto* buffer = new QByteArray;
			connect(sock, &QObject::destroyed, sock, [buffer] { delete buffer; });
			connect(sock, &QTcpSocket::readyRead, sock, [sock, buffer, &request, &served, &retries] {
				*buffer += sock->readAll();
				const qsizetype headEnd = buffer->indexOf("\r\n\r\n");
				if (headEnd < 0)
					return;
				const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("Content-Length: (\\d+)"), QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(*buffer));
				if (m.hasMatch() && buffer->size() < headEnd + 4 + m.captured(1).toInt())
					return;
				request = *buffer;
				buffer->clear();
				const QByteArray path = request.mid(5, request.indexOf(' ', 5) - 5);
				QByteArray status = "200 OK";
				QByteArray type = "application/json";
				QByteArray body;
				if (path == "/v1/chat/completions")
					body = "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"<think>hmm</think>Hello, world.\"}}]}";
				else if (path == "/stream")
				{
					type = "text/event-stream";
					body = "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\"}}]}\n\n"
						   "data: {\"choices\":[{\"delta\":{\"content\":\"Hel\"}}]}\n\n"
						   "data: {\"choices\":[{\"delta\":{\"content\":\"lo \\u00e9\"}}]}\n\n"
						   "data: [DONE]\n\n";
				}
				else if (path == "/claude")
					body = "{\"content\":[{\"type\":\"text\",\"text\":\"From \"},{\"type\":\"text\",\"text\":\"Claude\"}]}";
				else if (path == "/ollama")
				{
					type = "application/x-ndjson";
					body = "{\"response\":\"a\",\"done\":false}\n{\"response\":\"b\",\"done\":false}\n{\"response\":\"\",\"done\":true}\n";
				}
				else if (path == "/retry" && retries++ == 0)
				{
					status = "503 Service Unavailable";
					body = "{\"error\":{\"message\":\"busy\"}}";
				}
				else if (path == "/retry")
					body = "{\"choices\":[{\"message\":{\"content\":\"retried\"}}]}";
				else
				{
					status = "401 Unauthorized";
					body = "{\"error\":{\"message\":\"Invalid API key\"}}";
				}
				sock->write("HTTP/1.1 " + status + "\r\nContent-Type: " + type + "\r\nContent-Length: " + QByteArray::number(body.size())
					+ "\r\nConnection: close\r\n\r\n" + body);
				sock->disconnectFromHost();
				served++;
			});
		});
		const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		const QString ini = conf + QStringLiteral("/NppOpenAI.ini");
		const QString instructions = conf + QStringLiteral("/NppOpenAI_instructions");
		// the [API] keys rewritten in place, the rest of the file kept
		auto configure = [&](const QString& path, const char* responseType, bool streaming) {
			QFile f(ini);
			QVERIFY(f.open(QIODevice::ReadOnly));
			QString text = QString::fromUtf8(f.readAll());
			f.close();
			text.replace(QRegularExpression(QStringLiteral("(?m)^api_url=.*$")), QStringLiteral("api_url=") + base + path);
			text.replace(QRegularExpression(QStringLiteral("(?m)^response_type=.*$")), QStringLiteral("response_type=") + QLatin1String(responseType));
			text.replace(QRegularExpression(QStringLiteral("(?m)^streaming=.*$")), streaming ? QStringLiteral("streaming=1") : QStringLiteral("streaming=0"));
			QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
			f.write(text.toUtf8());
			f.close();
			pluginAction(menu, QStringLiteral("&Load Config"))->trigger();
		};
		auto requestBody = [&] { return QJsonDocument::fromJson(request.mid(request.indexOf("\r\n\r\n") + 4)).object(); };
		auto ask = [&] { pluginAction(menu, QStringLiteral("Ask &OpenAI"))->trigger(); };
		QVERIFY(QFile::exists(ini));
		QVERIFY(!QFile::exists(instructions));

		// Load Config: a message the first time
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		configure(QStringLiteral("/v1/chat/completions/"), "openai", false);
		QCOMPARE(message, QStringLiteral("When saving configuration and instruction files, the settings are loaded automatically."));

		// no selection
		newDocument("question");
		message.clear();
		answerMessageBox(QMessageBox::Ok, &message);
		ask();
		QTRY_COMPARE(message, QStringLiteral("No text selected."));

		// OpenAI, Keep my question: the answer after the question, the <think> section left out
		sci(SCI_SELECTALL);
		ask();
		auto* loader = _npp->findChild<QDialog*>(QStringLiteral("NppOpenAILoader"));
		QVERIFY(loader && loader->isVisible());
		QCOMPARE(loader->findChild<QLabel*>(QStringLiteral("loaderModel"))->text(), QStringLiteral("gpt-4o-mini AI model will respond"));
		QTRY_COMPARE(text(), QStringLiteral("question\n\nHello, world."));
		QVERIFY(!loader->isVisible());
		QVERIFY(request.startsWith("POST /v1/chat/completions HTTP/1.1\r\n")); // the trailing / dropped
		QVERIFY(request.contains("Authorization: Bearer k3y\r\n"));
		QJsonObject sent = requestBody();
		QCOMPARE(sent.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-4o-mini"));
		QCOMPARE(sent.value(QStringLiteral("temperature")).toDouble(), 0.7);
		QCOMPARE(sent.value(QStringLiteral("top_p")).toDouble(), 0.8);
		QVERIFY(!sent.contains(QStringLiteral("stream")) && !sent.contains(QStringLiteral("max_tokens")));
		QCOMPARE(sent.value(QStringLiteral("messages")).toArray(),
			QJsonArray({ QJsonObject{ { QStringLiteral("role"), QStringLiteral("user") }, { QStringLiteral("content"), QStringLiteral("question") } } }));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("question"));

		// Keep my question off: the answer replaces the selection; streamed (SSE), one undo step
		pluginAction(menu, QStringLiteral("&Keep my question"))->trigger();
		QVERIFY(!pluginAction(menu, QStringLiteral("&Keep my question"))->isChecked());
		configure(QStringLiteral("/stream"), "openai", true);
		sci(SCI_SETSEL, 0, 4);
		ask();
		QTRY_COMPARE(text(), QString::fromUtf8("Hello \xC3\xA9tion"));
		sent = requestBody();
		QCOMPARE(sent.value(QStringLiteral("stream")).toBool(), true);
		QVERIFY(request.contains("Accept: text/event-stream\r\n"));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("question"));

		// Claude: its headers and content blocks
		configure(QStringLiteral("/claude"), "claude", false);
		sci(SCI_SELECTALL);
		ask();
		QTRY_COMPARE(text(), QStringLiteral("From Claude"));
		QVERIFY(request.toLower().contains("x-api-key: k3y\r\n") && request.toLower().contains("anthropic-version: 2023-06-01\r\n"));
		QVERIFY(!request.toLower().contains("authorization:"));
		sci(SCI_UNDO);

		// Ollama, streamed JSON lines, the question kept (one EOL), keep_alive sent
		pluginAction(menu, QStringLiteral("&Keep my question"))->trigger();
		configure(QStringLiteral("/ollama"), "ollama", true);
		sci(SCI_SELECTALL);
		ask();
		QTRY_COMPARE(text(), QStringLiteral("question\nab"));
		sent = requestBody();
		QCOMPARE(sent.value(QStringLiteral("prompt")).toString(), QStringLiteral("question"));
		QCOMPARE(sent.value(QStringLiteral("keep_alive")).toString(), QStringLiteral("5m"));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("question"));

		// an API error: its message, the text kept; a 503 retried
		configure(QStringLiteral("/nokey"), "openai", false);
		sci(SCI_SELECTALL);
		message.clear();
		answerMessageBox(QMessageBox::Ok, &message);
		ask();
		QTRY_COMPARE(message, QStringLiteral("API Error: Invalid API key"));
		QCOMPARE(text(), QStringLiteral("question"));
		configure(QStringLiteral("/retry"), "openai", false);
		served = 0;
		ask();
		QTRY_COMPARE(text(), QStringLiteral("question\n\nretried"));
		QCOMPARE(served, 2);
		sci(SCI_UNDO);

		// named prompts: a chooser, the chosen system prompt sent
		{
			QFile f(instructions);
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("[Prompt:Fix]\nFix it.\n[Prompt:Translate]\nTranslate it.\nWell.\n");
		}
		configure(QStringLiteral("/v1/chat/completions"), "openai", false);
		QStringList offered;
		auto* timer = new QTimer(this);
		timer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(timer, &QTimer::timeout, this, [timer, &offered] {
			QWidget* modal = QApplication::activeModalWidget();
			if (!modal || modal->objectName() != QStringLiteral("NppOpenAIChoosePrompt"))
				return;
			timer->stop();
			for (QPushButton* b : modal->findChildren<QPushButton*>())
				offered << b->text();
			modal->findChild<QPushButton*>(QStringLiteral("prompt1"))->click();
		});
		timer->start(20);
		sci(SCI_SELECTALL);
		ask();
		QTRY_COMPARE(text(), QStringLiteral("question\n\nHello, world."));
		QCOMPARE(offered, QStringList({ QStringLiteral("Fix"), QStringLiteral("Translate") }));
		QCOMPARE(requestBody().value(QStringLiteral("messages")).toArray().first().toObject().value(QStringLiteral("content")).toString(),
			QStringLiteral("Translate it.\nWell.\n"));
		QFile::remove(instructions);
		sci(SCI_UNDO);

		// Chat Settings: on, limit 5; the menu item shows it, the ini keeps it
		QAction* chat = pluginAction(menu, QStringLiteral("&Chat: off"));
		QVERIFY(chat);
		auto* chatTimer = new QTimer(this);
		chatTimer->setObjectName(QStringLiteral("answerMessageBox"));
		connect(chatTimer, &QTimer::timeout, this, [chatTimer] {
			QWidget* modal = QApplication::activeModalWidget();
			if (!modal || modal->objectName() != QStringLiteral("NppOpenAIChatSettings"))
				return;
			chatTimer->stop();
			modal->findChild<QCheckBox*>(QStringLiteral("useChat"))->setChecked(true);
			modal->findChild<QSpinBox*>(QStringLiteral("chatLimit"))->setValue(5);
			static_cast<QDialog*>(modal)->accept();
		});
		chatTimer->start(20);
		chat->trigger();
		QCOMPARE(chat->text(), QStringLiteral("&Chat limit: 5"));
		{
			QFile f(ini);
			QVERIFY(f.open(QIODevice::ReadOnly));
			const QByteArray saved = f.readAll();
			QVERIFY(saved.contains("\nis_chat=1\n") && saved.contains("\nchat_limit=5\n"));
			QVERIFY(saved.startsWith("[INFO]\n; NppOpenAI Configuration File=\n")); // the file kept
		}

		// About
		QVERIFY(checkAbout(pluginAction(menu, QStringLiteral("&About")), QStringLiteral("NppOpenAI"), QStringLiteral("NppOpenAI"),
			QStringLiteral("https://github.com/Krazal/nppopenai")).contains(QStringLiteral("OpenAI (aka. ChatGPT) plugin.")));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void nppS3()
	{
		if (!loaded("NppS3"))
			QSKIP("NppS3 not built");
		const QString menu = QStringLiteral("NppS3");
		// a fake S3 endpoint (path style): bucket "bkt" with docs/ and hello.txt
		QTcpServer server;
		QVERIFY(server.listen(QHostAddress::LocalHost));
		QByteArray object = "hello";
		QByteArray etag = "e1";
		QList<QByteArray> requests;
		QByteArray lastPut;
		connect(&server, &QTcpServer::newConnection, this, [&] {
			QTcpSocket* sock = server.nextPendingConnection();
			auto* buffer = new QByteArray;
			connect(sock, &QObject::destroyed, sock, [buffer] { delete buffer; });
			connect(sock, &QTcpSocket::readyRead, sock, [sock, buffer, &object, &etag, &requests, &lastPut] {
				*buffer += sock->readAll();
				const qsizetype headEnd = buffer->indexOf("\r\n\r\n");
				if (headEnd < 0)
					return;
				const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("Content-Length: (\\d+)"), QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(buffer->left(headEnd)));
				const int length = m.hasMatch() ? m.captured(1).toInt() : 0;
				if (buffer->size() < headEnd + 4 + length)
					return;
				const QByteArray request = *buffer;
				buffer->clear();
				requests << request.left(request.indexOf("\r\n"));
				const QByteArray method = request.left(request.indexOf(' '));
				const QByteArray target = request.mid(method.size() + 1, request.indexOf(' ', method.size() + 1) - method.size() - 1);
				QByteArray status = "200 OK";
				QByteArray headers = "Content-Type: application/xml\r\n";
				QByteArray body;
				if (!request.contains("Authorization: AWS4-HMAC-SHA256 Credential=AKID/") && !request.contains("authorization: AWS4-HMAC-SHA256 Credential=AKID/"))
				{
					status = "403 Forbidden";
					body = "<Error><Code>InvalidAccessKeyId</Code><Message>bad</Message></Error>";
				}
				else if (target.startsWith("/bkt?"))
				{
					body = "<?xml version=\"1.0\"?><ListBucketResult><Name>bkt</Name><Prefix></Prefix><IsTruncated>false</IsTruncated>"
						   "<Contents><Key>hello.txt</Key><Size>" + QByteArray::number(object.size()) + "</Size><ETag>\"" + etag + "\"</ETag>"
						   "<LastModified>2026-12-01T10:00:00.000Z</LastModified></Contents>"
						   "<CommonPrefixes><Prefix>docs/</Prefix></CommonPrefixes></ListBucketResult>";
				}
				else if (target == "/bkt/hello.txt" && method == "PUT")
				{
					lastPut = request.mid(headEnd + 4, length);
					object = lastPut;
					etag = "e2";
					headers = "ETag: \"e2\"\r\n";
				}
				else if (target == "/bkt/hello.txt")
				{
					headers = "Content-Type: text/plain\r\nETag: \"" + etag + "\"\r\nLast-Modified: Tue, 01 Dec 2026 10:00:00 GMT\r\n";
					if (method == "HEAD")
					{
						sock->write("HTTP/1.1 200 OK\r\n" + headers + "Content-Length: " + QByteArray::number(object.size()) + "\r\nConnection: close\r\n\r\n");
						sock->disconnectFromHost();
						return;
					}
					body = object;
				}
				else
				{
					status = "404 Not Found";
					body = "<Error><Code>NoSuchKey</Code><Message>none</Message></Error>";
				}
				sock->write("HTTP/1.1 " + status + "\r\n" + headers + "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				sock->disconnectFromHost();
			});
		});
		const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppS3");
		// runs fn on the modal dialog called name once it is up (a dialog's exec() blocks the caller)
		auto onModal = [this](const char* name, std::function<void(QWidget*)> fn) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox")); // deleted when the test ends
			connect(timer, &QTimer::timeout, this, [timer, name, fn] {
				QWidget* w = QApplication::activeModalWidget();
				if (!w || w->objectName() != QLatin1String(name))
					return;
				timer->stop();
				fn(w);
				timer->deleteLater();
			});
			timer->start(20);
		};

		// the panel, with its always-present root node
		pluginAction(menu, QStringLiteral("Show S3 Panel"))->trigger();
		QWidget* panel = nullptr;
		auto findPanel = []() -> QWidget* {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (QWidget* p = w->objectName() == QLatin1String("NppS3Panel") ? w : w->findChild<QWidget*>(QStringLiteral("NppS3Panel")))
					return p;
			return nullptr;
		};
		QTRY_VERIFY((panel = findPanel()) && panel->isVisible());
		auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("objectTree"));
		QVERIFY(tree);
		QTRY_COMPARE(tree->topLevelItemCount(), 1);

		// a profile made in the Profiles dialog; its secret goes to the owner-only file
		QString preset, saved, tested;
		onModal("NppS3Profiles", [&](QWidget* dlg) {
			dlg->findChild<QPushButton*>(QStringLiteral("newButton"))->click();
			preset = dlg->findChild<QLineEdit*>(QStringLiteral("regionEdit"))->text(); // the R2 preset
			dlg->findChild<QLineEdit*>(QStringLiteral("nameEdit"))->setText(QStringLiteral("Fake"));
			dlg->findChild<QComboBox*>(QStringLiteral("providerCombo"))->setCurrentIndex(2);
			dlg->findChild<QLineEdit*>(QStringLiteral("endpointEdit"))->setText(base);
			dlg->findChild<QLineEdit*>(QStringLiteral("regionEdit"))->setText(QStringLiteral("us-east-1"));
			dlg->findChild<QLineEdit*>(QStringLiteral("accessKeyEdit"))->setText(QStringLiteral("AKID"));
			dlg->findChild<QLineEdit*>(QStringLiteral("secretEdit"))->setText(QStringLiteral("s3cr3t"));
			dlg->findChild<QLineEdit*>(QStringLiteral("bucketEdit"))->setText(QStringLiteral("bkt"));
			answerMessageBox(QMessageBox::Ok, &saved);
			dlg->findChild<QPushButton*>(QStringLiteral("saveButton"))->click();
			// Test Connection runs on a thread of its own; Close waits for it
			answerMessageBox(QMessageBox::Ok, &tested);
			dlg->findChild<QPushButton*>(QStringLiteral("testButton"))->click();
			(void)QTest::qWaitFor([&] { return !tested.isEmpty(); }, 10000);
			dlg->findChild<QPushButton*>(QStringLiteral("closeButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Profiles..."))->trigger();
		QCOMPARE(preset, QStringLiteral("auto"));
		QCOMPARE(saved, QStringLiteral("Profile saved."));
		QCOMPARE(tested, QStringLiteral("Connection successful."));
		QFile xml(conf + QStringLiteral("/NppS3.xml"));
		QVERIFY(xml.open(QIODevice::ReadOnly));
		const QByteArray config = xml.readAll();
		QVERIFY(config.contains("name=\"Fake\"") && config.contains("accessKeyId=\"AKID\"") && !config.contains("s3cr3t"));
		QFile secrets(conf + QStringLiteral("/Credentials"));
		QVERIFY(secrets.exists());
		QCOMPARE(secrets.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
		QVERIFY(secrets.open(QIODevice::ReadOnly));
		QVERIFY(secrets.readAll().contains(QByteArray("s3cr3t").toBase64()));

		// connect: the root is the profile, the bucket lists its prefix and object
		panel->findChild<QToolButton*>(QStringLiteral("connectButton"))->click();
		QTRY_COMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("Fake"));
		QTreeWidgetItem* bucket = nullptr;
		QTRY_VERIFY(tree->topLevelItem(0)->childCount() == 1 && (bucket = tree->topLevelItem(0)->child(0)) && bucket->childCount() == 2);
		QCOMPARE(bucket->text(0), QStringLiteral("bkt"));
		QCOMPARE(bucket->child(0)->text(0), QStringLiteral("docs"));
		QTreeWidgetItem* hello = bucket->child(1);
		QCOMPARE(hello->text(0), QStringLiteral("hello.txt"));
		QVERIFY(panel->findChild<QPlainTextEdit*>(QStringLiteral("log"))->toPlainText().contains(QLatin1String("Fake")));

		// open: downloaded to the cache and opened
		emit tree->itemActivated(hello, 0);
		QTRY_COMPARE(text(), QStringLiteral("hello"));
		const QString cached = currentPath();
		QVERIFY2(cached.startsWith(_tmp.path() + QStringLiteral("/cache/NppS3/Cache/")), qPrintable(cached));
		QVERIFY(cached.endsWith(QLatin1String("-hello.txt")));

		// save: the remote ETag is checked, then the file is uploaded
		sci(SCI_APPENDTEXT, 6, reinterpret_cast<LPARAM>(" world"));
		_npp->command(IDM_FILE_SAVE);
		QTRY_VERIFY2(lastPut == "hello world", qPrintable(QString::fromLatin1(requests.join('\n')) + QStringLiteral("\nlog: ") + panel->findChild<QPlainTextEdit*>(QStringLiteral("log"))->toPlainText() + QStringLiteral("\npath: ") + currentPath()));
		QVERIFY(requests.contains("HEAD /bkt/hello.txt HTTP/1.1"));

		// the object changed remotely: the conflict prompt, cancelled, uploads nothing
		etag = "e7";
		lastPut.clear();
		sci(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
		QString conflictText;
		onModal("NppS3Conflict", [&](QWidget* conflict) {
			conflictText = static_cast<QMessageBox*>(conflict)->text();
			conflict->findChild<QPushButton*>(QStringLiteral("cancelButton"))->click();
		});
		_npp->command(IDM_FILE_SAVE);
		QTRY_VERIFY(conflictText.contains(QLatin1String("hello.txt")));
		QTest::qWait(200);
		QVERIFY(lastPut.isEmpty());
		_npp->command(IDM_FILE_CLOSE);

		// Settings: the cache location; About
		QString location;
		onModal("NppS3Settings", [&](QWidget* dlg) {
			location = dlg->findChild<QLineEdit*>(QStringLiteral("cacheLocationEdit"))->text();
			dlg->findChild<QPushButton*>(QStringLiteral("closeButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Settings..."))->trigger();
		QCOMPARE(location, _tmp.path() + QStringLiteral("/cache/NppS3/Cache"));
		QVERIFY(checkAbout(pluginAction(menu, QStringLiteral("About NppS3")), QStringLiteral("NppS3"), QStringLiteral("NppS3"),
			QStringLiteral("https://github.com/bsy0318/NppS3")).contains(QStringLiteral("Cloudflare R2")));

		// hidden again from the menu
		pluginAction(menu, QStringLiteral("Show S3 Panel"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
	}

	void nppCrypt()
	{
		if (!loaded("NppCrypt"))
			QSKIP("NppCrypt not built");
		const QString menu = QStringLiteral("NppCrypt");
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		auto onModal = [this](const char* name, std::function<void(QWidget*)> fn) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox")); // deleted when the test ends
			connect(timer, &QTimer::timeout, this, [timer, name, fn] {
				QWidget* w = QApplication::activeModalWidget();
				if (!w || w->objectName() != QLatin1String(name))
					return;
				timer->stop();
				fn(w);
				timer->deleteLater();
			});
			timer->start(20);
		};
		// the crypt dialog in easy mode: the password, entered twice when encrypting
		auto easyPassword = [](QWidget* dlg, const QString& pw, bool confirm) {
			auto* stack = dlg->findChild<QStackedWidget*>(QStringLiteral("stack"));
			if (stack->currentIndex() != 0)
				dlg->findChild<QPushButton*>(QStringLiteral("modusButton"))->click();
			auto* edit = dlg->findChild<QLineEdit*>(QStringLiteral("passwordEasy"));
			auto* ok = dlg->findChild<QPushButton*>(QStringLiteral("okButton"));
			edit->setText(pw);
			ok->click();
			if (confirm)
			{
				edit->setText(pw);
				ok->click();
			}
		};

		// encrypt the selection (easy mode: the default encryption), then decrypt it
		newDocument("secret text");
		selectAll();
		onModal("NppCryptCrypt", [&](QWidget* dlg) { easyPassword(dlg, QStringLiteral("pw"), true); });
		pluginAction(menu, QStringLiteral("Encrypt"))->trigger();
		QVERIFY2(text().startsWith(QLatin1String("<nppcrypt version=\"1016\"")), qPrintable(text()));
		QVERIFY(!text().contains(QLatin1String("secret text")));
		QVERIFY(text().contains(QLatin1String("cipher=\"rijndael\"")) && text().contains(QLatin1String("mode=\"gcm\"")));
		const QString encrypted = text();
		// a wrong password: GCM's authentication fails, the text stays
		selectAll();
		QString failure;
		onModal("NppCryptCrypt", [&](QWidget* dlg) {
			answerMessageBox(QMessageBox::Ok, &failure);
			easyPassword(dlg, QStringLiteral("wrong"), false);
		});
		pluginAction(menu, QStringLiteral("Decrypt"))->trigger();
		QTRY_VERIFY(!failure.isEmpty());
		QCOMPARE(text(), encrypted);
		selectAll();
		onModal("NppCryptCrypt", [&](QWidget* dlg) { easyPassword(dlg, QStringLiteral("pw"), false); });
		pluginAction(menu, QStringLiteral("Decrypt"))->trigger();
		QCOMPARE(text(), QStringLiteral("secret text"));

		// advanced: hex, bcrypt and an HMAC with the default key preset; a mismatched confirmation starts over
		selectAll();
		QString caption;
		onModal("NppCryptCrypt", [&](QWidget* dlg) {
			auto* stack = dlg->findChild<QStackedWidget*>(QStringLiteral("stack"));
			if (stack->currentIndex() != 1)
				dlg->findChild<QPushButton*>(QStringLiteral("modusButton"))->click();
			auto* tabs = dlg->findChild<QTabWidget*>(QStringLiteral("tabs"));
			tabs->setCurrentIndex(1);
			dlg->findChild<QRadioButton*>(QStringLiteral("encHex"))->click();
			tabs->setCurrentIndex(2);
			dlg->findChild<QRadioButton*>(QStringLiteral("keyBcrypt"))->click();
			tabs->setCurrentIndex(4);
			dlg->findChild<QCheckBox*>(QStringLiteral("authEnable"))->click();
			dlg->findChild<QRadioButton*>(QStringLiteral("authKeyPreset"))->click();
			tabs->setCurrentIndex(0);
			auto* pw = dlg->findChild<QLineEdit*>(QStringLiteral("passwordAdvanced"));
			auto* ok = dlg->findChild<QPushButton*>(QStringLiteral("okButton"));
			pw->setText(QStringLiteral("pw2"));
			ok->click();
			caption = dlg->findChild<QLabel*>(QStringLiteral("pwAdvancedCaption"))->text();
			pw->setText(QStringLiteral("other"));
			ok->click(); // no match: back to "password:"
			pw->setText(QStringLiteral("pw2"));
			ok->click();
			pw->setText(QStringLiteral("pw2"));
			ok->click();
		});
		pluginAction(menu, QStringLiteral("Encrypt"))->trigger();
		QCOMPARE(caption, QStringLiteral("confirm:"));
		QVERIFY2(text().contains(QLatin1String("hmac-hash=")) && text().contains(QLatin1String("encoding=\"base16\""))
			&& text().contains(QLatin1String("algorithm=\"bcrypt")), qPrintable(text()));
		selectAll();
		onModal("NppCryptCrypt", [&](QWidget* dlg) { easyPassword(dlg, QStringLiteral("pw2"), false); });
		pluginAction(menu, QStringLiteral("Decrypt"))->trigger();
		QCOMPARE(text(), QStringLiteral("secret text"));
		_npp->command(IDM_FILE_CLOSE);

		// hash: md5 as hex
		newDocument("abc");
		selectAll();
		onModal("NppCryptHash", [&](QWidget* dlg) {
			auto* algorithm = dlg->findChild<QComboBox*>(QStringLiteral("algorithm"));
			algorithm->setCurrentIndex(algorithm->findText(QStringLiteral("MD5")));
			emit algorithm->activated(algorithm->currentIndex());
			dlg->findChild<QRadioButton*>(QStringLiteral("encHex"))->click();
			dlg->findChild<QPushButton*>(QStringLiteral("okButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Hash"))->trigger();
		QCOMPARE(text().toLower(), QStringLiteral("900150983cd24fb0d6963f7d28e17f72"));
		// random: 20 digits
		sci(SCI_CLEARALL);
		onModal("NppCryptRandom", [&](QWidget* dlg) {
			dlg->findChild<QSpinBox*>(QStringLiteral("length"))->setValue(20);
			dlg->findChild<QRadioButton*>(QStringLiteral("restrictDigits"))->click();
			dlg->findChild<QRadioButton*>(QStringLiteral("encBinary"))->click();
			dlg->findChild<QPushButton*>(QStringLiteral("okButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Random"))->trigger();
		QVERIFY2(QRegularExpression(QStringLiteral("^[0-9]{20}$")).match(text()).hasMatch(), qPrintable(text()));
		// convert: ascii to base64
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("hello"));
		selectAll();
		onModal("NppCryptConvert", [&](QWidget* dlg) {
			dlg->findChild<QRadioButton*>(QStringLiteral("fromAscii"))->click();
			dlg->findChild<QRadioButton*>(QStringLiteral("toBase64"))->click();
			dlg->findChild<QPushButton*>(QStringLiteral("okButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Convert"))->trigger();
		QCOMPARE(text().trimmed(), QStringLiteral("aGVsbG8="));
		_npp->command(IDM_FILE_CLOSE);

		// an nppcrypt file: plain text at first (no header), encrypted when saved, decrypted when opened
		const QString path = writeFile(QStringLiteral("notes.nppcrypt"), "file secret");
		QString noHeader;
		answerMessageBox(QMessageBox::Ok, &noHeader);
		open(path);
		QTRY_VERIFY(!noHeader.isEmpty());
		QCOMPARE(text(), QStringLiteral("file secret"));
		QString saveCaption;
		onModal("NppCryptCrypt", [&](QWidget* dlg) {
			saveCaption = dlg->windowTitle();
			easyPassword(dlg, QStringLiteral("fpw"), true);
		});
		sci(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
		_npp->command(IDM_FILE_SAVE);
		QCOMPARE(saveCaption, QStringLiteral("nppcrypt::encryption (notes.nppcrypt)"));
		QCOMPARE(text(), QStringLiteral("file secret!"));
		QFile f(path);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray onDisk = f.readAll();
		f.close();
		QVERIFY2(onDisk.startsWith("<nppcrypt") && !onDisk.contains("file secret"), onDisk.constData());
		QVERIFY(!_npp->getCurrentBuffer()->isDirty());
		// saved again: "change encryption?" No keeps the old one without asking for a password
		sci(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("?"));
		QString ask;
		answerMessageBox(QMessageBox::No, &ask);
		_npp->command(IDM_FILE_SAVE);
		QCOMPARE(ask, QStringLiteral("change encryption of notes.nppcrypt?"));
		QCOMPARE(text(), QStringLiteral("file secret!?"));
		_npp->command(IDM_FILE_CLOSE);
		onModal("NppCryptCrypt", [&](QWidget* dlg) { easyPassword(dlg, QStringLiteral("fpw"), false); });
		open(path);
		QCOMPARE(text(), QStringLiteral("file secret!?"));
		QVERIFY(!_npp->getCurrentBuffer()->isDirty());
		_npp->command(IDM_FILE_CLOSE);

		// preferences: a random key preset, saved to nppcrypt.xml with OK
		int presets = 0;
		onModal("NppCryptPreferences", [&](QWidget* dlg) {
			dlg->findChild<QLineEdit*>(QStringLiteral("keyLabel"))->setText(QStringLiteral("mykey"));
			dlg->findChild<QPushButton*>(QStringLiteral("randomButton"))->click();
			dlg->findChild<QPushButton*>(QStringLiteral("addButton"))->click();
			presets = dlg->findChild<QListWidget*>(QStringLiteral("keyList"))->count();
			dlg->findChild<QPushButton*>(QStringLiteral("okButton"))->click();
		});
		pluginAction(menu, QStringLiteral("Preferences"))->trigger();
		QCOMPARE(presets, 2);
		QFile xml(conf + QStringLiteral("/nppcrypt.xml"));
		QVERIFY(xml.open(QIODevice::ReadOnly));
		const QByteArray prefs = xml.readAll();
		QVERIFY2(prefs.contains("<key label=\"mykey\" value=\"") && prefs.contains("extension=\"nppcrypt\""), prefs.constData());

		// about
		QVERIFY(!checkAbout(pluginAction(menu, QStringLiteral("About")), QStringLiteral("NppCrypt"), QStringLiteral("NppCrypt"),
			QStringLiteral("https://github.com/chcg/nppcrypt")).isEmpty());
	}

	void nppAIAssistant()
	{
		if (!loaded("NppAIAssistant"))
			QSKIP("NppAIAssistant not built");
		const QString menu = QStringLiteral("NppAIAssistant");
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		auto onModal = [this](const char* name, std::function<void(QWidget*)> fn) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox")); // deleted when the test ends
			connect(timer, &QTimer::timeout, this, [timer, name, fn] {
				QWidget* w = QApplication::activeModalWidget();
				if (!w || w->objectName() != QLatin1String(name))
					return;
				timer->stop();
				fn(w);
				timer->deleteLater();
			});
			timer->start(20);
		};

		auto findWidget = [](const QString& name) -> QWidget* {
			for (QWidget* w : QApplication::topLevelWidgets())
			{
				if (w->objectName() == name)
					return w;
				if (auto* child = w->findChild<QWidget*>(name))
					return child;
			}
			return nullptr;
		};
		auto readFile = [](const QString& path) {
			QFile f(path);
			return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
		};

		// the workspace docks with the welcome message
		pluginAction(menu, QStringLiteral("Open workspace"))->trigger();
		QWidget* panel = nullptr;
		QTRY_VERIFY((panel = findWidget(QStringLiteral("NppAIAssistantPanel"))) && panel->isVisible());
		auto* history = panel->findChild<QTextBrowser*>(QStringLiteral("history"));
		QTRY_VERIFY(history->toPlainText().contains(QLatin1String("Welcome")));

		// settings: an OpenAI key goes to the secure store (a 0600 file here), the options to NppAIAssistant.ini
		onModal("NppAIAssistantSettings", [](QWidget* dlg) {
			auto* provider = dlg->findChild<QComboBox*>(QStringLiteral("defaultProvider"));
			provider->setCurrentIndex(0); // OpenAI
			auto* key = dlg->findChild<QLineEdit*>(QStringLiteral("openAIKey"));
			key->setText(QStringLiteral("sk-test-123"));
			Q_EMIT key->textEdited(key->text());
			dlg->findChild<QCheckBox*>(QStringLiteral("ctrlEnter"))->click();
			QVERIFY(dlg->findChild<QPushButton*>(QStringLiteral("apply"))->isEnabled());
			dlg->findChild<QPushButton*>(QStringLiteral("ok"))->click();
		});
		pluginAction(menu, QStringLiteral("Settings..."))->trigger();
		QTRY_VERIFY(!QApplication::activeModalWidget());
		const QString ini = readFile(conf + QStringLiteral("/NppAIAssistant.ini"));
		QVERIFY2(ini.contains(QLatin1String("[Settings]")) && ini.contains(QLatin1String("require_ctrl_enter=1")), qPrintable(ini));
		QVERIFY2(!ini.contains(QLatin1String("sk-test-123")), qPrintable(ini));
		const QString keyFile = _tmp.path() + QStringLiteral("/aikeys/Local/openai_apikey.key");
		QVERIFY(QFile::exists(keyFile));
		QCOMPARE(QFileInfo(keyFile).permissions() & (QFile::ReadGroup | QFile::ReadOther), QFileDevice::Permissions());
		QCOMPARE(QByteArray::fromBase64(readFile(keyFile).trimmed().toLatin1()), QByteArray("sk-test-123"));
		QVERIFY(panel->findChild<QLabel*>(QStringLiteral("hint"))->text().contains(QLatin1String("Ctrl + Enter")));
		// reopened: the key is loaded back, Cancel keeps everything
		onModal("NppAIAssistantSettings", [](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("openAIKey"))->text(), QStringLiteral("sk-test-123"));
			QVERIFY(dlg->findChild<QCheckBox*>(QStringLiteral("ctrlEnter"))->isChecked());
			dlg->findChild<QPushButton*>(QStringLiteral("cancel"))->click();
		});
		pluginAction(menu, QStringLiteral("Settings..."))->trigger();
		QTRY_VERIFY(!QApplication::activeModalWidget());

		// sending with the preview on opens the composer with the task; Cancel sends nothing (no network)
		auto* preview = panel->findChild<QCheckBox*>(QStringLiteral("preview"));
		if (!preview->isChecked())
			preview->click();
		auto* input = panel->findChild<QPlainTextEdit*>(QStringLiteral("input"));
		input->setPlainText(QStringLiteral("Explain closures"));
		QString composed;
		onModal("NppAIAssistantComposer", [&](QWidget* dlg) {
			composed = dlg->findChild<QPlainTextEdit*>(QStringLiteral("finalPrompt"))->toPlainText();
			auto* full = dlg->findChild<QCheckBox*>(QStringLiteral("showFull"));
			full->click();
			composed += QStringLiteral("|") + dlg->findChild<QTextEdit*>(QStringLiteral("fullPreview"))->toPlainText();
			static_cast<QDialog*>(dlg)->reject();
		});
		panel->findChild<QPushButton*>(QStringLiteral("send"))->click();
		QTRY_VERIFY(!composed.isEmpty());
		QVERIFY2(composed.startsWith(QLatin1String("Explain closures|")), qPrintable(composed));
		QVERIFY(composed.section(QLatin1Char('|'), 1).contains(QLatin1String("Explain closures")));
		QTRY_VERIFY(panel->findChild<QLabel*>(QStringLiteral("status"))->text().contains(QLatin1String("ancel")));
		QCOMPARE(input->toPlainText(), QStringLiteral("Explain closures")); // kept: nothing was sent
		QVERIFY(!history->toPlainText().contains(QLatin1String("Explain closures")));

		// Ctrl+right-click on a selection shows the AI menu; a plain right-click does not
		newDocument("int x = 1;");
		selectAll();
		auto* area = qobject_cast<QAbstractScrollArea*>(view());
		QVERIFY(area);
		QStringList items;
		QTimer::singleShot(200, this, [&] {
			if (auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
			{
				for (QAction* a : popup->actions())
					if (!a->isSeparator())
						items << a->text();
				popup->close();
			}
		});
		QContextMenuEvent withCtrl(QContextMenuEvent::Mouse, QPoint(5, 5), area->viewport()->mapToGlobal(QPoint(5, 5)),
		                           Qt::ControlModifier);
		QApplication::sendEvent(area->viewport(), &withCtrl);
		QTRY_VERIFY(!items.isEmpty());
		QVERIFY2(items.size() >= 4 && items.contains(QStringLiteral("AI: Explain Selection")), qPrintable(items.join(QLatin1Char(','))));
		QCOMPARE(text(), QStringLiteral("int x = 1;"));

		// the panel's Menu lists the commands and the Connection Log
		QStringList menuItems;
		QTimer::singleShot(200, this, [&] {
			if (auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
			{
				for (QAction* a : popup->actions())
					if (!a->isSeparator())
						menuItems << a->text();
				popup->close();
			}
		});
		panel->findChild<QToolButton*>(QStringLiteral("menuButton"))->click();
		QTRY_VERIFY(!menuItems.isEmpty());
		QVERIFY2(menuItems.contains(QStringLiteral("Connection Log")) && menuItems.contains(QStringLiteral("New conversation")),
		         qPrintable(menuItems.join(QLatin1Char(','))));

		pluginAction(menu, QStringLiteral("Open workspace"))->trigger();
		QTRY_VERIFY(!panel->isVisible());
	}

	void comparePlus()
	{
		if (!loaded("ComparePlus"))
			QSKIP("ComparePlus not built");
		auto act = [&](const char* item) {
			QAction* a = pluginAction(QStringLiteral("ComparePlus"), QString::fromLatin1(item));
			if (!a)
				qWarning("no ComparePlus item %s", item);
			return a;
		};
		QVERIFY(act("Compare"));
		QVERIFY(!act("Next Diff Block")->isEnabled());
		// two files in one view: Compare takes the current and the previous one into the two views
		open(writeFile(QStringLiteral("cp_old.txt"), "one\ntwo\nthree\nfour\n"));
		open(writeFile(QStringLiteral("cp_new.txt"), "one\n2\nthree\nfour\nfive\n"));
		act("Compare")->trigger();
		QTRY_VERIFY(act("Next Diff Block")->isEnabled());
		ScintillaEditView* a = view();
		ScintillaEditView* b = _npp->getInactiveScintView();
		QVERIFY(a->isVisible() && b->isVisible());
		const int lineMarks = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 3); // changed, added, removed, moved lines
		ScintillaEditView* newView = QString::fromUtf8(a->getText().c_str()).contains(QLatin1String("five")) ? a : b;
		ScintillaEditView* oldView = newView == a ? b : a;
		QVERIFY(newView->execute(SCI_MARKERGET, 1) & lineMarks);  // "2"
		QVERIFY(newView->execute(SCI_MARKERGET, 4) & lineMarks);  // "five" added
		QVERIFY(!(newView->execute(SCI_MARKERGET, 0) & lineMarks));
		QVERIFY(!(newView->execute(SCI_MARKERGET, 2) & lineMarks));
		QVERIFY(oldView->execute(SCI_MARKERGET, 1) & lineMarks);  // "two"
		// the navigation bar (on by default) is docked and paints the diffs; closing its dock turns it off
		QWidget* navBar = _npp->findChild<QWidget*>(QStringLiteral("ComparePlusNavBar"));
		QVERIFY(navBar);
		QTRY_VERIFY(navBar->isVisible());
		QVERIFY(act("Navigation Bar")->isChecked());
		navBar->resize(60, 200);
		QVERIFY(!navBar->grab().isNull());
		act("Navigation Bar")->trigger();
		QTRY_VERIFY(!navBar->isVisible());
		QVERIFY(!act("Navigation Bar")->isChecked());
		act("Navigation Bar")->trigger();
		QTRY_VERIFY(navBar->isVisible());
		auto* navDock = qobject_cast<QDockWidget*>(navBar->parentWidget());
		QVERIFY(navDock);
		navDock->close();
		QTRY_VERIFY(!act("Navigation Bar")->isChecked());
		act("Navigation Bar")->trigger();
		QTRY_VERIFY(navBar->isVisible());
		// the summary names the counts
		QString summary;
		answerMessageBox(QMessageBox::Ok, &summary);
		act("Active Compare Summary")->trigger();
		QTRY_VERIFY(!summary.isEmpty());
		// a dialog: Compare Options, cancelled
		bool sawOptions = false;
		QTimer::singleShot(50, this, [&] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String("ComparePlusCompareOptions") && w->isVisible())
				{
					sawOptions = w->findChild<QCheckBox*>(QStringLiteral("ignoreCase")) != nullptr;
					static_cast<QDialog*>(w)->reject();
				}
		});
		act("Compare Options (ignore, etc.)...")->trigger();
		QVERIFY(sawOptions);
		act("Clear Active Compare")->trigger();
		QTRY_VERIFY(!act("Next Diff Block")->isEnabled());
		QVERIFY(!(newView->execute(SCI_MARKERGET, 1) & lineMarks) && !(oldView->execute(SCI_MARKERGET, 1) & lineMarks));
		// Git Diff: the file against its index version
		if (!QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
		{
			const QString repo = _tmp.filePath(QStringLiteral("cprepo"));
			QDir().mkpath(repo);
			auto git = [&](const QStringList& args) {
				QProcess p;
				p.setWorkingDirectory(repo);
				p.start(QStringLiteral("git"), QStringList{ QStringLiteral("-c"), QStringLiteral("user.name=t"), QStringLiteral("-c"), QStringLiteral("user.email=t@t") } + args);
				p.waitForFinished();
			};
			git({ QStringLiteral("init"), QStringLiteral("-q") });
			writeFile(QStringLiteral("cprepo/g.txt"), "alpha\nbeta\n");
			git({ QStringLiteral("add"), QStringLiteral(".") });
			git({ QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("c") });
			open(writeFile(QStringLiteral("cprepo/g.txt"), "alpha\nBETA\ngamma\n"));
			QVERIFY(act("Git Diff")->isEnabled());
			act("Git Diff")->trigger();
			QTRY_VERIFY(act("Next Diff Block")->isEnabled());
			ScintillaEditView* other = view() == a ? b : a;
			QVERIFY(QString::fromUtf8(other->getText().c_str()) == QLatin1String("alpha\nbeta\n")
				|| QString::fromUtf8(view()->getText().c_str()) == QLatin1String("alpha\nbeta\n"));
			act("Clear All Compares")->trigger();
			QTRY_VERIFY(!act("Next Diff Block")->isEnabled());
		}
		while (_npp->getCurrentBuffer() && QString::fromWCharArray(_npp->getCurrentBuffer()->getFullPathName()).contains(QLatin1String("cp")))
		{
			const QString before = currentPath();
			_npp->command(IDM_FILE_CLOSE);
			QCoreApplication::processEvents();
			if (currentPath() == before)
				break;
		}
	}

	void nppExec()
	{
		if (!loaded("NppExec"))
			QSKIP("NppExec not built");
		auto act = [&](const char* item) {
			QAction* a = pluginAction(QStringLiteral("NppExec"), QString::fromLatin1(item));
			if (!a)
				qWarning("no NppExec item %s", item);
			return a;
		};
		QVERIFY(act("Execute NppExec Script..."));
		QVERIFY(act("Console Output Filters..."));
		act("Show NppExec Console")->trigger();
		QWidget* console = nullptr;
		QTRY_VERIFY((console = _npp->findChild<QWidget*>(QStringLiteral("NppExecConsole"))) && console->isVisible());
		auto* edit = console->findChild<QPlainTextEdit*>(QStringLiteral("console"));
		QVERIFY(edit);
		// a command typed in the Console runs at Enter
		// (and the next one is typed once it is done: READY)
		const QLatin1String ready("================ READY ================");
		auto run = [&](const QString& cmd, bool wait = true) {
			const qsizetype readyBefore = edit->toPlainText().count(ready);
			edit->setFocus();
			QTextCursor c = edit->textCursor();
			c.movePosition(QTextCursor::End);
			edit->setTextCursor(c);
			QTest::keyClicks(edit, cmd);
			QTest::keyClick(edit, Qt::Key_Return);
			if (wait)
				QTRY_VERIFY_WITH_TIMEOUT(edit->toPlainText().count(ready) > readyBefore, 10000);
		};
		run(QStringLiteral("set local n ~ 6*7"));
		run(QStringLiteral("echo n=$(n)"));
		QTRY_VERIFY(edit->toPlainText().contains(QLatin1String("\nn=42")));
		// a program: its output and its exit code
		run(QStringLiteral("expr 40 + 2"));
		QTRY_VERIFY(edit->toPlainText().contains(QLatin1String("\n42\n")));
		run(QStringLiteral("sh -c \"exit 3\""));
		QTRY_VERIFY(edit->toPlainText().contains(QLatin1String("(Exit code 3)")));
		// a running program reads what is typed in the Console
		const qsizetype started = edit->toPlainText().count(QLatin1String("Process started"));
		run(QStringLiteral("sh -c \"read x; echo got-$x\""), false);
		QTRY_VERIFY2(edit->toPlainText().count(QLatin1String("Process started")) > started, qPrintable(edit->toPlainText().right(600)));
		run(QStringLiteral("zz"));
		QTRY_VERIFY(edit->toPlainText().contains(QLatin1String("got-zz")));
		QTRY_VERIFY(edit->toPlainText().count(QLatin1String("<<< Process finished")) >= 3);
		// an editor command
		newDocument("");
		run(QStringLiteral("sel_settext from-console"));
		QTRY_COMPARE(text(), QStringLiteral("from-console"));
		// the dialogs
		auto rejectDialog = [&](const char* name, bool* seen) {
			QTimer::singleShot(100, this, [this, name, seen] {
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->objectName() == QLatin1String(name) && w->isVisible())
					{
						*seen = true;
						static_cast<QDialog*>(w)->reject();
					}
			});
		};
		bool sawDoExec = false;
		rejectDialog("NppExecDoExec", &sawDoExec);
		act("Execute NppExec Script...")->trigger();
		QTRY_VERIFY(sawDoExec);
		bool sawOptions = false;
		rejectDialog("NppExecAdvancedOptions", &sawOptions);
		act("Advanced Options...")->trigger();
		QTRY_VERIFY(sawOptions);
		bool sawFilters = false;
		rejectDialog("NppExecConsoleFilters", &sawFilters);
		act("Console Output Filters...")->trigger();
		QTRY_VERIFY(sawFilters);
		// closing the dock hides the Console; Show Console brings it back
		auto* dock = qobject_cast<QDockWidget*>(console->parentWidget());
		QVERIFY(dock);
		dock->close();
		QTRY_VERIFY(!console->isVisible());
		act("Show NppExec Console")->trigger();
		QTRY_VERIFY(console->isVisible());
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		QCoreApplication::processEvents();
	}

	void nppEventExec()
	{
		if (!loaded("NppEventExec") || !loaded("NppExec"))
			QSKIP("NppEventExec or NppExec not built");
		auto act = [&](const char* item) { return pluginAction(QStringLiteral("NppEventExec"), QString::fromLatin1(item)); };
		QVERIFY(act("Edit rules..."));
		QVERIFY(act("Execution queue..."));
		QVERIFY(act("About..."));
		auto top = [](const char* name) -> QDialog* {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QLatin1String(name) && w->isVisible())
					return qobject_cast<QDialog*>(w);
			return nullptr;
		};
		const QString fgScript = writeFile(QStringLiteral("evexec_fg.nppexec"), "echo EVEXEC-FG[$(ARGV[2])]\n");
		const QString bgScript = _tmp.filePath(QStringLiteral("evexec_bg.nppexec"));

		// the rules dialog: the rules of the file; a new rule edited and saved
		QStringList failures;
		bool rulesDone = false;
		QTimer::singleShot(100, this, [&] {
			QDialog* dlg = top("NppEventExecRules");
			if (!dlg)
			{
				failures << QStringLiteral("no rules dialog");
				return;
			}
			auto* list = dlg->findChild<QTreeWidget*>(QStringLiteral("rules"));
			if (dlg->windowTitle() != QLatin1String("NppEventExec: Rules") || list->topLevelItemCount() != 2
				|| list->topLevelItem(0)->text(0) != QLatin1String("no") || list->topLevelItem(1)->text(1) != QLatin1String("Echo \"saved\"")
				|| list->topLevelItem(1)->text(2) != QLatin1String("NPPN_FILESAVED") || list->topLevelItem(1)->text(5) != QLatin1String("yes"))
				failures << QStringLiteral("rules shown: ") + dlg->windowTitle();
			list->topLevelItem(1)->setSelected(true);
			dlg->findChild<QToolButton*>(QStringLiteral("add"))->click();
			if (list->topLevelItemCount() != 3 || !list->topLevelItem(2)->isSelected() || list->topLevelItem(2)->text(1) != QLatin1String("New rule")
				|| !dlg->windowTitle().endsWith(QLatin1String(" (modified)")))
				failures << QStringLiteral("add");
			QTimer::singleShot(100, this, [&] {
				QDialog* edit = top("NppEventExecEdit");
				if (!edit)
				{
					failures << QStringLiteral("no edit dialog");
					return;
				}
				auto* name = edit->findChild<QLineEdit*>(QStringLiteral("name"));
				name->setText(QString());
				edit->findChild<QPushButton*>(QStringLiteral("apply"))->click();
				auto* nameError = edit->findChild<QLabel*>(QStringLiteral("nameError"));
				if (!edit->isVisible() || !nameError->isVisible() || nameError->text() != QLatin1String("^ The value cannot be empty."))
					failures << QStringLiteral("validation");
				name->setText(QStringLiteral("Foreground"));
				auto* event = edit->findChild<QComboBox*>(QStringLiteral("event"));
				event->setCurrentIndex(event->findText(QStringLiteral("NPPN_FILEBEFORESAVE")));
				edit->findChild<QLineEdit*>(QStringLiteral("regex"))->setText(QStringLiteral(".*/evexec\\.txt"));
				edit->findChild<QLineEdit*>(QStringLiteral("command"))->setText(fgScript);
				edit->findChild<QCheckBox*>(QStringLiteral("enabled"))->setChecked(true);
				if (!edit->findChild<QCheckBox*>(QStringLiteral("foreground"))->isChecked())
					failures << QStringLiteral("new rule not foreground");
				edit->findChild<QPushButton*>(QStringLiteral("apply"))->click();
			});
			dlg->findChild<QToolButton*>(QStringLiteral("edit"))->click();
			if (list->topLevelItem(2)->text(1) != QLatin1String("Foreground") || list->topLevelItem(2)->text(0) != QLatin1String("yes")
				|| list->topLevelItem(2)->text(5) != QLatin1String("no"))
				failures << QStringLiteral("edited rule");
			dlg->findChild<QPushButton*>(QStringLiteral("save"))->click();
			if (dlg->windowTitle() != QLatin1String("NppEventExec: Rules"))
				failures << QStringLiteral("save");
			dlg->findChild<QPushButton*>(QStringLiteral("close"))->click();
			rulesDone = true;
		});
		act("Edit rules...")->trigger();
		QTRY_VERIFY(rulesDone);
		QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QStringLiteral("; "))));

		// the rules file, in upstream's format
		QFile csv(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/NppEventExec_rules.csv"));
		QVERIFY(csv.open(QIODevice::ReadOnly));
		QCOMPARE(QString::fromUtf8(csv.readAll()),
				 QStringLiteral("\"Event\",\"Enabled?\",\"Name\",\"Regex\",\"Command\",\"Background?\"\r\n"
								"NPPN_FILEBEFORESAVE,no,\"Format C/C++ source\",\".*[^.]\\.(c|cpp|h|hpp)\",\"Format C/C++ source\",no\r\n"
								"NPPN_FILESAVED,yes,\"Echo \"\"saved\"\"\",\".*/evexec\\.txt\",\"%1\",yes\r\n"
								"NPPN_FILEBEFORESAVE,yes,\"Foreground\",\".*/evexec\\.txt\",\"%2\",no\r\n")
					 .arg(bgScript, fgScript));

		// a save runs the foreground rule (the queue dialog blocks until NppExec is done), then the background one
		const QString doc = writeFile(QStringLiteral("evexec.txt"), "text\n");
		open(doc);
		sci(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("x"));
		bool queueSeen = false;
		auto* watch = new QTimer(this);
		watch->setInterval(5);
		connect(watch, &QTimer::timeout, this, [&] {
			if (top("NppEventExecQueue"))
				queueSeen = true;
		});
		watch->start();
		_npp->command(IDM_FILE_SAVE);
		const QString fg = QStringLiteral("EVEXEC-FG[%1]").arg(doc);
		const QString bg = QStringLiteral("EVEXEC-BG[%1]").arg(doc);
		QWidget* console = _npp->findChild<QWidget*>(QStringLiteral("NppExecConsole")); // NppExec shows it to run a script
		QVERIFY(console);
		auto* edit = console->findChild<QPlainTextEdit*>(QStringLiteral("console"));
		QVERIFY(edit->toPlainText().contains(fg)); // done before the save returned
		QTRY_VERIFY(edit->toPlainText().contains(bg));
		QVERIFY(edit->toPlainText().lastIndexOf(fg) < edit->toPlainText().lastIndexOf(bg));
		watch->stop();
		delete watch;
		QVERIFY(queueSeen);
		QTRY_VERIFY(!top("NppEventExecQueue"));

		// the queue and about dialogs
		bool sawQueue = false;
		QTimer::singleShot(100, this, [&] {
			if (QDialog* d = top("NppEventExecQueue"))
			{
				sawQueue = d->findChild<QTreeWidget*>(QStringLiteral("queue"))->topLevelItemCount() == 0;
				d->reject();
			}
		});
		act("Execution queue...")->trigger();
		QTRY_VERIFY(sawQueue);
		QVERIFY(checkAbout(act("About..."), QStringLiteral("NppEventExec"), QStringLiteral("NppEventExec"),
			QStringLiteral("https://github.com/MIvanchev/NppEventExec")).contains(QStringLiteral("Mihail Ivanchev")));
		_npp->command(IDM_FILE_CLOSE);
		QCoreApplication::processEvents();
	}

	void nppTextFX2()
	{
		if (!loaded("NppTextFX2"))
			QSKIP("NppTextFX2 not built");
		// the menus move to the menu bar, before Plugins, as upstream does: "TextFX", "TextFX Quick", "TextFX Viz"
		// (TextFX Quick and TextFX Viz are inside TextFX while "Move quick menus out of 'Plugins' menu" is off, the default)
		auto barMenu = [this](const QString& title) -> QMenu* {
			for (QAction* a : _npp->menuBar()->actions())
				if (a->menu() && a->menu()->title() == title)
					return a->menu();
			for (QAction* a : _npp->menuBar()->actions())
				if (a->menu() && a->menu()->title() == QStringLiteral("TextFX"))
					for (QAction* sub : a->menu()->actions())
						if (sub->menu() && sub->menu()->title() == title)
							return sub->menu();
			return nullptr;
		};
		newDocument("x");
		QTRY_VERIFY(barMenu(QStringLiteral("TextFX")));
		QVERIFY(barMenu(QStringLiteral("TextFX Quick")));
		QVERIFY(barMenu(QStringLiteral("TextFX Viz")));
		const QList<QAction*> bar = _npp->menuBar()->actions();
		int textfxAt = -1, pluginsAt = -1;
		for (int i = 0; i < bar.size(); ++i)
		{
			if (bar[i]->text() == QStringLiteral("TextFX"))
				textfxAt = i;
			if (bar[i]->text() == QStringLiteral("&Plugins"))
				pluginsAt = i;
		}
		QVERIFY(textfxAt >= 0 && textfxAt < pluginsAt);
		auto act = [&](const char* menu, const char* name) {
			QAction* a = findAction(barMenu(QString::fromUtf8(menu)), QString::fromUtf8(name));
			if (!a)
				qWarning("no TextFX item %s/%s", menu, name);
			return a;
		};
		QVERIFY(!pluginAction(QStringLiteral("TextFX Characters"), QStringLiteral("UPPER CASE")));
		QVERIFY(act("TextFX", "TextFX Characters/UPPER CASE"));
		QVERIFY(act("TextFX", "TextFX Edit/Line up multiple lines by (,)"));
		QVERIFY(act("TextFX", "TextFX Settings/About TextFX"));
		QVERIFY(act("TextFX Quick", "Find/Replace"));
		QVERIFY(act("TextFX", "TextFX Tools/+Sort ascending")->isCheckable());
		QVERIFY(!act("TextFX", "TEXTFX NULL FUNCTION") || !act("TextFX", "TEXTFX NULL FUNCTION")->isVisible());

		// conversions of the selection
		auto run = [&](const QByteArray& in, const char* menu, const char* item) {
			newDocument(in);
			selectAll();
			QAction* a = act(menu, item);
			if (!a)
				return QByteArray("<no item>");
			a->trigger();
			QCoreApplication::processEvents();
			const QByteArray out = text().toUtf8();
			sci(SCI_SETSAVEPOINT);
			_npp->command(IDM_FILE_CLOSE);
			return out;
		};
		QCOMPARE(run("He said 'hi'", "TextFX", "Convert quotes to \""), QByteArray("He said \"hi\""));
		QCOMPARE(run("hello World", "TextFX", "UPPER CASE"), QByteArray("HELLO WORLD"));
		QCOMPARE(run("hello wide world", "TextFX", "Proper Case"), QByteArray("Hello Wide World"));
		QCOMPARE(run("a,bb,c\naaa,b,cc\n", "TextFX", "Line up multiple lines by (,)"), QByteArray("a  ,bb,c\naaa,b ,cc\n"));
		QCOMPARE(run("b\na\nc\na\n", "TextFX", "Sort lines case sensitive (at column)"), QByteArray("a\na\nb\nc\n"));
		QCOMPARE(run("255", "TextFX", "Convert Decimal Number to Hex"), QByteArray("0xff"));
		QCOMPARE(run("<a href=\"x\">&</a>", "TextFX", "Encode HTML (&&<>\")"), QByteArray("&lt;a href=&quot;x&quot;&gt;&amp;&lt;/a&gt;"));
		QCOMPARE(run("Hello", "TextFX", "ROT13 Text"), QByteArray("Uryyb"));
		QCOMPARE(run("2\n3\n", "TextFX", "Insert Line Numbers"), QByteArray("00000001 2\n00000002 3\n"));

		// Viz: copy the selection to the clipboard
		run("copy me", "TextFX Viz", "Copy Entire Selection (no append)");
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("copy me"));

		// Find/Replace: upstream's dialog procedure on the Qt dialog; Cancel closes it
		newDocument("one two one");
		act("TextFX Quick", "Find/Replace")->trigger();
		QWidget* dlg = nullptr;
		QTRY_VERIFY((dlg = _npp->window()->findChild<QWidget*>(QStringLiteral("TextFXFindReplace"))) && dlg->isVisible());
		QVERIFY(dlg->findChild<QWidget*>(QStringLiteral("find")));
		dlg->findChild<QAbstractButton*>(QStringLiteral("cancel"))->click();
		QTRY_VERIFY(!_npp->window()->findChild<QWidget*>(QStringLiteral("TextFXFindReplace")) || !dlg->isVisible());
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// About: the NotePadLX one
		QVERIFY(checkAbout(act("TextFX", "TextFX Settings/About TextFX"), QStringLiteral("NppTextFX2"), QStringLiteral("NppTextFX2"),
			QStringLiteral("https://github.com/rainman74/NPPTextFX2")).contains(QStringLiteral("Chris Severance")));

		// (upstream writes NppTextFX.ini at NPPN_SHUTDOWN, which cleanupTestCase broadcasts)
		act("TextFX", "TextFX Tools/+Sort ascending")->trigger();
		QVERIFY(!act("TextFX", "TextFX Tools/+Sort ascending")->isChecked());
		act("TextFX", "TextFX Tools/+Sort ascending")->trigger();
		QVERIFY(act("TextFX", "TextFX Tools/+Sort ascending")->isChecked());
	}

	void cADdyTools()
	{
		if (!loaded("CADdyTools"))
			QSKIP("CADdyTools not built");
		QMenu* menu = nullptr;
		for (QAction* a : _npp->menuBar()->actions())
			if (a->menu() && a->menu()->title() == QStringLiteral("&Plugins"))
				for (QAction* p : a->menu()->actions())
					if (p->menu() && p->menu()->title() == QStringLiteral("CADdyTools"))
						menu = p->menu();
		QVERIFY(menu);
		// the items by name; "format to CADdy" and "format to Excel" are there twice (coordinates, then measurements)
		auto items = [&](const QString& name) {
			QList<QAction*> r;
			for (QAction* a : menu->actions())
				if (a->text() == name)
					r << a;
			return r;
		};
		QCOMPARE(menu->actions().size(), 26);
		QCOMPARE(menu->actions().at(0)->text(), QStringLiteral("---- coordinate  ----"));
		QVERIFY(menu->actions().at(14)->isSeparator());
		QCOMPARE(items(QStringLiteral("format to CADdy")).size(), 2);
		QAction* coordCADdy = items(QStringLiteral("format to CADdy")).at(0);
		QAction* coordExcel = items(QStringLiteral("format to Excel")).at(0);
		QAction* measCADdy = items(QStringLiteral("format to CADdy")).at(1);
		QAction* measExcel = items(QStringLiteral("format to Excel")).at(1);
		QAction* caplan = items(QStringLiteral("format to CAPLAN")).value(0);
		QVERIFY(caplan);
		auto findPanel = [](const QString& name) -> QWidget* {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (QWidget* p = w->objectName() == name ? w : w->findChild<QWidget*>(name))
					return p;
			return nullptr;
		};
		auto lines = [&] { return text().split(QLatin1Char('\n'), Qt::SkipEmptyParts); };
		// a CADdy line with the default columns
		auto coordLine = [](const QString& nr, const QString& e, const QString& n, const QString& z, const QString& code, const QString& descr = {}) {
			QString l = nr.leftJustified(18) + e.rightJustified(14) + n.rightJustified(14) + QLatin1Char(' ') + z.rightJustified(10) + QLatin1Char(' ') + code;
			if (!descr.isEmpty())
				l += QLatin1Char(' ') + descr;
			return l;
		};

		// coordinates: the kind comes from the first line; the measurement items are disabled
		_npp->command(IDM_FILE_CLOSEALL);
		open(writeFile(QStringLiteral("caddy_points.txt"), "P3 4410010.5 5700020.25 125.125 025 Haus\nP1 4410000,0 5700000.0 120.0 010\nP2 4410000.0 5700100.0 121.5 010\n"));
		QVERIFY(coordCADdy->isEnabled());
		QVERIFY(!caplan->isEnabled());
		QVERIFY(!menu->actions().at(0)->isEnabled());
		coordCADdy->trigger();
		QCOMPARE(lines(), QStringList({ coordLine(QStringLiteral("P3"), QStringLiteral("4410010.50000"), QStringLiteral("5700020.25000"), QStringLiteral("125.1250"), QStringLiteral("025"), QStringLiteral("Haus")),
								 coordLine(QStringLiteral("P1"), QStringLiteral("4410000.00000"), QStringLiteral("5700000.00000"), QStringLiteral("120.0000"), QStringLiteral("010")),
								 coordLine(QStringLiteral("P2"), QStringLiteral("4410000.00000"), QStringLiteral("5700100.00000"), QStringLiteral("121.5000"), QStringLiteral("010")) }));
		findAction(menu, QStringLiteral("... north"))->trigger();
		QStringList now = lines();
		QVERIFY(now.at(0).startsWith(QStringLiteral("P1 ")) && now.at(1).startsWith(QStringLiteral("P3 ")) && now.at(2).startsWith(QStringLiteral("P2 ")));
		coordExcel->trigger();
		QCOMPARE(lines().at(1), QStringLiteral("P3\t4410010,50\t5700020,25\t125,125\t025\tHaus"));
		QCOMPARE(lines().at(0), QStringLiteral("P1\t4410000,00\t5700000,00\t120,00\t010\t"));
		coordCADdy->trigger(); // back from the Excel format
		QCOMPARE(lines().at(0), coordLine(QStringLiteral("P1"), QStringLiteral("4410000.00000"), QStringLiteral("5700000.00000"), QStringLiteral("120.0000"), QStringLiteral("010")));

		// polar values P1 -> P2
		findAction(menu, QStringLiteral("polar coordinates"))->trigger();
		QWidget* polar = nullptr;
		QTRY_VERIFY((polar = findPanel(QStringLiteral("CADdyToolsPolar"))) && polar->isVisible());
		polar->findChild<QComboBox*>(QStringLiteral("startPoint"))->setEditText(QStringLiteral("P1"));
		polar->findChild<QComboBox*>(QStringLiteral("endPoint"))->setEditText(QStringLiteral("P2"));
		QCOMPARE(polar->findChild<QComboBox*>(QStringLiteral("startPoint"))->count(), 3);
		polar->findChild<QPushButton*>(QStringLiteral("calculate"))->click();
		QCOMPARE(polar->findChild<QLineEdit*>(QStringLiteral("riwi"))->text(), QStringLiteral("0.0000"));
		QCOMPARE(polar->findChild<QLineEdit*>(QStringLiteral("length"))->text(), QStringLiteral("100.000"));
		QCOMPARE(polar->findChild<QLineEdit*>(QStringLiteral("deltaH"))->text(), QStringLiteral("1.500"));
		QCOMPARE(polar->findChild<QLineEdit*>(QStringLiteral("distance"))->text(), QStringLiteral("100.011"));
		QCOMPARE(polar->findChild<QLineEdit*>(QStringLiteral("clination"))->text(), QStringLiteral("1.5"));

		// rotation about P1 so that P2 lies at 100 gon (east)
		findAction(menu, QStringLiteral("rotate coordinates around point"))->trigger();
		QWidget* rotate = nullptr;
		QTRY_VERIFY((rotate = findPanel(QStringLiteral("CADdyToolsRotate"))) && rotate->isVisible());
		rotate->findChild<QComboBox*>(QStringLiteral("rotPoint"))->setEditText(QStringLiteral("P1"));
		rotate->findChild<QComboBox*>(QStringLiteral("dirPoint"))->setEditText(QStringLiteral("P2"));
		rotate->findChild<QLineEdit*>(QStringLiteral("direction"))->setText(QStringLiteral("100"));
		rotate->findChild<QPushButton*>(QStringLiteral("calcRotation"))->click();
		now = lines();
		QCOMPARE(now.at(0), coordLine(QStringLiteral("P1"), QStringLiteral("0.00000"), QStringLiteral("0.00000"), QStringLiteral("120.0000"), QStringLiteral("010")));
		QCOMPARE(now.at(1), coordLine(QStringLiteral("P3"), QStringLiteral("20.25000"), QStringLiteral("-10.50000"), QStringLiteral("125.1250"), QStringLiteral("025"), QStringLiteral("Haus")));
		QCOMPARE(now.at(2), coordLine(QStringLiteral("P2"), QStringLiteral("100.00000"), QStringLiteral("0.00000"), QStringLiteral("121.5000"), QStringLiteral("010")));

		// translation of all points (no selection)
		findAction(menu, QStringLiteral("translate coordinates"))->trigger();
		QWidget* translate = nullptr;
		QTRY_VERIFY((translate = findPanel(QStringLiteral("CADdyToolsTranslate"))) && translate->isVisible());
		sci(SCI_SETEMPTYSELECTION, 0);
		translate->findChild<QLineEdit*>(QStringLiteral("translEast"))->setText(QStringLiteral("1"));
		translate->findChild<QLineEdit*>(QStringLiteral("translNorth"))->setText(QStringLiteral("2,5"));
		translate->findChild<QLineEdit*>(QStringLiteral("translElev"))->setText(QStringLiteral("-0.5"));
		translate->findChild<QPushButton*>(QStringLiteral("translate"))->click();
		QCOMPARE(lines().at(2), coordLine(QStringLiteral("P2"), QStringLiteral("101.00000"), QStringLiteral("2.50000"), QStringLiteral("121.0000"), QStringLiteral("010")));

		// change code: every 010 becomes 099
		findAction(menu, QStringLiteral("change CADdy-code"))->trigger();
		QWidget* code = nullptr;
		QTRY_VERIFY((code = findPanel(QStringLiteral("CADdyToolsChangeCode"))) && code->isVisible());
		QCOMPARE(code->findChild<QComboBox*>(QStringLiteral("codeOld"))->count(), 2);
		code->findChild<QComboBox*>(QStringLiteral("codeOld"))->setEditText(QStringLiteral("010"));
		code->findChild<QComboBox*>(QStringLiteral("codeNew"))->setEditText(QStringLiteral("099"));
		code->findChild<QPushButton*>(QStringLiteral("setCode"))->click();
		now = lines();
		QVERIFY2(now.at(0).endsWith(QStringLiteral(" 099")) && now.at(2).endsWith(QStringLiteral(" 099")) && now.at(1).endsWith(QStringLiteral("025 Haus")), qPrintable(now.join(QLatin1Char('|'))));
		// by point name with a wildcard: P2* gets 077
		code->findChild<QComboBox*>(QStringLiteral("pointnumber"))->setEditText(QStringLiteral("P2*"));
		code->findChild<QComboBox*>(QStringLiteral("pointCodeNew"))->setEditText(QStringLiteral("077"));
		code->findChild<QPushButton*>(QStringLiteral("setPointCode"))->click();
		now = lines();
		QVERIFY2(now.at(2).endsWith(QStringLiteral(" 077")) && now.at(0).endsWith(QStringLiteral(" 099")), qPrintable(now.join(QLatin1Char('|'))));

		// compare and transform: two coordinate files open
		_npp->command(IDM_FILE_CLOSEALL);
		const QString src = writeFile(QStringLiteral("caddy_src.txt"), "P1 1000.0 2000.0 100.0 010\nP2 1100.0 2000.0 101.0 010\nP3 1000.0 2100.0 102.0 010\nN1 1050.0 2050.0 103.0 020\n");
		const QString dst = writeFile(QStringLiteral("caddy_dst.txt"), "P1 1010.0 2020.0 101.0 010\nP2 1110.0 2020.0 102.0 010\nP3 1010.0 2120.0 103.0 010\n");
		open(src);
		open(dst);
		open(src);
		QAction* compareItem = findAction(menu, QStringLiteral("compare coordinates"));
		QVERIFY(compareItem->isEnabled());
		compareItem->trigger();
		QWidget* compare = nullptr;
		QTRY_VERIFY((compare = findPanel(QStringLiteral("CADdyToolsCompare"))) && compare->isVisible());
		auto* grid = compare->findChild<QTableWidget*>(QStringLiteral("compareGrid"));
		QCOMPARE(grid->rowCount(), 3);
		QCOMPARE(grid->item(0, 0)->text(), QStringLiteral("P1"));
		QCOMPARE(grid->item(0, 1)->text(), QStringLiteral("1000,000"));
		QCOMPARE(grid->item(0, 7)->text(), QStringLiteral("10,000"));
		QCOMPARE(grid->item(0, 8)->text(), QStringLiteral("20,000"));
		QCOMPARE(grid->item(0, 9)->text(), QStringLiteral("1,000"));
		QCOMPARE(grid->item(0, 10)->text(), QStringLiteral("22,361"));
		QCOMPARE(grid->item(0, 11)->text(), QStringLiteral("22,383"));
		QCOMPARE(grid->item(0, 12)->text(), QStringLiteral("29,5167"));
		QCOMPARE(currentPath(), src); // back on the current file
		compare->findChild<QPushButton*>(QStringLiteral("close"))->click();
		QTRY_VERIFY(!compare->isVisible());

		findAction(menu, QStringLiteral("transform coordinates"))->trigger();
		QWidget* transform = nullptr;
		QTRY_VERIFY((transform = findPanel(QStringLiteral("CADdyToolsTransform"))) && transform->isVisible());
		QCOMPARE(transform->findChild<QComboBox*>(QStringLiteral("source"))->currentText(), src);
		QCOMPARE(transform->findChild<QComboBox*>(QStringLiteral("destination"))->currentText(), dst);
		QVERIFY(!transform->findChild<QPushButton*>(QStringLiteral("makeTransform"))->isEnabled());
		transform->findChild<QPushButton*>(QStringLiteral("calcTransform"))->click();
		auto* tgrid = transform->findChild<QTableWidget*>(QStringLiteral("transformGrid"));
		QCOMPARE(tgrid->rowCount(), 3);
		QCOMPARE(tgrid->item(1, 0)->text(), QStringLiteral("P2"));
		QCOMPARE(tgrid->item(1, 4)->text(), QStringLiteral("0,000"));
		QCOMPARE(tgrid->item(1, 10)->checkState(), Qt::Checked);
		QCOMPARE(transform->findChild<QLineEdit*>(QStringLiteral("sigmaXY"))->text(), QStringLiteral("0,000"));
		QCOMPARE(transform->findChild<QLineEdit*>(QStringLiteral("sigmaZ"))->text(), QStringLiteral("0,000"));
		QVERIFY(transform->findChild<QPushButton*>(QStringLiteral("makeTransform"))->isEnabled());
		transform->findChild<QPushButton*>(QStringLiteral("makeTransform"))->click();
		QCOMPARE(currentPath(), dst);
		now = lines();
		QCOMPARE(now.size(), 4);
		QCOMPARE(now.at(3), coordLine(QStringLiteral("N1"), QStringLiteral("1060.00000"), QStringLiteral("2070.00000"), QStringLiteral("104.0000"), QStringLiteral("020")));
		QCoreApplication::processEvents();
		sci(SCI_SETSAVEPOINT);
		// the new points into a new file <source>_WORLD.txt
		transform->findChild<QCheckBox*>(QStringLiteral("newPointsNewTab"))->setChecked(true);
		transform->findChild<QPushButton*>(QStringLiteral("makeTransform"))->click();
		QCOMPARE(currentPath(), _tmp.filePath(QStringLiteral("caddy_src_WORLD.txt")));
		QCOMPARE(lines(), QStringList({ coordLine(QStringLiteral("N1"), QStringLiteral("1060.00000"), QStringLiteral("2070.00000"), QStringLiteral("104.0000"), QStringLiteral("020")) }));
		QCoreApplication::processEvents();
		QTRY_VERIFY(!transform->isVisible()); // three files open now
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSEALL);

		// measurements: stations "-name" and their targets
		open(writeFile(QStringLiteral("caddy_meas.txt"), "-PB153 1.53 025\nH16 116.3244 253.163 101.1235 1.62 025\nPB1091 310.346 88.865 100.4448 1.41 025\n-PB153 1.53 025\nH16 116.3244 253.163 101.1219 1.62 025\n"));
		QVERIFY(caplan->isEnabled());
		QVERIFY(!coordCADdy->isEnabled());
		measCADdy->trigger();
		const QString station = QStringLiteral("-PB153").leftJustified(18) + QStringLiteral("1.530").rightJustified(8) + QStringLiteral(" 025");
		auto target = [](const QString& nr, const QString& hz, const QString& s, const QString& v, const QString& d) {
			return nr.leftJustified(18) + hz.rightJustified(10) + s.rightJustified(11) + QLatin1Char(' ') + v.rightJustified(10) + QLatin1Char(' ') + d.rightJustified(8) + QStringLiteral(" 025");
		};
		QCOMPARE(lines(), QStringList({ station, target(QStringLiteral("H16"), QStringLiteral("116.32440"), QStringLiteral("253.1630"), QStringLiteral("101.12350"), QStringLiteral("1.620")),
								 target(QStringLiteral("PB1091"), QStringLiteral("310.34600"), QStringLiteral("88.8650"), QStringLiteral("100.44480"), QStringLiteral("1.410")), station,
								 target(QStringLiteral("H16"), QStringLiteral("116.32440"), QStringLiteral("253.1630"), QStringLiteral("101.12190"), QStringLiteral("1.620")) }));
		caplan->trigger(); // one station line for PB153
		now = lines();
		QCOMPARE(now.size(), 4);
		QCOMPARE(now.at(0), station);
		QCOMPARE(now.count(station), 1);
		measExcel->trigger();
		QCOMPARE(lines().at(0), QStringLiteral("-PB153\t\t\t\t1,53\t025\t"));
		QCOMPARE(lines().at(1), QStringLiteral("H16\t116,3244\t253,163\t101,1235\t1,62\t025\t"));
		measCADdy->trigger();
		// instrument and reflector heights of every point
		findAction(menu, QStringLiteral("set station- / target-height"))->trigger();
		QWidget* heights = nullptr;
		QTRY_VERIFY((heights = findPanel(QStringLiteral("CADdyToolsChangeID"))) && heights->isVisible());
		heights->findChild<QComboBox*>(QStringLiteral("pointnumber"))->setEditText(QStringLiteral("*"));
		heights->findChild<QLineEdit*>(QStringLiteral("newId"))->setText(QStringLiteral("1.6"));
		heights->findChild<QPushButton*>(QStringLiteral("setId"))->click();
		now = lines();
		QVERIFY2(now.at(0).endsWith(QStringLiteral("1.600 025")) && now.at(1).endsWith(QStringLiteral("1.600 025")), qPrintable(now.join(QLatin1Char('|'))));
		sci(SCI_SETSAVEPOINT);

		// the settings panel: CADdyTools.ini, upstream's keys
		findAction(menu, QStringLiteral("Settings"))->trigger();
		QWidget* settings = nullptr;
		QTRY_VERIFY((settings = findPanel(QStringLiteral("CADdyToolsSettings"))) && settings->isVisible());
		QCOMPARE(settings->findChild<QLineEdit*>(QStringLiteral("PointName_Length"))->text(), QStringLiteral("18"));
		QCOMPARE(settings->findChild<QLineEdit*>(QStringLiteral("Hz_Column"))->text(), QStringLiteral("2"));
		settings->findChild<QLineEdit*>(QStringLiteral("Elev_Decimals"))->setText(QStringLiteral("3"));
		settings->findChild<QPushButton*>(QStringLiteral("apply"))->click();
		QFile iniFile(QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/CADdyTools.ini"));
		QVERIFY(iniFile.open(QIODevice::ReadOnly));
		const QString ini = QString::fromUtf8(iniFile.readAll());
		QVERIFY2(ini.contains(QStringLiteral("Elev_Decimals=3")) && ini.contains(QStringLiteral("Dz_Column=2")) && ini.contains(QStringLiteral("PointName_ToUpper=1")), qPrintable(ini));
		settings->findChild<QLineEdit*>(QStringLiteral("Elev_Decimals"))->setText(QStringLiteral("4"));
		settings->findChild<QPushButton*>(QStringLiteral("apply"))->click();
		_npp->command(IDM_FILE_CLOSEALL);

		QVERIFY(!checkAbout(findAction(menu, QStringLiteral("About ...")), QStringLiteral("CADdyTools"), QStringLiteral("CADdyTools"), QStringLiteral("https://github.com/MarioRosi/CADdyTools")).isEmpty());
	}

	void cSVLint()
	{
		if (!loaded("CSVLint"))
			QSKIP("CSVLint not built");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile xml(confDir + QStringLiteral("/CSVLint.xml"));
		QVERIFY(xml.open(QIODevice::ReadOnly));
		const QByteArray styles = xml.readAll();
		QVERIFY(styles.contains("<LexerType name=\"CSVLint\" desc=\"CSV Lint\" excluded=\"no\" ext=\"ssv tsv skv\">"));
		QVERIFY(styles.contains("name=\"ColumnColor12\" fgColor=\"000000\" bgColor=\"FFC0C0\""));

		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto ok = [](QWidget* dlg) { QTimer::singleShot(0, dlg->findChild<QPushButton*>(QStringLiteral("btnOk")), &QPushButton::click); };

		// the lexer: one style per column, the separators style 0, a quoted value with a comma is one column
		_npp->command(IDM_FILE_CLOSEALL);
		const QByteArray data = "id,name,date,amount\n1,Alice,2024-01-15,12.50\n2,Bob,2024-02-20,7.25\n3,\"Carol, Jr\",2024-03-01,100.00\n";
		const QString csv = writeFile(QStringLiteral("people.csv"), data);
		QCOMPARE(lexerOf(QStringLiteral("people.csv"), data), QByteArray("CSVLint"));
		// xsvViewer shows .csv files as a locked table: back to the text
		if (QAction* table = pluginAction(QStringLiteral("xsvViewer++"), QStringLiteral("Table / Text")); table && sci(SCI_GETREADONLY))
			table->trigger();
		QTRY_COMPARE(sci(SCI_GETREADONLY), 0);
		QCOMPARE(sci(SCI_GETSTYLEAT, 0), 1);
		QCOMPARE(sci(SCI_GETSTYLEAT, 2), 0); // ","
		QCOMPARE(sci(SCI_GETSTYLEAT, 3), 2);
		QCOMPARE(sci(SCI_GETSTYLEAT, 16), 4);
		const int carol = static_cast<int>(text().indexOf(QStringLiteral("Jr")));
		QCOMPARE(sci(SCI_GETSTYLEAT, carol), 2);
		QCOMPARE(sci(SCI_GETSTYLEAT, carol + 4), 3);

		// the window: the metadata detected from the data
		QAction* window = pluginAction(QStringLiteral("CSV Lint"), QStringLiteral("CSV Lint window"));
		QVERIFY(window);
		window->trigger();
		QWidget* dock = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QStringLiteral("CsvLintWindow"))
				dock = w;
		QVERIFY(dock);
		QTRY_VERIFY(dock->isVisible());
		auto* ini = dock->findChild<QPlainTextEdit*>(QStringLiteral("txtSchemaIni"));
		auto* output = dock->findChild<QPlainTextEdit*>(QStringLiteral("txtOutput"));
		const QString detected = QStringLiteral("Format=CSVDelimited\nColNameHeader=True\nDateTimeFormat=yyyy-mm-dd\nDecimalSymbol=.\nNumberDigits=2\n"
			"Col1=id Integer Width 1\nCol2=name Text Width 9\nCol3=date DateTime Width 10\nCol4=amount Float Width 6\n");
		QCOMPARE(ini->toPlainText(), detected);
		auto button = [&](const char* name) { dock->findChild<QPushButton*>(QString::fromLatin1(name))->click(); };

		// validate: no errors, then two errors on line 3; a double-click on the error selects the value
		button("btnValidate");
		QVERIFY2(output->toPlainText().startsWith(QStringLiteral("Inspected 4 lines, no data errors found")), qPrintable(output->toPlainText()));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("id,name,date,amount\n1,Alice,2024-01-15,12.50\nx,Bob,2024-13-20,7.25\n"));
		button("btnValidate");
		QVERIFY2(output->toPlainText().startsWith(QStringLiteral("** error line 3: Column 1 value \"x\" not a valid integer value, Column 3 value \"2024-13-20\" not a valid datetime value\n"
			"Inspected 3 lines, 2 data errors found")), qPrintable(output->toPlainText()));
		QTest::mouseDClick(output->viewport(), Qt::LeftButton, {}, output->cursorRect(QTextCursor(output->document())).center());
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 2);
		QCOMPARE(selection(), QStringLiteral("x"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(data.constData()));

		// sort descending on amount (as numbers)
		onModal(QStringLiteral("CSVLintSort"), [&](QWidget* dlg) {
			QVERIFY(!dlg->findChild<QPushButton*>(QStringLiteral("btnOk"))->isEnabled()); // "(select a column)"
			dlg->findChild<QComboBox*>(QStringLiteral("cmbSelectColumn"))->setCurrentText(QStringLiteral("amount"));
			dlg->findChild<QRadioButton*>(QStringLiteral("rdbtnDescending"))->setChecked(true);
			ok(dlg);
		});
		button("btnSort");
		QCOMPARE(text(), QStringLiteral("id,name,date,amount\n3,\"Carol, Jr\",2024-03-01,100.00\n1,Alice,2024-01-15,12.50\n2,Bob,2024-02-20,7.25\n"));
		QVERIFY(output->toPlainText().startsWith(QStringLiteral("Sort data descending on column 'amount' is ready")));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(data.constData()));

		// reformat: separator ";", datetime dd/MM/yyyy, decimal comma
		onModal(QStringLiteral("CSVLintReformat"), [&](QWidget* dlg) {
			dlg->findChild<QCheckBox*>(QStringLiteral("chkSeparator"))->setChecked(true);
			dlg->findChild<QComboBox*>(QStringLiteral("cmbSeparator"))->setCurrentText(QStringLiteral(";"));
			dlg->findChild<QCheckBox*>(QStringLiteral("chkDateTime"))->setChecked(true);
			dlg->findChild<QComboBox*>(QStringLiteral("cmbDateTime"))->setCurrentText(QStringLiteral("dd/MM/yyyy"));
			dlg->findChild<QCheckBox*>(QStringLiteral("chkDecimal"))->setChecked(true);
			dlg->findChild<QComboBox*>(QStringLiteral("cmbDecimal"))->setCurrentText(QStringLiteral(","));
			ok(dlg);
		});
		button("btnReformat");
		QCOMPARE(text(), QStringLiteral("id;name;date;amount\n1;Alice;15/01/2024;12,50\n2;Bob;20/02/2024;7,25\n3;Carol, Jr;01/03/2024;100,00\n"));
		QVERIFY2(output->toPlainText().startsWith(QStringLiteral("Reformat column separator from , to ;\nReformat datetime format from \"yyyy-MM-dd\" to \"dd/MM/yyyy\"\n"
			"Reformat decimal separator from . to ,\nGeneral settings: Trim all values\nReformat data is ready")), qPrintable(output->toPlainText()));
		QVERIFY(ini->toPlainText().startsWith(QStringLiteral("Format=Delimited(;)\nColNameHeader=True\nDateTimeFormat=dd/mm/yyyy\nDecimalSymbol=,\n")));
		// the lexer follows: ";" is now the separator
		sci(SCI_COLOURISE, 0, -1);
		QCOMPARE(sci(SCI_GETSTYLEAT, 2), 0);
		QCOMPARE(sci(SCI_GETSTYLEAT, 3), 2);
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(data.constData()));
		onModal(QStringLiteral("CSVLintDetectColumns"), [&](QWidget* dlg) { ok(dlg); });
		auto* autoDetect = dock->findChild<QCheckBox*>(QStringLiteral("chkAutoDetect"));
		QVERIFY(autoDetect->isChecked());
		button("btnDetectColumns");
		QCOMPARE(ini->toPlainText(), detected);
		QVERIFY(output->toPlainText().startsWith(QStringLiteral("Detecting columns from data is ready")));

		// add column: split "date" on "-", the 1st occurrence
		onModal(QStringLiteral("CSVLintColumnSplit"), [&](QWidget* dlg) {
			dlg->findChild<QComboBox*>(QStringLiteral("cmbSelectColumn"))->setCurrentText(QStringLiteral("date"));
			dlg->findChild<QRadioButton*>(QStringLiteral("rdbtnSplitCharacter"))->setChecked(true);
			dlg->findChild<QLineEdit*>(QStringLiteral("txtSplitCharacter"))->setText(QStringLiteral("-"));
			dlg->findChild<QSpinBox*>(QStringLiteral("numSplitNth"))->setValue(1);
			ok(dlg);
		});
		button("btnSplit");
		QCOMPARE(text(), QStringLiteral("id,name,date,date (2),date (3),amount\n1,Alice,2024-01-15,2024,01-15,12.50\n2,Bob,2024-02-20,2024,02-20,7.25\n"
			"3,\"Carol, Jr\",2024-03-01,2024,03-01,100.00\n"));
		QVERIFY(output->toPlainText().startsWith(QStringLiteral("Column \"date\" was split on character -\nAdd new column is ready")));
		QVERIFY(ini->toPlainText().contains(QStringLiteral("Col4=\"date (2)\" Integer Width 4\n;Col4=\"date (2)\" Enumeration 2024\nCol5=\"date (3)\" Text Width 5\n")));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(data.constData()));
		button("btnDetectColumns");

		// Apply: the edited metadata is saved to schema.ini next to the file
		auto* apply = dock->findChild<QPushButton*>(QStringLiteral("btnApply"));
		ini->setPlainText(QString(detected).replace(QStringLiteral("Col2=name Text Width 9"), QStringLiteral("Col2=fullname Text Width 20")));
		ini->document()->setModified(true); // as typing does
		QVERIFY(apply->isEnabled());
		apply->click();
		QVERIFY(!apply->isEnabled());
		QFile schema(_tmp.filePath(QStringLiteral("schema.ini")));
		QVERIFY(schema.open(QIODevice::ReadOnly));
		const QByteArray schemaText = schema.readAll();
		QVERIFY2(schemaText.startsWith("[people.csv]\nFormat=CSVDelimited\n") && schemaText.contains("Col2=fullname Text Width 20\n"), schemaText.constData());

		// select columns: the distinct names with a count
		onModal(QStringLiteral("CSVLintColumnsSelect"), [&](QWidget* dlg) {
			auto* available = dlg->findChild<QListWidget*>(QStringLiteral("listAvailableColumns"));
			QCOMPARE(available->count(), 4);
			available->setCurrentRow(3);
			dlg->findChild<QPushButton*>(QStringLiteral("btnColSelect"))->click();
			available->setCurrentRow(0);
			dlg->findChild<QPushButton*>(QStringLiteral("btnColSelect"))->click();
			QCOMPARE(dlg->findChild<QListWidget*>(QStringLiteral("listSelectedColumns"))->item(0)->text(), QStringLiteral("amount"));
			dlg->findChild<QCheckBox*>(QStringLiteral("chkNewFile"))->setChecked(true);
			ok(dlg);
		});
		pluginAction(QStringLiteral("CSV Lint"), QStringLiteral("Select columns"))->trigger();
		QCOMPARE(text(), QStringLiteral("amount,id\n12.50,1\n7.25,2\n100.00,3\n"));
		QVERIFY(currentPath() != csv);
		open(csv);

		// analyse report
		pluginAction(QStringLiteral("CSV Lint"), QStringLiteral("Analyse data report"))->trigger();
		QVERIFY2(text().startsWith(QStringLiteral("Analyze data report\nNotePadLX CSV Lint plug-in: v0.4.9.1\nFile: people.csv\n")), qPrintable(text()));
		QVERIFY(text().contains(QStringLiteral("4: amount\nDataTypes      : decimal (3 = 100.0%)\nWidth range    : 4 ~ 6 characters\nDecimal range  : 7.25 ~ 100.00\n")));
		open(csv);

		// convert data
		auto convert = [&](const char* radio) {
			onModal(QStringLiteral("CSVLintDataConvert"), [&, radio](QWidget* dlg) {
				dlg->findChild<QRadioButton*>(QString::fromLatin1(radio))->setChecked(true);
				ok(dlg);
			});
			pluginAction(QStringLiteral("CSV Lint"), QStringLiteral("Convert data"))->trigger();
			const QString result = text();
			open(csv);
			return result;
		};
		const QString json = convert("rdbtnJSON");
		QVERIFY2(json.contains(QStringLiteral("\t\t{\n\t\t\t\"id\": 3,\n\t\t\t\"fullname\": \"Carol, Jr\",\n\t\t\t\"date\": \"2024-03-01T00:00:00\",\n\t\t\t\"amount\": 100.00\n\t\t}\n\t]\n}")), qPrintable(json));
		QJsonParseError err;
		QJsonDocument::fromJson(json.toUtf8(), &err);
		QCOMPARE(err.error, QJsonParseError::NoError);
		const QString sql = convert("rdbtnSQL");
		QVERIFY2(sql.contains(QStringLiteral("CREATE TABLE people (\n\t_record_number int NOT NULL AUTO_INCREMENT,\n\tid integer, -- NOT NULL\n\tfullname varchar(20),\n"
			"\tdate datetime,\n\tamount numeric(6,2),\n\tprimary key(_record_number)\n);\n")), qPrintable(sql));
		QVERIFY(sql.contains(QStringLiteral(") VALUES\n(1, 'Alice', '2024-01-15 00:00:00', 12.50),\n(2, 'Bob', '2024-02-20 00:00:00', 7.25),\n(3, 'Carol, Jr', '2024-03-01 00:00:00', 100.00);\n")));
		const QString xmlOut = convert("rdbtnXML");
		QVERIFY2(xmlOut.startsWith(QStringLiteral("<xml>\n\t<!--\n")) && xmlOut.endsWith(QStringLiteral("\t<people>\n\t\t<id>3</id>\n\t\t<fullname>Carol, Jr</fullname>\n"
			"\t\t<date>2024-03-01T00:00:00</date>\n\t\t<amount>100.00</amount>\n\t</people>\n</xml>\n")), qPrintable(xmlOut));
		const QString html = convert("rdbtnHTML");
		QVERIFY(html.contains(QStringLiteral("<table class=\"csvlint-table\">\n\t<thead>\n\t\t<tr>\n\t\t\t<th>id</th>\n")));
		QVERIFY(html.contains(QStringLiteral("\t\t\t<td>Carol, Jr</td>\n\t\t\t<td>2024-03-01</td>\n")));
		QVERIFY(html.endsWith(QStringLiteral("</table>\n</body>\n</html>\n")));

		// generate metadata
		auto generate = [&](const char* radio) {
			onModal(QStringLiteral("CSVLintMetaDataGenerate"), [&, radio](QWidget* dlg) {
				dlg->findChild<QRadioButton*>(QString::fromLatin1(radio))->setChecked(true);
				ok(dlg);
			});
			pluginAction(QStringLiteral("CSV Lint"), QStringLiteral("Generate metadata"))->trigger();
			const QString result = text();
			open(csv);
			return result;
		};
		const QString python = generate("rdbtnPython");
		QVERIFY(python.contains(QStringLiteral("df = pd.read_csv(filename, sep=',', decimal='.', header=0, parse_dates=col_dates)\n")));
		QVERIFY(python.contains(QStringLiteral("col_types = {\n    \"id\": np.int64,\n    \"fullname\": str,\n    \"amount\": str # numeric\n}\n")));
		QCOMPARE(generate("rdbtnSchemaIni"), QStringLiteral("[people.csv]\nFormat=CSVDelimited\nColNameHeader=True\nDateTimeFormat=yyyy-mm-dd\nDecimalSymbol=.\nNumberDigits=2\n"
			"Col1=id Integer Width 1\nCol2=fullname Text Width 20\nCol3=date DateTime Width 10\nCol4=amount Float Width 6\n"));
		const QString schemaJson = generate("rdbtnSchemaJSON");
		QCOMPARE(QJsonDocument::fromJson(schemaJson.toUtf8()).object().value(QStringLiteral("tableSchema")).toObject().value(QStringLiteral("columns")).toArray().at(3).toObject()
			.value(QStringLiteral("datatype")).toObject().value(QStringLiteral("format")).toObject().value(QStringLiteral("pattern")).toString(), QStringLiteral("#0.00"));
		QCOMPARE(generate("rdbtnDatadictCSV"), QStringLiteral("Nr,ColumnName,DataType,Width,Decimals,Mask,Enumeration\n1,id,Integer,1,,,\n2,fullname,String,20,,,\n"
			"3,date,Date,10,,yyyy-MM-dd,\n4,amount,Decimal,6,2,#0.00,\n"));
		const QString rScript = generate("rdbtnRScript");
		QVERIFY(rScript.contains(QStringLiteral("df$date <- as.Date(df$date, format=\"%Y-%m-%d\")\n")));
		QVERIFY(rScript.contains(QStringLiteral("df <- read.csv(filename, sep=',', dec=\".\", header=TRUE)\n")));
		const QString ps1 = generate("rdbtnPowerShell");
		QVERIFY(ps1.contains(QStringLiteral("\t\t$row.date     = [datetime]::parseexact($row.date, 'yyyy-MM-dd', $null)\n")));
		QVERIFY(ps1.contains(QStringLiteral("(\"{0,1} {1,-20} {2,-10} {3,6}\" -f $row.id, $row.fullname, $row.date, $row.amount)")));

		// the [Colors] button switches the file to its previous language and back
		const int csvLang = _npp->getCurrentBuffer()->getLangType();
		button("btnEnableDisable");
		QVERIFY(_npp->getCurrentBuffer()->getLangType() != csvLang);
		button("btnEnableDisable");
		QCOMPARE(_npp->getCurrentBuffer()->getLangType(), csvLang);

		// Settings: SeparatorColor colors the separators with their column
		onModal(QStringLiteral("CSVLintSettings"), [&](QWidget* dlg) {
			dlg->findChild<QCheckBox*>(QStringLiteral("SeparatorColor"))->setChecked(true);
			QTimer::singleShot(0, dlg->findChild<QPushButton*>(QStringLiteral("Ok")), &QPushButton::click);
		});
		pluginAction(QStringLiteral("CSV Lint"), QStringLiteral("&Settings"))->trigger();
		button("btnDetectColumns");
		sci(SCI_COLOURISE, 0, -1);
		QCOMPARE(sci(SCI_GETSTYLEAT, 2), 1);

		// the settings, kept in "CSV Lint.ini"
		QFile settingsIni(confDir + QStringLiteral("/CSV Lint.ini"));
		QVERIFY(settingsIni.open(QIODevice::ReadOnly));
		const QByteArray settingsText = settingsIni.readAll();
		QVERIFY(settingsText.startsWith("; CSV Lint for NotePadLX\n\n[Analyze]\n"));
		QVERIFY(settingsText.contains("\n[UserDialogs]\n"));
		QVERIFY(settingsText.contains("\nSeparatorColor=True\n"));
		QVERIFY(settingsText.contains("\nSortColName=amount\n"));
		QVERIFY(settingsText.contains("\nSelectCols=amount|id\n"));
		QVERIFY(settingsText.contains("\nReformatOptions=1;2;3;\n"));

		QVERIFY(!checkAbout(pluginAction(QStringLiteral("CSV Lint"), QStringLiteral("About")), QStringLiteral("CSVLint"), QStringLiteral("CSV Lint"),
			QStringLiteral("https://github.com/BdR76/CSVLint/")).isEmpty());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void csvQuery()
	{
		if (!loaded("CsvQuery"))
			QSKIP("CsvQuery not built");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		// the next message box: its text, answered with Ok
		auto nextMessage = [this](QString* text) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, text] {
				if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
				{
					timer->stop();
					*text = box->text();
					QTimer::singleShot(0, box, &QDialog::accept);
				}
			});
			timer->start(20);
		};
		auto click = [](QWidget* dlg, const char* name) { QTimer::singleShot(0, dlg->findChild<QPushButton*>(QString::fromLatin1(name)), &QPushButton::click); };

		_npp->command(IDM_FILE_CLOSEALL);
		const QString people = writeFile(QStringLiteral("people.txt"), "first name;age;city\nAnn;31;Oslo\nBob;25;Rome\nCyd;40;Oslo\n");
		open(people);

		// the window reads the current file: the ";" separator and the header are detected
		pluginAction(QStringLiteral("CsvQuery"), QStringLiteral("Toggle CSV Query window"))->trigger();
		QWidget* window = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QStringLiteral("CsvQueryWindow"))
				window = w;
		QVERIFY(window);
		QTRY_VERIFY(window->isVisible());
		auto* query = window->findChild<QLineEdit*>(QStringLiteral("txbQuery"));
		auto* grid = window->findChild<QTableWidget*>(QStringLiteral("dataGrid"));
		QCOMPARE(query->text(), QStringLiteral("SELECT * FROM THIS"));
		auto gridText = [grid] {
			QStringList lines;
			QStringList h;
			for (int c = 0; c < grid->columnCount(); ++c)
				h << grid->horizontalHeaderItem(c)->text();
			lines << h.join(QLatin1Char('|'));
			for (int r = 0; r < grid->rowCount(); ++r)
			{
				QStringList cells;
				for (int c = 0; c < grid->columnCount(); ++c)
					cells << grid->item(r, c)->text();
				lines << cells.join(QLatin1Char('|'));
			}
			return lines.join(QLatin1Char('\n'));
		};
		QCOMPARE(gridText(), QStringLiteral("firstname|age|city\nAnn|31|Oslo\nBob|25|Rome\nCyd|40|Oslo"));

		// a query, with Enter
		query->setText(QStringLiteral("SELECT city, count(*) AS n, sum(age) * 1.5 AS x FROM THIS GROUP BY city ORDER BY city"));
		QTest::keyClick(query, Qt::Key_Return);
		QCOMPARE(gridText(), QStringLiteral("city|n|x\nOslo|2|106.5\nRome|1|37.5"));
		query->setText(QStringLiteral("SELECT 3 * 2.0 AS six, NULL AS nada"));
		window->findChild<QPushButton*>(QStringLiteral("btnExec"))->click();
		QCOMPARE(gridText(), QStringLiteral("six|nada\n6.0|"));

		// an error is reported
		QString msg;
		nextMessage(&msg);
		query->setText(QStringLiteral("SELEC nothing"));
		window->findChild<QPushButton*>(QStringLiteral("btnExec"))->click();
		QTRY_VERIFY(!msg.isEmpty());
		QVERIFY2(msg.startsWith(QStringLiteral("Could not execute query:\nnear \"SELEC\": syntax error")), qPrintable(msg));

		// the queries run are kept in the query cache
		QFile cache(confDir + QStringLiteral("/CsvQuery/querycache.txt"));
		QVERIFY(cache.open(QIODevice::ReadOnly));
		const QByteArray cached = cache.readAll();
		QVERIFY(cached.contains("SELECT * FROM THIS\n"));
		QVERIFY(cached.contains("SELECT 3 * 2.0 AS six, NULL AS nada\n"));
		QVERIFY(!cached.contains("SELEC nothing"));

		// Create new CSV: the original header names, "," and quotes where needed
		query->setText(QStringLiteral("SELECT * FROM THIS WHERE city = 'Oslo'"));
		QTest::keyClick(query, Qt::Key_Return);
		auto* menu = window->findChild<QMenu*>(QStringLiteral("contextMenuStrip"));
		QVERIFY(menu);
		auto menuAction = [menu](const QString& text) -> QAction* {
			for (QAction* a : menu->actions())
				if (a->text() == text)
					return a;
			return nullptr;
		};
		onModal(QStringLiteral("CsvQueryGenerateSettings"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("txbSep"))->text(), QStringLiteral(","));
			QVERIFY(!dlg->findChild<QLineEdit*>(QStringLiteral("txbCommentChar"))->isVisible());
			click(dlg, "btnReparse");
		});
		menuAction(QStringLiteral("Create &new CSV..."))->trigger();
		QCOMPARE(text(), QStringLiteral("first name,age,city\nAnn,31,Oslo\nCyd,40,Oslo\n"));
		QVERIFY(currentPath() != people);

		// copy with headers
		grid->selectAll();
		menuAction(QStringLiteral("Copy with &headers"))->trigger();
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("firstname\tage\tcity\nAnn\t31\tOslo\nCyd\t40\tOslo"));
		grid->clearSelection();
		grid->item(1, 2)->setSelected(true);
		menuAction(QStringLiteral("&Copy"))->trigger();
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("Oslo"));
		menuAction(QStringLiteral("Show row numbers"))->trigger();
		QVERIFY(grid->verticalHeader()->isVisible());
		QCOMPARE(grid->model()->headerData(1, Qt::Vertical).toString(), QStringLiteral("2"));

		// a second file: its own table; THIS follows the current file
		const QString pipes = writeFile(QStringLiteral("pipes.txt"), "a|b\n1|x\n2|y\n");
		open(pipes);
		window->findChild<QPushButton*>(QStringLiteral("btnAnalyze"))->click();
		QCOMPARE(gridText(), QStringLiteral("a|b\n1|x\n2|y"));
		pluginAction(QStringLiteral("CsvQuery"), QStringLiteral("List parsed files"))->trigger();
		QCOMPARE(query->text(), QStringLiteral("SELECT * FROM sqlite_master"));
		const QString master = gridText();
		QVERIFY2(master.contains(QStringLiteral("table|T1|T1|")) && master.contains(QStringLiteral("table|T2|T2|")) && master.contains(QStringLiteral("view|this|this|")), qPrintable(master));
		open(people);
		query->setText(QStringLiteral("SELECT count(*) FROM THIS"));
		QTest::keyClick(query, Qt::Key_Return);
		QCOMPARE(gridText(), QStringLiteral("count(*)\n3"));

		// manual parse settings: no header
		onModal(QStringLiteral("CsvQueryParseSettings"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("txbSep"))->text(), QStringLiteral("|")); // detected
			dlg->findChild<QLineEdit*>(QStringLiteral("txbSep"))->setText(QStringLiteral("|"));
			dlg->findChild<QCheckBox*>(QStringLiteral("hasHeaderCheckbox"))->setCheckState(Qt::Unchecked);
			click(dlg, "btnReparse");
		});
		open(pipes);
		pluginAction(QStringLiteral("CsvQuery"), QStringLiteral("Manual parse settings"))->trigger();
		QCOMPARE(gridText(), QStringLiteral("Col1|Col2\na|b\n1|x\n2|y"));

		// no separator found: Read File asks
		open(writeFile(QStringLiteral("words.txt"), "alpha\nbeta gamma\n"));
		onModal(QStringLiteral("CsvQueryParseSettings"), [&](QWidget* dlg) {
			QVERIFY(dlg->findChild<QLabel*>(QStringLiteral("MainLabel"))->text().startsWith(QStringLiteral("CSV settings could not be determined automatically.")));
			dlg->findChild<QLineEdit*>(QStringLiteral("txbSep"))->setText(QStringLiteral("\\t"));
			dlg->findChild<QCheckBox*>(QStringLiteral("hasHeaderCheckbox"))->setCheckState(Qt::Unchecked);
			click(dlg, "btnReparse");
		});
		window->findChild<QPushButton*>(QStringLiteral("btnAnalyze"))->click();
		QCOMPARE(gridText(), QStringLiteral("Col1\nalpha\nbeta gamma"));

		// a W3C log: the names from #Fields, the # lines are comments
		open(writeFile(QStringLiteral("access.log"), "#Version: 1.0\n#Fields: date time cs-method\n2026-01-02 10:00:00 GET\n2026-01-02 10:00:05 POST\n"));
		window->findChild<QPushButton*>(QStringLiteral("btnAnalyze"))->click();
		QCOMPARE(gridText(), QStringLiteral("date|time|csmethod\n2026-01-02|10:00:00|GET\n2026-01-02|10:00:05|POST"));

		// Settings: DetectDbColumnTypes makes typed columns; the ini is written
		onModal(QStringLiteral("CsvQuerySettings"), [&](QWidget* dlg) {
			dlg->findChild<QCheckBox*>(QStringLiteral("DetectDbColumnTypes"))->setChecked(true);
			click(dlg, "Ok");
		});
		pluginAction(QStringLiteral("CsvQuery"), QStringLiteral("&Settings"))->trigger();
		QFile ini(confDir + QStringLiteral("/CsvQuery.ini"));
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QByteArray iniText = ini.readAll();
		QVERIFY2(iniText.startsWith("; CsvQuery settings file\n\n[General]\n; If true converts strings starting with zeroes (e.g. 0014) to numbers\nConvertInitialZerosToNumber=False\n"), iniText.constData());
		QVERIFY(iniText.contains("\n[SQL]\n; For SQLite a file path or ':memory:' for in-memory database. \n; For MSSQL name of database in local default instance (trusted connection)\nDatabase=:memory:\n"));
		QVERIFY(iniText.contains("\nDetectDbColumnTypes=True\n"));
		open(people);
		window->findChild<QPushButton*>(QStringLiteral("btnAnalyze"))->click();
		query->setText(QStringLiteral("SELECT sql FROM sqlite_master WHERE name = 'T1'"));
		QTest::keyClick(query, Qt::Key_Return);
		QCOMPARE(gridText(), QStringLiteral("sql\nCREATE TABLE [T1] ([firstname]  CHAR NOT NULL, [age]  INT NOT NULL, [city]  CHAR NOT NULL)"));
		onModal(QStringLiteral("CsvQuerySettings"), [&](QWidget* dlg) {
			dlg->findChild<QCheckBox*>(QStringLiteral("DetectDbColumnTypes"))->setChecked(false);
			click(dlg, "Ok");
		});
		pluginAction(QStringLiteral("CsvQuery"), QStringLiteral("&Settings"))->trigger();

		// the menu item is checked while the window shows
		QAction* toggle = pluginAction(QStringLiteral("CsvQuery"), QStringLiteral("Toggle CSV Query window"));
		QVERIFY(toggle->isChecked());
		toggle->trigger();
		QTRY_VERIFY(!window->isVisible());
		QVERIFY(!toggle->isChecked());

		QVERIFY(!checkAbout(pluginAction(QStringLiteral("CsvQuery"), QStringLiteral("&About")), QStringLiteral("CsvQuery"), QStringLiteral("CsvQuery"),
			QStringLiteral("https://github.com/jokedst/CsvQuery")).isEmpty());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void csvVisualEditor()
	{
		if (!loaded("CsvVisualEditor"))
			QSKIP("CSV Visual Editor not built");
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto click = [](QWidget* dlg, const char* name) { QTimer::singleShot(0, dlg->findChild<QPushButton*>(QString::fromLatin1(name)), &QPushButton::click); };

		_npp->command(IDM_FILE_CLOSEALL);
		const QByteArray original = "name;age;city\nAnn;31;Oslo\nBob;25;Rome\nCyd;40;Oslo\n";
		open(writeFile(QStringLiteral("people.txt"), original));

		// Open Visual Table: the docked table reads the active document; ";" and the header are detected
		pluginAction(QStringLiteral("CSV Visual Editor"), QStringLiteral("Open Visual Table"))->trigger();
		QWidget* form = nullptr;
		for (QWidget* w : QApplication::allWidgets())
			if (w->objectName() == QStringLiteral("CsvGridForm"))
				form = w;
		QVERIFY(form);
		QTRY_VERIFY(form->isVisible());
		auto* grid = form->findChild<QTableView*>(QStringLiteral("CsvGrid"));
		auto* status = form->findChild<QLabel*>(QStringLiteral("CsvStatus"));
		auto* model = grid->model();
		auto cell = [model](int r, int c) { return model->data(model->index(r, c)).toString(); };
		auto act = [form](const char* name) { return form->findChild<QAction*>(QString::fromLatin1(name)); };
		QCOMPARE(model->rowCount(), 3);
		QCOMPARE(model->columnCount(), 3);
		QCOMPARE(model->headerData(0, Qt::Horizontal).toString(), QStringLiteral("name"));
		QCOMPARE(model->headerData(1, Qt::Vertical).toString(), QStringLiteral("3"));
		QCOMPARE(status->text(), QStringLiteral("people.txt - 3 rows x 3 columns - no parser diagnostics"));

		// search filters the displayed rows
		auto* search = form->findChild<QLineEdit*>(QStringLiteral("CsvSearchBox"));
		search->setText(QStringLiteral("Oslo"));
		QTRY_COMPARE(model->rowCount(), 2);
		QCOMPARE(form->findChild<QLabel*>(QStringLiteral("CsvSearchCount"))->text(), QStringLiteral("1 / 2 cells"));
		QVERIFY(status->text().startsWith(QStringLiteral("people.txt - 2 matching of 3 displayed rows")));
		search->clear();
		QTRY_COMPARE(model->rowCount(), 3);

		// a header click sorts ascending, then descending, then back to source order
		QHeaderView* header = grid->horizontalHeader();
		emit header->sectionClicked(1);
		QCOMPARE(cell(0, 0), QStringLiteral("Bob"));
		emit header->sectionClicked(1);
		QCOMPARE(cell(0, 0), QStringLiteral("Cyd"));
		emit header->sectionClicked(1);
		QCOMPARE(cell(0, 0), QStringLiteral("Ann"));

		// Filter and Sort (plugin menu): city equals Oslo
		onModal(QStringLiteral("CsvDataViewDialog"), [&](QWidget* dlg) {
			dlg->findChild<QPushButton*>(QStringLiteral("CsvAddFilter"))->click();
			dlg->findChild<QComboBox*>(QStringLiteral("CsvFilterColumn"))->setCurrentIndex(2);
			dlg->findChild<QComboBox*>(QStringLiteral("CsvFilterOperator"))->setCurrentIndex(2);
			dlg->findChild<QLineEdit*>(QStringLiteral("CsvFilterValue"))->setText(QStringLiteral("oslo"));
			click(dlg, "CsvApplyView");
		});
		pluginAction(QStringLiteral("CSV Visual Editor"), QStringLiteral("Filter and Sort"))->trigger();
		QCOMPARE(model->rowCount(), 2);
		QVERIFY(status->text().endsWith(QStringLiteral(" - 1 column conditions (ALL), 0 sort levels")));

		// Column summary of the current view
		QString counts;
		onModal(QStringLiteral("CsvColumnSummaryDialog"), [&](QWidget* dlg) {
			dlg->findChild<QComboBox*>(QStringLiteral("CsvProfileColumn"))->setCurrentIndex(1);
			counts = dlg->findChild<QLabel*>(QStringLiteral("CsvColumnCounts"))->text() + QLatin1Char('\n') + dlg->findChild<QLabel*>(QStringLiteral("CsvColumnRange"))->text();
			click(dlg, "CsvCloseSummary");
		});
		pluginAction(QStringLiteral("CSV Visual Editor"), QStringLiteral("Column Summary"))->trigger();
		QVERIFY2(counts.contains(QStringLiteral("Rows: 2 ")) && counts.contains(QStringLiteral("Numeric: 2")) && counts.contains(QStringLiteral("Numeric minimum: 31     Maximum: 40")), qPrintable(counts));
		act("CsvResetViewButton")->trigger();
		QCOMPARE(model->rowCount(), 3);

		// Copy: a rectangle as tab-separated text
		grid->selectionModel()->select(QItemSelection(model->index(0, 0), model->index(1, 1)), QItemSelectionModel::ClearAndSelect);
		grid->selectionModel()->setCurrentIndex(model->index(0, 0), QItemSelectionModel::NoUpdate);
		act("CsvClipboardCopyButton")->trigger();
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("Ann\t31\nBob\t25"));

		// Source selects the field in the editor
		grid->selectionModel()->setCurrentIndex(model->index(1, 2), QItemSelectionModel::ClearAndSelect);
		act("CsvGoToSourceButton")->trigger();
		QCOMPARE(selection(), QStringLiteral("Rome"));

		// Cell details (read-only): the exact text
		QString exact;
		onModal(QStringLiteral("CsvCellDetailsDialog"), [&](QWidget* dlg) {
			exact = dlg->findChild<QPlainTextEdit*>(QStringLiteral("CsvCellValueEditor"))->toPlainText();
			click(dlg, "CsvCellCancel");
		});
		pluginAction(QStringLiteral("CSV Visual Editor"), QStringLiteral("Cell details"))->trigger();
		QCOMPARE(exact, QStringLiteral("Rome"));

		// Edit mode: change a cell, add a row, delete a row, then Apply as one undo action
		act("CsvEditButton")->trigger();
		QVERIFY(act("CsvEditButton")->isChecked());
		QVERIFY(model->setData(model->index(0, 1), QStringLiteral("32")));
		QCOMPARE(form->findChild<QLabel*>(QStringLiteral("CsvDirtyLabel"))->text(), QStringLiteral("1 cells / 1 rows (+0 / -0)"));
		QCOMPARE(model->headerData(0, Qt::Vertical).toString(), QStringLiteral("2 *"));
		grid->selectionModel()->setCurrentIndex(model->index(2, 0), QItemSelectionModel::ClearAndSelect);
		act("CsvAddRowButton")->trigger();
		QCOMPARE(model->rowCount(), 4);
		QCOMPARE(model->headerData(3, Qt::Vertical).toString(), QStringLiteral("new:1 *"));
		QVERIFY(grid->model()->setData(model->index(3, 0), QStringLiteral("Dee, Jr.")));
		grid->selectionModel()->select(model->index(1, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
		QVERIFY(act("CsvDeleteRowButton")->isEnabled());
		act("CsvDeleteRowButton")->trigger();
		QCOMPARE(model->rowCount(), 3);
		QVERIFY(status->text().startsWith(QStringLiteral("The source row is marked for deletion.")));
		// Refresh is refused while editing
		QString refused;
		answerMessageBox(QMessageBox::Ok, &refused);
		pluginAction(QStringLiteral("CSV Visual Editor"), QStringLiteral("Refresh Table"))->trigger();
		QVERIFY(refused.startsWith(QStringLiteral("Refresh is disabled while Edit mode is active.")));
		act("CsvApplyButton")->trigger();
		QCOMPARE(text(), QStringLiteral("name;age;city\nAnn;32;Oslo\nCyd;40;Oslo\nDee, Jr.;;\n"));
		QVERIFY(!act("CsvEditButton")->isChecked());
		QCOMPARE(model->rowCount(), 3);
		sci(SCI_UNDO);
		QCOMPARE(text(), QString::fromLatin1(original));

		// Revert All discards the pending edits
		act("CsvRefreshButton")->trigger();
		act("CsvEditButton")->trigger();
		QVERIFY(model->setData(model->index(2, 2), QStringLiteral("Bergen")));
		act("CsvRevertAllButton")->trigger();
		QCOMPARE(cell(2, 2), QStringLiteral("Oslo"));
		QCOMPARE(form->findChild<QLabel*>(QStringLiteral("CsvDirtyLabel"))->text(), QStringLiteral("0 changes"));
		act("CsvEditButton")->trigger();
		QVERIFY(!act("CsvEditButton")->isChecked());

		// no reliable delimiter: the Property / Value grid asks for a manual choice
		open(writeFile(QStringLiteral("words.txt"), "just words\n"));
		pluginAction(QStringLiteral("CSV Visual Editor"), QStringLiteral("Refresh Table"))->trigger();
		QCOMPARE(model->headerData(0, Qt::Horizontal).toString(), QStringLiteral("Property"));
		QVERIFY(status->text().contains(QStringLiteral("manual selection is required")));
		form->findChild<QComboBox*>(QStringLiteral("CsvDelimiterCombo"))->setCurrentIndex(1);
		QCOMPARE(model->headerData(0, Qt::Horizontal).toString(), QStringLiteral("just words"));
		QCOMPARE(model->rowCount(), 0);
		form->findChild<QComboBox*>(QStringLiteral("CsvHeaderCombo"))->setCurrentIndex(1);
		QCOMPARE(model->headerData(0, Qt::Horizontal).toString(), QStringLiteral("Column 1"));
		QCOMPARE(cell(0, 0), QStringLiteral("just words"));
		form->findChild<QComboBox*>(QStringLiteral("CsvDelimiterCombo"))->setCurrentIndex(0);
		form->findChild<QComboBox*>(QStringLiteral("CsvHeaderCombo"))->setCurrentIndex(0);

		// Open Visual Table toggles the window
		pluginAction(QStringLiteral("CSV Visual Editor"), QStringLiteral("Open Visual Table"))->trigger();
		QTRY_VERIFY(!form->isVisible());
		QVERIFY(!checkAbout(pluginAction(QStringLiteral("CSV Visual Editor"), QStringLiteral("About")), QStringLiteral("CsvVisualEditor"), QStringLiteral("CSV Visual Editor"),
			QStringLiteral("https://github.com/zzsolt/notepadplusplus-csv-visual-editor"))
				.isEmpty());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void poorMansTSqlFormatter()
	{
		if (!loaded("PoorMansTSqlFormatter"))
			QSKIP("Poor Man's T-Sql Formatter not built");
		const QString plugin = QStringLiteral("Poor Man's T-Sql Formatter");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		const QString settingsFile = confDir + QStringLiteral("/Poor Man's T-Sql Formatter.ini.xml");
		QFile::remove(settingsFile);
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto click = [](QWidget* dlg, const char* name) { QTimer::singleShot(0, dlg->findChild<QPushButton*>(QString::fromLatin1(name)), &QPushButton::click); };
		QAction* formatAction = pluginAction(plugin, QStringLiteral("Format T-SQL Code"));
		QAction* optionsAction = pluginAction(plugin, QStringLiteral("T-SQL Formating Options..."));
		QVERIFY(formatAction && optionsAction);

		_npp->command(IDM_FILE_CLOSEALL);
		const QString original = QStringLiteral("select a,b from t where x=1 and y=2");
		open(writeFile(QStringLiteral("query.sql"), original.toUtf8()));
		sci(SCI_SETEOLMODE, SC_EOL_LF);

		// no selection: the whole document, as one undo action
		formatAction->trigger();
		QCOMPARE(text(), QStringLiteral("SELECT a\n\t,b\nFROM t\nWHERE x = 1\n\tAND y = 2\n"));
		sci(SCI_UNDO);
		QCOMPARE(text(), original);

		// a selection: only the selection
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("-- keep\nupdate t set a=1"));
		sci(SCI_SETSEL, 8, sci(SCI_GETLENGTH));
		formatAction->trigger();
		QCOMPARE(text(), QStringLiteral("-- keep\nUPDATE t\nSET a = 1\n"));

		// parse errors: Cancel keeps the text, OK applies it with the warning
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("select (a from t"));
		QString question;
		answerMessageBox(QMessageBox::Cancel, &question);
		formatAction->trigger();
		QCOMPARE(question, QStringLiteral("Errors found during SQL parsing. Would you like to apply formatting anyway?"));
		QCOMPARE(text(), QStringLiteral("select (a from t"));
		answerMessageBox(QMessageBox::Ok);
		formatAction->trigger();
		QCOMPARE(text(), QStringLiteral("--WARNING! ERRORS ENCOUNTERED DURING SQL PARSING!\nSELECT (\n\t\ta FROM t\n\t\t)\n"));

		// the options: saved as upstream's OptionsSerialized, used at once
		onModal(QStringLiteral("PoorMansTSqlFormatterSettings"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("txt_IndentString"))->text(), QStringLiteral("\\t"));
			dlg->findChild<QCheckBox*>(QStringLiteral("chk_UppercaseKeywords"))->setChecked(false);
			dlg->findChild<QCheckBox*>(QStringLiteral("chk_ExpandCommaLists"))->setChecked(false);
			dlg->findChild<QLineEdit*>(QStringLiteral("txt_IndentString"))->setText(QStringLiteral("\\s\\s"));
			click(dlg, "btn_Save");
		});
		optionsAction->trigger();
		QFile saved(settingsFile);
		QVERIFY(saved.open(QIODevice::ReadOnly));
		const QString xml = QString::fromUtf8(saved.readAll());
		saved.close();
		QVERIFY2(xml.contains(QStringLiteral("<Setting name=\"OptionsSerialized\">IndentString=  ,ExpandCommaLists=False,UppercaseKeywords=False</Setting>")), qPrintable(xml));
		QVERIFY(xml.contains(QStringLiteral("<Setting name=\"IndentString\">\\t</Setting>")));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("select a,b from t where x=1 and y=2"));
		formatAction->trigger();
		QCOMPARE(text(), QStringLiteral("select a, b\nfrom t\nwhere x = 1\n  and y = 2\n"));

		// Reset shows the defaults; Cancel keeps the saved options; About is NotePadLX's box
		QString about;
		onModal(QStringLiteral("PoorMansTSqlFormatterSettings"), [&](QWidget* dlg) {
			QVERIFY(!dlg->findChild<QCheckBox*>(QStringLiteral("chk_UppercaseKeywords"))->isChecked());
			dlg->findChild<QPushButton*>(QStringLiteral("btn_Reset"))->click();
			QVERIFY(dlg->findChild<QCheckBox*>(QStringLiteral("chk_UppercaseKeywords"))->isChecked());
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("txt_IndentString"))->text(), QStringLiteral("\\t"));
			QAction aboutButton;
			connect(&aboutButton, &QAction::triggered, dlg, [dlg] { dlg->findChild<QPushButton*>(QStringLiteral("btn_About"))->click(); });
			about = checkAbout(&aboutButton, QStringLiteral("PoorMansTSqlFormatter"), plugin, QStringLiteral("https://github.com/TaoK/PoorMansTSqlFormatter"));
			click(dlg, "btn_Cancel");
		});
		optionsAction->trigger();
		QVERIFY(!about.isEmpty());
		formatAction->trigger();
		QCOMPARE(text(), QStringLiteral("select a, b\nfrom t\nwhere x = 1\n  and y = 2\n"));

		QFile::remove(settingsFile);
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void jsonTools()
	{
		if (!loaded("JsonTools"))
			QSKIP("JSON Tools not built");
		const QString plugin = QStringLiteral("JsonTools");
		const QString confDir = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		const QString settingsFile = confDir + QStringLiteral("/JsonTools/JsonTools.ini");
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto action = [&](const char* name) { return pluginAction(plugin, QString::fromUtf8(name)); };
		QAction* prettyPrint = action("&Pretty-print current JSON file");
		QAction* compress = action("&Compress current JSON file");
		QAction* pathToPos = action("Path to current p&osition");
		QAction* selectEvery = action("Select every val&id JSON in selection");
		QAction* treeAction = action("Open &JSON tree viewer");
		QAction* checkSyntax = action("Chec&k JSON syntax now");
		QAction* settingsAction = action("&Settings");
		QAction* errorsAction = action("See most recent syntax &errors in this file");
		QAction* yamlAction = action("JSON to YAML");
		QAction* jsonLinesAction = action("&Array to JSON Lines");
		QAction* dumpString = action("D&ump selected text as JSON string(s)");
		QAction* dumpRaw = action("Dump JSON string(s) as ra&w text");
		QAction* iniTree = action("Open tree for &INI file");
		QVERIFY(prettyPrint && compress && pathToPos && checkSyntax && selectEvery && treeAction && settingsAction && errorsAction && yamlAction && jsonLinesAction
			&& dumpString && dumpRaw && iniTree);
		QVERIFY(QFileInfo::exists(settingsFile)); // written at start-up, as upstream
		auto setDoc = [this](const char* t) { sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(t)); };

		_npp->command(IDM_FILE_CLOSEALL);
		const QString original = QStringLiteral("{\"b\":[1,2],\"a\":true}");
		open(writeFile(QStringLiteral("doc.json"), original.toUtf8()));
		sci(SCI_SETEOLMODE, SC_EOL_LF);

		// pretty-print (Google style, 4 spaces, keys in their order) as one undo action; compress
		prettyPrint->trigger();
		QCOMPARE(text(), QStringLiteral("{\n    \"b\": [\n        1,\n        2\n    ],\n    \"a\": true\n}"));
		sci(SCI_UNDO);
		QCOMPARE(text(), original);
		setDoc("{ \"b\" : [ 1 , 2 ] }");
		compress->trigger();
		QCOMPARE(text(), QStringLiteral("{\"b\":[1,2]}"));

		// path to the current position, RemesPath style
		setDoc("{\"a\":[1,{\"b c\":2}]}");
		checkSyntax->trigger(); // the path uses the JSON of the last parse, as upstream
		sci(SCI_GOTOPOS, 15);
		pathToPos->trigger();
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral(".a[1][`b c`]"));

		// syntax errors: the prompt, then the error panel
		setDoc("[1 2]");
		QString question;
		answerMessageBox(QMessageBox::Yes, &question);
		compress->trigger();
		QCOMPARE(question, QStringLiteral("There were 1 syntax errors in the document. Would you like to see them?\n(You can turn off these prompts in the settings (offer_to_show_lint setting))"));
		QCOMPARE(text(), QStringLiteral("[1,2]"));
		auto* errors = _npp->findChild<QWidget*>(QStringLiteral("JsonToolsErrorForm"));
		QVERIFY(errors);
		QTRY_VERIFY(errors->isVisible());
		auto* grid = errors->findChild<QTableWidget*>(QStringLiteral("ErrorGrid"));
		QCOMPARE(grid->rowCount(), 1);
		QCOMPARE(grid->item(0, 0)->text(), QStringLiteral("BAD"));
		QCOMPARE(grid->item(0, 1)->text(), QStringLiteral("No comma between array members"));
		QCOMPARE(grid->item(0, 2)->text(), QStringLiteral("3"));
		errorsAction->trigger(); // a toggle
		QTRY_VERIFY(!errors->isVisible());

		// select every valid JSON, then compress only those
		setDoc("foo [1, 2] bar {\"a\": 1} baz");
		selectEvery->trigger();
		QCOMPARE(sci(SCI_GETSELECTIONS), 2);
		QCOMPARE(sci(SCI_GETSELECTIONNSTART, 0), 4);
		QCOMPARE(sci(SCI_GETSELECTIONNEND, 0), 10);
		QCOMPARE(sci(SCI_GETSELECTIONNSTART, 1), 15);
		QCOMPARE(sci(SCI_GETSELECTIONNEND, 1), 23);
		compress->trigger();
		QCOMPARE(text(), QStringLiteral("foo [1,2] bar {\"a\":1} baz"));
		QCOMPARE(sci(SCI_GETSELECTIONS), 2);
		QCOMPARE(sci(SCI_GETSELECTIONNEND, 1), 21);

		// the tree viewer: lazy children, the path box, the caret moves to the node; the menu item toggles it
		_npp->command(IDM_FILE_CLOSEALL);
		open(writeFile(QStringLiteral("tree.json"), "{\"a\":[1,2],\"b\":{\"c\":null}}"));
		treeAction->trigger();
		auto* tv = _npp->findChild<QWidget*>(QStringLiteral("JsonToolsTreeViewer"));
		QVERIFY(tv);
		QTRY_VERIFY(tv->isVisible());
		QVERIFY(treeAction->isChecked());
		auto* tree = tv->findChild<QTreeWidget*>(QStringLiteral("Tree"));
		QTreeWidgetItem* root = tree->topLevelItem(0);
		QCOMPARE(root->text(0), QStringLiteral("JSON : {2}"));
		QCOMPARE(root->childCount(), 0);
		root->setExpanded(true);
		QCOMPARE(root->childCount(), 2);
		QCOMPARE(root->child(0)->text(0), QStringLiteral("a : [2]"));
		QCOMPARE(root->child(1)->text(0), QStringLiteral("b : {1}"));
		tree->setCurrentItem(root->child(1));
		QCOMPARE(tv->findChild<QLineEdit*>(QStringLiteral("CurrentPathBox"))->text(), QStringLiteral(".b"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 15);
		root->child(0)->setExpanded(true);
		QCOMPARE(root->child(0)->child(1)->text(0), QStringLiteral("1 : 2"));
		tree->setCurrentItem(root->child(0)->child(1));
		QCOMPARE(tv->findChild<QLineEdit*>(QStringLiteral("CurrentPathBox"))->text(), QStringLiteral(".a[1]"));
		QCOMPARE(sci(SCI_GETCURRENTPOS), 8);
		treeAction->trigger();
		QTRY_VERIFY(!tv->isVisible());
		QVERIFY(!treeAction->isChecked());

		// an INI file's tree
		open(writeFile(QStringLiteral("conf.ini"), "[sec]\nkey=value\n"));
		iniTree->trigger();
		QTRY_VERIFY(tv->isVisible());
		root = tree->topLevelItem(0);
		QCOMPARE(root->text(0), QStringLiteral("JSON : {1}"));
		root->setExpanded(true);
		QCOMPARE(root->child(0)->text(0), QStringLiteral("sec : {1}"));
		QCOMPARE(tv->findChild<QComboBox*>(QStringLiteral("DocumentTypeComboBox"))->currentIndex(), 2);
		iniTree->trigger();
		QTRY_VERIFY(!tv->isVisible());

		// JSON to YAML (after the warning), array to JSON Lines, dumping strings: each in a new file
		_npp->command(IDM_FILE_CLOSEALL);
		open(writeFile(QStringLiteral("conv.json"), "{\"a\":[1,2]}"));
		answerMessageBox(QMessageBox::Ok, &question);
		yamlAction->trigger();
		QCOMPARE(question, QStringLiteral("This feature has known bugs that may result in invalid YAML being emitted. Run the tests to see examples. Use it anyway?"));
		QCOMPARE(text(), QStringLiteral("a:\n    - 1\n    - 2\n"));
		setDoc("[{\"a\": 1}, [2]]");
		jsonLinesAction->trigger();
		QCOMPARE(text(), QStringLiteral("{\"a\":1}\n[2]"));
		setDoc("a\"b");
		dumpString->trigger();
		QCOMPARE(text(), QStringLiteral("\"a\\\"b\""));
		setDoc("\"x\\ny\"");
		dumpRaw->trigger();
		QCOMPARE(text(), QStringLiteral("x\ny"));
		setDoc("[1]");
		answerMessageBox(QMessageBox::Ok, &question);
		dumpRaw->trigger();
		QCOMPARE(question, QStringLiteral("Selected text is not a JSON string"));

		// the settings: written in upstream's format, used at once; Reset brings the defaults back
		onModal(QStringLiteral("JsonToolsSettings"), [&](QWidget* dlg) {
			QCOMPARE(dlg->windowTitle(), QStringLiteral("Settings - JsonTools plug-in"));
			dlg->findChild<QLineEdit*>(QStringLiteral("indent_pretty_print"))->setText(QStringLiteral("2"));
			dlg->findChild<QCheckBox*>(QStringLiteral("sort_keys"))->setChecked(true);
			dlg->findChild<QCheckBox*>(QStringLiteral("offer_to_show_lint"))->setChecked(false);
			dlg->findChild<QComboBox*>(QStringLiteral("key_style"))->setCurrentText(QStringLiteral("Python"));
			QTimer::singleShot(0, dlg->findChild<QPushButton*>(QStringLiteral("Ok")), &QPushButton::click);
		});
		settingsAction->trigger();
		QFile ini(settingsFile);
		QVERIFY(ini.open(QIODevice::ReadOnly));
		const QString iniText = QString::fromUtf8(ini.readAll());
		ini.close();
		QVERIFY(iniText.startsWith(QStringLiteral("; JsonTools settings file\n\n[JSON Parser]\n; Suppress logging of errors at or below this level.\n")));
		QVERIFY(iniText.contains(QStringLiteral("\nindent_pretty_print=2\n")));
		QVERIFY(iniText.contains(QStringLiteral("\nsort_keys=True\n")));
		QVERIFY(iniText.contains(QStringLiteral("\nkey_style=Python\n")));
		QVERIFY(iniText.contains(QStringLiteral("\nmax_file_size_MB_slow_actions=4\n")));
		QVERIFY(iniText.contains(QStringLiteral("\npath_separator=\"\\u0001\"\n")));
		QVERIFY(iniText.indexOf(QStringLiteral("\nauto_validate=")) < iniText.indexOf(QStringLiteral("\ninactivity_seconds_before_parse=")));
		setDoc("{\"b\":1,\"a\":[2]}");
		prettyPrint->trigger();
		QCOMPARE(text(), QStringLiteral("{\n  \"a\": [\n    2\n  ],\n  \"b\": 1\n}"));
		sci(SCI_GOTOPOS, 9);
		pathToPos->trigger();
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("['a']"));

		// a fatal error (no prompt now): the message, the caret at the error
		setDoc("[1, tru]");
		answerMessageBox(QMessageBox::Ok, &question);
		compress->trigger();
		QVERIFY2(question.startsWith(QStringLiteral("Could not parse the document because of error\n")), qPrintable(question));
		QCOMPARE(text(), QStringLiteral("[1, tru]"));

		QString about;
		onModal(QStringLiteral("JsonToolsSettings"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("indent_pretty_print"))->text(), QStringLiteral("2"));
			QTimer::singleShot(0, dlg->findChild<QPushButton*>(QStringLiteral("Reset")), &QPushButton::click);
		});
		settingsAction->trigger();
		QVERIFY(ini.open(QIODevice::ReadOnly));
		QVERIFY(QString::fromUtf8(ini.readAll()).contains(QStringLiteral("\nindent_pretty_print=4\n")));
		ini.close();
		about = checkAbout(action("A&bout"), QStringLiteral("JsonTools"), QStringLiteral("JSON Tools"), QStringLiteral("https://github.com/molsonkiko/JsonToolsNppPlugin"));
		QVERIFY(!about.isEmpty());
		_npp->command(IDM_FILE_CLOSEALL);
	}

	// JSON Tools: RemesPath queries, find/replace, CSV, sorting, schemas, random JSON, regex search and the file search
	void jsonToolsQueries()
	{
		if (!loaded("JsonTools"))
			QSKIP("JSON Tools not built");
		const QString plugin = QStringLiteral("JsonTools");
		auto action = [&](const char* name) { return pluginAction(plugin, QString::fromUtf8(name)); };
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		QAction* treeAction = action("Open &JSON tree viewer");
		QAction* grepper = action("&Get JSON from files and APIs");
		QAction* sortAction = action("Sort arra&ys");
		QAction* validate = action("&Validate JSON against JSON schema");
		QAction* patterns = action("Validate &files with JSON schema if name matches pattern");
		QAction* schema = action("Generate sc&hema from JSON");
		QAction* randomJson = action("Generate &random JSON from schema");
		QAction* runTests = action("Run &tests");
		QAction* regexSearch = action("Rege&x search to JSON");
		QAction* recent = action("Get recent RemesPath queries");
		QVERIFY(treeAction && grepper && sortAction && validate && patterns && schema && randomJson && runTests && regexSearch && recent);
		auto setDoc = [this](const char* t) { sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(t)); };
		QString message;

		_npp->command(IDM_FILE_CLOSEALL);
		open(writeFile(QStringLiteral("query.json"), "[{\"n\":3,\"s\":\"foo\"},{\"n\":1,\"s\":\"bar\"},{\"n\":2,\"s\":\"fob\"}]"));
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		const QString file = currentPath();
		treeAction->trigger();
		auto* tv = _npp->findChild<QWidget*>(QStringLiteral("JsonToolsTreeViewer"));
		QVERIFY(tv && tv->isVisible());
		auto* box = tv->findChild<QPlainTextEdit*>(QStringLiteral("QueryBox"));
		auto* tree = tv->findChild<QTreeWidget*>(QStringLiteral("Tree"));
		auto* submit = tv->findChild<QPushButton*>(QStringLiteral("SubmitQueryButton"));
		QVERIFY(box && tree && submit);
		auto query = [&](const char* text) {
			box->setPlainText(QString::fromUtf8(text));
			submit->click();
			return tree->topLevelItemCount() ? tree->topLevelItem(0)->text(0) : QString();
		};
		auto childTexts = [&] {
			tree->topLevelItem(0)->setExpanded(true);
			QStringList l;
			for (int i = 0; i < tree->topLevelItem(0)->childCount(); i++)
				l << tree->topLevelItem(0)->child(i)->text(0);
			return l;
		};
		// a query shows its result; a node goes to its place in the document; Ctrl+Enter submits too
		QCOMPARE(query("@[:].s"), QStringLiteral("JSON : [3]"));
		QCOMPARE(childTexts(), (QStringList{ QStringLiteral("0 : \"foo\""), QStringLiteral("1 : \"bar\""), QStringLiteral("2 : \"fob\"") }));
		tree->setCurrentItem(tree->topLevelItem(0)->child(1));
		QCOMPARE(int(sci(SCI_GETCURRENTPOS)), int(text().indexOf(QStringLiteral("\"bar\""))));
		box->setPlainText(QStringLiteral("sum(@[:].n)"));
		QTest::keyClick(box, Qt::Key_Return, Qt::ControlModifier);
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("6.0"));
		if (!qEnvironmentVariableIsEmpty("NPLX_SHOTS"))
		{
			query("@[:]{n: @.n, big: @.n > 1}");
			childTexts();
			QTest::qWait(50);
			_npp->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/jsontools-query.png"));
		}
		// errors
		answerMessageBox(QMessageBox::Ok, &message);
		query("@[:].s +");
		QVERIFY2(message.startsWith(QStringLiteral("Could not execute query @[:].s + because of compilation error:\n")), qPrintable(message));
		answerMessageBox(QMessageBox::Ok, &message);
		query("s_len(@)");
		QVERIFY2(message.startsWith(QStringLiteral("While executing query s_len(@), encountered runtime error:\n")), qPrintable(message));
		// a query that changes the document; the result of a multi-statement query is its last statement
		query("@[:].n = @ * 10");
		QCOMPARE(text().simplified(), QStringLiteral("[ { \"n\": 30, \"s\": \"foo\" }, { \"n\": 10, \"s\": \"bar\" }, { \"n\": 20, \"s\": \"fob\" } ]"));
		QCOMPARE(query("var x = @[0]; x.n = 5; x"), QStringLiteral("JSON : {2}"));
		QVERIFY(text().startsWith(QStringLiteral("[\n    {\n        \"n\": 5,")));

		// find/replace
		tree->setCurrentItem(nullptr);
		tv->findChild<QPushButton*>(QStringLiteral("FindReplaceButton"))->click();
		auto* find = _npp->findChild<QDialog*>(QStringLiteral("FindReplaceForm"));
		QVERIFY(find && find->isVisible());
		find->findChild<QLineEdit*>(QStringLiteral("FindTextBox"))->setText(QStringLiteral("^fo(.)"));
		find->findChild<QLineEdit*>(QStringLiteral("ReplaceTextBox"))->setText(QStringLiteral("$1-x"));
		find->findChild<QPushButton*>(QStringLiteral("FindButton"))->click();
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("JSON : [2]"));
		find->findChild<QPushButton*>(QStringLiteral("ReplaceButton"))->click();
		QVERIFY(text().contains(QStringLiteral("\"o-x\"")) && text().contains(QStringLiteral("\"b-x\"")) && text().contains(QStringLiteral("\"bar\"")));
		find->findChild<QCheckBox*>(QStringLiteral("ShowAdvancedOptionsCheckBox"))->setChecked(true);
		find->findChild<QCheckBox*>(QStringLiteral("MathBox"))->setChecked(true);
		find->findChild<QLineEdit*>(QStringLiteral("FindTextBox"))->setText(QStringLiteral("> 9"));
		find->findChild<QLineEdit*>(QStringLiteral("ReplaceTextBox"))->setText(QStringLiteral("+ 1"));
		find->findChild<QPushButton*>(QStringLiteral("ReplaceButton"))->click();
		QVERIFY(text().contains(QStringLiteral("\"n\": 11")) && text().contains(QStringLiteral("\"n\": 21")) && text().contains(QStringLiteral("\"n\": 5")));
		find->close();

		// the sort form starts at the caret's path
		sci(SCI_GOTOPOS, 0);
		sortAction->trigger();
		auto* sort = _npp->findChild<QDialog*>(QStringLiteral("SortForm"));
		QVERIFY(sort);
		sort->findChild<QLineEdit*>(QStringLiteral("PathTextBox"))->clear();
		sort->findChild<QComboBox*>(QStringLiteral("SortMethodBox"))->setCurrentIndex(2);
		sort->findChild<QLineEdit*>(QStringLiteral("QueryKeyIndexTextBox"))->setText(QStringLiteral("n"));
		sort->findChild<QCheckBox*>(QStringLiteral("ReverseOrderCheckBox"))->setChecked(true);
		sort->findChild<QPushButton*>(QStringLiteral("SortButton"))->click();
		QVERIFY(text().indexOf(QStringLiteral("21")) < text().indexOf(QStringLiteral("11")) && text().indexOf(QStringLiteral("11")) < text().indexOf(QStringLiteral("5,")));
		sort->close();

		// the result of a query as CSV
		query("@[:]{n: @.n, s: @.s}");
		onModal(QStringLiteral("JsonToCsvForm"), [&](QWidget* dlg) {
			dlg->findChild<QComboBox*>(QStringLiteral("DelimBox"))->setCurrentIndex(1);
			dlg->findChild<QComboBox*>(QStringLiteral("eolComboBox"))->setCurrentIndex(2);
			QTimer::singleShot(0, dlg->findChild<QPushButton*>(QStringLiteral("GenerateCSVButton")), &QPushButton::click);
		});
		tv->findChild<QPushButton*>(QStringLiteral("QueryToCsvButton"))->click();
		QCOMPARE(text(), QStringLiteral("n\ts\n21\tb-x\n11\tbar\n5\to-x\n"));

		// regex search: the CSV as a table with its header as the keys
		regexSearch->trigger();
		auto* rx = _npp->findChild<QDialog*>(QStringLiteral("RegexSearchForm"));
		QVERIFY(rx);
		QCOMPARE(tv->findChild<QComboBox*>(QStringLiteral("DocumentTypeComboBox"))->currentIndex(), 3);
		rx->findChild<QLineEdit*>(QStringLiteral("RegexTextBox"))->setText(QStringLiteral("(INT)\\t([a-z]+)-?"));
		rx->findChild<QLineEdit*>(QStringLiteral("ColumnsToParseAsNumberTextBox"))->setText(QStringLiteral("[1]"));
		rx->findChild<QPushButton*>(QStringLiteral("SearchButton"))->click();
		QCOMPARE(box->toPlainText(), QStringLiteral("s_fa(@, `(?i)(INT)\\\\t([a-z]+)-?`, false, 1)"));
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("JSON : [3]"));
		rx->findChild<QCheckBox*>(QStringLiteral("ParseAsCsvCheckBox"))->setChecked(true);
		rx->findChild<QLineEdit*>(QStringLiteral("DelimiterTextBox"))->setText(QStringLiteral("\\t"));
		rx->findChild<QLineEdit*>(QStringLiteral("NColumnsTextBox"))->setText(QStringLiteral("2"));
		rx->findChild<QComboBox*>(QStringLiteral("NewlineComboBox"))->setCurrentIndex(1);
		rx->findChild<QComboBox*>(QStringLiteral("HeaderHandlingComboBox"))->setCurrentIndex(2);
		rx->findChild<QPushButton*>(QStringLiteral("SearchButton"))->click();
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("JSON : [3]"));
		QCOMPARE(childTexts().value(0), QStringLiteral("0 : {2}"));
		rx->close();

		// going back to the first file brings its tree and its query back
		open(file);
		QVERIFY(tv->isVisible());
		QCOMPARE(box->toPlainText(), QStringLiteral("@[:]{n: @.n, s: @.s}"));

		// a schema made from the document validates it, and not another one
		schema->trigger();
		QVERIFY(text().contains(QStringLiteral("\"$schema\": \"https://json-schema.org/draft/2020-12/schema\"")));
		const QString schemaFile = writeFile(QStringLiteral("the.schema.json"), text().toUtf8());
		// random JSON of that schema
		randomJson->trigger();
		QVERIFY(text().startsWith(QLatin1Char('[')));
		open(file);
		auto choose = [&] {
			onModal(QStringLiteral("JsonToolsSchemaFile"), [&, schemaFile](QWidget* dlg) {
				dlg->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(schemaFile);
				answerMessageBox(QMessageBox::Ok, &message);
				QMetaObject::invokeMethod(dlg, "accept", Qt::QueuedConnection);
			});
		};
		choose();
		validate->trigger();
		QCOMPARE(message, QStringLiteral("The JSON in file %1 validates against the schema at path %2.").arg(file, schemaFile));
		setDoc("[{\"n\": \"x\", \"s\": \"y\"}]");
		choose();
		validate->trigger();
		QVERIFY2(message.startsWith(QStringLiteral("The JSON in file %1 DOES NOT validate against the schema at path %2. Problem 1 of 1:\n").arg(file, schemaFile)), qPrintable(message));
		sci(SCI_UNDO);
		sci(SCI_SETSAVEPOINT);

		// validation by the file's name: the patterns are read when their file is saved
		patterns->trigger();
		const QString patternsFile = currentPath();
		QVERIFY(patternsFile.endsWith(QStringLiteral("/JsonTools/schemasToFnamePatterns.json")));
		setDoc(QStringLiteral("{\"%1\": [\"bad_[a-z]+\\\\.json$\"]}").arg(schemaFile).toUtf8().constData());
		_npp->command(IDM_FILE_SAVE);
		QTest::qWait(20);
		message.clear();
		answerMessageBox(QMessageBox::Ok, &message);
		open(writeFile(QStringLiteral("bad_one.json"), "{\"no\": 1}"));
		QTRY_VERIFY(message.contains(QStringLiteral("DOES NOT validate against the schema at path %1").arg(schemaFile)));
		open(patternsFile);
		setDoc("{}");
		_npp->command(IDM_FILE_SAVE);
		QTest::qWait(20);

		// JSON from files, the errors, and removing one
		QDir().mkpath(_tmp.filePath(QStringLiteral("grep/sub")));
		writeFile(QStringLiteral("grep/one.json"), "[1]");
		writeFile(QStringLiteral("grep/sub/two.json"), "{\"a\": 2}");
		writeFile(QStringLiteral("grep/sub/bad.json"), "[1,");
		writeFile(QStringLiteral("grep/other.txt"), "[1]");
		grepper->trigger();
		auto* gf = _npp->findChild<QDialog*>(QStringLiteral("GrepperForm"));
		QVERIFY(gf);
		gf->findChild<QCheckBox*>(QStringLiteral("RecursiveSearchCheckBox"))->setChecked(true);
		gf->findChild<QComboBox*>(QStringLiteral("DirectoriesVisitedBox"))->setEditText(_tmp.filePath(QStringLiteral("grep")));
		gf->findChild<QPushButton*>(QStringLiteral("SearchDirectoriesButton"))->click();
		auto* found = gf->findChild<QListWidget*>(QStringLiteral("FilesFoundBox"));
		QTRY_COMPARE(found->count(), 2);
		if (!qEnvironmentVariableIsEmpty("NPLX_SHOTS"))
			gf->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/jsontools-grepper.png"));
		gf->findChild<QPushButton*>(QStringLiteral("ViewErrorsButton"))->click();
		QVERIFY(text().contains(QStringLiteral("/grep/sub/bad.json\"")) && text().contains(QStringLiteral("Unterminated array")));
		gf->findChild<QPushButton*>(QStringLiteral("ViewResultsButton"))->click();
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("JSON : {2}"));
		QVERIFY(text().contains(QStringLiteral("/grep/one.json\"")) && text().contains(QStringLiteral("/grep/sub/two.json\"")));
		found->item(0)->setSelected(true);
		gf->findChild<QPushButton*>(QStringLiteral("RemoveSelectedFilesButton"))->click();
		QCOMPARE(found->count(), 1);
		QVERIFY(!text().contains(QStringLiteral("/grep/one.json\"")) && text().contains(QStringLiteral("/grep/sub/two.json\"")));
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("JSON : {1}"));
		// only http and https addresses are requested
		gf->findChild<QPlainTextEdit*>(QStringLiteral("UrlsBox"))->setPlainText(QStringLiteral("file:///etc/hostname"));
		gf->findChild<QPushButton*>(QStringLiteral("SendRequestsButton"))->click();
		QTest::qWait(150);
		gf->findChild<QPushButton*>(QStringLiteral("ViewErrorsButton"))->click();
		QVERIFY(text().contains(QStringLiteral("\"file:///etc/hostname\": \"An invalid request URI")));
		QPointer<QDialog> grepperForm = gf;
		gf->close();
		QTRY_VERIFY(!grepperForm);
		QCOMPARE(readConfig(QStringLiteral("JsonTools/JsonTools directories visited.txt")).trimmed(), _tmp.filePath(QStringLiteral("grep")));

		// two selections, each with its own JSON
		newDocument("[1,2] [3,4,5]");
		sci(SCI_SETSELECTION, 5, 0);
		sci(SCI_ADDSELECTION, 13, 6);
		treeAction->trigger();
		query("len(@)");
		QCOMPARE(childTexts(), (QStringList{ QStringLiteral("0,5 : 2"), QStringLiteral("6,13 : 3") }));
		query("@ = @ * 2");
		QCOMPARE(text().simplified(), QStringLiteral("[ 2, 4 ] [ 6, 8, 10 ]"));

		// the last queries, and upstream's tests
		recent->trigger();
		QVERIFY2(text().contains(QStringLiteral("[\n    \"@ = @ * 2\",\n    \"len(@)\",")), qPrintable(text().left(300)));
		runTests->trigger();
		QVERIFY2(text().endsWith(QStringLiteral("No tests failed\n")), qPrintable(text().right(300)));
		QVERIFY(text().contains(QStringLiteral("Performed 1569 tests")));
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void hexEditor()
	{
		if (!loaded("HexEditor"))
			QSKIP("HEX-Editor not built");
		const QString plugin = QStringLiteral("HEX-Editor");
		const QString ini = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir()) + QStringLiteral("/HexEditor.ini");
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto action = [&](const char* name) { return pluginAction(plugin, QString::fromUtf8(name)); };
		QAction* viewHex = action("View in &HEX");
		QAction* compare = action("&Compare HEX");
		QAction* clearCompare = action("Clear Compare &Result");
		QAction* insertColumns = action("&Insert Columns...");
		QAction* patternReplace = action("&Pattern Replace...");
		QAction* options = action("&Options...");
		QAction* help = action("&Help...");
		QVERIFY(viewHex && compare && clearCompare && insertColumns && patternReplace && options && help);
		QCOMPARE(viewHex->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+Shift+H")));

		_npp->command(IDM_FILE_CLOSEALL);
		open(writeFile(QStringLiteral("data.bin"), QByteArray("ABCDEFGH\x01\x02", 10)));
		QVERIFY(!insertColumns->isEnabled());
		viewHex->trigger();
		auto* hex = _npp->findChild<QAbstractScrollArea*>(QStringLiteral("HexEditorView"));
		QVERIFY(hex);
		QTRY_VERIFY(hex->isVisible());
		QVERIFY(viewHex->isChecked());
		QVERIFY(insertColumns->isEnabled() && patternReplace->isEnabled());
		QCOMPARE(hex->geometry(), static_cast<QWidget*>(hex->parent())->rect());
		auto bytes = [this] {
			QByteArray b(int(sci(SCI_GETLENGTH)) + 1, 0);
			Sci_TextRangeFull tr{ { 0, static_cast<Sci_Position>(sci(SCI_GETLENGTH)) }, b.data() };
			sci(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
			b.chop(1);
			return b;
		};
		auto key = [hex](Qt::Key k, Qt::KeyboardModifiers m = Qt::NoModifier) { QTest::keyClick(hex, k, m); };
		auto type = [hex](const char* t) { QTest::keyClicks(hex, QString::fromLatin1(t)); };

		// hex digits overwrite the byte at the cursor; the dump field (Tab) takes characters
		type("61");
		QCOMPARE(bytes(), QByteArray("aBCDEFGH\x01\x02", 10));
		key(Qt::Key_Tab);
		type("x");
		QCOMPARE(bytes(), QByteArray("axCDEFGH\x01\x02", 10));
		sci(SCI_UNDO);
		QCOMPARE(bytes(), QByteArray("aBCDEFGH\x01\x02", 10));

		// a selection: copied as text in the dump field, as hex in the hex field; Delete; Paste puts it back
		key(Qt::Key_Home, Qt::ControlModifier);
		key(Qt::Key_Right, Qt::ShiftModifier);
		key(Qt::Key_Right, Qt::ShiftModifier);
		key(Qt::Key_Right, Qt::ShiftModifier);
		key(Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("aBC"));
		key(Qt::Key_Tab);
		key(Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("61 42 43"));
		key(Qt::Key_Delete);
		QCOMPARE(bytes(), QByteArray("DEFGH\x01\x02", 7));
		key(Qt::Key_V, Qt::ControlModifier);
		QCOMPARE(bytes(), QByteArray("aBCDEFGH\x01\x02", 10));
		// typing at the end appends
		key(Qt::Key_End, Qt::ControlModifier);
		type("ff");
		QCOMPARE(bytes(), QByteArray("aBCDEFGH\x01\x02\xff", 11));
		sci(SCI_UNDO); // one undo action for each digit, as upstream
		sci(SCI_UNDO);
		QCOMPARE(bytes(), QByteArray("aBCDEFGH\x01\x02", 10));

		// Go To: an address
		QTest::keyClick(hex, Qt::Key_G, Qt::ControlModifier);
		auto* go = _npp->findChild<QDialog*>(QStringLiteral("HexEditorGoto"));
		QVERIFY(go);
		QTRY_VERIFY(go->isVisible());
		auto* toLine = go->findChild<QCheckBox*>(QStringLiteral("ToLine"));
		if (toLine->isChecked())
			toLine->click();
		go->findChild<QLineEdit*>(QStringLiteral("GotoEdit"))->setText(QStringLiteral("5"));
		go->findChild<QPushButton*>(QStringLiteral("Go"))->click();
		QVERIFY(!go->isVisible());
		key(Qt::Key_Tab);
		type("Q");
		QCOMPARE(bytes(), QByteArray("aBCDEQGH\x01\x02", 10));
		sci(SCI_UNDO);

		// Find / Count / Replace All
		QTest::keyClick(hex, Qt::Key_F, Qt::ControlModifier);
		auto* find = _npp->findChild<QDialog*>(QStringLiteral("HexEditorFindReplace"));
		QVERIFY(find);
		QTRY_VERIFY(find->isVisible());
		QCOMPARE(find->windowTitle(), QStringLiteral("Find"));
		auto* findCombo = find->findChild<QComboBox*>(QStringLiteral("FindCombo"));
		findCombo->setEditText(QStringLiteral("47 48"));
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		find->findChild<QPushButton*>(QStringLiteral("Count"))->click();
		QCOMPARE(message, QStringLiteral("1 tokens are found."));
		find->findChild<QPushButton*>(QStringLiteral("FindNext"))->click();
		key(Qt::Key_C, Qt::ControlModifier); // the dump field (since Go To)
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("GH"));
		key(Qt::Key_Tab);
		key(Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("47 48"));
		find->findChild<QTabBar*>(QStringLiteral("Switch"))->setCurrentIndex(1);
		QCOMPARE(find->windowTitle(), QStringLiteral("Replace"));
		find->findChild<QComboBox*>(QStringLiteral("DataType"))->setCurrentIndex(1); // ANSI String
		QCOMPARE(findCombo->currentText(), QStringLiteral("GH"));
		findCombo->setEditText(QStringLiteral("B"));
		find->findChild<QComboBox*>(QStringLiteral("ReplaceCombo"))->setEditText(QStringLiteral("ZZ"));
		answerMessageBox(QMessageBox::Ok, &message);
		find->findChild<QPushButton*>(QStringLiteral("ReplaceAll"))->click();
		QCOMPARE(message, QStringLiteral("1 tokens are replaced.\n"));
		QCOMPARE(bytes(), QByteArray("aZZCDEFGH\x01\x02", 11));
		answerMessageBox(QMessageBox::Ok, &message);
		findCombo->setEditText(QStringLiteral("nothere"));
		find->findChild<QPushButton*>(QStringLiteral("FindNext"))->click();
		QCOMPARE(message, QStringLiteral("Can't find"));
		find->findChild<QPushButton*>(QStringLiteral("Close"))->click();
		QVERIFY(!find->isVisible());

		// Pattern Replace on a selection, Insert Columns on every row
		key(Qt::Key_Home, Qt::ControlModifier);
		key(Qt::Key_Right, Qt::ShiftModifier);
		key(Qt::Key_Right, Qt::ShiftModifier);
		patternReplace->trigger();
		auto* pattern = _npp->findChild<QDialog*>(QStringLiteral("HexEditorPattern"));
		QVERIFY(pattern);
		QTRY_VERIFY(pattern->isVisible());
		QCOMPARE(pattern->windowTitle(), QStringLiteral("Pattern Replace"));
		pattern->findChild<QComboBox*>(QStringLiteral("PatternCombo"))->setEditText(QStringLiteral("2a"));
		pattern->findChild<QPushButton*>(QStringLiteral("Ok"))->click();
		QCOMPARE(bytes(), QByteArray("**ZCDEFGH\x01\x02", 11));
		insertColumns->trigger();
		QCOMPARE(pattern->windowTitle(), QStringLiteral("Insert Columns"));
		pattern->findChild<QComboBox*>(QStringLiteral("PatternCombo"))->setEditText(QStringLiteral("2e"));
		pattern->findChild<QLineEdit*>(QStringLiteral("Column"))->setText(QStringLiteral("0"));
		pattern->findChild<QLineEdit*>(QStringLiteral("Count"))->setText(QStringLiteral("1"));
		pattern->findChild<QPushButton*>(QStringLiteral("Ok"))->click();
		QCOMPARE(bytes(), QByteArray(".**ZCDEFGH\x01\x02", 12));
		// too many columns
		insertColumns->trigger();
		pattern->findChild<QLineEdit*>(QStringLiteral("Count"))->setText(QStringLiteral("200"));
		answerMessageBox(QMessageBox::Ok, &message);
		pattern->findChild<QPushButton*>(QStringLiteral("Ok"))->click();
		QCOMPARE(message, QStringLiteral("Maximum of 128 bytes can be shown in a row."));
		pattern->findChild<QPushButton*>(QStringLiteral("Cancel"))->click();

		// leaving the hex view: the text is shown again, the selection is kept
		key(Qt::Key_Home, Qt::ControlModifier);
		key(Qt::Key_Right, Qt::ShiftModifier);
		viewHex->trigger();
		QTRY_VERIFY(!hex->isVisible());
		QVERIFY(!viewHex->isChecked());
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 0);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 1);
		QCOMPARE(bytes(), QByteArray(".**ZCDEFGH\x01\x02", 12));

		// UTF-8 with BOM: the hex view shows the BOM bytes; the text is encoded back on leaving
		open(writeFile(QStringLiteral("bom.txt"), QByteArray("\xEF\xBB\xBFhi")));
		QCOMPARE(text(), QStringLiteral("hi"));
		viewHex->trigger();
		QTRY_VERIFY(hex->isVisible());
		QCOMPARE(bytes(), QByteArray("\xEF\xBB\xBFhi"));
		viewHex->trigger();
		QTRY_VERIFY(!hex->isVisible());
		QCOMPARE(text(), QStringLiteral("hi"));
		QCOMPARE(view()->getCurrentBuffer()->getUnicodeMode(), uniUTF8);

		// Compare: two files, one in each view
		_npp->command(IDM_FILE_CLOSEALL);
		open(writeFile(QStringLiteral("one.bin"), QByteArray("0123456789")));
		viewHex->trigger();
		open(writeFile(QStringLiteral("two.bin"), QByteArray("0123456789")));
		_npp->command(IDM_VIEW_GOTO_ANOTHER_VIEW);
		QCoreApplication::processEvents();
		viewHex->trigger();
		auto* hex2 = _npp->findChild<QAbstractScrollArea*>(QStringLiteral("HexEditorView2"));
		QVERIFY(hex2);
		QTRY_VERIFY(hex->isVisible() && hex2->isVisible());
		QVERIFY(compare->isEnabled());
		answerMessageBox(QMessageBox::Ok, &message);
		compare->trigger();
		QCOMPARE(message, QStringLiteral("Files Match."));
		QVERIFY(!clearCompare->isEnabled());
		QTest::keyClicks(hex2, QStringLiteral("ff"));
		compare->trigger();
		QVERIFY(clearCompare->isEnabled());
		clearCompare->trigger();
		QVERIFY(!clearCompare->isEnabled());
		_npp->command(IDM_FILE_CLOSEALL);
		QCoreApplication::processEvents();

		// Options: HexEditor.ini, section HEX-Editor, upstream's keys
		onModal(QStringLiteral("HexEditorOptions"), [&](QWidget* dlg) {
			QCOMPARE(dlg->findChild<QLineEdit*>(QStringLiteral("Columns"))->text(), QStringLiteral("16"));
			dlg->findChild<QLineEdit*>(QStringLiteral("Columns"))->setText(QStringLiteral("8"));
			dlg->findChild<QRadioButton*>(QStringLiteral("Bits16"))->setChecked(true);
			dlg->findChild<QCheckBox*>(QStringLiteral("Capital"))->setChecked(true);
			QTimer::singleShot(0, dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok), &QPushButton::click);
		});
		options->trigger();
		QFile f(ini);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QString content = QString::fromUtf8(f.readAll());
		f.close();
		QVERIFY2(content.contains(QStringLiteral("[HEX-Editor]")), qPrintable(content));
		QVERIFY(content.contains(QStringLiteral("Columns=8")));
		QVERIFY(content.contains(QStringLiteral("Bits=2")));
		QVERIFY(content.contains(QStringLiteral("Capitel=1")));
		QVERIFY(content.contains(QStringLiteral("RGB Selection Background=16746632")));
		// a new hex view uses them: 16-bit items in capital letters
		open(writeFile(QStringLiteral("layout.bin"), QByteArray("\xab\xcd")));
		QCOMPARE(view()->getCurrentBuffer()->getEncoding(), 1252); // not UTF-8: a character set, the text in UTF-8
		viewHex->trigger();
		QAbstractScrollArea* active = _npp->getActiveEditView() == hex->parent() ? hex : hex2; // the view it opened in
		QTRY_VERIFY(active->isVisible());
		QTest::keyClick(active, Qt::Key_Right, Qt::ShiftModifier);
		QTest::keyClick(active, Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("AB CD")); // the bytes of the file
		viewHex->trigger();
		QTRY_VERIFY(!active->isVisible());
		QCOMPARE(view()->getCurrentBuffer()->getEncoding(), 1252); // its character set again
		QCOMPARE(text(), QString::fromUtf8("\u00ab\u00cd"));
		// every byte value survives: shown, edited and saved in the hex view, and after leaving it
		{
			QByteArray all;
			for (int n = 0; n < 1024; ++n)
				all.append(char(n * 7 + n / 256));
			const QString path = writeFile(QStringLiteral("all.bin"), all);
			auto onDisk = [&path] { QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); };
			open(path);
			viewHex->trigger();
			active = _npp->getActiveEditView() == hex->parent() ? hex : hex2;
			QTRY_VERIFY(active->isVisible());
			QCOMPARE(bytes().toHex(), all.toHex());
			viewHex->trigger(); // looking at it changes nothing
			QTRY_VERIFY(!active->isVisible());
			QVERIFY(!view()->getCurrentBuffer()->isDirty());
			viewHex->trigger();
			QTRY_VERIFY(active->isVisible());
			QCOMPARE(bytes().toHex(), all.toHex());
			QTest::keyClick(active, Qt::Key_Home, Qt::ControlModifier);
			QTest::keyClicks(active, QStringLiteral("81"));
			all[0] = char(0x81);
			_npp->command(IDM_FILE_SAVE);
			QCOMPARE(onDisk().toHex(), all.toHex());
			viewHex->trigger();
			QTRY_VERIFY(!active->isVisible());
			sci(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("!"));
			_npp->command(IDM_FILE_SAVE);
			QCOMPARE(onDisk().toHex(), (all + '!').toHex());
		}
		onModal(QStringLiteral("HexEditorOptions"), [&](QWidget* dlg) {
			dlg->findChild<QLineEdit*>(QStringLiteral("Columns"))->setText(QStringLiteral("16"));
			dlg->findChild<QRadioButton*>(QStringLiteral("Bits8"))->setChecked(true);
			dlg->findChild<QCheckBox*>(QStringLiteral("Capital"))->setChecked(false);
			QTimer::singleShot(0, dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok), &QPushButton::click);
		});
		options->trigger();

		const QString about = checkAbout(help, QStringLiteral("HexEditor"), plugin, QStringLiteral("https://github.com/chcg/NPP_HexEditor"));
		QVERIFY(!about.isEmpty());
		QVERIFY(about.contains(QStringLiteral("Swaps between Hex and ANSI view.")));
		_npp->command(IDM_FILE_CLOSEALL);
	}

	void analysePlugin()
	{
		if (!loaded("AnalysePlugin"))
			QSKIP("AnalysePlugin not built");
		const QString plugin = QStringLiteral("AnalysePlugin");
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> step) {
			auto* timer = new QTimer(this);
			timer->setObjectName(QStringLiteral("answerMessageBox"));
			connect(timer, &QTimer::timeout, this, [timer, name, step] {
				QWidget* modal = QApplication::activeModalWidget();
				if (!modal || modal->objectName() != name)
					return;
				timer->stop();
				step(modal);
			});
			timer->start(20);
		};
		auto action = [&](const char* name) { return pluginAction(plugin, QString::fromUtf8(name)); };
		QAction* show = action("Show Analyse Dialog");
		QAction* addSelection = action("Add selection as patterns");
		QAction* searchNow = action("Search now");
		QAction* options = action("Options...");
		QAction* help = action("Help...");
		QVERIFY(show && addSelection && searchNow && options && help);

		_npp->command(IDM_FILE_CLOSEALL);
		const QString log = writeFile(QStringLiteral("analyse.log"),
			"start\nerror one\ninfo Error\nwarning: a\tb\nerrors two error\nlast h\xC3\xA9llo\n");
		open(log);
		sci(SCI_SETSEL, 6, 11); // "error"
		addSelection->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("AnalysePlugin"));
		QVERIFY(panel);
		QTRY_VERIFY(panel->isVisible());
		QVERIFY(show->isChecked());
		auto* table = panel->findChild<QTableWidget*>(QStringLiteral("Patterns"));
		auto* searchText = panel->findChild<QComboBox*>(QStringLiteral("SearchText"));
		auto* type = panel->findChild<QComboBox*>(QStringLiteral("SearchType"));
		QVERIFY(table && searchText && type);
		auto click = [panel](const char* name) { panel->findChild<QPushButton*>(QLatin1String(name))->click(); };
		auto cell = [table](int row, int column) { return table->item(row, column)->text(); };
		QCOMPARE(table->rowCount(), 1);
		QCOMPARE(cell(0, 3), QStringLiteral("error"));
		QVERIFY(table->isColumnHidden(0));

		// the matching lines, with their line numbers; the hits; bookmarks
		click("Search");
		auto* result = _npp->findChild<QWidget*>(QStringLiteral("AnalyseResultView"));
		QVERIFY(result);
		QTRY_VERIFY(result->isVisible());
		auto R = [result](UINT msg, WPARAM w = 0, LPARAM l = 0) { return static_cast<ScintillaEditBase*>(result)->send(msg, w, l); };
		auto resultText = [&R] {
			QByteArray b(int(R(SCI_GETLENGTH)) + 1, 0);
			R(SCI_GETTEXT, static_cast<WPARAM>(b.size()), reinterpret_cast<LPARAM>(b.data()));
			b.chop(1);
			return b;
		};
		QCOMPARE(resultText(), QByteArray("2: error one\n3: info Error\n5: errors two error\n"));
		QVERIFY(!table->isColumnHidden(0));
		QCOMPARE(cell(0, 0), QStringLiteral("4"));
		auto isMarked = [this](int line) { return (sci(SCI_MARKERGET, static_cast<WPARAM>(line)) & (1 << MARK_BOOKMARK)) != 0; };
		QVERIFY(isMarked(1) && isMarked(2) && isMarked(4) && !isMarked(0) && !isMarked(3));

		// case and whole word, in red, only the text: Update, then Search looks for the changed pattern
		panel->findChild<QCheckBox*>(QStringLiteral("MatchCase"))->setChecked(true);
		panel->findChild<QCheckBox*>(QStringLiteral("WholeWord"))->setChecked(true);
		panel->findChild<QComboBox*>(QStringLiteral("SelectionOn"))->setCurrentIndex(0);
		auto* fg = panel->findChild<QToolButton*>(QStringLiteral("ColorFg"));
		QTimer pickRed;
		connect(&pickRed, &QTimer::timeout, this, [&pickRed, seen = 0]() mutable {
			QWidget* menu = QApplication::activePopupWidget();
			if (!menu || ++seen < 3) // closed while it is still opening, it would wait forever
				return;
			pickRed.stop();
			menu->findChild<QToolButton*>(QStringLiteral("red"))->click();
		});
		pickRed.start(50);
		fg->click();
		QCOMPARE(fg->toolTip(), QStringLiteral("red"));
		click("Update");
		QCOMPARE(resultText(), QByteArray());
		QVERIFY(!isMarked(1));
		click("Search");
		QCOMPARE(resultText(), QByteArray("2: error one\n5: errors two error\n"));
		QCOMPARE(cell(0, 0), QStringLiteral("2"));
		QCOMPARE(R(SCI_GETSTYLEAT, 0), LRESULT(STYLE_DEFAULT));
		QCOMPARE(R(SCI_GETSTYLEAT, 3), LRESULT(1));
		QCOMPARE(R(SCI_GETSTYLEAT, 8), LRESULT(STYLE_DEFAULT)); // after the word
		QCOMPARE(R(SCI_STYLEGETFORE, 1), LRESULT(0x0000FF));

		// a second pattern: escaped, the whole line; a third: regex
		type->setCurrentIndex(1);
		searchText->setEditText(QStringLiteral("a\\tb"));
		panel->findChild<QComboBox*>(QStringLiteral("SelectionOn"))->setCurrentIndex(1);
		click("Add");
		type->setCurrentIndex(2);
		panel->findChild<QCheckBox*>(QStringLiteral("WholeWord"))->setChecked(false);
		searchText->setEditText(QStringLiteral("h.llo$"));
		panel->findChild<QComboBox*>(QStringLiteral("Comment"))->setEditText(QStringLiteral("a <comment>"));
		click("Add");
		QCOMPARE(table->rowCount(), 3);
		click("Search");
		QCOMPARE(resultText(), QByteArray("2: error one\n4: warning: a\tb\n5: errors two error\n6: last h\xC3\xA9llo\n"));
		QCOMPARE(R(SCI_GETSTYLEAT, static_cast<WPARAM>(R(SCI_POSITIONFROMLINE, 1))), LRESULT(STYLE_DEFAULT));
		QCOMPARE(R(SCI_GETSTYLEAT, static_cast<WPARAM>(R(SCI_POSITIONFROMLINE, 1)) + 3), LRESULT(2));

		// moving keeps the results; double click toggles a pattern
		click("MoveUp");
		QCOMPARE(cell(1, 3), QStringLiteral("h.llo$"));
		QCOMPARE(cell(1, 0), QStringLiteral("1"));
		emit table->cellDoubleClicked(1, 1);
		QCOMPARE(cell(1, 1), QString());
		QVERIFY(!resultText().contains("llo"));
		emit table->cellDoubleClicked(1, 1);
		click("Search");
		QVERIFY(resultText().contains("llo"));

		// copy: plain and rich text
		R(SCI_SELECTALL);
		QTest::keyClick(result, Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text().toUtf8(), resultText());
		const QByteArray rtf = QApplication::clipboard()->mimeData()->data(QStringLiteral("text/rtf"));
		QVERIFY(rtf.startsWith("{\\rtf1") && rtf.contains("\\red255\\green0\\blue0;") && rtf.contains("h\\u233?llo"));

		// Ctrl+F: "Search in Result" goes to the line of the document too
		QTest::keyClick(result, Qt::Key_F, Qt::ControlModifier);
		auto* find = _npp->findChild<QDialog*>(QStringLiteral("AnalysePluginFindResult"));
		QVERIFY(find && find->isVisible());
		QCOMPARE(find->findChild<QListWidget*>(QStringLiteral("Patterns"))->count(), 3);
		find->findChild<QComboBox*>(QStringLiteral("SearchType"))->setCurrentIndex(0);
		find->findChild<QComboBox*>(QStringLiteral("SearchText"))->setEditText(QStringLiteral("two"));
		find->findChild<QPushButton*>(QStringLiteral("FindFirst"))->click();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS))), LRESULT(4));
		QString answer;
		find->findChild<QComboBox*>(QStringLiteral("SearchText"))->setEditText(QStringLiteral("error"));
		answerMessageBox(QMessageBox::Ok, &answer);
		find->findChild<QPushButton*>(QStringLiteral("Count"))->click();
		QVERIFY2(answer.contains(QStringLiteral("3 instances found.")), qPrintable(answer));
		find->close();

		// an invalid expression is reported, the other patterns stay
		type->setCurrentIndex(2);
		searchText->setEditText(QStringLiteral("(x"));
		click("Add");
		answerMessageBox(QMessageBox::Ok, &answer);
		click("Search");
		QVERIFY2(answer.contains(QStringLiteral("Invalid regular expression")), qPrintable(answer));
		QVERIFY(resultText().contains("error one"));
		click("Delete");
		QCOMPARE(table->rowCount(), 3);

		// options: auto update on modify, no line numbers
		onModal(QStringLiteral("AnalysePluginOptions"), [](QWidget* w) {
			w->findChild<QCheckBox*>(QStringLiteral("AutoUpdate"))->setChecked(true);
			w->findChild<QCheckBox*>(QStringLiteral("LineNumbers"))->setChecked(false);
			static_cast<QDialog*>(w)->accept();
		});
		options->trigger();
		QVERIFY(resultText().startsWith("error one\n"));
		sci(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("new error\n"));
		QTRY_VERIFY(resultText().startsWith("new error\nerror one\n"));
		onModal(QStringLiteral("AnalysePluginOptions"), [](QWidget* w) {
			w->findChild<QCheckBox*>(QStringLiteral("AutoUpdate"))->setChecked(false);
			w->findChild<QCheckBox*>(QStringLiteral("LineNumbers"))->setChecked(true);
			static_cast<QDialog*>(w)->accept();
		});
		options->trigger();
		sci(SCI_SETSAVEPOINT);

		// configuration files: a dropped one replaces the patterns, a broken one is reported
		auto drop = [panel](const QString& path) {
			QMimeData mime;
			mime.setUrls({ QUrl::fromLocalFile(path) });
			QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(panel, &enter);
			QDropEvent e(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(panel, &e);
		};
		drop(writeFile(QStringLiteral("patterns.xml"),
			"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<AnalyseDoc>\n<SearchText searchType=\"regex\" color=\"blue\" bgColor=\"#102030\" group=\"g1\" "
			"doSearch=\"false\" hits=\"7\">^w &amp; x</SearchText>\n<SearchText orderNum=\"02\" bold=\"true\">start</SearchText>\n</AnalyseDoc>\n"));
		QCOMPARE(table->rowCount(), 2);
		QCOMPARE(cell(0, 3), QStringLiteral("^w & x"));
		QCOMPARE(cell(0, 6), QStringLiteral("#102030"));
		QCOMPARE(cell(0, 1), QString());
		QCOMPARE(cell(1, 2), QStringLiteral("02"));
		QVERIFY(!table->isColumnHidden(2) && !table->isColumnHidden(4) && table->isColumnHidden(0));
		QCOMPARE(resultText(), QByteArray());
		answerMessageBox(QMessageBox::Ok, &answer);
		drop(writeFile(QStringLiteral("broken.xml"), "<AnalyseDoc>\n<SearchText>x</AnalyseDoc>\n"));
		QVERIFY2(answer.contains(QStringLiteral("in line 2")) && answer.contains(QStringLiteral("broken.xml")), qPrintable(answer));
		QCOMPARE(table->rowCount(), 2);

		// Save writes only what is not the default
		const QString saved = QFileInfo(log).path() + QStringLiteral("/analyse-saved.xml");
		QFile::remove(saved); // the dialog would ask whether to replace it
		onModal(QStringLiteral("AnalysePluginSave"), [saved](QWidget* w) {
			w->findChild<QListView*>(QStringLiteral("listView"))->clearSelection(); // as typing does; a selected file goes before the name
			w->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(saved);
			static_cast<QDialog*>(w)->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
		});
		click("Save");
		QFile f(saved);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray xml = f.readAll();
		QVERIFY2(xml.contains("<SearchText doSearch=\"false\" searchType=\"regex\" color=\"blue\" bgColor=\"#102030\" group=\"g1\">^w &amp; x</SearchText>"), xml.constData());
		QVERIFY2(xml.contains("<SearchText orderNum=\"02\" bold=\"true\">start</SearchText>"), xml.constData());

		// "Search now" shows the panels again
		show->trigger();
		QTRY_VERIFY(!panel->isVisible() && !result->isVisible());
		QVERIFY(!show->isChecked());
		searchNow->trigger();
		QTRY_VERIFY(panel->isVisible() && result->isVisible());
		QCOMPARE(resultText(), QByteArray("2: start\n"));

		onModal(QStringLiteral("AnalysePluginHelp"), [&answer](QWidget* w) {
			answer = w->windowTitle() + w->findChild<QLabel*>(QStringLiteral("aboutHeader"))->text();
			w->findChild<QPushButton*>(QStringLiteral("Changes"))->click();
			if (w->findChild<QPlainTextEdit*>(QStringLiteral("Description"))->toPlainText().isEmpty())
				answer.clear();
			w->findChild<QPushButton*>(QStringLiteral("Close"))->click();
		});
		help->trigger();
		QVERIFY2(answer.contains(QStringLiteral("analysepluginNotePadLX")) && answer.contains(QStringLiteral("PluginsNotePadLX/ported/AnalysePlugin"))
			&& answer.contains(QStringLiteral("Mattes")), qPrintable(answer));

		click("Clear");
		QCOMPARE(table->rowCount(), 0);
		QVERIFY(!isMarked(1));
		show->trigger();
		_npp->command(IDM_FILE_CLOSEALL);
	}

	// a plugin's dialogs and message boxes follow the application theme, also when it changes
	// every icon of a plugin in the toolbar, on a dock tab, a button or in a tree is a line icon of NplxIcons.h, drawn in
	// the colors of the current theme; no plugin ships the bitmaps of its Windows version
	void pluginIconsFollowTheTheme()
	{
		// the colors of the icon: the fully opaque pixels
		const auto foreign = [](const QIcon& icon) {
			QSet<QRgb> allowed;
			for (const QString& c : qApp->property("nplxIconColors").toStringList())
				allowed << QColor(c).rgb();
			const QImage image = icon.pixmap(QSize(32, 32), 1.0).toImage().convertToFormat(QImage::Format_ARGB32);
			int solid = 0, wrong = 0;
			for (int y = 0; y < image.height(); ++y)
				for (int x = 0; x < image.width(); ++x)
					if (const QRgb c = image.pixel(x, y); qAlpha(c) == 255)
					{
						++solid;
						bool found = false;
						for (const QRgb a : allowed) // two strokes that touch are blended
							found = found || (abs(qRed(a) - qRed(c)) < 8 && abs(qGreen(a) - qGreen(c)) < 8 && abs(qBlue(a) - qBlue(c)) < 8);
						wrong += !found;
					}
			return solid == 0 || wrong * 5 > solid;
		};
		const auto check = [&] {
			QStringList bad;
			int count = 0;
			auto* bar = _npp->findChild<QToolBar*>(QStringLiteral("mainToolBar"));
			for (const QAction* a : bar->actions())
				if (a->data().toInt() >= ID_PLUGINS_CMD && !a->icon().isNull())
				{
					++count;
					if (foreign(a->icon()))
						bad << a->text();
				}
			if (count < 30)
				bad << QStringLiteral("only %1 toolbar icons").arg(count);
			return bad.join(QLatin1String(", "));
		};
		const auto shots = [&](const char* theme) { // for the eye: all plugin icons in one image, and the Explorer panel
			const QByteArray name(theme);
			QToolBar bar;
			for (QAction* a : _npp->findChild<QToolBar*>(QStringLiteral("mainToolBar"))->actions())
				if (a->data().toInt() >= ID_PLUGINS_CMD && !a->icon().isNull())
					bar.addAction(a);
			bar.setIconSize(QSize(24, 24));
			bar.resize(bar.sizeHint());
			saveShot(&bar, "toolbar-" + name);
			if (auto* files = _npp->findChild<QTreeWidget*>(QStringLiteral("files")))
				saveShot(files->parentWidget(), "explorer-" + name);
		};
		QCOMPARE(check(), QString());
		const QStringList dark = qApp->property("nplxIconColors").toStringList();
		QCOMPARE(dark.size(), 7);
		shots("dark");
		qputenv("NPLX_THEME", "light");
		nplx::style::refresh();
		QVERIFY(qApp->property("nplxIconColors").toStringList() != dark);
		const QString light = check();
		shots("light");
		qputenv("NPLX_THEME", "dark"); // as initTestCase
		nplx::style::refresh();
		QCOMPARE(light, QString());
		QCOMPARE(qApp->property("nplxIconColors").toStringList(), dark);

		// the desktop's own file icons are not used either
		for (const QStyle::StandardPixmap p : { QStyle::SP_DirIcon, QStyle::SP_FileIcon, QStyle::SP_DirHomeIcon, QStyle::SP_DriveNetIcon, QStyle::SP_BrowserReload })
			QVERIFY2(!foreign(QApplication::style()->standardIcon(p)), qPrintable(QString::number(p)));

		QStringList bitmaps;
		QDirIterator it(QStringLiteral(NPLX_PORTS_DIR), { QStringLiteral("*.png"), QStringLiteral("*.ico"), QStringLiteral("*.svg") }, QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext())
			if (const QString f = it.next(); !f.contains(QLatin1String("/doc/")) && !f.contains(QLatin1String("/workspace-template/")) && !f.contains(QLatin1String("/samples/")))
				bitmaps << f;
		QCOMPARE(bitmaps, QStringList());
	}

	void pluginsFollowTheTheme()
	{
		if (!loaded("FingerText2"))
			QSKIP("FingerText2 not built");
		QAction* about = nullptr;
		for (QAction* a : _npp->menuBar()->actions())
			if (a->menu() && a->menu()->title() == QStringLiteral("&Plugins"))
				for (QAction* p : a->menu()->actions())
					if (p->menu() && p->menu()->title() == QStringLiteral("FingerText2"))
						for (QAction* i : p->menu()->actions())
							if (i->text().contains(QStringLiteral("About")))
								about = i;
		QVERIFY(about);
		for (const char* theme : { "light", "dark" })
		{
			::setenv("NPLX_THEME", theme, 1);
			nplx::style::refresh();
			QImage image;
			bool icons = true;
			QTimer timer;
			connect(&timer, &QTimer::timeout, this, [&] {
				if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
				{
					image = box->grab().toImage();
					icons = !box->button(QMessageBox::Ok)->icon().isNull();
					box->close();
				}
			});
			timer.start(50);
			about->trigger();
			QTRY_VERIFY(!image.isNull());
			if (const QByteArray dir = qgetenv("NPLX_SCREENSHOT_DIR"); !dir.isEmpty())
				image.save(QString::fromUtf8(dir) + QStringLiteral("/plugin-box-%1.png").arg(QLatin1String(theme)));
			QCOMPARE(image.pixelColor(3, 3).name(), nplx::style::tokens()._window.name());
			QVERIFY(!icons);
		}
	}

	void treeSitter()
	{
		if (!loaded("TreeSitter"))
			QSKIP("TreeSitter not built");
		const QString plugin = QStringLiteral("TreeSitterLexer");
		const auto lexer = [&] {
			char name[100] {};
			view()->execute(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(name));
			return QByteArray(name);
		};
		open(writeFile(QStringLiteral("tree.json"), "{\n  \"name\": 12,\n  \"list\": [\n    12,\n    true\n  ]\n}\n"));
		QCOMPARE(lexer(), QByteArray("json"));
		QAction* install = pluginAction(plugin, QStringLiteral("Install Missing Bundled Grammar"));
		QTRY_VERIFY(install->isEnabled());
		QAction* expand = nullptr;
		QAction* shrink = nullptr;
		for (QAction* a : _npp->findChildren<QAction*>())
			if (a->text().startsWith(QStringLiteral("Expand Selection")))
				expand = a;
			else if (a->text().startsWith(QStringLiteral("Shrink Selection")))
				shrink = a;
		QVERIFY(expand && shrink && !expand->isEnabled());
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		const auto indicators = _npp->pluginsManager()->swapIndicatorsForTests(); // the other ports took them all
		install->trigger();
		QVERIFY2(message.contains(QStringLiteral("Installed and activated")), qPrintable(message));
		QCOMPARE(lexer(), QByteArray("treesitter.json"));
		QVERIFY(!install->isEnabled());
		const auto styleAt = [&](const char* what) { return sci(SCI_GETSTYLEAT, text().indexOf(QLatin1String(what))); };
		QCOMPARE(styleAt("\"list\""), 4); // a string
		QCOMPARE(styleAt("12"), 5); // a number
		QCOMPARE(styleAt("true"), 11); // a constant
		QVERIFY(sci(SCI_GETFOLDLEVEL, 0) & SC_FOLDLEVELHEADERFLAG);
		QVERIFY(sci(SCI_GETFOLDLEVEL, 2) & SC_FOLDLEVELHEADERFLAG);
		// readable on the theme's background (dark in the tests)
		QVERIFY(QColor(static_cast<QRgb>(sci(SCI_STYLEGETFORE, 4))).lightness() > 100);

		// the symbol under the caret, also elsewhere, but not in strings
		sci(SCI_GOTOPOS, text().indexOf(QStringLiteral("12")) + 1);
		QTRY_VERIFY(sci(SCI_INDICATORALLONFOR, text().lastIndexOf(QStringLiteral("12"))) != 0);
		_npp->pluginsManager()->swapIndicatorsForTests(indicators);

		// the selection by syntax node
		QVERIFY(expand->isEnabled());
		const auto selected = [&] { return text().mid(sci(SCI_GETSELECTIONSTART), sci(SCI_GETSELECTIONEND) - sci(SCI_GETSELECTIONSTART)); };
		expand->trigger();
		QCOMPARE(selected(), QStringLiteral("12"));
		expand->trigger();
		QCOMPARE(selected(), QStringLiteral("\"name\": 12"));
		expand->trigger();
		QVERIFY(selected().startsWith(QLatin1Char('{')));
		shrink->trigger();
		QCOMPARE(selected(), QStringLiteral("\"name\": 12"));

		// edited: parsed again
		sci(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>("[1, \"two\"]"));
		sci(SCI_COLOURISE, 0, -1);
		QCOMPARE(styleAt("1"), 5);
		QCOMPARE(styleAt("\"two\""), 4);
		checkAbout(pluginAction(plugin, QStringLiteral("About TreeSitterLexer")), QStringLiteral("TreeSitter"), QStringLiteral("TreeSitter"),
			QStringLiteral("https://github.com/Thorium/NppTreeSitter"));
		// off for the other tests: their .json files keep the built-in lexer
		pluginAction(plugin, QStringLiteral("Auto-detect Tree-sitter Language"))->trigger();
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
	}

	void jsMapParser()
	{
		if (!loaded("JsMapParser"))
			QSKIP("JsMapParser not built");
		const QString plugin = QStringLiteral("JavaScript Map Parser");
		QAction* show = pluginAction(plugin, plugin);
		open(writeFile(QStringLiteral("map.js"),
			"// Greets\n// someone\nfunction greet(name, other) {\n\treturn 1;\n}\n"
			"var box = {\n\topen: function () {},\n\t'close it': function (now) { /* TODO: check now */ }\n};\n"
			"$('#a').click(function () { box.open(); });\n"
			"class Lamp extends Base {\n\t#on = false;\n\tstatic make = (...args) => new Lamp(...args);\n\tasync turnOn({ slowness = `a${1 + 1}b` } = {}) { await this.wait(/[/]x/g); }\n}\n"
			"export const add = (a, b) => a + b;\n"));
		show->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("JsMapParserPanel"));
		QVERIFY(panel && panel->isVisible() && show->isChecked());
		auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("JsMapParserTree"));
		auto* tasks = panel->findChild<QTreeWidget*>(QStringLiteral("JsMapParserTasks"));
		auto* errors = panel->findChild<QToolButton*>(QStringLiteral("errors"));
		const auto rows = [&] {
			QStringList r;
			for (QTreeWidgetItemIterator it(tree, QTreeWidgetItemIterator::NotHidden); *it; ++it)
			{
				QString s = (*it)->text(0);
				for (auto* p = (*it)->parent(); p; p = p->parent())
					s.prepend(QStringLiteral("  "));
				r += s;
			}
			return r;
		};
		const QStringList all { "greet(name,other)", "box", "  open()", "  'close it'(now)", "click>?()", "Lamp", "  make(...args)", "  turnOn({ slowness = `a${1 + 1}b` })", "add(a,b)" };
		const QStringList got = rows();
		QCOMPARE(got.size(), all.size());
		for (int i = 0; i < got.size(); ++i)
			if (i != 7) // a long parameter is shortened
				QCOMPARE(got[i], all[i]);
		QVERIFY(got[7].contains(QChar(0x2026)));
		QVERIFY(tree->topLevelItem(0)->toolTip(0).contains(QStringLiteral("Greets\nsomeone")));
		QCOMPARE(tasks->topLevelItemCount(), 1);
		QCOMPARE(tasks->topLevelItem(0)->text(1), QStringLiteral("TODO: check now "));
		QCOMPARE(tasks->topLevelItem(0)->text(2), QStringLiteral("8"));
		QVERIFY(errors->isHidden());

		// a node goes to its line; the caret selects its node
		tree->setCurrentItem(tree->topLevelItem(1)->child(1));
		QTest::keyClick(tree, Qt::Key_Return);
		QCOMPARE(sci(SCI_GETCURRENTPOS), text().indexOf(QStringLiteral("function (now)")));
		sci(SCI_GOTOLINE, 3);
		QTRY_COMPARE(tree->currentItem()->text(0), QStringLiteral("greet(name,other)"));

		// sorted; marks and the filter by marks
		const auto option = [&](const char* name) {
			for (QAction* a : panel->findChild<QToolButton*>(QStringLiteral("options"))->menu()->actions())
				if (a->text() == QLatin1String(name))
					return a;
			return static_cast<QAction*>(nullptr);
		};
		option("Sort Items Alphabetically")->trigger();
		QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("add(a,b)"));
		option("Sort Items Alphabetically")->trigger();
		emit tree->customContextMenuRequested(tree->visualItemRect(tree->topLevelItem(1)->child(0)).center());
		auto* marks = tree->findChild<QMenu*>(QStringLiteral("JsMapParserMarks"));
		QVERIFY(marks);
		marks->actions().at(1)->trigger();
		marks->close();
		option("Filter By Marks")->trigger();
		QCOMPARE(rows(), QStringList({ "box", "  open()" }));
		option("Filter By Marks")->trigger();
		option("Hide Anonymous Functions")->trigger();
		QVERIFY(!rows().contains(QStringLiteral("click>?()")));
		option("Hide Anonymous Functions")->trigger();

		// find
		QTimer::singleShot(0, this, [&] {
			auto* find = QApplication::activeModalWidget();
			QVERIFY(find);
			find->findChild<QLineEdit*>(QStringLiteral("symbol"))->setText(QStringLiteral("turnO"));
			QCOMPARE(find->findChild<QListWidget*>(QStringLiteral("matches"))->count(), 1);
			QTest::keyClick(find->findChild<QLineEdit*>(QStringLiteral("symbol")), Qt::Key_Return);
		});
		panel->findChild<QToolButton*>(QStringLiteral("find"))->click();
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 13);

		// typed: parsed again, and a syntax error listed
		sci(SCI_APPENDTEXT, 8, reinterpret_cast<sptr_t>("var = 3;"));
		QTRY_VERIFY(!errors->isHidden());
		QCOMPARE(errors->menu()->actions().at(0)->text(), QStringLiteral("Line 17: Unexpected token ="));
		sci(SCI_UNDO);
		QTRY_VERIFY(errors->isHidden());

		// the settings: a custom theme, a keyword and the extensions
		QTimer::singleShot(0, this, [&] {
			auto* d = QApplication::activeModalWidget();
			QVERIFY(d && d->objectName() == QLatin1String("JsMapParserSettings"));
			d->findChild<QLineEdit*>(QStringLiteral("ToDoKeywords"))->setText(QStringLiteral("some; TODO:"));
			auto* themes = d->findChild<QComboBox*>(QStringLiteral("Theme"));
			QCOMPARE(themes->currentText(), QStringLiteral("NotePadLX"));
			themes->setCurrentText(QStringLiteral("Dark"));
			QVERIFY(!d->findChild<QPushButton*>(QStringLiteral("EditTheme"))->isEnabled());
			d->findChild<QPushButton*>(QStringLiteral("AddTheme"))->click();
			QCOMPARE(themes->currentText(), QStringLiteral("New theme"));
			d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
		});
		option("Settings...")->trigger();
		QCOMPARE(tasks->topLevelItemCount(), 2);
		QCOMPARE(tasks->topLevelItem(0)->text(1), QStringLiteral("someone"));
		const QByteArray saved = readConfig(QStringLiteral("JsMapParserSettings.json"));
		QVERIFY(saved.contains("New theme") && saved.contains("ToDoKeywords") && saved.contains("\"open()\": \"G\""));

		// the scripts of a page keep their lines; other files clear the tree
		open(writeFile(QStringLiteral("page.html"), "<html>\n<script>\nfunction inPage() {}\n</script>\n<script type=\"text/template\">function no() {}</script>\n"));
		QCOMPARE(rows(), QStringList { "inPage()" });
		sci(SCI_GOTOPOS, 0);
		tree->setCurrentItem(tree->topLevelItem(0));
		QTest::keyClick(tree, Qt::Key_Return);
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 2);
		_npp->command(IDM_FILE_CLOSE);
		newDocument("function none() {}");
		QCoreApplication::processEvents();
		QCOMPARE(tree->topLevelItemCount(), 0);
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);
		checkAbout(pluginAction(plugin, QStringLiteral("About")), QStringLiteral("JsMapParser"), plugin, QStringLiteral("https://github.com/megaboich/js-map-parser/"));
		show->trigger();
		QVERIFY(!panel->isVisible() && !show->isChecked());
	}

	void logRam()
	{
		if (!loaded("LogRAM"))
			QSKIP("LogRAM not built");
		const QString plugin = QStringLiteral("LogRAM");
		QByteArray big = "ERROR 404 boot\nwarning: disk\r\ninfo error,x (1)\nerror retry 200\n\xe4\xb8\xad\xe6\x96\x87 \xc3\x89" "chec\n";
		for (int i = 6; i <= 200000; ++i)
			big += "filler line " + QByteArray::number(i) + (i % 50000 == 0 ? " Error \xc3\xa9" "CHEC end\n" : " with some more text to have a few blocks of bytes in the log\n");
		const QString log = writeFile(QStringLiteral("ram.log"), big);
		open(log);
		QPointer<QWidget> view;
		QTRY_VERIFY((view = _npp->findChild<QWidget*>(QStringLiteral("LogRAMWorkspace"))) && view->isVisible());
		auto* count = view->findChild<QLabel*>(QStringLiteral("count"));
		auto* status = view->findChild<QLabel*>(QStringLiteral("status"));
		auto* query = view->findChild<QComboBox*>(QStringLiteral("query"));
		auto* source = view->findChild<QAbstractScrollArea*>(QStringLiteral("source"));
		auto* results = view->findChild<QAbstractScrollArea*>(QStringLiteral("results"));
		auto* side = view->findChild<QAbstractScrollArea*>(QStringLiteral("side"));
		const auto button = [&](const char* name) { return view->findChild<QToolButton*>(QString::fromLatin1(name)); };
		QTRY_VERIFY(count->text().startsWith(QStringLiteral("200,000 lines")));
		QTRY_VERIFY2(status->text().startsWith(QStringLiteral("ram.log | Utf8 |")), qPrintable(status->text()));
		QAction* toggle = nullptr;
		for (QAction* a : _npp->findChildren<QAction*>())
			if (a->text().startsWith(QStringLiteral("Toggle LogRAM workspace")))
				toggle = a;
		QVERIFY(toggle && toggle->isChecked());

		const auto search = [&](const QString& text, bool regex, bool sensitive) {
			button("regex")->setChecked(regex);
			button("case")->setChecked(sensitive);
			query->setCurrentText(text);
			button("search")->click();
			if (!QTest::qWaitFor([&] { return button("search")->isEnabled(); }, 10000))
				return QStringLiteral("timeout");
			return count->text().section(QStringLiteral("| "), 1).section(QLatin1Char(' '), 0, 0);
		};
		QCOMPARE(search(QStringLiteral("error"), false, false), QStringLiteral("7"));
		QCOMPARE(view->findChild<QLineEdit*>(QStringLiteral("line"))->text(), QStringLiteral("1"));
		QCOMPARE(search(QStringLiteral("error"), false, true), QStringLiteral("2"));
		QCOMPARE(search(QStringLiteral("in(error,warning);notin(retry,filler)"), false, false), QStringLiteral("3"));
		QCOMPARE(search(QStringLiteral("notin(filler)"), false, false), QStringLiteral("5"));
		QCOMPARE(search(QStringLiteral("in(error\\,x \\(1\\))"), false, false), QStringLiteral("1"));
		QCOMPARE(search(QStringLiteral("\u00c9CHEC"), false, false), QStringLiteral("5"));
		QCOMPARE(search(QStringLiteral("\u00c9chec"), false, true), QStringLiteral("1"));
		QCOMPARE(search(QStringLiteral("\u4e2d\u6587"), false, false), QStringLiteral("1"));
		QCOMPARE(search(QStringLiteral("^(ERROR|warning)"), true, true), QStringLiteral("2"));
		QCOMPARE(search(QStringLiteral("disk$"), true, false), QStringLiteral("1"));
		QCOMPARE(search(QStringLiteral("filler"), false, false), QStringLiteral("199,995"));
		QCOMPARE(search(QStringLiteral("nowhere"), false, false), QStringLiteral("0"));
		QString msg;
		answerMessageBox(QMessageBox::Ok, &msg);
		search(QStringLiteral("(open"), true, false);
		QTRY_VERIFY(!msg.isEmpty());
		QCOMPARE(search(QStringLiteral("error"), false, false), QStringLiteral("7"));
		QVERIFY(readConfig(QStringLiteral("LogRAM.Npp.json")).contains("\"SearchHistory\":[\"error\",\"nowhere\",\"filler\""));

		// F3 goes to the next match, the numbers pin the lines
		results->setFocus();
		for (int i = 0; i < 4; ++i)
			QTest::keyClick(results, Qt::Key_F3);
		QCOMPARE(view->findChild<QLineEdit*>(QStringLiteral("line"))->text(), QStringLiteral("100000"));
		QVERIFY(source->verticalScrollBar()->value() > 99900 && source->verticalScrollBar()->value() < 100000);
		const int row = results->fontMetrics().height() + 4;
		QTest::mouseClick(results->viewport(), Qt::LeftButton, {}, QPoint(20, row * 2 + 3));
		QTest::mouseClick(results->viewport(), Qt::LeftButton, {}, QPoint(20, row + 3));
		QVERIFY(side->isVisible());
		QCOMPARE(button("pinnedTab")->text(), QStringLiteral("Pinned (2)"));
		QTest::mouseClick(side->viewport(), Qt::LeftButton, {}, QPoint(20, row + 3)); // the first one again: unpinned
		QCOMPARE(button("pinnedTab")->text(), QStringLiteral("Pinned (1)"));
		QTest::mouseClick(side->viewport(), Qt::LeftButton, {}, QPoint(200, row + 3));
		QCOMPARE(view->findChild<QLineEdit*>(QStringLiteral("line"))->text(), QStringLiteral("3"));

		// the find in the results
		results->setFocus();
		QTest::keyClick(results, Qt::Key_F, Qt::ControlModifier);
		auto* find = view->findChild<QLineEdit*>(QStringLiteral("findInput"));
		QVERIFY(find->isVisible());
		find->setText(QStringLiteral("\u00e9chec"));
		QCOMPARE(view->findChild<QLabel*>(QStringLiteral("findCount"))->text(), QStringLiteral("1/4"));
		QTest::keyClick(find, Qt::Key_Return);
		QCOMPARE(view->findChild<QLabel*>(QStringLiteral("findCount"))->text(), QStringLiteral("2/4"));
		QCOMPARE(view->findChild<QLineEdit*>(QStringLiteral("line"))->text(), QStringLiteral("100000"));
		button("findAll")->click();
		QCOMPARE(button("secondaryTab")->text(), QStringLiteral("Find (4)"));
		QVERIFY(button("secondaryTab")->isChecked());
		QTest::keyClick(find, Qt::Key_Escape);
		QVERIFY(!find->isVisible());

		// export
		const QString out = _tmp.path() + QStringLiteral("/found.txt");
		QTimer accept;
		connect(&accept, &QTimer::timeout, this, [&] {
			if (auto* d = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
			{
				if (auto* name = d->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")))
					name->setText(out);
				static_cast<QDialog*>(d)->accept();
			}
		});
		accept.start(100);
		button("export")->click();
		accept.stop();
		QTRY_COMPARE(status->text(), QStringLiteral("Export complete"));
		QFile exported(out);
		QVERIFY(exported.open(QIODevice::ReadOnly));
		const QByteArray lines = exported.readAll();
		QVERIFY(lines.startsWith("1\tERROR 404 boot\n3\tinfo error,x (1)\n4\terror retry 200\n50000\tfiller"));
		QCOMPARE(lines.count('\n'), 7);

		// follows what is appended: also the last line, which grows
		button("live")->click();
		const auto append = [&](const QByteArray& b) {
			QFile f(log);
			QVERIFY(f.open(QIODevice::Append));
			f.write(b);
		};
		append("an err");
		QTRY_VERIFY(count->text().startsWith(QStringLiteral("200,001 lines | 7 ")));
		append("or here\nand an ERROR there\n");
		QTRY_VERIFY2(count->text().startsWith(QStringLiteral("200,002 lines | 9 ")), qPrintable(count->text()));
		writeFile(QStringLiteral("ram.log"), "short\n");
		QTRY_COMPARE(status->text(), QStringLiteral("Log truncated; refresh to reload."));
		QVERIFY(!button("live")->isChecked());
		button("refresh")->click();
		QTRY_VERIFY(count->text().startsWith(QStringLiteral("1 lines | 0 ")));

		// GBK: a second byte that is an ASCII letter isn't one
		writeFile(QStringLiteral("ram.log"), "\x81\x61\nabc \xd6\xd0\xce\xc4\n");
		button("encoding")->menu()->actions().at(1)->trigger();
		QTRY_COMPARE(button("encoding")->text(), QStringLiteral("GBK"));
		QCOMPARE(search(QStringLiteral("a"), false, false), QStringLiteral("1"));
		QCOMPARE(search(QStringLiteral("\u4e2d\u6587"), false, false), QStringLiteral("1"));

		// the advanced search makes the query
		QTimer::singleShot(0, this, [&] {
			auto* d = QApplication::activeModalWidget();
			QVERIFY(d && d->objectName() == QLatin1String("LogRAMAdvanced"));
			d->findChild<QWidget*>(QStringLiteral("include"))->findChild<QLineEdit*>()->setText(QStringLiteral("a;b"));
			d->findChild<QWidget*>(QStringLiteral("exclude"))->findChild<QLineEdit*>()->setText(QStringLiteral("no"));
			d->findChild<QPushButton*>(QStringLiteral("search"))->click();
		});
		button("advanced")->click();
		QCOMPARE(query->currentText(), QStringLiteral("in(a\\;b);notin(no)"));
		QTRY_VERIFY(button("search")->isEnabled());

		// another document shows the editor, the log shows the workspace again; typing never reaches the text behind
		newDocument("plain");
		QTRY_VERIFY(!view->isVisible());
		QVERIFY(!toggle->isChecked());
		open(log);
		QTRY_VERIFY(view->isVisible());
		const auto behind = text();
		source->setFocus();
		QTest::keyClicks(source, QStringLiteral("xyz"));
		QCOMPARE(text(), behind);
		pluginAction(plugin, QStringLiteral("Return to NotePadLX"))->trigger();
		QVERIFY(!view->isVisible());
		toggle->trigger();
		QVERIFY(view->isVisible());
		pluginAction(plugin, QStringLiteral("Close all logs / release memory"))->trigger();
		QTRY_COMPARE(status->text(), QStringLiteral("Open a log to begin"));
		pluginAction(plugin, QStringLiteral("Restart LogRAM worker"))->trigger();
		view = _npp->findChild<QWidget*>(QStringLiteral("LogRAMWorkspace"));
		QVERIFY(view && view->isVisible());
		checkAbout(pluginAction(plugin, QStringLiteral("About")), QStringLiteral("LogRAM"), plugin, QStringLiteral("https://github.com/HBZHSN/LogRAM"));
		_npp->command(IDM_FILE_CLOSE);
	}

	// "ssh" is a script here that runs the command on this computer, in a home of its own
	void logRamSsh()
	{
		if (!loaded("LogRAM"))
			QSKIP("LogRAM not built");
		if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty() || QStandardPaths::findExecutable(QStringLiteral("flock")).isEmpty())
			QSKIP("no python3 or flock");
		const QString plugin = QStringLiteral("LogRAM");
		const QString home = _tmp.path() + QStringLiteral("/remote");
		QVERIFY(QDir(_tmp.path()).mkpath(QStringLiteral("remote/logs")) && QDir(_tmp.path()).mkpath(QStringLiteral("bin")));
		QByteArray log;
		for (int i = 1; i <= 60000; ++i)
			log += "remote line " + QByteArray::number(i) + (i % 2 ? " error " : " fine ") + QByteArray(400, 'x') + "\n";
		const QString path = writeFile(QStringLiteral("remote/logs/far.log"), log);
		const QString ssh = writeFile(QStringLiteral("bin/ssh"), "#!/bin/sh\nfor a; do :; done\nHOME='" + home.toUtf8() + "'\nexport HOME\nexec sh -c \"$a\"\n");
		QFile::setPermissions(ssh, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
		const QByteArray oldPath = qgetenv("PATH");
		qputenv("PATH", QFile::encodeName(QFileInfo(ssh).absolutePath()) + ":" + oldPath);
		const auto restore = qScopeGuard([&] { qputenv("PATH", oldPath); });

		newDocument("");
		sci(SCI_SETSAVEPOINT);
		bool listed = false;
		QTimer::singleShot(0, this, [&] {
			auto* d = QApplication::activeModalWidget();
			QVERIFY(d && d->objectName() == QLatin1String("LogRAMSsh"));
			d->findChild<QComboBox*>(QStringLiteral("host"))->setCurrentText(QStringLiteral("far"));
			d->findChild<QPushButton*>(QStringLiteral("browse"))->click();
			auto* files = d->findChild<QListWidget*>(QStringLiteral("files"));
			auto* state = d->findChild<QLabel*>(QStringLiteral("status"));
			listed = QTest::qWaitFor([&] { return !files->findItems(QStringLiteral("logs/"), Qt::MatchExactly).isEmpty(); }, 15000);
			if (!listed)
			{
				qWarning() << state->text();
				static_cast<QDialog*>(d)->reject();
				return;
			}
			QCOMPARE(d->findChild<QLineEdit*>(QStringLiteral("path"))->text(), home + QLatin1Char('/'));
			d->findChild<QLineEdit*>(QStringLiteral("path"))->setText(home + QStringLiteral("/logs/f"));
			listed = QTest::qWaitFor([&] { return files->count() == 1 && files->item(0)->text().startsWith(QLatin1String("far.log  (")); }, 5000);
			if (!listed)
				return static_cast<QDialog*>(d)->reject();
			files->setCurrentRow(0);
			d->findChild<QPushButton*>(QStringLiteral("open"))->click();
		});
		pluginAction(plugin, QStringLiteral("Open SSH log..."))->trigger();
		QVERIFY(listed);
		auto* view = _npp->findChild<QWidget*>(QStringLiteral("LogRAMWorkspace"));
		QVERIFY(view && view->isVisible());
		auto* count = view->findChild<QLabel*>(QStringLiteral("count"));
		auto* status = view->findChild<QLabel*>(QStringLiteral("status"));
		QTRY_VERIFY2(count->text().startsWith(QStringLiteral("60,000 lines")), qPrintable(status->text()));
		QTRY_VERIFY2(status->text().startsWith(QStringLiteral("far.log (far) | Utf8 | SSH: Python v1.6.3 | Free ")), qPrintable(status->text()));
		QVERIFY2(_npp->windowTitle().contains(QStringLiteral("far.log (far)")), qPrintable(_npp->windowTitle()));

		// the matches come in parts of 10 MiB
		view->findChild<QComboBox*>(QStringLiteral("query"))->setCurrentText(QStringLiteral("remote line"));
		auto* search = view->findChild<QToolButton*>(QStringLiteral("search"));
		search->click();
		QTRY_VERIFY_WITH_TIMEOUT(search->isEnabled(), 20000);
		QVERIFY2(count->text().endsWith(QStringLiteral("/ 60,000 matches")), qPrintable(count->text()));
		auto* results = view->findChild<QAbstractScrollArea*>(QStringLiteral("results"));
		results->verticalScrollBar()->setValue(results->verticalScrollBar()->maximum());
		QTRY_VERIFY2_WITH_TIMEOUT(count->text() == QStringLiteral("60,000 lines | 60,000 matches"), qPrintable(count->text()), 20000);
		QTRY_VERIFY(search->isEnabled());

		// follow
		view->findChild<QComboBox*>(QStringLiteral("query"))->setCurrentText(QStringLiteral("line 60000"));
		search->click();
		QTRY_VERIFY(count->text().endsWith(QStringLiteral("| 1 matches")));
		QTRY_VERIFY(search->isEnabled());
		view->findChild<QToolButton*>(QStringLiteral("live"))->click();
		QFile f(path);
		QVERIFY(f.open(QIODevice::Append));
		f.write("line 60000 again\nand on\n");
		f.close();
		QTRY_VERIFY2_WITH_TIMEOUT(count->text() == QStringLiteral("60,002 lines | 2 matches"), qPrintable(count->text() + status->text()), 8000);
		QVERIFY(QFileInfo::exists(home + QStringLiteral("/.cache/logram-ssh/python")));
		_npp->command(IDM_FILE_CLOSE);
	}

	void columnsPlusPlus()
	{
		if (!loaded("ColumnsPlusPlus"))
			QSKIP("ColumnsPlusPlus not built");
		const QString plugin = QStringLiteral("Columns++");
		const auto content = [this] { return text().toUtf8(); };
		// runs a command and hands its dialog to fn, then presses OK (unless fn closed the dialog)
		const auto run = [&](const char* item, const char* name = nullptr, std::function<void(QDialog*)> fn = {}) {
			QAction* a = pluginAction(plugin, QString::fromUtf8(item));
			if (!a)
				return false;
			bool seen = !name;
			QTimer timer;
			connect(&timer, &QTimer::timeout, this, [&] {
				if (seen)
					return;
				for (QWidget* w : QApplication::topLevelWidgets())
					if (auto* d = qobject_cast<QDialog*>(w); d && d->isVisible() && d->objectName() == QLatin1String(name))
					{
						seen = true;
						fn(d);
						if (auto* box = d->findChild<QDialogButtonBox*>(); box && d->isVisible() && box->button(QDialogButtonBox::Ok))
							box->button(QDialogButtonBox::Ok)->click();
						if (d->isVisible() && d->isModal())
							d->reject();
						return;
					}
			});
			timer.start(20);
			a->trigger();
			QCoreApplication::processEvents();
			return seen;
		};
		const auto rectangle = [&](int anchor, int caret) {
			sci(SCI_SETRECTANGULARSELECTIONANCHOR, anchor);
			sci(SCI_SETRECTANGULARSELECTIONCARET, caret);
		};
		const auto at = [](QWidget* d, const char* name) { return d->findChild<QWidget*>(QString::fromLatin1(name)); };
		const auto choose = [&](QWidget* d, const char* name, bool on = true) {
			auto* b = qobject_cast<QAbstractButton*>(at(d, name));
			if (b && b->isChecked() != on)
				b->click();
		};
		const auto type = [&](QWidget* d, const char* name, const char* value) { qobject_cast<QComboBox*>(at(d, name))->setCurrentText(QString::fromUtf8(value)); };

		// elastic tabstops
		newDocument("a\tbbbbbbbbbbbb\tc\naaaaaaaaaaaaaaaa\tb\tc\n");
		const auto xOf = [&](int position) { return sci(SCI_POINTXFROMPOSITION, 0, position); };
		QVERIFY(xOf(2) != xOf(34));
		QVERIFY(run("Elastic tabstops"));
		QTRY_COMPARE(xOf(2), xOf(34));
		QTRY_COMPARE(xOf(15), xOf(36));
		sci(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
		QTRY_COMPARE(xOf(32), xOf(64));
		QVERIFY(run("Convert tabs to spaces"));
		QVERIFY2(!content().contains('\t') && content().startsWith("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa "), content().constData());
		if (sci(SCI_GETLENGTH) && pluginAction(plugin, QStringLiteral("Elastic tabstops"))->isChecked())
			QVERIFY(run("Elastic tabstops"));

		// sorting
		newDocument("x 10 b\ny 9  a\nz 100c\n");
		rectangle(2, 19);
		QVERIFY(run("Sort ascending (numeric)"));
		QCOMPARE(content(), QByteArray("y 9  a\nx 10 b\nz 100c\n"));
		rectangle(0, 20);
		QVERIFY(run("Sort...", "ColumnsPlusPlusSort", [&](QDialog* d) {
			choose(d, "regex");
			choose(d, "descending");
			type(d, "findWhat", "([a-z])$");
		}));
		QCOMPARE(content(), QByteArray("z 100c\nx 10 b\ny 9  a\n"));
		newDocument("zeta\n\xc3\xa9t\xc3\xa9\nEtc\nfin\n");
		rectangle(0, 18);
		QVERIFY(run("Sort ascending (locale)"));
		if (QCollator().compare(QString::fromUtf8("\u00e9t\u00e9"), QStringLiteral("fin")) < 0)
			QCOMPARE(content(), QByteArray("Etc\n\xc3\xa9t\xc3\xa9\nfin\nzeta\n"));
		else // the C locale (a build container) sorts by code point
			QCOMPARE(content(), QByteArray("Etc\nfin\nzeta\n\xc3\xa9t\xc3\xa9\n"));

		// numbers
		newDocument("1.5\n2.25\n10  \n    \n");
		rectangle(0, 18);
		QString results;
		QVERIFY(run("Add numbers...", "ColumnsPlusPlusResults", [&](QDialog* d) {
			results = qobject_cast<QLineEdit*>(at(d, "results"))->text();
			choose(d, "insert");
		}));
		QCOMPARE(results, QStringLiteral("13.75"));
		QVERIFY2(content().endsWith("13.75\n"), content().constData());
		newDocument("1 2\n3 4\n5 6\n");
		rectangle(0, 11);
		QString failure;
		QVERIFY(run("Calculate...", "ColumnsPlusPlusCalculate", [&](QDialog* d) {
			type(d, "formula", "col(1) +");
			d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
			failure = d->property("message").toString();
			type(d, "formula", "col(1) * col(2) + last(1, 0)");
			choose(d, "tabbed", false);
			choose(d, "suppressZeros");
		}));
		QVERIFY(!failure.isEmpty());
		QCOMPARE(content(), QByteArray("1 2  2\n3 4 14\n5 6 44\n"));

		// separated values
		newDocument("a,\"b, c\",d\n1,2,3\n");
		sci(SCI_SELECTALL);
		QVERIFY(run("Convert separated values to tabs...", "ColumnsPlusPlusConversion", [&](QDialog* d) { choose(d, "comma"); }));
		QVERIFY2(content().contains("a\tb, c\td") && content().contains("1\t2\t3"), content().constData());
		sci(SCI_SELECTALL);
		QVERIFY(run("Convert tabs to separated values...", "ColumnsPlusPlusConversion", [&](QDialog* d) { choose(d, "semicolon"); }));
		QVERIFY2(content().contains("a;b, c;d") && content().contains("1;2;3"), content().constData());

		// searching
		newDocument("n1 n2\nn3 n4\nn5 n6\n");
		rectangle(0, 14);
		QVERIFY(run("Search..."));
		QPointer<QDialog> search = _npp->findChild<QDialog*>(QStringLiteral("ColumnsPlusPlusSearch"));
		QVERIFY(search && search->isVisible());
		const auto press = [&](const char* name) {
			qobject_cast<QAbstractButton*>(at(search, name))->click();
			return qobject_cast<QLabel*>(at(search, "message"))->text();
		};
		choose(search, "regex");
		type(search, "findWhat", "n(\\d)");
		type(search, "replaceWith", "<(?=reg(1)*10)>");
		QCOMPARE(press("count"), QStringLiteral("3 matches found."));
		QCOMPARE(press("replaceAll"), QStringLiteral("3 replacements made."));
		QCOMPARE(content(), QByteArray("<10> n2\n<30> n4\n<50> n6\n"));
		sci(SCI_SETEMPTYSELECTION, 0);
		choose(search, "extended");
		type(search, "findWhat", "\\x3c5\\u0030>");
		press("find");
		QCOMPARE(int(sci(SCI_GETSELECTIONSTART)), 16);
		QCOMPARE(int(sci(SCI_GETSELECTIONEND)), 20);
		type(search, "findWhat", "n2");
		QCOMPARE(press("count"), QStringLiteral("No matches found."));
		search->close();
		QTRY_VERIFY(!search);

		// timestamps
		newDocument("0\n86400.5\n");
		rectangle(0, 9);
		QVERIFY(run("Timestamps...", "ColumnsPlusPlusTimestamps", [&](QDialog* d) {
			choose(d, "fromUnix");
			choose(d, "iso8601");
			choose(d, "overwrite");
			qobject_cast<QAbstractButton*>(at(d, "toDatetime"))->click();
		}));
		QCOMPARE(content(), QByteArray("1970-01-01T00:00:00.000Z\n1970-01-02T00:00:00.500Z\n"));
		newDocument("2024-07-01 12:30:15\n1 Mar 2024 3 PM    \n");
		rectangle(0, 39);
		QString example;
		QVERIFY(run("Timestamps...", "ColumnsPlusPlusTimestamps", [&](QDialog* d) {
			choose(d, "zonesAndLocale");
			type(d, "fromRegion", "Europe");
			type(d, "fromZone", "Paris");
			type(d, "toRegion", "(none)");
			type(d, "language", "English");
			auto* locale = qobject_cast<QComboBox*>(at(d, "locale"));
			locale->setCurrentIndex(locale->findData(QStringLiteral("en-US")));
			choose(d, "customFormat");
			type(d, "datePicture", "dddd d MMMM yyyy");
			example = qobject_cast<QLabel*>(at(d, "example"))->text();
			choose(d, "toUnix");
			qobject_cast<QAbstractButton*>(at(d, "toCounter"))->click();
		}));
		QCOMPARE(example, QStringLiteral("Friday 6 September 1991"));
		QCOMPARE(content(), QByteArray("1719829815\n1709301600\n"));

		// options and the help/about dialog
		QVERIFY(run("Options...", "ColumnsPlusPlusOptions", [](QDialog*) {}));
		QVERIFY(run("Help/About...", "ColumnsPlusPlusHelpAbout", [&](QDialog* d) {
			QVERIFY(at(d, "about") && at(d, "help"));
			d->reject();
		}));
	}

	// NppFTP: a small FTP server (plain and with TLS) and the system's sftp-server behind a fake ssh
	void nppFtp()
	{
		if (!loaded("NppFTP"))
			QSKIP("NppFTP not built");
		const QString plugin = QStringLiteral("NppFTP");
		const QString python = QStandardPaths::findExecutable(QStringLiteral("python3"));
		if (python.isEmpty())
			QSKIP("no python3");
		const QDir tmp(_tmp.path());
		QVERIFY(tmp.mkpath(QStringLiteral("ftp/root/docs")) && tmp.mkpath(QStringLiteral("ftp/bin")) && tmp.mkpath(QStringLiteral("ftp/cache")));
		const QString root = tmp.filePath(QStringLiteral("ftp/root"));
		const auto readRoot = [&](const char* name) {
			QFile f(root + QLatin1Char('/') + QString::fromUtf8(name));
			return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<missing>");
		};
		writeFile(QStringLiteral("ftp/root/docs/one.txt"), "first line\nsecond line\n");
		writeFile(QString::fromUtf8("ftp/root/docs/a \xC3\xA9 b.txt"), "accent\n");
		QByteArray big;
		for (int i = 0; i < 200000; ++i)
			big += QByteArray::number(i) + '\n';
		writeFile(QStringLiteral("ftp/root/docs/big.bin"), big);
		const QString server = writeFile(QStringLiteral("ftp/server.py"), R"PY(
import os, socket, ssl, sys, threading, time
root, cert = os.path.realpath(sys.argv[1]), sys.argv[2]
ctx = None
if os.path.exists(cert):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert)
def serve(c):
    f = c.makefile('rb'); cwd = '/'; user = ''; ok = False; prot = False; listener = None; active = None; old = None
    def say(t): c.sendall((t + '\r\n').encode())
    def real(p):
        p = os.path.normpath(p if p.startswith('/') else cwd + '/' + p)
        return root + p
    def data(use):
        nonlocal listener, active
        if listener:
            listener.settimeout(10); d, _ = listener.accept(); listener.close(); listener = None
        else:
            d = socket.create_connection(active, 10); active = None
        if prot: d = ctx.wrap_socket(d, server_side=True)
        try: use(d)
        finally:
            if prot:
                try: d = d.unwrap()
                except OSError: pass
            d.close()
    say('220-Welcome\r\n220 ready')
    while True:
        l = f.readline()
        if not l: return
        cmd, _, a = l.decode().rstrip('\r\n').partition(' '); cmd = cmd.upper()
        try:
            if cmd == 'AUTH' and ctx: say('234 go'); c = ctx.wrap_socket(c, server_side=True); f = c.makefile('rb')
            elif cmd == 'USER': user = a; say('331 password')
            elif cmd == 'PASS':
                ok = user == 'me' and a == 's3cret'; say('230 in' if ok else '530 Login incorrect')
            elif not ok: say('530 log in first')
            elif cmd == 'FEAT': say('211-Features\r\n UTF8\r\n211 End')
            elif cmd in ('OPTS', 'TYPE', 'NOOP', 'PBSZ'): say('200 ok')
            elif cmd == 'PROT': prot = a == 'P'; say('200 ok')
            elif cmd == 'PWD': say('257 "%s" is current' % cwd)
            elif cmd == 'CWD':
                if os.path.isdir(real(a)): cwd = real(a)[len(root):] or '/'; say('250 ok')
                else: say('550 No such directory')
            elif cmd == 'PASV':
                listener = socket.create_server(('127.0.0.1', 0)); n = listener.getsockname()[1]
                say('227 Entering (10,9,8,7,%d,%d)' % (n >> 8, n & 255))
            elif cmd == 'PORT':
                q = [int(x) for x in a.split(',')]; active = ('.'.join(map(str, q[:4])), q[4] << 8 | q[5]); say('200 ok')
            elif cmd == 'LIST':
                say('150 here')
                def ls(d):
                    for n in sorted(os.listdir(real('.'))):
                        st = os.stat(real(n)); dr = os.path.isdir(real(n))
                        d.sendall(('%s   1 me   users %10d %s %s\r\n' % ('drwxr-xr-x' if dr else '-rw-r--r--', st.st_size, time.strftime('%b %d %H:%M', time.gmtime(st.st_mtime)), n)).encode())
                data(ls); say('226 done')
            elif cmd == 'SIZE': say('213 %d' % os.path.getsize(real(a)))
            elif cmd == 'RETR':
                b = open(real(a), 'rb').read(); say('150 here'); data(lambda d: d.sendall(b)); say('226 done')
            elif cmd == 'STOR':
                out = open(real(a), 'wb'); say('150 send')
                def take(d):
                    while True:
                        b = d.recv(65536)
                        if not b: break
                        out.write(b)
                data(take); out.close(); say('226 done')
            elif cmd == 'DELE': os.remove(real(a)); say('250 ok')
            elif cmd == 'MKD': os.mkdir(real(a)); say('257 ok')
            elif cmd == 'RMD': os.rmdir(real(a)); say('250 ok')
            elif cmd == 'RNFR': old = real(a); say('350 to?')
            elif cmd == 'RNTO': os.rename(old, real(a)); say('250 ok')
            elif cmd == 'SITE': _, m, p = a.split(' ', 2); os.chmod(real(p), int(m, 8)); say('200 ok')
            elif cmd == 'QUIT': say('221 bye'); return
            else: say('502 unknown')
        except OSError as e: say('550 ' + (e.strerror or 'error'))
s = socket.create_server(('127.0.0.1', 0))
print(s.getsockname()[1], flush=True)
threading.Thread(target=lambda: (sys.stdin.read(), os._exit(0)), daemon=True).start()  # ends with the test
def run(c):
    try: serve(c)
    except Exception as e: print('server:', repr(e), file=sys.stderr, flush=True)
    finally: c.close()
while True:
    c, _ = s.accept(); threading.Thread(target=run, args=(c,), daemon=True).start()
)PY");
		const QString cert = tmp.filePath(QStringLiteral("ftp/cert.pem"));
		QProcess::execute(QStringLiteral("sh"), { QStringLiteral("-c"), QStringLiteral("openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=localhost -keyout '%1' -out '%1.crt' 2>/dev/null && cat '%1.crt' >> '%1'").arg(cert) });
		const bool tls = QFileInfo(cert + QStringLiteral(".crt")).size() > 0 && QFile::exists(cert);
		QProcess ftp;
		ftp.setProcessChannelMode(QProcess::ForwardedErrorChannel);
		ftp.start(python, { server, root, tls ? cert : QStringLiteral("/none") });
		const auto stopServer = qScopeGuard([&] {
			ftp.kill();
			ftp.waitForFinished();
		});
		QVERIFY(ftp.waitForReadyRead(10000));
		const QByteArray port = ftp.readLine().trimmed();

		const QString config = QString::fromStdWString(NppParameters::getInstance().getUserPluginConfDir()) + QStringLiteral("/NppFTP");
		QVERIFY(QDir().mkpath(config));
		// the password is encrypted like NppFTP on Windows does; the cache path has backslashes
		const auto profile = [&](const char* name, const char* parent, int security, int connection, const char* dir) {
			return QStringLiteral("<Profile name=\"%1\" parent=\"%2\" hostname=\"localhost\" port=\"%3\" username=\"me\" password=\"@PASS@\" askPassword=\"0\" timeout=\"10\" noop=\"0\" "
								  "securityMode=\"%4\" transferMode=\"0\" connectionMode=\"%5\" dataPortMin=\"20000\" dataPortMax=\"21000\" listParams=\"\" initialDir=\"%6\" keyFile=\"\" passphrase=\"\" "
								  "useAgent=\"0\" acceptedMethods=\"1\"><Cache><Location localpath=\"%7\\%1\" externalpath=\"/\"/></Cache><FileTypes asciiTypes=\".asc\" binaryTypes=\"\"/></Profile>")
				.arg(QLatin1String(name), QLatin1String(parent), QString::fromLatin1(port)).arg(security).arg(connection).arg(QLatin1String(dir), tmp.filePath(QStringLiteral("ftp/cache")));
		};
		QFile xml(config + QStringLiteral("/NppFTP.xml"));
		QVERIFY(xml.open(QIODevice::WriteOnly));
		const QString sftpDir = root + QStringLiteral("/docs");
		xml.write((QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<NppFTP defaultCache=\"%CONFIGDIR%\\Cache\\%USERNAME%@%HOSTNAME%\" outputShown=\"0\" windowRatio=\"0.5\"><Profiles>")
			+ profile("plain", "", 0, 0, "/docs") + profile("secure", "group/inner", 1, 1, "") + profile("shell", "group", 3, 0, qPrintable(sftpDir)) + QStringLiteral("</Profiles></NppFTP>"))
				.replace(QLatin1String("@PASS@"), QLatin1String("1A883367E27D")).toUtf8());
		xml.close();

		pluginAction(plugin, QStringLiteral("Show NppFTP Window"))->trigger();
		auto* window = _npp->findChild<QWidget*>(QStringLiteral("NppFTPWindow"));
		QVERIFY(window && window->isVisible());
		auto* tree = window->findChild<QTreeWidget*>(QStringLiteral("NppFTPTree"));
		auto* connectButton = window->findChild<QToolButton*>(QStringLiteral("NppFTPConnect"));
		auto* output = _npp->findChild<QPlainTextEdit*>(QStringLiteral("NppFTPOutput"));
		QVERIFY(tree && connectButton && output && !output->isVisible());
		const auto item = [&](const QString& name) -> QTreeWidgetItem* {
			return tree->findItems(name, Qt::MatchExactly | Qt::MatchCaseSensitive | Qt::MatchRecursive).value(0);
		};
		const auto connected = [&](const char* first) { return QTest::qWaitFor([&] { return item(QString::fromUtf8(first)) != nullptr && !item(QStringLiteral("Profiles")); }, 15000); };
		const auto logged = [&](const QString& text) { return QTest::qWaitFor([&] { return output->toPlainText().contains(text); }, 15000); };
		const auto isOpen = [&](const QString& file) { return QTest::qWaitFor([&] { return currentPath() == file; }, 15000); };
		QCOMPARE(tree->topLevelItem(0)->childCount(), 2); // the folder and "plain"
		QVERIFY(item(QStringLiteral("inner")) && item(QStringLiteral("secure"))->parent() == item(QStringLiteral("inner")));

		// FTP, passive: listing, download into the cache, upload when saved
		tree->setCurrentItem(item(QStringLiteral("plain")));
		connectButton->click();
		QVERIFY2(connected("one.txt"), qPrintable(output->toPlainText()));
		QVERIFY(item(QString::fromUtf8("a \xC3\xA9 b.txt")));
		QVERIFY(item(QStringLiteral("one.txt"))->toolTip(0).contains(QLatin1String("Size: 23.0 Bytes")));
		QVERIFY(!output->toPlainText().contains(QLatin1String("s3cret")));
		emit tree->itemDoubleClicked(item(QStringLiteral("one.txt")), 0);
		const QString cached = tmp.filePath(QStringLiteral("ftp/cache/plain/docs/one.txt"));
		QVERIFY2(isOpen(cached), qPrintable(output->toPlainText()));
		QCOMPARE(text(), QStringLiteral("first line\nsecond line\n"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("changed here\n"));
		_npp->command(IDM_FILE_SAVE);
		QVERIFY(logged(QStringLiteral("Upload of /docs/one.txt succeeded.")));
		QCOMPARE(readRoot("docs/one.txt"), QByteArray("changed here\n"));
		_npp->command(IDM_FILE_CLOSE);

		// new folder, new file, rename, delete through the context menu
		const auto choose = [&](const QString& on, const QString& action, const QString& input = {}, bool yes = false) {
			QTimer::singleShot(0, this, [=, this] {
				auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
				QVERIFY(menu);
				for (QAction* a : menu->actions())
					if (a->text() == action)
					{
						if (!input.isEmpty())
							QTimer::singleShot(100, this, [input] {
								auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
								QVERIFY(d && d->objectName() == QLatin1String("NppFTPInput"));
								d->findChild<QLineEdit*>()->setText(input);
								d->accept();
							});
						if (yes)
							answerMessageBox(QMessageBox::Yes);
						menu->close();
						a->trigger();
						return;
					}
				menu->close();
				QFAIL(qPrintable(QStringLiteral("no menu item ") + action));
			});
			QVERIFY(item(on));
			emit tree->customContextMenuRequested(tree->visualItemRect(item(on)).center());
		};
		choose(QStringLiteral("docs"), QStringLiteral("Create new &directory"), QStringLiteral("fresh"));
		QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("fresh")), 15000);
		QVERIFY(QFileInfo(root + QStringLiteral("/docs/fresh")).isDir());
		choose(QStringLiteral("fresh"), QStringLiteral("&Create new file"), QStringLiteral("empty.asc"));
		QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("empty.asc")), 15000);
		QCOMPARE(readRoot("docs/fresh/empty.asc"), QByteArray());
		item(QStringLiteral("empty.asc"))->setText(0, QStringLiteral("notes.asc"));
		QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(root + QStringLiteral("/docs/fresh/notes.asc")), 15000);
		QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("notes.asc")) && !item(QStringLiteral("empty.asc")), 15000);

		// ASCII files have CR LF on the way
		const QString mine = writeFile(QStringLiteral("notes.asc"), "a\nb\n");
		open(mine);
		tree->setCurrentItem(item(QStringLiteral("fresh")));
		pluginAction(plugin, QStringLiteral("Upload Current File"))->trigger();
		QTRY_COMPARE_WITH_TIMEOUT(readRoot("docs/fresh/notes.asc"), QByteArray("a\r\nb\r\n"), 15000);
		_npp->command(IDM_FILE_CLOSE);
		QVERIFY(logged(QStringLiteral("Upload of /docs/fresh/notes.asc succeeded.")));
		QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("notes.asc"))->toolTip(0).contains(QLatin1String("6.0 Bytes")), 15000);
		choose(QStringLiteral("notes.asc"), QStringLiteral("Permissions"), QStringLiteral("600"));
		QTRY_COMPARE_WITH_TIMEOUT(QFile::permissions(root + QStringLiteral("/docs/fresh/notes.asc")) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions(), 15000);
		QTRY_VERIFY_WITH_TIMEOUT(output->toPlainText().contains(QLatin1String("Chmod")), 15000);
		QTest::qWait(300); // the refresh after it
		choose(QStringLiteral("notes.asc"), QStringLiteral("D&elete File"), {}, true);
		QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(root + QStringLiteral("/docs/fresh/notes.asc")), 15000);
		QTRY_VERIFY_WITH_TIMEOUT(!item(QStringLiteral("notes.asc")), 15000);
		connectButton->click();
		QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("Profiles")), 5000);

		// with TLS, active mode: the self-signed certificate is asked about once
		if (tls)
		{
			output->clear();
			QString message;
			answerMessageBox(QMessageBox::Yes, &message);
			tree->setCurrentItem(item(QStringLiteral("secure")));
			connectButton->click();
			QVERIFY2(connected("docs"), qPrintable(output->toPlainText()));
			QVERIFY(message.contains(QLatin1String("The certificate is invalid")) && message.contains(QLatin1String("SHA-256")));
			tree->expandItem(item(QStringLiteral("docs")));
			QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("big.bin")), 15000);
			emit tree->itemDoubleClicked(item(QStringLiteral("big.bin")), 0);
			QVERIFY2(isOpen(tmp.filePath(QStringLiteral("ftp/cache/secure/docs/big.bin"))), qPrintable(output->toPlainText().right(3000)));
			QCOMPARE(sci(SCI_GETLENGTH), LRESULT(big.size()));
			_npp->command(IDM_FILE_CLOSE);
			connectButton->click();
			QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("Profiles")), 5000);
			QFile certs(config + QStringLiteral("/Certificates.xml"));
			QVERIFY(certs.open(QIODevice::ReadOnly) && certs.readAll().contains("DER=\"30"));
		}

		// SFTP: ssh asks its questions through the plugin
		const QString sftpServer = QStringLiteral("/usr/lib/openssh/sftp-server");
		if (QFile::exists(sftpServer))
		{
			const QString ssh = writeFile(QStringLiteral("ftp/bin/ssh"), "#!/bin/sh\n"
				"[ \"$(\"$SSH_ASKPASS\" \"The authenticity of host 'localhost' can't be established.\nAre you sure you want to continue connecting (yes/no/[fingerprint])? \")\" = yes ] || exit 1\n"
				"if [ \"$(\"$SSH_ASKPASS\" \"me@localhost's password: \")\" != s3cret ]; then echo 'me@localhost: Permission denied (password).' >&2; exit 255; fi\n"
				"exec " + sftpServer.toUtf8() + "\n");
			QFile::setPermissions(ssh, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
			const QByteArray oldPath = qgetenv("PATH");
			qputenv("PATH", QFile::encodeName(QFileInfo(ssh).absolutePath()) + ":" + oldPath);
			const auto restore = qScopeGuard([&] { qputenv("PATH", oldPath); });
			// saving a cached file connects to its server; both connections ask (this ssh keeps no known_hosts)
			output->clear();
			const QString local = writeFile(QStringLiteral("shell.txt"), "over ssh\n");
			QVERIFY(QDir().mkpath(tmp.filePath(QStringLiteral("ftp/cache/shell")) + sftpDir));
			const QString cachedShell = tmp.filePath(QStringLiteral("ftp/cache/shell")) + sftpDir + QStringLiteral("/shell.txt");
			QVERIFY(QFile::copy(local, cachedShell));
			open(cachedShell);
			sci(SCI_APPENDTEXT, 5, reinterpret_cast<LPARAM>("more\n"));
			QStringList asked;
			QTimer answers;
			connect(&answers, &QTimer::timeout, this, [&] {
				if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
				{
					asked += box->text();
					box->button(QMessageBox::Yes)->click();
				}
			});
			answers.start(50);
			_npp->command(IDM_FILE_SAVE);
			QVERIFY2(connected("one.txt"), qPrintable(output->toPlainText()));
			QTRY_COMPARE_WITH_TIMEOUT(readRoot("docs/shell.txt"), QByteArray("over ssh\nmore\n"), 15000);
			_npp->command(IDM_FILE_CLOSE);
			QCOMPARE(asked.size(), 2);
			QVERIFY(asked[0].contains(QLatin1String("authenticity of host")));
			QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("shell.txt")), 15000);
			emit tree->itemDoubleClicked(item(QStringLiteral("big.bin")), 0);
			QVERIFY2(isOpen(tmp.filePath(QStringLiteral("ftp/cache/shell")) + sftpDir + QStringLiteral("/big.bin")), qPrintable(output->toPlainText()));
			QCOMPARE(sci(SCI_GETLENGTH), LRESULT(big.size()));
			_npp->command(IDM_FILE_CLOSE);
			choose(QStringLiteral("fresh"), QStringLiteral("D&elete directory"), {}, false);
			QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(root + QStringLiteral("/docs/fresh")), 15000);
			answers.stop();
			connectButton->click();
			QTRY_VERIFY_WITH_TIMEOUT(item(QStringLiteral("Profiles")), 5000);
		}

		// the dialogs write the original's file
		auto* settings = window->findChild<QToolButton*>(QStringLiteral("NppFTPSettingsButton"));
		QTimer::singleShot(0, this, [&] {
			auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			QVERIFY(d && d->objectName() == QLatin1String("NppFTPProfiles"));
			d->findChild<QListWidget*>(QStringLiteral("profiles"))->setCurrentRow(1);
			QCOMPARE(d->findChild<QLineEdit*>(QStringLiteral("password"))->text(), QStringLiteral("s3cret"));
			auto* type = d->findChild<QComboBox*>(QStringLiteral("connectionType"));
			QCOMPARE(type->currentIndex(), 1);
			d->findChild<QSpinBox*>(QStringLiteral("port"))->setValue(21);
			type->setCurrentIndex(2);
			emit type->activated(2);
			QCOMPARE(d->findChild<QSpinBox*>(QStringLiteral("port"))->value(), 990);
			d->accept();
		});
		tree->setCurrentItem(item(QStringLiteral("Profiles"))); // with a profile selected only that one is shown
		settings->menu()->actions().at(1)->trigger();
		QVERIFY(xml.open(QIODevice::ReadOnly));
		const QByteArray saved = xml.readAll();
		QVERIFY(saved.contains("port=\"990\"") && saved.contains("securityMode=\"2\"") && saved.contains("password=\"1A883367E27D\"") && !saved.contains("s3cret"));
		checkAbout(pluginAction(plugin, QStringLiteral("About NppFTP")), QStringLiteral("NppFTP"), QStringLiteral("NppFTP"), QStringLiteral("https://github.com/ashkulz/NppFTP"));
		pluginAction(plugin, QStringLiteral("Show NppFTP Window"))->trigger();
		QVERIFY(!window->isVisible());
	}

	void graphBuilder()
	{
		if (!loaded("GraphBuilder"))
			QSKIP("Graph Builder not built");
		const QString plugin = QStringLiteral("Graph Builder");
		newDocument("speed = 3;\ny = X ** 2 - 4;\ntext without a formula\n1;2\n2;4.1\n3;5.9\n4;8\n");
		sci(SCI_GOTOLINE, 1);
		pluginAction(plugin, plugin)->trigger();
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("GraphBuilderPanel"));
		QVERIFY(panel && panel->isVisible());
		auto* list = panel->findChild<QTreeWidget*>(QStringLiteral("GraphBuilderList"));
		auto* status = panel->findChild<QLabel*>(QStringLiteral("GraphBuilderStatus"));
		auto* field = panel->findChild<QLineEdit*>(QStringLiteral("GraphBuilderFormula"));
		auto* plot = panel->findChild<QWidget*>(QStringLiteral("GraphBuilderPlot"));
		const auto rows = [&] {
			QStringList r;
			for (int i = 0; i < list->topLevelItemCount(); ++i)
				r += list->topLevelItem(i)->text(0);
			return r.join(QLatin1Char('|'));
		};
		const auto act = [&](const char* name) { return panel->findChild<QAction*>(QString::fromLatin1(name)); };
		// the formula of the caret's line follows the caret in a slot of its own
		QTRY_COMPARE(rows(), QStringLiteral("Sin(X)|Cos(X) / 2|X ** 2 - 4"));
		QTRY_VERIFY(status->text().contains(QStringLiteral("points")));
		sci(SCI_GOTOLINE, 0);
		QTest::qWait(400);
		QCOMPARE(list->topLevelItemCount(), 3);

		// a selected table is shown while it is selected, Plot the selection keeps it
		sci(SCI_SETSEL, sci(SCI_POSITIONFROMLINE, 3), sci(SCI_GETLENGTH));
		QTRY_COMPARE(rows(), QStringLiteral("Sin(X)|Cos(X) / 2|series 1: 4 points"));
		pluginAction(plugin, QStringLiteral("Plot the selection"))->trigger();
		QCOMPARE(rows(), QStringLiteral("Sin(X)|Cos(X) / 2|series 1: 4 points"));
		sci(SCI_GOTOLINE, 0);
		QTest::qWait(400);
		QCOMPARE(list->topLevelItemCount(), 3);
		act("GraphBuilderLive")->trigger();

		// a fitted line
		bool fitted = false;
		QTimer::singleShot(0, panel, [&] {
			if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
			{
				for (QAction* a : menu->actions())
					if (a->text().startsWith(QStringLiteral("Line")))
					{
						fitted = true;
						a->trigger();
					}
				menu->close();
			}
		});
		emit list->itemClicked(list->topLevelItem(2), 1);
		QVERIFY(fitted);
		QCOMPARE(rows(), QStringLiteral("Sin(X)|Cos(X) / 2|1.98 * X + 0.05|series 1: 4 points"));
		QVERIFY(panel->findChild<QLabel*>(QStringLiteral("GraphBuilderFitNote"))->text().contains(QStringLiteral("R^2 = 0.99")));
		act("GraphBuilderUndo")->trigger();
		QCOMPARE(list->topLevelItemCount(), 3);
		act("GraphBuilderClear")->trigger();
		QCOMPARE(list->topLevelItemCount(), 0);

		// typed formulas, an error, tracing
		const auto type = [&](const char* s) {
			field->setText(QString::fromLatin1(s));
			QTest::keyClick(field, Qt::Key_Return);
		};
		type("foo(x)");
		QTRY_VERIFY2(status->text().contains(QStringLiteral("not known: foo")), qPrintable(status->text()));
		act("GraphBuilderClear")->trigger();
		type("x ^ 2");
		QTRY_VERIFY(status->text().startsWith(QStringLiteral("^ is not a power")));
		act("GraphBuilderClear")->trigger();
		type("x ** 2 - 4");
		type("1 / x");
		QTRY_VERIFY(status->text().contains(QStringLiteral("points")));
		QTest::mouseMove(plot, QPoint(plot->width() / 2 + 40, plot->height() / 2));
		QMouseEvent move(QEvent::MouseMove, QPointF(plot->width() * 0.6, 10), plot->mapToGlobal(QPointF(plot->width() * 0.6, 10)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(plot, &move);
		QVERIFY(std::abs(list->topLevelItem(0)->text(1).toDouble() - 0) < 0.2); // x = 2
		QVERIFY(std::abs(list->topLevelItem(1)->text(1).toDouble() - 0.5) < 0.02);
		if (qEnvironmentVariableIsSet("NPLX_SHOTS"))
			_npp->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/gb1.png"));

		// the report page and the one in a new tab, with the Markdown language
		act("GraphBuilderReport")->trigger();
		const QString page = panel->findChild<QTextBrowser*>(QStringLiteral("GraphBuilderReportView"))->toPlainText();
		QVERIFY(page.contains(QStringLiteral("-2; 2")) && page.contains(QStringLiteral("minimum")));
		if (qEnvironmentVariableIsSet("NPLX_SHOTS"))
			panel->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/gb2.png"));
		act("GraphBuilderReport")->trigger();
		act("GraphBuilderToTab")->trigger();
		const QString md = text();
		QVERIFY(md.startsWith(QStringLiteral("# Graph\n\nCartesian coordinates, X from -10 to 10")));
		QVERIFY(md.contains(QStringLiteral("## x ** 2 - 4\n\n| fact | value |\n| --- | --- |\n| Roots | -2; 2 |\n| Domain breaks | none |\n| Curve pieces | 1 |\n| Monotonicity | -10 .. 0 down; 0 .. 10 up |")));
		QVERIFY(md.contains(QStringLiteral("| Domain breaks | 0 |\n| Curve pieces | 2 |")));
		QVERIFY(md.contains(QStringLiteral("| A | -1.860806 | -0.537402 | x ** 2 - 4 and 1 / x |")));
		QVERIFY(md.contains(QStringLiteral("| minimum | 0 | -4 |")) && md.contains(QStringLiteral("<svg viewBox=\"0 0 640 360\"")));
		QCOMPARE(_npp->getCurrentBuffer()->getLangType(), L_USER);

		// polar coordinates have their own formulas; a link carries the state; a bookmark brings it back
		act("GraphBuilderCopy")->trigger();
		const QString link = QApplication::clipboard()->text();
		QVERIFY(link.contains(QStringLiteral("#s=1.")));
		auto* mark = panel->findChild<QToolButton*>(QStringLiteral("GraphBuilderMark1"));
		mark->click();
		panel->findChild<QToolButton*>(QStringLiteral("GraphBuilderPolar"))->click();
		QCOMPARE(rows(), QStringLiteral("Sin(X)|Cos(X) / 2"));
		mark->click();
		QCOMPARE(rows(), QStringLiteral("x ** 2 - 4|1 / x"));
		act("GraphBuilderClear")->trigger();
		QApplication::clipboard()->setText(link);
		act("GraphBuilderPaste")->trigger();
		QCOMPARE(rows(), QStringLiteral("x ** 2 - 4|1 / x"));

		act("GraphBuilderSettingsAction")->trigger();
		auto* settings = _npp->findChild<QDialog*>(QStringLiteral("GraphBuilderSettings"));
		QVERIFY(settings);
		auto* width = settings->findChild<QLineEdit*>(QStringLiteral("maxX"));
		QCOMPARE(width->text(), QStringLiteral("20"));
		width->setText(QStringLiteral("8"));
		emit width->editingFinished();
		if (qEnvironmentVariableIsSet("NPLX_SHOTS"))
			settings->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/gb3.png"));
		settings->close();
		act("GraphBuilderToCaret")->trigger();
		QVERIFY(text().contains(QStringLiteral("X from -4 to 4")));
		act("GraphBuilderFit")->trigger();

		act("GraphBuilderSyntax")->trigger();
		auto* reference = _npp->findChild<QDialog*>(QStringLiteral("GraphBuilderReference"));
		QVERIFY(reference);
		reference->findChild<QLineEdit*>(QStringLiteral("GraphBuilderReferenceFind"))->setText(QStringLiteral("root"));
		QVERIFY(reference->findChild<QTextBrowser*>()->toPlainText().contains(QStringLiteral("Square root")));
		reference->close();

		// a loop without an end stops by itself, and closing does not wait for it
		type("while(1 = 1, x)");
		QVERIFY(!checkAbout(pluginAction(plugin, QStringLiteral("About")), QStringLiteral("GraphBuilder"), QStringLiteral("Graph Builder"), QStringLiteral("https://github.com/pisarev/graphbuilder-npp")).isEmpty());
		QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("points")) || status->text().contains(QStringLiteral("time")), 9000);
		act("GraphBuilderClear")->trigger();
		QWidget* dock = panel->parentWidget();
		while (dock && !qobject_cast<QDockWidget*>(dock))
			dock = dock->parentWidget();
		if (dock)
			dock->hide();
	}

	void pythonScript()
	{
		const auto indicators = _npp->pluginsManager()->swapIndicatorsForTests(); // the other ports took them all
		if (!loaded("PythonScript"))
			QSKIP("Python Script not built");
		tidyWindow();
		const QString plugin = QStringLiteral("Python Script");
		const QString config = QString::fromStdWString(NppParameters::getInstance().getUserPluginConfDir()) + QStringLiteral("/PythonScript");
		const auto run = [&](const QString& name) { // a script of the menu
			auto* menu = _npp->findChild<QMenu*>(QStringLiteral("PythonScriptScripts"));
			for (QAction* a : menu ? menu->actions() : QList<QAction*>())
				if (a->text() == name)
				{
					a->trigger();
					return true;
				}
			return false;
		};
		const auto script = [&](const char* name, const QByteArray& code) {
			QDir().mkpath(config + QStringLiteral("/scripts"));
			QFile f(config + QStringLiteral("/scripts/") + QString::fromLatin1(name) + QStringLiteral(".py"));
			if (f.open(QIODevice::WriteOnly))
				f.write(code);
		};
		script("hello", "import sys\nfrom Npp import *\neditor.addText('sum %d' % sum(range(5)))\nprint('printed')\nprint(notepad.getPluginVersion())\n"
			"raise ValueError('wrong')\n");
		script("loop", "from Npp import *\neditor.setText('looping')\nwhile True:\n\tpass\n");
		script("dialogs", "from Npp import *\nr = notepad.messageBox('sure?', 'T', MESSAGEBOXFLAGS.YESNO)\n"
			"editor.setText('%s %r' % (r == MESSAGEBOXFLAGS.RESULTYES, notepad.prompt('name', 'title', 'default')))\n");

		const QString result = _tmp.filePath(QStringLiteral("pythonscript.txt"));
		qputenv("NPLX_PYTHONSCRIPT_RESULT", result.toUtf8()); // before Python reads the environment

		// Python starts with the console
		newDocument("");
		QString message;
		answerMessageBox(QMessageBox::Ok, &message);
		pluginAction(plugin, QStringLiteral("Show Console"))->trigger();
		if (message.contains(QStringLiteral("not installed")))
			QSKIP("no libpython3");
		if (auto* t = findChild<QObject*>(QStringLiteral("answerMessageBox")))
			delete t;
		auto* panel = _npp->findChild<QWidget*>(QStringLiteral("PythonScriptConsole"));
		QVERIFY(panel && panel->isVisible());
		QVERIFY(pluginAction(plugin, QStringLiteral("Show Console"))->isChecked());
		auto* output = panel->findChild<ScintillaEditBase*>(QStringLiteral("output"));
		const auto printed = [&] {
			QByteArray b(output->send(SCI_GETLENGTH) + 1, '\0');
			output->send(SCI_GETTEXT, static_cast<uptr_t>(b.size()), reinterpret_cast<sptr_t>(b.data()));
			b.chop(1);
			return QString::fromUtf8(b);
		};
		QTRY_VERIFY2(printed().contains(QStringLiteral("Ready.")), qPrintable(printed()));
		auto* input = panel->findChild<QComboBox*>(QStringLiteral("input"));
		const auto type = [&](const char* line) {
			input->setEditText(QString::fromUtf8(line));
			QTest::keyClick(input->lineEdit(), Qt::Key_Return);
		};
		type("6 * 7");
		QTRY_VERIFY2(printed().endsWith(QStringLiteral(">>> 6 * 7\n42\n")), qPrintable(printed()));
		type("for i in range(2):");
		QTRY_COMPARE(panel->findChild<QLabel*>()->text(), QStringLiteral("..."));
		type("\tprint('n', i)");
		QTRY_VERIFY(panel->findChild<QPushButton*>(QStringLiteral("run"))->text() == QStringLiteral("Run"));
		type("");
		QTRY_VERIFY2(printed().endsWith(QStringLiteral("n 0\nn 1\n")), qPrintable(printed()));
		QTest::keyClick(input->lineEdit(), Qt::Key_Up);
		QCOMPARE(input->currentText(), QStringLiteral("\tprint('n', i)"));

		// a script of the user: its output, its error with the link to the line
		script("refresh", "");
		open(config + QStringLiteral("/scripts/refresh.py"));
		sci(SCI_ADDTEXT, 1, reinterpret_cast<LPARAM>("#"));
		_npp->command(IDM_FILE_SAVE); // saving a script refreshes the menu
		_npp->command(IDM_FILE_CLOSE);
		newDocument("");
		QVERIFY(run(QStringLiteral("hello")));
		QTRY_COMPARE(text(), QStringLiteral("sum 10"));
		QTRY_VERIFY2(printed().contains(QStringLiteral("printed\n3.0.27.0\n")), qPrintable(printed()));
		QTRY_VERIFY2(printed().endsWith(QStringLiteral("line 6, in <module>\n    raise ValueError('wrong')\nValueError: wrong\n")), qPrintable(printed()));
		if (const QByteArray shots = qgetenv("NPLX_SHOTS"); !shots.isEmpty())
			_npp->grab().save(QString::fromUtf8(shots) + QStringLiteral("/pythonscript.png"));
		QTRY_VERIFY(pluginAction(plugin, QStringLiteral("Run Previous Script (hello)")));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(""));
		QTRY_VERIFY(!pluginAction(plugin, QStringLiteral("Stop Script"))->isEnabled());
		pluginAction(plugin, QStringLiteral("Run Previous Script (hello)"))->trigger();
		QTRY_COMPARE(text(), QStringLiteral("sum 10"));

		// Stop Script, and a second script meanwhile
		QTRY_VERIFY(!pluginAction(plugin, QStringLiteral("Stop Script"))->isEnabled());
		QVERIFY(run(QStringLiteral("loop")));
		QTRY_COMPARE(text(), QStringLiteral("looping"));
		answerMessageBox(QMessageBox::Ok, &message);
		QVERIFY(run(QStringLiteral("hello")));
		QVERIFY2(message.startsWith(QStringLiteral("Another script is currently running")), qPrintable(message));
		pluginAction(plugin, QStringLiteral("Stop Script"))->trigger();
		QTRY_VERIFY(!pluginAction(plugin, QStringLiteral("Stop Script"))->isEnabled());
		QTRY_VERIFY(printed().trimmed().endsWith(QStringLiteral("KeyboardInterrupt")));

		// messageBox and prompt from a script's thread
		answerMessageBox(QMessageBox::Yes, &message);
		QTimer typed;
		connect(&typed, &QTimer::timeout, this, [] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->objectName() == QStringLiteral("PythonScriptPrompt") && w->isVisible())
				{
					w->findChild<QPlainTextEdit*>()->setPlainText(QStringLiteral("two\nlines"));
					static_cast<QDialog*>(w)->accept();
				}
		});
		typed.start(20);
		QVERIFY(run(QStringLiteral("dialogs")));
		QTRY_COMPARE(text(), QStringLiteral("True 'two\\nlines'"));
		QCOMPARE(message, QStringLiteral("sure?"));
		typed.stop();

		// upstream's own tests
		script("run_tests", "import runpy\nrunpy.run_path(r'" NPLX_TEST_SOURCE_DATA_DIR "/../PluginsNotePadLX/ported/PythonScript/tests/run_tests.py', run_name='tests')\n");
		open(config + QStringLiteral("/scripts/refresh.py"));
		sci(SCI_ADDTEXT, 1, reinterpret_cast<LPARAM>("#"));
		_npp->command(IDM_FILE_SAVE);
		_npp->command(IDM_FILE_CLOSE);
		QTRY_VERIFY(!pluginAction(plugin, QStringLiteral("Stop Script"))->isEnabled());
		QVERIFY(run(QStringLiteral("run_tests")));
		QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(result), 60000);
		QFile f(result);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray report = f.readAll();
		QVERIFY2(report.contains("errors 0, failures 0"), report.constData());

		// the configuration: a script becomes a menu item
		QTimer::singleShot(0, this, [&] {
			auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			if (!d)
				return;
			auto* tree = d->findChild<QTreeWidget*>(QStringLiteral("scripts"));
			tree->setCurrentItem(tree->findItems(QStringLiteral("hello.py"), Qt::MatchExactly).value(0));
			d->findChild<QPushButton*>(QStringLiteral("menuAdd"))->click();
			d->findChild<QPushButton*>(QStringLiteral("toolbarAdd"))->click();
			if (const QByteArray shots = qgetenv("NPLX_SHOTS"); !shots.isEmpty())
				d->grab().save(QString::fromUtf8(shots) + QStringLiteral("/pythonscript-config.png"));
			d->accept();
		});
		pluginAction(plugin, QStringLiteral("Configuration..."))->trigger();
		QVERIFY(pluginAction(plugin, QStringLiteral("hello")));
		const QByteArray cnf = readConfig(QStringLiteral("PythonScriptStartup.cnf"));
		QVERIFY2(cnf.startsWith("ITEM/hello.py\nTOOLBAR/hello.py/\nSETTING/ADDEXTRALINETOOUTPUT/0\n"), cnf.constData());

		// the documentation of a method
		newDocument("notepad.getFiles()");
		sci(SCI_GOTOPOS, 12);
		pluginAction(plugin, QStringLiteral("Context-Help"))->trigger();
		QVERIFY(currentPath().endsWith(QStringLiteral("/notepad.rst")));
		QByteArray line(200, '\0');
		sci(SCI_GETCURLINE, 200, reinterpret_cast<LPARAM>(line.data()));
		QVERIFY2(line.startsWith(".. method:: notepad.getFiles()"), line.constData());
		_npp->command(IDM_FILE_CLOSE);

		QVERIFY(!checkAbout(pluginAction(plugin, QStringLiteral("About")), QStringLiteral("PythonScript"), QStringLiteral("PythonScript"),
			QStringLiteral("https://github.com/bruderstein/PythonScript")).isEmpty());
		pluginAction(plugin, QStringLiteral("Show Console"))->trigger();
		QVERIFY(!panel->isVisible());
		_npp->pluginsManager()->swapIndicatorsForTests(indicators);
	}

	void multiReplace()
	{
		const auto indicators = _npp->pluginsManager()->swapIndicatorsForTests(); // the other ports took them all
		if (!loaded("MultiReplace"))
			QSKIP("MultiReplace not built");
		const QString plugin = QStringLiteral("MultiReplace");
		newDocument("apple pear apple\nApple plum\n");
		pluginAction(plugin, QStringLiteral("&MultiReplace..."))->trigger();
		QWidget* panel = nullptr;
		QTRY_VERIFY((panel = _npp->findChild<QWidget*>(QStringLiteral("MultiReplace"))) && panel->isVisible());
		const auto ctl = [&](int id) { return panel->findChild<QWidget*>(QStringLiteral("mr%1").arg(id)); };
		const auto button = [&](int id) { return qobject_cast<QAbstractButton*>(ctl(id)); };
		const auto combo = [&](int id) { return qobject_cast<QComboBox*>(ctl(id)); };
		const auto shot = [&](const char* name) {
			QTest::qWait(100);
			if (!qEnvironmentVariableIsEmpty("NPLX_SHOTS"))
				panel->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/multireplace-%1.png").arg(QString::fromLatin1(name)));
		};
		shot("start");
		auto* list = qobject_cast<QTreeView*>(ctl(5502));
		QVERIFY(list && combo(5001) && combo(5002) && button(5004) && button(5006));

		// two entries of the list, applied one after the other
		const auto add = [&](const char* find, const char* replace) {
			combo(5001)->setEditText(QString::fromUtf8(find));
			combo(5002)->setEditText(QString::fromUtf8(replace));
			button(5004)->click();
		};
		add("apple", "pear");
		add("pear", "fig");
		QCOMPARE(list->model()->rowCount(), 2);
		shot("list");
		button(5006)->click();
		QTRY_COMPARE(text(), QStringLiteral("fig fig fig\nfig plum\n"));
		shot("replaced");

		const auto check = [&](int id, bool on) { if (button(id)->isChecked() != on) button(id)->click(); };
		const auto fill = [&](const char* find, const char* replace) {
			combo(5001)->setEditText(QString::fromUtf8(find));
			combo(5002)->setEditText(QString::fromUtf8(replace));
		};
		// a menu or a dialog that opens during a click
		const auto popup = [&](const QString& item) {
			QTimer::singleShot(50, qApp, [item] {
				auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
				if (!menu)
					return;
				QAction* hit = nullptr;
				for (QAction* a : menu->actions())
					if (!hit && a->text().remove(QLatin1Char('&')).startsWith(item))
						hit = a;
				if (hit)
					menu->setActiveAction(hit), QTest::keyClick(menu, Qt::Key_Return);
				else
				{
					qWarning() << "no item" << item;
					menu->close();
				}
			});
		};

		const auto onModal = [&](const QString& name, const std::function<void(QWidget*)>& step) {
			auto* timer = new QTimer(panel);
			QObject::connect(timer, &QTimer::timeout, timer, [timer, name, step] {
				QWidget* w = QApplication::activeModalWidget();
				if (!w || w->objectName() != name)
					return;
				timer->deleteLater();
				timer->stop();
				step(w);
			});
			timer->start(20);
		};

		// the list off: single replacements, formulas of both engines
		button(5040)->click();
		shot("nolist");
		newDocument("a1 b2 c3\n");
		fill("(\\d)", "set(CAP1 * 10)");
		check(5303, true);
		QVERIFY(!button(5301)->isChecked());
		check(5202, true);
		button(5006)->click();
		QTRY_COMPARE(text(), QStringLiteral("a10 b20 c30\n"));
		popup(QStringLiteral("ExprTk"));
		QTest::mouseClick(ctl(5207), Qt::LeftButton);
		QTest::qWait(150);
		fill("\\d+", "(?=hit / 10 + 1)");
		button(5006)->click();
		QTest::qWait(50);
		QCOMPARE(text(), QStringLiteral("a2 b3 c4\n"));
		check(5202, false);

		// Find All: the results in their dock, F4 goes through them
		newDocument("one two\nthree two\ntwo\n");
		fill("two", "2");
		check(5301, true);
		button(5011)->click();
		QTest::qWait(200);
		shot("findall");
		if (!qEnvironmentVariableIsEmpty("NPLX_SHOTS"))
			_npp->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/multireplace-results.png"));
		pluginAction(plugin, QStringLiteral("Next Search Result"))->trigger();
		QTest::qWait(100);
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 4);
		pluginAction(plugin, QStringLiteral("Next Search Result"))->trigger();
		QTRY_COMPARE(sci(SCI_GETSELECTIONSTART), 14);

		// CSV: sort by the second column, Flow Tabs, delete a column
		newDocument("k,v\nb,2\na,10\nc,1\n");
		check(5453, true);
		qobject_cast<QLineEdit*>(ctl(5462))->setText(QStringLiteral("2"));
		button(5455)->click();
		QTRY_COMPARE(text(), QStringLiteral("k,v\nc,1\nb,2\na,10\n"));
		button(5459)->click();
		QTest::qWait(100);
		if (!qEnvironmentVariableIsEmpty("NPLX_SHOTS"))
			_npp->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/multireplace-csv.png"));
		shot("csv");
		// Flow Tabs: padding in the view, none in a saved copy
		onModal(QStringLiteral("MultiReplaceFlowTabsIntro"), [&](QWidget* w) {
			if (!qEnvironmentVariableIsEmpty("NPLX_SHOTS"))
				w->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/multireplace-intro.png"));
			qobject_cast<QMessageBox*>(w)->defaultButton()->click();
		});
		button(5460)->click();
		QTRY_COMPARE(text(), QStringLiteral("k\t,v\nc\t,  1\nb\t,  2\na\t, 10\n"));
		button(5460)->click();
		QTRY_COMPARE(text(), QStringLiteral("k,v\nc,1\nb,2\na,10\n"));

		// marked replacements: the next one, revert
		newDocument("cat dog cat\n");
		check(5451, true);
		QAction* mark = pluginAction(plugin, QStringLiteral("Mark Replacements"));
		if (!mark->isChecked())
			mark->trigger();
		fill("cat", "bird");
		button(5006)->click();
		QTRY_COMPARE(text(), QStringLiteral("bird dog bird\n"));
		sci(SCI_GOTOPOS, 0);
		pluginAction(plugin, QStringLiteral("Next Replacement"))->trigger();
		QTRY_COMPARE(sci(SCI_GETSELECTIONEND), 4);
		// the context menu of the editor has the commands on a mark
		QStringList first;
		QTimer::singleShot(100, qApp, [&first] {
			auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
			if (!menu)
				return;
			for (QAction* a : menu->actions().first(5))
				first += a->text().section(QLatin1Char('\t'), 0, 0);
			menu->close();
		});
		auto* area = qobject_cast<QAbstractScrollArea*>(view())->viewport();
		QContextMenuEvent ask(QContextMenuEvent::Keyboard, QPoint(5, 5), area->mapToGlobal(QPoint(5, 5)));
		QApplication::sendEvent(area, &ask);
		QTRY_VERIFY(!first.isEmpty());
		QCOMPARE(first.join(QLatin1Char('|')), QStringLiteral("Next Replacement|Previous Replacement|Revert Replacement|Go to List Entry|"));
		pluginAction(plugin, QStringLiteral("Revert Replacement"))->trigger();
		QTRY_COMPARE(text(), QStringLiteral("cat dog bird\n"));

		// the list again: a cell edited in place, saved and loaded
		button(5040)->click();
		QTest::qWait(50);
		QCOMPARE(list->model()->rowCount(), 2);
		const auto cellAt = [&](int row, int col) {
			return QPoint(list->header()->sectionViewportPosition(col) + 10, list->visualRect(list->model()->index(row, 0)).center().y());
		};
		int findCol = -1;
		for (int c = 0; c < list->model()->columnCount(); ++c)
			if (list->model()->headerData(c, Qt::Horizontal).toString().startsWith(QStringLiteral("Find ")) || list->model()->headerData(c, Qt::Horizontal).toString() == QStringLiteral("Find"))
				findCol = c;
		QVERIFY(findCol >= 0);
		QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, cellAt(0, findCol));
		QTest::mouseDClick(list->viewport(), Qt::LeftButton, {}, cellAt(0, findCol));
		QTest::qWait(100);
		shot("edit");
		auto* edit = list->findChild<QPlainTextEdit*>();
		QVERIFY(edit);
		QTest::keyClicks(edit, QStringLiteral("cherry"));
		QTest::keyClick(edit, Qt::Key_Tab);
		QTRY_VERIFY(!list->findChild<QPlainTextEdit*>());
		QCOMPARE(list->model()->index(0, findCol).data().toString(), QStringLiteral("cherry"));

		const QString saved = _tmp.filePath(QStringLiteral("mylist.mrl"));
		onModal(QStringLiteral("MultiReplaceFile"), [&](QWidget* w) {
			w->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(saved);
			QMetaObject::invokeMethod(w, "accept");
		});
		button(5023)->click();
		QTest::qWait(100);
		QFile f(saved);
		QVERIFY(f.open(QIODevice::ReadOnly));
		QVERIFY(f.readAll().contains("\n1,\"cherry\",\"pear\",0,0,0,0,0,"));
		shot("saved");
		// loaded into a tab of its own
		onModal(QStringLiteral("MultiReplaceFile"), [&](QWidget* w) {
			w->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QStringLiteral(NPLX_TEST_SOURCE_DATA_DIR "/../PluginsNotePadLX/ported/MultiReplace/samples/MultiReplace_Lists/01_Replace_Words.mrl"));
			QMetaObject::invokeMethod(w, "accept");
		});
		button(5020)->click();
		QTest::qWait(150);
		shot("loaded");
		QCOMPARE(list->model()->rowCount(), 9);

		// the settings
		pluginAction(plugin, QStringLiteral("&Settings..."))->trigger();
		auto* cfg = _npp->findChild<QWidget*>(QStringLiteral("MultiReplaceSettings"));
		QVERIFY(cfg && cfg->isVisible());
		auto* pages = cfg->findChild<QListWidget*>();
		QVERIFY(pages);
		QCOMPARE(pages->count(), 6);
		for (int i = 0; i < pages->count(); ++i)
		{
			pages->setCurrentRow(i);
			QTest::qWait(60);
			if (!qEnvironmentVariableIsEmpty("NPLX_SHOTS"))
				cfg->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/multireplace-cfg%1.png").arg(i));
		}
		cfg->close();

		// Replace in Files
		QDir().mkpath(_tmp.filePath(QStringLiteral("mrfiles/sub")));
		for (const char* n : { "mrfiles/a.txt", "mrfiles/sub/b.txt", "mrfiles/c.log" })
		{
			QFile o(_tmp.filePath(QString::fromLatin1(n)));
			QVERIFY(o.open(QIODevice::WriteOnly));
			o.write("cat and cat\n");
		}
		button(5040)->click();
		popup(QStringLiteral("Replace All in Files"));
		QTest::mouseClick(button(5006), Qt::LeftButton, {}, QPoint(button(5006)->width() - 5, 8));
		QTest::qWait(150);
		shot("files");
		combo(5470)->setEditText(QStringLiteral("*.txt"));
		combo(5474)->setEditText(_tmp.filePath(QStringLiteral("mrfiles")));
		check(5476, true);
		fill("cat", "dog");
		QStringList questions;
		QTimer answer;
		QObject::connect(&answer, &QTimer::timeout, &answer, [&questions] {
			auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
			if (!box)
				return;
			questions += box->text();
			for (QAbstractButton* b : box->buttons())
				if (const auto r = box->standardButton(b); r == QMessageBox::Yes || r == QMessageBox::Ok)
					return b->click();
			box->buttons().constFirst()->click();
		});
		answer.start(50);
		button(5006)->click();
		QTest::qWait(300);
		const auto content = [&](const char* n) {
			QFile o(_tmp.filePath(QString::fromLatin1(n)));
			return o.open(QIODevice::ReadOnly) ? QString::fromUtf8(o.readAll()) : QString();
		};
		QVERIFY(questions.value(0).startsWith(QStringLiteral("Do you want to perform replacements in 2 files?")));
		QTRY_COMPARE(content("mrfiles/a.txt"), QStringLiteral("dog and dog\n"));
		QCOMPARE(content("mrfiles/sub/b.txt"), QStringLiteral("dog and dog\n"));
		QCOMPARE(content("mrfiles/c.log"), QStringLiteral("cat and cat\n"));

		// the debug window of the formulas
		popup(QStringLiteral("Debug Mode"));
		QTest::mouseClick(button(5006), Qt::LeftButton, {}, QPoint(button(5006)->width() - 5, 8));
		popup(QStringLiteral("Replace All"));
		QTest::mouseClick(button(5006), Qt::LeftButton, {}, QPoint(button(5006)->width() - 5, 8));
		newDocument("7 8 9\n");
		fill("(\\d)", "set(CAP1 + 1)");
		check(5303, true);
		check(5202, true);
		popup(QStringLiteral("Lua"));
		QTest::mouseClick(ctl(5207), Qt::LeftButton);
		QTest::qWait(150);
		int steps = 0;
		QTimer next;
		QObject::connect(&next, &QTimer::timeout, &next, [&steps] {
			for (QWidget* w : QApplication::topLevelWidgets())
				if (w->isVisible() && w->objectName() != QStringLiteral("MultiReplace") && w->objectName().startsWith(QStringLiteral("MultiReplace")) && w->findChild<QWidget*>(QStringLiteral("mr5")))
				{
					if (!steps++ && !qEnvironmentVariableIsEmpty("NPLX_SHOTS"))
						w->grab().save(qEnvironmentVariable("NPLX_SHOTS") + QStringLiteral("/multireplace-debug.png"));
					if (steps < 3)
						w->findChild<QAbstractButton*>(QStringLiteral("mr2"))->click();
					else
						w->findChild<QAbstractButton*>(QStringLiteral("mr5"))->click(); // the rest of the run without it
					return;
				}
		});
		next.start(80);
		button(5006)->click();
		QTest::qWait(300);
		QCOMPARE(text(), QStringLiteral("8 9 10\n"));
		QCOMPARE(steps, 3);
		next.stop();
		answer.stop();
		popup(QStringLiteral("Debug Mode"));
		QTest::mouseClick(button(5006), Qt::LeftButton, {}, QPoint(button(5006)->width() - 5, 8));
		check(5202, false);

		QVERIFY(!checkAbout(pluginAction(plugin, QStringLiteral("&About")), plugin, plugin, QStringLiteral("https://github.com/daddel80/notepadpp-multireplace")).isEmpty());

		// Tandem mode puts the panel at an edge of the main window; the same command closes the panel
		const QRect whole = _npp->geometry();
		_npp->setGeometry(10, 10, 760, 480);
		pluginAction(plugin, QStringLiteral("&Tandem Mode"))->trigger();
		QVERIFY(pluginAction(plugin, QStringLiteral("&Tandem Mode"))->isChecked());
		panel->move(_npp->x() + 6, _npp->frameGeometry().bottom() + 8); // near the edge: it docks there
		QTest::qWait(300);
		QTRY_COMPARE(panel->frameGeometry().top(), _npp->frameGeometry().bottom() + 1);
		_npp->move(20, 5);
		QTest::qWait(300);
		QTRY_COMPARE(panel->frameGeometry().top(), _npp->frameGeometry().bottom() + 1);
		pluginAction(plugin, QStringLiteral("&Tandem Mode"))->trigger();
		pluginAction(plugin, QStringLiteral("&MultiReplace..."))->trigger();
		QVERIFY(!panel->isVisible());
		_npp->setGeometry(whole);
		_npp->pluginsManager()->swapIndicatorsForTests(indicators);
	}

	void calcStudio()
	{
		if (!loaded("CalcStudioEPM"))
			QSKIP("CalcStudioEPM not built");
		const QString plugin = QStringLiteral("CalcStudio for Oracle EPM");
		const QString python = QStandardPaths::findExecutable(QStringLiteral("python3"));
		if (python.isEmpty() || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
			QSKIP("no python3 or openssl");
		const auto indicators = _npp->pluginsManager()->swapIndicatorsForTests();
		const auto giveBack = qScopeGuard([&] { _npp->pluginsManager()->swapIndicatorsForTests(indicators); });
		const QDir tmp(_tmp.path());
		QVERIFY(tmp.mkpath(QStringLiteral("epm/server")) && tmp.mkpath(QStringLiteral("epm/local")));
		const QString served = tmp.filePath(QStringLiteral("epm/server")), local = tmp.filePath(QStringLiteral("epm/local"));

		// a small EPM Cloud: jobs, snapshots (upstream's demo export), variables and dimensions
		const QString script = writeFile(QStringLiteral("epm/server.py"), R"PY(
import base64, http.server, io, json, os, ssl, sys, threading, urllib.parse, zipfile
fixture, out, cert = sys.argv[1:4]
polls = {}
snapshot = io.BytesIO()
with zipfile.ZipFile(snapshot, 'w', zipfile.ZIP_DEFLATED) as z:
    for d, _, files in os.walk(fixture):
        for f in files:
            p = os.path.join(d, f); z.write(p, os.path.relpath(p, fixture))
dims = {
  'Account': {'name': 'Account', 'children': [{'name': 'Revenue', 'alias': 'Total Sales', 'UDA': ['Flow'], 'children': [{'name': 'Units'}, {'name': 'Price'}]}, {'name': 'Statistics'}]},
  'Entity': {'name': 'Entity', 'children': [{'name': 'North'}, {'name': 'South', 'alias': 'Southern region'}]}}
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a): pass
    def answer(self, o, code=200):
        b = o if isinstance(o, bytes) else json.dumps(o).encode()
        self.send_response(code); self.send_header('Content-Length', str(len(b))); self.end_headers(); self.wfile.write(b)
    def job(self, id): return {'status': -1, 'links': [{'rel': 'Job Status', 'action': 'GET', 'href': f'{base}/interop/rest/v2/status/jobs/{id}'}]}
    def handle_one(self):
        body = self.rfile.read(int(self.headers.get('Content-Length') or 0))
        path = urllib.parse.unquote(self.path)
        with open(out + '/requests.txt', 'a') as f: f.write(f'{self.command} {path} {body.decode("utf-8", "replace") if self.command != "PATCH" else len(body)}\n')
        if self.headers.get('Authorization') != 'Basic ' + base64.b64encode('demo.user:p\u00e4ss'.encode()).decode(): return self.answer({'message': 'Unauthorized'}, 401)
        o = json.loads(body) if body and self.command != 'PATCH' else {}
        app = '/HyperionPlanning/rest/v3/applications/EPBCS'
        if path == app: return self.answer({'name': 'EPBCS'})
        if path.startswith(app + '/'):
            p = path[len(app) + 1:].split('?')[0]
            if p == 'substitutionvariables': return self.answer({'items': [{'name': 'PlanYr1', 'value': 'FY26', 'planType': 'ALL'}]})
            if p == 'uservariables': return self.answer({'items': [{'name': 'MyEntity', 'dimension': 'Entity'}]})
            if p == 'plantypes': return self.answer({'items': [{'cubeName': 'Plan1'}]})
            if p == 'plantypes/Plan1/dimensions': return self.answer({'items': [{'name': 'Account', 'dimType': 'Account', 'density': 'Dense'}, {'name': 'Entity', 'dimType': 'Entity', 'density': 'Sparse'}]})
            if p.startswith('plantypes/Plan1/dimensions/'): return self.answer(dims[p.rsplit('/', 1)[1]])
            if p == 'jobs': return self.answer({'jobId': 77, 'status': -1, 'descriptiveStatus': 'Processing'})
            if p == 'jobs/77': return self.answer({'jobId': 77, 'status': 0, 'descriptiveStatus': 'Completed', 'details': 'Log messages :\nhello from EPM'})
        if path == '/interop/rest/v2/migration/artifactupdates':
            try: items = json.load(open(out + '/updates.json'))
            except OSError: items = []
            return self.answer({'status': 0, 'items': items})
        if path == '/interop/rest/v2/migration/categories/artifacts/export': return self.answer(self.job(1))
        if path == '/interop/rest/v2/snapshots/import': return self.answer(self.job(2))
        if path == '/interop/rest/v2/files/download': return self.answer(self.job(3))
        if path == '/interop/rest/v2/files/upload': return self.answer({'status': 0, 'jobId': 9, 'links': [{'rel': 'chunk', 'action': 'PATCH', 'href': base + path + '/9'}]})
        if path == '/interop/rest/v2/files/upload/9':
            open(out + '/deployed.zip', 'wb').write(body); return self.answer({'status': 0})
        if path == '/interop/rest/v2/files/upload/9/complete': return self.answer({'jobId': 4, 'status': -1})
        if path.startswith('/interop/rest/v2/status/jobs/'):
            id = path.rsplit('/', 1)[1]; polls[id] = polls.get(id, 0) + 1
            if polls[id] % 2: return self.answer({'status': -1})
            return self.answer({'status': 0, 'links': [{'rel': 'Download link', 'action': 'GET', 'href': base + '/interop/rest/v2/files/zip'}] if id == '3' else []})
        if path == '/interop/rest/v2/files/zip': return self.answer(snapshot.getvalue())
        if path == '/interop/rest/v2/files/delete': return self.answer({'status': 0})
        self.answer({'message': 'no ' + path}, 404)
    do_GET = do_POST = do_PATCH = do_DELETE = handle_one
s = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H); s.daemon_threads = True
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(cert)
s.socket = ctx.wrap_socket(s.socket, server_side=True)
base = f'https://localhost:{s.server_address[1]}'
print(base, flush=True)
threading.Thread(target=lambda: (sys.stdin.read(), os._exit(0)), daemon=True).start()  # ends with the test
s.serve_forever()
)PY");
		const QString cert = tmp.filePath(QStringLiteral("epm/cert.pem"));
		QCOMPARE(QProcess::execute(QStringLiteral("sh"), { QStringLiteral("-c"), QStringLiteral("openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=localhost -addext subjectAltName=DNS:localhost "
			"-keyout '%1' -out '%1.crt' 2>/dev/null && cat '%1.crt' >> '%1'").arg(cert) }), 0);
		const QSslConfiguration oldSsl = QSslConfiguration::defaultConfiguration();
		const auto restoreSsl = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(oldSsl); });
		QSslConfiguration ssl = oldSsl;
		ssl.addCaCertificates(QSslCertificate::fromPath(cert + QStringLiteral(".crt")));
		QSslConfiguration::setDefaultConfiguration(ssl);
		QProcess server;
		server.setProcessChannelMode(QProcess::ForwardedErrorChannel);
		server.start(python, { script, QStringLiteral(NPLX_TEST_SOURCE_DATA_DIR "/../PluginsNotePadLX/ported/CalcStudioEPM/tests/Fixtures/Demo/CalcManager"), served, cert });
		const auto stopServer = qScopeGuard([&] {
			server.kill();
			server.waitForFinished();
		});
		QVERIFY(server.waitForReadyRead(10000));
		const QString url = QString::fromLatin1(server.readLine().trimmed());
		const auto requests = [&] { return readBytes(served + QStringLiteral("/requests.txt")); };

		// the windows an action shows, in their order; each step closes its window
		using Step = std::pair<QString, std::function<void(QDialog*)>>;
		QList<Step> steps;
		QStringList unexpected, seen;
		bool running = true;
		const auto stopTicks = qScopeGuard([&] { running = false; });
		std::function<void()> tick = [&] {
			if (!running)
				return;
			QTimer::singleShot(20, this, tick); // before the step: it may open the next window
			auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			if (!d)
				return;
			const QString name = d->objectName();
			if (auto* close = d->findChild<QPushButton*>(QStringLiteral("close")); name == QLatin1String("CalcStudioProgress") && close && !close->isEnabled())
				return;
			if (!steps.isEmpty() && steps.first().first == name)
			{
				const auto fn = steps.takeFirst().second;
				fn(d);
				return;
			}
			if (seen.contains(name) && d->property("nplxSeen").toBool())
				return; // still open while its step works in another window
			auto* box = qobject_cast<QMessageBox*>(d);
			unexpected << name + QStringLiteral(": ") + d->windowTitle() + (box ? QStringLiteral(": ") + box->text() : QString());
			if (auto* log = d->findChild<QTextEdit*>(QStringLiteral("log")))
				unexpected << log->toPlainText();
			d->done(0);
		};
		tick();
		const auto click = [](QDialog* d, const char* name) {
			auto* b = d->findChild<QPushButton*>(QLatin1String(name));
			QVERIFY2(b && b->isEnabled(), name);
			b->click();
		};
		const auto press = [&](const char* name) { return [&click, name](QDialog* d) { click(d, name); }; };
		QString message;
		const auto answer = [&](QMessageBox::StandardButton b) {
			return Step { QStringLiteral("CalcStudioMessage"), [&message, b](QDialog* d) {
				auto* box = qobject_cast<QMessageBox*>(d);
				message = box->text();
				box->button(b)->click();
			} };
		};
		QString headline, summary, log;
		const Step progress { QStringLiteral("CalcStudioProgress"), [&](QDialog* d) {
			headline = d->findChild<QLabel*>(QStringLiteral("headline"))->text();
			summary = d->findChild<QLabel*>(QStringLiteral("summary"))->text();
			log = d->findChild<QTextEdit*>(QStringLiteral("log"))->toPlainText();
			saveShot(d, "calcstudio-progress");
			click(d, "close");
		} };
		const auto run = [&](const char* item, const QList<Step>& expected) {
			steps = expected;
			unexpected.clear();
			seen.clear();
			pluginAction(plugin, QString::fromUtf8(item))->trigger();
			QStringList left = unexpected;
			for (const Step& s : steps)
				left << QStringLiteral("missing: ") + s.first;
			steps.clear();
			return left.join(QLatin1Char('\n'));
		};
		const auto edit = [](QDialog* d, const char* name) { return d->findChild<QLineEdit*>(QLatin1String(name)); };

		// a connection
		QCOMPARE(run("Pull Calculations", { answer(QMessageBox::Ok) }), QString());
		QVERIFY(message.contains(QLatin1String("No connection settings found")));
		QString status;
		QCOMPARE(run("Configure EPM Connection", { { QStringLiteral("CalcStudioConnections"), [&](QDialog* d) {
			seen << d->objectName();
			d->setProperty("nplxSeen", true);
			edit(d, "name")->setText(QStringLiteral("Demo"));
			edit(d, "serviceUrl")->setText(url);
			edit(d, "application")->setText(QStringLiteral("EPBCS"));
			edit(d, "username")->setText(QStringLiteral("demo.user"));
			edit(d, "password")->setText(QStringLiteral("wrong"));
			steps.append({ QStringLiteral("CalcStudioMessage"), [&message](QDialog* m) {
				message = static_cast<QMessageBox*>(m)->text();
				m->accept();
			} });
			click(d, "test");
			QVERIFY2(message.contains(QLatin1String("401")), qPrintable(message));
			edit(d, "password")->setText(QString::fromUtf8("p\xC3\xA4ss"));
			click(d, "test");
			status = d->findChild<QLabel*>(QStringLiteral("status"))->text();
			QCOMPARE(status, QStringLiteral("Connection successful!"));
			edit(d, "localFolder")->setText(local);
			saveShot(d, "calcstudio-connections");
			click(d, "save");
			status = d->findChild<QLabel*>(QStringLiteral("status"))->text();
			click(d, "close");
		} } }), QString());
		QVERIFY2(status.startsWith(QLatin1String("Connection saved")), qPrintable(status));
		const QString config = QString::fromStdWString(NppParameters::getInstance().getUserPluginConfDir()) + QStringLiteral("/CalcStudioEPM");
		const QByteArray connections = readBytes(config + QStringLiteral("/connections.json"));
		QVERIFY(connections.contains("\"EPBCS\"") && !connections.contains(QByteArray("p\xC3\xA4ss")));

		// pull
		const Step pullOptions { QStringLiteral("CalcStudioPullOptions"), press("ok") };
		QCOMPARE(run("Pull Calculations", { pullOptions, progress }), QString());
		QVERIFY2(!summary.contains(QLatin1String("Stopped")), qPrintable(summary + log));
		const QString scripts = local + QStringLiteral("/CalcManager/Demo.Scripts"), rules = scripts + QStringLiteral("/Planning/EPBCS/Plan1/Rules/"), rule = rules + QStringLiteral("DataExport_Test.csc");
		QVERIFY2(QFile::exists(rule), qPrintable(log));
		QVERIFY(QFile::exists(rules + QStringLiteral("Clear Actuals/00 - Rule.ini")));
		QVERIFY(requests().contains("DELETE /interop/rest/v2/files/delete"));
		QVERIFY(requests().contains("GET /HyperionPlanning/rest/v3/applications/EPBCS/plantypes/Plan1/dimensions/Account"));

		// the active tab's connection is in the status bar and in the toolbar's menu
		open(rule);
		auto* statusBar = _npp->statusBar();
		const auto shown = [&] { return statusBar->findChild<QLabel*>()->text(); };
		auto* bar = _npp->findChild<QToolBar*>(QStringLiteral("mainToolBar"));
		const auto dropDown = [&](const char* item) {
			auto* b = qobject_cast<QToolButton*>(bar->widgetForAction(pluginAction(plugin, QString::fromUtf8(item))));
			return b ? b->menu() : nullptr;
		};
		QMenu* menu = dropDown("Configure EPM Connection");
		QVERIFY(menu);
		emit menu->aboutToShow();
		QCOMPARE(menu->actions().size(), 1);
		QVERIFY(menu->actions()[0]->text() == QLatin1String("Demo") && menu->actions()[0]->isChecked());
		menu->actions()[0]->trigger(); // (other plugins write to the status bar as well when a tab is activated)
		QVERIFY2(shown().endsWith(QString::fromUtf8("  \xC2\xB7  Demo")), qPrintable(shown()));
		menu = dropDown("Deploy Active Tab");
		QVERIFY(menu);
		emit menu->aboutToShow();
		QCOMPARE(menu->actions().size(), 2);
		QVERIFY(menu->actions()[1]->text().endsWith(QLatin1String(" (Connection Default)")));

		// completion: functions, SET options, prompts, members by name and alias, the FIX structure, parameter hints
		const auto list = [&] {
			QByteArray b(int(sci(SCI_AUTOCGETCURRENTTEXT)) + 1, '\0');
			sci(SCI_AUTOCGETCURRENTTEXT, 0, reinterpret_cast<LPARAM>(b.data()));
			return sci(SCI_AUTOCACTIVE) ? QString::fromUtf8(b.constData()) : QString();
		};
		const auto typeAtEnd = [&](const char* s) {
			sci(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("\n")); // (typed, pycalc would calculate the line)
			sci(SCI_DOCUMENTEND);
			QTest::keyClicks(view(), QString::fromUtf8(s));
		};
		const auto lastLine = [&] { return text().section(QLatin1Char('\n'), -1); };
		typeAtEnd("@");
		QVERIFY2(list().startsWith(QLatin1Char('@')), qPrintable(list()));
		sci(SCI_AUTOCSELECT, 0, reinterpret_cast<LPARAM>("@RELATIVE")); // (FingerText2 closes every list when something is typed)
		QCOMPARE(list(), QStringLiteral("@RELATIVE"));
		sci(SCI_AUTOCCOMPLETE);
		QCOMPARE(lastLine(), QStringLiteral("@RELATIVE"));
		QVERIFY(sci(SCI_CALLTIPACTIVE));
		QTest::keyClicks(view(), QStringLiteral("("));
		QVERIFY(sci(SCI_CALLTIPACTIVE));
		sci(SCI_CALLTIPCANCEL);
		typeAtEnd("SET ");
		QVERIFY(!list().isEmpty());
		sci(SCI_AUTOCCANCEL);
		typeAtEnd("{");
		QCOMPARE(list(), QStringLiteral("vscenario"));
		sci(SCI_AUTOCCOMPLETE);
		QCOMPARE(lastLine(), QStringLiteral("{vscenario}"));
		typeAtEnd("\"Reve");
		QCOMPARE(list(), QStringLiteral("Revenue - Total Sales"));
		sci(SCI_AUTOCCOMPLETE);
		QCOMPARE(lastLine(), QStringLiteral("\"Revenue\""));
		typeAtEnd("\"south");
		QVERIFY(list().startsWith(QLatin1String("South")));
		sci(SCI_AUTOCCANCEL);
		sci(SCI_CLEARALL);
		QTest::keyClicks(view(), QStringLiteral("FIX("));
		QCOMPARE(list(), QStringLiteral("Dimensions of Plan1 (1 sparse, 1 dense)"));
		sci(SCI_AUTOCCOMPLETE);
		QCOMPARE(text().remove(QLatin1Char('\r')), QStringLiteral("FIX(\n\t/*Entity*/          \n\n\t/*Account - Dense*/ \n)"));

		// comments: only when the tab has the plugin's language
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("one\n  two\n"));
		const auto command = [&](int id) {
			for (QAction* a : _npp->findChildren<QAction*>())
				if (a->data().toInt() == id)
					return a->trigger();
		};
		sci(SCI_SELECTALL);
		command(IDM_EDIT_BLOCK_COMMENT);
		QCOMPARE(text(), QStringLiteral("one\n  two\n"));
		_npp->getCurrentBuffer()->setLangType(L_USER, L"Calc Script - Essbase");
		sci(SCI_SELECTALL);
		command(IDM_EDIT_BLOCK_COMMENT);
		QCOMPARE(text(), QStringLiteral("/* one */\n  /* two */\n"));
		command(IDM_EDIT_BLOCK_UNCOMMENT);
		QCOMPARE(text(), QStringLiteral("one\n  two\n"));
		sci(SCI_SETSEL, 0, 3);
		command(IDM_EDIT_STREAM_COMMENT);
		QCOMPARE(text(), QStringLiteral("/* one */\n  two\n"));
		_npp->getCurrentBuffer()->setLangType(L_TEXT);

		// local validation; the notice of its first times
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("FIX(\"North\")\n  \"Revenue\" = @NOSUCH(1);\n  \"Atlantis\" = 1;\nENDFIX\n"));
		QStringList issues;
		const Step notice { QStringLiteral("CalcStudioLocalValidationNotice"), press("ok") };
		QCOMPARE(run("Local Syntax Validation", { notice, { QStringLiteral("CalcStudioValidation"), [&](QDialog* d) {
			auto* l = d->findChild<QTreeWidget*>(QStringLiteral("issues"));
			for (int i = 0; i < l->topLevelItemCount(); ++i)
				issues << l->topLevelItem(i)->text(1) + QLatin1Char(' ') + l->topLevelItem(i)->text(2);
			saveShot(d, "calcstudio-validation");
			emit l->itemActivated(l->topLevelItem(0), 0);
		} } }), QString());
		QCOMPARE(issues.size(), 2);
		QVERIFY(issues[0].startsWith(QLatin1String("2 ")) && issues[0].contains(QLatin1String("@NOSUCH")));
		QVERIFY(issues[1].startsWith(QLatin1String("3 ")) && issues[1].contains(QLatin1String("Atlantis")));
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), LRESULT(1));

		// a variable at the cursor
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("FIX()\n  \"Revenue\" = 1;\nENDFIX\n"));
		sci(SCI_GOTOPOS, 4);
		QCOMPARE(run("Variables", { { QStringLiteral("CalcStudioVariables"), [&](QDialog* d) {
			edit(d, "filter")->setText(QStringLiteral("vyear"));
			QCOMPARE(d->findChild<QTreeWidget*>(QStringLiteral("variables"))->topLevelItemCount(), 1);
			QCOMPARE(edit(d, "preview")->text(), QStringLiteral("{vyear}"));
			saveShot(d, "calcstudio-variables");
			click(d, "ok");
		} } }), QString());
		QCOMPARE(text(), QStringLiteral("FIX({vyear})\n  \"Revenue\" = 1;\nENDFIX\n"));

		// deploy: saved first, then a package with the rule in Calculation Manager and Planning
		const Step unsaved { QStringLiteral("CalcStudioUnsavedChanges"), press("ok") };
		QCOMPARE(run("Deploy Active Tab", { unsaved, progress }), QString());
		QVERIFY2(!summary.contains(QLatin1String("Stopped")), qPrintable(summary + log));
		QVERIFY(readBytes(rule).contains("{vyear}"));
		QProcess unzip;
		unzip.start(python, { QStringLiteral("-c"), QStringLiteral("import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1])\nfor n in z.namelist(): print('##', n); print(z.read(n).decode())"),
			served + QStringLiteral("/deployed.zip") });
		QVERIFY(unzip.waitForFinished(10000));
		const QByteArray package = unzip.readAllStandardOutput();
		QVERIFY2(package.contains("## CALC-Calculation Manager/resource/Planning/EPBCS/Plan1/Rules/DataExport_Test"), qPrintable(QString::fromUtf8(package.left(3000))));
		QVERIFY(package.contains("## HP-EPBCS/resource/Cube/Plan1/Calculation Manager Rules/DataExport_Test"));
		QVERIFY(package.contains("name=\"vyear\"") && !package.contains("name=\"vscenario\"")); // a prompt that is not used any more

		// somebody else changed the rule meanwhile: asked, and not deployed
		sci(SCI_APPENDTEXT, 11, reinterpret_cast<LPARAM>("/* more */\n"));
		const QByteArray updates = "[{\"artifactName\": \"DataExport_Test\", \"artifactType\": \"Rule\", \"modifiedBy\": \"jane\", \"modifiedDate\": \"2099-01-01 10:00:00\", \"path\": \"/Planning/EPBCS/Plan1/Rules\"}]";
		writeFile(QStringLiteral("epm/server/updates.json"), updates);
		QFile::remove(served + QStringLiteral("/deployed.zip"));
		QCOMPARE(run("Deploy Active Tab", { unsaved, answer(QMessageBox::No) }), QString());
		QVERIFY2(message.contains(QLatin1String("was changed in EPM by jane")), qPrintable(message));
		QVERIFY(!QFile::exists(served + QStringLiteral("/deployed.zip")));
		QFile::remove(served + QStringLiteral("/updates.json"));

		// execute: the changes are not deployed; run what EPM has, with its prompt
		QString response;
		QCOMPARE(run("Execute Deployed Calculation", { { QStringLiteral("CalcStudioUndeployedChanges"), [&](QDialog* d) {
			d->findChild<QCheckBox*>(QStringLiteral("deployFirst"))->setChecked(false);
			click(d, "ok");
		} }, { QStringLiteral("CalcStudioRuntimePrompts"), [&](QDialog* d) {
			QVERIFY(!edit(d, "prompt_vscenario"));
			edit(d, "prompt_vyear")->setText(QStringLiteral("FY27"));
			click(d, "ok");
		} }, { QStringLiteral("CalcStudioProgress"), [&](QDialog* d) {
			response = d->findChild<QPlainTextEdit*>(QStringLiteral("response"))->toPlainText();
			saveShot(d, "calcstudio-execute");
			click(d, "close");
		} } }), QString());
		QCOMPARE(response, QStringLiteral("hello from EPM"));
		QVERIFY(requests().contains("\"jobName\":\"DataExport_Test\"") && requests().contains("\"vyear\":\"FY27\""));

		// pull again: the edited file is kept beside EPM's
		QCOMPARE(run("Pull Calculations", { pullOptions, { QStringLiteral("CalcStudioChoice"), press("choice1") }, { QStringLiteral("CalcStudioLocalChanges"), press("ok") }, progress,
			answer(QMessageBox::Ok) }), QString());
		QVERIFY2(message.contains(QLatin1String("DataExport_Test.local.001.csc")), qPrintable(message));
		QVERIFY(readBytes(rules + QStringLiteral("DataExport_Test.local.001.csc")).contains("/* more */"));
		QVERIFY(!readBytes(rule).contains("/* more */"));

		// the dimension navigator
		QCOMPARE(run("Dimension Navigator", {}), QString());
		QDialog* navigator = nullptr;
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->objectName() == QLatin1String("CalcStudioDimensionNavigator"))
				navigator = qobject_cast<QDialog*>(w);
		QVERIFY(navigator);
		edit(navigator, "search")->setText(QStringLiteral("southern"));
		auto* results = navigator->findChild<QTreeWidget*>(QStringLiteral("results"));
		QTRY_COMPARE(results->topLevelItemCount(), 1);
		results->setCurrentItem(results->topLevelItem(0));
		auto* tree = navigator->findChild<QTreeWidget*>(QStringLiteral("tree"));
		QVERIFY(tree->currentItem() && tree->currentItem()->text(0).startsWith(QLatin1String("South")));
		QVERIFY(navigator->findChild<QPlainTextEdit*>(QStringLiteral("details"))->toPlainText().contains(QLatin1String("Southern region")));
		saveShot(navigator, "calcstudio-navigator");
		sci(SCI_CLEARALL);
		click(navigator, "insert");
		QCOMPARE(text(), QStringLiteral("\"South\""));
		navigator->close();
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// Groovy: a type's members after the dot, the prompt in the header
		open(scripts + QStringLiteral("/Planning/EPBCS/OEP_FS/Rules/Planning to SM.js"));
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("println 1\n"));
		typeAtEnd("operation.");
		sci(SCI_AUTOCSELECT, 0, reinterpret_cast<LPARAM>("application"));
		QCOMPARE(list(), QStringLiteral("application"));
		sci(SCI_AUTOCCOMPLETE);
		sci(SCI_CALLTIPCANCEL);
		typeAtEnd("def y = ");
		QCOMPARE(run("Variables", { { QStringLiteral("CalcStudioVariables"), [&](QDialog* d) {
			edit(d, "filter")->setText(QStringLiteral("vyear"));
			click(d, "ok");
		} } }), QString());
		QVERIFY2(text().contains(QLatin1String("/*RTPS: {vyear} */")) && lastLine().contains(QLatin1String("rtps.vyear")), qPrintable(text()));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// Folder as Workspace: added, removed
		const auto inWorkspace = [&] {
			for (QTreeWidget* t : _npp->findChildren<QTreeWidget*>())
				for (int i = 0; i < t->topLevelItemCount(); ++i)
					if (t->topLevelItem(i)->text(0) == QLatin1String("Demo.Scripts"))
						return true;
			return false;
		};
		QCOMPARE(run("Toggle Folder as Workspace", {}), QString());
		QVERIFY(inWorkspace());
		QCOMPARE(run("Toggle Folder as Workspace", {}), QString());
		QVERIFY(!inWorkspace());

		// Configure: the language files, and a severity that is saved
		QString languageStatus;
		QCOMPARE(run("Configure\xE2\x80\xA6", { { QStringLiteral("CalcStudioSettings"), [&](QDialog* d) {
			seen << d->objectName();
			d->setProperty("nplxSeen", true);
			auto* pages = d->findChild<QTabWidget*>(QStringLiteral("pages"));
			for (int i = 0; i < pages->count(); ++i)
			{
				pages->setCurrentIndex(i);
				saveShot(d, ("calcstudio-settings" + std::to_string(i)).c_str());
			}
			auto* rulesGrid = d->findChild<QTableWidget*>(QStringLiteral("calcRules"));
			for (int r = 0; r < rulesGrid->rowCount(); ++r)
				if (rulesGrid->item(r, 0)->text() == QLatin1String("function.unknown"))
					qobject_cast<QComboBox*>(rulesGrid->cellWidget(r, 2))->setCurrentText(QStringLiteral("off"));
			steps.append(answer(QMessageBox::Yes));
			click(d, "reinstall");
			click(d, "ok");
		} } }), QString());
		const QString languages = QString::fromStdWString(NppParameters::getInstance().getUserPath()) + QStringLiteral("/userDefineLangs/");
		const QStringList files = QDir(languages).entryList({ QStringLiteral("Calc Script*") }, QDir::Files);
		QCOMPARE(files.size(), 2);
		QVERIFY(readBytes(languages + files[0]).contains("ext=\"csc\""));
		QVERIFY(QRegularExpression(QStringLiteral("\"function.unknown\":\\s*\"off\"")).match(QString::fromUtf8(readBytes(config + QStringLiteral("/calcscript_catalog.json")))).hasMatch());
		for (const QString& f : files)
			QFile::remove(languages + f);

		// a read-only connection: no Deploy
		open(rule);
		QCOMPARE(run("Configure EPM Connection", { { QStringLiteral("CalcStudioConnections"), [&](QDialog* d) {
			d->findChild<QCheckBox*>(QStringLiteral("readOnly"))->setChecked(true);
			click(d, "save");
			click(d, "close");
		} } }), QString());
		QVERIFY2(shown().endsWith(QLatin1String("Demo (read only)")), qPrintable(shown()));
		QVERIFY(!pluginAction(plugin, QStringLiteral("Deploy Active Tab"))->isEnabled());
		QVERIFY(!QFileInfo(rule).isWritable() || ::geteuid() == 0);
		_npp->command(IDM_FILE_CLOSE);
		QCOMPARE(run("Configure EPM Connection", { { QStringLiteral("CalcStudioConnections"), [&](QDialog* d) {
			seen << d->objectName();
			d->setProperty("nplxSeen", true);
			steps.append(answer(QMessageBox::Yes));
			click(d, "remove");
			click(d, "close");
		} } }), QString());
		running = false;
		QVERIFY(!checkAbout(pluginAction(plugin, QString::fromUtf8("About CalcStudio\xE2\x80\xA6")), QStringLiteral("CalcStudioEPM"), plugin, QStringLiteral("https://github.com/rlorenzoni/CalcStudioEPM")).isEmpty());
	}

	void dSpellCheck()
	{
		if (!loaded("DSpellCheck"))
			QSKIP("DSpellCheck not built");
		if (!QFileInfo::exists(QStringLiteral("/usr/share/hunspell/en_US.dic")))
			QSKIP("no en_US Hunspell dictionary in /usr/share/hunspell");
		tidyWindow();
		auto action = [this](const char* name) { return pluginAction(QStringLiteral("DSpellCheck"), QString::fromUtf8(name)); };
		QAction* autoCheck = action("Spell Check Document Automatically");
		QVERIFY(autoCheck);
		QVERIFY(autoCheck->isCheckable() && !autoCheck->isChecked());
		QVERIFY(action("Additional Actions/Copy All Misspelled Words to Clipboard"));
		QVERIFY(action("Additional Actions/Bookmark Lines with Misspelling"));
		QAction* language = action("Change Current Language");
		QVERIFY(language && language->menu());

		// checking on: the misspelled words get indicator 19 (the Hunspell dictionary loads in a thread)
		const QByteArray doc = "This is a sentense with a mispelled word.\n";
		newDocument(doc);
		autoCheck->trigger();
		QTRY_VERIFY(autoCheck->isChecked());
		const int sentense = doc.indexOf("sentense"), mispelled = doc.indexOf("mispelled");
		auto underlined = [this](int pos) { return sci(SCI_INDICATORVALUEAT, 19, pos) != 0; };
		QTRY_VERIFY_WITH_TIMEOUT(underlined(sentense + 2), 15000);
		QVERIFY(underlined(mispelled + 3));
		QVERIFY(!underlined(1));                   // This
		QVERIFY(!underlined(doc.indexOf("word"))); // word

		// the installed languages, the current one checked
		emit language->menu()->aboutToShow();
		QAction* en = findAction(language->menu(), QStringLiteral("English (United States)"));
		QVERIFY2(en, qPrintable([&] {
			QStringList all;
			for (QAction* a : language->menu()->actions())
				all << a->text();
			return all.join(QLatin1Char(','));
		}()));
		QVERIFY(en->isChecked());
		QVERIFY(findAction(language->menu(), QStringLiteral("Set Multiple Languages...")));

		// Find Next Misspelling selects them in turn
		sci(SCI_GOTOPOS, 0);
		action("Find Next Misspelling")->trigger();
		QCOMPARE(selection(), QStringLiteral("sentense"));
		action("Find Next Misspelling")->trigger();
		QCOMPARE(selection(), QStringLiteral("mispelled"));

		// Copy All Misspelled Words to Clipboard
		action("Additional Actions/Copy All Misspelled Words to Clipboard")->trigger();
		QVERIFY(QApplication::clipboard()->text().contains(QStringLiteral("sentense")));
		QVERIFY(QApplication::clipboard()->text().contains(QStringLiteral("mispelled")));

		// the editor's context menu: the suggestions first; choosing one replaces the word
		auto* area = qobject_cast<QAbstractScrollArea*>(view());
		QVERIFY(area);
		auto contextMenu = [&](int pos, const QString& choose) {
			sci(SCI_SETEMPTYSELECTION, pos);
			QStringList items;
			QTimer::singleShot(200, this, [&] {
				if (auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
				{
					QAction* chosen = nullptr;
					for (QAction* a : popup->actions())
					{
						if (!a->isSeparator())
							items << a->text();
						if (a->text() == choose)
							chosen = a;
					}
					popup->close();
					if (chosen)
						chosen->trigger();
				}
			});
			QContextMenuEvent ev(QContextMenuEvent::Keyboard, QPoint(5, 5), area->viewport()->mapToGlobal(QPoint(5, 5)));
			QApplication::sendEvent(area->viewport(), &ev);
			for (int i = 0; i < 150 && items.isEmpty(); ++i)
				QTest::qWait(20);
			return items;
		};
		QStringList items = contextMenu(sentense + 2, QStringLiteral("sentence"));
		QVERIFY(!items.isEmpty());
		QVERIFY2(items.first() == QStringLiteral("sentence"), qPrintable(items.join(QLatin1Char(','))));
		QVERIFY(items.contains(QStringLiteral("Add \"sentense\" to Dictionary")));
		QVERIFY(items.contains(QStringLiteral("Ignore \"sentense\" for Current Session")));
		QVERIFY(items.contains(QStringLiteral("Cut")) || items.size() > 6); // the editor's own items follow
		QVERIFY(text().startsWith(QStringLiteral("This is a sentence with")));

		// Add to Dictionary: the word is no longer underlined, and it is in the user dictionary
		items = contextMenu(doc.indexOf("mispelled") + 3, QStringLiteral("Add \"mispelled\" to Dictionary"));
		QTRY_VERIFY(!underlined(text().toUtf8().indexOf("mispelled") + 3));
		const QString conf = QString::fromWCharArray(NppParameters::getInstance().getPluginConfDir());
		QFile usr(conf + QStringLiteral("/Hunspell/en_US.usr"));
		QVERIFY2(usr.open(QIODevice::ReadOnly), qPrintable(usr.fileName()));
		QVERIFY(usr.readAll().contains("mispelled"));

		// a word added while typing gets checked after the recheck delay
		sci(SCI_DOCUMENTEND);
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("Anothr"));
		QTRY_VERIFY_WITH_TIMEOUT(underlined(int(sci(SCI_GETLENGTH)) - 3), 5000);

		// Settings: the two tabs, the language
		bool settingsSeen = false;
		auto* timer = new QTimer(this);
		connect(timer, &QTimer::timeout, this, [&, timer] {
			QWidget* w = QApplication::activeModalWidget();
			if (!w || w->objectName() != QStringLiteral("DSpellCheckSettings"))
				return;
			timer->stop();
			auto* tabs = w->findChild<QTabWidget*>(QStringLiteral("tabs"));
			auto* lang = w->findChild<QComboBox*>(QStringLiteral("language"));
			settingsSeen = tabs && tabs->count() == 2 && lang && lang->currentText() == QStringLiteral("English (United States)")
				&& w->findChild<QComboBox*>(QStringLiteral("library"))->currentText() == QStringLiteral("Hunspell");
			static_cast<QDialog*>(w)->reject();
			timer->deleteLater();
		});
		timer->start(20);
		action("Settings...")->trigger();
		QVERIFY(settingsSeen);

		// Download Dictionaries from a local folder (as upstream accepts one besides the GitHub and FTP addresses), then
		// Remove Dictionaries
		auto onModal = [this](const QString& name, std::function<void(QWidget*)> fn) {
			auto* t = new QTimer(this);
			connect(t, &QTimer::timeout, this, [t, name, fn] {
				QWidget* w = QApplication::activeModalWidget();
				if (!w || w->objectName() != name)
					return;
				t->stop();
				t->deleteLater();
				fn(w);
			});
			t->start(20);
		};
		const QString source = _tmp.filePath(QStringLiteral("dics"));
		QDir().mkpath(source);
		QFile::copy(QStringLiteral("/usr/share/hunspell/en_US.aff"), source + QStringLiteral("/en_GB.aff"));
		QFile::copy(QStringLiteral("/usr/share/hunspell/en_US.dic"), source + QStringLiteral("/en_GB.dic"));
		QString downloadMessage;
		int listed = -1;
		bool downloadDone = false;
		onModal(QStringLiteral("DSpellCheckDownload"), [&](QWidget* w) {
			auto* address = w->findChild<QComboBox*>(QStringLiteral("address"));
			QCOMPARE(address->currentText(), source);
			emit address->lineEdit()->returnPressed();
			auto* files = w->findChild<QListWidget*>(QStringLiteral("files"));
			listed = files->count();
			if (listed > 0)
			{
				files->item(0)->setCheckState(Qt::Checked);
				onModal(QStringLiteral("DSpellCheckMessage"), [&](QWidget* box) {
					downloadMessage = static_cast<QMessageBox*>(box)->text();
					static_cast<QMessageBox*>(box)->accept();
				});
				w->findChild<QPushButton*>(QStringLiteral("install"))->click();
			}
			static_cast<QDialog*>(w)->reject();
			downloadDone = true;
		});
		emit language->menu()->aboutToShow();
		findAction(language->menu(), QStringLiteral("Download More Languages..."))->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(downloadDone, 10000);
		QCOMPARE(listed, 1);
		QVERIFY2(downloadMessage.contains(QStringLiteral("English (United Kingdom)")), qPrintable(downloadMessage));
		QVERIFY(QFileInfo::exists(conf + QStringLiteral("/Hunspell/en_GB.dic")));
		emit language->menu()->aboutToShow();
		QVERIFY(findAction(language->menu(), QStringLiteral("English (United Kingdom)")));

		bool removeDone = false;
		QString removeMessage;
		onModal(QStringLiteral("DSpellCheckRemoveDictionaries"), [&](QWidget* w) {
			auto* dics = w->findChild<QListWidget*>(QStringLiteral("dictionaries"));
			for (int i = 0; i < dics->count(); ++i)
				if (dics->item(i)->text() == QStringLiteral("English (United Kingdom)"))
					dics->item(i)->setCheckState(Qt::Checked);
			onModal(QStringLiteral("DSpellCheckMessage"), [&](QWidget* box) {
				removeMessage = static_cast<QMessageBox*>(box)->text();
				static_cast<QMessageBox*>(box)->accept();
			});
			w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
			removeDone = true;
		});
		findAction(language->menu(), QStringLiteral("Remove Unneeded Languages..."))->trigger();
		QTRY_VERIFY_WITH_TIMEOUT(removeDone, 10000);
		QVERIFY2(removeMessage.startsWith(QStringLiteral("1 dictionary")), qPrintable(removeMessage));
		QVERIFY(!QFileInfo::exists(conf + QStringLiteral("/Hunspell/en_GB.dic")));
		emit language->menu()->aboutToShow();
		QVERIFY(!findAction(language->menu(), QStringLiteral("English (United Kingdom)")));
		QVERIFY(findAction(language->menu(), QStringLiteral("English (United States)"))->isChecked());

		// other plugins: the language list (NPPM_MSGTOPLUGIN, PluginMsg.h)
		struct LangList { void (*cb)(void*, const wchar_t*); void* payload; };
		QStringList langs;
		LangList list{ [](void* p, const wchar_t* name) { static_cast<QStringList*>(p)->append(QString::fromWCharArray(name)); }, &langs };
		CommunicationInfo ci{ 2, L"Test.so", &list }; // DSPELLCHECK_GETLANGUAGELIST_MSG
		QVERIFY(_npp->nppMessage(NPPM_MSGTOPLUGIN, reinterpret_cast<WPARAM>(L"DSpellCheck.so"), reinterpret_cast<LPARAM>(&ci)));
		QVERIFY(langs.contains(QStringLiteral("en_US")));

		// checking off again: the underlines go
		autoCheck->trigger();
		QTRY_VERIFY(!autoCheck->isChecked());
		QTRY_VERIFY(!underlined(int(sci(SCI_GETLENGTH)) - 3));
		sci(SCI_SETSAVEPOINT);
		_npp->command(IDM_FILE_CLOSE);

		// About: the NotePadLX one
		QVERIFY(!checkAbout(action("About"), QStringLiteral("DSpellCheck"), QStringLiteral("DSpellCheck"),
			QStringLiteral("https://github.com/Predelnik/DSpellCheck")).isEmpty());
	}

	void jsonViewer()
	{
		if (!loaded("JSONViewer"))
			QSKIP("JSONViewer not built");
		auto action = [this](const char* name) { return pluginAction(QStringLiteral("JSON Viewer"), QString::fromUtf8(name)); };
		QVERIFY(action("Show &JSON Viewer"));

		// Format: the editor's indentation (4 spaces after AutoDetectIndent sees none) and EOL
		newDocument(R"({"b":1,"a":[true,null,"x"]})");
		sci(SCI_SETUSETABS, 0);
		sci(SCI_SETTABWIDTH, 2);
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		action("&Format JSON")->trigger();
		QCOMPARE(text(), QStringLiteral("{\n  \"b\": 1,\n  \"a\": [\n    true,\n    null,\n    \"x\"\n  ]\n}"));

		// Sort by key, then Compress
		sci(SCI_SETSEL, 0, 0);
		action("Sort by &key (ascending)")->trigger();
		QVERIFY(text().indexOf(QStringLiteral("\"a\"")) < text().indexOf(QStringLiteral("\"b\"")));
		sci(SCI_SETSEL, 0, 0);
		action("&Compress JSON")->trigger();
		QCOMPARE(text(), QStringLiteral(R"({"a":[true,null,"x"],"b":1})"));

		// comments and trailing commas are accepted (default settings)
		newDocument("{\"k\": 2, // note\n}");
		action("&Compress JSON")->trigger();
		QCOMPARE(text(), QStringLiteral(R"({"k":2})"));

		// the panel: the tree, the node path, the search
		newDocument(R"({"name":"nplx","list":[{"id":7}]})");
		action("Show &JSON Viewer")->trigger();
		QTreeWidget* tree = _npp->findChild<QTreeWidget*>();
		QWidget* panel = _npp->findChild<QWidget*>(QStringLiteral("JSONViewerPanel"));
		QVERIFY(panel);
		tree = panel->findChild<QTreeWidget*>();
		QVERIFY(tree);
		QTRY_VERIFY(panel->isVisible());
		QTreeWidgetItem* root = tree->topLevelItem(0);
		QCOMPARE(root->text(0), QStringLiteral("JSON"));
		QCOMPARE(root->childCount(), 2);
		QCOMPARE(root->child(0)->text(0), QStringLiteral("name : \"nplx\""));
		QCOMPARE(root->child(1)->text(0), QStringLiteral("list [1]"));
		QCOMPARE(root->child(1)->child(0)->child(0)->text(0), QStringLiteral("id : 7"));

		QLineEdit* search = nullptr;
		QLineEdit* path = nullptr;
		for (QLineEdit* e : panel->findChildren<QLineEdit*>())
			(e->isReadOnly() ? path : search) = e;
		QVERIFY(search && path);
		search->setText(QStringLiteral("id"));
		QMetaObject::invokeMethod(search, "returnPressed");
		QCOMPARE(tree->currentItem()->text(0), QStringLiteral("id : 7"));
		QCOMPARE(path->text(), QStringLiteral("JSON.list[0].id")); // upstream: the root is part of the path

		// a click moves the editor to the node's line
		tree->setCurrentItem(root->child(0));
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 0);
		action("Show &JSON Viewer")->trigger();
		QTRY_VERIFY(!panel->isVisible());
	}
};

QTEST_MAIN(TestPorts)
#include "tst_ports.moc"
