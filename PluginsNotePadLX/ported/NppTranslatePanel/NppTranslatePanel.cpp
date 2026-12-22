// NppTranslatePanel 0.3.5 - live translation of the active document in a dockable panel
// Copyright (c) Jerryk133, Apache License 2.0 (see LICENSE)
// https://github.com/Jerryk133/NppTranslatePanel
//
// A C++/Qt rewrite of upstream's C# plugin (Main.cs, Translation/*, Forms/TranslatePanel.cs, Forms/SettingsForm.cs,
// Forms/ScintillaOutput.cs, Utils/ScintillaStyleSynchronizer.cs, Utils/TranslationExport.cs, Utils/PrivacyConsent.cs,
// Utils/DiagnosticsLogger.cs, Utils/ToolbarIconSet.cs):
//  - Show Translate Panel: a dock (right) with a read-only Scintilla view of the translation, the status (provider,
//    characters, API requests, cache hits, time), a busy bar, Open in New Tab and Save As...;
//  - Translate (toolbar button): the selection if there is one, else the document; Translate Entire Document;
//    Translate Selection (kept for the Shortcut Mapper, hidden from the menu as upstream); Open Translation in New
//    Tab (with the source language); Save Translation As... (UTF-8, "<name>[.selection].<target>.<ext>");
//  - providers: MyMemory (free, GET, 450-character chunks split at sentence ends) and DeepL (API key, Free or Pro
//    endpoint, batches of 50 texts / 60,000 characters); paragraphs (split at blank lines) are cached per language
//    pair for the session (5,000 entries); a newer request cancels the running one; a rate limit stops the run;
//  - optional translation after typing stops (debounce, at least 200 ms) and after switching tabs; nothing is sent
//    before the per-provider privacy confirmation (declining turns the automatic translation off); hiding the panel
//    stops automatic translation;
//  - the panel follows the editor: scrolling both ways, zoom, wrap mode, tabs and indentation, and its styles;
//  - Settings (Translator / Application Behavior tabs, Clear Translation Cache, Reset to Defaults) in
//    plugins/config/NppTranslatePanel/NppTranslatePanel.ini (upstream's sections, keys and comments);
//    NppTranslatePanel.log next to it, with counts only (never text or keys).
//
// NPLX: "Match source syntax highlighting" gives the panel the document's own lexer (NPPM_CREATELEXER), properties
//       and styles; keyword lists cannot be read back from a view, so keywords are not coloured (upstream: its own
//       container highlighter fed by langs.xml and stylers.xml, with a Markdown highlighter).
// NPLX: the DeepL API key is kept in the desktop keyring (libsecret; the ini keeps "keyring:" in deepl_api_key);
//       without a keyring it is kept until NotePadLX is closed (upstream: Windows DPAPI, "dpapi:..." in the ini).
//       A plain key already in the ini is used as is, as upstream.
// NPLX: the paragraphs of the translation are joined with the document's end of line (upstream: always CRLF).
// NPLX: "Use Notepad++ editor colors for plugin windows" gives the panel the editor's default colours; the settings
//       dialog follows the NotePadLX theme. The system language of the target list is the Qt locale's.
// NPLX: there are no translation files for the plugin's own UI upstream, so it is in English.

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>

#include "menuCmdID.h"

#include <dlfcn.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

using nplx::host;

namespace
{
	constexpr const char* kPluginName = "NppTranslatePanel";
	constexpr const char* kVersion = "0.3.5.0";
	constexpr int kMaxChunkChars = 450;
	constexpr int kDeepLChunkChars = 20000;
	constexpr int kMaxBatchItems = 50;
	constexpr int kMaxBatchChars = 60000;
	constexpr int kCacheMaxEntries = 5000;
	constexpr const char* kKeyringMarker = "keyring:";

