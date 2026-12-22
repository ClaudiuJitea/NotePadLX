// NotePadLX rewrite of NppESPHome 1.0.26 by Andrea Tiburzi (Delphi, Mozilla Public License 2.0).
//
// ESPHome projects in NotePadLX: projects (an ESPHome YAML file and the files it uses) added, selected, configured
// and opened together; the ESPHome commands (run, compile, config, upload, logs, clean, clean-all) run on the current
// project in a docked console with ANSI colours, input, Follow, Save, Clear and Stop; a docked window with the
// projects' tree and a searchable library of YAML templates (double-click inserts one); ESPHome's documentation, its
// upgrade (pip), a terminal and the file manager in the project's folder.
//
// NPLX: a rewrite in Qt of upstream's Plugin, Shared, FormProjects, FormConsole and FormConfiguration units. The
// console runs esphome through QProcess (no pseudo terminal: ESPHome's output colours are kept, its progress bars are
// written line by line); the project's YAML read by a light scanner (esphome name and friendly name, the platform,
// substitutions, local !include and package files, esphome.includes, web_server css/js includes) in place of
// upstream's full YAML parser; serial devices are /dev/ttyUSB*, /dev/ttyACM* and /dev/ttyS*; the settings in
// NppESPHome.ini (upstream's per-project keys, the projects listed in [General] ProjectsCount/ProjectN); the template
// library NppESPHome.xml (upstream's, its YAML from ESPHome's documentation) copied to <plugins config>/NppESPHome/ to be
// edited. Not taken over: the external console windows and their options, the toolbar configuration, the platform
// icons and the feature badges.

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#include <dlfcn.h>

#include <csignal>
#include <string>

#include "NplxTheme.h"
#include "NplxPluginKit.h"
#include "NplxIcons.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
const char* const kGeneral = "General";

enum Cmd {
	CMD_ADD, CMD_REMOVE, CMD_SELECT, CMD_SEP1, CMD_CONFIGURE, CMD_SEP2, CMD_OPEN_FILES, CMD_SEP3,
	CMD_RUN, CMD_COMPILE, CMD_CONFIG, CMD_UPLOAD, CMD_LOGS, CMD_CLEAN, CMD_CLEAN_ALL, CMD_SEP4,
	CMD_HELP, CMD_UPGRADE, CMD_SEP5, CMD_TERMINAL, CMD_EXPLORER, CMD_SEP6, CMD_PROJECT_WINDOW, CMD_CONSOLE, CMD_SEP7,
	CMD_OPEN_CONFIG, CMD_ABOUT, CMD_COUNT
};
FuncItem g_funcs[CMD_COUNT];
ShortcutKey g_keySelect{ true, true, false, 0x79 };   // Ctrl+Alt+F10
ShortcutKey g_keyConfigure{ true, false, false, 0x79 }; // Ctrl+F10
ShortcutKey g_keyRun{ false, false, false, 0x78 };    // F9
ShortcutKey g_keyCompile{ true, false, false, 0x78 }; // Ctrl+F9
ShortcutKey g_keyUpload{ false, false, true, 0x78 };  // Shift+F9
ShortcutKey g_keyHelp{ true, false, false, 0x70 };    // Ctrl+F1

enum EspCommand { SC_RUN, SC_COMPILE, SC_CONFIG, SC_UPLOAD, SC_LOGS, SC_CLEAN, SC_CLEAN_ALL };
const char* const kCommandNames[] = { "Run", "Compile", "Config", "Upload", "Logs", "Clean", "Clean-All" };

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

nplx::Settings& ini()
{
	static nplx::Settings s("NppESPHome");
	return s;
}

QString pluginDir()
{
	Dl_info info{};
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
}

std::string key(const QString& s) { return s.toStdString(); }

// ---------------------------------------------------------------------------------------------------------------
// projects

struct ProjectInfo
{
	bool valid = false;
	QString error;
	QString name, friendlyName, platform, board;
	QStringList dependencies; // discovered, YAML first
};

const QStringList kPlatforms = { QStringLiteral("esp32"), QStringLiteral("esp8266"), QStringLiteral("bk72xx"), QStringLiteral("ln882x"),
	QStringLiteral("rp2040"), QStringLiteral("rtl87xx"), QStringLiteral("host") };

QString unquote(QString v)
{
	v = v.trimmed();
	const qsizetype hash = v.indexOf(QStringLiteral(" #"));
	if (hash >= 0 && !v.startsWith(QLatin1Char('"')) && !v.startsWith(QLatin1Char('\'')))
		v = v.left(hash).trimmed();
	if (v.size() >= 2 && (v.front() == QLatin1Char('"') || v.front() == QLatin1Char('\'')) && v.back() == v.front())
		v = v.mid(1, v.size() - 2);
	return v;
}

int indentOf(const QString& line)
{
	int n = 0;
	while (n < line.size() && line[n] == QLatin1Char(' '))
		++n;
	return n;
}

// upstream TProject.Parse, in a light form: the YAML scanned line by line, local includes followed
void scanYaml(const QString& path, ProjectInfo& info, QMap<QString, QString>& subst, QSet<QString>& seen, QStringList& yaml, QStringList& other, int depth)
{
	const QString canonical = QFileInfo(path).absoluteFilePath();
	if (seen.contains(canonical))
	{
		info.error = QStringLiteral("Circular include: %1").arg(canonical);
		return;
	}
	if (depth > 32)
		return;
	QFile f(canonical);
	if (!f.open(QIODevice::ReadOnly))
	{
		info.error = QStringLiteral("Missing file: %1").arg(canonical);
		return;
	}
	seen.insert(canonical);
	const QDir dir = QFileInfo(canonical).absoluteDir();
	const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
	QString top, second;
	static const QRegularExpression includeRe(QStringLiteral("!include\\s+(?:\\{\\s*file:\\s*)?([^\\s,#}]+)"));
	static const QRegularExpression fileRe(QStringLiteral("^\\s*(?:-\\s*)?file:\\s*(\\S+\\.ya?ml)\\s*$"));
	static const QRegularExpression listItemRe(QStringLiteral("^\\s*-\\s*(\\S+)\\s*$"));
	auto addOther = [&](const QString& rel, const QStringList& exts) {
		const QString p = dir.absoluteFilePath(unquote(rel));
		if (exts.contains(QFileInfo(p).suffix().toLower()) && QFileInfo(p).isFile() && !other.contains(p))
			other << p;
	};
	for (QString line : lines)
	{
		line.remove(QLatin1Char('\r'));
		if (line.trimmed().isEmpty() || line.trimmed().startsWith(QLatin1Char('#')))
			continue;
		const int indent = indentOf(line);
		const QString t = line.trimmed();
		const qsizetype colon = t.indexOf(QLatin1Char(':'));
		const QString k = colon > 0 ? t.left(colon).trimmed() : QString();
		const QString v = colon > 0 ? unquote(t.mid(colon + 1)) : QString();
		if (indent == 0 && colon > 0)
		{
			top = k;
			second.clear();
			if (top.startsWith(QLatin1Char('.')))
				top.clear(); // hidden block
			else if (kPlatforms.contains(top) && info.platform.isEmpty())
				info.platform = top;
		}
		else if (indent > 0 && colon > 0 && !t.startsWith(QLatin1Char('-')))
		{
			if (indent <= 2)
				second = k;
			if (top == QLatin1String("substitutions") && indent <= 2 && !subst.contains(k))
				subst.insert(k, v);
			else if (top == QLatin1String("esphome") && k == QLatin1String("name") && info.name.isEmpty())
				info.name = v;
			else if (top == QLatin1String("esphome") && k == QLatin1String("friendly_name") && info.friendlyName.isEmpty())
				info.friendlyName = v;
			else if (kPlatforms.contains(top) && k == QLatin1String("board") && info.board.isEmpty())
				info.board = v;
			else if (top == QLatin1String("web_server") && (k == QLatin1String("css_include") || k == QLatin1String("js_include")))
				addOther(v, { QStringLiteral("css"), QStringLiteral("js"), QStringLiteral("mjs") });
		}
		if (top == QLatin1String("esphome") && (second == QLatin1String("includes") || second == QLatin1String("includes_c")))
		{
			const auto m = listItemRe.match(line);
			if (m.hasMatch())
				addOther(m.captured(1), { QStringLiteral("h"), QStringLiteral("hpp"), QStringLiteral("c"), QStringLiteral("cpp"), QStringLiteral("cc"),
					QStringLiteral("tpp"), QStringLiteral("inc"), QStringLiteral("ipp") });
		}
		QString included;
		auto m = includeRe.match(line);
		if (m.hasMatch())
			included = unquote(m.captured(1));
		else if (top == QLatin1String("packages") && (m = fileRe.match(line)).hasMatch())
			included = unquote(m.captured(1));
		if (!included.isEmpty() && !included.contains(QLatin1Char('$')) && !included.startsWith(QLatin1String("github://")) && !included.contains(QLatin1String("://")))
		{
			const QString p = dir.absoluteFilePath(included);
			const QString suffix = QFileInfo(p).suffix().toLower();
			if (suffix == QLatin1String("yaml") || suffix == QLatin1String("yml"))
			{
				if (!yaml.contains(p))
					yaml << p;
				scanYaml(p, info, subst, seen, yaml, other, depth + 1);
			}
			else if (suffix != QLatin1String("pem") && suffix != QLatin1String("key") && suffix != QLatin1String("svg"))
				addOther(included, { QStringLiteral("txt"), QStringLiteral("csv"), QStringLiteral("h"), QStringLiteral("cpp") });
		}
	}
	seen.remove(canonical);
}

