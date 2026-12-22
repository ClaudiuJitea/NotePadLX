// NppTranslator (https://github.com/AndyDL24/PluginTranslateNPP), Copyright (C) 2026 AndyD. GNU General Public License
// version 3 or later (LICENSE).
//
// NPLX: NppTranslator 1.0.0 for NotePadLX (Linux): upstream's CSV helpers (upstream/CsvUtil.h, upstream/Utf8Util.h,
// patched for Linux) and its PluginDefinition.cpp, SelectionService.cpp, TranslateEngine.cpp, the Google Free and DeepL
// translators, Settings.cpp and Dialogs.cpp on the plugin kit and Qt Network, with the same menu, shortcuts (Ctrl+Shift+T,
// Ctrl+Alt+T), settings (<config>/NppTranslator.ini [Translate] provider, source_lang, target_lang, deepl_api_key,
// deepl_endpoint, csv_column), requests, response parsing and messages. Requests wait for the answer as upstream does,
// with the editor kept painting (60 s at most). The UI is in English (upstream: Italian in an Italian Notepad++).

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "upstream/CsvUtil.h"

namespace
{
	const char* const TITLE = "NppTranslator";

	// ---- Settings.cpp
	struct PluginSettings
	{
		bool deepl = false;
		std::wstring sourceLang = L"auto";
		std::wstring targetLang = L"it";
		std::wstring deeplApiKey;
		bool deeplPro = false;
		std::wstring csvColumn;
	} g_settings;

	// for the tests: other hosts in place of translate.googleapis.com and the DeepL API
	QString g_googleBase = QStringLiteral("https://translate.googleapis.com");
	QString g_deeplBase;

	nplx::Settings& ini()
	{
		static nplx::Settings s("NppTranslator.ini");
		return s;
	}
	std::wstring w(const std::string& s) { return Utf8ToWide(s); }
	std::string u(const std::wstring& s) { return WideToUtf8(s); }

	void loadSettings()
	{
		nplx::Settings& f = ini();
		f.load();
		g_settings.deepl = f.get("Translate", "provider", "google_free") == "deepl";
		g_settings.sourceLang = w(f.get("Translate", "source_lang", "auto"));
		g_settings.targetLang = w(f.get("Translate", "target_lang", "it"));
		g_settings.deeplApiKey = w(f.get("Translate", "deepl_api_key"));
		g_settings.deeplPro = f.get("Translate", "deepl_endpoint", "free") == "pro";
		g_settings.csvColumn = w(f.get("Translate", "csv_column"));
	}

	void saveSettings()
	{
		nplx::Settings& f = ini();
		f.set("Translate", "provider", g_settings.deepl ? "deepl" : "google_free");
		f.set("Translate", "source_lang", u(g_settings.sourceLang));
		f.set("Translate", "target_lang", u(g_settings.targetLang));
		f.set("Translate", "deepl_api_key", u(g_settings.deeplApiKey));
		f.set("Translate", "deepl_endpoint", g_settings.deeplPro ? "pro" : "free");
		f.set("Translate", "csv_column", u(g_settings.csvColumn));
		f.save();
	}

	void swapLanguages_()
	{
		PluginSettings& s = g_settings;
		if (wcscasecmp(s.sourceLang.c_str(), L"auto") == 0)
		{
			s.sourceLang = s.targetLang;
			s.targetLang = L"en";
			if (wcscasecmp(s.sourceLang.c_str(), L"en") == 0)
				s.targetLang = L"it";
			return;
		}
		std::swap(s.sourceLang, s.targetLang);
	}

	QWidget* nppWidget() { return static_cast<QWidget*>(nplx::host().data()._nppHandle); }
	void showError(const QString& m) { nplx::messageBox(TITLE, m.toStdString(), true); }
	void showInfo(const QString& m) { nplx::messageBox(TITLE, m.toStdString()); }

	// ---- HttpClient.cpp
	struct HttpResponse
	{
		int statusCode = 0;
		std::string body;
		QString error;
	};