	enum Cmd
	{
		ShowPanelCmd = 0,
		TranslateEntireDocumentCmd,
		TranslateSelectionCmd,
		TranslateCmd,
		OpenInNewTabCmd,
		SaveAsCmd,
		Separator1,
		SettingsCmd,
		Separator2,
		AboutCmd,
		CmdCount
	};
	FuncItem g_funcs[CmdCount];

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }
	LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) { return host().sci(msg, w, l); }

	QString configDir() { return QString::fromStdString(host().pluginsConfigDir()) + QLatin1Char('/') + QLatin1String(kPluginName); }

	// ---------------------------------------------------------------------------------------------------------------
	// Utils/Settings.cs (SettingsBase: "; description" before each key, sections in declaration order, keys sorted)

	struct Settings
	{
		QString source_language = QStringLiteral("en");
		QString target_language = QStringLiteral("cs");
		int debounce_ms = 1000;
		QString mymemory_contact_email;
		QString translator_provider = QStringLiteral("MyMemory");
		QString deepl_api_key;
		bool deepl_use_free_api = true;
		bool auto_translate_on_edit = false;
		bool translate_on_tab_change = false;
		bool synchronize_scrolling = true;
		bool match_source_syntax_highlighting = true;
		QString privacy_notice_accepted_provider;
		bool use_npp_styling = true;
	} g_settings;

	QString g_deepLKey; // the clear key, from the keyring or the ini

	QString iniPath() { return configDir() + QLatin1Char('/') + QLatin1String(kPluginName) + QStringLiteral(".ini"); }

	// libsecret, loaded at run time (as ERPHelper)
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
		Schema schema{"org.notepadlx.NppTranslatePanel", 0, {{"key", 0}, {nullptr, 0}}, {}};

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
				clear(&schema, nullptr, &error, "key", "deepl_api_key", nullptr);
				return true;
			}
			return store(&schema, nullptr, "NppTranslatePanel: DeepL API key", value.toUtf8().constData(), nullptr, &error, "key", "deepl_api_key", nullptr) && !error;
		}
		QString load()
		{
			if (!ok())
				return QString();
			void* error = nullptr;
			char* p = lookup(&schema, nullptr, &error, "key", "deepl_api_key", nullptr);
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

	// SecretProtector.Unprotect: a protected value, or the value itself
	QString unprotect(const QString& stored)
	{
		if (stored.isEmpty())
			return QString();
		if (stored == QLatin1String(kKeyringMarker))
			return keyring().load();
		if (stored.startsWith(QLatin1String("dpapi:")))
			return QString(); // a Windows-encrypted key cannot be read here
		return stored;
	}

	// SecretProtector.Protect: what the ini keeps
	QString protect(const QString& clear)
	{
		if (clear.isEmpty())
		{
			keyring().save(QString());
			return QString();
		}
		return keyring().save(clear) ? QString::fromLatin1(kKeyringMarker) : QString();
	}

	void loadSettings()
	{
		g_settings = Settings();
		QFile f(iniPath());
		if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
			return;
		std::map<QString, QString> values; // "section/key"
		QString section;
		for (const QString& raw : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
		{
			const QString line = raw.trimmed();
			if (line.isEmpty() || line.startsWith(QLatin1Char(';')))
				continue;
			if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
			{
				section = line.mid(1, line.size() - 2).trimmed();
				continue;
			}
			const qsizetype eq = line.indexOf(QLatin1Char('='));
			if (eq > 0)
				values[section + QLatin1Char('/') + line.left(eq).trimmed()] = line.mid(eq + 1).trimmed();
		}
		auto str = [&](const char* key, QString& out) {
			if (auto it = values.find(QString::fromLatin1(key)); it != values.end() && !it->second.isEmpty())
				out = it->second;
		};
		auto boolean = [&](const char* key, bool& out) {
			if (auto it = values.find(QString::fromLatin1(key)); it != values.end())
			{
				if (it->second.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
					out = true;
				else if (it->second.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0)
					out = false;
			}
		};
		str("Translation/source_language", g_settings.source_language);
		str("Translation/target_language", g_settings.target_language);
		if (auto it = values.find(QStringLiteral("Translation/debounce_ms")); it != values.end())
		{
			bool ok = false;
			const int v = it->second.toInt(&ok);
			if (ok)
				g_settings.debounce_ms = v;
		}
		str("Translation/mymemory_contact_email", g_settings.mymemory_contact_email);
		str("Translation/translator_provider", g_settings.translator_provider);
		str("Translation/deepl_api_key", g_settings.deepl_api_key);
		boolean("Translation/deepl_use_free_api", g_settings.deepl_use_free_api);
		boolean("Behavior/auto_translate_on_edit", g_settings.auto_translate_on_edit);
		boolean("Behavior/translate_on_tab_change", g_settings.translate_on_tab_change);
		boolean("Behavior/synchronize_scrolling", g_settings.synchronize_scrolling);
		boolean("Behavior/match_source_syntax_highlighting", g_settings.match_source_syntax_highlighting);
		str("Privacy/privacy_notice_accepted_provider", g_settings.privacy_notice_accepted_provider);
		boolean("Styling/use_npp_styling", g_settings.use_npp_styling);
		g_deepLKey = unprotect(g_settings.deepl_api_key);
	}

	void saveSettings()
	{
		QDir().mkpath(configDir());
		QSaveFile f(iniPath());
		if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
			return;
		auto b = [](bool v) { return v ? QStringLiteral("True") : QStringLiteral("False"); };
		struct Key
		{
			const char* name;
			const char* description;
			QString value;
		};
		const std::vector<std::pair<const char*, std::vector<Key>>> sections = {
			{"Translation",
			 {
				 {"debounce_ms", "How long to wait, in milliseconds, after you stop typing before requesting a translation.", QString::number(g_settings.debounce_ms)},
				 {"deepl_api_key", "DeepL API key encrypted for the current Windows user.", g_settings.deepl_api_key},
				 {"deepl_use_free_api", "Use the DeepL API Free endpoint instead of the DeepL API Pro endpoint.", b(g_settings.deepl_use_free_api)},
				 {"mymemory_contact_email", "Optional email address passed to the MyMemory translation API. Raises the free daily quota from 5,000 to 50,000 characters. Leave empty to stay anonymous.", g_settings.mymemory_contact_email},
				 {"source_language", "Language code of the text you are writing, e.g. \"en\", \"cs\", \"de\". See https://mymemory.translated.net for the list of supported codes.", g_settings.source_language},
				 {"target_language", "Language code to translate into, e.g. \"cs\", \"en\", \"de\".", g_settings.target_language},
				 {"translator_provider", "Translation provider used by the plugin.", g_settings.translator_provider},
			 }},
			{"Behavior",
			 {
				 {"auto_translate_on_edit", "Automatically translate after the document text changes.", b(g_settings.auto_translate_on_edit)},
				 {"match_source_syntax_highlighting", "Use the active document's language definition, colors and text styles in the translation panel.", b(g_settings.match_source_syntax_highlighting)},
				 {"synchronize_scrolling", "Synchronize vertical scrolling between the editor and the translation panel.", b(g_settings.synchronize_scrolling)},
				 {"translate_on_tab_change", "Translate immediately after switching to another document tab.", b(g_settings.translate_on_tab_change)},
			 }},
			{"Privacy", {{"privacy_notice_accepted_provider", "Translation provider for which the user confirmed that requested text may be sent over the internet.", g_settings.privacy_notice_accepted_provider}}},
			{"Styling", {{"use_npp_styling", "Use the same colors as the editor window for this plugin's forms?", b(g_settings.use_npp_styling)}}},
		};
		QByteArray out = QByteArray("; ") + kPluginName + " settings file\n";
		for (const auto& [section, keys] : sections)
		{
			out += QByteArray("\n[") + section + "]\n";
			for (const Key& k : keys)
			{
				QString description = QString::fromUtf8(k.description);
				if (QLatin1String(k.name) == QLatin1String("deepl_api_key"))
					description = QStringLiteral("DeepL API key: \"keyring:\" when it is kept in the desktop keyring.");
				out += "; " + description.toUtf8() + '\n';
				out += QByteArray(k.name) + '=' + k.value.toUtf8() + '\n';
			}
		}
		f.write(out);
		(void)f.commit();
	}

	// Utils/DiagnosticsLogger.cs
	struct RunInfo
	{
		QString provider;
		qsizetype characterCount = 0;
		qsizetype paragraphCount = 0;
		int apiRequests = 0;
		int cacheHits = 0;
		qint64 durationMs = 0;
		bool selectionOnly = false;
	};

	void logRun(const char* outcome, const RunInfo& info, const QString& detail = QString())
	{
		QDir().mkpath(configDir());
		QFile f(configDir() + QStringLiteral("/NppTranslatePanel.log"));
		if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
			return;
		QString line = QStringLiteral("%1\t%2\tprovider=%3\tchars=%4\tparagraphs=%5\trequests=%6\tcacheHits=%7\tdurationMs=%8")
						   .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), QString::fromLatin1(outcome), info.provider)
						   .arg(info.characterCount)
						   .arg(info.paragraphCount)
						   .arg(info.apiRequests)
						   .arg(info.cacheHits)
						   .arg(info.durationMs);
		if (!detail.isNull())
			line += QStringLiteral("\tdetail=") + QString(detail).replace(QLatin1Char('\r'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\t'), QLatin1Char(' '));
		f.write(line.toUtf8() + '\n');
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Translation/*: the providers

	struct TranslationError
	{
		QString message;
		bool rateLimit = false;
	};

	using BatchCallback = std::function<void(std::optional<TranslationError>, QStringList)>;

	QNetworkAccessManager& network()
	{
		static auto* nam = new QNetworkAccessManager(qApp);
		return *nam;
	}

	struct Provider
	{
		virtual ~Provider() = default;
		virtual QString name() const = 0;
		virtual bool batches() const { return false; }
		virtual int chunkChars() const { return kMaxChunkChars; }
		// translates the texts (one text unless batches()); returns the reply, to abort it
		virtual QNetworkReply* translate(const QStringList& texts, const QString& sourceLang, const QString& targetLang, BatchCallback done) = 0;
	};

	QString innermost(QNetworkReply* reply) { return reply->errorString(); }

	// MyMemoryTranslator.cs
	struct MyMemory : Provider
	{
		QString contactEmail;
		QString name() const override { return QStringLiteral("MyMemory"); }
		QNetworkReply* translate(const QStringList& texts, const QString& sourceLang, const QString& targetLang, BatchCallback done) override
		{
			const QString text = texts.value(0);
			if (text.trimmed().isEmpty())
			{
				QTimer::singleShot(0, qApp, [done, text] { done(std::nullopt, {text}); });
				return nullptr;
			}
			QUrl url(qEnvironmentVariableIsSet("NPLX_TRANSLATEPANEL_MYMEMORY_URL") ? qEnvironmentVariable("NPLX_TRANSLATEPANEL_MYMEMORY_URL") : QStringLiteral("https://api.mymemory.translated.net/get"));
			QUrlQuery query;
			query.addQueryItem(QStringLiteral("q"), QString::fromLatin1(QUrl::toPercentEncoding(text)));
			query.addQueryItem(QStringLiteral("langpair"), QString::fromLatin1(QUrl::toPercentEncoding(sourceLang + QLatin1Char('|') + targetLang)));
			if (!contactEmail.trimmed().isEmpty())
				query.addQueryItem(QStringLiteral("de"), QString::fromLatin1(QUrl::toPercentEncoding(contactEmail)));
			url.setQuery(query.query(QUrl::FullyEncoded), QUrl::StrictMode);
			QNetworkRequest request(url);
			request.setTransferTimeout(15000);
			QNetworkReply* reply = network().get(request);
			QObject::connect(reply, &QNetworkReply::finished, reply, [reply, done] {
				reply->deleteLater();
				if (reply->error() == QNetworkReply::OperationCanceledError)
					return;
				const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (status == 429)
				{
					done(TranslationError{QStringLiteral("MyMemory rate or daily quota limit was reached (HTTP 429). Try again later or add a contact email in Settings > Translator to increase the documented free quota."), true}, {});
					return;
				}
				if (reply->error() != QNetworkReply::NoError)
				{
					done(TranslationError{QStringLiteral("HTTP request to MyMemory failed: ") + innermost(reply)}, {});
					return;
				}
				const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
				if (!doc.isObject())
				{
					done(TranslationError{QStringLiteral("MyMemory response was not a JSON object.")}, {});
					return;
				}
				const QJsonObject root = doc.object();
				if (root.contains(QLatin1String("responseStatus")) && root.value(QLatin1String("responseStatus")).toVariant().toInt() != 200)
				{
					const QString detail = root.contains(QLatin1String("responseDetails")) ? root.value(QLatin1String("responseDetails")).toVariant().toString() : QStringLiteral("unknown error");
					done(TranslationError{QStringLiteral("MyMemory returned an error: ") + detail}, {});
					return;
				}
				const QJsonValue translated = root.value(QLatin1String("responseData")).toObject().value(QLatin1String("translatedText"));
				if (!translated.isString())
				{
					done(TranslationError{QStringLiteral("MyMemory response did not contain translatedText.")}, {});
					return;
				}
				done(std::nullopt, {translated.toString()});
			});
			return reply;
		}
	};

	// DeepLTranslator.cs
	struct DeepL : Provider
	{
		QString apiKey;
		bool useFreeApi = true;
		QString name() const override { return QStringLiteral("DeepL"); }
		bool batches() const override { return true; }
		int chunkChars() const override { return kDeepLChunkChars; }
		static QString normalize(const QString& language) { return language.trimmed().replace(QLatin1Char('_'), QLatin1Char('-')).toUpper(); }
		QNetworkReply* translate(const QStringList& texts, const QString& sourceLang, const QString& targetLang, BatchCallback done) override
		{
			if (texts.isEmpty())
			{
				QTimer::singleShot(0, qApp, [done] { done(std::nullopt, {}); });
				return nullptr;
			}
			if (apiKey.trimmed().isEmpty())
			{
				QTimer::singleShot(0, qApp, [done] { done(TranslationError{QStringLiteral("DeepL API key is missing. Add it in Settings > Translator.")}, {}); });
				return nullptr;
			}
			QUrlQuery form;
			for (const QString& text : texts)
				form.addQueryItem(QStringLiteral("text"), QString::fromLatin1(QUrl::toPercentEncoding(text)));
			form.addQueryItem(QStringLiteral("target_lang"), QString::fromLatin1(QUrl::toPercentEncoding(normalize(targetLang))));
			if (!sourceLang.trimmed().isEmpty() && sourceLang.compare(QLatin1String("auto"), Qt::CaseInsensitive) != 0)
				form.addQueryItem(QStringLiteral("source_lang"), QString::fromLatin1(QUrl::toPercentEncoding(normalize(sourceLang))));
			const QString endpoint = qEnvironmentVariableIsSet("NPLX_TRANSLATEPANEL_DEEPL_URL") ? qEnvironmentVariable("NPLX_TRANSLATEPANEL_DEEPL_URL")
				: useFreeApi																	  ? QStringLiteral("https://api-free.deepl.com/v2/translate")
																								  : QStringLiteral("https://api.deepl.com/v2/translate");
			QNetworkRequest request{QUrl(endpoint)};
			request.setTransferTimeout(20000);
			request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
			request.setRawHeader("Authorization", "DeepL-Auth-Key " + apiKey.trimmed().toUtf8());
			QNetworkReply* reply = network().post(request, form.query(QUrl::FullyEncoded).toLatin1());
			const qsizetype count = texts.size();
			QObject::connect(reply, &QNetworkReply::finished, reply, [reply, done, count] {
				reply->deleteLater();
				if (reply->error() == QNetworkReply::OperationCanceledError)
					return;
				const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				if (status == 0 && reply->error() != QNetworkReply::NoError)
				{
					done(TranslationError{QStringLiteral("HTTP request to DeepL failed: ") + innermost(reply)}, {});
					return;
				}
				if (status == 403)
					return done(TranslationError{QStringLiteral("DeepL rejected the API key. Check the key and the Free/Pro API selection.")}, {});
				if (status == 456)
					return done(TranslationError{QStringLiteral("DeepL monthly character quota has been reached (HTTP 456)."), true}, {});
				if (status == 429)
					return done(TranslationError{QStringLiteral("DeepL is receiving requests too quickly (HTTP 429). Wait briefly and try again."), true}, {});
				if (status < 200 || status >= 300)
					return done(TranslationError{QStringLiteral("DeepL returned HTTP %1: %2").arg(status).arg(reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString())}, {});
				const QJsonArray translations = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("translations")).toArray();
				if (translations.size() != count)
					return done(TranslationError{QStringLiteral("DeepL response contained an unexpected number of translations.")}, {});
				QStringList results;
				for (const QJsonValue& t : translations)
				{
					const QJsonValue text = t.toObject().value(QLatin1String("text"));
					if (!text.isString())
						return done(TranslationError{QStringLiteral("DeepL response did not contain translated text.")}, {});
					results << text.toString();
				}
				done(std::nullopt, results);
			});
			return reply;
		}
	};

	// Segmenter.cs: paragraphs at two or more line breaks (CRLF, CR or LF)
	QStringList splitParagraphs(const QString& text)
	{
		static const QRegularExpression paragraphBreak(QStringLiteral("(?:\\r\\n|\\r(?!\\n)|(?<!\\r)\\n){2,}"));
		QStringList paragraphs;
		for (const QString& part : text.split(paragraphBreak))
		{
			qsizetype a = 0, b = part.size();
			while (a < b && (part[a] == QLatin1Char('\r') || part[a] == QLatin1Char('\n')))
				++a;
			while (b > a && (part[b - 1] == QLatin1Char('\r') || part[b - 1] == QLatin1Char('\n')))
				--b;
			if (b > a)
				paragraphs << part.mid(a, b - a);
		}
		return paragraphs;
	}

	// ChangeWatcher.SplitIntoChunks: at sentence ends, a sentence longer than maxLen is hard-cut
	QStringList splitIntoChunks(const QString& text, int maxLen)
	{
		static const QRegularExpression sentenceBoundary(QStringLiteral("(?<=[\\.\\!\\?])\\s+"));
		QStringList out;
		QString current;
		for (const QString& sentence : text.split(sentenceBoundary))
		{
			QString remaining = sentence;
			while (remaining.size() > maxLen)
			{
				if (!current.isEmpty())
				{
					out << current;
					current.clear();
				}
				out << remaining.left(maxLen);
				remaining = remaining.mid(maxLen);
			}
			const qsizetype extra = (current.isEmpty() ? 0 : 1) + remaining.size();
			if (current.size() + extra > maxLen)
			{
				out << current;
				current.clear();
			}
			if (!current.isEmpty())
				current += QLatin1Char(' ');
			current += remaining;
		}
		if (!current.isEmpty())
			out << current;
		return out;
	}

	// TranslationCache.cs
	struct Cache
	{
		std::map<QString, QString> entries;
		static QString key(const QString& s, const QString& t, const QString& text) { return s + QStringLiteral("::") + t + QStringLiteral("::") + text; }
		std::optional<QString> get(const QString& s, const QString& t, const QString& text) const
		{
			auto it = entries.find(key(s, t, text));
			return it == entries.end() ? std::nullopt : std::optional<QString>(it->second);
		}
		void set(const QString& s, const QString& t, const QString& text, const QString& translated)
		{
			if (entries.size() >= static_cast<size_t>(kCacheMaxEntries))
				entries.clear();
			entries[key(s, t, text)] = translated;
		}
	};

	// ChangeWatcher.cs
	class Watcher
	{
	public:
		std::function<void(const QString&)> ready;
		std::function<void(const QString&)> failed;
		std::function<void(const RunInfo&)> started;
		std::function<void(const RunInfo&)> completed;
		std::unique_ptr<Provider> provider = std::make_unique<MyMemory>();
		QString sourceLang = QStringLiteral("en");
		QString targetLang = QStringLiteral("cs");
		int debounceMs = 1000;
		bool enabled = false;

		Watcher()
		{
			m_debounce.setSingleShot(true);
			QObject::connect(&m_debounce, &QTimer::timeout, [this] { run(std::nullopt, false); });
		}

		void notifyTextChanged()
		{
			if (!enabled)
				return;
			m_debounce.start(std::max(200, debounceMs));
		}
		void translateDocumentNow()
		{
			if (!enabled)
				return;
			m_debounce.stop();
			run(std::nullopt, false);
		}
		void translateTextNow(const QString& text, bool selectionOnly)
		{
			if (!enabled)
				return;
			m_debounce.stop();
			run(text, selectionOnly);
		}
		void resetCache() { m_cache.entries.clear(); }
		bool running() const { return static_cast<bool>(m_run); }

	private:
		struct Job
		{
			std::vector<int> batch;	  // DeepL: paragraphs sent together
			int chunked = -1;		  // a paragraph sent in chunks
			QStringList chunks;
			QStringList chunkResults;
		};
		struct Run
		{
			int generation = 0;
			QStringList paragraphs;
			QStringList translated;
			QString separator;
			RunInfo info;
			QElapsedTimer clock;
			std::vector<Job> jobs;
			size_t job = 0;
			bool anyFailure = false;
			QString lastFailure;
			QPointer<QNetworkReply> reply;
		};

		void run(std::optional<QString> requested, bool selectionOnly)
		{
			if (!provider)
				return;
			cancel();
			auto r = std::make_shared<Run>();
			r->generation = ++m_generation;
			const QString fullText = requested ? *requested : QString::fromStdString(host().text());
			const int eol = static_cast<int>(sci(SCI_GETEOLMODE));
			const QString lineEnd = eol == SC_EOL_CRLF ? QStringLiteral("\r\n") : eol == SC_EOL_CR ? QStringLiteral("\r") : QStringLiteral("\n");
			r->separator = lineEnd + lineEnd;
			r->paragraphs = splitParagraphs(fullText);
			for (qsizetype i = 0; i < r->paragraphs.size(); ++i)
				r->translated << QString();
			r->info.provider = provider->name();
			r->info.characterCount = fullText.size();
			r->info.paragraphCount = r->paragraphs.size();
			r->info.selectionOnly = selectionOnly;
			r->clock.start();
			planJobs(*r);
			m_run = r;
			if (started)
				started(r->info);
			if (m_run == r)
				next(r);
		}

		void cancel()
		{
			if (m_run && m_run->reply)
				m_run->reply->abort();
			m_run.reset();
		}

		void planJobs(Run& r)
		{
			Job batch;
			qsizetype batchChars = 0;
			auto flush = [&] {
				if (!batch.batch.empty())
					r.jobs.push_back(std::move(batch));
				batch = Job();
				batchChars = 0;
			};
			for (int i = 0; i < r.paragraphs.size(); ++i)
			{
				const QString& paragraph = r.paragraphs[i];
				if (auto cached = m_cache.get(sourceLang, targetLang, paragraph))
				{
					++r.info.cacheHits;
					r.translated[i] = *cached;
					continue;
				}
				if (!provider->batches() || paragraph.size() > kDeepLChunkChars)
				{
					if (provider->batches())
						flush();
					Job job;
					job.chunked = i;
					job.chunks = paragraph.size() <= provider->chunkChars() ? QStringList{paragraph} : splitIntoChunks(paragraph, provider->chunkChars());
					r.jobs.push_back(std::move(job));
					continue;
				}
				if (static_cast<int>(batch.batch.size()) >= kMaxBatchItems || batchChars + paragraph.size() > kMaxBatchChars)
					flush();
				batch.batch.push_back(i);
				batchChars += paragraph.size();
			}
			flush();
		}

		void finish(const std::shared_ptr<Run>& r)
		{
			m_run.reset();
			r->info.durationMs = r->clock.elapsed();
			if (ready)
				ready(r->translated.join(r->separator));
			if (r->anyFailure)
			{
				logRun("failed", r->info, r->lastFailure);
				if (failed)
					failed(r->lastFailure);
			}
			else
			{
				logRun("completed", r->info);
				if (completed)
					completed(r->info);
			}
		}

		void fail(const std::shared_ptr<Run>& r, const QString& message)
		{
			m_run.reset();
			r->info.durationMs = r->clock.elapsed();
			logRun("failed", r->info, message);
			if (failed)
				failed(message);
		}

		void next(const std::shared_ptr<Run>& r)
		{
			if (m_run != r)
				return;
			if (r->job >= r->jobs.size())
			{
				finish(r);
				return;
			}
			Job& job = r->jobs[r->job];
			const int generation = r->generation;
			if (!job.batch.empty())
			{
				QStringList texts;
				for (int i : job.batch)
					texts << r->paragraphs[i];
				++r->info.apiRequests;
				r->reply = provider->translate(texts, sourceLang, targetLang, [this, r, generation, texts](std::optional<TranslationError> error, QStringList results) {
					if (!m_run || m_run->generation != generation)
						return;
					if (error)
						return fail(r, error->message);
					Job& j = r->jobs[r->job];
					for (qsizetype k = 0; k < results.size(); ++k)
					{
						r->translated[j.batch[static_cast<size_t>(k)]] = results[k];
						m_cache.set(sourceLang, targetLang, texts[k], results[k]);
					}
					++r->job;
					next(r);
				});
				return;
			}
			// the next chunk of a paragraph
			const qsizetype k = job.chunkResults.size();
			if (k == job.chunks.size())
			{
				const QString result = job.chunkResults.join(QLatin1Char(' '));
				r->translated[job.chunked] = result;
				m_cache.set(sourceLang, targetLang, r->paragraphs[job.chunked], result);
				++r->job;
				return next(r);
			}
			const QString chunk = job.chunks[k];
			if (job.chunks.size() > 1)
				if (auto cached = m_cache.get(sourceLang, targetLang, chunk))
				{
					++r->info.cacheHits;
					job.chunkResults << *cached;
					return next(r);
				}
			++r->info.apiRequests;
			r->reply = provider->translate({chunk}, sourceLang, targetLang, [this, r, generation, chunk](std::optional<TranslationError> error, QStringList results) {
				if (!m_run || m_run->generation != generation)
					return;
				Job& j = r->jobs[r->job];
				if (error)
				{
					// a rate limit (or any DeepL failure) ends the run; MyMemory keeps going with the source paragraph
					if (error->rateLimit || provider->batches())
						return fail(r, error->message);
					r->anyFailure = true;
					r->lastFailure = error->message;
					r->translated[j.chunked] = r->paragraphs[j.chunked];
					++r->job;
					return next(r);
				}
				const QString result = results.value(0);
				if (j.chunks.size() > 1)
					m_cache.set(sourceLang, targetLang, chunk, result);
				j.chunkResults << result;
				next(r);
			});
		}

		QTimer m_debounce;
		Cache m_cache;
		std::shared_ptr<Run> m_run;
		int m_generation = 0;
	} g_watcher;

	void applySettingsToWatcher()
	{
		g_watcher.sourceLang = g_settings.source_language;
		g_watcher.targetLang = g_settings.target_language;
		g_watcher.debounceMs = g_settings.debounce_ms;
		g_watcher.resetCache();
		if (g_settings.translator_provider.compare(QLatin1String("DeepL"), Qt::CaseInsensitive) == 0)
		{
			auto p = std::make_unique<DeepL>();
			p->apiKey = g_deepLKey;
			p->useFreeApi = g_settings.deepl_use_free_api;
			g_watcher.provider = std::move(p);
		}
		else
		{
			auto p = std::make_unique<MyMemory>();
			p->contactEmail = g_settings.mymemory_contact_email;
			g_watcher.provider = std::move(p);
		}
	}

	// Main.CommandMenuInit: the settings, once the host is known
	void ensureSettings()
	{
		static bool loaded = false;
		if (loaded || !host().data()._nppHandle)
			return;
		loaded = true;
		loadSettings();
		applySettingsToWatcher();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Utils/TranslationExport.cs

	struct Output
	{
		QString text;
		QString sourceFilePath;
		QString targetLanguage;
		int sourceLanguage = 0; // LangType
		bool selectionOnly = false;
	};

	QString sanitize(const QString& value, const QString& fallback)
	{
		QString result = value.trimmed().isEmpty() ? fallback : value.trimmed();
		result.replace(QLatin1Char('/'), QLatin1Char('_')).replace(QChar(0), QLatin1Char('_'));
		return result.trimmed().isEmpty() ? fallback : result;
	}

	QString suggestedFileName(const QString& sourcePath, const QString& targetLanguage, bool selectionOnly)
	{
		const QFileInfo info(sourcePath);
		const QString name = sourcePath.isEmpty() ? QString() : info.fileName();
		QString extension = info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix();
		const QString base = name.trimmed().isEmpty() ? QStringLiteral("translation") : extension.isEmpty() ? name : info.completeBaseName();
		if (extension.isEmpty())
			extension = QStringLiteral(".txt");
		return sanitize(base, QStringLiteral("translation")) + (selectionOnly ? QStringLiteral(".selection") : QString()) + QLatin1Char('.') + sanitize(targetLanguage, QStringLiteral("translated")) + extension;
	}

	QString fileFilter(const QString& sourcePath)
	{
		const QString suffix = QFileInfo(sourcePath).suffix();
		if (sourcePath.isEmpty() || suffix.isEmpty())
			return QStringLiteral("Text files (*.txt);;All files (*)");
		return QStringLiteral("%1 files (*.%2);;All files (*)").arg(suffix.toUpper(), suffix);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Forms/TranslatePanel.cs

	QString currentFilePath() { return QString::fromStdString(host().currentPath()); }
	int currentLangType()
	{
		int lang = 0;
		host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
		return lang;
	}

	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("NppTranslatePanel"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(2, 2, 2, 2);
			auto* statusRow = new QHBoxLayout;
			m_status = new QLabel(QStringLiteral("Ready"));
			m_status->setObjectName(QStringLiteral("lblStatus"));
			m_status->setWordWrap(true);
			statusRow->addWidget(m_status, 1);
			m_progress = new QProgressBar;
			m_progress->setObjectName(QStringLiteral("progressTranslation"));
			m_progress->setRange(0, 0);
			m_progress->setMaximumWidth(80);
			m_progress->setMaximumHeight(12);
			m_progress->setVisible(false);
			statusRow->addWidget(m_progress);
			layout->addLayout(statusRow);
			m_view = reinterpret_cast<NppHandle>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, reinterpret_cast<LPARAM>(this)));
			auto* viewWidget = static_cast<QWidget*>(m_view);
			viewWidget->setObjectName(QStringLiteral("txtOutput"));
			layout->addWidget(viewWidget, 1);
			viewWidget->show();
			out(SCI_SETCODEPAGE, SC_CP_UTF8);
			out(SCI_SETREADONLY, 1);
			out(SCI_SETVSCROLLBAR, 1);
			out(SCI_SETHSCROLLBAR, 1);
			out(SCI_SETSCROLLWIDTHTRACKING, 1);
			for (int m = 0; m < 5; ++m)
				out(SCI_SETMARGINWIDTHN, static_cast<WPARAM>(m), 0);
			auto* actions = new QHBoxLayout;
			m_open = new QPushButton(QStringLiteral("Open in New Tab"));
			m_open->setObjectName(QStringLiteral("btnOpenInNewTab"));
			m_save = new QPushButton(QStringLiteral("Save As..."));
			m_save->setObjectName(QStringLiteral("btnSaveAs"));
			actions->addWidget(m_open);
			actions->addWidget(m_save);
			actions->addStretch();
			layout->addLayout(actions);
			updateActionButtons();
			m_poll.setInterval(100);
			QObject::connect(&m_poll, &QTimer::timeout, [this] { pollPanelScroll(); });
			m_poll.start();
		}

		LRESULT out(UINT msg, WPARAM w = 0, LPARAM l = 0) { return host().sciOn(m_view, msg, w, l); }
		QPushButton* openButton() const { return m_open; }
		QPushButton* saveButton() const { return m_save; }

		// ScintillaStyleSynchronizer.Apply and the panel colours
		void applyEditorFont()
		{
			const bool match = g_settings.match_source_syntax_highlighting;
			out(SCI_SETCODEPAGE, SC_CP_UTF8);
			out(SCI_SETREADONLY, 0);
			if (match)
			{
				char lexer[128] = {};
				sci(SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
				void* ilexer = lexer[0] ? reinterpret_cast<void*>(host().npp(NPPM_CREATELEXER_UTF8, 0, reinterpret_cast<LPARAM>(lexer))) : nullptr;
				out(SCI_SETILEXER, 0, reinterpret_cast<LPARAM>(ilexer));
				// the lexer's properties (fold, lexer options...)
				const auto n = sci(SCI_PROPERTYNAMES, 0, 0);
				QByteArray names(static_cast<int>(n) + 1, '\0');
				sci(SCI_PROPERTYNAMES, 0, reinterpret_cast<LPARAM>(names.data()));
				for (const QByteArray& name : names.left(static_cast<int>(n)).split('\n'))
				{
					if (name.isEmpty())
						continue;
					const auto len = sci(SCI_GETPROPERTY, reinterpret_cast<WPARAM>(name.constData()), 0);
					QByteArray value(static_cast<int>(len) + 1, '\0');
					sci(SCI_GETPROPERTY, reinterpret_cast<WPARAM>(name.constData()), reinterpret_cast<LPARAM>(value.data()));
					out(SCI_SETPROPERTY, reinterpret_cast<WPARAM>(name.constData()), reinterpret_cast<LPARAM>(value.left(static_cast<int>(len)).constData()));
				}
			}
			else
				out(SCI_SETILEXER, 0, 0);
			const int first = match ? 0 : STYLE_DEFAULT, last = match ? 255 : STYLE_DEFAULT;
			for (int style = first; style <= last; ++style)
			{
				const auto s = static_cast<WPARAM>(style);
				out(SCI_STYLESETFORE, s, sci(SCI_STYLEGETFORE, s));
				out(SCI_STYLESETBACK, s, sci(SCI_STYLEGETBACK, s));
				out(SCI_STYLESETBOLD, s, sci(SCI_STYLEGETBOLD, s));
				out(SCI_STYLESETITALIC, s, sci(SCI_STYLEGETITALIC, s));
				out(SCI_STYLESETUNDERLINE, s, sci(SCI_STYLEGETUNDERLINE, s));
				out(SCI_STYLESETSIZEFRACTIONAL, s, sci(SCI_STYLEGETSIZEFRACTIONAL, s));
				out(SCI_STYLESETWEIGHT, s, sci(SCI_STYLEGETWEIGHT, s));
				out(SCI_STYLESETCHARACTERSET, s, sci(SCI_STYLEGETCHARACTERSET, s));
				out(SCI_STYLESETEOLFILLED, s, sci(SCI_STYLEGETEOLFILLED, s));
				out(SCI_STYLESETCASE, s, sci(SCI_STYLEGETCASE, s));
				out(SCI_STYLESETVISIBLE, s, sci(SCI_STYLEGETVISIBLE, s));
				out(SCI_STYLESETHOTSPOT, s, sci(SCI_STYLEGETHOTSPOT, s));
				char font[256] = {};
				sci(SCI_STYLEGETFONT, s, reinterpret_cast<LPARAM>(font));
				if (font[0])
					out(SCI_STYLESETFONT, s, reinterpret_cast<LPARAM>(font));
			}
			if (!match)
				out(SCI_STYLECLEARALL);
			out(SCI_SETTABWIDTH, static_cast<WPARAM>(sci(SCI_GETTABWIDTH)));
			out(SCI_SETINDENT, static_cast<WPARAM>(sci(SCI_GETINDENT)));
			out(SCI_SETUSETABS, static_cast<WPARAM>(sci(SCI_GETUSETABS)));
			out(SCI_SETINDENTATIONGUIDES, static_cast<WPARAM>(sci(SCI_GETINDENTATIONGUIDES)));
			applyWrapMode(static_cast<int>(sci(SCI_GETWRAPMODE)));
			out(SCI_SETZOOM, static_cast<WPARAM>(sci(SCI_GETZOOM)));
			out(SCI_COLOURISE, 0, -1);
			out(SCI_SETREADONLY, 1);
			// FormStyle.ApplyStyle: the editor's default colours
			if (g_settings.use_npp_styling)
			{
				auto colour = [](LRESULT bgr) { return QColor(static_cast<int>(bgr & 0xff), static_cast<int>((bgr >> 8) & 0xff), static_cast<int>((bgr >> 16) & 0xff)); };
				QPalette p = QApplication::palette();
				p.setColor(QPalette::Window, colour(sci(SCI_STYLEGETBACK, STYLE_DEFAULT)));
				p.setColor(QPalette::WindowText, colour(sci(SCI_STYLEGETFORE, STYLE_DEFAULT)));
				setPalette(p);
				setAutoFillBackground(true);
			}
			else
			{
				setPalette(QApplication::palette());
				setAutoFillBackground(false);
			}
		}

		void applyWrapMode(int mode)
		{
			const bool wrapping = mode != SC_WRAP_NONE;
			out(SCI_SETWRAPMODE, static_cast<WPARAM>(mode));
			out(SCI_SETHSCROLLBAR, !wrapping);
			out(SCI_SETSCROLLWIDTHTRACKING, !wrapping);
			if (wrapping)
				out(SCI_SETXOFFSET, 0);
		}

		void setTranslatedText(const QString& text)
		{
			setInProgress(false);
			m_translated = text;
			Output context = m_pending ? *m_pending : currentContext();
			context.text = text;
			m_current = context;
			m_pending.reset();
			const auto firstLine = out(SCI_GETFIRSTVISIBLELINE);
			const QByteArray utf8 = text.toUtf8();
			out(SCI_SETREADONLY, 0);
			out(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(utf8.constData()));
			out(SCI_COLOURISE, 0, -1);
			out(SCI_SETREADONLY, 1);
			out(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(firstLine));
			m_status->setText(QStringLiteral("Updated ") + QTime::currentTime().toString(QStringLiteral("HH:mm:ss")));
			if (m_selectionOnly)
				scrollPanelToLine(0);
			else
				syncFromEditor();
			updateActionButtons();
		}

		void prepareOutput(const QString& path, int lang, const QString& target, bool selectionOnly) { m_pending = Output{QString(), path, target, lang, selectionOnly}; }

		std::optional<Output> output() const
		{
			if (!m_current || m_current->text.isEmpty())
				return std::nullopt;
			return m_current;
		}

		void showError(const QString& message)
		{
			setInProgress(false);
			m_status->setText(QStringLiteral("Error: ") + message);
		}

		void showTranslating(const RunInfo& info)
		{
			setInProgress(true);
			const QString count = QLocale().toString(static_cast<qlonglong>(info.characterCount));
			m_status->setText(info.selectionOnly ? QStringLiteral("Translating selection (%1 characters) with %2...").arg(count, info.provider)
												 : QStringLiteral("Translating %1 characters with %2...").arg(count, info.provider));
		}

		void showCompleted(const RunInfo& info)
		{
			setInProgress(false);
			m_status->setText(QStringLiteral("%1 | %2%3 chars | %4 API request%5 | %6 cached | %7s")
								  .arg(info.provider, info.selectionOnly ? QStringLiteral("Selection | ") : QString(), QLocale().toString(static_cast<qlonglong>(info.characterCount)))
								  .arg(info.apiRequests)
								  .arg(info.apiRequests == 1 ? QString() : QStringLiteral("s"))
								  .arg(info.cacheHits)
								  .arg(QString::number(static_cast<double>(info.durationMs) / 1000.0, 'f', 1)));
		}

		void setSelectionOnly(bool value) { m_selectionOnly = value; }
		void setStatus(const QString& text)
		{
			setInProgress(false);
			m_status->setText(text);
		}

		void syncZoomFromEditor() { out(SCI_SETZOOM, static_cast<WPARAM>(sci(SCI_GETZOOM))); }

		int editorRange()
		{
			const auto lines = std::max<LRESULT>(1, sci(SCI_GETLINECOUNT));
			const auto last = lines - 1;
			const auto totalDisplayLines = sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(last)) + std::max<LRESULT>(1, sci(SCI_WRAPCOUNT, static_cast<WPARAM>(last)));
			return static_cast<int>(totalDisplayLines - sci(SCI_LINESONSCREEN));
		}
		int panelRange() { return static_cast<int>(std::max<LRESULT>(1, out(SCI_GETLINECOUNT)) - std::max<LRESULT>(1, out(SCI_LINESONSCREEN))); }

		void syncFromEditor()
		{
			if (m_selectionOnly || !g_settings.synchronize_scrolling || m_synchronizing)
				return;
			const double position = std::clamp(static_cast<double>(sci(SCI_GETFIRSTVISIBLELINE)) / std::max(1, editorRange()), 0.0, 1.0);
			scrollPanelToLine(static_cast<int>(std::lround(position * std::max(0, panelRange()))));
		}

	protected:
		void showEvent(QShowEvent* e) override
		{
			QWidget::showEvent(e);
			applyEditorFont();
		}
		void hideEvent(QHideEvent* e) override;

	private:
		void setInProgress(bool on) { m_progress->setVisible(on); }

		Output currentContext() const { return Output{QString(), currentFilePath(), g_settings.target_language, currentLangType(), m_selectionOnly}; }

		void updateActionButtons()
		{
			const bool enabled = m_current && !m_current->text.isEmpty();
			m_open->setEnabled(enabled);
			m_save->setEnabled(enabled);
		}

		void pollPanelScroll()
		{
			if (!isVisible())
				return;
			const int wrap = static_cast<int>(sci(SCI_GETWRAPMODE));
			if (out(SCI_GETWRAPMODE) != wrap)
				applyWrapMode(wrap);
			if (m_selectionOnly || !g_settings.synchronize_scrolling || m_synchronizing)
				return;
			const int firstLine = static_cast<int>(out(SCI_GETFIRSTVISIBLELINE));
			if (firstLine == m_lastPanelFirstLine)
				return;
			m_lastPanelFirstLine = firstLine;
			// the editor follows the panel
			const double position = std::clamp(static_cast<double>(firstLine) / std::max(1, panelRange()), 0.0, 1.0);
			m_synchronizing = true;
			sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(std::lround(position * std::max(0, editorRange()))));
			m_synchronizing = false;
		}

		void scrollPanelToLine(int line)
		{
			if (out(SCI_GETFIRSTVISIBLELINE) == line)
			{
				m_lastPanelFirstLine = line;
				return;
			}
			m_synchronizing = true;
			out(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(line));
			m_lastPanelFirstLine = static_cast<int>(out(SCI_GETFIRSTVISIBLELINE));
			m_synchronizing = false;
		}

		QLabel* m_status;
		QProgressBar* m_progress;
		NppHandle m_view;
		QPushButton* m_open;
		QPushButton* m_save;
		QTimer m_poll;
		QString m_translated;
		std::optional<Output> m_pending;
		std::optional<Output> m_current;
		bool m_selectionOnly = false;
		bool m_synchronizing = false;
		int m_lastPanelFirstLine = 0;
	};

	QPointer<Panel> g_panel;
	bool g_privacyConfirmationVisible = false;
	bool g_creatingTranslationDocument = false;

	void Panel::hideEvent(QHideEvent* e)
	{
		QWidget::hideEvent(e);
		// closing the dock (not only an unselected tab) stops translating into an invisible panel
		QTimer::singleShot(0, this, [this] {
			QWidget* w = parentWidget();
			while (w && !qobject_cast<QDockWidget*>(w))
				w = w->parentWidget();
			if (!isVisible() && (!w || w->isHidden()))
				g_watcher.enabled = false;
		});
	}

	bool panelVisible() { return g_panel && g_panel->isVisible(); }

	// ---------------------------------------------------------------------------------------------------------------
	// Main.cs

	QString normalizeProvider(const QString& provider) { return provider.trimmed().isEmpty() ? QStringLiteral("MyMemory") : provider.trimmed(); }

	bool ensurePrivacyConsent()
	{
		const QString provider = normalizeProvider(g_settings.translator_provider);
		if (!g_settings.privacy_notice_accepted_provider.trimmed().isEmpty() && provider.compare(g_settings.privacy_notice_accepted_provider.trimmed(), Qt::CaseInsensitive) == 0)
			return true;
		if (g_privacyConfirmationVisible)
			return false;
		g_privacyConfirmationVisible = true;
		const std::string message = "NppTranslatePanel will send the text requested for translation to " + provider.toStdString() +
			" over the internet. The service processes the submitted text according to its own privacy policy.\n\n"
			"Do not continue with confidential or sensitive content unless sending it to this third-party service is acceptable and permitted.\n\n"
			"Continue and remember this choice for " +
			provider.toStdString() + "?";
		const bool yes = nplx::askYesNo("Privacy confirmation", message);
		g_privacyConfirmationVisible = false;
		if (yes)
		{
			g_settings.privacy_notice_accepted_provider = provider;
			saveSettings();
			return true;
		}
		g_settings.auto_translate_on_edit = false;
		g_settings.translate_on_tab_change = false;
		saveSettings();
		if (g_panel)
			g_panel->setStatus(QStringLiteral("Translation cancelled. No document text was sent."));
		return false;
	}

	void setSelectionOnly(bool value)
	{
		if (g_panel)
			g_panel->setSelectionOnly(value);
	}

	void showPanel()
	{
		if (!g_panel)
		{
			g_panel = new Panel;
			g_watcher.ready = [](const QString& text) {
				if (g_panel)
					g_panel->setTranslatedText(text);
			};
			g_watcher.failed = [](const QString& message) {
				if (g_panel)
					g_panel->showError(message);
			};
			g_watcher.started = [](const RunInfo& info) {
				if (!g_panel)
					return;
				g_panel->prepareOutput(currentFilePath(), currentLangType(), g_settings.target_language, info.selectionOnly);
				g_panel->showTranslating(info);
			};
			g_watcher.completed = [](const RunInfo& info) {
				if (g_panel)
					g_panel->showCompleted(info);
			};
			static DockedWidgetData dock;
			dock.hClient = g_panel;
			dock.pszName = "Translate";
			dock.dlgID = ShowPanelCmd;
			dock.uMask = DWS_DF_CONT_RIGHT;
			dock.pszModuleName = "NppTranslatePanel.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
			void openInNewTab();
			void saveAs();
			QObject::connect(g_panel->openButton(), &QPushButton::clicked, [] { openInNewTab(); });
			QObject::connect(g_panel->saveButton(), &QPushButton::clicked, [] { saveAs(); });
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_panel)));
		host().setMenuCheck(g_funcs[ShowPanelCmd], true);
		g_panel->applyEditorFont();
		g_watcher.enabled = true;
	}

	void translateCurrentDocument()
	{
		setSelectionOnly(false);
		g_watcher.translateDocumentNow();
	}

	void togglePanel()
	{
		if (panelVisible())
		{
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_panel)));
			host().setMenuCheck(g_funcs[ShowPanelCmd], false);
			g_watcher.enabled = false;
			return;
		}
		showPanel();
		if (g_settings.auto_translate_on_edit || g_settings.translate_on_tab_change)
		{
			if (ensurePrivacyConsent())
				translateCurrentDocument();
		}
		else
			g_panel->setStatus(QStringLiteral("Ready. Use Translate to translate this document."));
	}

	void translateEntireDocument()
	{
		if (!panelVisible())
			showPanel();
		if (ensurePrivacyConsent())
			translateCurrentDocument();
	}

	void translateSelection()
	{
		if (sci(SCI_GETSELECTIONEMPTY))
		{
			nplx::messageBox("No text selected", "Select the text to translate, or use Translate Entire Document.");
			return;
		}
		const QString selected = QString::fromStdString(host().selectedText());
		if (selected.isEmpty())
			return;
		if (!panelVisible())
			showPanel();
		if (!ensurePrivacyConsent())
			return;
		setSelectionOnly(true);
		g_watcher.translateTextNow(selected, true);
	}

	void translate()
	{
		if (!sci(SCI_GETSELECTIONEMPTY))
			translateSelection();
		else
			translateEntireDocument();
	}

	std::optional<Output> translationOutput()
	{
		if (g_panel)
			if (auto o = g_panel->output())
				return o;
		nplx::messageBox("No Translation Available", "Translate a document or selection before using this command.");
		return std::nullopt;
	}

	void openInNewTab()
	{
		const auto output = translationOutput();
		if (!output)
			return;
		g_creatingTranslationDocument = true;
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		sci(SCI_SETCODEPAGE, SC_CP_UTF8);
		const QByteArray utf8 = output->text.toUtf8();
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(utf8.constData()));
		host().npp(NPPM_SETCURRENTLANGTYPE, 0, output->sourceLanguage);
		sci(SCI_SETCURRENTPOS, 0);
		sci(SCI_SETANCHOR, 0);
		g_creatingTranslationDocument = false;
		g_panel->applyEditorFont();
		g_panel->setStatus(QStringLiteral("Translation opened in a new tab. Use Ctrl+S to save it."));
	}

	void saveAs()
	{
		const auto output = translationOutput();
		if (!output)
			return;
		const QString dir = output->sourceFilePath.isEmpty() ? QString() : QFileInfo(output->sourceFilePath).absolutePath();
		const QString suggested = suggestedFileName(output->sourceFilePath, output->targetLanguage, output->selectionOnly);
		const QString start = !dir.isEmpty() && QDir(dir).exists() ? dir + QLatin1Char('/') + suggested : suggested;
		QString path = qEnvironmentVariableIsSet("NPLX_TRANSLATEPANEL_SAVE") ? qEnvironmentVariable("NPLX_TRANSLATEPANEL_SAVE")
																			 : QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Save Translation As"), start, fileFilter(output->sourceFilePath));
		if (path.isEmpty())
			return;
		if (QFileInfo(path).suffix().isEmpty())
		{
			const QString ext = QFileInfo(output->sourceFilePath).suffix();
			path += QLatin1Char('.') + (ext.isEmpty() ? QStringLiteral("txt") : ext);
		}
		if (!output->sourceFilePath.isEmpty() && QFileInfo(path).absoluteFilePath() == QFileInfo(output->sourceFilePath).absoluteFilePath())
		{
			if (!nplx::askYesNo("Overwrite Source Document", "This is the original source document. Saving will overwrite it with the translation.\n\nContinue?"))
				return;
		}
		QSaveFile f(path);
		if (!f.open(QIODevice::WriteOnly) || f.write(output->text.toUtf8()) < 0 || !f.commit())
		{
			nplx::messageBox("Save Translation", "The translation could not be saved.\n\n" + f.errorString().toStdString(), true);
			return;
		}
		g_panel->setStatus(QStringLiteral("Translation saved to ") + path);
	}

	void restyleEverything()
	{
		if (g_panel)
			g_panel->applyEditorFont();
	}

	// Utils/Settings.OnSettingsChanged
	void settingsChanged()
	{
		saveSettings();
		restyleEverything();
		applySettingsToWatcher();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Forms/SettingsForm.cs

	void openSettings()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("NppTranslatePanelSettings"));
		dlg.setWindowTitle(QStringLiteral("NppTranslatePanel Settings"));
		dlg.setMinimumSize(500, 410);
		auto* layout = new QVBoxLayout(&dlg);
		auto* tabs = new QTabWidget;
		layout->addWidget(tabs, 1);
		auto hint = [](const QString& text) {
			auto* l = new QLabel(text);
			l->setWordWrap(true);
			l->setEnabled(false);
			return l;
		};
		auto named = [](QWidget* w, const char* name) {
			w->setObjectName(QString::fromLatin1(name));
			return w;
		};

		// Translator
		auto* translator = new QWidget;
		auto* tl = new QVBoxLayout(translator);
		auto* providerBox = new QGroupBox(QStringLiteral("Translation service"));
		auto* pl = new QVBoxLayout(providerBox);
		auto* myMemory = static_cast<QRadioButton*>(named(new QRadioButton(QStringLiteral("MyMemory \u2014 free, no API key required")), "myMemory"));
		auto* deepL = static_cast<QRadioButton*>(named(new QRadioButton(QStringLiteral("DeepL \u2014 API key required")), "deepL"));
		const bool isDeepL = g_settings.translator_provider.compare(QLatin1String("DeepL"), Qt::CaseInsensitive) == 0;
		myMemory->setChecked(!isDeepL);
		deepL->setChecked(isDeepL);
		pl->addWidget(myMemory);
		pl->addWidget(deepL);
		tl->addWidget(providerBox);
		auto* privacyBox = new QGroupBox(QStringLiteral("Privacy notice"));
		auto* prl = new QVBoxLayout(privacyBox);
		auto* privacy = new QLabel(QStringLiteral("Text requested for translation is sent over the internet to the selected third-party service. "
												  "Do not translate confidential or sensitive content unless this is acceptable and permitted."));
		privacy->setWordWrap(true);
		prl->addWidget(privacy);
		tl->addWidget(privacyBox);
		auto* form = new QFormLayout;
		auto* sourceLanguage = static_cast<QLineEdit*>(named(new QLineEdit(g_settings.source_language), "sourceLanguage"));
		auto* sourceBox = new QVBoxLayout;
		sourceBox->addWidget(sourceLanguage);
		sourceBox->addWidget(hint(QStringLiteral("Language code such as en, cs, or de.")));
		form->addRow(QStringLiteral("Source language"), sourceBox);
		auto* targetLanguage = static_cast<QComboBox*>(named(new QComboBox, "targetLanguage"));
		targetLanguage->setEditable(true);
		const QString systemCode = QLocale::system().name().section(QLatin1Char('_'), 0, 0);
		targetLanguage->addItem(QStringLiteral("System language \u2014 %1 (%2)").arg(QLocale::languageToString(QLocale::system().language()), systemCode), systemCode);
		for (const auto& [label, code] : std::vector<std::pair<const char*, const char*>>{{"Czech (cs)", "cs"}, {"English (en)", "en"}, {"German (de)", "de"}, {"Slovak (sk)", "sk"}, {"Polish (pl)", "pl"}, {"French (fr)", "fr"}, {"Spanish (es)", "es"}, {"Italian (it)", "it"}, {"Dutch (nl)", "nl"}, {"Portuguese (pt)", "pt"}, {"Ukrainian (uk)", "uk"}})
			targetLanguage->addItem(QString::fromUtf8(label), QString::fromLatin1(code));
		auto selectTarget = [targetLanguage](const QString& code) {
			for (int i = 0; i < targetLanguage->count(); ++i)
				if (targetLanguage->itemData(i).toString().compare(code, Qt::CaseInsensitive) == 0)
				{
					targetLanguage->setCurrentIndex(i);
					return;
				}
			targetLanguage->setCurrentIndex(-1);
			targetLanguage->setEditText(code);
		};
		selectTarget(g_settings.target_language);
		auto* targetBox = new QVBoxLayout;
		targetBox->addWidget(targetLanguage);
		targetBox->addWidget(hint(QStringLiteral("Choose the system language or enter another supported language code.")));
		form->addRow(QStringLiteral("Target language"), targetBox);
		auto* contactEmail = static_cast<QLineEdit*>(named(new QLineEdit(g_settings.mymemory_contact_email), "contactEmail"));
		auto* emailBox = new QVBoxLayout;
		emailBox->addWidget(contactEmail);
		emailBox->addWidget(hint(QStringLiteral("Used by MyMemory to increase the documented free daily quota.")));
		form->addRow(QStringLiteral("Contact email (optional)"), emailBox);
		auto* apiKey = static_cast<QLineEdit*>(named(new QLineEdit(g_deepLKey), "deepLApiKey"));
		apiKey->setEchoMode(QLineEdit::Password);
		auto* keyBox = new QVBoxLayout;
		keyBox->addWidget(apiKey);
		keyBox->addWidget(hint(keyring().ok() ? QStringLiteral("Stored in the desktop keyring for your user account.")
											   : QStringLiteral("No keyring (libsecret) was found: the key is kept until NotePadLX is closed.")));
		form->addRow(QStringLiteral("DeepL API key"), keyBox);
		auto* useFree = static_cast<QCheckBox*>(named(new QCheckBox(QStringLiteral("Use DeepL API Free endpoint")), "deepLUseFreeApi"));
		useFree->setChecked(g_settings.deepl_use_free_api);
		form->addRow(QString(), useFree);
		tl->addLayout(form);
		tl->addStretch();
		tabs->addTab(translator, QStringLiteral("Translator"));
		auto updateProvider = [=] {
			const bool useDeepL = deepL->isChecked();
			contactEmail->setEnabled(!useDeepL);
			apiKey->setEnabled(useDeepL);
			useFree->setEnabled(useDeepL);
		};
		QObject::connect(myMemory, &QRadioButton::toggled, &dlg, updateProvider);
		updateProvider();

		// Application Behavior
		auto* behavior = new QWidget;
		auto* bl = new QVBoxLayout(behavior);
		auto check = [&](const char* name, const QString& text, bool value) {
			auto* c = static_cast<QCheckBox*>(named(new QCheckBox(text), name));
			c->setChecked(value);
			bl->addWidget(c);
			return c;
		};
		auto* autoTranslate = check("autoTranslate", QStringLiteral("Translate automatically after typing stops"), g_settings.auto_translate_on_edit);
		auto* delayRow = new QHBoxLayout;
		delayRow->addWidget(new QLabel(QStringLiteral("Delay")));
		auto* debounce = static_cast<QSpinBox*>(named(new QSpinBox, "debounce"));
		debounce->setRange(200, 10000);
		debounce->setSingleStep(100);
		debounce->setValue(std::clamp(g_settings.debounce_ms, 200, 10000));
		delayRow->addWidget(debounce);
		delayRow->addWidget(new QLabel(QStringLiteral("milliseconds")));
		delayRow->addStretch();
		bl->addLayout(delayRow);
		auto* onTab = check("translateOnTabChange", QStringLiteral("Translate immediately when switching document tabs"), g_settings.translate_on_tab_change);
		auto* syncScroll = check("synchronizeScrolling", QStringLiteral("Synchronize scrolling between editor and translation"), g_settings.synchronize_scrolling);
		auto* matchSyntax = check("matchSourceSyntaxHighlighting", QStringLiteral("Match source syntax highlighting"), g_settings.match_source_syntax_highlighting);
		bl->addWidget(hint(QStringLiteral("Translation is paused while the Translate panel is hidden to avoid unnecessary API usage.")));
		auto* useNppStyling = check("useNppStyling", QStringLiteral("Use Notepad++ editor colors for plugin windows"), g_settings.use_npp_styling);
		auto* cacheBox = new QGroupBox(QStringLiteral("Translation cache"));
		auto* cl = new QVBoxLayout(cacheBox);
		auto* cacheText = new QLabel(QStringLiteral("Clear translations cached during this Notepad++ session. The next translation will request them from the selected service again."));
		cacheText->setWordWrap(true);
		cl->addWidget(cacheText);
		auto* clearCache = static_cast<QPushButton*>(named(new QPushButton(QStringLiteral("Clear Translation Cache")), "clearCache"));
		clearCache->setAutoDefault(false);
		cl->addWidget(clearCache, 0, Qt::AlignLeft);
		bl->addWidget(cacheBox);
		bl->addStretch();
		tabs->addTab(behavior, QStringLiteral("Application Behavior"));
		QObject::connect(clearCache, &QPushButton::clicked, &dlg, [] {
			g_watcher.resetCache();
			nplx::messageBox(kPluginName, "Translation cache cleared.");
		});

		auto* buttons = new QHBoxLayout;
		auto* reset = static_cast<QPushButton*>(named(new QPushButton(QStringLiteral("Reset to Defaults")), "reset"));
		auto* save = static_cast<QPushButton*>(named(new QPushButton(QStringLiteral("Save")), "save"));
		auto* cancel = static_cast<QPushButton*>(named(new QPushButton(QStringLiteral("Cancel")), "cancel"));
		reset->setAutoDefault(false);
		cancel->setAutoDefault(false);
		save->setDefault(true);
		buttons->addWidget(reset);
		buttons->addStretch();
		buttons->addWidget(save);
		buttons->addWidget(cancel);
		layout->addLayout(buttons);
		bool resetPrivacyConsent = false;
		QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
		QObject::connect(reset, &QPushButton::clicked, &dlg, [&] {
			myMemory->setChecked(true);
			sourceLanguage->setText(QStringLiteral("en"));
			selectTarget(systemCode);
			contactEmail->clear();
			apiKey->clear();
			useFree->setChecked(true);
			debounce->setValue(1000);
			autoTranslate->setChecked(false);
			onTab->setChecked(false);
			syncScroll->setChecked(true);
			matchSyntax->setChecked(true);
			useNppStyling->setChecked(true);
			resetPrivacyConsent = true;
		});
		QObject::connect(save, &QPushButton::clicked, &dlg, [&] {
			const QString source = sourceLanguage->text().trimmed();
			const int index = targetLanguage->currentIndex();
			const QString target = index >= 0 && targetLanguage->itemText(index) == targetLanguage->currentText() ? targetLanguage->itemData(index).toString() : targetLanguage->currentText().trimmed();
			if (source.isEmpty() || target.isEmpty())
			{
				nplx::messageBox("Invalid language", "Source and target language codes are required.", true);
				return;
			}
			if (deepL->isChecked() && apiKey->text().trimmed().isEmpty())
			{
				nplx::messageBox("Missing API key", "A DeepL API key is required when DeepL is selected.", true);
				return;
			}
			g_settings.translator_provider = deepL->isChecked() ? QStringLiteral("DeepL") : QStringLiteral("MyMemory");
			g_settings.source_language = source;
			g_settings.target_language = target;
			g_settings.mymemory_contact_email = contactEmail->text().trimmed();
			g_deepLKey = apiKey->text().trimmed();
			g_settings.deepl_api_key = protect(g_deepLKey);
			g_settings.deepl_use_free_api = useFree->isChecked();
			g_settings.debounce_ms = debounce->value();
			g_settings.auto_translate_on_edit = autoTranslate->isChecked();
			g_settings.translate_on_tab_change = onTab->isChecked();
			g_settings.synchronize_scrolling = syncScroll->isChecked();
			g_settings.match_source_syntax_highlighting = matchSyntax->isChecked();
			g_settings.use_npp_styling = useNppStyling->isChecked();
			if (resetPrivacyConsent)
				g_settings.privacy_notice_accepted_provider.clear();
			settingsChanged();
			dlg.accept();
		});
		dlg.exec();
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Live translation of the active document in a synchronized dockable panel.\nTranslation providers: DeepL and MyMemory\nLicense: Apache License 2.0");
	}

	// Utils/ToolbarIconSet.cs: an "A" and a right arrow, drawn at run time
	QString toolbarIcon(bool dark)
	{
		const QString path = configDir() + (dark ? QStringLiteral("/toolbar-dark.png") : QStringLiteral("/toolbar.png"));
		QImage image(32, 32, QImage::Format_ARGB32_Premultiplied);
		image.fill(Qt::transparent);
		QPainter p(&image);
		p.setRenderHint(QPainter::Antialiasing);
		p.scale(2.0, 2.0);
		QPen letter(dark ? QColor(Qt::white) : QColor(0, 102, 204), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		QPen arrow(dark ? QColor(Qt::white) : QColor(0, 140, 80), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(letter);
		p.drawLine(QPointF(1.5, 13.5), QPointF(5.0, 2.5));
		p.drawLine(QPointF(5.0, 2.5), QPointF(8.0, 13.5));
		p.drawLine(QPointF(2.8, 9.2), QPointF(6.8, 9.2));
		p.setPen(arrow);
		p.drawLine(QPointF(8.5, 8.0), QPointF(14.5, 8.0));
		p.drawLine(QPointF(11.5, 5.0), QPointF(14.5, 8.0));
		p.drawLine(QPointF(14.5, 8.0), QPointF(11.5, 11.0));
		p.end();
		QDir().mkpath(configDir());
		image.save(path, "PNG");
		return path;
	}

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD f) {
				nplx::setItemName(g_funcs[i], name);
				g_funcs[i]._pFunc = f;
			};
#define NPLX_CMD(F) [] { ensureSettings(); F(); }
			set(ShowPanelCmd, "&Show Translate Panel", NPLX_CMD(togglePanel));
			set(TranslateEntireDocumentCmd, "Translate &Entire Document", NPLX_CMD(translateEntireDocument));
			set(TranslateSelectionCmd, "Translate &Selection", NPLX_CMD(translateSelection));
			set(TranslateCmd, "&Translate", NPLX_CMD(translate));
			set(OpenInNewTabCmd, "Open Translation in New &Tab", NPLX_CMD(openInNewTab));
			set(SaveAsCmd, "&Save Translation As...", NPLX_CMD(saveAs));
			set(SettingsCmd, "&Settings", NPLX_CMD(openSettings));
			set(AboutCmd, "&About", about);
#undef NPLX_CMD
		}
	} g_init;

	// Main.HideRedundantSelectionMenuItem: the command stays for the Shortcut Mapper
	void hideSelectionMenuItem()
	{
		auto* menu = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU, 0));
		if (!menu)
			return;
		for (QAction* a : menu->findChildren<QAction*>())
			if (!a->menu() && a->data().toInt() == g_funcs[TranslateSelectionCmd]._cmdID)
				a->setVisible(false);
		for (QMenu* sub : menu->findChildren<QMenu*>())
			for (QAction* a : sub->actions())
				if (!a->menu() && a->data().toInt() == g_funcs[TranslateSelectionCmd]._cmdID)
					a->setVisible(false);
	}

	bool fromEditor(const SCNotification* n) { return n->nmhdr.hwndFrom == host().data()._scintillaMainHandle || n->nmhdr.hwndFrom == host().data()._scintillaSecondHandle; }

	void notify(SCNotification* n)
	{
		ensureSettings();
		if (n->nmhdr.hwndFrom == host().data()._nppHandle)
		{
			switch (n->nmhdr.code)
			{
				case NPPN_READY:
					host().npp(NPPM_ADDSCNMODIFIEDFLAGS, 0, SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT);
					hideSelectionMenuItem();
					break;
				case NPPN_TBMODIFICATION:
				{
					static std::string light, dark;
					light = toolbarIcon(false).toStdString();
					dark = toolbarIcon(true).toStdString();
					toolbarIconsWithDarkMode icons{nullptr, light.c_str(), dark.c_str()};
					host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[TranslateCmd]._cmdID), reinterpret_cast<LPARAM>(&icons));
					break;
				}
				case NPPN_BUFFERACTIVATED:
					if (g_panel)
						g_panel->applyEditorFont();
					if (!g_creatingTranslationDocument && g_settings.translate_on_tab_change && g_watcher.enabled && ensurePrivacyConsent())
						translateCurrentDocument();
					break;
				case NPPN_WORDSTYLESUPDATED:
					restyleEverything();
					break;
				default:
					break;
			}
			return;
		}
		if (!fromEditor(n))
			return;
		switch (n->nmhdr.code)
		{
			case SCN_MODIFIED:
				// only real text edits restart the debounce (and may use API quota)
				if (!g_creatingTranslationDocument && g_settings.auto_translate_on_edit && g_watcher.enabled && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && ensurePrivacyConsent())
				{
					setSelectionOnly(false);
					g_watcher.notifyTextChanged();
				}
				break;
			case SCN_ZOOM:
				if (panelVisible())
					g_panel->syncZoomFromEditor();
				break;
			case SCN_UPDATEUI:
				if (g_settings.synchronize_scrolling && (n->updated & SC_UPDATE_V_SCROLL) && panelVisible())
					g_panel->syncFromEditor();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }

}

// test hook: the panel's text and whether a translation is running
NPLX_PLUGIN_EXPORT const char* nplxTranslatePanelText()
{
	static std::string text;
	text.clear();
	if (g_panel)
	{
		NppHandle view = static_cast<NppHandle>(g_panel->findChild<QWidget*>(QStringLiteral("txtOutput")));
		const auto len = host().sciOn(view, SCI_GETLENGTH);
		text.resize(static_cast<size_t>(len) + 1);
		host().sciOn(view, SCI_GETTEXT, static_cast<WPARAM>(len + 1), reinterpret_cast<LPARAM>(text.data()));
		text.resize(static_cast<size_t>(len));
	}
	return text.c_str();
}

NPLX_PLUGIN_EXPORT int nplxTranslatePanelRunning() { return g_watcher.running() ? 1 : 0; }

NPLX_PLUGIN_ENTRY_POINTS("NppTranslatePanel", g_funcs, CmdCount, notify, message)