QString substitute(QString v, const QMap<QString, QString>& subst)
{
	for (int round = 0; round < 8 && v.contains(QLatin1Char('$')); ++round)
		for (auto it = subst.begin(); it != subst.end(); ++it)
		{
			v.replace(QStringLiteral("${") + it.key() + QLatin1Char('}'), it.value());
			v.replace(QRegularExpression(QStringLiteral("\\$") + QRegularExpression::escape(it.key()) + QStringLiteral("\\b")), it.value());
		}
	return v;
}

ProjectInfo parseProject(const QString& path)
{
	ProjectInfo info;
	QMap<QString, QString> subst;
	QSet<QString> seen;
	QStringList yaml, other;
	scanYaml(path, info, subst, seen, yaml, other, 0);
	info.name = substitute(info.name, subst);
	info.friendlyName = substitute(info.friendlyName, subst);
	info.board = substitute(info.board, subst);
	if (info.friendlyName.isEmpty())
		info.friendlyName = info.name;
	info.dependencies = yaml + other;
	if (info.error.isEmpty())
	{
		if (info.name.isEmpty())
			info.error = QStringLiteral("No esphome.name found");
		else if (info.platform.isEmpty())
			info.error = QStringLiteral("No supported platform (esp32, esp8266, bk72xx, ln882x, rp2040, rtl87xx, host) found");
	}
	info.valid = info.error.isEmpty();
	return info;
}

QStringList projects()
{
	QStringList out;
	const int n = ini().getInt(kGeneral, "ProjectsCount", 0);
	for (int i = 0; i < n; ++i)
	{
		const QString p = QString::fromStdString(ini().get(kGeneral, "Project" + std::to_string(i)));
		if (!p.isEmpty())
			out << p;
	}
	return out;
}

void setProjects(const QStringList& list)
{
	const int old = ini().getInt(kGeneral, "ProjectsCount", 0);
	for (int i = 0; i < std::max<int>(old, static_cast<int>(list.size())); ++i)
		ini().set(kGeneral, "Project" + std::to_string(i), i < list.size() ? key(list[i]) : std::string());
	ini().setInt(kGeneral, "ProjectsCount", static_cast<int>(list.size()));
}

QString currentProject()
{
	const QString p = QString::fromStdString(ini().get(kGeneral, "CurrentProject"));
	return projects().contains(p) ? p : QString();
}

QString option(const QString& project, const char* k, const QString& def = QString())
{
	const std::string v = ini().get(key(project), k);
	return v.empty() ? def : QString::fromStdString(v);
}
bool optionBool(const QString& project, const char* k, bool def)
{
	const std::string v = ini().get(key(project), k);
	return v.empty() ? def : (v == "1" || v == "-1" || v == "True" || v == "true");
}

QStringList dependencies(const QString& project)
{
	QStringList out;
	const int n = ini().getInt(key(project), "DependenciesCount", 0);
	for (int i = 0; i < n; ++i)
	{
		const QString p = option(project, ("Dependency" + std::to_string(i)).c_str());
		if (!p.isEmpty())
			out << p;
	}
	return out;
}

void setDependencies(const QString& project, const QStringList& list)
{
	const int old = ini().getInt(key(project), "DependenciesCount", 0);
	for (int i = 0; i < std::max<int>(old, static_cast<int>(list.size())); ++i)
		ini().set(key(project), "Dependency" + std::to_string(i), i < list.size() ? key(list[i]) : std::string());
	ini().setInt(key(project), "DependenciesCount", static_cast<int>(list.size()));
}

QString friendlyName(const QString& project)
{
	const QString name = option(project, "FriendlyName");
	return name.isEmpty() ? QFileInfo(project).completeBaseName() : name;
}

void refreshWindows();

void setCurrent(const QString& project)
{
	ini().set(kGeneral, "CurrentProject", key(project));
	ini().save();
	refreshWindows();
}

// ---------------------------------------------------------------------------------------------------------------
// the console

// SGR colours: the 16 standard ones
QColor ansiColor(int n)
{
	static const QColor table[16] = { QColor(0, 0, 0), QColor(205, 49, 49), QColor(13, 188, 121), QColor(229, 229, 16), QColor(36, 114, 200),
		QColor(188, 63, 188), QColor(17, 168, 205), QColor(229, 229, 229), QColor(102, 102, 102), QColor(241, 76, 76), QColor(35, 209, 139),
		QColor(245, 245, 67), QColor(59, 142, 234), QColor(214, 112, 214), QColor(41, 184, 219), QColor(255, 255, 255) };
	return table[std::clamp(n, 0, 15)];
}

QColor xterm256(int n)
{
	if (n < 16)
		return ansiColor(n);
	if (n < 232)
	{
		n -= 16;
		auto c = [](int v) { return v ? 55 + v * 40 : 0; };
		return QColor(c(n / 36), c((n / 6) % 6), c(n % 6));
	}
	const int g = 8 + (n - 232) * 10;
	return QColor(g, g, g);
}

class Console : public QWidget
{
public:
	QLabel *title, *status;
	QPlainTextEdit* output;
	QLineEdit* input;
	QToolButton *follow, *stopButton;
	QProcess process;
	QElapsedTimer elapsed;
	QTimer tick;
	QTextCharFormat format;
	QByteArray pending;
	QString commandTitle;
	bool visible = false;
	bool stopped = false;