	HttpResponse httpRequest(const QUrl& url, const QByteArray* postBody, const QByteArray& contentType, const QByteArray& auth)
	{
		static QNetworkAccessManager* nam = nullptr;
		if (!nam)
			nam = new QNetworkAccessManager(qApp);
		QNetworkRequest req(url);
		req.setHeader(QNetworkRequest::UserAgentHeader, QByteArrayLiteral("NppTranslator/1.0"));
		req.setTransferTimeout(60000);
		if (!contentType.isEmpty())
			req.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
		if (!auth.isEmpty())
			req.setRawHeader("Authorization", auth);
		QGuiApplication::setOverrideCursor(Qt::WaitCursor);
		QNetworkReply* reply = postBody ? nam->post(req, *postBody) : nam->get(req);
		QEventLoop loop;
		QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		loop.exec(QEventLoop::ExcludeUserInputEvents);
		QGuiApplication::restoreOverrideCursor();
		HttpResponse r;
		r.statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		r.body = reply->readAll().toStdString();
		if (r.statusCode == 0 && reply->error() != QNetworkReply::NoError)
			r.error = QStringLiteral("Network error while contacting %1").arg(url.host());
		reply->deleteLater();
		return r;
	}

	// JSON string escapes, as upstream's parsers read them (\uXXXX as one UTF-16 unit)
	size_t readJsonString(const std::string& body, size_t p, std::string& piece)
	{
		while (p < body.size())
		{
			const char c = body[p++];
			if (c == '\\' && p < body.size())
			{
				const char n = body[p++];
				switch (n)
				{
					case 'n': piece.push_back('\n'); break;
					case 'r': piece.push_back('\r'); break;
					case 't': piece.push_back('\t'); break;
					case '"': piece.push_back('"'); break;
					case '\\': piece.push_back('\\'); break;
					case '/': piece.push_back('/'); break;
					case 'u':
						if (p + 3 < body.size())
						{
							char16_t code = 0;
							for (int k = 0; k < 4; ++k)
							{
								const char h = body[p++];
								code = static_cast<char16_t>(code << 4);
								if (h >= '0' && h <= '9') code |= static_cast<char16_t>(h - '0');
								else if (h >= 'a' && h <= 'f') code |= static_cast<char16_t>(h - 'a' + 10);
								else if (h >= 'A' && h <= 'F') code |= static_cast<char16_t>(h - 'A' + 10);
							}
							// a surrogate pair written as two escapes
							if (code >= 0xD800 && code <= 0xDBFF && p + 5 < body.size() && body[p] == '\\' && body[p + 1] == 'u')
							{
								const QString low = QString::fromStdString(body.substr(p + 2, 4));
								bool ok = false;
								const char16_t lo = static_cast<char16_t>(low.toUInt(&ok, 16));
								if (ok && lo >= 0xDC00 && lo <= 0xDFFF)
								{
									const char16_t pair[2] = { code, lo };
									piece += QString(reinterpret_cast<const QChar*>(pair), 2).toStdString();
									p += 6;
									break;
								}
							}
							piece += QString(QChar(code)).toStdString();
						}
						break;
					default: piece.push_back(n); break;
				}
			}
			else if (c == '"')
				break;
			else
				piece.push_back(c);
		}
		return p;
	}

	// ---- GoogleFreeTranslator.cpp: [[["translated","original",...],...], ...]
	std::string parseGoogleGtxResponse(const std::string& body)
	{
		std::string out;
		const size_t start = body.find("[[[");
		if (start == std::string::npos)
			return {};
		size_t pos = start;
		const size_t segmentsEnd = body.find("]],", start);
		while (pos < body.size())
		{
			const size_t seg = body.find("[\"", pos);
			if (seg == std::string::npos)
				break;
			if (segmentsEnd != std::string::npos && seg > segmentsEnd)
				break;
			std::string piece;
			const size_t p = readJsonString(body, seg + 2, piece);
			out += piece;
			const size_t close = body.find(']', p);
			if (close == std::string::npos)
				break;
			pos = close + 1;
			if (pos + 1 < body.size() && body[pos] == ']')
				break;
		}
		return out;
	}

