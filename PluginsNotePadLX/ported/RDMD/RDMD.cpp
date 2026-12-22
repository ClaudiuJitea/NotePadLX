// RDMD for Notepad++ 0.1.0.2 (dokutoku), ported to NotePadLX (Linux). GNU GPL v2 or later (see LICENSE).
// Built twice from this file: RDMD (English menu) and RDMD_ja (Japanese menu, RDMD_JAPANESE), as upstream's two
// localizations.
//
// A rewrite of upstream's D code (source/rdmd_for_npp, localization/*/source) on the kit and Qt: the same menu tree
// (New file from current lang Alt+N, New hello file, Default compiler, x32/x64, mscoff, Build type, ldc2 cross
// compiling, dmd, ldc2 Alt+L, -betterC, --main, Enable rdmd, dub Alt+D, --force, Enable run, projects, cd commands
// Alt+C / Ctrl+Alt+C / Alt+Shift+C, Auto run Alt+R, the console Ctrl+Alt+O / Ctrl+Alt+E and its options, folders,
// Web Sites, About), the same command lines for dmd, rdmd, ldc2, dub and the other languages, the same hello files
// (<config>/rdmd/hello/hello.<ext>, else the templates) and the same rdmd/rdmd.ini [rdmd_for_npp] settings.
//
// NPLX: upstream's console is a Windows console window (cmd.exe or PowerShell) that the plugin types commands into
//       with WriteConsoleInput; here it is a NotePadLX window running the shell ($SHELL, else /bin/sh; PowerShell is
//       pwsh) on a pipe: the commands are written to its input and shown, its output is shown, and a line can be
//       typed. Its position and size are saved as upstream's previous_x/y/width/height.
// NPLX: the compilers and interpreters are found in the PATH (upstream: npp-api's language table and
//       C:\ldc2\bin\ldc2.exe); npp-api, a submodule not in the tree, is replaced by a small table of languages
//       (D dmd, Go go, PHP php, Python python3, Ruby ruby, Rust rustc, Perl perl, Lua lua, JavaScript node,
//       shell bash, Tcl tclsh, R Rscript) and extensions.
// NPLX: no \\?\ extended paths and no drive changes; "cd %HOMEPATH%" is cd "$HOME".
// NPLX: the submenus are built from the flat menu at start-up (upstream: Win32 popup menus).
// NPLX: the Japanese build is named "RDMD for Notepad++ (Japanese)" so that both can be loaded.

