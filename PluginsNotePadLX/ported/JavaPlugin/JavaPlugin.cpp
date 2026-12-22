// NppJavaPlugin (https://github.com/dominikcebula/npp-java-plugin), Copyright (C) Dominik Cebula.
// GNU General Public License version 2 (LICENSE).
//
// NPLX: Java Plugin, rewritten for NotePadLX (Linux) on the plugin kit. Upstream's commands, shortcuts, checks and
// console messages are kept: Compile (Shift+F8) saves the current .java file and runs javac on it in the background,
// at most 60 s, its output in the docked Java Console; Run (Shift+F9) starts "java <Class>" in a terminal window that
// waits for a key at the end (upstream: a command prompt); Compile and Run (Shift+F10); Clear Java Console (Shift+F11);
// Show/Hide Java Console (Shift+F12). javac and java are taken from JAVA_HOME/bin, or else from the PATH (upstream
// requires JAVA_HOME). Without a terminal emulator the program runs in the console, its output shown there.

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QFontDatabase>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTextCharFormat>
#include <QTimer>

#include <functional>
#include <string>

#include "NplxPluginKit.h"
#include "NplxTheme.h"
#include "PluginDockingQt.h"

namespace
{
	enum Cmd { CmdCompile, CmdRun, CmdCompileRun, CmdSep1, CmdClear, CmdConsole, CmdSep2, CmdAbout, CmdCount };
	FuncItem funcItem[CmdCount];
	ShortcutKey keys[5] = { { false, false, true, VK_F8 }, { false, false, true, VK_F9 }, { false, false, true, VK_F10 },
		{ false, false, true, VK_F11 }, { false, false, true, VK_F12 } };
	constexpr int COMPILE_ACTION_TIMEOUT_IN_MILLIS = 60 * 1000;

	// ---- the Java Console (upstream JavaConsole: a rich edit, coloured lines)
	QPointer<QPlainTextEdit> g_console;

	void ensureConsole()
	{
		if (g_console)
			return;
		g_console = new QPlainTextEdit;
		g_console->setObjectName(QStringLiteral("JavaConsole"));
		g_console->setReadOnly(true);
		g_console->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
		static DockedWidgetData data;
		data.hClient = g_console;
		data.pszName = "Java Console";
		data.dlgID = CmdConsole;
		data.uMask = DWS_DF_CONT_BOTTOM;
		data.pszModuleName = "JavaPlugin.so";
		nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
	}

