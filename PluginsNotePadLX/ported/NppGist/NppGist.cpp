// NppGist 1.0 - create, open, update, rename and delete GitHub gists
// Copyright (c) Ivan Kochurkin (KvanTTT), Apache License 2.0 (see LICENSE)
// https://github.com/KvanTTT/NppGist
//
// A C++/Qt rewrite of upstream's C# plugin (Main.cs, GitHubService.cs, AccessToken.cs, Lists.cs, Utils.cs,
// Forms/*): the same menu (Access Token, Manage Gists with its toolbar button, About), the same dialogs and
// messages, the same GitHub REST calls (api.github.com, "Authorization: Token <token>", 5 s timeout) and the same
// NppGist.ini [Settings] keys (Login, AccessToken, SaveToLocal, CloseOpenDialog/CloseSaveDialog,
// SecretGistBackgroundColor, SecretGistForegroundColor, GistsPerPage). Files saved locally go to
// <Documents>/NppGist, one folder per gist with several files.
//
// NPLX: the access token is kept in the desktop keyring (libsecret; AccessToken=keyring: in the ini); without a
//       keyring it is kept until NotePadLX is closed (upstream: AES with a key made from the motherboard and CPU
//       serial numbers, read through WMI).
// NPLX: "Save to Local" starts as saved in SaveToLocal, and "Close Dialog" is read from the key it is written to
//       (CloseSaveDialog, then upstream's CloseOpenDialog); upstream always started them unchecked/from the other key.
// NPLX: an HTTP error from GitHub is reported with GitHub's message (upstream reads the error body as a gist).
// NPLX: the gist is opened in a new tab directly (upstream goes through the clipboard).
// NPLX: file names keep upstream's (Windows) invalid characters, so local copies are named as on Windows.
// NPLX: there is no GitHub language detection any more (as upstream notes): the Language list is informative.

#include "NplxPluginKit.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "menuCmdID.h"

#include <dlfcn.h>
#include <map>
#include <optional>
#include <vector>

using nplx::host;

namespace
{
	constexpr const char* kPluginName = "NppGist";
	const QString kGistUrl = QStringLiteral("https://gist.github.com");
	const QString kAllGistsKey = QStringLiteral("allgists");
	constexpr const char* kKeyringMarker = "keyring:";

