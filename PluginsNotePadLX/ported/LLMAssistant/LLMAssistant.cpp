// LLM Assistant for NotePadLX: an independent implementation, for Linux, of the commands of the Notepad++ plugin
// "LLM Assistant" (https://github.com/Gvo87/NotepadPlusPlus-LLM-Plugin), whose source has no license. No upstream
// code is used: this file is written from the plugin's documented behaviour (its menu, shortcuts and README).
//
// The selected text (or the whole document) is sent to a chat completions endpoint (OpenAI's, or any compatible one:
// a local Ollama or llama.cpp server, for example) with the command's instruction; the answer replaces the text, or is
// added after it for "Complete Text". The request runs in the background; if the text changed meanwhile the answer
// goes to the clipboard instead. The API key is kept in the plugin's config folder (LLMAssistant.conf, readable only
// by the user), or comes from the OPENAI_API_KEY environment variable.
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later (LICENSE).

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	enum Cmd { CmdCustom, CmdEnhance, CmdGenerate, CmdComplete, CmdGrammar, CmdTranslate, CmdSummarize, CmdSep, CmdSettings, CmdCount };
	FuncItem funcItem[CmdCount];
	ShortcutKey keys[7] = { { true, true, true, 'P' }, { true, true, true, 'E' }, { true, true, true, 'G' }, { true, true, true, 'C' },
		{ true, true, true, 'R' }, { true, true, true, 'T' }, { true, true, true, 'S' } };

	const char defaultUrl[] = "https://api.openai.com/v1/chat/completions";
	const char defaultModel[] = "gpt-6-luna";
	constexpr int timeoutMs = 120000;

	nplx::Settings& settings()
	{
		static nplx::Settings s("LLMAssistant.conf");
		return s;
	}

	QString apiUrl()
	{
		const std::string url = settings().get("Service", "Url");
		return QString::fromStdString(url.empty() ? defaultUrl : url);
	}
	QString model()
	{
		const std::string m = settings().get("Service", "Model");
		return QString::fromStdString(m.empty() ? defaultModel : m);
	}
	QString apiKey()
	{
		const std::string key = settings().get("Service", "ApiKey");
		return key.empty() ? qEnvironmentVariable("OPENAI_API_KEY") : QString::fromStdString(key);
	}

	void saveSettings(const QString& url, const QString& key, const QString& mdl)
	{
		settings().set("Service", "Url", url.trimmed().toStdString());
		settings().set("Service", "ApiKey", key.trimmed().toStdString());
		settings().set("Service", "Model", mdl.trimmed().toStdString());
		settings().save();
		QFile::setPermissions(QString::fromStdString(settings().path()), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	}

	QNetworkAccessManager* network()
	{
		static QNetworkAccessManager* n = new QNetworkAccessManager(qApp);
		return n;
	}

	// the request; done(answer, error) is called once
	QNetworkReply* ask(const QString& url, const QString& key, const QString& mdl, const QString& prompt,
		std::function<void(const QString&, const QString&)> done)
	{
		QNetworkRequest request{ QUrl(url) };
		request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
		if (!key.isEmpty())
			request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
		request.setTransferTimeout(timeoutMs);
		QJsonObject message{ { QStringLiteral("role"), QStringLiteral("user") }, { QStringLiteral("content"), prompt } };
		QJsonObject body{ { QStringLiteral("model"), mdl }, { QStringLiteral("messages"), QJsonArray{ message } } };
		QNetworkReply* reply = network()->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
		QObject::connect(reply, &QNetworkReply::finished, reply, [reply, done] {
			reply->deleteLater();
			const QByteArray data = reply->readAll();
			const QJsonObject json = QJsonDocument::fromJson(data).object();
			if (reply->error() != QNetworkReply::NoError)
			{
				QString why = json.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
				if (why.isEmpty())
					why = reply->errorString();
				const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				done(QString(), status ? QStringLiteral("HTTP %1: %2").arg(status).arg(why) : why);
				return;
			}
			const QJsonArray choices = json.value(QStringLiteral("choices")).toArray();
			const QString answer = choices.isEmpty() ? QString()
													 : choices.first().toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toString();
			if (answer.isEmpty())
				done(QString(), QStringLiteral("The service sent no answer."));
			else
				done(answer, QString());
		});
		return reply;
	}

	// ---- the document part a command works on
	struct Target
	{
		LRESULT buffer = 0;
		Sci_Position start = 0, end = 0;
		std::string text;
	};

	QPointer<QNetworkReply> g_pending;

	QString languageHint()
	{
		int lang = L_TEXT;
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
		if (lang == L_TEXT)
			return QString();
		char name[64] = {};
		nplx::host().npp(NPPM_GETLANGUAGENAME_UTF8, lang, reinterpret_cast<LPARAM>(name));
		return QString::fromUtf8(name);
	}

	void run(const QString& instruction, bool append)
	{
		const nplx::Host& h = nplx::host();
		if (g_pending)
		{
			nplx::messageBox("LLM Assistant", "A request is still running. Please wait for it to finish.", true);
			return;
		}
		Target t;
		t.buffer = h.npp(NPPM_GETCURRENTBUFFERID);
		t.start = h.sci(SCI_GETSELECTIONSTART);
		t.end = h.sci(SCI_GETSELECTIONEND);
		if (t.start == t.end)
		{
			t.start = 0;
			t.end = h.sci(SCI_GETLENGTH);
		}
		t.text = h.textRange(t.start, t.end);
		if (QString::fromStdString(t.text).trimmed().isEmpty())
		{
			nplx::messageBox("LLM Assistant", "No text is available. Open a document or select text to process.", true);
			return;
		}
		if (apiKey().isEmpty() && apiUrl().startsWith(QLatin1String(defaultUrl)))
		{
			nplx::messageBox("LLM Assistant", "No API key is set. Enter it in Plugins > LLM Assistant > Settings.", true);
			return;
		}
		QString prompt = instruction;
		const QString lang = languageHint();
		if (!lang.isEmpty())
			prompt += QStringLiteral("\nThe text is %1.").arg(lang);
		prompt += QStringLiteral("\nReply with the resulting text only, without explanations or Markdown fences.\n\nText:\n\n") + QString::fromStdString(t.text);

		h.setStatus("LLM Assistant: waiting for " + model().toStdString() + "...");
		g_pending = ask(apiUrl(), apiKey(), model(), prompt, [t, append](const QString& answer, const QString& error) {
			const nplx::Host& host = nplx::host();
			host.setStatus("");
			if (!error.isEmpty())
			{
				nplx::messageBox("LLM Assistant", ("The request failed.\n\n" + error).toStdString(), true);
				return;
			}
			// the same document, the same text: replace it; otherwise the clipboard
			const bool same = host.npp(NPPM_GETCURRENTBUFFERID) == t.buffer && host.sci(SCI_GETLENGTH) >= t.end
				&& host.textRange(t.start, t.end) == t.text;
			if (!same)
			{
				QApplication::clipboard()->setText(answer);
				nplx::messageBox("LLM Assistant", "The text changed while the request ran. The answer is in the clipboard.");
				return;
			}
			const std::string out = append ? t.text + answer.toStdString() : answer.toStdString();
			host.sci(SCI_BEGINUNDOACTION);
			host.sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(t.start), t.end);
			host.sci(SCI_REPLACETARGET, out.size(), reinterpret_cast<LPARAM>(out.data()));
			host.sci(SCI_ENDUNDOACTION);
			host.sci(SCI_SETSEL, static_cast<WPARAM>(t.start), t.start + static_cast<Sci_Position>(out.size()));
		});
	}

	void customPrompt()
	{
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("LLMAssistantPrompt"));
		dlg.setWindowTitle(QStringLiteral("Custom Prompt"));
		auto* layout = new QVBoxLayout(&dlg);
		layout->addWidget(new QLabel(QStringLiteral("What should be done with the selected text (or the document)?"), &dlg));
		auto* edit = new QPlainTextEdit(&dlg);
		edit->setObjectName(QStringLiteral("prompt"));
		edit->setPlainText(QString::fromStdString(settings().get("Prompt", "Last")));
		edit->selectAll();
		layout->addWidget(edit);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return;
		const QString prompt = edit->toPlainText().trimmed();
		if (prompt.isEmpty())
		{
			nplx::messageBox("LLM Assistant", "Please enter a prompt.", true);
			return;
		}
		settings().set("Prompt", "Last", prompt.toStdString());
		settings().save();
		run(prompt, false);
	}

	void enhanceText() { run(QStringLiteral("Improve the following text: make it clearer and better written, keeping its meaning, language and format."), false); }
	void generateCode() { run(QStringLiteral("Write the code that the following description or comments ask for. Include the code only."), false); }
	void completeText() { run(QStringLiteral("Continue the following text naturally, in the same language and style. Reply with the continuation only, not the text given."), true); }
	void checkGrammar() { run(QStringLiteral("Correct the grammar, spelling and punctuation of the following text, changing nothing else."), false); }
	void translateText() { run(QStringLiteral("Translate the following text into English; if it is already English, translate it into the most fitting other language."), false); }
	void summarizeText() { run(QStringLiteral("Write a concise summary of the following text, in its language."), false); }

	void openSettings()
	{
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("LLMAssistantSettings"));
		dlg.setWindowTitle(QStringLiteral("LLM Assistant Settings"));
		auto* form = new QFormLayout(&dlg);
		auto* url = new QLineEdit(apiUrl(), &dlg);
		url->setObjectName(QStringLiteral("url"));
		auto* key = new QLineEdit(QString::fromStdString(settings().get("Service", "ApiKey")), &dlg);
		key->setObjectName(QStringLiteral("key"));
		key->setEchoMode(QLineEdit::Password);
		key->setPlaceholderText(qEnvironmentVariableIsSet("OPENAI_API_KEY") ? QStringLiteral("from OPENAI_API_KEY") : QStringLiteral("sk-..."));
		auto* mdl = new QLineEdit(model(), &dlg);
		mdl->setObjectName(QStringLiteral("model"));
		form->addRow(QStringLiteral("Endpoint (chat completions):"), url);
		form->addRow(QStringLiteral("API key:"), key);
		form->addRow(QStringLiteral("Model:"), mdl);
		auto* status = new QLabel(&dlg);
		status->setObjectName(QStringLiteral("status"));
		status->setWordWrap(true);
		auto* test = new QPushButton(QStringLiteral("Test Connection"), &dlg);
		test->setObjectName(QStringLiteral("test"));
		form->addRow(test, status);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
		form->addRow(buttons);
		QObject::connect(test, &QPushButton::clicked, &dlg, [&] {
			test->setEnabled(false);
			status->setText(QStringLiteral("Testing..."));
			const QString k = key->text().trimmed().isEmpty() ? qEnvironmentVariable("OPENAI_API_KEY") : key->text().trimmed();
			QPointer<QDialog> guard(&dlg);
			ask(url->text().trimmed(), k, mdl->text().trimmed(), QStringLiteral("Reply with OK."), [guard, test, status](const QString& answer, const QString& error) {
				if (!guard)
					return;
				test->setEnabled(true);
				status->setText(error.isEmpty() ? QStringLiteral("Connection works. The model answered: ") + answer.left(80) : error);
			});
		});
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() == QDialog::Accepted)
			saveSettings(url->text(), key->text(), mdl->text().isEmpty() ? QString::fromLatin1(defaultModel) : mdl->text());
	}

	struct Init
	{
		Init()
		{
			const char* names[CmdCount] = { "Custom Prompt", "Enhance Text", "Generate Code", "Complete Text", "Check Grammar", "Translate Text",
				"Summarize Text", "", "Settings" };
			PFUNCPLUGINCMD actions[CmdCount] = { customPrompt, enhanceText, generateCode, completeText, checkGrammar, translateText, summarizeText,
				nullptr, openSettings };
			for (int i = 0; i < CmdCount; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
				if (i < 7)
					funcItem[i]._pShKey = &keys[i];
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_SHUTDOWN && g_pending)
			g_pending->abort();
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("LLM Assistant", funcItem, CmdCount, notify, message)

// for the tests: the endpoint, key and model
NPLX_PLUGIN_EXPORT void nplxLlmConfigure(const char* url, const char* key, const char* mdl)
{
	saveSettings(QString::fromUtf8(url), QString::fromUtf8(key), QString::fromUtf8(mdl));
}