	Console()
	{
		setObjectName(QStringLiteral("ESPHomeConsole"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		auto* header = new QHBoxLayout;
		title = new QLabel(QStringLiteral("Console"), this);
		title->setObjectName(QStringLiteral("title"));
		QFont bold = title->font();
		bold.setBold(true);
		title->setFont(bold);
		status = new QLabel(QStringLiteral("Ready"), this);
		status->setObjectName(QStringLiteral("status"));
		header->addWidget(title);
		header->addWidget(status, 1);
		auto button = [this, header](const QString& text, const char* name) {
			auto* b = new QToolButton(this);
			b->setText(text);
			b->setObjectName(QLatin1String(name));
			header->addWidget(b);
			return b;
		};
		auto* selectAll = button(QStringLiteral("Select all"), "selectAll");
		auto* copy = button(QStringLiteral("Copy"), "copy");
		auto* save = button(QStringLiteral("Save"), "save");
		follow = button(QStringLiteral("Follow"), "follow");
		follow->setCheckable(true);
		follow->setChecked(true);
		auto* clear = button(QStringLiteral("Clear"), "clear");
		stopButton = button(QStringLiteral("Stop"), "stop");
		stopButton->setVisible(false);
		layout->addLayout(header);
		output = new QPlainTextEdit(this);
		output->setObjectName(QStringLiteral("output"));
		output->setReadOnly(true);
		output->setUndoRedoEnabled(false);
		output->setLineWrapMode(QPlainTextEdit::NoWrap);
		output->setMaximumBlockCount(std::clamp(5000, 500, 20000));
		QFont mono(QStringLiteral("Monospace"));
		mono.setStyleHint(QFont::Monospace);
		output->setFont(mono);
		QPalette pal = output->palette();
		pal.setColor(QPalette::Base, Qt::black);
		pal.setColor(QPalette::Text, Qt::white);
		output->setPalette(pal);
		layout->addWidget(output, 1);
		input = new QLineEdit(this);
		input->setObjectName(QStringLiteral("input"));
		input->setPlaceholderText(QStringLiteral("Input for the running command (Enter sends it)"));
		layout->addWidget(input);
		connect(selectAll, &QToolButton::clicked, output, &QPlainTextEdit::selectAll);
		connect(copy, &QToolButton::clicked, this, [this, copy] {
			output->copy();
			copy->setText(QStringLiteral("Copied"));
			QTimer::singleShot(1200, copy, [copy] { copy->setText(QStringLiteral("Copy")); });
		});
		connect(save, &QToolButton::clicked, this, [this] {
			const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save console output"), QStringLiteral("esphome.log"), QStringLiteral("Log files (*.log *.txt);;All files (*)"));
			QFile f(path);
			if (!path.isEmpty() && f.open(QIODevice::WriteOnly))
				f.write(output->toPlainText().toUtf8());
		});
		connect(follow, &QToolButton::toggled, this, [this](bool on) {
			if (on)
				output->verticalScrollBar()->setValue(output->verticalScrollBar()->maximum());
		});
		connect(output->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int v) {
			if (v < output->verticalScrollBar()->maximum() - 2 && process.state() != QProcess::NotRunning && QApplication::mouseButtons())
				follow->setChecked(false);
		});
		connect(clear, &QToolButton::clicked, this, [this] { clearOutput(); });
		connect(stopButton, &QToolButton::clicked, this, [this] { stop(); });
		connect(input, &QLineEdit::returnPressed, this, [this] {
			if (process.state() == QProcess::Running)
				process.write((input->text() + QLatin1Char('\n')).toUtf8());
			input->clear();
		});
		process.setProcessChannelMode(QProcess::MergedChannels);
		connect(&process, &QProcess::readyRead, this, [this] { feed(process.readAll()); });
		connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus how) {
			feed(process.readAll());
			tick.stop();
			stopButton->setVisible(false);
			const QString time = QStringLiteral(" (%1 s)").arg(elapsed.elapsed() / 1000);
			if (stopped)
				setStatus(QStringLiteral("Stopped") + time, true);
			else if (how != QProcess::NormalExit || code != 0)
				setStatus(QStringLiteral("Exit code %1").arg(code) + time, true);
			else
				setStatus(QStringLiteral("Completed") + time, false);
		});
		connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
			if (e == QProcess::FailedToStart)
			{
				tick.stop();
				stopButton->setVisible(false);
				setStatus(QStringLiteral("Failed to start: ") + process.errorString(), true);
			}
		});
		connect(&tick, &QTimer::timeout, this, [this] {
			static const char* const bars[] = { "|  ", "|| ", "|||" };
			setStatus(QStringLiteral("Running %1 s %2").arg(elapsed.elapsed() / 1000).arg(QLatin1String(bars[(elapsed.elapsed() / 500) % 3])), false);
		});
	}

	~Console() override { stop(); }

	void setStatus(const QString& text, bool error)
	{
		status->setText(text);
		status->setStyleSheet(error ? nplx::textColorSheet(nplx::errorColor()) : QString());
	}

	void clearOutput()
	{
		output->clear();
		format = QTextCharFormat();
		pending.clear();
		if (process.state() == QProcess::NotRunning)
			title->setText(QStringLiteral("Console"));
	}

	// upstream TFormConsole's ANSI/VT parser, the SGR attributes kept, the other sequences left out
	void feed(const QByteArray& bytes)
	{
		pending += bytes;
		// a sequence or a UTF-8 character cut at the end waits for the rest
		qsizetype keep = pending.size();
		const qsizetype esc = pending.lastIndexOf('\x1b');
		if (esc >= 0 && esc > pending.size() - 32)
		{
			const QByteArray tail = pending.mid(esc);
			static const QRegularExpression complete(QStringLiteral("^\\x1b(\\[[0-9;?]*[@-~]|[^\\[])"));
			if (!complete.match(QString::fromLatin1(tail)).hasMatch())
				keep = esc;
		}
		while (keep > 0 && keep > pending.size() - 4 && (static_cast<unsigned char>(pending[keep - 1]) & 0xC0) == 0x80)
			--keep;
		if (keep > 0 && (static_cast<unsigned char>(pending[keep - 1]) & 0xC0) == 0xC0)
			--keep;
		const QString text = QString::fromUtf8(pending.left(keep));
		pending.remove(0, keep);
		QTextCursor c(output->document());
		c.movePosition(QTextCursor::End);
		QString run;
		auto flush = [&] {
			if (!run.isEmpty())
				c.insertText(run, format);
			run.clear();
		};
		for (qsizetype i = 0; i < text.size(); ++i)
		{
			const QChar ch = text[i];
			if (ch == QLatin1Char('\x1b') && i + 1 < text.size() && text[i + 1] == QLatin1Char('['))
			{
				qsizetype j = i + 2;
				while (j < text.size() && !(text[j].unicode() >= 0x40 && text[j].unicode() <= 0x7E))
					++j;
				if (j >= text.size())
					break;
				if (text[j] == QLatin1Char('m'))
				{
					flush();
					applySgr(text.mid(i + 2, j - i - 2));
				}
				i = j;
			}
			else if (ch == QLatin1Char('\x1b'))
				++i;
			else if (ch == QLatin1Char('\r'))
			{
				if (i + 1 < text.size() && text[i + 1] == QLatin1Char('\n'))
					continue;
				run += QLatin1Char('\n');
			}
			else if (ch == QLatin1Char('\b') || ch == QLatin1Char('\a'))
				continue;
			else
				run += ch;
		}
		flush();
		if (follow->isChecked())
			output->verticalScrollBar()->setValue(output->verticalScrollBar()->maximum());
	}

	void applySgr(const QString& params)
	{
		QList<int> codes;
		for (const QString& p : params.split(QLatin1Char(';')))
			codes << p.toInt();
		if (codes.isEmpty())
			codes << 0;
		for (int i = 0; i < codes.size(); ++i)
		{
			const int n = codes[i];
			if (n == 0)
				format = QTextCharFormat();
			else if (n == 1)
				format.setFontWeight(QFont::Bold);
			else if (n == 3)
				format.setFontItalic(true);
			else if (n == 4)
				format.setFontUnderline(true);
			else if (n == 22)
				format.setFontWeight(QFont::Normal);
			else if (n == 23)
				format.setFontItalic(false);
			else if (n == 24)
				format.setFontUnderline(false);
			else if (n >= 30 && n <= 37)
				format.setForeground(ansiColor(n - 30 + (format.fontWeight() == QFont::Bold ? 8 : 0)));
			else if (n >= 90 && n <= 97)
				format.setForeground(ansiColor(n - 90 + 8));
			else if (n >= 40 && n <= 47)
				format.setBackground(ansiColor(n - 40));
			else if (n >= 100 && n <= 107)
				format.setBackground(ansiColor(n - 100 + 8));
			else if (n == 39)
				format.clearForeground();
			else if (n == 49)
				format.clearBackground();
			else if ((n == 38 || n == 48) && i + 2 < codes.size() && codes[i + 1] == 5)
			{
				(n == 38 ? format.setForeground(xterm256(codes[i + 2])) : format.setBackground(xterm256(codes[i + 2])));
				i += 2;
			}
			else if ((n == 38 || n == 48) && i + 4 < codes.size() && codes[i + 1] == 2)
			{
				const QColor color(codes[i + 2], codes[i + 3], codes[i + 4]);
				(n == 38 ? format.setForeground(color) : format.setBackground(color));
				i += 4;
			}
		}
	}

	void start(const QString& program, const QStringList& args, const QString& dir, const QString& heading, bool clearFirst)
	{
		stop();
		if (clearFirst)
			clearOutput();
		title->setText(heading);
		stopped = false;
		format = QTextCharFormat();
		pending.clear();
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
		env.insert(QStringLiteral("FORCE_COLOR"), QStringLiteral("1"));
		process.setProcessEnvironment(env);
		process.setWorkingDirectory(dir);
		QTextCharFormat dim;
		dim.setForeground(QColor(140, 140, 140));
		QTextCursor c(output->document());
		c.movePosition(QTextCursor::End);
		c.insertText(QStringLiteral("> %1 %2\n").arg(program, args.join(QLatin1Char(' '))), dim);
		elapsed.start();
		tick.start(250);
		stopButton->setVisible(true);
		process.start(program, args);
	}

	void stop()
	{
		if (process.state() == QProcess::NotRunning)
			return;
		stopped = true;
		::kill(static_cast<pid_t>(process.processId()), SIGINT);
		if (!process.waitForFinished(1500))
		{
			process.kill();
			process.waitForFinished(1000);
		}
	}
};

