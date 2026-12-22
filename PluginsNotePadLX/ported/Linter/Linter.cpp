// Notepad++ Linter (https://github.com/deadem/notepad-pp-linter), Copyright (c) 2016 Vladimir Soshkin. MIT License
// (LICENSE).
//
// NPLX: Linter 0.1.0.0 for NotePadLX (Linux), its plugin.cpp, linter.cpp, file.cpp, encoding.cpp and XmlParser.cpp
// rewritten on the plugin kit and Qt (QProcess, QXmlStreamReader) with the same behaviour: <config>/linter.xml lists
// <linter extension=".js" command="eslint --format checkstyle" [stdin="1"]/> and an optional <style color="RRGGBB"
// alpha="0..255"/>; 300 ms after a change or a tab switch every linter of the document's extension runs (in the
// document's folder, the document written beside it as <name>.temp.linter.file.tmp and its path appended to the command,
// or the text on stdin when every linter of the extension takes stdin), the checkstyle <error line column message/> of
// its output are boxed in the editor, and the message of the error at the caret goes to the status bar. "Edit config"
// opens linter.xml (an example is written first when there is none). The command line is split like a shell's, without
// a shell.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QXmlStreamReader>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	// upstream: INDIC_CONTAINER + 2 (SCE_SQUIGGLE_UNDERLINE_RED); NPLX: reserved with NPPM_ALLOCATEINDICATOR at start-up, so that
	// it is not one another plugin was given
	int INDICATOR = INDIC_CONTAINER + 2;

	// ---- XmlParser.cpp
	struct LinterDef
	{
		QString extension, command;
		bool useStdin = false;
	};
	struct Settings
	{
		int alpha = -1;
		int color = -1; // BGR, as Scintilla takes it
		std::vector<LinterDef> linters;
	} g_settings;

	struct Error
	{
		int line = 0, column = 0;
		QString message;
	};

	QString configPath() { return QString::fromStdString(nplx::host().pluginsConfigDir()) + QStringLiteral("/linter.xml"); }

	// throws the status bar message
	Settings readLinters(const QString& path)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			throw QStringLiteral("Linter: linter.xml load error. Check file format.");
		Settings s;
		QXmlStreamReader xml(&f);
		bool styleSeen = false;
		while (!xml.atEnd())
		{
			if (xml.readNext() != QXmlStreamReader::StartElement)
				continue;
			const QXmlStreamAttributes a = xml.attributes();
			if (xml.name() == QLatin1String("style") && !styleSeen)
			{
				styleSeen = true;
				bool ok = false;
				if (a.hasAttribute(QLatin1String("alpha")))
				{
					const int v = a.value(QLatin1String("alpha")).toInt(&ok);
					if (ok)
						s.alpha = v;
				}
				if (a.hasAttribute(QLatin1String("color")))
				{
					const unsigned rgb = a.value(QLatin1String("color")).toUInt(&ok, 16);
					s.color = static_cast<int>(((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF));
				}
			}
			else if (xml.name() == QLatin1String("linter"))
			{
				LinterDef l;
				l.extension = a.value(QLatin1String("extension")).toString();
				l.command = a.value(QLatin1String("command")).toString();
				const QString in = a.value(QLatin1String("stdin")).toString().trimmed().toLower();
				l.useStdin = a.hasAttribute(QLatin1String("stdin")) && in != QLatin1String("0") && in != QLatin1String("false");
				s.linters.push_back(l);
			}
		}
		if (xml.hasError())
			throw QStringLiteral("Linter: linter.xml load error. Check file format.");
		return s;
	}

	std::vector<Error> readErrors(const QByteArray& output)
	{
		std::vector<Error> errors;
		QXmlStreamReader xml(output);
		while (!xml.atEnd())
		{
			if (xml.readNext() != QXmlStreamReader::StartElement || xml.name() != QLatin1String("error"))
				continue;
			const QXmlStreamAttributes a = xml.attributes();
			Error e;
			e.line = a.value(QLatin1String("line")).toInt();
			e.column = a.value(QLatin1String("column")).toInt();
			e.message = a.value(QLatin1String("message")).toString();
			errors.push_back(e);
		}
		if (xml.hasError()) // not XML (empty output included), as upstream's loadXML
			throw QStringLiteral("Linter: Invalid output format. Only checkstyle-compatible output allowed.");
		return errors;
	}

	// encoding.cpp: the byte offset in a line after `chars` characters (a linter's column - 1). NPLX: counted over whole
	// UTF-8 sequences; upstream's loop stopped one character short after a multi-byte character.
	int utfOffset(const std::string& utf8, int chars)
	{
		size_t i = 0;
		while (chars > 0 && i < utf8.size() && utf8[i] != '\r' && utf8[i] != '\n')
		{
			++i;
			while (i < utf8.size() && (static_cast<unsigned char>(utf8[i]) & 0xC0) == 0x80)
				++i;
			--chars;
		}
		return static_cast<int>(i);
	}

	// ---- the editor
	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }

	std::vector<Error> g_errors;
	std::map<Sci_Position, QString> g_errorText;
	bool g_ready = false, g_changed = true, g_bufferChanged = false, g_statusShown = false;

	void showError(Sci_Position start, Sci_Position end, bool on)
	{
		const LRESULT old = sci(SCI_GETINDICATORCURRENT);
		sci(SCI_SETINDICATORCURRENT, INDICATOR);
		if (on)
			sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(start), end - start);
		else
			sci(SCI_INDICATORCLEARRANGE, static_cast<WPARAM>(start), end - start);
		sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(old));
	}

	void clearErrors()
	{
		showError(0, sci(SCI_GETLENGTH), false);
		sci(SCI_ANNOTATIONCLEARALL);
	}

	void initErrors()
	{
		sci(SCI_INDICSETSTYLE, INDICATOR, INDIC_BOX);
		sci(SCI_INDICSETFORE, INDICATOR, 0x0000ff);
		if (!g_settings.linters.empty() && (g_settings.alpha != -1 || g_settings.color != -1))
		{
			sci(SCI_INDICSETSTYLE, INDICATOR, INDIC_ROUNDBOX);
			if (g_settings.alpha != -1)
				sci(SCI_INDICSETALPHA, INDICATOR, g_settings.alpha);
			if (g_settings.color != -1)
				sci(SCI_INDICSETFORE, INDICATOR, g_settings.color);
		}
	}

	void status(const QString& message)
	{
		nplx::host().setStatus(message.toStdString());
		g_statusShown = !message.isEmpty();
	}

	// NPLX: the text upstream leaves in the status bar (" - ", again at every move of the caret) is replaced by the language
	void showLanguage()
	{
		int type = 0;
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&type));
		char text[512] = {};
		nplx::host().npp(NPPM_GETLANGUAGEDESC_UTF8, static_cast<WPARAM>(type), reinterpret_cast<LPARAM>(text));
		nplx::host().setStatus(text);
	}

	// the message of the error at the caret, in the status bar
	void showTooltip(const QString& message = QString())
	{
		const auto it = g_errorText.find(sci(SCI_GETCURRENTPOS));
		if (it != g_errorText.end())
			status(QStringLiteral(" - ") + it->second);
		else if (!message.isEmpty())
			status(message);
		else if (g_statusShown)
		{
			g_statusShown = false;
			showLanguage();
		}
	}

	void drawBoxes()
	{
		clearErrors();
		g_errorText.clear();
		if (!g_errors.empty())
			initErrors();
		for (const Error& e : g_errors)
		{
			const Sci_Position line = e.line - 1;
			if (line < 0 || line >= sci(SCI_GETLINECOUNT))
				continue;
			const Sci_Position lineStart = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
			const std::string text = nplx::host().textRange(lineStart, lineStart + sci(SCI_LINELENGTH, static_cast<WPARAM>(line)));
			const Sci_Position pos = lineStart + utfOffset(text, e.column - 1);
			g_errorText[pos] = e.message;
			showError(pos, pos + 1, true);
		}
	}

	QString extPart(const QString& path)
	{
		const QString name = QFileInfo(path).fileName();
		const int dot = name.lastIndexOf(QLatin1Char('.'));
		return dot < 0 ? QString() : name.mid(dot);
	}

	// ---- one run: the linters of the extension, one after another (linter.cpp AsyncCheck, file.cpp)
	struct Run
	{
		std::vector<std::pair<QString, bool>> commands;
		size_t next = 0;
		QByteArray text;
		QString dir, tempFile;
		std::vector<Error> errors;
		QString failure;
	};
	std::unique_ptr<Run> g_run;
	QPointer<QProcess> g_proc;

	void check();

	void finishRun()
	{
		std::unique_ptr<Run> r = std::move(g_run);
		if (!r->tempFile.isEmpty())
			QFile::remove(r->tempFile);
		if (!r->failure.isEmpty())
			showTooltip(r->failure);
		if (!g_bufferChanged)
		{
			g_errors = std::move(r->errors);
			drawBoxes();
		}
		else
			g_changed = true;
		g_bufferChanged = false;
		check();
	}

	void runNext()
	{
		Run& r = *g_run;
		if (r.next >= r.commands.size())
		{
			finishRun();
			return;
		}
		const auto& [command, stdinToo] = r.commands[r.next++];
		QStringList args = QProcess::splitCommand(command);
		if (!r.tempFile.isEmpty())
			args << r.tempFile;
		if (args.isEmpty())
		{
			runNext();
			return;
		}
		const QString program = args.takeFirst();
		auto* proc = new QProcess(qApp);
		g_proc = proc;
		proc->setWorkingDirectory(r.dir);
		QObject::connect(proc, &QProcess::finished, proc, [proc] {
			proc->deleteLater();
			if (!g_run)
				return;
			try
			{
				const std::vector<Error> found = readErrors(proc->readAllStandardOutput());
				g_run->errors.insert(g_run->errors.end(), found.begin(), found.end());
			}
			catch (const QString& e)
			{
				g_run->failure = e;
			}
			runNext();
		});
		QObject::connect(proc, &QProcess::errorOccurred, proc, [proc, command](QProcess::ProcessError e) {
			if (e != QProcess::FailedToStart || !g_run)
				return;
			proc->deleteLater();
			g_run->failure = QStringLiteral("Can't execute command: ") + command;
			runNext();
		});
		proc->start(program, args);
		if (stdinToo)
			proc->write(r.text);
		proc->closeWriteChannel();
	}

	void startRun()
	{
		const nplx::Host& h = nplx::host();
		const QString path = QString::fromStdString(h.currentPath());
		const QString ext = extPart(path);
		auto r = std::make_unique<Run>();
		bool useStdin = true;
		for (const LinterDef& l : g_settings.linters)
			if (l.extension == ext)
			{
				r->commands.emplace_back(l.command, l.useStdin);
				useStdin = useStdin && l.useStdin;
			}
		g_changed = false;
		if (r->commands.empty())
			return;
		const std::string text = h.text();
		r->text = QByteArray::fromStdString(text);
		const QFileInfo fi(path);
		r->dir = fi.isAbsolute() ? fi.absolutePath() : QDir::homePath();
		if (!useStdin && !text.empty())
		{
			r->tempFile = r->dir + QLatin1Char('/') + fi.fileName() + QStringLiteral(".temp.linter.file.tmp");
			QFile f(r->tempFile);
			if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			{
				showTooltip(QStringLiteral("Linter: can't write ") + r->tempFile);
				return;
			}
			f.write(r->text);
		}
		g_run = std::move(r);
		runNext();
	}

	QTimer* timer()
	{
		static QTimer* t = nullptr;
		if (!t)
		{
			t = new QTimer(qApp);
			t->setSingleShot(true);
			QObject::connect(t, &QTimer::timeout, t, [] {
				if (!g_run && g_ready)
					startRun();
			});
		}
		return t;
	}

	void check()
	{
		if (g_changed && !g_run)
			timer()->start(300);
	}

	void initLinters()
	{
		try
		{
			g_settings = readLinters(configPath());
			if (g_settings.linters.empty())
				showTooltip(QStringLiteral("Linter: Empty linters.xml."));
		}
		catch (const QString& e)
		{
			g_settings = Settings();
			showTooltip(e);
		}
	}

	void editConfig()
	{
		const QString path = configPath();
		if (!QFileInfo(path).exists())
		{
			QDir().mkpath(QFileInfo(path).absolutePath());
			QFile f(path);
			if (f.open(QIODevice::WriteOnly))
				f.write("<?xml version=\"1.0\" encoding=\"utf-8\" ?>\n<NotepadPlus>\n"
						"  <!-- One line per linter; its output must be checkstyle XML. For example:\n"
						"  <linter extension=\".js\" command=\"eslint - -format checkstyle\"/>\n"
						"  <linter stdin=\"1\" extension=\".js\" command=\"eslint - -stdin - -format checkstyle\"/>\n"
						"  <linter extension=\".php\" command=\"phpcs - -report=checkstyle\"/>\n"
						"  (without the spaces in \"- -\": XML comments cannot hold two dashes)\n"
						"  Optional colour of the boxes: <style color=\"0000FF\" alpha=\"100\"/>\n"
						"  The linters are read again when NotePadLX starts. -->\n</NotepadPlus>\n");
		}
		const std::string p = path.toStdString();
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
	}

	FuncItem funcItem[1];

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Edit config");
			funcItem[0]._pFunc = editConfig;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
			{
				int id = -1;
				if (nplx::host().npp(NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&id)) && id >= 0)
					INDICATOR = id;
				initLinters();
				initErrors();
				g_ready = true;
				g_changed = true;
				check();
				return;
			}
			case NPPN_SHUTDOWN:
				g_ready = false;
				g_run.reset();
				if (g_proc)
				{
					g_proc->kill();
					g_proc->waitForFinished(1000);
				}
				return;
			default:
				break;
		}
		if (!g_ready)
			return;
		switch (n->nmhdr.code)
		{
			case NPPN_BUFFERACTIVATED:
				g_statusShown = false; // the application has written the language
				g_changed = true;
				g_bufferChanged = g_run != nullptr;
				check();
				break;
			case SCN_MODIFIED:
				if (n->modificationType & (SC_MOD_DELETETEXT | SC_MOD_INSERTTEXT))
				{
					g_changed = true;
					check();
				}
				break;
			case SCN_UPDATEUI:
				showTooltip();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Linter", funcItem, 1, notify, message)

// for the tests: the indicator of the boxes
NPLX_PLUGIN_EXPORT int nplxLinterIndicator() { return INDICATOR; }

// for the tests: read linter.xml again
NPLX_PLUGIN_EXPORT void nplxLinterReload()
{
	initLinters();
	g_changed = true;
	check();
}
