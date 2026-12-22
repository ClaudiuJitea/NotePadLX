// NotePadLX rewrite of F# Interactive 0.2.3.4 by Prapin Peethambaran and Robert Di Pardo (Free Pascal, GNU GPL v3).
//
// F# Interactive (dotnet fsi, or another FSI program) in a docked console: the selection (or the current line) sent
// to it, ";;" added; the current file #load-ed; the console's own input line with its history; Clear, Copy and
// Cancel evaluation. For F# documents: the folding options and the tab settings applied, the status bar's document
// type named.
//
// NPLX: a rewrite in Qt of upstream's FSIPlugin, FSIWrapper, FSIHostForm and ConfigForm; the console a QProcess
// (Cancel evaluation sends SIGINT); the settings in NPPFSIPlugin.ini ([FSI] USE_DOTNET_FSI, PASS_ARGS_TO_DOTNET_FSI,
// BINARY, BINARY_ARGS; [FSI_EDITOR] CONVERT_TABS_TO_SPACES, TAB_LENGTH, ECHO_NPP_TEXT; [LEXER_PROPERTIES] as
// upstream). Not taken over: the console's colour settings (the console follows the application's palette).

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <csignal>
#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
enum Cmd { CMD_START, CMD_SEND, CMD_LOAD, CMD_SEP, CMD_OPTIONS, CMD_ABOUT, CMD_COUNT };
FuncItem g_funcs[CMD_COUNT];
ShortcutKey g_keyStart{ false, true, true, 0x7B };  // Alt+Shift+F12
ShortcutKey g_keySend{ false, true, false, 0x0D };  // Alt+Enter

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

nplx::Settings& ini()
{
	static nplx::Settings s("NPPFSIPlugin");
	return s;
}

bool optBool(const char* section, const char* key, bool def)
{
	const std::string v = ini().get(section, key);
	if (v.empty())
		return def;
	return v == "1" || v == "-1" || v == "True" || v == "true";
}

// dotnet: on the PATH, or where the dotnet-install script puts it
QString dotnetProgram()
{
	QString p = QStandardPaths::findExecutable(QStringLiteral("dotnet"));
	if (p.isEmpty())
		p = QStandardPaths::findExecutable(QStringLiteral("dotnet"), { QDir::homePath() + QStringLiteral("/.dotnet"), QStringLiteral("/usr/share/dotnet"), QStringLiteral("/usr/lib/dotnet") });
	return p;
}

// upstream TFSIViewer.SendText: ";;" made the end
QString withDelimiter(QString text)
{
	while (text.endsWith(QLatin1Char('\n')) || text.endsWith(QLatin1Char('\r')))
		text.chop(1);
	if (text.endsWith(QLatin1String(";;")))
		return text;
	if (text.endsWith(QLatin1Char(';')))
		return text + QLatin1Char(';');
	return text + QStringLiteral(" ;;");
}

class InputLine : public QLineEdit
{
public:
	QStringList history;
	int index = 0;
	std::function<void(const QString&)> submit;
	using QLineEdit::QLineEdit;

protected:
	void keyPressEvent(QKeyEvent* e) override
	{
		if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)
		{
			const QString t = text();
			if (!t.trimmed().isEmpty() && (history.isEmpty() || history.back() != t))
				history << t;
			index = static_cast<int>(history.size());
			clear();
			if (submit)
				submit(t);
			return;
		}
		if ((e->key() == Qt::Key_Up || e->key() == Qt::Key_Down) && !history.isEmpty())
		{
			index = std::clamp(index + (e->key() == Qt::Key_Up ? -1 : 1), 0, static_cast<int>(history.size()));
			setText(index < history.size() ? history[index] : QString());
			return;
		}
		QLineEdit::keyPressEvent(e);
	}
};

class Console : public QWidget
{
public:
	QPlainTextEdit* output;
	InputLine* input;
	QProcess process;
	bool visible = false;