QPointer<Console> g_console;

void setConsoleVisible(bool show)
{
	if (!g_console)
	{
		if (!show)
			return;
		g_console = new Console;
		static DockedWidgetData dock;
		dock.hClient = g_console;
		dock.pszName = "ESPHome Console";
		dock.dlgID = CMD_CONSOLE;
		dock.uMask = DWS_DF_CONT_BOTTOM;
		dock.pszModuleName = "NppESPHome.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
	}
	g_console->visible = show;
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_console.data()));
	host().setMenuCheck(g_funcs[CMD_CONSOLE], show);
	ini().setBool(kGeneral, "ConsoleWindow", show);
	ini().save();
}

// ---------------------------------------------------------------------------------------------------------------
// commands

QString esphomeProgram()
{
	QString p = QStandardPaths::findExecutable(QStringLiteral("esphome"));
	if (p.isEmpty())
		p = QStandardPaths::findExecutable(QStringLiteral("esphome"), { QDir::homePath() + QStringLiteral("/.local/bin") });
	return p;
}

bool checkProject()
{
	if (currentProject().isEmpty())
	{
		nplx::messageBox("NppESPHome", "No current project. Add a project (Plugins > NppESPHome > Add a new existing ESPHome project) or select one.", true);
		return false;
	}
	return true;
}

bool checkESPHome()
{
	if (esphomeProgram().isEmpty())
	{
		nplx::messageBox("NppESPHome", "ESPHome was not found. No command has been started. Install ESPHome (for example: pipx install esphome) "
			"and make sure that \"esphome\" is on the PATH.", true);
		return false;
	}
	return true;
}

void openFile(const QString& path)
{
	const std::wstring w = nplx::widen(path.toStdString());
	host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str()));
}

// upstream: Autosave 0 nothing, 1 the project file, 2 the project and its dependencies, 3 every open document
void autosave(const QString& project)
{
	const int mode = option(project, "NppAutosave", QStringLiteral("0")).toInt();
	if (mode == 3)
	{
		host().npp(NPPM_SAVEALLFILES);
		return;
	}
	if (mode != 1 && mode != 2)
		return;
	QStringList files{ project };
	if (mode == 2)
		files += dependencies(project);
	const std::string before = host().currentPath();
	for (const QString& f : files)
	{
		const std::wstring w = nplx::widen(f.toStdString());
		if (host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str())))
			host().npp(NPPM_SAVECURRENTFILE);
	}
	const std::wstring back = nplx::widen(before);
	host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(back.c_str()));
}

// upstream ExecuteESPHomeCommand: [-l LEVEL] [global extra] <command> [options] <project>
QStringList commandArgs(const QString& project, int command)
{
	QStringList args;
	static const char* const levels[] = { "CRITICAL", "ERROR", "WARNING", "INFO", "DEBUG" };
	const int level = option(project, "ESPHomeLogLevel", QStringLiteral("5")).toInt();
	if (level >= 0 && level < 5)
		args << QStringLiteral("-l") << QLatin1String(levels[level]);
	args << QProcess::splitCommand(option(project, "ESPHomeExtraParameters"));
	args << QString::fromLatin1(kCommandNames[command]).toLower();
	const QString target = option(project, "ESPHomeTargetDevice", QStringLiteral("None"));
	QStringList device;
	if (target == QLatin1String("OTA"))
		device << QStringLiteral("--device") << QStringLiteral("OTA");
	else if (target.startsWith(QLatin1String("/dev/")))
		device << QStringLiteral("--device") << target;
	switch (command)
	{
		case SC_RUN:
			args << device;
			if (optionBool(project, "RunNoLogs", false))
				args << QStringLiteral("--no-logs");
			if (optionBool(project, "RunNoStates", false))
				args << QStringLiteral("--no-states");
			if (optionBool(project, "RunReset", false))
				args << QStringLiteral("--reset");
			args << QProcess::splitCommand(option(project, "RunExtraParameters"));
			break;
		case SC_COMPILE:
			if (optionBool(project, "CompileGenerateOnly", false))
				args << QStringLiteral("--only-generate");
			args << QProcess::splitCommand(option(project, "CompileExtraParameters"));
			break;
		case SC_UPLOAD:
			args << device << QProcess::splitCommand(option(project, "UploadExtraParameters"));
			break;
		case SC_LOGS:
			args << device;
			if (optionBool(project, "LogsNoStates", false))
				args << QStringLiteral("--no-states");
			if (optionBool(project, "LogsReset", false))
				args << QStringLiteral("--reset");
			args << QProcess::splitCommand(option(project, "LogsExtraParameters"));
			break;
		case SC_CLEAN:
			args << QProcess::splitCommand(option(project, "CleanExtraParameters"));
			break;
		default: break;
	}
	args << QFileInfo(project).absoluteFilePath();
	return args;
}

void runCommand(int command)
{
	if (!checkProject() || !checkESPHome())
		return;
	const QString project = currentProject();
	if (command == SC_CLEAN_ALL
		&& !nplx::askYesNo("NppESPHome", QStringLiteral("NppESPHome is about to run \"esphome clean-all\" for project \"%1\".\n%2\n\nContinue?")
			.arg(friendlyName(project), project).toStdString()))
		return;
	autosave(project);
	setConsoleVisible(true);
	g_console->start(esphomeProgram(), commandArgs(project, command), QFileInfo(project).absolutePath(),
		QStringLiteral("%1 \"%2\"").arg(QLatin1String(kCommandNames[command]), friendlyName(project)), optionBool(project, "IntConsoleClearOnStart", true));
}

