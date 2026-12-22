// GPL v2 or later; see Console.h. Upstream's ConsoleDialog and PythonConsole.
#include "Console.h"

#include "Config.h"
#include "NplxPluginKit.h"
#include "NplxIcons.h"
#include "NplxTheme.h"
#include "PluginDockingQt.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QThread>
#include <QVBoxLayout>

using nplx::host;

namespace pyscr
{
namespace
{
enum Style { Output = 0, Error, Echo, OutputLink, ErrorLink, WarningLink }; // styles of the view

struct Link
{
	int start = 0; // of the file name in the line
	int end = 0;
	int line = 0;  // from 1
	bool warning = false;
	QString file;
};

// "  File "x", line n" of Python, "x(n): error" and "x(n,m): warning" of MSBuild, "x:n: error" and "x:n:m: warning" of gcc
bool findLink(const QString& line, Link& r)
{
	static const QRegularExpression forms[] = {
		QRegularExpression(QStringLiteral("^\\s*File \"([^\"]+)\", line (\\d+)")),
		QRegularExpression(QStringLiteral("^ *([^\\s():*?\"<>|][^():*?\"<>|]*)\\((\\d+)(?:,\\d+)?\\): ?(\\w*)")),
		QRegularExpression(QStringLiteral("^((?:\\\\.|[^\\s:*?\"<>|\\\\])+):(\\d+):(?:\\d+:)? ?(\\w*)")),
	};
	for (const auto& form : forms)
		if (const auto m = form.match(line); m.hasMatch())
		{
			r.start = static_cast<int>(m.capturedStart(1));
			r.end = static_cast<int>(m.capturedEnd(1));
			r.line = m.captured(2).toInt();
			r.warning = m.captured(3).startsWith(QLatin1String("warning"));
			r.file = m.captured(1).replace(QStringLiteral("\\ "), QStringLiteral(" "));
			return r.line > 0 && !r.file.startsWith(QLatin1Char('<'));
		}
	return false;
}

DockedWidgetData g_dock;
}

Console::Console(QWidget* mainWindow) : QObject(mainWindow)
{
	_panel = new QWidget(nullptr);
	_panel->setObjectName(QStringLiteral("PythonScriptConsole"));
	_view = reinterpret_cast<QWidget*>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, reinterpret_cast<LPARAM>(_panel.data())));
	_view->setObjectName(QStringLiteral("output"));
	_view->installEventFilter(this);
	connect(_view, SIGNAL(notify(Scintilla::NotificationData*)), this, SLOT(notified(Scintilla::NotificationData*)));
	_prompt = new QLabel(QStringLiteral(">>>"), _panel);
	_input = new QComboBox(_panel);
	_input->setObjectName(QStringLiteral("input"));
	_input->setEditable(true);
	_input->setInsertPolicy(QComboBox::NoInsert);
	_input->setCompleter(nullptr);
	_input->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	_input->lineEdit()->installEventFilter(this);
	_run = new QPushButton(QStringLiteral("Run"), _panel);
	_run->setObjectName(QStringLiteral("run"));
	_run->setFocusPolicy(Qt::TabFocus);
	connect(_run, &QPushButton::clicked, this, [this] { _running ? stop() : runLine(); });
	auto* layout = new QVBoxLayout(_panel);
	layout->setContentsMargins(2, 2, 2, 2);
	layout->setSpacing(4);
	layout->addWidget(_view, 1);
	auto* row = new QHBoxLayout;
	row->addWidget(_prompt);
	row->addWidget(_input, 1);
	row->addWidget(_run);
	layout->addLayout(row);
	_view->show();
	_panel->installEventFilter(this);

	sci(SCI_USEPOPUP, 0);
	sci(SCI_SETILEXER, 0, 0);
	for (int m = 0; m < 5; ++m)
		sci(SCI_SETMARGINWIDTHN, m, 0);
	sci(SCI_SETUNDOCOLLECTION, 0);
	sci(SCI_SETREADONLY, 1);
	sci(SCI_SETWRAPMODE, SC_WRAP_CHAR);
	sci(SCI_SETCARETLINEVISIBLEALWAYS, 0);
	setColours();
}

ptrdiff_t Console::sci(unsigned message, size_t w, ptrdiff_t l) const { return host().sciOn(_view, message, w, l); }

