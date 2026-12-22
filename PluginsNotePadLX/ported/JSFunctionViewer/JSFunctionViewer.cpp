// NotePadLX rewrite of JSFunctionViewer 1.1.0 by David Sover (C#, GNU GPL v3).
//
// Select the name of a JavaScript function where it is called: the function ("function name(" ... its closing
// brace) is shown in a docked panel, from the current document or from the external scripts it loads
// (<script src="..."></script>); Go to function selects it there, Up and Down find the previous and next use of the
// name; Stay keeps the panel open when the selection is not a function.
//
// NPLX: a rewrite in Qt of upstream's Main.cs and frmMyDlg; the current document read from the editor (upstream: from
// the file on disk, so unsaved changes are seen); Go to function, Up and Down done directly (upstream: through the
// Find dialog and the clipboard, with SendKeys). Not taken over: the toolbar button.

#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
FuncItem g_funcs[1];
bool g_enabled = false;

// upstream TrimFunction: up to the brace that closes the first one
QString trimFunction(const QString& text)
{
	int layers = 0;
	for (qsizetype i = 9; i < text.size(); ++i)
	{
		if (text[i] == QLatin1Char('{'))
			++layers;
		else if (text[i] == QLatin1Char('}') && --layers == 0)
			return text.left(i + 1);
	}
	return text;
}

// upstream FixFunction: the last line's indentation taken off the other lines
QString fixFunction(const QString& text)
{
	QStringList lines = text.split(QLatin1Char('\n'));
	for (QString& l : lines)
		if (l.endsWith(QLatin1Char('\r')))
			l.chop(1);
	QString indent;
	for (QChar c : lines.back())
	{
		if (c != QLatin1Char(' ') && c != QLatin1Char('\t'))
			break;
		indent += c;
	}
	for (int i = 1; i < lines.size(); ++i)
	{
		int n = 0;
		while (n < indent.size() && n < lines[i].size() && lines[i][n] == indent[n])
			++n;
		lines[i] = lines[i].mid(n);
	}
	return lines.join(QLatin1Char('\n'));
}

// upstream GetExternalFiles: src="x" followed directly by ></script>
QStringList externalFiles(const QString& text, const QString& folder)
{
	QStringList out;
	static const QRegularExpression re(QStringLiteral("src=\"([^\"]*)\"></script>"));
	for (auto it = re.globalMatch(text); it.hasNext();)
	{
		const QString src = it.next().captured(1);
		if (src.contains(QLatin1String("://")))
			continue;
		out << (QFileInfo(src).isAbsolute() ? src : QDir(folder).absoluteFilePath(src));
	}
	return out;
}

class Panel : public QWidget
{
public:
	QLabel* source;
	QPlainTextEdit* text;
	QPushButton *goTo, *up, *down;
	QCheckBox* stay;
	QString file;   // empty: the current document
	QString name;
	bool shown = false;

	Panel()
	{
		setObjectName(QStringLiteral("JSFunctionViewer"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		auto* bar = new QHBoxLayout;
		goTo = new QPushButton(QStringLiteral("Go to function"), this);
		goTo->setObjectName(QStringLiteral("goTo"));
		up = new QPushButton(QStringLiteral("Up"), this);
		up->setObjectName(QStringLiteral("up"));
		down = new QPushButton(QStringLiteral("Down"), this);
		down->setObjectName(QStringLiteral("down"));
		stay = new QCheckBox(QStringLiteral("Stay"), this);
		stay->setObjectName(QStringLiteral("stay"));
		auto* close = new QPushButton(QStringLiteral("X"), this);
		close->setObjectName(QStringLiteral("close"));
		close->setMaximumWidth(28);
		for (QWidget* w : std::initializer_list<QWidget*>{ goTo, up, down, stay })
			bar->addWidget(w);
		bar->addStretch(1);
		bar->addWidget(close);
		layout->addLayout(bar);
		source = new QLabel(this);
		source->setObjectName(QStringLiteral("source"));
		layout->addWidget(source);
		text = new QPlainTextEdit(this);
		text->setObjectName(QStringLiteral("function"));
		text->setReadOnly(true);
		text->setLineWrapMode(QPlainTextEdit::NoWrap);
		QFont mono(QStringLiteral("Monospace"));
		mono.setStyleHint(QFont::Monospace);
		text->setFont(mono);
		layout->addWidget(text, 1);
		connect(goTo, &QPushButton::clicked, this, [this] { goToFunction(); });
		connect(up, &QPushButton::clicked, this, [this] { findUse(false); });
		connect(down, &QPushButton::clicked, this, [this] { findUse(true); });
		connect(close, &QPushButton::clicked, this, [this] {
			g_enabled = false;
			host().setMenuCheck(g_funcs[0], false);
			hidePanel(true);
		});
	}

	void showPanel()
	{
		if (!shown)
		{
			shown = true;
			host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(this));
		}
	}

	void hidePanel(bool force)
	{
		if (force || !stay->isChecked() || !g_enabled)
		{
			shown = false;
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(this));
		}
	}