// ---------------------------------------------------------------------------------------------------------------
// project actions

bool addProjectFile(const QString& path, bool addDependencies, QString* error = nullptr)
{
	const ProjectInfo info = parseProject(path);
	if (!info.valid)
	{
		if (error)
			*error = info.error;
		return false;
	}
	const QString abs = QFileInfo(path).absoluteFilePath();
	QStringList list = projects();
	if (!list.contains(abs))
		list << abs;
	setProjects(list);
	ini().set(key(abs), "FriendlyName", key(info.friendlyName));
	ini().set(key(abs), "Platform", key(info.platform));
	ini().set(key(abs), "Board", key(info.board));
	if (addDependencies)
		setDependencies(abs, info.dependencies);
	setCurrent(abs);
	return true;
}

void addProject()
{
	QFileDialog dlg(mainWindow(), QStringLiteral("Add an ESPHome project"));
	dlg.setNameFilter(QStringLiteral("ESPHome YAML (*.yaml *.yml)"));
	dlg.setFileMode(QFileDialog::ExistingFile);
	dlg.setOption(QFileDialog::DontUseNativeDialog);
	auto* deps = new QCheckBox(QStringLiteral("Add dependencies automatically"), &dlg);
	deps->setChecked(true);
	if (auto* grid = qobject_cast<QGridLayout*>(dlg.layout()))
		grid->addWidget(deps, grid->rowCount(), 0, 1, -1);
	if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty())
		return;
	QString error;
	if (!addProjectFile(dlg.selectedFiles().front(), deps->isChecked(), &error))
		nplx::messageBox("NppESPHome", ("This file is not a valid ESPHome project:\n" + error).toStdString(), true);
}

void removeProject()
{
	const QString p = currentProject();
	if (p.isEmpty())
		return;
	if (!nplx::askYesNo("NppESPHome", QStringLiteral("Remove project \"%1\" from the list? (No file is deleted.)").arg(friendlyName(p)).toStdString()))
		return;
	QStringList list = projects();
	list.removeAll(p);
	setProjects(list);
	ini().removeSection(key(p));
	setCurrent(list.isEmpty() ? QString() : list.front());
}