	struct TranslateResult
	{
		bool ok = false;
		std::vector<std::string> translations;
		QString error;
	};

	TranslateResult googleTranslate(const std::vector<std::string>& texts, const std::string& sl, const std::string& tl)
	{
		TranslateResult all;
		for (const std::string& text : texts)
		{
			if (text.empty())
			{
				all.translations.emplace_back();
				continue;
			}
			const QUrl url(g_googleBase + QStringLiteral("/translate_a/single?client=gtx&sl=") + QString::fromStdString(UrlEncode(sl))
				+ QStringLiteral("&tl=") + QString::fromStdString(UrlEncode(tl)) + QStringLiteral("&dt=t&q=") + QString::fromStdString(UrlEncode(text)));
			const HttpResponse resp = httpRequest(url, nullptr, {}, {});
			if (!resp.error.isEmpty())
				all.error = resp.error;
			else if (resp.statusCode == 429 || resp.statusCode == 503)
				all.error = QStringLiteral("Google Free rate-limited the request (HTTP %1). Try again later or use DeepL in Settings.").arg(resp.statusCode);
			else if (resp.statusCode != 200)
				all.error = QStringLiteral("Google Free returned HTTP %1. The free endpoint may be blocked: try DeepL.").arg(resp.statusCode);
			else if (resp.body.find("sorry") != std::string::npos)
				all.error = QStringLiteral("Google requested a captcha / blocked this IP. Use DeepL in Settings.");
			else
			{
				const std::string translated = parseGoogleGtxResponse(resp.body);
				if (translated.empty())
					all.error = QStringLiteral("Invalid or empty Google Free response.");
				else
				{
					all.translations.push_back(translated);
					continue;
				}
			}
			return all;
		}
		all.ok = true;
		return all;
	}

	// ---- DeepLTranslator.cpp
	std::string toDeepLLang(std::string code)
	{
		for (char& c : code)
			if (c >= 'a' && c <= 'z')
				c = static_cast<char>(c - 'a' + 'A');
		return code == "AUTO" ? std::string() : code;
	}

	TranslateResult deeplTranslate(const std::vector<std::string>& texts, const std::string& sl, const std::string& tl)
	{
		TranslateResult result;
		if (g_settings.deeplApiKey.empty())
		{
			result.error = QStringLiteral("DeepL API key is missing. Set it under Plugins \u2192 NppTranslator \u2192 Settings.");
			return result;
		}
		std::string form;
		for (const std::string& t : texts)
		{
			if (!form.empty())
				form.push_back('&');
			form += "text=" + UrlEncode(t);
		}
		form += "&target_lang=" + UrlEncode(toDeepLLang(tl.empty() ? "IT" : tl));
		const std::string source = toDeepLLang(sl);
		if (!source.empty())
			form += "&source_lang=" + UrlEncode(source);
		const QString base = !g_deeplBase.isEmpty() ? g_deeplBase
			: g_settings.deeplPro ? QStringLiteral("https://api.deepl.com") : QStringLiteral("https://api-free.deepl.com");
		const QByteArray body = QByteArray::fromStdString(form);
		const HttpResponse resp = httpRequest(QUrl(base + QStringLiteral("/v2/translate")), &body, "application/x-www-form-urlencoded",
			"DeepL-Auth-Key " + QByteArray::fromStdString(u(g_settings.deeplApiKey)));
		if (!resp.error.isEmpty())
			result.error = resp.error;
		else if (resp.statusCode == 403)
			result.error = QStringLiteral("DeepL rejected the API key (HTTP 403). Check the key and Free/Pro endpoint.");
		else if (resp.statusCode == 456)
			result.error = QStringLiteral("DeepL quota exceeded (HTTP 456).");
		else if (resp.statusCode != 200)
			result.error = QStringLiteral("DeepL returned HTTP %1").arg(resp.statusCode);
		else
		{
			const std::string key = "\"text\":\"";
			size_t pos = 0;
			while ((pos = resp.body.find(key, pos)) != std::string::npos)
			{
				std::string piece;
				pos = readJsonString(resp.body, pos + key.size(), piece);
				result.translations.push_back(std::move(piece));
			}
			if (result.translations.size() != texts.size())
			{
				result.error = QStringLiteral("Incomplete or invalid DeepL response.");
				result.translations.clear();
			}
			else
				result.ok = true;
		}
		return result;
	}