	enum Cmd
	{
		TokenCmd = 0,
		ManageCmd,
		AboutCmd,
		CmdCount
	};
	FuncItem g_funcs[CmdCount];

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	// the folder of NppGist.so (the icons)
	QString pluginDir()
	{
		Dl_info info{};
		if (!dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return QString();
		return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// settings (Main.CommandMenuInit)

	QString g_login;
	QString g_token;
	bool g_saveLocally = true;
	bool g_closeDialog = true;
	QColor g_secretBack = QColor(248, 238, 199);
	QColor g_secretFore = QColor(161, 136, 43);
	int g_gistsPerPage = 30;

	nplx::Settings& ini()
	{
		static nplx::Settings s(kPluginName);
		return s;
	}

	void writeSetting(const char* key, const QString& value)
	{
		ini().load();
		ini().set("Settings", key, value.toStdString());
		ini().save();
	}

	// ERPHelper's libsecret binding, loaded at run time
	struct Keyring
	{
		struct Schema
		{
			const char* name;
			int flags;
			struct
			{
				const char* name;
				int type;
			} attributes[32];
			int r[8];
		};
		using Store = int (*)(const Schema*, const char*, const char*, const char*, void*, void**, ...);
		using Lookup = char* (*)(const Schema*, void*, void**, ...);
		using Clear = int (*)(const Schema*, void*, void**, ...);
		using Free = void (*)(char*);
		Store store = nullptr;
		Lookup lookup = nullptr;
		Clear clear = nullptr;
		Free free = nullptr;
		Schema schema{"org.notepadlx.NppGist", 0, {{"key", 0}, {nullptr, 0}}, {}};

		Keyring()
		{
			if (qEnvironmentVariableIsSet("NPLX_NO_KEYRING"))
				return;
			void* h = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
			if (!h)
				return;
			store = reinterpret_cast<Store>(dlsym(h, "secret_password_store_sync"));
			lookup = reinterpret_cast<Lookup>(dlsym(h, "secret_password_lookup_sync"));
			clear = reinterpret_cast<Clear>(dlsym(h, "secret_password_clear_sync"));
			free = reinterpret_cast<Free>(dlsym(h, "secret_password_free"));
		}
		bool ok() const { return store && lookup && clear && free; }
		bool save(const QString& value)
		{
			if (!ok())
				return false;
			void* error = nullptr;
			if (value.isEmpty())
			{
				clear(&schema, nullptr, &error, "key", "access_token", nullptr);
				return true;
			}
			return store(&schema, nullptr, "NppGist: GitHub access token", value.toUtf8().constData(), nullptr, &error, "key", "access_token", nullptr) && !error;
		}
		QString load()
		{
			if (!ok())
				return QString();
			void* error = nullptr;
			char* p = lookup(&schema, nullptr, &error, "key", "access_token", nullptr);
			const QString r = p ? QString::fromUtf8(p) : QString();
			if (p)
				free(p);
			return r;
		}
	};
	Keyring& keyring()
	{
		static Keyring k;
		return k;
	}

	QColor argbColor(int argb) { return QColor::fromRgba(static_cast<QRgb>(static_cast<quint32>(argb))); }
	int toArgb(const QColor& c) { return static_cast<int>(static_cast<quint32>(c.rgba())); }

	void loadSettings()
	{
		static bool loaded = false;
		if (loaded || !host().data()._nppHandle)
			return;
		loaded = true;
		nplx::Settings& s = ini();
		s.load();
		g_login = QString::fromStdString(s.get("Settings", "Login"));
		const QString stored = QString::fromStdString(s.get("Settings", "AccessToken"));
		g_token = stored == QLatin1String(kKeyringMarker) ? keyring().load() : QString(); // an upstream (Windows) token cannot be decrypted here
		g_saveLocally = s.getInt("Settings", "SaveToLocal", 1) != 0;
		g_closeDialog = s.getInt("Settings", "CloseSaveDialog", s.getInt("Settings", "CloseOpenDialog", 1)) != 0;
		g_secretBack = argbColor(s.getInt("Settings", "SecretGistBackgroundColor", toArgb(g_secretBack)));
		g_secretFore = argbColor(s.getInt("Settings", "SecretGistForegroundColor", toArgb(g_secretFore)));
		g_gistsPerPage = s.getInt("Settings", "GistsPerPage", g_gistsPerPage);
	}

	QString userDataDir()
	{
		return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/NppGist");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Lists.cs

	// Path.GetInvalidFileNameChars() of Windows
	bool invalidFilenameChar(QChar c)
	{
		return c.unicode() < 32 || QStringLiteral("\"<>|:*?\\/").contains(c);
	}

	const std::vector<std::pair<const char*, LangType>>& gistNppLangs()
	{
		static const std::vector<std::pair<const char*, LangType>> langs = {
			{"Text", L_TEXT}, {"PHP", L_PHP}, {"C", L_C}, {"C++", L_CPP}, {"C#", L_CS}, {"Objective-C", L_OBJC}, {"JAVA", L_JAVA},
			{"HTML", L_HTML}, {"HTML+Django", L_HTML}, {"HTML+ERB", L_HTML}, {"HTML+PHP", L_HTML}, {"RHTML", L_HTML}, {"XML", L_XML},
			{"Makefile", L_MAKEFILE}, {"Pascal", L_PASCAL}, {"Batchfile", L_BATCH}, {"INI", L_INI}, {"AsciiDoc", L_ASCII}, {"ASP", L_ASP},
			{"SQL", L_SQL}, {"Visual Basic", L_VB}, {"BlitzBasic", L_VB}, {"RealBasic", L_VB}, {"JavaScript", L_JAVASCRIPT}, {"JSON", L_JAVASCRIPT},
			{"JSON5", L_JAVASCRIPT}, {"CSS", L_CSS}, {"Perl", L_PERL}, {"Perl6", L_PERL}, {"Python", L_PYTHON}, {"Lua", L_LUA}, {"TeX", L_TEX},
			{"FORTRAN", L_FORTRAN}, {"ActionScript", L_FLASH}, {"NSIS", L_NSIS}, {"Tcl", L_TCL}, {"Common Lisp", L_LISP},
			{"Emacs Lisp", L_LISP}, {"Scheme", L_SCHEME}, {"Assembly", L_ASM}, {"Parrot Assembly", L_ASM}, {"DCPU-16 ASM", L_ASM},
			{"Diff", L_DIFF}, {"PostScript", L_PS}, {"Ruby", L_RUBY}, {"Ragel in Ruby Host", L_RUBY}, {"Smalltalk", L_SMALLTALK},
			{"VHDL", L_VHDL}, {"AutoIt", L_AU3}, {"OCaml", L_CAML}, {"Ada", L_ADA}, {"Verilog", L_VERILOG}, {"Matlab", L_MATLAB},
			{"Haskell", L_HASKELL}, {"Inno Setup", L_INNO}, {"CMake", L_CMAKE}, {"YAML", L_YAML}, {"COBOL", L_COBOL}, {"D", L_D},
			{"PowerShell", L_POWERSHELL}, {"R", L_R}, {"Java Server Pages", L_JSP}, {"CoffeeScript", L_EXTERNAL},
		};
		return langs;
	}

	std::optional<LangType> nppLangOfGist(const QString& language)
	{
		for (const auto& [name, lang] : gistNppLangs())
			if (language == QLatin1String(name))
				return lang;
		return std::nullopt;
	}

	const QStringList& gistLangs()
	{
		static const QStringList langs = QStringLiteral(
			"Text|ActionScript|C|C#|C++|Clojure|CoffeeScript|Common Lisp|CSS|Diff|Emacs Lisp|Erlang|Haskell|HTML|Java|JavaScript|Lua|"
			"Objective-C|Perl|PHP|Python|Ruby|Scala|Scheme|SQL|ABAP|Ada|Agda|ANTLR|ApacheConf|Apex|AppleScript|Arc|Arduino|AsciiDoc|ASP|"
			"Assembly|Augeas|AutoHotkey|AutoIt|Awk|Batchfile|Befunge|BlitzBasic|BlitzMax|Bluespec|Boo|Brainfuck|Brightscript|Bro|"
			"C-ObjDump|C2hs Haskell|Ceylon|ChucK|Clean|CLIPS|CMake|COBOL|ColdFusion|Coq|Cpp-ObjDump|Creole|Crystal|Cucumber|Cuda|Cython|"
			"D|D-ObjDump|Darcs Patch|Dart|DCPU-16 ASM|DM|DOT|Dylan|eC|Ecere Projects|ECL|edn|Eiffel|Elixir|Elm|F#|Factor|Fancy|Fantom|"
			"fish|Forth|FORTRAN|GAS|Genshi|Gentoo Ebuild|Gentoo Eclass|Gettext Catalog|GLSL|Glyph|Go|Gosu|Groff|Groovy|"
			"Groovy Server Pages|Haml|Handlebars|Harbour|Haxe|HTML+Django|HTML+ERB|HTML+PHP|HTTP|Hy|IDL|Idris|INI|Inno Setup|Io|Ioke|"
			"IRC log|J|Jade|Java Server Pages|JSON|JSON5|Julia|Kotlin|KRL|Lasso|Less|LFE|LilyPond|Literate Agda|Literate CoffeeScript|"
			"Literate Haskell|LiveScript|LLVM|Logos|Logtalk|M|Makefile|Mako|Markdown|Matlab|Max|MediaWiki|MiniD|Mirah|Monkey|Moocode|"
			"MoonScript|mupad|Myghty|Nemerle|nesC|NetLogo|Nginx|Nimrod|NSIS|Nu|NumPy|ObjDump|Objective-J|OCaml|Omgrofl|ooc|Opa|OpenCL|"
			"OpenEdge ABL|Org|Oxygene|Parrot|Parrot Assembly|Parrot Internal Representation|Pascal|PAWN|Perl6|Pike|Pod|PogoScript|"
			"PostScript|PowerShell|Processing|Prolog|Protocol Buffer|Puppet|Pure Data|Python traceback|QML|R|Racket|Ragel in Ruby Host|"
			"Raw token data|RDoc|REALbasic|Rebol|Redcode|reStructuredText|RHTML|RMarkdown|RobotFramework|Rouge|Rust|Sage|Sass|Scaml|"
			"Scilab|SCSS|Self|Shell|Slash|Smalltalk|Smarty|Squirrel|Standard ML|Stylus|SuperCollider|Tcl|Tcsh|Tea|TeX|Textile|TOML|"
			"Turing|Twig|TXL|TypeScript|Unified Parallel C|UnrealScript|Vala|Verilog|VHDL|VimL|Visual Basic|Volt|wisp|xBase|XC|XML|"
			"XProc|XQuery|XS|XSLT|Xtend|YAML").split(QLatin1Char('|'));
		return langs;
	}

	// Utils.cs
	QString safeFilename(const QString& filename)
	{
		QStringList parts;
		QString current;
		for (QChar c : filename)
		{
			if (invalidFilenameChar(c))
			{
				parts << current;
				current.clear();
			}
			else
				current += c;
		}
		parts << current;
		return parts.join(QLatin1Char('-'));
	}

	bool isFilenameSafe(const QString& filename)
	{
		for (QChar c : filename)
			if (invalidFilenameChar(c))
				return false;
		return true;
	}

	bool latinLetterDigitOrUnderline(QChar c) { return (c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('_'); }
	bool punctuationOrSymbol(QChar c) { return c.isPunct() || c.isSymbol(); }

	QString replaceNotCharactersOnHyphens(const QString& filename)
	{
		QString result;
		bool lastCharIsHyphen = true;
		for (QChar c : filename)
		{
			if (latinLetterDigitOrUnderline(c))
			{
				result += c.toLower();
				lastCharIsHyphen = false;
			}
			else if (!lastCharIsHyphen && punctuationOrSymbol(c))
			{
				result += QLatin1Char('-');
				lastCharIsHyphen = true;
			}
		}
		qsizetype last = 0;
		for (qsizetype i = result.size() - 1; i >= 0; --i)
			if (latinLetterDigitOrUnderline(result[i]))
			{
				last = i + 1;
				break;
			}
		return result.left(last);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// JsonMapping: a gist and its files (in the order GitHub gives them)

	struct GistFile
	{
		QString filename, language, rawUrl;
	};

	struct Gist
	{
		QString id, htmlUrl, description;
		bool isPublic = false;
		QDateTime createdAt, updatedAt;
		std::vector<std::pair<QString, GistFile>> files;

		const GistFile* file(const QString& key) const
		{
			for (const auto& [k, f] : files)
				if (k == key)
					return &f;
			return nullptr;
		}
	};

	Gist parseGist(const QJsonObject& o)
	{
		Gist g;
		g.id = o.value(QLatin1String("id")).toString();
		g.htmlUrl = o.value(QLatin1String("html_url")).toString();
		g.description = o.value(QLatin1String("description")).toString();
		g.isPublic = o.value(QLatin1String("public")).toBool();
		g.createdAt = QDateTime::fromString(o.value(QLatin1String("created_at")).toString(), Qt::ISODate);
		g.updatedAt = QDateTime::fromString(o.value(QLatin1String("updated_at")).toString(), Qt::ISODate);
		const QJsonObject files = o.value(QLatin1String("files")).toObject();
		// QJsonObject sorts its keys; GitHub sends the files sorted by name too
		for (auto it = files.begin(); it != files.end(); ++it)
		{
			const QJsonObject f = it.value().toObject();
			g.files.push_back({it.key(), GistFile{f.value(QLatin1String("filename")).toString(), f.value(QLatin1String("language")).toString(), f.value(QLatin1String("raw_url")).toString()}});
		}
		return g;
	}

	// ordered by id as upstream's Dictionary keeps the API order: kept as a vector of ids
	struct Gists
	{
		std::vector<QString> order;
		std::map<QString, Gist> byId;
		void clear()
		{
			order.clear();
			byId.clear();
		}
		void set(const Gist& g)
		{
			if (!byId.count(g.id))
				order.push_back(g.id);
			byId[g.id] = g;
		}
		void remove(const QString& id)
		{
			byId.erase(id);
			order.erase(std::remove(order.begin(), order.end(), id), order.end());
		}
		Gist* find(const QString& id)
		{
			auto it = byId.find(id);
			return it == byId.end() ? nullptr : &it->second;
		}
	};

	// ---------------------------------------------------------------------------------------------------------------
	// GitHubService.cs: one request at a time, the dialog's event loop running meanwhile (upstream: await)

	struct Response
	{
		int status = 0;
		QByteArray body;
		QString error; // set when the request failed
		QByteArray scopes;
	};

	QString apiBase() { return qEnvironmentVariableIsSet("NPLX_NPPGIST_API") ? qEnvironmentVariable("NPLX_NPPGIST_API") : QStringLiteral("https://api.github.com/"); }

	Response sendRequest(const QString& url, const QByteArray& method = "GET", const QJsonObject* body = nullptr, const QString& token = g_token)
	{
		static QNetworkAccessManager* nam = new QNetworkAccessManager(qApp);
		const QUrl target = QUrl(url).isRelative() ? QUrl(apiBase()).resolved(QUrl(url)) : QUrl(url);
		QNetworkRequest request(target);
		request.setTransferTimeout(5000);
		request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("NppGist/1.0"));
		request.setRawHeader("Accept", "application/json");
		if (!token.isEmpty())
			request.setRawHeader("Authorization", "Token " + token.toUtf8());
		QByteArray data;
		if (body && (method == "POST" || method == "PATCH"))
		{
			data = QJsonDocument(*body).toJson(QJsonDocument::Compact);
			request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/plain; charset=utf-8"));
		}
		QNetworkReply* reply = nam->sendCustomRequest(request, method, data);
		QEventLoop loop;
		QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		loop.exec();
		Response r;
		r.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		r.body = reply->readAll();
		r.scopes = reply->rawHeader("X-OAuth-Scopes");
		if (r.status == 0)
			r.error = reply->errorString();
		else if (r.status < 200 || r.status >= 300)
		{
			const QString message = QJsonDocument::fromJson(r.body).object().value(QLatin1String("message")).toString();
			r.error = QStringLiteral("GitHub returned HTTP %1%2").arg(r.status).arg(message.isEmpty() ? QString() : QStringLiteral(": ") + message);
		}
		reply->deleteLater();
		return r;
	}

	std::optional<Gist> sendGistRequest(const QString& url, const QByteArray& method, const QJsonObject& body, QString& error)
	{
		const Response r = sendRequest(url, method, &body);
		if (!r.error.isEmpty())
		{
			error = r.error;
			return std::nullopt;
		}
		return parseGist(QJsonDocument::fromJson(r.body).object());
	}

	void message(QWidget* parent, const QString& text)
	{
		QMessageBox box(QMessageBox::NoIcon, QString(), text, QMessageBox::Ok, parent);
		box.setObjectName(QStringLiteral("NppGistMessage"));
		box.exec();
	}

	bool askYesNo(QWidget* parent, const QString& text)
	{
		QMessageBox box(QMessageBox::NoIcon, QString(), text, QMessageBox::Yes | QMessageBox::No, parent);
		box.setObjectName(QStringLiteral("NppGistQuestion"));
		return box.exec() == QMessageBox::Yes;
	}

	QString currentFileText() { return QString::fromStdString(host().text()); }

	// ---------------------------------------------------------------------------------------------------------------
	// Forms/dlgAuthorization.cs

	bool showAuthorization()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("NppGistAuthorization"));
		dlg.setWindowTitle(QStringLiteral("Authorization"));
		auto* layout = new QVBoxLayout(&dlg);
		layout->addWidget(new QLabel(QStringLiteral("Get access token (gist scope required):")));
		auto* link = new QLabel(QStringLiteral("<a href=\"https://github.com/settings/tokens/new\">https://github.com/settings/tokens/new</a>"));
		link->setObjectName(QStringLiteral("linkGetAccessToken"));
		link->setOpenExternalLinks(true);
		layout->addWidget(link);
		layout->addWidget(new QLabel(QStringLiteral("Enter Access Token")));
		auto* token = new QLineEdit(g_token);
		token->setObjectName(QStringLiteral("tbAccessToken"));
		token->setMinimumWidth(360);
		layout->addWidget(token);
		auto* buttons = new QHBoxLayout;
		buttons->addStretch();
		auto* ok = new QPushButton(QStringLiteral("OK"));
		ok->setObjectName(QStringLiteral("btnOK"));
		ok->setDefault(true);
		auto* cancel = new QPushButton(QStringLiteral("Cancel"));
		cancel->setObjectName(QStringLiteral("btnCancel"));
		buttons->addWidget(ok);
		buttons->addWidget(cancel);
		layout->addLayout(buttons);
		QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
		QObject::connect(ok, &QPushButton::clicked, &dlg, [&] {
			const QString entered = token->text().trimmed();
			const Response r = sendRequest(QStringLiteral("user"), "GET", nullptr, entered);
			if (!r.error.isEmpty())
			{
				message(&dlg, QStringLiteral("Unable to send access token: ") + r.error);
				return;
			}
			if (!r.scopes.contains("gist"))
			{
				message(&dlg, QStringLiteral("Entered access token does not contain gist scopes"));
				return;
			}
			g_token = entered;
			g_login = QJsonDocument::fromJson(r.body).object().value(QLatin1String("login")).toString();
			writeSetting("Login", g_login);
			writeSetting("AccessToken", keyring().save(g_token) ? QString::fromLatin1(kKeyringMarker) : QString());
			dlg.accept();
		});
		return dlg.exec() == QDialog::Accepted;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Forms/dlgFilename.cs

	// GuiUtils.TextBoxTextChangedRestrictInvalidFilenameChars and UpdateExtenstionResult
	void restrictFilename(QLineEdit* edit)
	{
		QObject::connect(edit, &QLineEdit::textEdited, edit, [edit](const QString& text) {
			QString corrected;
			for (QChar c : text)
				if (!invalidFilenameChar(c))
					corrected += c;
			if (corrected != text)
			{
				edit->setText(corrected);
				edit->setCursorPosition(static_cast<int>(corrected.size()));
			}
		});
	}

	void updateLanguageResult(QComboBox* language, QLineEdit* filename)
	{
		if (filename->text().isEmpty())
		{
			language->setEnabled(true);
			language->setCurrentIndex(0);
		}
		else
		{
			language->setEnabled(false);
			language->setCurrentIndex(-1); // "none": not in the list
		}
	}

	void connectLanguageTimer(QDialog* dlg, QComboBox* language, QLineEdit* filename)
	{
		auto* timer = new QTimer(dlg);
		timer->setSingleShot(true);
		timer->setInterval(200);
		QObject::connect(timer, &QTimer::timeout, dlg, [language, filename] { updateLanguageResult(language, filename); });
		QObject::connect(filename, &QLineEdit::textChanged, timer, qOverload<>(&QTimer::start));
	}

	std::optional<QString> askFilename(QWidget* parent, const QString& current)
	{
		QDialog dlg(parent);
		dlg.setObjectName(QStringLiteral("NppGistFilename"));
		dlg.setWindowTitle(QStringLiteral("Enter new filename"));
		auto* grid = new QGridLayout(&dlg);
		auto* filename = new QLineEdit(current);
		filename->setObjectName(QStringLiteral("tbFilename"));
		filename->setMinimumWidth(260);
		restrictFilename(filename);
		auto* language = new QComboBox;
		language->setObjectName(QStringLiteral("cmbLanguage"));
		language->addItems(gistLangs());
		grid->addWidget(new QLabel(QStringLiteral("File Name")), 0, 0);
		grid->addWidget(filename, 0, 1);
		grid->addWidget(new QLabel(QStringLiteral("Language")), 1, 0);
		grid->addWidget(language, 1, 1);
		auto* buttons = new QHBoxLayout;
		buttons->addStretch();
		auto* ok = new QPushButton(QStringLiteral("OK"));
		ok->setObjectName(QStringLiteral("btnOk"));
		ok->setDefault(true);
		auto* cancel = new QPushButton(QStringLiteral("Cancel"));
		cancel->setObjectName(QStringLiteral("btnCancel"));
		buttons->addWidget(ok);
		buttons->addWidget(cancel);
		grid->addLayout(buttons, 2, 0, 1, 2);
		QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
		QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
		connectLanguageTimer(&dlg, language, filename);
		updateLanguageResult(language, filename);
		if (dlg.exec() != QDialog::Accepted)
			return std::nullopt;
		return filename->text();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Forms/frmManageGists.cs (with GuiUtils.cs and Paginator.cs)

	enum class PageStatus
	{
		Init,
		Update,
		Prev,
		Next
	};

	QString treeKey(const Gist& gist, const GistFile& file) { return gist.id + QLatin1Char('/') + file.filename; }

	const GistFile* firstNamed(const Gist& gist)
	{
		for (const auto& [key, file] : gist.files)
			if (!key.startsWith(QLatin1String("gistfile")))
				return &file;
		return nullptr;
	}

	QString gistName(const Gist& gist)
	{
		const GistFile* named = firstNamed(gist);
		return named ? named->filename : QStringLiteral("gist:") + gist.id;
	}

	class ManageGists : public QDialog
	{
	public:
		ManageGists() : QDialog(mainWindow())
		{
			setObjectName(QStringLiteral("NppGistManage"));
			setWindowTitle(QStringLiteral("Manage Gists"));
			resize(1006, 858);
			auto* root = new QHBoxLayout(this);

			// the gists
			auto* left = new QVBoxLayout;
			auto* top = new QHBoxLayout;
			top->addWidget(new QLabel(QStringLiteral("Available Gists")));
			top->addStretch();
			m_update = toolButton("btnUpdate", "refresh.png", QStringLiteral("Update Gists"));
			top->addWidget(m_update);
			left->addLayout(top);
			m_tree = new QTreeWidget;
			m_tree->setObjectName(QStringLiteral("tvGists"));
			m_tree->setHeaderHidden(true);
			m_tree->installEventFilter(this);
			left->addWidget(m_tree, 1);
			auto* pages = new QHBoxLayout;
			pages->addWidget(new QLabel(QStringLiteral("Page")));
			m_page = new QLineEdit(QStringLiteral("1"));
			m_page->setObjectName(QStringLiteral("tbPageNumber"));
			m_page->setReadOnly(true);
			m_page->setMaximumWidth(45);
			pages->addWidget(m_page);
			m_prev = button("btnPrevPage", QStringLiteral("<"));
			m_next = button("btnNextPage", QStringLiteral(">"));
			m_prev->setMaximumWidth(35);
			m_next->setMaximumWidth(35);
			pages->addWidget(m_prev);
			pages->addWidget(m_next);
			pages->addStretch();
			left->addLayout(pages);
			auto* edit = new QHBoxLayout;
			m_delete = button("btnDelete", QStringLiteral("Delete"));
			m_rename = button("btnRename", QStringLiteral("Rename"));
			edit->addWidget(m_delete);
			edit->addWidget(m_rename);
			edit->addStretch();
			left->addLayout(edit);
			root->addLayout(left, 3);

			// the selected gist
			auto* right = new QGridLayout;
			int row = 0;
			auto* linkRow = new QHBoxLayout;
			m_link = new QLineEdit;
			m_link->setObjectName(QStringLiteral("tbGistLink"));
			m_link->setReadOnly(true);
			linkRow->addWidget(m_link, 1);
			m_goToGitHub = toolButton("btnGoToGitHub", "hyperlink.png", QStringLiteral("Open Gist in Browser"));
			linkRow->addWidget(m_goToGitHub);
			right->addWidget(new QLabel(QStringLiteral("Link:")), row, 0);
			right->addLayout(linkRow, row++, 1);
			m_created = readOnly("tbCreateDate");
			right->addWidget(new QLabel(QStringLiteral("Created:")), row, 0);
			right->addWidget(m_created, row++, 1);
			m_updated = readOnly("tbUpdateDate");
			right->addWidget(new QLabel(QStringLiteral("Updated:")), row, 0);
			right->addWidget(m_updated, row++, 1);
			m_language = new QComboBox;
			m_language->setObjectName(QStringLiteral("cmbLanguage"));
			m_language->addItems(gistLangs());
			right->addWidget(new QLabel(QStringLiteral("Language:")), row, 0);
			right->addWidget(m_language, row++, 1);
			m_public = new QCheckBox(QStringLiteral("Public"));
			m_public->setObjectName(QStringLiteral("cbPublic"));
			right->addWidget(m_public, row++, 1);
			m_name = new QLineEdit;
			m_name->setObjectName(QStringLiteral("tbGistName"));
			restrictFilename(m_name);
			right->addWidget(new QLabel(QStringLiteral("Name:")), row, 0);
			right->addWidget(m_name, row++, 1);
			right->addWidget(new QLabel(QStringLiteral("Description:")), row++, 0, 1, 2);
			m_description = new QPlainTextEdit;
			m_description->setObjectName(QStringLiteral("tbDescription"));
			right->addWidget(m_description, row++, 0, 1, 2);
			right->setRowStretch(row - 1, 1);
			auto* actions = new QHBoxLayout;
			m_open = button("btnOpen", QStringLiteral("Open"));
			m_save = button("btnSave", QStringLiteral("Save"));
			m_save->setDefault(true);
			auto* cancel = button("btnCancel", QStringLiteral("Cancel"));
			actions->addWidget(m_open);
			actions->addWidget(m_save);
			actions->addWidget(cancel);
			right->addLayout(actions, row++, 0, 1, 2);
			auto* options = new QHBoxLayout;
			m_closeDialog = new QCheckBox(QStringLiteral("Close Dialog"));
			m_closeDialog->setObjectName(QStringLiteral("cbCloseDialog"));
			m_saveToLocal = new QCheckBox(QStringLiteral("Save to Local"));
			m_saveToLocal->setObjectName(QStringLiteral("cbSaveToLocal"));
			options->addWidget(m_closeDialog);
			options->addWidget(m_saveToLocal);
			options->addStretch();
			right->addLayout(options, row++, 0, 1, 2);
			root->addLayout(right, 2);

			int langType = L_TEXT;
			host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&langType));
			m_language->setCurrentIndex(0);
			for (const auto& [name, lang] : gistNppLangs())
				if (lang == langType)
				{
					const int index = m_language->findText(QString::fromLatin1(name));
					if (index >= 0)
						m_language->setCurrentIndex(index);
					break;
				}
			m_closeDialog->setChecked(g_closeDialog);
			m_saveToLocal->setChecked(g_saveLocally);

			m_languageTimer.setSingleShot(true);
			m_languageTimer.setInterval(200);
			connect(&m_languageTimer, &QTimer::timeout, this, [this] { updateLanguageResult(m_language, m_name); });
			connect(m_name, &QLineEdit::textChanged, &m_languageTimer, qOverload<>(&QTimer::start));
			connect(m_tree, &QTreeWidget::currentItemChanged, this, [this] { afterSelect(); });
			connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this] { doubleClicked(); });
			connect(m_update, &QToolButton::clicked, this, [this] { updateGists(PageStatus::Update); });
			connect(m_prev, &QPushButton::clicked, this, [this] { updateGists(PageStatus::Prev); });
			connect(m_next, &QPushButton::clicked, this, [this] { updateGists(PageStatus::Next); });
			connect(m_delete, &QPushButton::clicked, this, [this] { deleteItem(); });
			connect(m_rename, &QPushButton::clicked, this, [this] { renameItem(); });
			connect(m_goToGitHub, &QToolButton::clicked, this, [this] {
				QDesktopServices::openUrl(QUrl(!m_link->text().isEmpty() ? m_link->text() : kGistUrl + QLatin1Char('/') + g_login));
			});
			connect(m_open, &QPushButton::clicked, this, [this] { open(false); });
			connect(m_save, &QPushButton::clicked, this, [this] { save(); });
			connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
			connect(m_closeDialog, &QCheckBox::toggled, this, [](bool on) {
				g_closeDialog = on;
				writeSetting("CloseSaveDialog", QString::number(on ? 1 : 0));
			});
			connect(m_saveToLocal, &QCheckBox::toggled, this, [](bool on) {
				g_saveLocally = on;
				writeSetting("SaveToLocal", QString::number(on ? 1 : 0));
			});
			afterSelect();
			QTimer::singleShot(0, this, [this] { load(); });
		}

	protected:
		bool eventFilter(QObject* watched, QEvent* event) override
		{
			// tvGists_KeyUp: Delete and F2
			if (watched == m_tree && event->type() == QEvent::KeyRelease)
			{
				const int key = static_cast<QKeyEvent*>(event)->key();
				if (key == Qt::Key_Delete)
					deleteItem();
				else if (key == Qt::Key_F2)
					renameItem();
			}
			return QDialog::eventFilter(watched, event);
		}

	private:
		QPushButton* button(const char* name, const QString& text)
		{
			auto* b = new QPushButton(text);
			b->setObjectName(QString::fromLatin1(name));
			b->setAutoDefault(false);
			return b;
		}
		QToolButton* toolButton(const char* name, const char* icon, const QString& tip)
		{
			auto* b = new QToolButton;
			b->setObjectName(QString::fromLatin1(name));
			b->setIcon(QIcon(pluginDir() + QStringLiteral("/") + QString::fromLatin1(icon)));
			b->setToolTip(tip);
			return b;
		}
		QLineEdit* readOnly(const char* name)
		{
			auto* e = new QLineEdit;
			e->setObjectName(QString::fromLatin1(name));
			e->setReadOnly(true);
			return e;
		}

		static QString key(QTreeWidgetItem* item) { return item ? item->data(0, Qt::UserRole).toString() : QString(); }
		QTreeWidgetItem* selected() const { return m_tree->currentItem(); }

		QTreeWidgetItem* findItem(const QString& name)
		{
			for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
				if (key(*it) == name)
					return *it;
			return nullptr;
		}

		// Paginator.UpdateGists
		bool updateGists(PageStatus status)
		{
			int page = m_page->text().toInt();
			if (status == PageStatus::Init)
				page = 1;
			else if (status == PageStatus::Next)
				++page;
			else if (status == PageStatus::Prev)
				--page;
			const Response r = sendRequest(QStringLiteral("gists?page=%1&per_page=%2").arg(page).arg(g_gistsPerPage));
			if (!r.error.isEmpty())
			{
				message(this, QStringLiteral("Unable to connect to api.github.com. Try to refresh.\nError message: ") + r.error);
				return false;
			}
			Gists fresh;
			for (const QJsonValue& v : QJsonDocument::fromJson(r.body).array())
				fresh.set(parseGist(v.toObject()));
			bool prevEnabled, nextEnabled, replace = true;
			if (!fresh.order.empty())
			{
				prevEnabled = page != 1;
				nextEnabled = static_cast<int>(fresh.order.size()) >= g_gistsPerPage;
			}
			else if (page == 1)
				prevEnabled = nextEnabled = false;
			else
			{
				// do not update the list
				replace = false;
				--page;
				prevEnabled = page != 1;
				nextEnabled = false;
			}
			m_prev->setEnabled(prevEnabled);
			m_next->setEnabled(nextEnabled);
			m_page->setText(QString::number(page));
			if (replace)
			{
				m_gists = fresh;
				rebuildTree();
			}
			return true;
		}

		// GuiUtils.RebuildTreeView
		void rebuildTree()
		{
			const QSignalBlocker blocker(m_tree);
			m_tree->clear();
			auto* all = new QTreeWidgetItem(m_tree, {QStringLiteral("All Gists")});
			all->setData(0, Qt::UserRole, kAllGistsKey);
			auto paint = [](QTreeWidgetItem* item, const Gist& gist) {
				if (!gist.isPublic)
				{
					item->setBackground(0, g_secretBack);
					item->setForeground(0, g_secretFore);
				}
			};
			for (const QString& id : m_gists.order)
			{
				const Gist& gist = m_gists.byId[id];
				if (gist.files.empty())
					continue;
				auto* node = new QTreeWidgetItem(all, {gistName(gist)});
				node->setData(0, Qt::UserRole, treeKey(gist, gist.files.front().second));
				paint(node, gist);
				if (gist.files.size() > 1)
					for (const auto& [k, file] : gist.files)
					{
						auto* child = new QTreeWidgetItem(node, {file.filename});
						child->setData(0, Qt::UserRole, treeKey(gist, file));
						paint(child, gist);
					}
			}
			m_tree->expandAll();
			m_tree->setCurrentItem(nullptr);
			afterSelect();
		}

		struct Selection
		{
			Gist* gist = nullptr;
			const GistFile* file = nullptr;
		};
		Selection selection()
		{
			QTreeWidgetItem* item = selected();
			if (!item || key(item) == kAllGistsKey)
				return {};
			const QString k = key(item);
			const qsizetype slash = k.indexOf(QLatin1Char('/'));
			Gist* gist = m_gists.find(k.left(slash));
			if (!gist)
				return {};
			return {gist, gist->file(k.mid(slash + 1))};
		}

		// frmManageGists_Load
		void load()
		{
			if (!updateGists(PageStatus::Init))
				return;
			const QString currentFileName = QString::fromStdString(host().currentPath());
			m_tree->setFocus();
			QTreeWidgetItem* first = m_tree->topLevelItemCount() > 0 ? m_tree->topLevelItem(0) : nullptr;
			if (QFileInfo(currentFileName).fileName().startsWith(QLatin1String("new")) && !QFileInfo::exists(currentFileName))
			{
				m_tree->setCurrentItem(first);
				return;
			}
			const QString shortFileName = QFileInfo(currentFileName).fileName();
			QTreeWidgetItem* found = nullptr;
			for (const QString& id : m_gists.order)
			{
				const Gist& gist = m_gists.byId[id];
				if (gist.files.size() == 1 && gist.files.front().first.startsWith(QLatin1String("gistfile")))
				{
					if (shortFileName == safeFilename(QStringLiteral("gist:") + gist.id))
					{
						found = findItem(treeKey(gist, gist.files.front().second));
						break;
					}
				}
				else
				{
					for (const auto& [k, file] : gist.files)
						if (safeFilename(k) == shortFileName)
						{
							found = findItem(treeKey(gist, file));
							break;
						}
					if (found)
						break;
				}
			}
			if (found)
				m_tree->setCurrentItem(found);
			else
			{
				m_tree->setCurrentItem(first);
				m_name->setText(shortFileName);
			}
			if (QTreeWidgetItem* item = selected())
				m_tree->scrollToItem(item);
			updateLanguageResult(m_language, m_name);
		}

		void toggleInputs(bool enabled)
		{
			m_save->setEnabled(enabled);
			m_language->setEnabled(enabled);
			m_name->setEnabled(enabled);
			m_description->setEnabled(enabled);
			m_rename->setEnabled(enabled);
		}

		// tvGists_AfterSelect
		void afterSelect()
		{
			QTreeWidgetItem* item = selected();
			if (!item)
			{
				toggleInputs(false);
				m_delete->setEnabled(false);
				m_public->setEnabled(false);
				m_open->setEnabled(false);
				return;
			}
			if (key(item) == kAllGistsKey)
			{
				toggleInputs(true);
				m_open->setEnabled(false);
				m_delete->setEnabled(false);
				m_rename->setEnabled(false);
				m_public->setEnabled(true);
				m_public->setChecked(false);
				m_name->clear();
				m_link->clear();
				return;
			}
			const Selection s = selection();
			if (!s.gist || !s.file)
				return;
			if (s.gist->files.size() == 1 || key(item->parent()) != kAllGistsKey)
			{
				toggleInputs(true);
				m_open->setEnabled(true);
				m_link->setText(s.gist->files.size() == 1 ? s.gist->htmlUrl : s.gist->htmlUrl + QStringLiteral("#file-") + replaceNotCharactersOnHyphens(s.file->filename));
			}
			else
			{
				toggleInputs(false);
				m_open->setEnabled(false);
				m_link->setText(s.gist->htmlUrl);
			}
			m_delete->setEnabled(true);
			m_public->setEnabled(false);
			m_public->setChecked(s.gist->isPublic);
			m_name->setText(s.file->filename);
			m_created->setText(QLocale().toString(s.gist->createdAt.toLocalTime(), QLocale::ShortFormat));
			m_updated->setText(QLocale().toString(s.gist->updatedAt.toLocalTime(), QLocale::ShortFormat));
			m_description->setPlainText(s.gist->description);
		}

		void doubleClicked()
		{
			QTreeWidgetItem* item = selected();
			if (!item)
				return;
			const QString k = key(item);
			const qsizetype slash = k.indexOf(QLatin1Char('/'));
			const Gist* gist = m_gists.find(slash < 0 ? k : k.left(slash));
			if (gist && (slash < 0 || gist->file(k.mid(slash + 1))))
				open(true);
		}

		void selectFileInGist(const Gist& gist)
		{
			QTreeWidgetItem* node = findItem(gist.id + QLatin1Char('/') + (!m_name->text().isEmpty() ? m_name->text() : gist.files.empty() ? QString() : gist.files.front().first));
			if (node)
				QTimer::singleShot(0, this, [this, node] {
					m_tree->scrollToItem(node);
					m_tree->setFocus();
					m_tree->setCurrentItem(node);
				});
		}

		QJsonObject filesObject(const QString& name, const QJsonObject& file) { return QJsonObject{{name, file}}; }

		// btnSave_Click
		void save()
		{
			QTreeWidgetItem* item = selected();
			if (!item)
				return;
			QString error;
			bool close = false;
			if (key(item) == kAllGistsKey)
			{
				// creating a new gist
				const QJsonObject body{{QStringLiteral("description"), m_description->toPlainText()},
									   {QStringLiteral("public"), m_public->isChecked()},
									   {QStringLiteral("files"), filesObject(m_name->text(), QJsonObject{{QStringLiteral("content"), currentFileText()}})}};
				const std::optional<Gist> created = sendGistRequest(QStringLiteral("gists"), "POST", body, error);
				if (!created)
					return message(this, QStringLiteral("Unable to save gist.\nError message: ") + error);
				if (m_closeDialog->isChecked())
					close = true;
				else
				{
					updateGists(PageStatus::Init);
					selectFileInGist(*created);
				}
			}
			else
			{
				const Selection s = selection();
				if (!s.gist || !s.file)
					return;
				const Gist gist = *s.gist;
				const GistFile file = *s.file;
				const QString name = gistName(gist);
				bool update = false, rename = false;
				if (gist.files.size() == 1)
					update = file.filename != m_name->text() || askYesNo(this, QStringLiteral("Do you want to update gist \"%1\"?").arg(name));
				else if (file.filename == m_name->text())
					update = askYesNo(this, QStringLiteral("Do you want to update file \"%1\" from gist \"%2\"?").arg(file.filename, name));
				else
					rename = askYesNo(this, QStringLiteral("Do you want to update and rename file \"%1\" to \"%2\" from gist \"%3\"?").arg(file.filename, m_name->text(), name));
				if (!update && !rename)
					return;
				QJsonObject body;
				if (gist.description != m_description->toPlainText())
					body.insert(QStringLiteral("description"), m_description->toPlainText());
				QJsonObject content{{QStringLiteral("content"), currentFileText()}};
				if (rename)
					content.insert(QStringLiteral("filename"), m_name->text());
				body.insert(QStringLiteral("files"), filesObject(rename ? file.filename : m_name->text(), content));
				const std::optional<Gist> updated = sendGistRequest(QStringLiteral("gists/") + gist.id, "PATCH", body, error);
				if (!updated)
					return message(this, QStringLiteral("Unable to save gist.\nError message: ") + error);
				m_gists.set(*updated);
				if (m_closeDialog->isChecked())
					close = true;
				else
				{
					rebuildTree();
					selectFileInGist(*updated);
				}
			}
			if (close)
				accept();
		}

		// GuiUtils.DeleteItem
		void deleteItem()
		{
			const Selection s = selection();
			if (!s.gist || !s.file)
				return;
			const Gist gist = *s.gist;
			QTreeWidgetItem* item = selected();
			if (!item->parent() || key(item->parent()) == kAllGistsKey)
			{
				if (!askYesNo(this, QStringLiteral("Do you want to delete gist \"%1\"?").arg(s.file->filename)))
					return;
				const Response r = sendRequest(QStringLiteral("gists/") + gist.id, "DELETE");
				if (!r.error.isEmpty())
					return message(this, QStringLiteral("Unable to delete gist or file.\nError message: ") + r.error);
				m_gists.remove(gist.id);
			}
			else
			{
				if (!askYesNo(this, QStringLiteral("Do you want to delete file \"%1\" from gist \"%2\"?").arg(s.file->filename, gist.files.front().second.filename)))
					return;
				QString error;
				const QJsonObject body{{QStringLiteral("files"), QJsonObject{{s.file->filename, QJsonValue(QJsonValue::Null)}}}};
				const std::optional<Gist> updated = sendGistRequest(QStringLiteral("gists/") + gist.id, "PATCH", body, error);
				if (!updated)
					return message(this, QStringLiteral("Unable to delete gist or file.\nError message: ") + error);
				m_gists.set(*updated);
			}
			rebuildTree();
		}

		// GuiUtils.RenameItem
		void renameItem()
		{
			const Selection s = selection();
			if (!s.gist || !s.file)
				return;
			const Gist gist = *s.gist;
			const GistFile file = *s.file;
			const std::optional<QString> name = askFilename(this, file.filename);
			if (!name || *name == file.filename)
				return;
			if (!isFilenameSafe(*name))
				return message(this, QStringLiteral("File containts invalid characters"));
			if (gist.file(*name) && !askYesNo(this, QStringLiteral("Do you want to replace existing file \"%1\"").arg(*name)))
				return;
			const Response content = sendRequest(file.rawUrl);
			if (!content.error.isEmpty())
				return message(this, QStringLiteral("Unable to rename gist or file.\nError message: ") + content.error);
			QString error;
			const QJsonObject body{{QStringLiteral("files"), QJsonObject{{file.filename, QJsonObject{{QStringLiteral("filename"), *name}, {QStringLiteral("content"), QString::fromUtf8(content.body)}}}}}};
			const std::optional<Gist> updated = sendGistRequest(QStringLiteral("gists/") + gist.id, "PATCH", body, error);
			if (!updated)
				return message(this, QStringLiteral("Unable to rename gist \"%1\".\nError message: %2").arg(file.filename, error));
			m_gists.set(*updated);
			rebuildTree();
		}

		// btnOpen_Click
		void open(bool fromTree)
		{
			const Selection s = selection();
			if (!s.gist || !s.file)
				return;
			const Gist gist = *s.gist;
			const GistFile file = *s.file;
			const Response r = sendRequest(file.rawUrl);
			if (!r.error.isEmpty())
				return message(this, QStringLiteral("Unable to load gist.\nError message: ") + r.error);
			const QByteArray content = r.body;
			bool close = false;
			if (!m_saveToLocal->isChecked())
			{
				host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
				host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(content.constData()));
				if (const auto lang = nppLangOfGist(file.language))
					host().npp(NPPM_SETCURRENTLANGTYPE, 0, *lang);
				close = m_closeDialog->isChecked();
			}
			else
			{
				QDir().mkpath(userDataDir());
				QString directory = userDataDir();
				if (gist.files.size() > 1)
				{
					directory += QLatin1Char('/') + gist.id;
					QDir().mkpath(directory);
				}
				const QString name = gist.files.size() == 1 && file.filename.startsWith(QLatin1String("gistfile")) ? QStringLiteral("gist:") + gist.id : file.filename;
				QString filename = directory + QLatin1Char('/') + safeFilename(name);
				bool rewrite = true, skip = false;
				if (QFileInfo::exists(filename))
				{
					QFile existing(filename);
					if (existing.open(QIODevice::ReadOnly) && existing.readAll() == content)
						rewrite = false;
					else if (!askYesNo(this, QStringLiteral("Do you want to replace existing file \"%1\"?").arg(QFileInfo(filename).fileName())))
					{
						const QString suffix = QFileInfo(filename).suffix();
						const QString chosen = QFileDialog::getSaveFileName(this, QString(), filename,
							suffix.isEmpty() ? QStringLiteral("All files (*)") : QStringLiteral("(*.%1 files) (*.%1)").arg(suffix));
						if (chosen.isEmpty())
							skip = true;
						else
							filename = chosen;
					}
				}
				if (!skip)
				{
					if (rewrite)
					{
						QSaveFile f(filename);
						if (!f.open(QIODevice::WriteOnly) || f.write(content) < 0 || !f.commit())
							return message(this, QStringLiteral("Unable to load gist.\nError message: ") + f.errorString());
					}
					host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(filename.toUtf8().constData()));
					close = m_closeDialog->isChecked();
				}
			}
			// upstream closes at once when opened from the tree, and through the dialog result from the button
			(void)fromTree;
			if (close)
				accept();
		}

		QTreeWidget* m_tree;
		QToolButton* m_update;
		QToolButton* m_goToGitHub;
		QLineEdit* m_page;
		QPushButton* m_prev;
		QPushButton* m_next;
		QPushButton* m_delete;
		QPushButton* m_rename;
		QLineEdit* m_link;
		QLineEdit* m_created;
		QLineEdit* m_updated;
		QComboBox* m_language;
		QCheckBox* m_public;
		QLineEdit* m_name;
		QPlainTextEdit* m_description;
		QPushButton* m_open;
		QPushButton* m_save;
		QCheckBox* m_closeDialog;
		QCheckBox* m_saveToLocal;
		QTimer m_languageTimer;
		Gists m_gists;
	};

	// ---------------------------------------------------------------------------------------------------------------
	// Main.cs

	void enterAccessToken()
	{
		loadSettings();
		showAuthorization();
	}

	void manageGists()
	{
		loadSettings();
		if (!g_token.isEmpty() || showAuthorization())
		{
			ManageGists dlg;
			dlg.exec();
		}
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Opens and saves GitHub gists.\nAuthor: Ivan Kochurkin (KvanTTT)\nLicence: Apache Version 2.0", mainWindow());
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(g_funcs[TokenCmd], "Access Token");
			g_funcs[TokenCmd]._pFunc = enterAccessToken;
			nplx::setItemName(g_funcs[ManageCmd], "Manage Gists");
			g_funcs[ManageCmd]._pFunc = manageGists;
			nplx::setItemName(g_funcs[AboutCmd], "About");
			g_funcs[AboutCmd]._pFunc = about;
		}
	} g_init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.hwndFrom != host().data()._nppHandle)
			return;
		if (n->nmhdr.code == NPPN_TBMODIFICATION)
		{
			static std::string light, dark;
			const QString dir = pluginDir();
			light = (dir + QStringLiteral("/light.png")).toStdString();
			dark = (dir + QStringLiteral("/dark.png")).toStdString();
			toolbarIconsWithDarkMode icons{nullptr, light.c_str(), dark.c_str()};
			host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[ManageCmd]._cmdID), reinterpret_cast<LPARAM>(&icons));
		}
		else if (n->nmhdr.code == NPPN_READY)
			loadSettings();
	}

	LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppGist", g_funcs, CmdCount, notify, onMessage)