void selectProject()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ESPHomeSelectProject"));
	dlg.setWindowTitle(QStringLiteral("Select current ESPHome project"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* list = new QListWidget(&dlg);
	list->setObjectName(QStringLiteral("projects"));
	auto* path = new QLabel(&dlg);
	path->setObjectName(QStringLiteral("path"));
	path->setTextInteractionFlags(Qt::TextSelectableByMouse);
	for (const QString& p : projects())
	{
		auto* item = new QListWidgetItem(friendlyName(p), list);
		item->setData(Qt::UserRole, p);
		if (p == currentProject())
			list->setCurrentItem(item);
	}
	QObject::connect(list, &QListWidget::currentItemChanged, &dlg, [path](QListWidgetItem* item) { path->setText(item ? item->data(Qt::UserRole).toString() : QString()); });
	if (list->currentItem())
		path->setText(list->currentItem()->data(Qt::UserRole).toString());
	layout->addWidget(list, 1);
	layout->addWidget(path);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(list, &QListWidget::itemDoubleClicked, &dlg, &QDialog::accept);
	if (dlg.exec() == QDialog::Accepted && list->currentItem())
		setCurrent(list->currentItem()->data(Qt::UserRole).toString());
}

QStringList serialDevices()
{
	QStringList out;
	for (const char* pattern : { "ttyUSB*", "ttyACM*" })
		for (const QString& f : QDir(QStringLiteral("/dev")).entryList({ QLatin1String(pattern) }, QDir::System))
			out << QStringLiteral("/dev/") + f;
	return out;
}

// upstream TFormConfiguration
void configureProject()
{
	if (!checkProject())
		return;
	const QString p = currentProject();
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ESPHomeConfiguration"));
	dlg.setWindowTitle(QStringLiteral("Configure \"%1\" project").arg(friendlyName(p)));
	auto* layout = new QVBoxLayout(&dlg);
	const ProjectInfo info = parseProject(p);
	auto* header = new QLabel(QStringLiteral("<b>%1</b> &nbsp; %2 &nbsp; %3<br><small>%4</small>")
								  .arg(friendlyName(p).toHtmlEscaped(), info.platform.toHtmlEscaped(), info.board.toHtmlEscaped(), p.toHtmlEscaped()), &dlg);
	header->setObjectName(QStringLiteral("header"));
	layout->addWidget(header);
	auto* tabs = new QTabWidget(&dlg);
	layout->addWidget(tabs, 1);

	// Project: the dependencies
	auto* projectPage = new QWidget;
	auto* projectLayout = new QVBoxLayout(projectPage);
	auto* deps = new QListWidget(projectPage);
	deps->setObjectName(QStringLiteral("dependencies"));
	deps->addItems(dependencies(p));
	projectLayout->addWidget(deps, 1);
	auto* depButtons = new QHBoxLayout;
	auto* autoButton = new QPushButton(QStringLiteral("Auto"), projectPage);
	autoButton->setObjectName(QStringLiteral("auto"));
	auto* addButton = new QPushButton(QStringLiteral("Add..."), projectPage);
	auto* removeButton = new QPushButton(QStringLiteral("Remove"), projectPage);
	auto* clearButton = new QPushButton(QStringLiteral("Clear all"), projectPage);
	clearButton->setObjectName(QStringLiteral("clearAll"));
	for (auto* b : { autoButton, addButton, removeButton, clearButton })
		depButtons->addWidget(b);
	projectLayout->addLayout(depButtons);
	auto* autosaveBox = new QComboBox(projectPage);
	autosaveBox->setObjectName(QStringLiteral("autosave"));
	autosaveBox->addItems({ QStringLiteral("Save nothing"), QStringLiteral("Save the project file"), QStringLiteral("Save the project file and its dependencies"),
		QStringLiteral("Save every open document") });
	autosaveBox->setCurrentIndex(std::clamp(option(p, "NppAutosave", QStringLiteral("0")).toInt(), 0, 3));
	auto* autosaveForm = new QFormLayout;
	autosaveForm->addRow(QStringLiteral("Before a command:"), autosaveBox);
	projectLayout->addLayout(autosaveForm);
	QObject::connect(autoButton, &QPushButton::clicked, &dlg, [deps, p] {
		for (const QString& d : parseProject(p).dependencies)
			if (deps->findItems(d, Qt::MatchExactly).isEmpty())
				deps->addItem(d);
	});
	QObject::connect(addButton, &QPushButton::clicked, &dlg, [deps, p, &dlg] {
		for (const QString& f : QFileDialog::getOpenFileNames(&dlg, QStringLiteral("Add dependencies"), QFileInfo(p).absolutePath()))
			if (deps->findItems(f, Qt::MatchExactly).isEmpty())
				deps->addItem(f);
	});
	QObject::connect(removeButton, &QPushButton::clicked, &dlg, [deps] { delete deps->currentItem(); });
	QObject::connect(clearButton, &QPushButton::clicked, deps, &QListWidget::clear);
	tabs->addTab(projectPage, QStringLiteral("Project"));

	// ESPHome: the commands' options
	auto* commandsPage = new QWidget;
	auto* form = new QFormLayout(commandsPage);
	auto* level = new QComboBox(commandsPage);
	level->setObjectName(QStringLiteral("logLevel"));
	level->addItems({ QStringLiteral("Critical"), QStringLiteral("Error"), QStringLiteral("Warning"), QStringLiteral("Info"), QStringLiteral("Debug"), QStringLiteral("Default") });
	level->setCurrentIndex(std::clamp(option(p, "ESPHomeLogLevel", QStringLiteral("5")).toInt(), 0, 5));
	form->addRow(QStringLiteral("Log level:"), level);
	auto* target = new QComboBox(commandsPage);
	target->setObjectName(QStringLiteral("target"));
	target->addItems(QStringList{ QStringLiteral("None"), QStringLiteral("OTA") } + serialDevices());
	const QString currentTarget = option(p, "ESPHomeTargetDevice", QStringLiteral("None"));
	if (target->findText(currentTarget) < 0)
		target->addItem(currentTarget);
	target->setCurrentText(currentTarget);
	target->setEditable(true);
	form->addRow(QStringLiteral("Target device:"), target);
	auto line = [commandsPage, &p](const char* k, const char* name) {
		auto* e = new QLineEdit(option(p, k), commandsPage);
		e->setObjectName(QLatin1String(name));
		return e;
	};
	auto check = [commandsPage, &p](const char* k, const QString& text) {
		auto* c = new QCheckBox(text, commandsPage);
		c->setObjectName(QLatin1String(k));
		c->setChecked(optionBool(p, k, false));
		return c;
	};
	auto* globalExtra = line("ESPHomeExtraParameters", "globalExtra");
	form->addRow(QStringLiteral("Extra parameters (all):"), globalExtra);
	auto* runReset = check("RunReset", QStringLiteral("--reset"));
	auto* runNoStates = check("RunNoStates", QStringLiteral("--no-states"));
	auto* runNoLogs = check("RunNoLogs", QStringLiteral("--no-logs"));
	auto* runExtra = line("RunExtraParameters", "runExtra");
	auto* runRow = new QHBoxLayout;
	for (QWidget* w : std::initializer_list<QWidget*>{ runReset, runNoStates, runNoLogs, runExtra })
		runRow->addWidget(w);
	form->addRow(QStringLiteral("Run:"), runRow);
	auto* generateOnly = check("CompileGenerateOnly", QStringLiteral("--only-generate"));
	auto* compileExtra = line("CompileExtraParameters", "compileExtra");
	auto* compileRow = new QHBoxLayout;
	compileRow->addWidget(generateOnly);
	compileRow->addWidget(compileExtra);
	form->addRow(QStringLiteral("Compile:"), compileRow);
	auto* uploadExtra = line("UploadExtraParameters", "uploadExtra");
	form->addRow(QStringLiteral("Upload:"), uploadExtra);
	auto* logsReset = check("LogsReset", QStringLiteral("--reset"));
	auto* logsNoStates = check("LogsNoStates", QStringLiteral("--no-states"));
	auto* logsExtra = line("LogsExtraParameters", "logsExtra");
	auto* logsRow = new QHBoxLayout;
	for (QWidget* w : std::initializer_list<QWidget*>{ logsReset, logsNoStates, logsExtra })
		logsRow->addWidget(w);
	form->addRow(QStringLiteral("Logs:"), logsRow);
	auto* cleanExtra = line("CleanExtraParameters", "cleanExtra");
	form->addRow(QStringLiteral("Clean:"), cleanExtra);
	auto* clearOnStart = new QCheckBox(QStringLiteral("Clear the console before each command"), commandsPage);
	clearOnStart->setObjectName(QStringLiteral("clearOnStart"));
	clearOnStart->setChecked(optionBool(p, "IntConsoleClearOnStart", true));
	form->addRow(clearOnStart);
	tabs->addTab(commandsPage, QStringLiteral("ESPHome"));

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	const std::string s = key(p);
	QStringList depList;
	for (int i = 0; i < deps->count(); ++i)
		depList << deps->item(i)->text();
	setDependencies(p, depList);
	ini().setInt(s, "NppAutosave", autosaveBox->currentIndex());
	ini().setInt(s, "ESPHomeLogLevel", level->currentIndex());
	ini().set(s, "ESPHomeTargetDevice", key(target->currentText()));
	ini().set(s, "ESPHomeExtraParameters", key(globalExtra->text()));
	ini().setBool(s, "RunReset", runReset->isChecked());
	ini().setBool(s, "RunNoStates", runNoStates->isChecked());
	ini().setBool(s, "RunNoLogs", runNoLogs->isChecked());
	ini().set(s, "RunExtraParameters", key(runExtra->text()));
	ini().setBool(s, "CompileGenerateOnly", generateOnly->isChecked());
	ini().set(s, "CompileExtraParameters", key(compileExtra->text()));
	ini().set(s, "UploadExtraParameters", key(uploadExtra->text()));
	ini().setBool(s, "LogsReset", logsReset->isChecked());
	ini().setBool(s, "LogsNoStates", logsNoStates->isChecked());
	ini().set(s, "LogsExtraParameters", key(logsExtra->text()));
	ini().set(s, "CleanExtraParameters", key(cleanExtra->text()));
	ini().setBool(s, "IntConsoleClearOnStart", clearOnStart->isChecked());
	ini().save();
	refreshWindows();
}

void openProjectFiles()
{
	if (!checkProject())
		return;
	const QString p = currentProject();
	for (const QString& d : dependencies(p))
		if (QFileInfo::exists(d))
			openFile(d);
	openFile(p);
}

QString projectDir() { return currentProject().isEmpty() ? QDir::homePath() : QFileInfo(currentProject()).absolutePath(); }

void startTerminal()
{
	for (const char* term : { "x-terminal-emulator", "gnome-terminal", "konsole", "xfce4-terminal", "xterm" })
	{
		const QString p = QStandardPaths::findExecutable(QLatin1String(term));
		if (!p.isEmpty() && QProcess::startDetached(p, {}, projectDir()))
			return;
	}
	nplx::messageBox("NppESPHome", "No terminal program was found.", true);
}

void startExplorer() { QDesktopServices::openUrl(QUrl::fromLocalFile(projectDir())); }
void startHelp() { nplx::openUrl("https://esphome.io/"); }

// upstream StartUpgrade: pip beside esphome first (its own environment), else pipx, else pip on the PATH
void startUpgrade()
{
	const QString esphome = esphomeProgram();
	QString program;
	QStringList args;
	const QString besidePip = esphome.isEmpty() ? QString() : QFileInfo(QFileInfo(esphome).canonicalFilePath()).absolutePath() + QStringLiteral("/pip");
	if (!besidePip.isEmpty() && QFileInfo(besidePip).isExecutable())
	{
		program = besidePip;
		args = { QStringLiteral("--disable-pip-version-check"), QStringLiteral("--no-input"), QStringLiteral("install"), QStringLiteral("--upgrade"), QStringLiteral("esphome") };
	}
	else if (!(program = QStandardPaths::findExecutable(QStringLiteral("pipx"))).isEmpty())
		args = { QStringLiteral("upgrade"), QStringLiteral("esphome") };
	else if (!(program = QStandardPaths::findExecutable(QStringLiteral("pip"))).isEmpty())
		args = { QStringLiteral("--disable-pip-version-check"), QStringLiteral("--no-input"), QStringLiteral("install"), QStringLiteral("--upgrade"), QStringLiteral("esphome") };
	else
	{
		nplx::messageBox("NppESPHome", "pip was not found.", true);
		return;
	}
	setConsoleVisible(true);
	g_console->start(program, args, QDir::homePath(), QStringLiteral("Upgrade ESPHome"), true);
}

void openConfigFile()
{
	ini().save();
	openFile(QString::fromStdString(ini().path()));
}

// ---------------------------------------------------------------------------------------------------------------
// the project and template window

QString templatesPath()
{
	const QString dir = QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/NppESPHome");
	QDir().mkpath(dir);
	const QString path = dir + QStringLiteral("/NppESPHome.xml");
	if (!QFileInfo::exists(path))
		QFile::copy(pluginDir() + QStringLiteral("/NppESPHome.xml"), path);
	return path;
}

struct Template
{
	QString name, category, help, description, yaml;
};

QList<Template> loadTemplates()
{
	QList<Template> out;
	QFile f(templatesPath());
	if (!f.open(QIODevice::ReadOnly))
		return out;
	QXmlStreamReader xml(&f);
	Template t;
	bool inComponent = false;
	while (!xml.atEnd())
	{
		xml.readNext();
		if (xml.isStartElement())
		{
			const auto name = xml.name();
			if (name == QLatin1String("Component"))
			{
				t = Template();
				inComponent = true;
			}
			else if (inComponent && name == QLatin1String("Name"))
				t.name = xml.readElementText().trimmed();
			else if (inComponent && name == QLatin1String("Category"))
				t.category = xml.readElementText().trimmed();
			else if (inComponent && name == QLatin1String("OnlineHelp"))
				t.help = xml.readElementText().trimmed();
			else if (inComponent && name == QLatin1String("Description"))
				t.description = xml.readElementText().trimmed();
			else if (inComponent && name == QLatin1String("YAML"))
			{
				t.yaml = xml.readElementText();
				while (t.yaml.startsWith(QLatin1Char('\n')) || t.yaml.startsWith(QLatin1Char('\r')))
					t.yaml.remove(0, 1);
			}
		}
		else if (xml.isEndElement() && xml.name() == QLatin1String("Component"))
		{
			inComponent = false;
			if (!t.name.isEmpty())
				out << t;
		}
	}
	return out;
}

// upstream InsertTemplate: the YAML at the selection, indented as the caret's line
void insertTemplate(const Template& t)
{
	QString yaml = t.yaml;
	const auto pos = host().sci(SCI_GETSELECTIONSTART);
	const auto line = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos));
	const auto column = host().sci(SCI_GETCOLUMN, static_cast<WPARAM>(pos));
	const auto indent = host().sci(SCI_GETLINEINDENTATION, static_cast<WPARAM>(line));
	if (column > 0 && column <= indent)
	{
		QStringList lines = yaml.split(QLatin1Char('\n'));
		for (int i = 1; i < lines.size(); ++i)
			if (!lines[i].isEmpty())
				lines[i] = QString(static_cast<int>(column), QLatin1Char(' ')) + lines[i];
		yaml = lines.join(QLatin1Char('\n'));
	}
	const int eol = static_cast<int>(host().sci(SCI_GETEOLMODE));
	if (eol == SC_EOL_CRLF)
		yaml.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
	const QByteArray bytes = yaml.toUtf8();
	host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(bytes.constData()));
	host().sci(SCI_GRABFOCUS);
}