#include "NplxPluginKit.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QScrollBar>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <array>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace
{
	using nplx::host;

#ifdef RDMD_JAPANESE
	constexpr bool ja = true;
	const char* PLUGIN_NAME = "RDMD for Notepad++ (Japanese)";
	const char* FIRST_MESSAGE = "RDMD for Notepad++を使ってくださってありがとうございます。\r\n\r\nこのプラグインの作者は、サードパーティ製のNotepad++のAPIも開発しています。ですが作者は多数のプロジェクトを抱えており、このソフトを開発し続ける余裕がありません。もしあたなたが開発の継続を希望するなら、寄付をすることを検討してみてください。";
	const char* LDC_NOT_FOUND = "ldc2が見つかりませんでした。";
#else
	constexpr bool ja = false;
	const char* PLUGIN_NAME = "RDMD for Notepad++";
	const char* FIRST_MESSAGE = "Thank you for using RDMD for Notepad++. \r\n\r\nThe author of this plug-in has also developed a third-party Notepad ++ API. But the author has a lot of projects and can't afford to keep developing this software. If you want to continue development, consider making a donation.";
	const char* LDC_NOT_FOUND = "ldc2 not found.";
#endif
	const char* TITLE = "RDMD for Notepad++";

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	QString pluginDir()
	{
		Dl_info info {};
		if (!dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return QString();
		return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
	}

	void msgbox(const QString& text)
	{
		QMessageBox box(QMessageBox::NoIcon, QString::fromUtf8(TITLE), text, QMessageBox::Ok, mainWindow());
		box.setObjectName(QStringLiteral("RdmdMessage"));
		box.exec();
	}

	QString configDir() { return QString::fromStdString(host().pluginsConfigDir()); }

	// ---- the menu (localization/*/source/config.d) ----

	enum class Kind { Command, Check, Radio, Header, Separator, Url };

	struct Item
	{
		const char* id;
		const char* en;
		const char* jp;
		Kind kind;
		int depth;
		bool init = false;
		const char* url = nullptr;
		ShortcutKey* key = nullptr;
	};

	ShortcutKey create_hello_key { false, true, false, 'N' };
	ShortcutKey ldc_run_key { false, true, false, 'L' };
	ShortcutKey dub_run_key { false, true, false, 'D' };
	ShortcutKey search_dub_key { false, true, false, 'C' };
	ShortcutKey cd_file_directory_key { true, true, false, 'C' };
	ShortcutKey cd_project_directory_key { false, true, true, 'C' };
	ShortcutKey open_console_key { true, true, false, 'O' };
	ShortcutKey close_console_key { true, true, false, 'E' };
	ShortcutKey auto_run_key { false, true, false, 'R' };

	const bool is_X86_64 = sizeof(void*) == 8;

	// clang-format off
	std::vector<Item> items = {
		{ "New file from current lang", "New file from current lang", "現在のプログラミング言語からHelloを作成", Kind::Command, 0, false, nullptr, &create_hello_key },
		{ "New hello file", "New hello file", "新しいHelloファイル", Kind::Header, 0 },
		{ "D hello", "D", "D", Kind::Command, 1 },
		{ "Go hello", "Go", "Go", Kind::Command, 1 },
		{ "PHP hello", "PHP", "PHP", Kind::Command, 1 },
		{ "Python hello", "Python", "Python", Kind::Command, 1 },
		{ "Ruby hello", "Ruby", "Ruby", Kind::Command, 1 },
		{ "Rust hello", "Rust", "Rust", Kind::Command, 1 },
		{ "", "", "", Kind::Separator, 0 },
		{ "default_compiler", "Default compiler", "デフォルトのコンパイラー", Kind::Header, 0 },
		{ "compiler_dmd", "dmd", "dmd", Kind::Radio, 1, true },
		{ "compiler_ldc2", "ldc2", "ldc2", Kind::Radio, 1 },
		{ "x32", "x32", "x32", Kind::Check, 0, !is_X86_64 },
		{ "x64", "x64", "x64", Kind::Check, 0, is_X86_64 },
		{ "Enable_mscoff", "Enable mscoff", "mscoffを有効にする", Kind::Check, 0 },
		{ "build_type", "Build type", "ビルドの種類", Kind::Header, 0 },
		{ "build_plain", "plain", "plain", Kind::Radio, 1 },
		{ "build_debug", "debug", "debug", Kind::Radio, 1 },
		{ "build_release", "release", "release", Kind::Radio, 1 },
		{ "build_release_debug", "release-debug", "release-debug", Kind::Radio, 1 },
		{ "build_release_nobounds", "release-nobounds", "release-nobounds", Kind::Radio, 1 },
		{ "build_unittest", "unittest", "unittest", Kind::Radio, 1 },
		{ "build_docs", "docs", "docs", Kind::Radio, 1 },
		{ "build_ddox", "ddox", "ddox", Kind::Radio, 1 },
		{ "build_profile", "profile", "profile", Kind::Radio, 1 },
		{ "build_profile_gc", "profile-gc", "profile-gc", Kind::Radio, 1 },
		{ "build_cov", "cov", "cov", Kind::Radio, 1 },
		{ "build_unittest_cov", "unittest-cov", "unittest-cov", Kind::Radio, 1 },
		{ "build_syntax", "syntax", "syntax", Kind::Radio, 1 },
		{ "ldc2 cross compiling", "ldc2 cross compiling", "ldc2 クロスコンパイリング", Kind::Header, 0 },
		{ "x32_Windows", "x32 Windows", "x32 Windows", Kind::Radio, 1 },
		{ "x64_Windows", "x64 Windows", "x64 Windows", Kind::Radio, 1 },
		{ "x64_Linux", "x64 Linux", "x64 Linux", Kind::Radio, 1 },
		{ "x64_MacOS", "x64 MacOS", "x64 MacOS", Kind::Radio, 1 },
		{ "aarch64", "aarch64", "aarch64", Kind::Radio, 1 },
		{ "wasm32", "wasm32", "wasm32", Kind::Radio, 1 },
		{ "", "", "", Kind::Separator, 0 },
		{ "dmd", "dmd", "dmd", Kind::Command, 0 },
		{ "ldc2", "ldc2", "ldc2", Kind::Command, 0, false, nullptr, &ldc_run_key },
		{ "Enable_betterC", "-betterC", "-betterC", Kind::Check, 0 },
		{ "Enable_main", "--main", "--main", Kind::Check, 0 },
		{ "Enable_rdmd", "Enable rdmd", "rdmdを有効にする", Kind::Check, 0, true },
		{ "", "", "", Kind::Separator, 0 },
		{ "dub", "dub", "dub", Kind::Command, 0, false, nullptr, &dub_run_key },
		{ "Enable_force", "--force", "--force", Kind::Check, 0 },
		{ "Enable_run", "Enable run", "runを有効にする", Kind::Check, 0, true },
		{ "", "", "", Kind::Separator, 0 },
		{ "Open project", "Open project", "プロジェクトを開く", Kind::Command, 0 },
		{ "Close project", "Close project", "プロジェクトを閉じる", Kind::Command, 0, true },
		{ "", "", "", Kind::Separator, 0 },
		{ "cd file directory", "cd file directory", "このファイルのディレクトリにcdする", Kind::Command, 0, false, nullptr, &cd_file_directory_key },
		{ "cd project directory", "cd project directory", "プロジェクトのディレクトリにcdする", Kind::Command, 0, false, nullptr, &cd_project_directory_key },
		{ "Search and cd dub directory from this file", "Search and cd dub directory from this file", "このファイルからDUBファイルを検索してcdする", Kind::Command, 0, false, nullptr, &search_dub_key },
		{ "Enable_cd_at_compile_time", "Enable cd at compile time", "コンパイル時、自動的にファイルの場所にcdする", Kind::Check, 0, true },
		{ "", "", "", Kind::Separator, 0 },
		{ "Open file directory", "Open file directory", "ファイルのディレクトリを開く", Kind::Command, 0 },
		{ "Open project directory", "Open project directory", "プロジェクトのディレクトリを開く", Kind::Command, 0 },
		{ "", "", "", Kind::Separator, 0 },
		{ "Auto run", "Auto run", "自動実行", Kind::Command, 0, false, nullptr, &auto_run_key },
		{ "", "", "", Kind::Separator, 0 },
		{ "Open Console", "Open Console", "コンソールを開く", Kind::Command, 0, false, nullptr, &open_console_key },
		{ "Close/Exit Console", "Close/Exit Console", "コンソールを閉じる", Kind::Command, 0, false, nullptr, &close_console_key },
		{ "Console Option", "Console Option", "コンソールオプション", Kind::Header, 0 },
		{ "Change Console", "Change Console", "コンソールの変更", Kind::Header, 1 },
		{ "cmd", "cmd", "cmd", Kind::Command, 2, true },
		{ "powershell_console", "PowerShell", "PowerShell", Kind::Command, 2 },
		{ "Open Console Option", "Open Console Option", "コンソールを開くときの動作", Kind::Header, 1 },
		{ "Enable_msvcEnv.bat", "Enable msvcEnv.bat", "msvcEnv.batの実行", Kind::Check, 2 },
		{ "Startup Option", "Startup Option", "起動時の動作", Kind::Header, 0 },
		{ "Enable_startup_console", "Enable startup console", "起動時にコンソールを開く", Kind::Check, 1 },
		{ "", "", "", Kind::Separator, 0 },
		{ "Open hello world folder", "Open hello world folder", "ハローワールドフォルダーを開く", Kind::Command, 0 },
		{ "Open config folder", "Open config folder", "configフォルダを開く", Kind::Command, 0 },
		{ "", "", "", Kind::Separator, 0 },
		{ "Web Sites", "Web Sites", "ウェブサイト", Kind::Header, 0 },
		{ "this plugin pages", "This plugin pages", "このプラグイン", Kind::Header, 1 },
		{ "plugin top", "Top", "トップ", Kind::Url, 2, false, "https://gitlab.com/dokutoku/rdmd-for-npp" },
		{ "NPP API", "Npp API", "Npp API", Kind::Header, 1 },
		{ "NPP API Project", "NPP API", "NPP API", Kind::Url, 2, false, "https://gitlab.com/dokutoku/npp-api" },
		{ "dlang pages", "dlang pages", "D言語", Kind::Header, 1 },
		{ "dlang top page", "Top", "トップ", Kind::Url, 2, false, "https://dlang.org/index.html" },
		{ "dlang spec page", "Spec", "言語リファレンス", Kind::Url, 2, false, "https://dlang.org/spec/spec.html" },
		{ "dlang phobos page", "Phobos", "Phobos", Kind::Url, 2, false, "https://dlang.org/phobos/index.html" },
		{ "dlang API page", "API", "APIドキュメント", Kind::Url, 2, false, "https://dlang.org/library/index.html" },
		{ "dub top page", "DUB", "DUB", Kind::Url, 2, false, "https://code.dlang.org/" },
		{ "dlang wiki page", "Wiki", "D言語 Wiki(英語)", Kind::Url, 2, false, "https://wiki.dlang.org/The_D_Programming_Language" },
		{ "dlang forum page", "Forum", "D言語フォーラム(英語)", Kind::Url, 2, false, "https://forum.dlang.org/" },
		{ "dlang download pages", "Downloads", "ダウンロードページ", Kind::Header, 2 },
		{ "dmd download page", "DMD", "DMD", Kind::Url, 3, false, "https://dlang.org/download.html" },
		{ "ldc download page", "LDC", "LDC", Kind::Url, 3, false, "https://github.com/ldc-developers/ldc/releases" },
		{ "GCC download pages", "GCC", "GCC", Kind::Header, 3 },
		{ "gcc download page", "GCC Top", "GCCトップ", Kind::Url, 4, false, "https://gcc.gnu.org" },
		{ "sygwin download page", "Cygwin", "Cygwin", Kind::Url, 4, false, "https://cygwin.com/install.html" },
		{ "mingw download page", "MinGw", "MinGw", Kind::Url, 4, false, "https://osdn.net/projects/mingw/releases/p15522" },
		{ "mingw-w64 download page", "mingw-w64", "mingw-w64", Kind::Url, 4, false, "http://mingw-w64.org/doku.php/download" },
		{ "vidusld download page", "VisualD", "VisualD", Kind::Url, 3, false, "https://github.com/dlang/visuald/releases" },
		{ "dokutoku pages", "Author", "作者", Kind::Header, 1 },
		{ "dokutoku project list", "project list", "プロジェクト一覧", Kind::Url, 2, false, "https://gitlab.com/dokutoku" },
		{ "dokutoku twitter page", "Twitter", "Twitter", Kind::Url, 2, false, "https://twitter.com/dokutoku3" },
		{ "donation", "donations", "寄付", Kind::Header, 2 },
		{ "dokutoku donation top page", "Top", "トップ", Kind::Url, 3, false, ja ? "https://dokutoku.gitlab.io/donation/donation-ja.html" : "https://dokutoku.gitlab.io/donation/donation-en.html" },
		{ "dokutoku wishlist page", "Amazon wishlist", "Amazon ほしいものリスト", Kind::Url, 3, false,
			ja ? "https://www.amazon.co.jp/hz/wishlist/ls/KMSF3MMFEUFD?type=wishlist&filter=unpurchased&sort=priority&viewType=list"
			   : "https://www.amazon.co.jp/hz/wishlist/ls/KMSF3MMFEUFD?type=wishlist&filter=unpurchased&sort=priority&viewType=list&language=en_US" },
		{ "dokutoku yggdore page", "Yggdore", "ユグドア", Kind::Url, 3, false, "https://dokutoku.gitlab.io/donation/yggdore_redirect.html" },
		{ "About", "About", "このプラグインについて", Kind::Command, 0 },
	};
	// clang-format on

	constexpr int MAX_FUNCS = 128;
	FuncItem funcItems[MAX_FUNCS];
	std::vector<bool> checked; // _init2Check of each item, as upstream reads it

	int indexOf(const char* id)
	{
		for (size_t i = 0; i < items.size(); i++)
			if (std::string(items[i].id) == id)
				return static_cast<int>(i);
		return -1;
	}
	bool isChecked(const char* id)
	{
		const int i = indexOf(id);
		return i >= 0 && checked[static_cast<size_t>(i)];
	}
	void setChecked(int i, bool on)
	{
		checked[static_cast<size_t>(i)] = on;
		funcItems[i]._init2Check = on;
		host().setMenuCheck(funcItems[i], on);
	}
	void setChecked(const char* id, bool on)
	{
		if (const int i = indexOf(id); i >= 0)
			setChecked(i, on);
	}
	// is_chid_menu_checked: one of a submenu's items is checked
	bool isChildChecked(const char* id)
	{
		const int h = indexOf(id);
		if (h < 0)
			return false;
		for (size_t i = static_cast<size_t>(h) + 1; i < items.size() && items[i].depth > items[static_cast<size_t>(h)].depth; i++)
			if (checked[i])
				return true;
		return false;
	}

	// ---- languages (npp-api's lang table, which is not in the tree) ----

	const std::map<int, QString> langExt = { { L_D, QStringLiteral(".d") }, { L_PHP, QStringLiteral(".php") }, { L_PYTHON, QStringLiteral(".py") },
		{ L_RUBY, QStringLiteral(".rb") }, { L_RUST, QStringLiteral(".rs") }, { L_C, QStringLiteral(".c") }, { L_CPP, QStringLiteral(".cpp") },
		{ L_JAVA, QStringLiteral(".java") }, { L_CS, QStringLiteral(".cs") }, { L_PERL, QStringLiteral(".pl") }, { L_LUA, QStringLiteral(".lua") },
		{ L_JAVASCRIPT, QStringLiteral(".js") }, { L_BASH, QStringLiteral(".sh") }, { L_TCL, QStringLiteral(".tcl") }, { L_R, QStringLiteral(".r") },
		{ L_HTML, QStringLiteral(".html") }, { L_XML, QStringLiteral(".xml") }, { L_JSON, QStringLiteral(".json") }, { L_GOLANG, QStringLiteral(".go") } };
	const std::map<int, QString> langExe = { { L_D, QStringLiteral("dmd") }, { L_PHP, QStringLiteral("php") }, { L_PYTHON, QStringLiteral("python3") },
		{ L_RUBY, QStringLiteral("ruby") }, { L_RUST, QStringLiteral("rustc") }, { L_PERL, QStringLiteral("perl") }, { L_LUA, QStringLiteral("lua") },
		{ L_JAVASCRIPT, QStringLiteral("node") }, { L_BASH, QStringLiteral("bash") }, { L_TCL, QStringLiteral("tclsh") }, { L_R, QStringLiteral("Rscript") },
		{ L_GOLANG, QStringLiteral("go") } };

	QString lang_to_ext(int lang)
	{
		const auto it = langExt.find(lang);
		return it == langExt.end() ? QString() : it->second;
	}
	int ext_to_lang(const QString& ext)
	{
		const QString e = ext.toLower();
		for (const auto& [lang, x] : langExt)
			if (x == e)
				return lang;
		if (e == QLatin1String(".py") || e == QLatin1String(".pyw"))
			return L_PYTHON;
		if (e == QLatin1String(".h") || e == QLatin1String(".hpp") || e == QLatin1String(".cc"))
			return L_CPP;
		if (e == QLatin1String(".bash"))
			return L_BASH;
		return L_EXTERNAL;
	}
	// is_p_lang: a language run by an interpreter or compiler of the table
	bool is_p_lang(int lang) { return langExe.count(lang) && lang != L_D; }
	QString lang_path(int lang)
	{
		const auto it = langExe.find(lang);
		return it == langExe.end() ? QString() : it->second;
	}
	QString lang_path(const QString& ext)
	{
		if (ext == QLatin1String(".dub"))
			return QStringLiteral("dub");
		if (ext == QLatin1String(".go"))
			return QStringLiteral("go");
		return lang_path(ext_to_lang(ext));
	}
	QString search_exe(const QString& name) { return QStandardPaths::findExecutable(name); }
	int currentLang()
	{
		LangType lang = L_TEXT;
		host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
		return lang;
	}
	bool is_known_lang(int lang) { return lang >= 0 && lang < L_EXTERNAL; }
	QString currentFilePath() { return QString::fromStdString(host().currentPath()); }
	QString currentDirectory()
	{
		std::vector<char> buffer(4096);
		host().npp(NPPM_GETCURRENTDIRECTORY_UTF8, buffer.size(), reinterpret_cast<LPARAM>(buffer.data()));
		return QString::fromUtf8(buffer.data());
	}
	void openFolder(const QString& dir) { nplx::openUrl(QUrl::fromLocalFile(dir).toString().toStdString()); }

	// ---- the console (console.d) ----

	QString shellQuote(const QString& s) { return QLatin1Char('"') + s + QLatin1Char('"'); }

	class Console : public QWidget
	{
	public:
		QString default_console_path;
		int x = 0, y = 0, width = 640, height = 480;
		QString current_path;
		bool is_powershell = false;

		Console() : QWidget(nullptr, Qt::Window)
		{
			setObjectName(QStringLiteral("RdmdConsole"));
			setWindowTitle(QString::fromUtf8(PLUGIN_NAME));
			setAttribute(Qt::WA_ShowWithoutActivating);
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(2, 2, 2, 2);
			_out = new QPlainTextEdit;
			_out->setObjectName(QStringLiteral("rdmdConsoleOutput"));
			_out->setReadOnly(true);
			_out->setFont(QFont(QStringLiteral("Monospace")));
			_out->setStyleSheet(QStringLiteral("QPlainTextEdit { background: black; color: #c0c0c0; }"));
			_in = new QLineEdit;
			_in->setObjectName(QStringLiteral("rdmdConsoleInput"));
			_in->setFont(QFont(QStringLiteral("Monospace")));
			layout->addWidget(_out, 1);
			layout->addWidget(_in);
			connect(_in, &QLineEdit::returnPressed, this, [this] {
				const QString line = _in->text();
				_in->clear();
				write(line);
			});
			_proc.setProcessChannelMode(QProcess::MergedChannels);
			connect(&_proc, &QProcess::readyRead, this, [this] { append(QString::fromLocal8Bit(_proc.readAll())); });
			connect(&_proc, &QProcess::finished, this, [this] {
				append(QString::fromLocal8Bit(_proc.readAll()));
				if (!_closing)
					close();
			});
		}

		bool is_opened() const { return _proc.state() != QProcess::NotRunning; }
		QString output() const { return _out->toPlainText(); }

		void set_position(int px, int py, int pw, int ph)
		{
			x = px;
			y = py;
			width = pw > 0 ? pw : 640;
			height = ph > 0 ? ph : 480;
		}

		void restore_console()
		{
			if (isMinimized())
				showNormal();
		}

		void new_console(const QString& custom = QString())
		{
			internal_new_console(custom);
			if (!current_path.isEmpty())
				cd(current_path);
			else
				exec_command(QStringLiteral("cd \"$HOME\""));
		}

		void cd(const QString& path)
		{
			if (path.isEmpty())
				return;
			if (!is_opened())
			{
				internal_new_console();
				if (!is_opened())
					return;
			}
			if (QFileInfo(path).isDir())
			{
				exec_command(QStringLiteral("cd ") + shellQuote(path));
				current_path = path;
			}
		}

		void exec_command(const QString& command)
		{
			if (!is_opened())
			{
				new_console();
				if (!is_opened())
					return;
			}
			restore_console();
			write(command);
		}
		void exec_command(const QString& exe, const QString& argv)
		{
			const QString amp = is_powershell ? QStringLiteral("&") : QString();
			exec_command(amp + shellQuote(exe) + (argv.isEmpty() ? QString() : QLatin1Char(' ') + argv));
		}
		void exec_command(const QString& exe, const QString& argv, const QString& file)
		{
			const QString amp = is_powershell ? QStringLiteral("&") : QString();
			exec_command(amp + shellQuote(exe) + (argv.isEmpty() ? QString() : QLatin1Char(' ') + argv) + QLatin1Char(' ') + shellQuote(file));
		}

		void close_console()
		{
			if (!is_opened())
				return;
			_closing = true;
			const QRect g = geometry();
			x = g.x();
			y = g.y();
			width = g.width();
			height = g.height();
			write(QStringLiteral("exit"));
			if (!_proc.waitForFinished(2000))
			{
				_proc.kill();
				_proc.waitForFinished(1000);
			}
			hide();
			_closing = false;
		}

	protected:
		void closeEvent(QCloseEvent* e) override
		{
			// upstream removes the console's close button: Close/Exit Console ends it
			if (is_opened() && !_closing)
				close_console();
			e->accept();
		}

	private:
		void internal_new_console(const QString& custom = QString());

		void append(const QString& text)
		{
			if (text.isEmpty())
				return;
			_out->moveCursor(QTextCursor::End);
			_out->insertPlainText(text);
			_out->verticalScrollBar()->setValue(_out->verticalScrollBar()->maximum());
		}

		void write(const QString& line)
		{
			append(QStringLiteral("> ") + line + QLatin1Char('\n'));
			_proc.write((line + QLatin1Char('\n')).toLocal8Bit());
		}

		QPlainTextEdit* _out {};
		QLineEdit* _in {};
		QProcess _proc;
		bool _closing = false;
	};

	QPointer<Console> r_console;
	Console& console()
	{
		if (!r_console)
			r_console = new Console;
		return *r_console;
	}

	QString defaultShell()
	{
		const QString shell = qEnvironmentVariable("SHELL");
		return shell.isEmpty() ? QStringLiteral("/bin/sh") : shell;
	}

	void Console::internal_new_console(const QString& custom)
	{
		if (is_opened())
			close_console();
		if (default_console_path.isEmpty())
			default_console_path = defaultShell();
		if (!custom.isEmpty())
			default_console_path = custom;
		const QString base = QFileInfo(default_console_path).baseName().toLower();
		is_powershell = base == QLatin1String("pwsh") || base == QLatin1String("powershell");
		_out->clear();
		const QStringList args = is_powershell ? QStringList { QStringLiteral("-NoLogo"), QStringLiteral("-NoExit"), QStringLiteral("-Command"), QStringLiteral("-") } : QStringList();
		_proc.start(default_console_path, args);
		if (!_proc.waitForStarted(5000))
		{
			msgbox(QStringLiteral("Could not start the console: ") + default_console_path + QStringLiteral("\n") + _proc.errorString());
			return;
		}
		const bool nomove = (x == 0 && y == 0);
		if (!nomove)
			move(std::max(0, x), std::max(0, y));
		resize(width, height);
		show();
		if (isChecked("Enable_msvcEnv.bat"))
		{
			const QString msvc = search_exe(QStringLiteral("msvcEnv.bat"));
			if (!msvc.isEmpty())
				exec_command(msvc + (isChecked("x64") ? QStringLiteral(" x64") : QString()));
		}
	}

	// ---- the project (project.d) ----

	struct Project
	{
		QString file_name, project_path, project_directory;
		void load(const QString& path)
		{
			if (!QFileInfo(path).isFile())
			{
				msgbox(QStringLiteral("Unknown project file path"));
				close();
				return;
			}
			file_name = QFileInfo(path).fileName();
			project_directory = QFileInfo(path).absolutePath();
			project_path = path;
			setChecked("Open project", true);
			setChecked("Close project", false);
		}
		void close()
		{
			file_name.clear();
			project_directory.clear();
			project_path.clear();
			setChecked("Close project", true);
			setChecked("Open project", false);
		}
	} current_project;

	// ---- compiler options (dlang_option.d) ----

	void add_option(QString& out, const QString& opt)
	{
		if (!out.isEmpty())
			out += QLatin1Char(' ');
		out += opt;
	}

	const std::vector<std::pair<const char*, std::pair<const char*, const char*>>> buildOptions = {
		{ "build_plain", { "", "" } },
		{ "build_debug", { "-debug -g", "--d-debug -g" } },
		{ "build_release", { "-release -O -inline", "--release --O2" } },
		{ "build_release_debug", { "-release -O -inline -g", "--release --O2 -g" } },
		{ "build_release_nobounds", { "-release -O -inline -boundscheck=off", "--release --O2 --boundscheck=off" } },
		{ "build_unittest", { "-unittest -debug -g", "--unittest --d-debug -g" } },
		{ "build_docs", { "-o- -c -Dddocs", "--o- -c --Dd=docs" } },
		{ "build_ddox", { "-o- -c -Df__dummy.html -Xfdocs.json", "--o- -c --Df=__dummy.html --Xf=docs.json" } },
		{ "build_profile", { "-profile -O -inline -g", "" } },
		{ "build_profile_gc", { "-profile=gc -g", "" } },
		{ "build_cov", { "-cov -g", "--cov -g" } },
		{ "build_unittest_cov", { "-unittest -cov -debug -g", "--unittest --cov --d-debug -g" } },
		{ "build_syntax", { "-o-", "--o-" } },
	};

	QString dmd_path()
	{
		const QString found = search_exe(lang_path(L_D));
		return found.isEmpty() ? lang_path(L_D) : found;
	}
	QString ldc2_path() { return search_exe(QStringLiteral("ldc2")); }
	QString dmd_rdmd_path()
	{
		const QString p = dmd_path();
		return QDir::isAbsolutePath(p) ? QFileInfo(p).absolutePath() + QStringLiteral("/rdmd") : p;
	}
	QString ldc2_rdmd_path()
	{
		const QString p = ldc2_path();
		return QDir::isAbsolutePath(p) ? QFileInfo(p).absolutePath() + QStringLiteral("/rdmd") : p;
	}

	bool is_ldc2_windows_cross_compiling()
	{
		return isChecked("compiler_ldc2") && isChildChecked("ldc2 cross compiling") && (isChecked("x32_Windows") || isChecked("x64_Windows"));
	}

	QString dmd_option(const QString& input)
	{
		QString out = input;
		if (isChecked("x32"))
			add_option(out, isChecked("Enable_mscoff") ? QStringLiteral("-m32mscoff") : QStringLiteral("-m32"));
		else if (isChecked("x64"))
			add_option(out, QStringLiteral("-m64"));
		if (isChecked("Enable_betterC"))
			add_option(out, QStringLiteral("-betterC"));
		for (const auto& [id, opts] : buildOptions)
			if (isChecked(id))
			{
				if (*opts.first)
					add_option(out, QString::fromLatin1(opts.first));
				break;
			}
		if (isChecked("Enable_main"))
			add_option(out, QStringLiteral("-main"));
		if (isChecked("Enable_rdmd") && !QDir::isAbsolutePath(dmd_path()))
			add_option(out, QStringLiteral("-run"));
		return out;
	}

	QString ldc_option(const QString& input)
	{
		QString out = input;
		if (isChildChecked("ldc2 cross compiling"))
		{
			const std::pair<const char*, const char*> triples[] = { { "x32_Windows", "--mtriple=i686-windows-msvc" }, { "x64_Windows", "--mtriple=x86_64-windows-msvc" },
				{ "x64_Linux", "--mtriple=x86_64-linux-gnu" }, { "x64_MacOS", "--mtriple=x86_64-apple-darwin16.7.0" }, { "aarch64", "--mtriple=aarch64-linux-gnu" },
				{ "wasm32", "--mtriple=wasm32-unknown-unknown-webassembly --betterC -L-export-dynamic" } };
			for (const auto& [id, opt] : triples)
				if (isChecked(id))
				{
					add_option(out, QString::fromLatin1(opt));
					break;
				}
		}
		else if (isChecked("x32"))
			add_option(out, QStringLiteral("--m32"));
		else if (isChecked("x64"))
			add_option(out, QStringLiteral("--m64"));
		if (isChecked("Enable_betterC") && !isChecked("wasm32"))
			add_option(out, QStringLiteral("--betterC"));
		for (const auto& [id, opts] : buildOptions)
			if (isChecked(id))
			{
				if (*opts.second)
					add_option(out, QString::fromLatin1(opts.second));
				break;
			}
		if (isChecked("Enable_main") && !isChecked("wasm32"))
			add_option(out, QStringLiteral("--main"));
		if (isChecked("Enable_rdmd") && !(isChildChecked("ldc2 cross compiling") && !is_ldc2_windows_cross_compiling()) && !QDir::isAbsolutePath(ldc2_path()))
			add_option(out, QStringLiteral("--run"));
		return out;
	}

	QString dub_option(const QString& input)
	{
		QString out;
		const bool cross = isChecked("compiler_ldc2") && isChildChecked("ldc2 cross compiling");
		if (isChecked("Enable_run") && !(cross && !isChecked("x32_Windows") && !isChecked("x64_Windows")))
			add_option(out, QStringLiteral("run"));
		else
			add_option(out, QStringLiteral("build"));
		if (cross)
		{
			const std::pair<const char*, const char*> archs[] = { { "x32_Windows", "--arch=i686-windows-msvc" }, { "x64_Windows", "--arch=x86_64-windows-msvc" },
				{ "x64_Linux", "--arch=x86_64-linux-gnu" }, { "x64_MacOS", "--arch=x86_64-apple-darwin16.7.0" }, { "aarch64", "--arch=aarch64-linux-gnu" },
				{ "wasm32", "--arch=wasm32-unknown-unknown-webassembly" } };
			for (const auto& [id, opt] : archs)
				if (isChecked(id))
				{
					add_option(out, QString::fromLatin1(opt));
					break;
				}
		}
		else if (isChecked("x32"))
			add_option(out, isChecked("Enable_mscoff") && !isChecked("compiler_ldc2") ? QStringLiteral("--arch=x86_mscoff") : QStringLiteral("--arch=x86"));
		else if (isChecked("x64"))
			add_option(out, QStringLiteral("--arch=x86_64"));
		if (isChecked("compiler_dmd"))
			add_option(out, QStringLiteral("--compiler=") + dmd_path());
		else if (isChecked("compiler_ldc2"))
			add_option(out, QStringLiteral("--compiler=") + ldc2_path());
		if (isChecked("Enable_force"))
			add_option(out, QStringLiteral("--force"));
		if (!input.isEmpty())
			add_option(out, input);
		for (const auto& [id, opts] : buildOptions)
			if (isChecked(id))
			{
				add_option(out, QStringLiteral("--build=") + QString::fromLatin1(id + 6).replace(QLatin1Char('_'), QLatin1Char('-')));
				break;
			}
		return out;
	}

	// ---- actions (auto_action.d) ----

	void dmd_command(const QString& file)
	{
		console().exec_command(isChecked("Enable_rdmd") ? dmd_rdmd_path() : dmd_path(), dmd_option(QString()), file);
	}

	void ldc2_command(const QString& file)
	{
		const QString exe = isChecked("Enable_rdmd") && !(isChildChecked("ldc2 cross compiling") && !is_ldc2_windows_cross_compiling()) ? ldc2_rdmd_path() : ldc2_path();
		if (exe.isEmpty())
		{
			msgbox(QString::fromUtf8(LDC_NOT_FOUND));
			return;
		}
		console().exec_command(exe, ldc_option(QString()), file);
	}

	void dlang_command(const QString& file)
	{
		if (isChecked("compiler_ldc2"))
			ldc2_command(file);
		else
			dmd_command(file);
	}

	void cd_action_file()
	{
		if (isChecked("Enable_cd_at_compile_time"))
			console().cd(currentDirectory());
	}

	void save() { host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_SAVE); }

	void dlang_action(bool ldc)
	{
		if (currentLang() != L_D)
			host().npp(NPPM_SETCURRENTLANGTYPE, 0, L_D);
		save();
		cd_action_file();
		const QString path = currentFilePath();
		if (!path.isEmpty() && QFileInfo(path).isFile())
		{
			if (ldc)
				ldc2_command(path);
			else
				dmd_command(path);
		}
	}

	// the nearest of the build files from the file's folder up
	QString search_make(const QString& absolutePath, const QStringList& names)
	{
		QDir dir = QFileInfo(absolutePath).absoluteDir();
		while (true)
		{
			for (const QString& n : names)
				if (QFileInfo(dir.filePath(n)).isFile())
					return QDir::cleanPath(dir.filePath(n));
			if (dir.isRoot() || !dir.cdUp())
				return QString();
		}
	}

	void auto_action(const QString& path, int lang)
	{
		if (QFileInfo(path).fileName() == QLatin1String("dub.json"))
		{
			console().exec_command(lang_path(QStringLiteral(".dub")), dub_option(QString()));
			return;
		}
		if (lang == L_D)
		{
			cd_action_file();
			dlang_command(path);
			return;
		}
		const QString extension = QFileInfo(path).suffix().isEmpty() ? QString() : QLatin1Char('.') + QFileInfo(path).suffix();
		QString exe;
		if (is_p_lang(lang))
			exe = lang_path(lang);
		else
		{
			const int byExt = ext_to_lang(extension);
			if (byExt != L_EXTERNAL)
				host().npp(NPPM_SETCURRENTLANGTYPE, 0, byExt);
			if (byExt == L_D)
			{
				cd_action_file();
				dlang_command(path);
				return;
			}
			exe = lang_path(extension);
			if (extension == QLatin1String(".go"))
			{
				console().exec_command(exe, isChecked("Enable_rdmd") ? QStringLiteral("run") : QStringLiteral("build"), path);
				return;
			}
		}
		if (!exe.isEmpty())
		{
			cd_action_file();
			console().exec_command(exe, QString(), path);
		}
	}

	// ---- commands (menu_commands.d, auto_menu_commands.d) ----

	QString load_default_p_text(const QString& ext)
	{
		static const QStringList known { QStringLiteral(".d"), QStringLiteral(".go"), QStringLiteral(".php"), QStringLiteral(".py"), QStringLiteral(".rb"), QStringLiteral(".rs") };
		if (!known.contains(ext))
			return QString();
		QFile f(pluginDir() + QStringLiteral("/template_files/hello") + ext);
		return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
	}

	QString hello_text_for(const QString& ext)
	{
		const QString user = configDir() + QStringLiteral("/rdmd/hello/hello") + ext;
		QFile f(user);
		if (QFileInfo(user).isFile() && f.open(QIODevice::ReadOnly))
			return QString::fromUtf8(f.readAll());
		return load_default_p_text(ext);
	}

	void new_hello_document(const QString& text, int lang)
	{
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FORMAT_CONV2_AS_UTF_8);
		if (is_known_lang(lang))
			host().npp(NPPM_SETCURRENTLANGTYPE, 0, lang);
		const QByteArray utf8 = text.toUtf8();
		host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(utf8.constData()));
	}

	void create_hello()
	{
		const int lang = currentLang();
		QString ext;
		const QString name = QFileInfo(currentFilePath()).fileName();
		if (name.contains(QLatin1Char('.')))
			ext = QLatin1Char('.') + QFileInfo(name).suffix().toLower();
		if (ext.isEmpty())
			ext = lang_to_ext(lang);
		const QString text = ext.isEmpty() ? QString() : hello_text_for(ext);
		new_hello_document(text, lang);
	}

	void auto_create_hello(int lang, const QString& extOverride = QString())
	{
		const QString ext = extOverride.isEmpty() ? lang_to_ext(lang) : extOverride;
		if (ext.isEmpty())
			return;
		new_hello_document(hello_text_for(ext), extOverride.isEmpty() ? lang : ext_to_lang(ext));
	}

	void open_hello()
	{
		const QString dir = configDir() + QStringLiteral("/rdmd/hello");
		if (!QFileInfo(dir).isDir() && !QDir().mkpath(dir))
		{
			msgbox(QStringLiteral("Unknown hello directory"));
			return;
		}
		openFolder(dir);
	}

	void dub_run()
	{
		QString dub;
		if (isChecked("compiler_ldc2"))
		{
			const QString ldc = ldc2_path();
			dub = QDir::isAbsolutePath(ldc) ? QFileInfo(ldc).absolutePath() + QStringLiteral("/dub") : QStringLiteral("dub");
		}
		else
			dub = lang_path(QStringLiteral(".dub"));
		save();
		console().exec_command(dub, dub_option(QString()));
	}

	void search_dub()
	{
		const QString file = currentFilePath();
		if (file.isEmpty() || !QDir::isAbsolutePath(file))
			return;
		const QString path = search_make(file, { QStringLiteral("dub.json"), QStringLiteral("dub.sdl") });
		if (!path.isEmpty())
		{
			console().cd(QFileInfo(path).absolutePath());
			current_project.load(path);
		}
	}

	void open_project()
	{
		QString initial;
		if (!current_project.project_path.isEmpty())
			initial = current_project.project_directory;
		else if (r_console && !r_console->current_path.isEmpty())
			initial = r_console->current_path;
		while (!initial.isEmpty() && !QFileInfo(initial).isDir())
			initial = QFileInfo(initial).absolutePath();
		if (initial.isEmpty())
			initial = QDir::homePath();
		QFileDialog dlg(mainWindow(), QString(), initial, QStringLiteral("D Project file (*.json *.sdl);;All file (*)"));
		dlg.setObjectName(QStringLiteral("RdmdOpenProject"));
		dlg.setFileMode(QFileDialog::ExistingFile);
		if (dlg.exec() == QDialog::Accepted && !dlg.selectedFiles().isEmpty())
			current_project.load(dlg.selectedFiles().constFirst());
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "License: GPL", mainWindow());
	}

	// a check item: a radio among its submenu's items (mixin_group_menu_checked), x32 and x64 exclude each other
	// (mixin_menu_index_change_check!(x32, x64)), the others toggle
	void toggleCheck(int i)
	{
		const Item& it = items[static_cast<size_t>(i)];
		if (it.kind == Kind::Radio)
		{
			int first = i, last = i;
			while (first > 0 && items[static_cast<size_t>(first - 1)].depth >= it.depth && items[static_cast<size_t>(first - 1)].kind == Kind::Radio)
				first--;
			while (last + 1 < static_cast<int>(items.size()) && items[static_cast<size_t>(last + 1)].kind == Kind::Radio && items[static_cast<size_t>(last + 1)].depth == it.depth)
				last++;
			for (int j = first; j <= last; j++)
				setChecked(j, j == i);
			return;
		}
		const bool on = !checked[static_cast<size_t>(i)];
		setChecked(i, on);
		if (on && std::string(it.id) == "x32")
			setChecked("x64", false);
		else if (on && std::string(it.id) == "x64")
			setChecked("x32", false);
	}

	void consoleRadio(const char* id)
	{
		setChecked("cmd", std::string(id) == "cmd");
		setChecked("powershell_console", std::string(id) == "powershell_console");
	}

	void run(int i)
	{
		const Item& it = items[static_cast<size_t>(i)];
		const std::string id = it.id;
		if (it.kind == Kind::Check || it.kind == Kind::Radio)
			return toggleCheck(i);
		if (it.kind == Kind::Url)
			return nplx::openUrl(it.url);
		if (it.kind != Kind::Command)
			return;
		if (id == "New file from current lang")
			create_hello();
		else if (id == "D hello")
			auto_create_hello(L_D);
		else if (id == "Go hello")
			auto_create_hello(L_EXTERNAL, QStringLiteral(".go"));
		else if (id == "PHP hello")
			auto_create_hello(L_PHP);
		else if (id == "Python hello")
			auto_create_hello(L_PYTHON);
		else if (id == "Ruby hello")
			auto_create_hello(L_RUBY);
		else if (id == "Rust hello")
			auto_create_hello(L_RUST);
		else if (id == "dmd")
			dlang_action(false);
		else if (id == "ldc2")
			dlang_action(true);
		else if (id == "dub")
			dub_run();
		else if (id == "Open project")
			open_project();
		else if (id == "Close project")
			current_project.close();
		else if (id == "cd file directory")
		{
			const QString dir = currentDirectory();
			if (!dir.isEmpty())
				console().cd(dir);
		}
		else if (id == "cd project directory")
		{
			if (!current_project.project_directory.isEmpty())
				console().cd(current_project.project_directory);
		}
		else if (id == "Search and cd dub directory from this file")
			search_dub();
		else if (id == "Open file directory")
		{
			const QString dir = currentDirectory();
			if (!dir.isEmpty())
				openFolder(dir);
		}
		else if (id == "Open project directory")
		{
			if (!current_project.project_directory.isEmpty())
				openFolder(current_project.project_directory);
		}
		else if (id == "Auto run")
		{
			save();
			const QString path = currentFilePath();
			if (path.isEmpty() || !QFileInfo(path).isFile())
				return;
			auto_action(path, currentLang());
		}
		else if (id == "Open Console")
		{
			if (console().is_opened())
				console().restore_console();
			else
				console().new_console();
		}
		else if (id == "Close/Exit Console")
			console().close_console();
		else if (id == "cmd")
		{
			console().new_console(defaultShell());
			consoleRadio("cmd");
		}
		else if (id == "powershell_console")
		{
			QString ps = search_exe(QStringLiteral("pwsh"));
			if (ps.isEmpty())
				ps = search_exe(QStringLiteral("powershell"));
			console().new_console(ps.isEmpty() ? QStringLiteral("pwsh") : ps);
			consoleRadio("powershell_console");
		}
		else if (id == "Open hello world folder")
			open_hello();
		else if (id == "Open config folder")
			openFolder(configDir());
		else if (id == "About")
			about();
	}

	template<int I> void call() { run(I); }
	template<int... I> constexpr std::array<PFUNCPLUGINCMD, sizeof...(I)> makeCalls(std::integer_sequence<int, I...>) { return { &call<I>... }; }
	const auto calls = makeCalls(std::make_integer_sequence<int, MAX_FUNCS> {});

	struct Init
	{
		Init()
		{
			checked.assign(items.size(), false);
			for (size_t i = 0; i < items.size(); i++)
			{
				const Item& it = items[i];
				nplx::setItemName(funcItems[i], ja ? it.jp : it.en);
				funcItems[i]._pFunc = it.kind == Kind::Separator ? nullptr : calls[i];
				funcItems[i]._init2Check = it.init;
				funcItems[i]._pShKey = it.key;
				checked[i] = it.init;
			}
		}
	} init;

	// the submenus, from the flat items (depths of the table)
	void buildSubmenus()
	{
		auto* plugins = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU));
		if (!plugins)
			return;
		QMenu* mine = nullptr;
		for (QAction* a : plugins->actions())
			if (QMenu* m = a->menu())
				for (QAction* b : m->actions())
					if (b->data().toInt() == funcItems[0]._cmdID)
						mine = m;
		if (!mine)
			return;
		const QList<QAction*> flat = mine->actions();
		if (flat.size() < static_cast<int>(items.size()))
			return;
		std::vector<QMenu*> stack { mine };
		for (size_t i = 0; i < items.size(); i++)
		{
			const Item& it = items[i];
			QAction* action = flat[static_cast<int>(i)];
			while (static_cast<int>(stack.size()) > it.depth + 1)
				stack.pop_back();
			QMenu* parent = stack.back();
			if (parent != mine)
			{
				mine->removeAction(action);
				parent->addAction(action);
			}
			if (it.kind == Kind::Header)
			{
				// the item becomes the submenu (upstream: a popup menu in place of the item)
				auto* sub = new QMenu(action->text(), parent);
				sub->setObjectName(QStringLiteral("rdmdMenu_") + QString::fromLatin1(it.id));
				parent->insertMenu(action, sub);
				parent->removeAction(action);
				stack.push_back(sub);
			}
			else if (it.kind == Kind::Check || it.kind == Kind::Radio || it.init)
				host().setMenuCheck(funcItems[i], checked[i]);
		}
	}

	// ---- settings (plugin_dll.d, common_config.d): rdmd/rdmd.ini [rdmd_for_npp] ----

	nplx::Settings& config()
	{
		static nplx::Settings s("rdmd/rdmd.ini");
		return s;
	}
	const std::string SECTION = "rdmd_for_npp";
	bool readBool(const char* key)
	{
		const std::string v = config().get(SECTION, key);
		return v == "true" || v == "1";
	}

	void pluginSetInfo()
	{
		QDir().mkpath(configDir() + QStringLiteral("/rdmd/hello"));
		config().load();
		if (!readBool("first_message"))
			msgbox(QString::fromUtf8(FIRST_MESSAGE));
		console().set_position(config().getInt(SECTION, "previous_x", 0), config().getInt(SECTION, "previous_y", 0), config().getInt(SECTION, "previous_width", 640),
			config().getInt(SECTION, "previous_height", 480));
		const QString dir = QString::fromStdString(config().get(SECTION, "current_directory"));
		if (!dir.isEmpty() && QDir::isAbsolutePath(dir) && QFileInfo(dir).isDir())
			console().current_path = dir;
		const QString consolePath = QString::fromStdString(config().get(SECTION, "console_path"));
		if (!consolePath.isEmpty())
			console().default_console_path = consolePath;
		const QString projectFile = QString::fromStdString(config().get(SECTION, "project_file"));
		if (!projectFile.isEmpty())
			current_project.load(projectFile);
		const bool startup = readBool("enable_startup_console");
		setChecked("Enable_startup_console", startup);
		if (startup)
			console().new_console();
	}

	void write_rdmd_config()
	{
		nplx::Settings& s = config();
		if (r_console && !r_console->current_path.isEmpty())
			s.set(SECTION, "current_directory", r_console->current_path.toStdString());
		s.setInt(SECTION, "previous_x", r_console ? r_console->x : 0);
		s.setInt(SECTION, "previous_y", r_console ? r_console->y : 0);
		s.setInt(SECTION, "previous_width", r_console ? r_console->width : 640);
		s.setInt(SECTION, "previous_height", r_console ? r_console->height : 480);
		s.set(SECTION, "console_path", r_console ? r_console->default_console_path.toStdString() : std::string());
		s.set(SECTION, "project_file", current_project.file_name.isEmpty() ? std::string() : current_project.project_path.toStdString());
		s.set(SECTION, "first_message", "true");
		s.set(SECTION, "enable_startup_console", isChecked("Enable_startup_console") ? "true" : "false");
		s.save();
	}

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				buildSubmenus();
				pluginSetInfo();
				break;
			case NPPN_SHUTDOWN:
				if (r_console)
				{
					r_console->close_console();
					write_rdmd_config();
					delete r_console;
				}
				else
					write_rdmd_config();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }

	int funcCount() { return static_cast<int>(items.size()); }
}

NPLX_PLUGIN_ENTRY_POINTS(PLUGIN_NAME, funcItems, funcCount(), notify, message)