	Console()
	{
		setObjectName(QStringLiteral("FSIConsole"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		output = new QPlainTextEdit(this);
		output->setObjectName(QStringLiteral("output"));
		output->setReadOnly(true);
		output->setFont(QFont(QStringLiteral("Monospace")));
		output->setContextMenuPolicy(Qt::CustomContextMenu);
		input = new InputLine(this);
		input->setObjectName(QStringLiteral("input"));
		input->setPlaceholderText(QStringLiteral("F# expression; Enter sends it, ;; added"));
		layout->addWidget(output, 1);
		layout->addWidget(input);
		input->submit = [this](const QString& t) { send(t, true, true); };
		connect(output, &QPlainTextEdit::customContextMenuRequested, this, [this](const QPoint& pos) {
			QMenu menu(this);
			menu.addAction(QStringLiteral("Clear"), output, &QPlainTextEdit::clear);
			menu.addAction(QStringLiteral("Copy"), output, &QPlainTextEdit::copy)->setEnabled(output->textCursor().hasSelection());
			menu.addAction(QStringLiteral("Cancel Evaluation"), this, [this] { cancel(); })->setEnabled(running());
			menu.exec(output->mapToGlobal(pos));
		});
		process.setProcessChannelMode(QProcess::SeparateChannels);
		connect(&process, &QProcess::readyReadStandardOutput, this, [this] { append(QString::fromUtf8(process.readAllStandardOutput()), false); });
		connect(&process, &QProcess::readyReadStandardError, this, [this] { append(QString::fromUtf8(process.readAllStandardError()), true); });
		connect(&process, &QProcess::finished, this, [this](int code) {
			append(QStringLiteral("\n[FSI ended: %1]\n").arg(code), true);
			input->setEnabled(false);
		});
	}

	~Console() override { stop(); }

	bool running() const { return process.state() != QProcess::NotRunning; }

	void append(const QString& text, bool error)
	{
		QTextCursor c(output->document());
		c.movePosition(QTextCursor::End);
		QTextCharFormat f;
		if (error)
			f.setForeground(QColor(0xD0, 0x30, 0x30));
		c.insertText(text, f);
		output->setTextCursor(c);
		output->ensureCursorVisible();
	}

	// upstream TFSIViewer.Start
	bool start()
	{
		if (running())
			return true;
		ini().load();
		QString program;
		QStringList args;
		const QStringList userArgs = QProcess::splitCommand(QString::fromStdString(ini().get("FSI", "BINARY_ARGS")));
		if (optBool("FSI", "USE_DOTNET_FSI", true))
		{
			program = dotnetProgram();
			args << QStringLiteral("fsi");
			if (optBool("FSI", "PASS_ARGS_TO_DOTNET_FSI", false))
				args << userArgs;
		}
		else
		{
			program = QString::fromStdString(ini().get("FSI", "BINARY"));
			args = userArgs;
		}
		if (!program.isEmpty())
		{
			const QString path = QString::fromStdString(host().currentPath());
			process.setWorkingDirectory(QFileInfo(path).isAbsolute() ? QFileInfo(path).absolutePath() : QDir::homePath());
			process.start(program, args);
		}
		if (program.isEmpty() || !process.waitForStarted(10000))
		{
			append(QStringLiteral("Failed to start FSI. Please make sure F# is installed and the FSI binary path configuration is set properly\n"), true);
			input->setEnabled(false);
			return false;
		}
		input->setEnabled(true);
		return true;
	}

	void stop()
	{
		if (!running())
			return;
		process.closeWriteChannel();
		if (!process.waitForFinished(2000))
		{
			process.kill();
			process.waitForFinished(1000);
		}
	}

	void cancel()
	{
		if (running())
			::kill(static_cast<pid_t>(process.processId()), SIGINT);
	}

	// upstream TFSIViewer.SendText
	void send(const QString& selText, bool addDelimiter, bool echo)
	{
		if (!running())
			return;
		QString text = addDelimiter ? withDelimiter(selText) : selText;
		text += QLatin1Char('\n');
		if (optBool("FSI_EDITOR", "CONVERT_TABS_TO_SPACES", true))
			text.replace(QLatin1Char('\t'), QString(std::max(1, ini().getInt("FSI_EDITOR", "TAB_LENGTH", 4)), QLatin1Char(' ')));
		if (text.trimmed().isEmpty())
			return;
		if (echo)
			append(text, false);
		process.write(text.toUtf8());
	}
};

QPointer<Console> g_console;

void setVisible(bool show)
{
	if (!g_console)
	{
		if (!show)
			return;
		g_console = new Console;
		static DockedWidgetData dock;
		dock.hClient = g_console;
		dock.pszName = "FSI";
		dock.dlgID = CMD_START;
		dock.uMask = DWS_DF_CONT_BOTTOM;
		dock.pszModuleName = "NppFSIPlugin.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
	}
	g_console->visible = show;
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_console.data()));
	host().setMenuCheck(g_funcs[CMD_START], show);
	if (show)
	{
		g_console->start();
		g_console->input->setFocus();
	}
	else
		g_console->stop();
}

// upstream TFsiPlugin.ToggleFSI
void toggleFSI() { setVisible(!g_console || !g_console->visible); }