	// ---- TranslateEngine.cpp
	TranslateResult translateTexts(const std::vector<std::string>& texts)
	{
		TranslateResult r;
		if (texts.empty())
		{
			r.error = QStringLiteral("Nothing to translate. Select some text or place the caret on a line.");
			return r;
		}
		const std::string sl = u(g_settings.sourceLang), tl = u(g_settings.targetLang);
		r = g_settings.deepl ? deeplTranslate(texts, sl, tl) : googleTranslate(texts, sl.empty() ? "auto" : sl, tl.empty() ? "it" : tl);
		if (!r.ok && r.error.isEmpty())
			r.error = QStringLiteral("Translation failed (%1).").arg(g_settings.deepl ? QStringLiteral("DeepL") : QStringLiteral("Google Free"));
		return r;
	}

	// ---- SelectionService.cpp
	struct TextSpan
	{
		Sci_Position start = 0, end = 0;
		std::string textUtf8;
	};
	LRESULT sci(UINT m, WPARAM wp = 0, LPARAM lp = 0) { return nplx::host().sci(m, wp, lp); }
	std::string range(Sci_Position a, Sci_Position b) { return b > a ? nplx::host().textRange(a, b) : std::string(); }

	int nonEmptySelectionCount()
	{
		int count = 0;
		const int n = static_cast<int>(sci(SCI_GETSELECTIONS));
		for (int i = 0; i < n; ++i)
			if (sci(SCI_GETSELECTIONNEND, static_cast<WPARAM>(i)) > sci(SCI_GETSELECTIONNSTART, static_cast<WPARAM>(i)))
				++count;
		return count;
	}