class ProjectWindow : public QWidget
{
public:
	QTreeWidget* projectTree;
	QTreeWidget* templateTree;
	QLineEdit* search;
	QLabel* description;
	QList<Template> templates;
	bool visible = false;

	ProjectWindow()
	{
		setObjectName(QStringLiteral("ESPHomeProjects"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		auto* splitter = new QSplitter(Qt::Vertical, this);
		layout->addWidget(splitter);
		auto* top = new QWidget(splitter);
		auto* topLayout = new QVBoxLayout(top);
		topLayout->setContentsMargins(0, 0, 0, 0);
		auto* bar = new QHBoxLayout;
		auto button = [this, bar](const QString& text, const QString& tip, const char* name, void (*fn)()) {
			auto* b = new QToolButton(this);
			if (const QIcon icon = nplx::icon(text); !icon.isNull())
				b->setIcon(icon);
			else
				b->setText(text);
			b->setToolTip(tip);
			b->setObjectName(QLatin1String(name));
			b->setAutoRaise(true);
			connect(b, &QToolButton::clicked, this, [fn] { fn(); });
			bar->addWidget(b);
		};
		button(QStringLiteral("plus"), QStringLiteral("Add project"), "add", addProject);
		button(QStringLiteral("minus"), QStringLiteral("Remove project"), "remove", removeProject);
		button(QStringLiteral("gear"), QStringLiteral("Configure project"), "configure", configureProject);
		button(QStringLiteral("Open"), QStringLiteral("Open the project file and its dependencies"), "openAll", openProjectFiles);
		button(QStringLiteral("Run"), QStringLiteral("Run"), "run", [] { runCommand(SC_RUN); });
		button(QStringLiteral("Compile"), QStringLiteral("Compile"), "compile", [] { runCommand(SC_COMPILE); });
		button(QStringLiteral("Config"), QStringLiteral("Config: validate and show the configuration"), "config", [] { runCommand(SC_CONFIG); });
		button(QStringLiteral("Upload"), QStringLiteral("Upload"), "upload", [] { runCommand(SC_UPLOAD); });
		button(QStringLiteral("Logs"), QStringLiteral("Show logs"), "logs", [] { runCommand(SC_LOGS); });
		button(QStringLiteral("Clean"), QStringLiteral("Clean"), "clean", [] { runCommand(SC_CLEAN); });
		button(QStringLiteral("terminal"), QStringLiteral("Terminal in the project folder"), "terminal", startTerminal);
		button(QStringLiteral("folder"), QStringLiteral("File manager in the project folder"), "explorer", startExplorer);
		bar->addStretch(1);
		topLayout->addLayout(bar);
		projectTree = new QTreeWidget(top);
		projectTree->setObjectName(QStringLiteral("projectTree"));
		projectTree->setHeaderHidden(true);
		topLayout->addWidget(projectTree);
		auto* bottom = new QWidget(splitter);
		auto* bottomLayout = new QVBoxLayout(bottom);
		bottomLayout->setContentsMargins(0, 0, 0, 0);
		search = new QLineEdit(bottom);
		search->setObjectName(QStringLiteral("search"));
		search->setPlaceholderText(QStringLiteral("Search templates"));
		search->setClearButtonEnabled(true);
		bottomLayout->addWidget(search);
		templateTree = new QTreeWidget(bottom);
		templateTree->setObjectName(QStringLiteral("templateTree"));
		templateTree->setHeaderHidden(true);
		templateTree->setContextMenuPolicy(Qt::CustomContextMenu);
		bottomLayout->addWidget(templateTree, 1);
		description = new QLabel(bottom);
		description->setObjectName(QStringLiteral("description"));
		description->setWordWrap(true);
		bottomLayout->addWidget(description);
		connect(projectTree, &QTreeWidget::itemClicked, this, [](QTreeWidgetItem* item) {
			const QString project = item->parent() ? item->parent()->data(0, Qt::UserRole).toString() : item->data(0, Qt::UserRole).toString();
			if (project != currentProject())
				setCurrent(project);
		});
		connect(projectTree, &QTreeWidget::itemDoubleClicked, this, [](QTreeWidgetItem* item) { openFile(item->data(0, Qt::UserRole).toString()); });
		connect(search, &QLineEdit::textChanged, this, [this] { fillTemplates(); });
		connect(templateTree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
			const int i = item ? item->data(0, Qt::UserRole).toInt() : -1;
			description->setText(i >= 0 && i < templates.size() ? templates[i].description : QString());
		});
		connect(templateTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
			const int i = item->data(0, Qt::UserRole).toInt();
			if (item->childCount() == 0 && i >= 0 && i < templates.size())
				insertTemplate(templates[i]);
		});
		connect(templateTree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
			QTreeWidgetItem* item = templateTree->itemAt(pos);
			const int i = item ? item->data(0, Qt::UserRole).toInt() : -1;
			QMenu menu(this);
			if (item && item->childCount() == 0 && i >= 0 && i < templates.size())
			{
				const Template t = templates[i];
				menu.addAction(QStringLiteral("Insert"), this, [t] { insertTemplate(t); });
				menu.addAction(QStringLiteral("Online help"), this, [t] { QDesktopServices::openUrl(QUrl(t.help)); })->setEnabled(!t.help.isEmpty());
				menu.addSeparator();
			}
			menu.addAction(QStringLiteral("Edit the template library"), this, [] { openFile(templatesPath()); });
			menu.addAction(QStringLiteral("Reload the template library"), this, [this] {
				templates = loadTemplates();
				fillTemplates();
			});
			menu.exec(templateTree->viewport()->mapToGlobal(pos));
		});
		templates = loadTemplates();
		fillTemplates();
		refresh();
	}

	void refresh()
	{
		projectTree->clear();
		const QString current = currentProject();
		for (const QString& p : projects())
		{
			auto* item = new QTreeWidgetItem(projectTree, { friendlyName(p) });
			item->setData(0, Qt::UserRole, p);
			item->setToolTip(0, p);
			QFont f = item->font(0);
			f.setBold(p == current);
			item->setFont(0, f);
			for (const QString& d : dependencies(p))
			{
				auto* child = new QTreeWidgetItem(item, { QFileInfo(d).fileName() });
				child->setData(0, Qt::UserRole, d);
				child->setToolTip(0, d);
			}
			item->setExpanded(p == current);
			if (p == current)
				projectTree->setCurrentItem(item);
		}
	}

	void fillTemplates()
	{
		templateTree->clear();
		const QString filter = search->text().trimmed();
		QMap<QString, QTreeWidgetItem*> categories;
		for (int i = 0; i < templates.size(); ++i)
		{
			const Template& t = templates[i];
			if (!filter.isEmpty() && !t.name.contains(filter, Qt::CaseInsensitive) && !t.category.contains(filter, Qt::CaseInsensitive)
				&& !t.description.contains(filter, Qt::CaseInsensitive))
				continue;
			QTreeWidgetItem*& cat = categories[t.category];
			if (!cat)
			{
				cat = new QTreeWidgetItem(templateTree, { t.category.isEmpty() ? QStringLiteral("Other") : t.category });
				cat->setData(0, Qt::UserRole, -1);
			}
			auto* item = new QTreeWidgetItem(cat, { t.name });
			item->setData(0, Qt::UserRole, i);
			item->setToolTip(0, t.description);
		}
		templateTree->sortItems(0, Qt::AscendingOrder);
		if (!filter.isEmpty())
			templateTree->expandAll();
	}
};