	void showConsole()
	{
		ensureConsole();
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_console.data()));
	}

	enum class Level { Info, Success, Error, Output };

	void log(Level level, const QString& text)
	{
		showConsole();
		QTextCharFormat f;
		switch (level)
		{
			case Level::Success: f.setForeground(nplx::successColor()); break;
			case Level::Error: f.setForeground(nplx::errorColor()); break;
			case Level::Info: f.setForeground(nplx::infoColor()); break;
			case Level::Output: break;
		}
		QTextCursor c(g_console->document());
		c.movePosition(QTextCursor::End);
		if (!g_console->document()->isEmpty())
			c.insertBlock();
		c.insertText(text, f);
		g_console->verticalScrollBar()->setValue(g_console->verticalScrollBar()->maximum());
	}

	// ---- configuration (upstream ConfigurationProvider / Validator)
	struct Configuration
	{
		QString javac, java;
	};

	bool configuration(Configuration& cfg)
	{
		const QString javaHome = qEnvironmentVariable("JAVA_HOME");
		if (!javaHome.isEmpty())
		{
			const QString bin = javaHome + QStringLiteral("/bin");
			if (!QFileInfo(bin).isDir())
			{
				log(Level::Error, QStringLiteral("JAVA_HOME property points to directory that does not contain \"bin\" folder under location \"%1\"").arg(javaHome));
				return false;
			}
			cfg.javac = bin + QStringLiteral("/javac");
			cfg.java = bin + QStringLiteral("/java");
		}
		else
		{
			cfg.javac = QStandardPaths::findExecutable(QStringLiteral("javac"));
			cfg.java = QStandardPaths::findExecutable(QStringLiteral("java"));
		}
		if (cfg.javac.isEmpty() || !QFileInfo(cfg.javac).isExecutable())
		{
			log(Level::Error, QStringLiteral("Expected Java Compiler \"%1\" does not exist. Install a JDK, or set JAVA_HOME.")
								  .arg(cfg.javac.isEmpty() ? QStringLiteral("javac") : cfg.javac));
			return false;
		}
		if (cfg.java.isEmpty() || !QFileInfo(cfg.java).isExecutable())
		{
			log(Level::Error, QStringLiteral("Expected Java Executable \"%1\" does not exist. Install a JDK, or set JAVA_HOME.")
								  .arg(cfg.java.isEmpty() ? QStringLiteral("java") : cfg.java));
			return false;
		}
		return true;
	}

	struct DocumentInfo
	{
		QString path, fileName, directory;
	};

	DocumentInfo currentDocument()
	{
		DocumentInfo d;
		d.path = QString::fromStdString(nplx::host().currentPath());
		const QFileInfo fi(d.path);
		d.fileName = fi.fileName();
		if (fi.isAbsolute() && fi.exists())
			d.directory = fi.absolutePath();
		return d;
	}

	bool validate(const DocumentInfo& doc, const char* action, Configuration& cfg)
	{
		if (!configuration(cfg))
		{
			log(Level::Error, QStringLiteral("Detected invalid configuration, %1 action will not be performed.").arg(QLatin1String(action)));
			return false;
		}
		if (doc.directory.isEmpty())
		{
			log(Level::Error, QStringLiteral("Current File \"%1\" is not saved to disk, %2 will not be performed.").arg(doc.fileName,
				QLatin1String(qstrcmp(action, "compile") == 0 ? "compilation" : "run")));
			return false;
		}
		if (!doc.path.endsWith(QLatin1String(".java"), Qt::CaseInsensitive))
		{
			log(Level::Error, QStringLiteral("Current active file \"%1\" does not have \".java\" extension, only \".java\" files are supported, %2 will not be performed.")
								  .arg(doc.fileName, QLatin1String(qstrcmp(action, "compile") == 0 ? "compilation" : "execution")));
			return false;
		}
		return true;
	}

	QPointer<QProcess> g_compiling;

	void compile(std::function<void()> onSuccess)
	{
		const DocumentInfo doc = currentDocument();
		log(Level::Info, QStringLiteral("Compiling File \"%1\"...").arg(doc.fileName));
		if (g_compiling)
		{
			log(Level::Error, QStringLiteral("A compilation is still running."));
			return;
		}
		Configuration cfg;
		if (!validate(doc, "compile", cfg))
			return;
		nplx::host().npp(NPPM_SAVECURRENTFILE);
		auto* p = new QProcess(qApp);
		g_compiling = p;
		p->setWorkingDirectory(doc.directory);
		p->setProcessChannelMode(QProcess::MergedChannels);
		QObject::connect(p, &QProcess::readyRead, p, [p] {
			const QString out = QString::fromLocal8Bit(p->readAll());
			for (const QString& line : out.split(QLatin1Char('\n')))
				if (!line.trimmed().isEmpty())
					log(Level::Output, line.trimmed().isEmpty() ? QString() : line.chopped(line.endsWith(QLatin1Char('\r')) ? 1 : 0));
		});
		auto* timer = new QTimer(p);
		timer->setSingleShot(true);
		bool* timedOut = new bool(false);
		QObject::connect(timer, &QTimer::timeout, p, [p, timedOut] {
			*timedOut = true;
			p->kill();
		});
		QObject::connect(p, &QProcess::finished, p, [p, doc, onSuccess, timedOut](int exitCode, QProcess::ExitStatus status) {
			p->deleteLater();
			const bool late = *timedOut;
			delete timedOut;
			if (late)
				log(Level::Error, QStringLiteral("Failed to compile file \"%1\", compilation was not finished within timeout = %2").arg(doc.fileName).arg(COMPILE_ACTION_TIMEOUT_IN_MILLIS));
			else if (status != QProcess::NormalExit || exitCode != 0)
				log(Level::Error, QStringLiteral("Failed to compile file \"%1\", exit code = %2").arg(doc.fileName).arg(exitCode));
			else
			{
				log(Level::Success, QStringLiteral("File \"%1\" compiled successfully.").arg(doc.fileName));
				if (onSuccess)
					onSuccess();
			}
		});
		QObject::connect(p, &QProcess::errorOccurred, p, [p](QProcess::ProcessError e) {
			if (e == QProcess::FailedToStart)
			{
				log(Level::Error, QStringLiteral("Failed to start the process, error details: ") + p->errorString());
				p->deleteLater();
			}
		});
		timer->start(COMPILE_ACTION_TIMEOUT_IN_MILLIS);
		p->start(cfg.javac, { doc.path });
	}

	QString shellQuote(const QString& s)
	{
		QString q = s;
		q.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
		return QLatin1Char('\'') + q + QLatin1Char('\'');
	}

	// a terminal emulator and the arguments that make it run a command
	bool terminalFor(QString& program, QStringList& args, const QString& title, const QString& script)
	{
		if (qEnvironmentVariableIsSet("NPLX_JAVA_PLUGIN_NO_TERMINAL"))
			return false;
		struct Term
		{
			const char* name;
			QStringList prefix;
		};
		const Term terms[] = {
			{ "x-terminal-emulator", { QStringLiteral("-T"), title, QStringLiteral("-e") } },
			{ "gnome-terminal", { QStringLiteral("--title"), title, QStringLiteral("--") } },
			{ "konsole", { QStringLiteral("-p"), QStringLiteral("tabtitle=") + title, QStringLiteral("-e") } },
			{ "xfce4-terminal", { QStringLiteral("-T"), title, QStringLiteral("-x") } },
			{ "kitty", { QStringLiteral("--title"), title } },
			{ "alacritty", { QStringLiteral("-t"), title, QStringLiteral("-e") } },
			{ "xterm", { QStringLiteral("-T"), title, QStringLiteral("-e") } },
		};
		for (const Term& t : terms)
		{
			program = QStandardPaths::findExecutable(QString::fromLatin1(t.name));
			if (program.isEmpty())
				continue;
			args = t.prefix;
			args << QStringLiteral("sh") << QStringLiteral("-c") << script;
			return true;
		}
		return false;
	}

	void run()
	{
		const DocumentInfo doc = currentDocument();
		log(Level::Info, QStringLiteral("Running File \"%1\" in a terminal...").arg(doc.fileName));
		Configuration cfg;
		if (!validate(doc, "run", cfg))
			return;
		const QString classFile = doc.directory + QLatin1Char('/') + QFileInfo(doc.path).completeBaseName() + QStringLiteral(".class");
		if (!QFileInfo::exists(classFile))
		{
			log(Level::Error, QStringLiteral("Compiled class file \"%1\" does not exists, Compile Action needs to be executed prior Run Action.").arg(classFile));
			return;
		}
		const QString className = QFileInfo(doc.path).completeBaseName();
		const QString script = shellQuote(cfg.java) + QLatin1Char(' ') + shellQuote(className)
			+ QStringLiteral("; echo; echo 'Program finished execution.'; printf 'Press Enter to close...'; read _");
		QString program;
		QStringList args;
		if (terminalFor(program, args, className, script))
		{
			if (QProcess::startDetached(program, args, doc.directory))
				log(Level::Success, QStringLiteral("Executed java file \"%1\" in a terminal.").arg(classFile));
			else
				log(Level::Error, QStringLiteral("Error occured when trying to execute java file \"%1\", the terminal \"%2\" could not be started.").arg(doc.fileName, program));
			return;
		}
		// no terminal: in the console
		auto* p = new QProcess(qApp);
		p->setWorkingDirectory(doc.directory);
		p->setProcessChannelMode(QProcess::MergedChannels);
		QObject::connect(p, &QProcess::readyRead, p, [p] {
			QString out = QString::fromLocal8Bit(p->readAll());
			if (out.endsWith(QLatin1Char('\n')))
				out.chop(1);
			log(Level::Output, out);
		});
		QObject::connect(p, &QProcess::finished, p, [p, classFile](int exitCode, QProcess::ExitStatus) {
			p->deleteLater();
			log(exitCode == 0 ? Level::Success : Level::Error, QStringLiteral("Program \"%1\" finished execution, exit code = %2.").arg(classFile).arg(exitCode));
		});
		p->start(cfg.java, { className });
		p->closeWriteChannel();
	}

	void compileCmd() { compile(nullptr); }
	void compileAndRun() { compile(run); }
	void clearConsole()
	{
		if (g_console)
			g_console->clear();
	}
	void showHideConsole()
	{
		ensureConsole();
		nplx::host().npp(g_console->isVisible() ? NPPM_DMMHIDE : NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_console.data()));
	}
	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Compile and run Java code directly from the editor.\nGNU General Public License version 2.");
	}

	struct Init
	{
		Init()
		{
			const char* names[CmdCount] = { "Compile", "Run", "Compile and Run", "", "Clear Java Console", "Show/Hide Java Console", "", "About..." };
			PFUNCPLUGINCMD actions[CmdCount] = { compileCmd, run, compileAndRun, nullptr, clearConsole, showHideConsole, nullptr, about };
			ShortcutKey* shortcuts[CmdCount] = { &keys[0], &keys[1], &keys[2], nullptr, &keys[3], &keys[4], nullptr, nullptr };
			for (int i = 0; i < CmdCount; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
				funcItem[i]._pShKey = shortcuts[i];
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_SHUTDOWN)
		{
			if (g_compiling)
				g_compiling->kill();
			g_console = nullptr;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Java Plugin", funcItem, CmdCount, notify, message)
