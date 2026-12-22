// Code::Stats 1.1.1 - XP tracking for codestats.net
// Copyright (c) p0358 and contributors, BSD 3-Clause licence (see LICENSE)
// https://github.com/p0358/notepadpp-CodeStats
//
// A C++/Qt rewrite of upstream's C# plugin (CodeStatsPackage.cs, ConfigFile.cs, Pulse.cs, Forms/*):
//  - every typed character (SCN_CHARADDED) and every user deletion (SCN_MODIFIED with SC_PERFORMED_USER and
//    SC_MOD_DELETETEXT) is 1 XP for the current language; the status bar shows "✎C::S <count> | <language>";
//  - the XP goes into a pulse {coded_at, xps:[{language, xp}]}, sent with a POST to <API URL>my/pulses with the
//    X-API-Token header once 10 seconds have passed since the last activity and the last pulse; failed pulses are kept
//    in the queue, a 403 shows the token message once and asks for the token, a 404 on a custom URL opens the settings;
//  - pulses not sent at shutdown are kept in CodeStatsPendingPulses.json and sent at the next start;
//  - the language comes from the custom extension mapping (CodeStatsCustomExtensionMapping.json), the shipped
//    extension mapping (extension_mapping.json) and the lexer language, in the order the settings give;
//  - a toolbar button for the settings;
//  - settings in CodeStats.ini with upstream's sections and keys; log in CodeStats.log (debug lines when debug=true).
//
// NPLX: no anonymous usage stats (upstream's report.php request) and no update check against GitHub: NotePadLX sends
//       nothing the user did not ask for, and Plugins Admin does the updates. The "stats" key is kept in the ini as it
//       was, but the settings dialog has no checkbox for it.
// NPLX: upstream downloads a newer extension_mapping.json from GitHub at every start (and, through a bug, keeps the
//       bundled one); here the bundled file next to the plugin is the one used.
// NPLX: "Open" for the custom mapping file opens it in NotePadLX (upstream: notepad.exe), with "{}" written first when
//       the file does not exist yet.
// NPLX: the host rewrites the status bar's document type field on every tab switch, so the Code::Stats text is set
//       again on NPPN_BUFFERACTIVATED too.
// NPLX: the proxy string (https://user:password@host:port or host:port) becomes a QNetworkProxy (HTTP).

#include "NplxPluginKit.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QTextStream>
#include <QTimer>
#include <QToolTip>
#include <QUuid>
#include <QVBoxLayout>
#include <QWidget>

#include <deque>
#include <dlfcn.h>
#include <map>
#include <string>
#include <vector>

using nplx::host;

namespace
{
	constexpr const char* kVersion = "1.1.1";
	constexpr const char* kPluginName = "Code::Stats";
	const QString kApiEndpoint = QStringLiteral("https://codestats.net/api/");
	constexpr int kPulseFrequency = 10000; // ms

	enum DetectionType
	{
		EXTENSION_MAPPING = 0,
		LEXER_LANGUAGE = 1,
		CUSTOM_MAPPING = 2
	};

	QString userAgent() { return QStringLiteral("code-stats-notepadpp/") + QLatin1String(kVersion); }

	std::string pluginDir()
	{
		Dl_info i{};
		dladdr(reinterpret_cast<void*>(&pluginDir), &i);
		std::string p = i.dli_fname ? i.dli_fname : "";
		return p.substr(0, p.find_last_of('/'));
	}

	QString configDir() { return QString::fromStdString(host().pluginsConfigDir()); }
	QString customMappingPath() { return configDir() + QStringLiteral("/CodeStatsCustomExtensionMapping.json"); }
	QString pendingPulsesPath() { return configDir() + QStringLiteral("/CodeStatsPendingPulses.json"); }
	QString logPath() { return configDir() + QStringLiteral("/CodeStats.log"); }

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	// ---------------------------------------------------------------------------------------------------------------
	// The config file (upstream ConfigFile)

	struct Config
	{
		QString apiKey;
		QString apiUrl;
		QString proxy;
		bool stats = true;
		QString guid;
		bool debug = false;
		bool useExtensionMapping = true;
		bool useLexerLanguage = true;
		DetectionType detectionPriority = EXTENSION_MAPPING;
		bool useCustomMapping = false;
		std::vector<DetectionType> detectionOrder;

		static bool parseBool(const std::string& text, bool def)
		{
			const QString t = QString::fromStdString(text).trimmed().toLower();
			if (t == QLatin1String("true"))
				return true;
			if (t == QLatin1String("false"))
				return false;
			return def;
		}

