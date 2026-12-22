// NppOpenAI for NotePadLX (Linux): a rewrite on Qt of NppOpenAI 0.5.0 (Richard Stockinger, Andrea Tomassi and the
// contributors; GPL-2.0, LICENSE). Same menu, same NppOpenAI.ini (sections INFO, API, PLUGIN; the same keys and
// defaults) and NppOpenAI_instructions ([Prompt:name] sections) in the plugins config folder, the same request formats
// (response_type openai, claude, ollama, simple), streaming, "Keep my question", the prompt chooser, the loader and the
// Chat Settings dialog.
//
// NPLX: libcurl becomes QNetworkAccessManager (proxy_url as a QNetworkProxy: http:// or socks5://); the request runs
//       in the background behind an application-modal loader, not a blocking call that pumps the message loop.
// NPLX: the retry of llm-retry (3 attempts, 500 ms doubling backoff with 10% jitter, the same HTTP codes, Retry-After
//       up to 10 s) is kept on a timer; a streamed answer is not retried once text has arrived, as upstream.
// NPLX: streamed answers are parsed line by line (SSE "data:" lines, Ollama's JSON lines), not per received chunk;
//       upstream inserted unparsed chunks under 100 bytes as text, here only for response_type=simple.
// NPLX: an error answer of a streamed request shows its API error message (upstream: "<url>: Request failed").
// NPLX: max_completion_tokens is sent for models starting with "gpt-5" (upstream compared six characters with five
//       and never did).
// NPLX: a streamed answer is one undo step with the removed question or the added line ends.
// NPLX: debug mode keeps its status bar messages; the C:\temp parse dumps are left out.
// NPLX: the ini is read and written in place, keeping its lines and order (WritePrivateProfileString's behaviour);
//       Edit Instructions creates an empty NppOpenAI_instructions first if there is none (Notepad++ offered to).
// NPLX: the configuration warning at startup is shown once the main window is up.
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 2 or later (LICENSE).

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <functional>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	using nplx::host;

	const char* const version = "0.5.0";

	enum Cmd { CmdAsk, CmdSep1, CmdEditConfig, CmdEditInstructions, CmdLoadConfig, CmdSep2, CmdKeepQuestion, CmdChatSettings,
		CmdSep3, CmdAbout, CmdDebug, CmdCount };
	FuncItem funcItem[CmdCount];
	ShortcutKey askKey{ true, false, true, 'O' };

	QString iniFilePath;
	QString instructionsFilePath;

	// the configuration (upstream's configAPIValue_* globals and their defaults)
	struct Config
	{
		QString secretKey = QStringLiteral("ENTER_YOUR_OPENAI_API_KEY_HERE");
		QString apiUrl = QStringLiteral("https://api.openai.com/v1/chat/completions");
		QString responseType = QStringLiteral("openai");
		QString proxyUrl = QStringLiteral("0");
		QString model = QStringLiteral("gpt-4o-mini");
		QString instructions;
		QString temperature = QStringLiteral("0.7");
		QString maxTokens = QStringLiteral("0");
		QString topP = QStringLiteral("0.8");
		QString frequencyPenalty = QStringLiteral("0");
		QString presencePenalty = QStringLiteral("0");
		QString streaming = QStringLiteral("1");
		QString showReasoning = QStringLiteral("0");
		QString keepAlive = QStringLiteral("5m");
	} config;
	bool isKeepQuestion = true;
	bool debugMode = false;
	bool isLoadConfigAlertShown = false;
	bool chatSettingIsChat = false;
	int chatSettingChatLimit = 10;
	int lastUsedPromptIndex = -1;
	constexpr int udMaxVal = 0x7fff;

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	void errorBox(const QString& text, const QString& title = QStringLiteral("NppOpenAI Error"))
	{
		nplx::messageBox(title.toStdString(), text.toStdString(), true);
	}

	void setStatus(const QString& text)
	{
		const std::wstring w = text.toStdWString();
		host().npp(NPPM_SETSTATUSBAR, STATUSBAR_DOC_TYPE, reinterpret_cast<LPARAM>(w.c_str()));
	}

	// ---- the ini, edited in place as WritePrivateProfileString does (keys and sections case-insensitive)
	class Ini
	{
	public:
		explicit Ini(const QString& path) : _path(path)
		{
			QFile f(path);
			if (f.open(QIODevice::ReadOnly))
			{
				QString text = QString::fromUtf8(f.readAll());
				if (text.startsWith(QChar(0xFEFF)))
					text.remove(0, 1);
				text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
				_lines = text.split(QLatin1Char('\n'));
				if (!_lines.isEmpty() && _lines.last().isEmpty())
					_lines.removeLast();
			}
		}

		QString get(const QString& section, const QString& key, const QString& def) const
		{
			const int line = find(section, key);
			if (line < 0)
				return def;
			QString value = _lines[line].mid(_lines[line].indexOf(QLatin1Char('=')) + 1).trimmed();
			if (value.size() >= 2 && ((value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"')))
				|| (value.startsWith(QLatin1Char('\'')) && value.endsWith(QLatin1Char('\'')))))
				value = value.mid(1, value.size() - 2);
			return value;
		}

		void set(const QString& section, const QString& key, const QString& value)
		{
			const QString entry = key + QLatin1Char('=') + value;
			if (const int line = find(section, key); line >= 0)
			{
				_lines[line] = entry;
				return;
			}
			int sec = sectionLine(section);
			if (sec < 0)
			{
				_lines << QLatin1Char('[') + section + QLatin1Char(']') << entry;
				return;
			}
			int end = sec + 1;
			while (end < _lines.size() && !isSection(_lines[end]))
				end++;
			while (end > sec + 1 && _lines[end - 1].trimmed().isEmpty())
				end--;
			_lines.insert(end, entry);
		}

		bool save() const
		{
			QFile f(_path);
			if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				return false;
			f.write((_lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
			return true;
		}

	private:
		static bool isSection(const QString& line)
		{
			const QString t = line.trimmed();
			return t.startsWith(QLatin1Char('[')) && t.endsWith(QLatin1Char(']'));
		}
		int sectionLine(const QString& section) const
		{
			for (int i = 0; i < _lines.size(); ++i)
				if (isSection(_lines[i]) && _lines[i].trimmed().mid(1, _lines[i].trimmed().size() - 2).trimmed().compare(section, Qt::CaseInsensitive) == 0)
					return i;
			return -1;
		}
		int find(const QString& section, const QString& key) const
		{
			const int sec = sectionLine(section);
			if (sec < 0)
				return -1;
			for (int i = sec + 1; i < _lines.size() && !isSection(_lines[i]); ++i)
			{
				const qsizetype eq = _lines[i].indexOf(QLatin1Char('='));
				if (eq > 0 && _lines[i].left(eq).trimmed().compare(key, Qt::CaseInsensitive) == 0)
					return i;
			}
			return -1;
		}

		QString _path;
		QStringList _lines;
	};

	// writeDefaultConfig: the file upstream's WritePrivateProfileString calls make
	void writeDefaultConfig()
	{
		static const char* const info[] = {
			"; NppOpenAI Configuration File",
			"; Supports OpenAI, Claude, and Ollama API connections",
			"; Enter your API key below (OpenAI: sk-xxx, Claude: sk-ant-xxx, Ollama: blank)",
			"; === OpenAI configuration ===",
			"; api_url = https://api.openai.com/v1/chat/completions",
			"; response_type = openai",
			"; model = gpt-4o-mini",
			"; streaming = 1 (enabled) or 0 (disabled)",
			"; show_reasoning = 1 (show AI reasoning sections) or 0 (hide reasoning)",
			"; ",
			"; === Claude configuration ===",
			"; api_url = https://api.anthropic.com/v1/messages",
			"; response_type = claude",
			"; model = claude-3-haiku-20240307",
			"; streaming = 1 (enabled) or 0 (disabled)",
			"; show_reasoning = 1 (show AI reasoning sections) or 0 (hide reasoning)",
			"; === Ollama configuration ===",
			"; api_url = http://localhost:11434/api/generate",
			"; response_type = ollama",
			"; model = qwen3:1.7b",
			"; keep_alive = 5m (keep model in memory for 5 minutes after each request; set to -1 to keep indefinitely, 0 to unload immediately, or use suffixes like 10m for 10 minutes, 24h for 24 hours)",
		};
		QString text = QStringLiteral("[INFO]\n");
		// WritePrivateProfileString keeps one key once: the second "; streaming = ..." and "; show_reasoning = ..."
		// lines replaced the first ones
		QStringList seen;
		for (const char* line : info)
		{
			const QString key = QString::fromUtf8(line);
			if (seen.contains(key))
				continue;
			seen << key;
			text += key + QStringLiteral("=\n");
		}
		text += QStringLiteral(
			"[API]\n"
			"secret_key=ENTER_YOUR_API_KEY_HERE\n"
			"api_url=https://api.openai.com/v1/chat/completions\n"
			"response_type=openai\n"
			"model=gpt-4o-mini\n"
			"temperature=0.7\n"
			"max_tokens=0\n"
			"top_p=0.8\n"
			"frequency_penalty=0\n"
			"presence_penalty=0\n"
			"streaming=1\n"
			"keep_alive=5m\n"
			"show_reasoning=0\n"
			"[PLUGIN]\n"
			"total_tokens_used=0\n"
			"keep_question=1\n"
			"is_chat=0\n"
			"chat_limit=10\n");
		QFile f(iniFilePath);
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			f.write(text.toUtf8());
	}

	// ---- the system prompts: [Prompt:name] sections, or the whole file as one prompt
	struct Prompt
	{
		QString name;
		QString content;
	};

	QString readTextFile(const QString& path, bool* ok = nullptr)
	{
		QFile f(path);
		const bool opened = f.open(QIODevice::ReadOnly);
		if (ok)
			*ok = opened;
		const QByteArray data = f.readAll();
		if (data.startsWith("\xFF\xFE"))
			return QString::fromUtf16(reinterpret_cast<const char16_t*>(data.constData() + 2), (data.size() - 2) / 2);
		if (data.startsWith("\xEF\xBB\xBF"))
			return QString::fromUtf8(data.mid(3));
		return QString::fromUtf8(data);
	}

	void parseInstructionsFile(const QString& path, std::vector<Prompt>& prompts)
	{
		bool ok = false;
		QString text = readTextFile(path, &ok);
		if (!ok)
			return;
		Prompt current;
		if (text.isEmpty())
		{
			prompts.push_back(current);
			return;
		}
		text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
		QStringList lines = text.split(QLatin1Char('\n'));
		if (text.endsWith(QLatin1Char('\n')))
			lines.removeLast();
		static const QRegularExpression header(QStringLiteral("^\\[Prompt:([^\\]]+)\\]$"));
		bool hasHeader = false;
		for (const QString& line : lines)
		{
			const QRegularExpressionMatch m = header.match(line);
			if (m.hasMatch())
			{
				if (hasHeader)
					prompts.push_back(current);
				current = Prompt();
				current.name = m.captured(1);
				hasHeader = true;
			}
			else
				current.content += line + QLatin1Char('\n');
		}
		if (hasHeader || !current.content.isEmpty())
			prompts.push_back(current);
	}

	// choosePrompt: one button a prompt (upstream: a TaskDialog), the last used one the default; -1 when cancelled
	int choosePrompt(const std::vector<Prompt>& prompts, int lastUsed)
	{
		const int count = static_cast<int>(prompts.size());
		if (count <= 1)
			return 0;
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("NppOpenAIChoosePrompt"));
		dlg.setWindowTitle(QStringLiteral("NppOpenAI: Choose Prompt"));
		auto* layout = new QVBoxLayout(&dlg);
		layout->addWidget(new QLabel(QStringLiteral("Select a system prompt:"), &dlg));
		int chosen = -1;
		for (int i = 0; i < count; ++i)
		{
			auto* button = new QPushButton(prompts[i].name.isEmpty() ? QStringLiteral("(default)") : prompts[i].name, &dlg);
			button->setObjectName(QStringLiteral("prompt%1").arg(i));
			if (i == (lastUsed >= 0 && lastUsed < count ? lastUsed : 0))
			{
				button->setDefault(true);
				button->setFocus();
			}
			QObject::connect(button, &QPushButton::clicked, &dlg, [&dlg, &chosen, i] {
				chosen = i;
				dlg.accept();
			});
			layout->addWidget(button);
		}
		if (dlg.exec() != QDialog::Accepted)
			return -1;
		return chosen;
	}

	// ---- loadConfig
	void loadConfig(bool loadPluginSettings, bool atStartup = false)
	{
		if (!QFileInfo::exists(iniFilePath))
			writeDefaultConfig();
		const Ini ini(iniFilePath);
		const QString api = QStringLiteral("API");
		config.secretKey = ini.get(api, QStringLiteral("secret_key"), config.secretKey);
		if (config.secretKey == QStringLiteral("ENTER_YOUR_OPENAI_API_KEY_HERE") || config.secretKey.isEmpty())
		{
			auto warn = [] { errorBox(QStringLiteral("API key not properly configured. Please edit the config file and set a valid API key."),
								 QStringLiteral("NppOpenAI Configuration Error")); };
			if (atStartup)
				nplx::post(warn);
			else
				warn();
		}
		config.apiUrl = ini.get(api, QStringLiteral("api_url"), config.apiUrl);
		if (config.apiUrl.endsWith(QLatin1Char('/')))
			config.apiUrl.chop(1);
		config.responseType = ini.get(api, QStringLiteral("response_type"), config.responseType);
		config.proxyUrl = ini.get(api, QStringLiteral("proxy_url"), config.proxyUrl);
		config.model = ini.get(api, QStringLiteral("model"), config.model);
		config.temperature = ini.get(api, QStringLiteral("temperature"), config.temperature);
		config.maxTokens = ini.get(api, QStringLiteral("max_tokens"), config.maxTokens);
		config.topP = ini.get(api, QStringLiteral("top_p"), config.topP);
		config.keepAlive = ini.get(api, QStringLiteral("keep_alive"), config.keepAlive);
		config.frequencyPenalty = ini.get(api, QStringLiteral("frequency_penalty"), config.frequencyPenalty);
		config.presencePenalty = ini.get(api, QStringLiteral("presence_penalty"), config.presencePenalty);
		config.streaming = ini.get(api, QStringLiteral("streaming"), config.streaming);
		config.showReasoning = ini.get(api, QStringLiteral("show_reasoning"), config.showReasoning);
		if (loadPluginSettings)
		{
			const QString plugin = QStringLiteral("PLUGIN");
			isKeepQuestion = ini.get(plugin, QStringLiteral("keep_question"), isKeepQuestion ? QStringLiteral("1") : QStringLiteral("0")).startsWith(QLatin1Char('1'));
			chatSettingIsChat = ini.get(plugin, QStringLiteral("is_chat"), QStringLiteral("0")).startsWith(QLatin1Char('1'));
			chatSettingChatLimit = ini.get(plugin, QStringLiteral("chat_limit"), QStringLiteral("10")).left(5).toInt();
		}
		if (QFileInfo::exists(instructionsFilePath))
		{
			std::vector<Prompt> prompts;
			parseInstructionsFile(instructionsFilePath, prompts);
			if (prompts.empty())
				config.instructions = readTextFile(instructionsFilePath);
		}
	}

	QString systemPrompt(bool* multiple)
	{
		*multiple = false;
		std::vector<Prompt> prompts;
		parseInstructionsFile(instructionsFilePath, prompts);
		if (prompts.empty())
			return config.instructions;
		if (prompts.size() == 1)
			return prompts[0].content;
		*multiple = true;
		return {};
	}

	// ---- the request formats (RequestFormatters.cpp)
	struct Options
	{
		QString model;
		double temperature = 0.7;
		int maxTokens = 0;
		double topP = 0.8;
		double frequencyPenalty = 0;
		double presencePenalty = 0;
		QString keepAlive;
		bool streaming = false;
	};

	QByteArray formatRequest(const QString& type, const QString& prompt, const QString& system, const Options& o)
	{
		QJsonObject r;
		r[QStringLiteral("model")] = o.model;
		if (type == QStringLiteral("ollama"))
		{
			r[QStringLiteral("prompt")] = prompt;
			if (!system.isEmpty())
				r[QStringLiteral("system")] = system;
			if (o.temperature != 1.0)
				r[QStringLiteral("temperature")] = o.temperature;
			if (o.maxTokens > 0)
				r[QStringLiteral("num_predict")] = o.maxTokens;
			if (o.topP != 1.0)
				r[QStringLiteral("top_p")] = o.topP;
			if (!o.keepAlive.isEmpty())
				r[QStringLiteral("keep_alive")] = o.keepAlive;
			if (o.frequencyPenalty != 0.0)
				r[QStringLiteral("repeat_penalty")] = 1.0 + o.frequencyPenalty;
		}
		else if (type == QStringLiteral("claude"))
		{
			r[QStringLiteral("messages")] = QJsonArray{ QJsonObject{ { QStringLiteral("role"), QStringLiteral("user") }, { QStringLiteral("content"), prompt } } };
			if (!system.isEmpty())
				r[QStringLiteral("system")] = system;
			if (o.temperature != 1.0)
				r[QStringLiteral("temperature")] = o.temperature;
			if (o.maxTokens > 0)
				r[QStringLiteral("max_tokens")] = o.maxTokens;
			if (o.topP != 1.0)
				r[QStringLiteral("top_p")] = o.topP;
		}
		else if (type == QStringLiteral("simple"))
		{
			r[QStringLiteral("prompt")] = prompt;
			if (!system.isEmpty())
				r[QStringLiteral("system")] = system;
			if (o.temperature != 1.0)
				r[QStringLiteral("temperature")] = o.temperature;
			if (o.maxTokens > 0)
				r[QStringLiteral("max_tokens")] = o.maxTokens;
		}
		else // openai, and any other value
		{
			QJsonArray messages;
			if (!system.isEmpty())
				messages.append(QJsonObject{ { QStringLiteral("role"), QStringLiteral("system") }, { QStringLiteral("content"), system } });
			messages.append(QJsonObject{ { QStringLiteral("role"), QStringLiteral("user") }, { QStringLiteral("content"), prompt } });
			r[QStringLiteral("messages")] = messages;
			if (o.temperature != 1.0)
				r[QStringLiteral("temperature")] = o.temperature;
			if (o.maxTokens > 0)
				r[o.model.startsWith(QStringLiteral("gpt-5")) ? QStringLiteral("max_completion_tokens") : QStringLiteral("max_tokens")] = o.maxTokens;
			if (o.topP != 1.0)
				r[QStringLiteral("top_p")] = o.topP;
			if (o.frequencyPenalty != 0.0)
				r[QStringLiteral("frequency_penalty")] = o.frequencyPenalty;
			if (o.presencePenalty != 0.0)
				r[QStringLiteral("presence_penalty")] = o.presencePenalty;
		}
		if (o.streaming)
			r[QStringLiteral("stream")] = true;
		else if (type == QStringLiteral("ollama"))
			r[QStringLiteral("stream")] = false;
		return QJsonDocument(r).toJson(QJsonDocument::Compact);
	}

	// ---- the answers (ResponseParsers.cpp)
	QString processThinkingSections(QString text)
	{
		if (config.showReasoning == QStringLiteral("1"))
			return text;
		qsizetype from = 0;
		qsizetype start;
		while ((start = text.indexOf(QStringLiteral("<think>"), from)) >= 0)
		{
			const qsizetype end = text.indexOf(QStringLiteral("</think>"), start);
			if (end < 0)
				break;
			text.remove(start, end + 8 - start);
			from = start;
		}
		return text;
	}

	QString parseResponse(const QString& type, const QByteArray& response)
	{
		QJsonParseError error{};
		if (type == QStringLiteral("ollama"))
		{
			if (response.isEmpty())
				return QStringLiteral("[Error: Empty Ollama response]");
			QByteArray json = response;
			if (response.contains('\n'))
			{
				const qsizetype last = response.lastIndexOf('{');
				if (last < 0)
					return QStringLiteral("[Error: Invalid streamed response format from Ollama]");
				json = response.mid(last);
			}
			const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
			if (error.error != QJsonParseError::NoError)
				return QStringLiteral("[Failed to parse Ollama response: %1. Please verify Ollama is running and response_type=ollama is set correctly.]").arg(error.errorString());
			const QJsonObject o = doc.object();
			if (o.contains(QStringLiteral("response")))
				return processThinkingSections(o.value(QStringLiteral("response")).toString());
			if (o.contains(QStringLiteral("error")))
				return QStringLiteral("[Error from Ollama: %1]").arg(o.value(QStringLiteral("error")).toString());
			return QStringLiteral("[Error: No 'response' field found in Ollama format. Raw JSON: %1%2]")
				.arg(QString::fromUtf8(response.left(200)), response.size() > 200 ? QStringLiteral("...") : QString());
		}
		const QJsonDocument doc = QJsonDocument::fromJson(response, &error);
		if (type == QStringLiteral("claude"))
		{
			if (error.error != QJsonParseError::NoError)
				return QStringLiteral("[Failed to parse Claude response: %1. Please check if response_type=claude is the correct format for this endpoint.]").arg(error.errorString());
			const QJsonValue content = doc.object().value(QStringLiteral("content"));
			if (!content.isArray())
				return QStringLiteral("[Error: No valid 'content' array found in Claude format response]");
			QString reply;
			for (const QJsonValue& part : content.toArray())
				if (part.toObject().value(QStringLiteral("type")).toString() == QStringLiteral("text"))
					reply += part.toObject().value(QStringLiteral("text")).toString();
			return reply.isEmpty() ? QStringLiteral("[Error: No text content found in Claude response]") : processThinkingSections(reply);
		}
		if (type == QStringLiteral("simple"))
		{
			if (error.error != QJsonParseError::NoError)
				return QStringLiteral("[Failed to parse simple response: %1. Please check if response_type=simple is the correct format for this endpoint.]").arg(error.errorString());
			const QJsonObject o = doc.object();
			for (const char* key : { "text", "completion", "output", "generated_text" })
				if (o.contains(QLatin1String(key)))
					return processThinkingSections(o.value(QLatin1String(key)).toString());
			return QStringLiteral("[Error: No recognized field found in simple format response. Expected 'text', 'completion', 'output', or 'generated_text'.]");
		}
		if (error.error != QJsonParseError::NoError)
			return QStringLiteral("[Failed to parse OpenAI response: %1. Please check endpoint configuration and response_type setting.]").arg(error.errorString());
		const QJsonArray choices = doc.object().value(QStringLiteral("choices")).toArray();
		if (choices.isEmpty())
			return QStringLiteral("[Error: No valid 'choices' array or 'content' field found in OpenAI format response]");
		return processThinkingSections(choices.first().toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toString());
	}

	// one line of a streamed answer (StreamParser.cpp): OpenAI's and Claude's SSE "data:" lines, Ollama's JSON lines
	QString streamedContent(const QByteArray& rawLine)
	{
		QByteArray line = rawLine.trimmed();
		if (line.startsWith("data:"))
			line = line.mid(5).trimmed();
		if (line.isEmpty() || line.contains("[DONE]") || line.startsWith("event:") || line.startsWith(':'))
			return {};
		const QJsonObject j = QJsonDocument::fromJson(line).object();
		const QJsonArray choices = j.value(QStringLiteral("choices")).toArray();
		if (!choices.isEmpty())
			return choices.first().toObject().value(QStringLiteral("delta")).toObject().value(QStringLiteral("content")).toString();
		if (j.contains(QStringLiteral("response")))
			return j.value(QStringLiteral("response")).toString();
		if (j.value(QStringLiteral("type")).toString() == QStringLiteral("content_block_delta"))
			return j.value(QStringLiteral("delta")).toObject().value(QStringLiteral("text")).toString();
		return {};
	}

	QString apiErrorMessage(const QByteArray& response)
	{
		const QJsonValue message = QJsonDocument::fromJson(response).object().value(QStringLiteral("error")).toObject().value(QStringLiteral("message"));
		return message.isString() ? QStringLiteral("API Error: ") + message.toString() : QString();
	}

	// ---- the editor (EditorInterface.cpp)
	QByteArray eolString()
	{
		switch (host().sci(SCI_GETEOLMODE))
		{
			case SC_EOL_CRLF: return "\r\n";
			case SC_EOL_CR: return "\r";
			default: return "\n";
		}
	}

	QByteArray selectedText()
	{
		const Sci_Position start = host().sci(SCI_GETSELECTIONSTART);
		const Sci_Position end = host().sci(SCI_GETSELECTIONEND);
		if (end <= start)
			return {};
		QByteArray text(end - start, '\0');
		Sci_TextRangeFull tr{ { start, end }, text.data() };
		host().sci(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
		return text;
	}

	void replaceSel(const QByteArray& text)
	{
		host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(text.constData()));
	}

	// ---- the loader (LoaderDlg): a spinner, the seconds waited, Cancel
	class LoaderDialog : public QDialog
	{
	public:
		explicit LoaderDialog(QWidget* parent) : QDialog(parent)
		{
			setObjectName(QStringLiteral("NppOpenAILoader"));
			setWindowTitle(QStringLiteral("NppOpenAI"));
			setWindowModality(Qt::ApplicationModal);
			auto* layout = new QVBoxLayout(this);
			_model = new QLabel(QStringLiteral("Please wait for OpenAI's response"), this);
			_model->setObjectName(QStringLiteral("loaderModel"));
			_spinner = new QLabel(QStringLiteral("|"), this);
			_spinner->setObjectName(QStringLiteral("loaderSpinner"));
			QFont font(QStringLiteral("monospace"));
			font.setStyleHint(QFont::Monospace);
			font.setBold(true);
			font.setPointSize(20);
			_spinner->setFont(font);
			_estimate = new QLabel(QStringLiteral("Waiting..."), this);
			_estimate->setObjectName(QStringLiteral("loaderEstimate"));
			for (QLabel* l : { _model, _spinner, _estimate })
			{
				l->setAlignment(Qt::AlignCenter);
				layout->addWidget(l);
			}
			auto* cancel = new QPushButton(QStringLiteral("Cancel"), this);
			cancel->setObjectName(QStringLiteral("cancelButton"));
			auto* row = new QHBoxLayout;
			row->addStretch();
			row->addWidget(cancel);
			row->addStretch();
			layout->addLayout(row);
			connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
			connect(&_animation, &QTimer::timeout, this, [this] {
				static const char* const chars[] = { "|", "/", "-", "\\" };
				_spin = (_spin + 1) % 4;
				_spinner->setText(QString::fromLatin1(chars[_spin]));
			});
			connect(&_seconds, &QTimer::timeout, this, [this] { showElapsed(); });
		}

		void start(const QString& model)
		{
			if (!model.isEmpty())
				_model->setText(QStringLiteral("%1 AI model will respond").arg(model));
			_spin = 0;
			_spinner->setText(QStringLiteral("|"));
			_elapsed.start();
			showElapsed();
			_animation.start(150);
			_seconds.start(1000);
			show();
			raise();
		}

		void stop()
		{
			_animation.stop();
			_seconds.stop();
			hide();
		}

	private:
		void showElapsed()
		{
			_estimate->setText(QStringLiteral("Waiting for %1 seconds...").arg(_elapsed.elapsed() / 1000));
		}

		QLabel* _model;
		QLabel* _spinner;
		QLabel* _estimate;
		QTimer _animation;
		QTimer _seconds;
		QElapsedTimer _elapsed;
		int _spin = 0;
	};

	QPointer<LoaderDialog> loader;

	QNetworkAccessManager* network()
	{
		static QNetworkAccessManager* n = new QNetworkAccessManager(qApp);
		return n;
	}

	// ---- askChatGPT: one request at a time
	struct Ask
	{
		QPointer<QNetworkReply> reply;
		QNetworkRequest request;
		QByteArray body;
		QByteArray response;
		QByteArray lineBuffer;
		QString url;
		QString type;
		bool streaming = false;
		bool delivered = false;
		bool cancelled = false;
		bool undoOpen = false;
		int attempt = 0;
		NppHandle editor = nullptr;
		QElapsedTimer started;
	};
	Ask* current = nullptr;

	const int retryCodes[] = { 408, 425, 429, 500, 502, 503, 504, 520, 521, 522, 524, 529 };
	constexpr int maxAttempts = 3;

	LRESULT sciOn(NppHandle editor, UINT msg, WPARAM w = 0, LPARAM l = 0)
	{
		return host().data()._sciSend(editor, msg, w, l);
	}

	void finish(bool ok, const QString& error)
	{
		Ask* ask = current;
		current = nullptr;
		if (ask->undoOpen)
			sciOn(ask->editor, SCI_ENDUNDOACTION);
		if (loader)
			loader->stop();
		if (ok)
			setStatus(QStringLiteral("API call completed in %1 seconds").arg(ask->started.elapsed() / 1000.0, 0, 'f', 1));
		else if (!ask->cancelled && !error.isEmpty())
			errorBox(error);
		delete ask;
	}

	void insertStreamed(Ask* ask, const QString& text)
	{
		if (text.isEmpty())
			return;
		ask->delivered = true;
		const QByteArray utf8 = text.toUtf8();
		sciOn(ask->editor, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(utf8.constData()));
	}

	void takeStreamedLines(Ask* ask, bool all)
	{
		qsizetype nl;
		while ((nl = ask->lineBuffer.indexOf('\n')) >= 0)
		{
			const QByteArray line = ask->lineBuffer.left(nl);
			ask->lineBuffer.remove(0, nl + 1);
			insertStreamed(ask, streamedContent(line));
		}
		if (all && !ask->lineBuffer.isEmpty())
		{
			insertStreamed(ask, streamedContent(ask->lineBuffer));
			ask->lineBuffer.clear();
		}
	}

	int httpStatus(QNetworkReply* reply)
	{
		return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	}

	bool retryableStatus(QNetworkReply* reply, double* retryAfter)
	{
		const int code = httpStatus(reply);
		*retryAfter = -1;
		if (reply->hasRawHeader("Retry-After"))
			*retryAfter = reply->rawHeader("Retry-After").trimmed().toDouble();
		for (int c : retryCodes)
			if (c == code)
				return *retryAfter <= 10.0;
		return false;
	}

	void sendAttempt();

	void attemptFinished(QNetworkReply* reply)
	{
		Ask* ask = current;
		if (!ask || reply != ask->reply)
			return;
		reply->deleteLater();
		if (ask->cancelled)
		{
			finish(false, {});
			return;
		}
		const int code = httpStatus(reply);
		const QNetworkReply::NetworkError netError = reply->error();
		const bool transport = code == 0
			&& (netError == QNetworkReply::RemoteHostClosedError || netError == QNetworkReply::TemporaryNetworkFailureError
				|| netError == QNetworkReply::ProxyConnectionClosedError || netError == QNetworkReply::UnknownNetworkError);
		double retryAfter = -1;
		const bool retryable = transport || (code != 0 && retryableStatus(reply, &retryAfter));
		if (retryable && ask->attempt < maxAttempts && !ask->delivered)
		{
			double delay = 500.0;
			for (int i = 1; i < ask->attempt; ++i)
				delay *= 2.0;
			delay = std::min(delay, 30000.0) * (0.9 + 0.2 * QRandomGenerator::global()->generateDouble());
			if (retryAfter > 0)
				delay = retryAfter * 1000.0;
			if (debugMode)
				setStatus(QStringLiteral("Request failed, retrying (attempt %1 of %2)...").arg(ask->attempt + 1).arg(maxAttempts));
			QTimer::singleShot(static_cast<int>(delay), qApp, [ask] {
				if (current == ask && !ask->cancelled)
					sendAttempt();
				else if (current == ask)
					finish(false, {});
			});
			return;
		}
		if (debugMode)
			setStatus(QStringLiteral("HTTP %1, network error %2").arg(code).arg(static_cast<int>(netError)));
		const bool ok = netError == QNetworkReply::NoError && code >= 200 && code < 300;
		if (!ok)
		{
			const QString apiError = apiErrorMessage(ask->response);
			finish(false, apiError.isEmpty() ? ask->url + QStringLiteral(": Request failed") : apiError);
			return;
		}
		if (ask->streaming)
		{
			takeStreamedLines(ask, true);
			finish(true, {});
			return;
		}
		const QString extracted = parseResponse(ask->type, ask->response);
		if (extracted.isEmpty())
		{
			finish(false, QStringLiteral("Failed to parse API response"));
			return;
		}
		if (isKeepQuestion)
		{
			const Sci_Position selEnd = sciOn(ask->editor, SCI_GETSELECTIONEND);
			sciOn(ask->editor, SCI_SETSEL, selEnd, selEnd);
			const QByteArray eol = eolString();
			const QByteArray text = (ask->type == QStringLiteral("ollama") ? eol : eol + eol) + extracted.toUtf8();
			sciOn(ask->editor, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(text.constData()));
		}
		else
		{
			const QByteArray text = extracted.toUtf8();
			sciOn(ask->editor, SCI_SETTARGETSTART, sciOn(ask->editor, SCI_GETSELECTIONSTART));
			sciOn(ask->editor, SCI_SETTARGETEND, sciOn(ask->editor, SCI_GETSELECTIONEND));
			sciOn(ask->editor, SCI_REPLACETARGET, text.size(), reinterpret_cast<LPARAM>(text.constData()));
		}
		finish(true, {});
	}

	void sendAttempt()
	{
		Ask* ask = current;
		ask->attempt++;
		ask->response.clear();
		ask->lineBuffer.clear();
		QNetworkReply* reply = network()->post(ask->request, ask->body);
		ask->reply = reply;
		QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
			Ask* a = current;
			if (!a || a->reply != reply)
				return;
			const QByteArray data = reply->readAll();
			const int code = httpStatus(reply);
			if (!a->streaming || code < 200 || code >= 300)
			{
				a->response += data;
				return;
			}
			if (a->type == QStringLiteral("simple"))
			{
				// upstream: a short chunk that is not JSON goes in as it is
				if (const QString content = streamedContent(data); !content.isEmpty())
					insertStreamed(a, content);
				else if (data.size() < 100 && !data.startsWith("data: [DONE]"))
					insertStreamed(a, QString::fromUtf8(data));
				return;
			}
			a->lineBuffer += data;
			takeStreamedLines(a, false);
		});
		QObject::connect(reply, &QNetworkReply::finished, reply, [reply] { attemptFinished(reply); });
	}

	void askChatGPT()
	{
		if (current)
			return;
		const QByteArray selected = selectedText();
		if (selected.isEmpty())
		{
			errorBox(QStringLiteral("No text selected."));
			return;
		}
		bool multiple = false;
		QString system = systemPrompt(&multiple);
		if (multiple)
		{
			std::vector<Prompt> prompts;
			parseInstructionsFile(instructionsFilePath, prompts);
			if (prompts.size() > 1)
			{
				const int index = choosePrompt(prompts, lastUsedPromptIndex);
				if (index == -1)
					return;
				lastUsedPromptIndex = index;
				system = prompts[index].content;
			}
			else
				system = config.instructions;
		}

		auto* ask = new Ask;
		ask->started.start();
		ask->editor = host().currentView();
		ask->type = config.responseType;
		ask->url = config.apiUrl;
		ask->streaming = config.streaming == QStringLiteral("1");
		Options options;
		options.model = config.model;
		options.temperature = config.temperature.toDouble();
		options.maxTokens = config.maxTokens.toInt();
		options.topP = config.topP.toDouble();
		options.frequencyPenalty = config.frequencyPenalty.toDouble();
		options.presencePenalty = config.presencePenalty.toDouble();
		options.keepAlive = config.keepAlive;
		options.streaming = ask->streaming;
		ask->body = formatRequest(ask->type, QString::fromUtf8(selected), system, options);

		QNetworkRequest& request = ask->request;
		request.setUrl(QUrl(ask->url));
		request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
		if (ask->type == QStringLiteral("claude"))
		{
			request.setRawHeader("x-api-key", config.secretKey.toUtf8());
			request.setRawHeader("anthropic-version", "2023-06-01");
		}
		else
			request.setRawHeader("Authorization", "Bearer " + config.secretKey.toUtf8());
		if (ask->streaming && (ask->type == QStringLiteral("openai") || ask->type == QStringLiteral("ollama")))
			request.setRawHeader("Accept", "text/event-stream");
		if (!config.proxyUrl.isEmpty() && config.proxyUrl != QStringLiteral("0"))
		{
			const QUrl proxy = QUrl::fromUserInput(config.proxyUrl);
			network()->setProxy(QNetworkProxy(proxy.scheme().startsWith(QStringLiteral("socks")) ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy,
				proxy.host(), static_cast<quint16>(proxy.port(proxy.scheme().startsWith(QStringLiteral("socks")) ? 1080 : 8080)),
				proxy.userName(), proxy.password()));
		}
		else
			network()->setProxy(QNetworkProxy::NoProxy);

		if (!loader)
		{
			loader = new LoaderDialog(mainWindow());
			QObject::connect(loader, &QDialog::rejected, loader, [] {
				if (current)
				{
					current->cancelled = true;
					if (current->reply)
						current->reply->abort();
				}
			});
		}
		current = ask;
		loader->start(config.model);

		if (ask->streaming)
		{
			if (debugMode)
				setStatus(QStringLiteral("Streaming enabled, URL: ") + ask->url);
			// prepareForStreamingResponse, in the undo action (upstream began it after)
			host().sci(SCI_BEGINUNDOACTION);
			ask->undoOpen = true;
			if (isKeepQuestion)
			{
				const Sci_Position selEnd = host().sci(SCI_GETSELECTIONEND);
				host().sci(SCI_SETSEL, selEnd, selEnd);
				const QByteArray eol = eolString();
				replaceSel(ask->type == QStringLiteral("ollama") ? eol : eol + eol);
			}
			else
			{
				const Sci_Position selStart = host().sci(SCI_GETSELECTIONSTART);
				host().sci(SCI_SETTARGETSTART, selStart);
				host().sci(SCI_SETTARGETEND, host().sci(SCI_GETSELECTIONEND));
				host().sci(SCI_REPLACETARGET, 0, reinterpret_cast<LPARAM>(""));
				host().sci(SCI_SETSEL, selStart, selStart);
			}
		}
		sendAttempt();
	}

	// ---- the menu commands
	QAction* menuAction(int index)
	{
		QWidget* window = mainWindow();
		if (!window)
			return nullptr;
		for (QAction* a : window->findChildren<QAction*>())
			if (a->data().toInt() == funcItem[index]._cmdID && !a->menu())
				return a;
		return nullptr;
	}

	void updateChatSettings(bool writeToFile = false)
	{
		const QString text = (!chatSettingIsChat || !chatSettingChatLimit) ? QStringLiteral("&Chat: off")
																			: QStringLiteral("&Chat limit: %1").arg(chatSettingChatLimit);
		if (QAction* a = menuAction(CmdChatSettings))
			a->setText(text);
		if (writeToFile)
		{
			Ini ini(iniFilePath);
			ini.set(QStringLiteral("PLUGIN"), QStringLiteral("is_chat"), chatSettingIsChat ? QStringLiteral("1") : QStringLiteral("0"));
			ini.set(QStringLiteral("PLUGIN"), QStringLiteral("chat_limit"), QString::number(chatSettingChatLimit));
			ini.save();
		}
	}

	void openConfig()
	{
		if (!QFileInfo::exists(iniFilePath))
			writeDefaultConfig();
		const std::wstring path = iniFilePath.toStdWString();
		host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.c_str()));
	}

	void openInstructions()
	{
		if (!QFileInfo::exists(instructionsFilePath))
		{
			QFile f(instructionsFilePath);
			if (!f.open(QIODevice::WriteOnly))
				return;
		}
		const std::wstring path = instructionsFilePath.toStdWString();
		host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.c_str()));
	}

	void loadConfigWithoutPluginSettings()
	{
		if (!isLoadConfigAlertShown)
		{
			nplx::messageBox("NppOpenAI: No manual loading required", "When saving configuration and instruction files, the settings are loaded automatically.");
			isLoadConfigAlertShown = true;
		}
		loadConfig(false);
	}

	void keepQuestionToggler()
	{
		isKeepQuestion = !isKeepQuestion;
		host().npp(NPPM_SETMENUITEMCHECK, funcItem[CmdKeepQuestion]._cmdID, isKeepQuestion);
	}

	void openChatSettingsDlg()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("NppOpenAIChatSettings"));
		dlg.setWindowTitle(QStringLiteral("NppOpenAI Chat Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* useChat = new QCheckBox(QStringLiteral("Use chat"), &dlg);
		useChat->setObjectName(QStringLiteral("useChat"));
		useChat->setChecked(chatSettingIsChat);
		layout->addWidget(useChat);
		auto* row = new QHBoxLayout;
		auto* limitLabel = new QLabel(QStringLiteral("Chat (history) limit:"), &dlg);
		auto* limit = new QSpinBox(&dlg);
		limit->setObjectName(QStringLiteral("chatLimit"));
		limit->setRange(1, udMaxVal);
		limit->setValue(chatSettingChatLimit <= 0 ? 1 : std::min(chatSettingChatLimit, udMaxVal));
		row->addWidget(limitLabel);
		row->addWidget(limit);
		row->addStretch();
		layout->addLayout(row);
		auto* info = new QLabel(QStringLiteral("To chat, you must send the conversation history with each message. To avoid excessive token usage, "
											   "the number of messages is limited. When the limit is reached, you can increase this limit or start a new "
											   "conversation.\nRecommended limit: 1-30"),
			&dlg);
		info->setWordWrap(true);
		layout->addWidget(info);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		auto enable = [=] {
			for (QWidget* w : { static_cast<QWidget*>(limit), static_cast<QWidget*>(limitLabel), static_cast<QWidget*>(info) })
				w->setEnabled(useChat->isChecked());
		};
		QObject::connect(useChat, &QCheckBox::toggled, &dlg, enable);
		enable();
		useChat->setFocus();
		if (dlg.exec() != QDialog::Accepted)
			return;
		chatSettingChatLimit = limit->value();
		chatSettingIsChat = useChat->isChecked();
		updateChatSettings(true);
	}

	void openAboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, QStringLiteral("OpenAI (aka. ChatGPT) plugin.\nThis plugin uses Qt %1 networking and JSON\nThank you to the contributors for their support!\n- Andrea Tomassi\n- chcg\n- Gitoffthelawn").arg(QLatin1String(qVersion())).toStdString());
	}

	void toggleDebugMode()
	{
		debugMode = !debugMode;
		host().npp(NPPM_SETMENUITEMCHECK, funcItem[CmdDebug]._cmdID, debugMode);
		setStatus(debugMode ? QStringLiteral("NppOpenAI debug mode enabled") : QStringLiteral("NppOpenAI debug mode disabled"));
	}

	void pluginCleanUp()
	{
		Ini ini(iniFilePath);
		ini.set(QStringLiteral("PLUGIN"), QStringLiteral("keep_question"), isKeepQuestion ? QStringLiteral("1") : QStringLiteral("0"));
		ini.set(QStringLiteral("PLUGIN"), QStringLiteral("is_chat"), chatSettingIsChat ? QStringLiteral("1") : QStringLiteral("0"));
		ini.set(QStringLiteral("PLUGIN"), QStringLiteral("chat_limit"), QString::number(chatSettingChatLimit));
		ini.save();
	}

	std::string pluginDir()
	{
		Dl_info i{};
		dladdr(reinterpret_cast<void*>(&pluginDir), &i);
		const std::string so = i.dli_fname ? i.dli_fname : "";
		return so.substr(0, so.rfind('/'));
	}

	void commandMenuInit()
	{
		std::wstring dir(4096, L'\0');
		host().npp(NPPM_GETPLUGINSCONFIGDIR, dir.size(), reinterpret_cast<LPARAM>(dir.data()));
		dir.resize(std::wcslen(dir.c_str()));
		const QString configDir = QString::fromStdWString(dir);
		QDir().mkpath(configDir);
		iniFilePath = configDir + QStringLiteral("/NppOpenAI.ini");
		instructionsFilePath = configDir + QStringLiteral("/NppOpenAI_instructions");
		loadConfig(true, true);

		auto set = [](int index, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* key, bool check) {
			nplx::setItemName(funcItem[index], name);
			funcItem[index]._pFunc = fn;
			funcItem[index]._pShKey = key;
			funcItem[index]._init2Check = check;
		};
		set(CmdAsk, "Ask &OpenAI", askChatGPT, &askKey, false);
		set(CmdEditConfig, "&Edit Config", openConfig, nullptr, false);
		set(CmdEditInstructions, "Edit &Instructions", openInstructions, nullptr, false);
		set(CmdLoadConfig, "&Load Config", loadConfigWithoutPluginSettings, nullptr, false);
		set(CmdKeepQuestion, "&Keep my question", keepQuestionToggler, nullptr, isKeepQuestion);
		set(CmdChatSettings, "NppOpenAI &Chat Settings", openChatSettingsDlg, nullptr, false);
		set(CmdAbout, "&About", openAboutDlg, nullptr, false);
		set(CmdDebug, "&Toggle Debug Mode", toggleDebugMode, nullptr, debugMode);
	}

	bool initialized = false;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_TBMODIFICATION:
			{
				static const std::string icon = pluginDir() + "/toolbar_icon_chat_32x32.ico";
				static const std::string iconDark = pluginDir() + "/toolbar_icon_chat_32x32_dm.ico";
				toolbarIconsWithDarkMode tb{ nullptr, icon.c_str(), iconDark.c_str() };
				host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(funcItem[CmdChatSettings]._cmdID), reinterpret_cast<LPARAM>(&tb));
				break;
			}
			case NPPN_READY:
				updateChatSettings();
				break;
			case NPPN_FILESAVED:
			{
				std::wstring path(4096, L'\0');
				host().npp(NPPM_GETFULLPATHFROMBUFFERID, n->nmhdr.idFrom, reinterpret_cast<LPARAM>(path.data()));
				path.resize(std::wcslen(path.c_str()));
				const QString saved = QString::fromStdWString(path);
				if (saved == instructionsFilePath || saved == iniFilePath)
					loadConfig(false);
				break;
			}
			case NPPN_SHUTDOWN:
				if (current && current->reply)
				{
					current->cancelled = true;
					current->reply->abort();
				}
				pluginCleanUp();
				delete loader.data();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	host().setInfo(data);
	if (!initialized)
	{
		initialized = true;
		commandMenuInit();
	}
}
NPLX_PLUGIN_EXPORT const char* getName() { return "NppOpenAI"; }
NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = CmdCount;
	return funcItem;
}
NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n) { notify(n); }
NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT m, WPARAM w, LPARAM l) { return message(m, w, l); }