void Console::setColours()
{
	const auto rgb = [](const QColor& c) { return c.red() | c.green() << 8 | c.blue() << 16; };
	const LRESULT fore = host().sci(SCI_STYLEGETFORE, STYLE_DEFAULT), back = host().sci(SCI_STYLEGETBACK, STYLE_DEFAULT);
	sci(SCI_STYLESETFORE, STYLE_DEFAULT, fore);
	sci(SCI_STYLESETBACK, STYLE_DEFAULT, back);
	sci(SCI_STYLECLEARALL);
	sci(SCI_SETCARETFORE, static_cast<size_t>(fore));
	sci(SCI_SETCARETLINEVISIBLE, 0);
	const int custom = config().colour("CUSTOMCONSOLEERRORCOLOR"), echo = config().colour("COLORIZEOUTPUT");
	const int error = custom >= 0 ? custom : rgb(nplx::errorColor());
	sci(SCI_STYLESETFORE, Error, error);
	sci(SCI_STYLESETFORE, ErrorLink, error);
	sci(SCI_STYLESETFORE, OutputLink, error);
	sci(SCI_STYLESETFORE, WarningLink, rgb(nplx::darkTheme() ? QColor(0xe0, 0xb0, 0x50) : QColor(0x90, 0x60, 0x00)));
	if (echo >= 0)
		sci(SCI_STYLESETFORE, Echo, echo);
	for (int s : { OutputLink, ErrorLink, WarningLink })
	{
		sci(SCI_STYLESETUNDERLINE, s, 1);
		sci(SCI_STYLESETHOTSPOT, s, 1);
	}
}

void Console::write(std::string_view text, bool error)
{
	bool wait = false;
	{
		std::lock_guard lock(_mutex);
		const int style = error ? Error : _running ? Echo : Output;
		if (!_pending.empty() && _pending.back().style == style)
			_pending.back().text += text;
		else
			_pending.push_back({ std::string(text), style });
		_pendingSize += text.size();
		wait = _pendingSize > (1 << 20) && QThread::currentThread() != thread(); // the script must not outrun the display
		if (!_posted)
		{
			_posted = true;
			QMetaObject::invokeMethod(this, [this] { flush(); }, Qt::QueuedConnection);
		}
	}
	if (wait)
		QMetaObject::invokeMethod(this, [this] { flush(); }, Qt::BlockingQueuedConnection);
}

void Console::flush()
{
	std::vector<Piece> pieces;
	{
		std::lock_guard lock(_mutex);
		if (_pending.empty())
		{
			_posted = false;
			return;
		}
		pieces.swap(_pending);
		_pendingSize = 0;
		_posted = false;
	}
	bool error = false;
	for (const Piece& p : pieces)
	{
		append(p.text, p.style);
		error |= p.style == Error;
	}
	parseLines();
	sci(SCI_SCROLLTOEND);
	if (error && !shown() && config().flag("OPENCONSOLEONERROR"))
		nplx::post([this] { show(); }); // not from inside a notification of the editor
}

void Console::append(std::string_view text, int style)
{
	const ptrdiff_t from = sci(SCI_GETLENGTH);
	sci(SCI_SETREADONLY, 0);
	sci(SCI_APPENDTEXT, text.size(), reinterpret_cast<ptrdiff_t>(text.data()));
	sci(SCI_SETREADONLY, 1);
	sci(SCI_STARTSTYLING, static_cast<size_t>(from));
	sci(SCI_SETSTYLING, static_cast<size_t>(sci(SCI_GETLENGTH) - from), style);
}

void Console::parseLines()
{
	const ptrdiff_t last = sci(SCI_GETLINECOUNT) - 1; // the last one is not complete
	ptrdiff_t line = sci(SCI_LINEFROMPOSITION, static_cast<size_t>(_parsed));
	for (; line < last; ++line)
	{
		const ptrdiff_t from = sci(SCI_POSITIONFROMLINE, static_cast<size_t>(line));
		const ptrdiff_t length = sci(SCI_LINELENGTH, static_cast<size_t>(line));
		if (length > 4096)
			continue;
		QByteArray b(length + 1, '\0');
		sci(SCI_GETLINE, static_cast<size_t>(line), reinterpret_cast<ptrdiff_t>(b.data()));
		b.chop(1);
		Link l;
		const QString text = QString::fromUtf8(b);
		if (!findLink(text, l))
			continue;
		const auto at = [&](int i) { return from + text.left(i).toUtf8().size(); };
		const bool error = sci(SCI_GETSTYLEAT, static_cast<size_t>(at(l.start))) == Error;
		sci(SCI_STARTSTYLING, static_cast<size_t>(at(l.start)));
		sci(SCI_SETSTYLING, static_cast<size_t>(at(l.end) - at(l.start)), l.warning ? WarningLink : error ? ErrorLink : OutputLink);
	}
	_parsed = sci(SCI_POSITIONFROMLINE, static_cast<size_t>(last));
}

void Console::openAt(ptrdiff_t position)
{
	const ptrdiff_t line = sci(SCI_LINEFROMPOSITION, static_cast<size_t>(position));
	QByteArray b(sci(SCI_LINELENGTH, static_cast<size_t>(line)) + 1, '\0');
	sci(SCI_GETLINE, static_cast<size_t>(line), reinterpret_cast<ptrdiff_t>(b.data()));
	b.chop(1);
	Link l;
	if (!findLink(QString::fromUtf8(b), l) || !QFileInfo(l.file).isFile())
		return;
	nplx::post([file = QFileInfo(l.file).absoluteFilePath().toStdString(), at = l.line - 1] {
		if (!host().npp(NPPM_SWITCHTOFILE_UTF8, 0, reinterpret_cast<LPARAM>(file.c_str())))
			host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(file.c_str()));
		host().sci(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<WPARAM>(at));
		host().sci(SCI_GOTOLINE, static_cast<WPARAM>(at));
		static_cast<QWidget*>(host().currentView())->setFocus();
	});
}