		void read()
		{
			nplx::Settings ini("CodeStats");
			ini.load();
			auto str = [&](const char* section, const char* key) { return QString::fromStdString(ini.get(section, key, "")); };
			apiKey = str("settings", "api_key");
			apiUrl = str("settings", "api_url");
			proxy = str("settings", "proxy");
			stats = parseBool(ini.get("settings", "stats", "true"), true);
			guid = str("settings", "guid");
			if (guid.isEmpty())
				guid = QUuid::createUuid().toString(QUuid::WithoutBraces);
			debug = parseBool(ini.get("settings", "debug", ""), false);
			useExtensionMapping = parseBool(ini.get("detection_order", "use_extension_mapping", "true"), true);
			useLexerLanguage = parseBool(ini.get("detection_order", "use_lexer_language", "true"), true);
			bool ok = false;
			const int priority = str("detection_order", "priority").toInt(&ok);
			detectionPriority = ok && priority == LEXER_LANGUAGE ? LEXER_LANGUAGE : EXTENSION_MAPPING;
			useCustomMapping = parseBool(ini.get("detection_order", "use_custom_mapping", "false"), false);
			refreshDetectionOrder();
		}

		void refreshDetectionOrder()
		{
			detectionOrder.clear();
			if (useCustomMapping)
				detectionOrder.push_back(CUSTOM_MAPPING);
			if (useExtensionMapping && useLexerLanguage)
			{
				if (detectionPriority == LEXER_LANGUAGE)
					detectionOrder.insert(detectionOrder.end(), {LEXER_LANGUAGE, EXTENSION_MAPPING});
				else
					detectionOrder.insert(detectionOrder.end(), {EXTENSION_MAPPING, LEXER_LANGUAGE});
			}
			else
			{
				if (useExtensionMapping)
					detectionOrder.push_back(EXTENSION_MAPPING);
				if (useLexerLanguage)
					detectionOrder.push_back(LEXER_LANGUAGE);
			}
		}

		void save() const
		{
			nplx::Settings ini("CodeStats");
			ini.load();
			auto lower = [](bool b) { return std::string(b ? "true" : "false"); };
			if (!apiKey.trimmed().isEmpty())
				ini.set("settings", "api_key", apiKey.trimmed().toStdString());
			if (apiUrl == kApiEndpoint || apiUrl.trimmed().isEmpty())
				ini.set("settings", "api_url", "");
			else
				ini.set("settings", "api_url", apiUrl.trimmed().toStdString());
			ini.set("settings", "stats", lower(stats));
			ini.set("settings", "guid", guid.toStdString());
			ini.set("settings", "proxy", proxy.trimmed().toStdString());
			ini.set("settings", "debug", lower(debug));
			ini.set("detection_order", "use_extension_mapping", lower(useExtensionMapping));
			ini.set("detection_order", "use_lexer_language", lower(useLexerLanguage));
			ini.setInt("detection_order", "priority", static_cast<int>(detectionPriority));
			ini.set("detection_order", "use_custom_mapping", lower(useCustomMapping));
			ini.save();
		}
	};

	Config g_config;

	// ---------------------------------------------------------------------------------------------------------------
	// The log (upstream Logger)

	void log(const char* level, const QString& msg)
	{
		if (!qstrcmp(level, "Debug") && !g_config.debug)
			return;
		QFile f(logPath());
		if (!f.open(QIODevice::Append | QIODevice::Text))
			return;
		QTextStream(&f) << QStringLiteral("[Code::Stats %1 %2] %3\n").arg(QLatin1String(level), QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), msg);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Pulses (upstream Pulse)

	QString nowWithOffset()
	{
		const QDateTime now = QDateTime::currentDateTime();
		const int offset = now.offsetFromUtc();
		const int abs = offset < 0 ? -offset : offset;
		return now.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"))
			+ QStringLiteral("%1%2:%3").arg(offset < 0 ? '-' : '+').arg(abs / 3600, 2, 10, QLatin1Char('0')).arg((abs % 3600) / 60, 2, 10, QLatin1Char('0'));
	}

	struct Pulse
	{
		QString codedAt = nowWithOffset();
		std::vector<std::pair<QString, int>> xps;

		void addXpForLanguage(const QString& language, int xp)
		{
			bool found = false;
			for (auto& [lang, value] : xps)
				if (lang == language)
				{
					value += xp;
					found = true;
				}
			if (!found)
				xps.emplace_back(language, xp);
			codedAt = nowWithOffset();
		}

		bool isEmpty() const { return xps.empty(); }

		QJsonObject toJson() const
		{
			QJsonArray list;
			for (const auto& [lang, xp] : xps)
				list.append(QJsonObject{{QStringLiteral("language"), lang}, {QStringLiteral("xp"), xp}});
			return QJsonObject{{QStringLiteral("coded_at"), codedAt}, {QStringLiteral("xps"), list}};
		}