	bool lineSpan(Sci_Position line, TextSpan& span)
	{
		span.start = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
		span.end = sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line));
		if (span.end < span.start)
			return false;
		span.textUtf8 = range(span.start, span.end);
		return true;
	}

	void replaceRange(Sci_Position start, Sci_Position end, const std::string& text)
	{
		sci(SCI_BEGINUNDOACTION);
		sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(start), end);
		sci(SCI_REPLACETARGET, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(text.c_str()));
		sci(SCI_ENDUNDOACTION);
	}

	std::vector<TextSpan> spansToTranslate()
	{
		std::vector<TextSpan> spans;
		if (nonEmptySelectionCount() > 0)
		{
			const int n = static_cast<int>(sci(SCI_GETSELECTIONS));
			for (int i = 0; i < n; ++i)
			{
				TextSpan s;
				s.start = sci(SCI_GETSELECTIONNSTART, static_cast<WPARAM>(i));
				s.end = sci(SCI_GETSELECTIONNEND, static_cast<WPARAM>(i));
				if (s.end <= s.start)
					continue;
				s.textUtf8 = range(s.start, s.end);
				spans.push_back(std::move(s));
			}
		}
		else
		{
			// the current line
			TextSpan s;
			if (lineSpan(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS))), s) && s.end > s.start)
				spans.push_back(std::move(s));
		}
		return spans;
	}

	bool replaceSpans(const std::vector<TextSpan>& spans, const std::vector<std::string>& repl)
	{
		if (spans.size() != repl.size() || spans.empty())
			return false;
		std::vector<size_t> order(spans.size());
		for (size_t i = 0; i < order.size(); ++i)
			order[i] = i;
		std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return spans[a].start > spans[b].start; }); // right to left
		sci(SCI_BEGINUNDOACTION);
		for (size_t i : order)
		{
			sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(spans[i].start), spans[i].end);
			sci(SCI_REPLACETARGET, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(repl[i].c_str()));
		}
		sci(SCI_ENDUNDOACTION);
		return true;
	}

	struct Prepared
	{
		bool ok = false;
		std::vector<TextSpan> spans;
		std::vector<std::string> translations;
		QString error;
	};

	Prepared translateCurrentSelections()
	{
		Prepared p;
		p.spans = spansToTranslate();
		if (p.spans.empty())
		{
			p.error = QStringLiteral("Nothing to translate. Select some text or place the caret on a line.");
			return p;
		}
		std::vector<std::string> texts;
		for (const TextSpan& s : p.spans)
			texts.push_back(s.textUtf8);
		TranslateResult r = translateTexts(texts);
		if (!r.ok)
		{
			p.error = r.error;
			return p;
		}
		p.translations = std::move(r.translations);
		p.ok = true;
		return p;
	}

	// ---- Dialogs.cpp
	QString previewListLabel(size_t index, const std::string& textUtf8)
	{
		QString text = QString::fromStdString(textUtf8);
		for (QChar& ch : text)
			if (ch == QLatin1Char('\r') || ch == QLatin1Char('\n') || ch == QLatin1Char('\t'))
				ch = QLatin1Char(' ');
		while (text.startsWith(QLatin1Char(' ')))
			text.remove(0, 1);
		constexpr int maxLen = 42;
		if (text.size() > maxLen)
			text = text.left(maxLen - 1) + QStringLiteral("\u2026");
		return QStringLiteral("#%1  ").arg(index + 1) + text;
	}

	bool showPreviewDialog(const std::vector<TextSpan>& spans, std::vector<std::string>& translations)
	{
		QDialog dlg(nppWidget());
		dlg.setObjectName(QStringLiteral("NppTranslatorPreview"));
		dlg.setWindowTitle(QStringLiteral("NppTranslator - Preview"));
		dlg.resize(720, 420);
		auto* layout = new QHBoxLayout(&dlg);
		auto* left = new QVBoxLayout;
		left->addWidget(new QLabel(QStringLiteral("Phrases:"), &dlg));
		auto* list = new QListWidget(&dlg);
		list->setObjectName(QStringLiteral("phrases"));
		for (size_t i = 0; i < spans.size(); ++i)
			list->addItem(previewListLabel(i, spans[i].textUtf8));
		left->addWidget(list);
		layout->addLayout(left, 1);
		auto* right = new QVBoxLayout;
		right->addWidget(new QLabel(QStringLiteral("Original:"), &dlg));
		auto* original = new QPlainTextEdit(&dlg);
		original->setObjectName(QStringLiteral("original"));
		original->setReadOnly(true);
		right->addWidget(original);
		right->addWidget(new QLabel(QStringLiteral("Translated (editable):"), &dlg));
		auto* translated = new QPlainTextEdit(&dlg);
		translated->setObjectName(QStringLiteral("translated"));
		right->addWidget(translated);
		auto* buttons = new QDialogButtonBox(&dlg);
		buttons->addButton(QStringLiteral("Apply"), QDialogButtonBox::AcceptRole)->setObjectName(QStringLiteral("apply"));
		buttons->addButton(QDialogButtonBox::Cancel);
		right->addWidget(buttons);
		layout->addLayout(right, 2);
		std::vector<std::string> edited = translations;
		int current = -1;
		auto saveCurrent = [&] {
			if (current >= 0 && current < static_cast<int>(edited.size()))
				edited[static_cast<size_t>(current)] = translated->toPlainText().toStdString();
		};
		QObject::connect(list, &QListWidget::currentRowChanged, &dlg, [&](int row) {
			saveCurrent();
			current = row;
			if (row < 0)
				return;
			original->setPlainText(QString::fromStdString(spans[static_cast<size_t>(row)].textUtf8));
			translated->setPlainText(QString::fromStdString(edited[static_cast<size_t>(row)]));
		});
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		list->setCurrentRow(0);
		if (dlg.exec() != QDialog::Accepted)
			return false;
		saveCurrent();
		translations = edited;
		return true;
	}

	bool showCsvColumnDialog(std::wstring& spec)
	{
		QDialog dlg(nppWidget());
		dlg.setObjectName(QStringLiteral("NppTranslatorCsvColumn"));
		dlg.setWindowTitle(QStringLiteral("NppTranslator - CSV column"));
		auto* layout = new QVBoxLayout(&dlg);
		layout->addWidget(new QLabel(QStringLiteral("CSV column:"), &dlg));
		auto* edit = new QLineEdit(QString::fromStdWString(spec), &dlg);
		edit->setObjectName(QStringLiteral("column"));
		layout->addWidget(edit);
		layout->addWidget(new QLabel(QStringLiteral("Name (it) or number (3). Empty uses the target-language header."), &dlg));
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return false;
		spec = edit->text().toStdWString();
		return true;
	}

	void openSettings()
	{
		QDialog dlg(nppWidget());
		dlg.setObjectName(QStringLiteral("NppTranslatorSettings"));
		dlg.setWindowTitle(QStringLiteral("NppTranslator - Settings"));
		auto* form = new QFormLayout(&dlg);
		auto* provider = new QComboBox(&dlg);
		provider->addItems({ QStringLiteral("Google Free (default)"), QStringLiteral("DeepL") });
		provider->setCurrentIndex(g_settings.deepl ? 1 : 0);
		auto* source = new QLineEdit(QString::fromStdWString(g_settings.sourceLang), &dlg);
		auto* target = new QLineEdit(QString::fromStdWString(g_settings.targetLang), &dlg);
		auto* key = new QLineEdit(QString::fromStdWString(g_settings.deeplApiKey), &dlg);
		key->setEchoMode(QLineEdit::PasswordEchoOnEdit);
		auto* endpoint = new QComboBox(&dlg);
		endpoint->addItems({ QStringLiteral("Free (api-free.deepl.com)"), QStringLiteral("Pro (api.deepl.com)") });
		endpoint->setCurrentIndex(g_settings.deeplPro ? 1 : 0);
		auto* column = new QLineEdit(QString::fromStdWString(g_settings.csvColumn), &dlg);
		form->addRow(QStringLiteral("Provider:"), provider);
		form->addRow(QStringLiteral("Source language:"), source);
		form->addRow(QStringLiteral("Target language:"), target);
		form->addRow(QString(), new QLabel(QStringLiteral("Language codes: auto, it, en, de, fr, es, ..."), &dlg));
		form->addRow(QStringLiteral("DeepL API key:"), key);
		form->addRow(QStringLiteral("DeepL endpoint:"), endpoint);
		form->addRow(QStringLiteral("CSV column:"), column);
		form->addRow(QString(), new QLabel(QStringLiteral("Name (it) or number (3). Empty uses the target-language header."), &dlg));
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		form->addRow(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return;
		g_settings.deepl = provider->currentIndex() == 1;
		g_settings.sourceLang = source->text().trimmed().isEmpty() ? L"auto" : source->text().trimmed().toStdWString();
		g_settings.targetLang = target->text().trimmed().isEmpty() ? L"it" : target->text().trimmed().toStdWString();
		g_settings.deeplApiKey = key->text().trimmed().toStdWString();
		g_settings.deeplPro = endpoint->currentIndex() == 1;
		g_settings.csvColumn = column->text().trimmed().toStdWString();
		saveSettings();
	}

	void openAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Translates multiple selections.\nDefault provider: Google Free (unofficial endpoint, no API key).\nDeepL is available with an API key in Settings.\nShortcuts:\nCtrl+Shift+T = Translate and replace\nCtrl+Alt+T = Translate into column\nGNU General Public License v3.");
	}

	// ---- PluginDefinition.cpp
	void translateAndReplace()
	{
		const Prepared p = translateCurrentSelections();
		if (!p.ok)
			showError(p.error);
		else if (!replaceSpans(p.spans, p.translations))
			showError(QStringLiteral("Could not apply the translation in the editor."));
	}

	void translatePreview()
	{
		Prepared p = translateCurrentSelections();
		if (!p.ok)
		{
			showError(p.error);
			return;
		}
		if (showPreviewDialog(p.spans, p.translations) && !replaceSpans(p.spans, p.translations))
			showError(QStringLiteral("Could not apply the translation in the editor."));
	}

	void translateIntoColumn()
	{
		if (nonEmptySelectionCount() > 1)
		{
			showError(QStringLiteral("Select one cell or one line. Multiple selections stay on Translate and replace."));
			return;
		}
		const Sci_Position selStart = sci(SCI_GETSELECTIONSTART), selEnd = sci(SCI_GETSELECTIONEND);
		const Sci_Position lineIndex = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(selStart));
		TextSpan line, firstLine;
		if (!lineSpan(lineIndex, line) || !lineSpan(0, firstLine))
		{
			showError(QStringLiteral("Nothing to translate. Select some text or place the caret on a line."));
			return;
		}
		PluginSettings& settings = g_settings;
		const char headerDelim = DetectCsvDelimiter(firstLine.textUtf8);
		const CsvLine headerParsed = ParseCsvLine(firstLine.textUtf8, headerDelim);
		const bool hasHeader = FindLangColumn(headerParsed, settings.targetLang) >= 0 || FindLangColumn(headerParsed, settings.sourceLang) >= 0
			|| FindLangColumn(headerParsed, L"en") >= 0;
		const CsvLine* header = hasHeader ? &headerParsed : nullptr;
		if (hasHeader && lineIndex == 0)
		{
			showError(QStringLiteral("The first line is the header. Move to a data row."));
			return;
		}
		const char delimiter = hasHeader ? headerDelim : DetectCsvDelimiter(line.textUtf8);
		const CsvLine csv = ParseCsvLine(line.textUtf8, delimiter);
		const bool wholeLine = selEnd > selStart && selStart <= line.start && selEnd >= line.end;
		const QString oneCell = QStringLiteral("Select a single cell, or the whole line when the header names the source column.");
		int sourceField = -1;
		if (wholeLine && csv.fields.size() == 1)
			sourceField = 0;
		else if (wholeLine)
		{
			if (header)
				sourceField = wcscasecmp(settings.sourceLang.c_str(), L"auto") != 0 ? FindLangColumn(*header, settings.sourceLang) : FindLangColumn(*header, L"en");
			if (sourceField < 0)
			{
				showError(oneCell);
				return;
			}
		}
		else
		{
			const size_t relStart = selStart >= line.start ? static_cast<size_t>(selStart - line.start) : 0;
			const size_t relEnd = selEnd > line.start ? static_cast<size_t>(selEnd - line.start) : relStart;
			const int startField = FieldAt(csv, relStart);
			const int endField = FieldAt(csv, relEnd > relStart ? relEnd - 1 : relStart);
			if (startField < 0 || startField != endField)
			{
				showError(oneCell);
				return;
			}
			sourceField = startField;
		}
		if (sourceField < 0 || static_cast<size_t>(sourceField) >= csv.fields.size())
		{
			showError(oneCell);
			return;
		}
		const std::string sourceText = TrimAscii(csv.fields[static_cast<size_t>(sourceField)].text);
		if (sourceText.empty())
		{
			showError(QStringLiteral("That cell is empty."));
			return;
		}
		int targetField = ResolveCsvColumn(settings.csvColumn, header);
		if (targetField < 0 && header)
			targetField = FindLangColumn(*header, settings.targetLang);
		if (targetField < 0)
		{
			std::wstring spec = std::to_wstring(sourceField + 2);
			if (!showCsvColumnDialog(spec))
				return;
			targetField = ResolveCsvColumn(spec, header);
			if (targetField < 0)
			{
				showError(QStringLiteral("Column not found. Use a header name (it) or a number starting at 1."));
				return;
			}
			settings.csvColumn = TrimWide(spec);
			saveSettings();
		}
		if (targetField == sourceField)
		{
			showError(QStringLiteral("Source and destination column are the same."));
			return;
		}
		const TranslateResult result = translateTexts({ sourceText });
		if (!result.ok || result.translations.empty())
		{
			showError(result.error.isEmpty() ? QStringLiteral("Translation failed (NppTranslator).") : result.error);
			return;
		}
		const std::string& translated = result.translations[0];
		if (static_cast<size_t>(targetField) < csv.fields.size())
		{
			const CsvField& field = csv.fields[static_cast<size_t>(targetField)];
			replaceRange(line.start + static_cast<Sci_Position>(field.start), line.start + static_cast<Sci_Position>(field.end),
				EncodeCsvField(translated, delimiter, field.quoted));
		}
		else
		{
			std::string extra;
			for (int i = static_cast<int>(csv.fields.size()); i < targetField; ++i)
				extra.push_back(delimiter);
			extra += EncodeCsvField(translated, delimiter, false);
			replaceRange(line.end, line.end, extra);
		}
		// the same column on the next row
		const Sci_Position next = lineIndex + 1;
		TextSpan nextLine;
		if (next >= sci(SCI_GETLINECOUNT) || !lineSpan(next, nextLine))
			return;
		const CsvLine nextCsv = ParseCsvLine(nextLine.textUtf8, delimiter);
		if (static_cast<size_t>(sourceField) < nextCsv.fields.size())
		{
			const CsvField& field = nextCsv.fields[static_cast<size_t>(sourceField)];
			sci(SCI_SETSEL, static_cast<WPARAM>(nextLine.start + static_cast<Sci_Position>(field.start)), nextLine.start + static_cast<Sci_Position>(field.end));
			return;
		}
		sci(SCI_SETSEL, static_cast<WPARAM>(nextLine.start), nextLine.start);
	}

	void swapLanguages()
	{
		swapLanguages_();
		saveSettings();
		showInfo(QStringLiteral("Languages updated:\nSource: %1\nTarget: %2").arg(QString::fromStdWString(g_settings.sourceLang), QString::fromStdWString(g_settings.targetLang)));
	}

	constexpr int nbFunc = 7;
	FuncItem funcItem[nbFunc];
	ShortcutKey skTranslate{ true, false, true, 'T' };
	ShortcutKey skColumn{ true, true, false, 'T' };

	struct Init
	{
		Init()
		{
			const char* names[nbFunc] = { "Translate and replace", "Preview translation...", "Translate into column", "", "Swap languages", "Settings...", "About" };
			PFUNCPLUGINCMD actions[nbFunc] = { translateAndReplace, translatePreview, translateIntoColumn, nullptr, swapLanguages, openSettings, openAbout };
			for (int i = 0; i < nbFunc; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
			}
			funcItem[0]._pShKey = &skTranslate;
			funcItem[2]._pShKey = &skColumn;
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_READY)
			loadSettings();
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppTranslator", funcItem, nbFunc, notify, message)

// for the tests: other endpoints ("" keeps the real one), and the provider and languages
NPLX_PLUGIN_EXPORT void nplxTranslatorConfigure(const char* googleBase, const char* deeplBase, int deepl, const char* key, const char* sl, const char* tl)
{
	if (googleBase && *googleBase)
		g_googleBase = QString::fromUtf8(googleBase);
	g_deeplBase = QString::fromUtf8(deeplBase ? deeplBase : "");
	g_settings.deepl = deepl != 0;
	g_settings.deeplApiKey = w(key ? key : "");
	g_settings.sourceLang = w(sl ? sl : "auto");
	g_settings.targetLang = w(tl ? tl : "it");
	g_settings.csvColumn.clear();
}