void Console::notified(Scintilla::NotificationData* n)
{
	const auto* scn = reinterpret_cast<const SCNotification*>(n);
	if (scn->nmhdr.code == SCN_HOTSPOTCLICK)
		openAt(scn->position);
}

void Console::clear()
{
	{
		std::lock_guard lock(_mutex);
		_pending.clear();
		_pendingSize = 0;
	}
	sci(SCI_SETREADONLY, 0);
	sci(SCI_CLEARALL);
	sci(SCI_SETREADONLY, 1);
	_parsed = 0;
}

void Console::show()
{
	if (!_panel)
		return;
	if (!_registered)
	{
		_registered = true;
		static const std::string icon = nplx::iconFile(QStringLiteral("script"));
		g_dock.hClient = _panel.data();
		g_dock.pszName = "Python";
		g_dock.dlgID = 1; // Show Console
		g_dock.uMask = DWS_DF_CONT_BOTTOM;
		g_dock.pszModuleName = "PythonScript.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_dock));
	}
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(_panel.data()));
	if (visibleChanged)
		visibleChanged(true);
}

void Console::hide()
{
	if (_panel && _registered)
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(_panel.data()));
	if (visibleChanged)
		visibleChanged(false);
}

bool Console::shown() const { return _panel && _registered && _panel->isVisible(); }

void Console::setPrompt(bool more)
{
	_prompt->setText(more ? QStringLiteral("...") : QStringLiteral(">>>"));
}

void Console::setRunning(bool running)
{
	{
		std::lock_guard lock(_mutex);
		_running = running;
	}
	_run->setText(running ? QStringLiteral("Stop") : QStringLiteral("Run"));
}

void Console::runLine()
{
	if (_running)
		return;
	const QString line = _input->currentText();
	if (!line.trimmed().isEmpty())
	{
		if (const int old = _input->findText(line, Qt::MatchExactly | Qt::MatchCaseSensitive); old >= 0)
			_input->removeItem(old);
		_input->addItem(line);
		if (_input->count() > 100)
			_input->removeItem(0);
	}
	_history = -1;
	_input->setCurrentIndex(-1);
	_input->setEditText({});
	flush();
	append((config().flag("ADDEXTRALINETOOUTPUT") ? "\n" : "") + (_prompt->text() + QLatin1Char(' ') + line).toStdString() + "\n", Output);
	sci(SCI_SCROLLTOEND);
	setRunning(true);
	run(line.toStdString());
}

bool Console::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == _input->lineEdit() && (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride))
	{
		auto* e = static_cast<QKeyEvent*>(event);
		const int key = e->key();
		const bool mine = key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Escape;
		if (!mine || (e->modifiers() & ~Qt::KeypadModifier))
			return false;
		if (event->type() == QEvent::ShortcutOverride)
		{
			e->accept();
			return false;
		}
		if (key == Qt::Key_Escape)
			static_cast<QWidget*>(host().currentView())->setFocus();
		else if (key == Qt::Key_Up || key == Qt::Key_Down)
		{
			const int n = _input->count();
			if (_history < 0)
				_draft = _input->currentText();
			int at = _history < 0 ? n : _history;
			at += key == Qt::Key_Up ? -1 : 1;
			if (at < 0 || n == 0)
				return true;
			_history = at >= n ? -1 : at;
			_input->setCurrentIndex(-1); // the list keeps its order
			_input->setEditText(at >= n ? _draft : _input->itemText(at));
		}
		else
			runLine();
		return true;
	}
	if (watched == _view && event->type() == QEvent::ContextMenu)
	{
		QMenu menu;
		menu.setObjectName(QStringLiteral("PythonScriptConsoleMenu"));
		menu.addAction(QStringLiteral("Select all"), this, [this] { sci(SCI_SELECTALL); });
		menu.addAction(QStringLiteral("Copy"), this, [this] {
			if (sci(SCI_GETSELECTIONEMPTY))
				sci(SCI_COPYALLOWLINE);
			else
				sci(SCI_COPY);
		});
		menu.addAction(QStringLiteral("Clear"), this, [this] { clear(); });
		menu.exec(static_cast<QContextMenuEvent*>(event)->globalPos());
		return true;
	}
	if (watched == _panel && (event->type() == QEvent::Show || event->type() == QEvent::Hide) && visibleChanged)
		visibleChanged(event->type() == QEvent::Show);
	return QObject::eventFilter(watched, event);
}
}