		static Pulse fromJson(const QJsonObject& o)
		{
			Pulse p;
			p.codedAt = o.value(QStringLiteral("coded_at")).toString(p.codedAt);
			for (const QJsonValue& v : o.value(QStringLiteral("xps")).toArray())
			{
				const QJsonObject x = v.toObject();
				p.xps.emplace_back(x.value(QStringLiteral("language")).toString(QStringLiteral("Plain text")), x.value(QStringLiteral("xp")).toInt());
			}
			return p;
		}
	};

	// ---------------------------------------------------------------------------------------------------------------
	// State

	bool g_nppStarted = false;
	int g_currentCount = 0;
	Pulse g_currentPulse;
	std::deque<Pulse> g_queue;
	qint64 g_lastPulse = QDateTime::currentMSecsSinceEpoch();
	qint64 g_lastActivity = QDateTime::currentMSecsSinceEpoch();
	bool g_shownInvalidToken = false;
	QString g_lastStatus;
	std::map<QString, QString> g_extensionMapping;
	std::map<QString, QString> g_customMapping;
	QTimer* g_timer = nullptr;
	QNetworkAccessManager* g_net = nullptr;
	QPointer<QNetworkReply> g_reply;
	bool g_sending = false;
	QPointer<QDialog> g_settingsDialog;
	QPointer<QDialog> g_apiKeyDialog;

	void settingsPopup(bool focusUrl);
	void promptApiKey();

	std::map<QString, QString> readMapping(const QString& path, bool* exists = nullptr)
	{
		std::map<QString, QString> out;
		QFile f(path);
		if (exists)
			*exists = f.exists();
		if (!f.open(QIODevice::ReadOnly))
			return out;
		QByteArray data = f.readAll();
		if (data.startsWith("\xEF\xBB\xBF"))
			data.remove(0, 3);
		const QJsonObject o = QJsonDocument::fromJson(data).object();
		for (auto it = o.begin(); it != o.end(); ++it)
			out[it.key()] = it.value().toString();
		return out;
	}

	void loadExtensionMapping()
	{
		g_extensionMapping = readMapping(QString::fromStdString(pluginDir()) + QStringLiteral("/extension_mapping.json"));
		log("Debug", QStringLiteral("Loaded local precompiled extension mapping"));
	}

	void loadCustomExtensionMapping()
	{
		bool exists = false;
		g_customMapping = readMapping(customMappingPath(), &exists);
		log("Debug", exists ? QStringLiteral("Loaded custom extension mapping") : QStringLiteral("Custom extension mapping JSON file does not exist"));
	}

	QString currentLangDesc()
	{
		int lang = L_TEXT;
		host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
		char desc[512] = {};
		host().npp(NPPM_GETLANGUAGEDESC_UTF8, static_cast<WPARAM>(lang), reinterpret_cast<LPARAM>(desc));
		return QString::fromUtf8(desc);
	}

	QString lexerLanguage(int langType)
	{
		switch (langType)
		{
			case L_ADA: return QStringLiteral("Ada");
			case L_ASM: return QStringLiteral("Assembler");
			case L_ASP: return QStringLiteral("ASP");
			case L_AU3: return QStringLiteral("AutoIt");
			case L_BASH: return QStringLiteral("Shell Script");
			case L_BATCH: return QStringLiteral("Batch");
			case L_C: return QStringLiteral("C");
			case L_CAML: return QStringLiteral("Caml");
			case L_CMAKE: return QStringLiteral("CMake");
			case L_COBOL: return QStringLiteral("COBOL");
			case L_COFFEESCRIPT: return QStringLiteral("CoffeeScript");
			case L_CPP: return QStringLiteral("C++");
			case L_CS: return QStringLiteral("C#");
			case L_CSS: return QStringLiteral("CSS");
			case L_D: return QStringLiteral("D");
			case L_DIFF: return QStringLiteral("Diff");
			case L_FLASH: return QStringLiteral("Flash");
			case L_FORTRAN: return QStringLiteral("Fortran");
			case L_FORTRAN_77: return QStringLiteral("Fortran");
			case L_GUI4CLI: return QStringLiteral("Gui4Cli");
			case L_HASKELL: return QStringLiteral("Haskell");
			case L_HTML: return QStringLiteral("HTML");
			case L_INI: return QStringLiteral("Ini");
			case L_INNO: return QStringLiteral("INNO");
			case L_JAVA: return QStringLiteral("Java");
			case L_JAVASCRIPT: return QStringLiteral("JavaScript");
			case L_JS_EMBEDDED: return QStringLiteral("JavaScript");
			case L_JSON: return QStringLiteral("JSON");
			case L_JSP: return QStringLiteral("JSP");
			case L_KIX: return QStringLiteral("KIXtart");
			case L_LISP: return QStringLiteral("LISP");
			case L_LUA: return QStringLiteral("Lua");
			case L_MAKEFILE: return QStringLiteral("Makefile");
			case L_MATLAB: return QStringLiteral("Matlab");
			case L_NSIS: return QStringLiteral("NSIS");
			case L_OBJC: return QStringLiteral("Objective-C");
			case L_PASCAL: return QStringLiteral("Pascal");
			case L_PERL: return QStringLiteral("Perl");
			case L_PHP: return QStringLiteral("PHP");
			case L_POWERSHELL: return QStringLiteral("PowerShell");
			case L_PROPS: return QStringLiteral("Properties");
			case L_PS: return QStringLiteral("PostScript");
			case L_PYTHON: return QStringLiteral("Python");
			case L_R: return QStringLiteral("R");
			case L_RC: return QStringLiteral("Resource");
			case L_RUBY: return QStringLiteral("Ruby");
			case L_SCHEME: return QStringLiteral("Scheme");
			case L_SMALLTALK: return QStringLiteral("Smalltalk");
			case L_SQL: return QStringLiteral("SQL");
			case L_TCL: return QStringLiteral("TCL");
			case L_TEX: return QStringLiteral("TeX");
			case L_VB: return QStringLiteral("Visual Basic");
			case L_VERILOG: return QStringLiteral("Verilog");
			case L_VHDL: return QStringLiteral("VHDL");
			case L_XML: return QStringLiteral("XML");
			case L_YAML: return QStringLiteral("YAML");
			default: return QString();
		}
	}