QPointer<ProjectWindow> g_window;

void setWindowVisible(bool show)
{
	if (!g_window)
	{
		if (!show)
			return;
		g_window = new ProjectWindow;
		static DockedWidgetData dock;
		dock.hClient = g_window;
		dock.pszName = "ESPHome";
		dock.dlgID = CMD_PROJECT_WINDOW;
		dock.uMask = DWS_DF_CONT_LEFT;
		dock.pszModuleName = "NppESPHome.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
	}
	g_window->visible = show;
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_window.data()));
	host().setMenuCheck(g_funcs[CMD_PROJECT_WINDOW], show);
	ini().setBool(kGeneral, "ProjectWindow", show);
	ini().save();
}

void refreshWindows()
{
	if (g_window)
		g_window->refresh();
}

// upstream: activating a project file or one of its dependencies makes its project current
void followActiveDocument()
{
	const QString path = QString::fromStdString(host().currentPath());
	if (path.isEmpty() || path == currentProject())
		return;
	const QStringList list = projects();
	if (list.contains(path))
	{
		setCurrent(path);
		return;
	}
	const QString current = currentProject();
	if (!current.isEmpty() && dependencies(current).contains(path))
		return;
	for (const QString& p : list)
		if (dependencies(p).contains(path))
		{
			setCurrent(p);
			return;
		}
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "By Andrea Tiburzi. Mozilla Public License 2.0.\nESPHome projects, commands and YAML templates. Needs ESPHome (esphome on the PATH).");
}

FuncItem* menuItems()
{
	struct Item { int cmd; const char* name; void (*fn)(); ShortcutKey* key; };
	const Item items[] = {
		{ CMD_ADD, "Add a new existing ESPHome project", addProject, nullptr },
		{ CMD_REMOVE, "Remove current selected project", removeProject, nullptr },
		{ CMD_SELECT, "Select current ESPHome project...", selectProject, &g_keySelect },
		{ CMD_CONFIGURE, "Configure Project...", configureProject, &g_keyConfigure },
		{ CMD_OPEN_FILES, "Open Project file and dependencies", openProjectFiles, nullptr },
		{ CMD_RUN, "Run", [] { runCommand(SC_RUN); }, &g_keyRun },
		{ CMD_COMPILE, "Compile", [] { runCommand(SC_COMPILE); }, &g_keyCompile },
		{ CMD_CONFIG, "Config", [] { runCommand(SC_CONFIG); }, nullptr },
		{ CMD_UPLOAD, "Upload", [] { runCommand(SC_UPLOAD); }, &g_keyUpload },
		{ CMD_LOGS, "Show Logs", [] { runCommand(SC_LOGS); }, nullptr },
		{ CMD_CLEAN, "Clean", [] { runCommand(SC_CLEAN); }, nullptr },
		{ CMD_CLEAN_ALL, "Clean All", [] { runCommand(SC_CLEAN_ALL); }, nullptr },
		{ CMD_HELP, "Show ESPHome online documentation", startHelp, &g_keyHelp },
		{ CMD_UPGRADE, "Check and upgrade ESPHome version", startUpgrade, nullptr },
		{ CMD_TERMINAL, "Open a terminal in the current project folder", startTerminal, nullptr },
		{ CMD_EXPLORER, "Open a file manager in the current project folder", startExplorer, nullptr },
		{ CMD_PROJECT_WINDOW, "Hide/Show ESPHome plugin window", [] { setWindowVisible(!g_window || !g_window->visible); }, nullptr },
		{ CMD_CONSOLE, "Hide/Show ESPHome console window", [] { setConsoleVisible(!g_console || !g_console->visible); }, nullptr },
		{ CMD_OPEN_CONFIG, "Open Plugin Configuration File", openConfigFile, nullptr },
		{ CMD_ABOUT, "About...", about, nullptr },
	};
	for (const Item& i : items)
	{
		nplx::setItemName(g_funcs[i.cmd], i.name);
		g_funcs[i.cmd]._pFunc = i.fn;
		g_funcs[i.cmd]._pShKey = i.key;
	}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
		return;
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			if (ini().getBool(kGeneral, "ProjectWindow", false))
				setWindowVisible(true);
			if (ini().getBool(kGeneral, "ConsoleWindow", false))
				setConsoleVisible(true);
			break;
		case NPPN_BUFFERACTIVATED:
			followActiveDocument();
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
NPLX_PLUGIN_EXPORT const char* nplxESPHomeParse(const char* path)
{
	static std::string out;
	const ProjectInfo info = parseProject(QString::fromUtf8(path));
	QStringList lines{ info.valid ? QStringLiteral("valid") : QStringLiteral("invalid: ") + info.error, info.name, info.friendlyName, info.platform, info.board };
	lines += info.dependencies;
	out = lines.join(QLatin1Char('\n')).toStdString();
	return out.c_str();
}

NPLX_PLUGIN_EXPORT bool nplxESPHomeAdd(const char* path) { return addProjectFile(QString::fromUtf8(path), true); }

NPLX_PLUGIN_EXPORT const char* nplxESPHomeArgs(int command)
{
	static std::string out;
	out = commandArgs(currentProject(), command).join(QLatin1Char(' ')).toStdString();
	return out.c_str();
}

NPLX_PLUGIN_EXPORT void nplxESPHomeRunIn(const char* program, const char* args)
{
	setConsoleVisible(true);
	g_console->start(QString::fromUtf8(program), QProcess::splitCommand(QString::fromUtf8(args)), QDir::tempPath(), QStringLiteral("Test"), true);
}

NPLX_PLUGIN_ENTRY_POINTS("NppESPHome", menuItems(), CMD_COUNT, onNotify, onMessage)