	// upstream RefreshFunction
	void refresh()
	{
		if (!g_enabled)
			return;
		const QString selected = QString::fromStdString(host().selectedText()).trimmed();
		static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_$][\\w$.]*$"));
		if (!identifier.match(selected).hasMatch())
		{
			hidePanel(false);
			return;
		}
		const QString pattern = QStringLiteral("function ") + selected + QLatin1Char('(');
		const QString path = QString::fromStdString(host().currentPath());
		const QString current = QString::fromStdString(host().textRange(0, static_cast<intptr_t>(host().sci(SCI_GETLENGTH))));
		QStringList candidates{ QString() };
		candidates += externalFiles(current, QFileInfo(path).absolutePath());
		for (const QString& candidate : candidates)
		{
			QString contents = current;
			if (!candidate.isEmpty())
			{
				QFile f(candidate);
				if (!f.open(QIODevice::ReadOnly))
					continue;
				contents = QString::fromUtf8(f.readAll());
			}
			const qsizetype at = contents.indexOf(pattern);
			if (at < 0)
				continue;
			file = candidate;
			name = selected;
			up->setVisible(candidate.isEmpty());
			down->setVisible(candidate.isEmpty());
			source->setText(candidate.isEmpty() ? QString() : QStringLiteral("(From: %1)").arg(candidate));
			text->setPlainText(fixFunction(trimFunction(contents.mid(at))));
			showPanel();
			return;
		}
		hidePanel(false);
	}

	void goToFunction()
	{
		const QString pattern = QStringLiteral("function ") + name + QLatin1Char('(');
		if (!file.isEmpty())
		{
			const std::wstring w = nplx::widen(file.toStdString());
			host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str()));
		}
		const QByteArray needle = pattern.toUtf8();
		host().sci(SCI_SETTARGETRANGE, 0, host().sci(SCI_GETLENGTH));
		host().sci(SCI_SETSEARCHFLAGS, SCFIND_MATCHCASE);
		const auto pos = host().sci(SCI_SEARCHINTARGET, static_cast<WPARAM>(needle.size()), reinterpret_cast<LPARAM>(needle.constData()));
		if (pos >= 0)
		{
			const auto start = pos + 9;
			host().sci(SCI_SETSEL, static_cast<WPARAM>(start), start + name.toUtf8().size());
			host().sci(SCI_SCROLLCARET);
		}
		hidePanel(false);
	}

	// upstream: the Find dialog's previous / next with the selection
	void findUse(bool forward)
	{
		const QByteArray needle = name.toUtf8();
		const auto length = host().sci(SCI_GETLENGTH);
		const auto selStart = host().sci(SCI_GETSELECTIONSTART);
		const auto selEnd = host().sci(SCI_GETSELECTIONEND);
		host().sci(SCI_SETSEARCHFLAGS, SCFIND_MATCHCASE | SCFIND_WHOLEWORD);
		auto search = [&](intptr_t from, intptr_t to) {
			host().sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(from), to);
			return host().sci(SCI_SEARCHINTARGET, static_cast<WPARAM>(needle.size()), reinterpret_cast<LPARAM>(needle.constData()));
		};
		auto pos = forward ? search(selEnd, length) : search(selStart, 0);
		if (pos < 0)
			pos = forward ? search(0, selStart) : search(length, selEnd);
		if (pos >= 0)
		{
			host().sci(SCI_SETSEL, static_cast<WPARAM>(pos), pos + needle.size());
			host().sci(SCI_SCROLLCARET);
		}
	}
};

QPointer<Panel> g_panel;

// upstream FunctionViewer: the first time registers the panel and turns the viewer on, then toggles it
void toggleViewer()
{
	if (!g_panel)
	{
		g_panel = new Panel;
		static DockedWidgetData dock;
		dock.hClient = g_panel;
		dock.pszName = "Function Viewer";
		dock.dlgID = 0;
		dock.uMask = DWS_DF_CONT_RIGHT;
		dock.pszModuleName = "JSFunctionViewer.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		g_enabled = true;
	}
	else
		g_enabled = !g_enabled;
	host().setMenuCheck(g_funcs[0], g_enabled);
	if (g_enabled)
		g_panel->refresh();
	else
		g_panel->hidePanel(true);
}

FuncItem* menuItems()
{
	nplx::setItemName(g_funcs[0], "Toggle Function Viewer");
	g_funcs[0]._pFunc = toggleViewer;
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (!g_panel || !g_enabled)
		return;
	if (n->nmhdr.code == SCN_UPDATEUI && (n->updated & SC_UPDATE_SELECTION) && n->nmhdr.hwndFrom != host().data()._nppHandle)
		g_panel->refresh();
	else if (n->nmhdr.hwndFrom == host().data()._nppHandle && n->nmhdr.code == NPPN_BUFFERACTIVATED)
		g_panel->refresh();
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS("JSFunctionViewer", menuItems(), 1, onNotify, onMessage)