// upstream SendSelectedTextInNPPToFSI: the selection, or the current line
void sendText()
{
	if (!g_console || !g_console->visible)
		setVisible(true);
	std::string text = host().selectedText();
	if (text.empty())
	{
		const auto line = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)));
		text = host().textRange(host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)), host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line)));
	}
	g_console->send(QString::fromStdString(text), true, optBool("FSI_EDITOR", "ECHO_NPP_TEXT", true));
}

// upstream LoadFileInFSI
void loadFile()
{
	const bool fresh = !g_console || !g_console->visible;
	if (fresh)
		setVisible(true);
	g_console->send(QStringLiteral("#load @\"%1\"").arg(QString::fromStdString(host().currentPath())), true, !fresh);
}

// upstream TLexerProperties.SetLexerProperties: F# documents
const char* const kFoldKeys[][3] = {
	{ "CODE_FOLDING", "fold", "Code folding" },
	{ "FOLD_EMPTY_LINES", "fold.compact", "Fold empty lines" },
	{ "FOLD_COMMENTS", "fold.fsharp.comment.stream", "Fold comments" },
	{ "FOLD_MULTILINE_COMMENTS", "fold.fsharp.comment.multiline", "Fold multi-line comments" },
	{ "FOLD_OPEN_STATEMENTS", "fold.fsharp.imports", "Fold open statements" },
	{ "FOLD_PREPROCESSOR", "fold.fsharp.preprocessor", "Fold preprocessor directives" },
	{ "FOLD_QUOTES", "fold.fsharp.quotes", "Fold quotations" },
};
bool foldDefault(int i) { return i != 1 && i != 6; }

void applyLexerProperties()
{
	if (host().sci(SCI_GETLEXER) != 132 /* SCLEX_FSHARP */)
		return;
	const QString ext = QFileInfo(QString::fromStdString(host().currentPath())).suffix().toLower();
	host().setStatus(ext == QLatin1String("fsx") || ext == QLatin1String("fsscript") ? "F# script file" : (ext == QLatin1String("fsi") ? "F# signature file" : "F# source file"));
	for (int i = 0; i < 7; ++i)
		host().sci(SCI_SETPROPERTY, reinterpret_cast<WPARAM>(kFoldKeys[i][1]), reinterpret_cast<LPARAM>(optBool("LEXER_PROPERTIES", kFoldKeys[i][0], foldDefault(i)) ? "1" : "0"));
	host().sci(SCI_COLOURISE, 0, -1);
}