	// upstream GetCurrentLanguage
	QString currentLanguage()
	{
		int langType = L_TEXT;
		host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&langType));
		const QString extension = QFileInfo(QString::fromStdString(host().currentPath())).suffix();
		QString language;
		for (DetectionType method : g_config.detectionOrder)
		{
			if (method == CUSTOM_MAPPING || method == EXTENSION_MAPPING)
			{
				if (extension.isEmpty())
					continue;
				const auto& map = method == CUSTOM_MAPPING ? g_customMapping : g_extensionMapping;
				const auto it = map.find(extension);
				if (it == map.end())
				{
					log("Debug", QStringLiteral("Extension \"%1\" is not found in %2extension mappings file.").arg(extension, method == CUSTOM_MAPPING ? QStringLiteral("custom ") : QString()));
					continue;
				}
				language = it->second;
			}
			else
			{
				language = lexerLanguage(langType);
				if (language.isEmpty())
					continue;
			}
			break;
		}
		if (language.trimmed().isEmpty())
			language = QStringLiteral("Plain text");
		return language;
	}

	void updateStatusbar(bool force = false)
	{
		const QString desc = currentLangDesc();
		const QString text = QStringLiteral("\u270EC::S ") + QString::number(g_currentCount) + (desc.trimmed().isEmpty() ? QString() : QStringLiteral(" | ") + desc);
		if (force || text != g_lastStatus)
			host().setStatus(text.toStdString());
		g_lastStatus = text;
	}

	bool enoughTimePassed(qint64 now) { return g_lastActivity < now - kPulseFrequency && g_lastPulse < now - kPulseFrequency; }

	void flushCurrentPulseIfNeeded()
	{
		if (!g_currentPulse.isEmpty())
		{
			g_queue.push_back(g_currentPulse);
			g_currentPulse = Pulse();
			g_currentCount = 0;
		}
	}

	QNetworkProxy proxyFromConfig()
	{
		const QString proxy = g_config.proxy;
		if (proxy.trimmed().isEmpty())
			return QNetworkProxy(QNetworkProxy::NoProxy);
		static const QRegularExpression withAuth(QStringLiteral(R"(\s*(https?:\/\/)?([^\s:]+):([^\s:]+)@([^\s:]+):(\d+)\s*)"));
		static const QRegularExpression plain(QStringLiteral(R"(\s*(https?:\/\/)?([^\s@]+):(\d+)\s*)"));
		if (const auto m = withAuth.match(proxy); m.hasMatch())
		{
			log("Debug", QStringLiteral("A proxy with authentication will be used."));
			return QNetworkProxy(QNetworkProxy::HttpProxy, m.captured(4), static_cast<quint16>(m.captured(5).toUInt()), m.captured(2), m.captured(3));
		}
		if (const auto m = plain.match(proxy); m.hasMatch())
		{
			log("Debug", QStringLiteral("A proxy will be used."));
			return QNetworkProxy(QNetworkProxy::HttpProxy, m.captured(2), static_cast<quint16>(m.captured(3).toUInt()));
		}
		log("Debug", QStringLiteral("No proxy will be used. It's either not set or badly formatted."));
		return QNetworkProxy(QNetworkProxy::NoProxy);
	}

	QString pulseUrl(bool* custom)
	{
		QString url = g_config.apiUrl.trimmed().isEmpty() ? kApiEndpoint : g_config.apiUrl;
		*custom = !g_config.apiUrl.trimmed().isEmpty();
		if (!url.endsWith(QLatin1String("my/pulses")))
			url += QStringLiteral("my/pulses");
		return url;
	}

	// upstream ProcessPendingPulses: the queue, one request at a time; a failure keeps the pulse and stops
	void sendNext()
	{
		while (!g_queue.empty() && g_queue.front().isEmpty())
			g_queue.pop_front();
		if (g_queue.empty() || !g_nppStarted)
		{
			g_sending = false;
			updateStatusbar();
			return;
		}
		if (g_config.apiKey.trimmed().isEmpty())
		{
			log("Warning", QStringLiteral("No API token - cannot pulse!"));
			g_sending = false;
			return;
		}
		g_sending = true;
		if (!g_net)
			g_net = new QNetworkAccessManager(mainWindow());
		g_net->setProxy(proxyFromConfig());
		bool custom = false;
		const QString url = pulseUrl(&custom);
		QNetworkRequest req{QUrl(url)};
		req.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
		req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
		req.setRawHeader("Accept", "*/*");
		req.setRawHeader("X-API-Token", g_config.apiKey.trimmed().toUtf8());
		const QByteArray json = QJsonDocument(g_queue.front().toJson()).toJson(QJsonDocument::Compact);
		log("Debug", QStringLiteral("Pulsing ") + QString::fromUtf8(json));
		g_reply = g_net->post(req, json);
		QObject::connect(g_reply, &QNetworkReply::finished, g_reply, [reply = g_reply.data(), custom, url] {
			reply->deleteLater();
			const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			const QByteArray body = reply->readAll();
			if (reply->error() == QNetworkReply::OperationCanceledError)
			{
				g_sending = false; // shutdown: the pulse stays queued
				return;
			}
			if (reply->error() == QNetworkReply::NoError && status >= 200 && status < 300)
			{
				g_lastPulse = QDateTime::currentMSecsSinceEpoch();
				if (!body.contains("\"ok\"") && !body.contains("success"))
				{
					log("Error", QStringLiteral("Error pulsing, response does not contain \"ok\" or \"success\": ") + QString::fromUtf8(body));
					g_sending = false;
					return;
				}
				log("Debug", QStringLiteral("Pulsed, response: ") + QString::fromUtf8(body));
				if (!g_queue.empty())
					g_queue.pop_front();
				sendNext();
				return;
			}
			g_sending = false;
			if (status == 403)
			{
				log("Error", QStringLiteral("Could not pulse (error 403). Please make sure you entered a valid API token in Code::Stats settings."));
				if (!g_shownInvalidToken)
				{
					g_shownInvalidToken = true;
					nplx::messageBox("Code::Stats \u2013 error 403",
						"Could not pulse. Please make sure you entered a valid API token in Code::Stats settings.\n"
						"All recorded XP from this session will be lost if you do not provide the correct API token!", true);
					promptApiKey();
				}
			}
			else if (status == 404 && custom)
			{
				log("Error", QStringLiteral("Could not pulse (error 404). The entered custom endpoint (%1) is invalid. ").arg(url));
				nplx::messageBox("Code::Stats \u2013 error 404",
					"Could not pulse. Invalid API endpoint URL. Please make sure you entered a valid API URL in Code::Stats settings or delete the value "
					"altogether to restore the default.\nAll recorded XP from this session will be lost if you do not provide the correct API URL path!", true);
				settingsPopup(true);
			}
			else if (status != 0)
				log("Error", QStringLiteral("Could not pulse - HTTP error %1. Server response: %2").arg(status).arg(QString::fromUtf8(body)));
			else
				log("Error", QStringLiteral("Could not pulse. Are you behind a proxy? Try setting a proxy in Code::Stats settings with format "
					"https://user:pass@host:port. ") + reply->errorString());
		});
	}

	// upstream ProcessPulses (the timer)
	void processPulses(bool force)
	{
		if (!g_currentPulse.isEmpty() || !g_queue.empty())
		{
			if (!force && !enoughTimePassed(QDateTime::currentMSecsSinceEpoch()))
			{
				g_timer->start();
				return;
			}
			flushCurrentPulseIfNeeded();
			if (!g_sending)
				sendNext();
		}
		updateStatusbar();
	}

	void handleActivity()
	{
		if (!g_nppStarted)
			return;
		g_currentCount += 1;
		updateStatusbar();
		g_currentPulse.addXpForLanguage(currentLanguage(), 1);
		g_lastActivity = QDateTime::currentMSecsSinceEpoch();
		if (g_timer)
			g_timer->start();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// The dialogs (upstream Forms/ApiKeyForm, Forms/SettingsForm)

	void promptApiKey()
	{
		if (g_apiKeyDialog)
			return;
		log("Info", QStringLiteral("Please input your API token into the Code::Stats window."));
		QDialog dlg(mainWindow());
		g_apiKeyDialog = &dlg;
		dlg.setObjectName(QStringLiteral("CodeStatsApiKey"));
		dlg.setWindowTitle(QStringLiteral("Code::Stats"));
		auto* layout = new QVBoxLayout(&dlg);
		layout->addWidget(new QLabel(QStringLiteral("Code::Stats API token:")));
		auto* key = new QLineEdit;
		key->setObjectName(QStringLiteral("apiKey"));
		key->setMinimumWidth(360);
		Config cfg;
		cfg.read();
		key->setText(cfg.apiKey);
		layout->addWidget(key);
		auto* link = new QLabel(QStringLiteral("Need an account? Visit <a href=\"https://codestats.net\">https://codestats.net</a>"));
		link->setOpenExternalLinks(true);
		layout->addWidget(link);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		if (dlg.exec() == QDialog::Accepted)
		{
			if (g_settingsDialog)
				g_settingsDialog->reject();
			cfg.read();
			cfg.apiKey = key->text().trimmed();
			cfg.save();
			g_config.apiKey = cfg.apiKey;
			g_config.guid = cfg.guid;
			g_shownInvalidToken = false;
		}
	}

	void settingsPopup(bool focusUrl)
	{
		if (g_settingsDialog)
			return;
		Config cfg;
		cfg.read();
		QDialog dlg(mainWindow());
		g_settingsDialog = &dlg;
		dlg.setObjectName(QStringLiteral("CodeStatsSettings"));
		dlg.setWindowTitle(QStringLiteral("Code::Stats Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* form = new QFormLayout;
		auto* key = new QLineEdit(cfg.apiKey);
		key->setObjectName(QStringLiteral("apiKey"));
		key->setMinimumWidth(380);
		form->addRow(QStringLiteral("API token:"), key);
		auto* url = new QLineEdit(cfg.apiUrl.trimmed().isEmpty() ? kApiEndpoint : cfg.apiUrl);
		url->setObjectName(QStringLiteral("apiUrl"));
		form->addRow(QStringLiteral("API URL:"), url);
		form->addRow(QString(), new QLabel(QStringLiteral("Only change API URL if you know what you are doing.")));
		auto* proxy = new QLineEdit(cfg.proxy);
		proxy->setObjectName(QStringLiteral("proxy"));
		form->addRow(QStringLiteral("Proxy (optional):"), proxy);
		form->addRow(QString(), new QLabel(QStringLiteral("Example: https://user:password@host:port")));
		layout->addLayout(form);
		auto* debug = new QCheckBox(QStringLiteral("Enable debug level logging"));
		debug->setObjectName(QStringLiteral("debug"));
		debug->setChecked(cfg.debug);
		layout->addWidget(debug);

		auto* group = new QGroupBox(QStringLiteral("Language detection"));
		auto* g = new QVBoxLayout(group);
		auto* customRow = new QHBoxLayout;
		auto* useCustom = new QCheckBox(QStringLiteral("Override file extension mappings with custom ones"));
		useCustom->setObjectName(QStringLiteral("useCustomMapping"));
		useCustom->setChecked(cfg.useCustomMapping);
		auto* open = new QPushButton(QStringLiteral("Open"));
		open->setObjectName(QStringLiteral("openCustomMapping"));
		customRow->addWidget(useCustom);
		customRow->addWidget(open);
		customRow->addStretch();
		g->addLayout(customRow);
		auto* useExt = new QCheckBox(QStringLiteral("Use Code::Stats file extension mapping"));
		useExt->setObjectName(QStringLiteral("useExtensionMapping"));
		useExt->setChecked(cfg.useExtensionMapping);
		g->addWidget(useExt);
		auto* useLexer = new QCheckBox(QStringLiteral("Use Notepad++ lexer language (top menu \u2192 Language)"));
		useLexer->setObjectName(QStringLiteral("useLexerLanguage"));
		useLexer->setChecked(cfg.useLexerLanguage);
		g->addWidget(useLexer);
		auto* priorityRow = new QHBoxLayout;
		priorityRow->addWidget(new QLabel(QStringLiteral("Detection priority:")));
		auto* prioExt = new QRadioButton(QStringLiteral("extension mapping"));
		prioExt->setObjectName(QStringLiteral("priorityExtension"));
		auto* prioLexer = new QRadioButton(QStringLiteral("lexer language"));
		prioLexer->setObjectName(QStringLiteral("priorityLexer"));
		prioExt->setChecked(cfg.detectionPriority == EXTENSION_MAPPING);
		prioLexer->setChecked(cfg.detectionPriority == LEXER_LANGUAGE);
		priorityRow->addWidget(prioExt);
		priorityRow->addWidget(prioLexer);
		priorityRow->addStretch();
		g->addLayout(priorityRow);
		auto* order = new QLabel;
		order->setObjectName(QStringLiteral("detectionOrder"));
		order->setWordWrap(true);
		g->addWidget(order);
		layout->addWidget(group);

		// upstream LanguageDetectionUIRefresh
		auto refresh = [=] {
			const QString lexerText = QStringLiteral("lexer language (custom language definitions are unsupported due to plugin interface limitations)");
			QStringList things;
			if (useCustom->isChecked())
				things << QStringLiteral("custom file extension mapping");
			if (useExt->isChecked() && useLexer->isChecked())
			{
				prioExt->setEnabled(true);
				prioLexer->setEnabled(true);
				if (!prioExt->isChecked() && !prioLexer->isChecked())
				{
					prioExt->setChecked(cfg.detectionPriority == EXTENSION_MAPPING);
					prioLexer->setChecked(cfg.detectionPriority == LEXER_LANGUAGE);
				}
				if (prioExt->isChecked())
					things << QStringLiteral("file extension mapping") << lexerText;
				else if (prioLexer->isChecked())
					things << lexerText << QStringLiteral("file extension mapping");
			}
			else
			{
				prioExt->setEnabled(false);
				prioLexer->setEnabled(false);
				prioExt->setAutoExclusive(false);
				prioLexer->setAutoExclusive(false);
				prioExt->setChecked(false);
				prioLexer->setChecked(false);
				prioExt->setAutoExclusive(true);
				prioLexer->setAutoExclusive(true);
				if (useExt->isChecked())
					things << QStringLiteral("file extension mapping");
				else if (useLexer->isChecked())
					things << lexerText;
			}
			order->setText(QStringLiteral("Detection order: ") + things.join(QStringLiteral(", "))
				+ (things.isEmpty() ? QStringLiteral("<always treat files as plain text>") : QString()));
		};
		for (QCheckBox* c : {useCustom, useExt, useLexer})
			QObject::connect(c, &QCheckBox::toggled, &dlg, refresh);
		for (QRadioButton* r : {prioExt, prioLexer})
			QObject::connect(r, &QRadioButton::toggled, &dlg, refresh);
		refresh();

		QObject::connect(open, &QPushButton::clicked, &dlg, [] {
			const QString path = customMappingPath();
			if (!QFile::exists(path))
			{
				QDir().mkpath(configDir());
				QFile f(path);
				if (f.open(QIODevice::WriteOnly))
					f.write("{\n}\n");
			}
			host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.toUtf8().constData()));
		});

		auto* buttons = new QDialogButtonBox;
		QPushButton* save = buttons->addButton(QStringLiteral("Save"), QDialogButtonBox::AcceptRole);
		save->setObjectName(QStringLiteral("save"));
		buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
		layout->addWidget(buttons);
		auto focusUrlField = [url] {
			url->setFocus();
			url->selectAll();
			QTimer::singleShot(0, url, [url] {
				QToolTip::showText(url->mapToGlobal(QPoint(0, url->height())), QStringLiteral("To restore the default API URL, simply remove the contents of this field and hit Save."), url);
			});
		};
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			if (g_apiKeyDialog)
				g_apiKeyDialog->reject();
			const QString urlText = url->text();
			if (urlText.trimmed().isEmpty() || urlText == kApiEndpoint)
				cfg.apiUrl.clear();
			else if (cfg.apiUrl != urlText && cfg.apiUrl.trimmed().isEmpty())
			{
				if (!nplx::askYesNo("Are you sure?",
						"API URL should only be changed if you intend to use another instance of Code::Stats service, for example beta or private, "
						"unpublic one.\nIt should normally be kept to default. If you put wrong URL here, no pulses will be registered and all your "
						"recorded XP will be lost.\n\n" + urlText.toStdString() + "\nDo you still want to save this API URL?"))
				{
					focusUrlField();
					return;
				}
				cfg.apiUrl = urlText;
			}
			else
				cfg.apiUrl = urlText;
			cfg.apiKey = key->text().trimmed();
			cfg.proxy = proxy->text().trimmed();
			cfg.debug = debug->isChecked();
			cfg.useExtensionMapping = useExt->isChecked();
			cfg.useLexerLanguage = useLexer->isChecked();
			cfg.detectionPriority = !prioExt->isChecked() ? LEXER_LANGUAGE : EXTENSION_MAPPING;
			cfg.useCustomMapping = useCustom->isChecked();
			cfg.refreshDetectionOrder();
			cfg.save();
			g_shownInvalidToken = false;
			dlg.accept();
		});
		if (focusUrl)
			QTimer::singleShot(0, &dlg, focusUrlField);
		if (dlg.exec() == QDialog::Accepted)
		{
			// upstream SettingsFormOnConfigSaved
			g_config.read();
			loadCustomExtensionMapping();
		}
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Start and shutdown

	void restorePendingPulses()
	{
		QFile f(pendingPulsesPath());
		if (!f.exists() || !f.open(QIODevice::ReadOnly))
			return;
		const QJsonArray list = QJsonDocument::fromJson(f.readAll()).array();
		f.close();
		for (const QJsonValue& v : list)
		{
			Pulse p = Pulse::fromJson(v.toObject());
			log("Info", QStringLiteral("Restoring dumped pulse: ") + QString::fromUtf8(QJsonDocument(p.toJson()).toJson(QJsonDocument::Compact)));
			g_queue.push_back(std::move(p));
		}
		f.remove();
	}

	void initialize()
	{
		QFile::remove(logPath());
		log("Info", QStringLiteral("Initializing Code::Stats v%1").arg(QLatin1String(kVersion)));
		g_currentPulse = Pulse();
		g_config.read();
		log("Debug", QStringLiteral("Loaded config"));
		loadExtensionMapping();
		loadCustomExtensionMapping();
		g_timer = new QTimer(mainWindow());
		g_timer->setSingleShot(true);
		g_timer->setInterval(kPulseFrequency);
		QObject::connect(g_timer, &QTimer::timeout, [] { processPulses(false); });
		restorePendingPulses();
		if (!g_queue.empty())
			g_timer->start();
		log("Info", QStringLiteral("Finished initializing Code::Stats v%1").arg(QLatin1String(kVersion)));
		if (g_config.apiKey.trimmed().isEmpty())
			nplx::post(promptApiKey);
	}

	void cleanUp()
	{
		g_nppStarted = false;
		log("Info", QStringLiteral("Plugin cleanup on shutdown..."));
		flushCurrentPulseIfNeeded();
		if (g_timer)
			g_timer->stop();
		if (g_reply)
		{
			QNetworkReply* r = g_reply;
			r->disconnect();
			r->abort();
		}
		QJsonArray unsaved;
		for (const Pulse& p : g_queue)
			if (!p.isEmpty())
			{
				unsaved.append(p.toJson());
				log("Info", QStringLiteral("Unsaved pulse: ") + QString::fromUtf8(QJsonDocument(p.toJson()).toJson(QJsonDocument::Compact)));
			}
		g_queue.clear();
		if (!unsaved.isEmpty())
		{
			log("Info", QStringLiteral("Dumping %1 unsaved pulses to file at: %2").arg(unsaved.size()).arg(pendingPulsesPath()));
			QFile f(pendingPulsesPath());
			if (f.open(QIODevice::WriteOnly))
				f.write(QJsonDocument(unsaved).toJson(QJsonDocument::Compact));
		}
		log("Info", QStringLiteral("Plugin cleanup on shutdown finished"));
		g_timer = nullptr; // owned by the main window
		g_net = nullptr;
	}

	FuncItem g_funcs[1];

	struct Init
	{
		Init()
		{
			nplx::setItemName(g_funcs[0], "Code::Stats settings");
			g_funcs[0]._pFunc = [] { settingsPopup(false); };
		}
	} g_init;

	void notify(SCNotification* n)
	{
		const bool fromHost = n->nmhdr.hwndFrom == host().data()._nppHandle;
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				if (!fromHost)
					break;
				initialize();
				g_nppStarted = true;
				updateStatusbar(true);
				break;
			case NPPN_TBMODIFICATION:
				if (fromHost)
				{
					static const std::string png = pluginDir() + "/CodeStats.png";
					toolbarIconsWithDarkMode tb{nullptr, png.c_str(), png.c_str()};
					host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[0]._cmdID), reinterpret_cast<LPARAM>(&tb));
				}
				break;
			case NPPN_LANGCHANGED:
				if (fromHost)
					updateStatusbar();
				break;
			case NPPN_BUFFERACTIVATED:
				if (fromHost && g_nppStarted)
					updateStatusbar(true);
				break;
			case NPPN_SHUTDOWN:
				if (fromHost)
					cleanUp();
				break;
			case SCN_CHARADDED:
				if (!fromHost)
					handleActivity();
				break;
			case SCN_MODIFIED:
			{
				const int both = SC_PERFORMED_USER | SC_MOD_DELETETEXT;
				if (!fromHost && g_nppStarted && (n->modificationType & both) == both)
					handleActivity();
				break;
			}
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// test hooks: the current pulse and queue as JSON, and sending them now (without the 10 second wait)
NPLX_PLUGIN_EXPORT const char* nplxCodeStatsState()
{
	static QByteArray out;
	QJsonArray queue;
	for (const Pulse& p : g_queue)
		queue.append(p.toJson());
	out = QJsonDocument(QJsonObject{{QStringLiteral("count"), g_currentCount},
							{QStringLiteral("current"), g_currentPulse.toJson()},
							{QStringLiteral("queue"), queue},
							{QStringLiteral("sending"), g_sending}})
			  .toJson(QJsonDocument::Compact);
	return out.constData();
}

NPLX_PLUGIN_EXPORT void nplxCodeStatsProcessNow() { processPulses(true); }

NPLX_PLUGIN_ENTRY_POINTS("Code::Stats", g_funcs, 1, notify, message)