// upstream TFrmConfiguration
void options()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("FSIOptions"));
	dlg.setWindowTitle(QStringLiteral("F# Interactive Options"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* fsi = new QGroupBox(QStringLiteral("FSI"), &dlg);
	auto* fsiForm = new QFormLayout(fsi);
	auto* useDotnet = new QCheckBox(QStringLiteral("Use dotnet fsi"), fsi);
	useDotnet->setObjectName(QStringLiteral("useDotnet"));
	useDotnet->setChecked(optBool("FSI", "USE_DOTNET_FSI", true));
	auto* passArgs = new QCheckBox(QStringLiteral("Pass arguments to dotnet fsi"), fsi);
	passArgs->setObjectName(QStringLiteral("passArgs"));
	passArgs->setChecked(optBool("FSI", "PASS_ARGS_TO_DOTNET_FSI", false));
	auto* binary = new QLineEdit(QString::fromStdString(ini().get("FSI", "BINARY")), fsi);
	binary->setObjectName(QStringLiteral("binary"));
	auto* browse = new QPushButton(QStringLiteral("..."), fsi);
	auto* binaryRow = new QHBoxLayout;
	binaryRow->addWidget(binary, 1);
	binaryRow->addWidget(browse);
	auto* args = new QLineEdit(QString::fromStdString(ini().get("FSI", "BINARY_ARGS")), fsi);
	args->setObjectName(QStringLiteral("args"));
	fsiForm->addRow(useDotnet);
	fsiForm->addRow(passArgs);
	fsiForm->addRow(QStringLiteral("FSI program:"), binaryRow);
	fsiForm->addRow(QStringLiteral("Arguments:"), args);
	auto enable = [=] {
		binary->setEnabled(!useDotnet->isChecked());
		browse->setEnabled(!useDotnet->isChecked());
		passArgs->setEnabled(useDotnet->isChecked());
	};
	enable();
	QObject::connect(useDotnet, &QCheckBox::toggled, &dlg, enable);
	QObject::connect(browse, &QPushButton::clicked, &dlg, [&dlg, binary] {
		const QString p = QFileDialog::getOpenFileName(&dlg, QStringLiteral("FSI program"), binary->text());
		if (!p.isEmpty())
			binary->setText(p);
	});
	layout->addWidget(fsi);
	auto* editor = new QGroupBox(QStringLiteral("Editor"), &dlg);
	auto* editorForm = new QFormLayout(editor);
	auto* tabs = new QCheckBox(QStringLiteral("Convert tabs to spaces"), editor);
	tabs->setObjectName(QStringLiteral("convertTabs"));
	tabs->setChecked(optBool("FSI_EDITOR", "CONVERT_TABS_TO_SPACES", true));
	auto* tabLength = new QSpinBox(editor);
	tabLength->setObjectName(QStringLiteral("tabLength"));
	tabLength->setRange(1, 16);
	tabLength->setValue(ini().getInt("FSI_EDITOR", "TAB_LENGTH", 4));
	auto* echo = new QCheckBox(QStringLiteral("Echo the text sent from the editor"), editor);
	echo->setObjectName(QStringLiteral("echo"));
	echo->setChecked(optBool("FSI_EDITOR", "ECHO_NPP_TEXT", true));
	editorForm->addRow(tabs);
	editorForm->addRow(QStringLiteral("Tab length:"), tabLength);
	editorForm->addRow(echo);
	layout->addWidget(editor);
	auto* folding = new QGroupBox(QStringLiteral("F# code folding"), &dlg);
	auto* foldingLayout = new QVBoxLayout(folding);
	QCheckBox* fold[7];
	for (int i = 0; i < 7; ++i)
	{
		fold[i] = new QCheckBox(QString::fromLatin1(kFoldKeys[i][2]), folding);
		fold[i]->setObjectName(QString::fromLatin1(kFoldKeys[i][0]));
		fold[i]->setChecked(optBool("LEXER_PROPERTIES", kFoldKeys[i][0], foldDefault(i)));
		foldingLayout->addWidget(fold[i]);
	}
	// upstream 0.2.3.4: every fold option off turns folding off
	for (int i = 1; i < 7; ++i)
		QObject::connect(fold[i], &QCheckBox::toggled, &dlg, [fold] {
			bool any = false;
			for (int j = 1; j < 7; ++j)
				any = any || fold[j]->isChecked();
			if (!any)
				fold[0]->setChecked(false);
		});
	layout->addWidget(folding);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	auto& s = ini();
	s.setBool("FSI", "USE_DOTNET_FSI", useDotnet->isChecked());
	s.setBool("FSI", "PASS_ARGS_TO_DOTNET_FSI", passArgs->isChecked());
	s.set("FSI", "BINARY", binary->text().toStdString());
	s.set("FSI", "BINARY_ARGS", args->text().toStdString());
	s.setBool("FSI_EDITOR", "CONVERT_TABS_TO_SPACES", tabs->isChecked());
	s.setInt("FSI_EDITOR", "TAB_LENGTH", tabLength->value());
	s.setBool("FSI_EDITOR", "ECHO_NPP_TEXT", echo->isChecked());
	for (int i = 0; i < 7; ++i)
		s.setBool("LEXER_PROPERTIES", kFoldKeys[i][0], fold[i]->isChecked());
	s.save();
	applyLexerProperties();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "By Prapin Peethambaran and Robert Di Pardo. GNU GPL v3.\nF# Interactive in a docked console. Needs the .NET SDK (dotnet fsi) or another FSI program.");
}

FuncItem* menuItems()
{
	nplx::setItemName(g_funcs[CMD_START], "Start FSI");
	g_funcs[CMD_START]._pFunc = toggleFSI;
	g_funcs[CMD_START]._pShKey = &g_keyStart;
	nplx::setItemName(g_funcs[CMD_SEND], "Send text");
	g_funcs[CMD_SEND]._pFunc = sendText;
	g_funcs[CMD_SEND]._pShKey = &g_keySend;
	nplx::setItemName(g_funcs[CMD_LOAD], "Load current file in FSI");
	g_funcs[CMD_LOAD]._pFunc = loadFile;
	nplx::setItemName(g_funcs[CMD_OPTIONS], "Options");
	g_funcs[CMD_OPTIONS]._pFunc = options;
	nplx::setItemName(g_funcs[CMD_ABOUT], "About");
	g_funcs[CMD_ABOUT]._pFunc = about;
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
		return;
	switch (n->nmhdr.code)
	{
		case NPPN_BUFFERACTIVATED:
		case NPPN_LANGCHANGED:
			applyLexerProperties();
			break;
		case NPPN_SHUTDOWN:
			if (g_console)
				g_console->stop();
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests
NPLX_PLUGIN_EXPORT const char* nplxFSIDelimited(const char* text)
{
	static std::string out;
	out = withDelimiter(QString::fromUtf8(text)).toStdString();
	return out.c_str();
}

NPLX_PLUGIN_ENTRY_POINTS("F# Interactive", menuItems(), CMD_COUNT, onNotify, onMessage)
