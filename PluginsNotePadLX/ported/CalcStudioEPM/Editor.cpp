// The parts of NotePadLX's window CalcStudio works with. GPL v3, see CalcStudioEPM.cpp.
//
// NPLX: Notepad++'s toolbar, panel and commands are reached through Qt's widgets and actions instead of subclassed windows.

#include "Editor.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QDropEvent>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>

#include "Ui.h"

namespace calc
{

std::optional<Connection> connectionOf(const QString& path)
{
	std::optional<Connection> best;
	if (path.isEmpty())
		return best;
	const QString file = QDir::cleanPath(path);
	for (const Connection& c : config::all())
		if (!blank(c.folder) && file.startsWith(QDir::cleanPath(c.folder) + QLatin1Char('/')) && (!best || c.folder.size() > best->folder.size()))
			best = c; // the longest one, for a project inside another
	return best;
}

namespace editor
{
QString range(NppHandle view, Sci_Position start, Sci_Position end)
{
	if (end <= start)
		return {};
	QByteArray b(end - start + 1, '\0');
	Sci_TextRangeFull r {};
	r.chrg.cpMin = start;
	r.chrg.cpMax = end;
	r.lpstrText = b.data();
	sci(view, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&r));
	b.chop(1);
	return QString::fromUtf8(b);
}

void replace(NppHandle view, Sci_Position start, Sci_Position end, const QString& text)
{
	const QByteArray b = text.toUtf8();
	sci(view, SCI_SETTARGETRANGE, start, end);
	sci(view, SCI_REPLACETARGET, b.size(), reinterpret_cast<LPARAM>(b.constData()));
}

QString text(NppHandle view) { return range(view, 0, sci(view, SCI_GETLENGTH)); }
} // namespace editor

// ---- toolbar

namespace toolbar
{
QAction* action(int cmdId)
{
	for (QAction* a : ui::mainWindow()->findChildren<QAction*>())
		if (a->data().toInt() == cmdId)
			return a;
	return nullptr;
}

void addMenu(int cmdId, const std::function<QList<Item>()>& items, const std::function<void(int)>& pick, const QString& emptyText, bool separatorBefore)
{
	QAction* a = action(cmdId);
	auto* bar = ui::mainWindow()->findChild<QToolBar*>(QStringLiteral("mainToolBar"));
	if (!a || !bar)
		return;
	auto* b = qobject_cast<QToolButton*>(bar->widgetForAction(a));
	if (!b)
		return;
	auto* menu = new QMenu(b);
	menu->setObjectName(QStringLiteral("CalcStudioDropDown%1").arg(cmdId));
	QObject::connect(menu, &QMenu::aboutToShow, menu, [=] {
		menu->clear();
		const QList<Item> list = items();
		if (list.isEmpty())
			menu->addAction(emptyText)->setEnabled(false);
		for (qsizetype i = 0; i < list.size(); ++i)
		{
			QAction* entry = menu->addAction(QString(list[i].text).replace(QLatin1Char('&'), QLatin1String("&&")));
			entry->setCheckable(list[i].checked);
			entry->setChecked(list[i].checked);
			QObject::connect(entry, &QAction::triggered, menu, [=] { pick(int(i)); });
		}
	});
	b->setMenu(menu);
	b->setPopupMode(QToolButton::MenuButtonPopup);
	const QList<QAction*> all = bar->actions();
	const qsizetype at = all.indexOf(a);
	if (separatorBefore && at > 0 && !all[at - 1]->isSeparator())
		bar->insertSeparator(a);
}
} // namespace toolbar

// ---- status bar

namespace
{
const QString statusSeparator = QStringLiteral("  ·  ");

QLabel* languageLabel()
{
	auto* window = qobject_cast<QMainWindow*>(ui::mainWindow()); // plugins may have status bars of their own
	return window ? window->statusBar()->findChild<QLabel*>(QString(), Qt::FindDirectChildrenOnly) : nullptr; // the first field: the document type
}
QString shownName; // the text this plugin added
} // namespace

void showConnectionInStatusBar(const QString& name)
{
	QLabel* l = languageLabel();
	QString language = l ? l->text() : QString();
	if (!shownName.isEmpty() && language.endsWith(statusSeparator + shownName))
		language.chop(statusSeparator.size() + shownName.size());
	shownName = name;
	if (language.isEmpty() && name.isEmpty())
		return;
	nplx::host().setStatus((name.isEmpty() ? language : language.isEmpty() ? name : language + statusSeparator + name).toStdString());
}

// ---- Folder as Workspace

namespace workspace
{
namespace
{
QTreeWidget* tree()
{
	for (QTreeWidget* t : ui::mainWindow()->findChildren<QTreeWidget*>())
		for (const QWidget* p = t->parentWidget(); p; p = p->parentWidget())
			if (QLatin1String(p->metaObject()->className()) == QLatin1String("FileBrowser"))
				return t;
	return nullptr;
}

QTreeWidgetItem* rootOf(const QString& folder)
{
	QTreeWidget* t = tree();
	const QString wanted = QDir::cleanPath(folder);
	for (int i = 0; t && i < t->topLevelItemCount(); ++i)
		for (int role = Qt::UserRole; role < Qt::UserRole + 8; ++role) // the panel keeps the path in one of its own roles
			if (QDir::cleanPath(t->topLevelItem(i)->data(0, role).toString()) == wanted)
				return t->topLevelItem(i);
	return nullptr;
}
} // namespace

bool contains(const QString& folder) { return rootOf(folder); }

bool add(const QString& folder)
{
	// as a folder that is dropped on the window, which adds it to the panel (or opens its files: an option of the Preferences)
	QMimeData data;
	data.setUrls({ QUrl::fromLocalFile(QDir::cleanPath(folder)) });
	QWidget* w = ui::mainWindow();
	QDropEvent drop(QPointF(w->rect().center()), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(w, &drop);
	return contains(folder);
}

bool remove(const QString& folder)
{
	QTreeWidgetItem* root = rootOf(folder);
	if (!root)
		return false;
	QTreeWidget* t = root->treeWidget();
	t->setCurrentItem(root);
	// the "Remove" item of the panel's menu for roots: its second menu, last item
	const QWidget* panel = t->parentWidget();
	while (QLatin1String(panel->metaObject()->className()) != QLatin1String("FileBrowser"))
		panel = panel->parentWidget();
	const QList<QMenu*> menus = panel->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
	if (menus.size() < 2 || menus[1]->isEmpty())
		return false;
	menus[1]->actions().constLast()->trigger();
	return !contains(folder);
}
} // namespace workspace

// ---- comments of .csc files

namespace comments
{
namespace
{
using editor::sci;
enum class Mode { Toggle, Comment, Uncomment };

bool applies()
{
	if (!PluginSettings::current().handleCalcScriptComments || !QString::fromStdString(nplx::host().currentPath()).endsWith(QLatin1String(".csc"), Qt::CaseInsensitive))
		return false;
	// only with our language: another one for .csc may have comment markers, which NotePadLX then uses
	int type = 0;
	nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&type));
	char text[512] = {};
	nplx::host().npp(NPPM_GETLANGUAGEDESC_UTF8, static_cast<WPARAM>(type), reinterpret_cast<LPARAM>(text));
	return type == L_USER && QString::fromUtf8(text).contains(calcLanguage::name);
}

bool isWrapped(const QString& s)
{
	const QString t = trimEnd(s);
	return t.size() >= 4 && t.startsWith(QLatin1String("/*")) && t.endsWith(QLatin1String("*/"));
}
QString unwrap(const QString& s)
{
	QString t = trimEnd(s);
	t = t.mid(2, t.size() - 4);
	if (t.startsWith(QLatin1Char(' ')))
		t.remove(0, 1);
	if (t.endsWith(QLatin1Char(' ')))
		t.chop(1);
	return t;
}

// every line in a /* */ of its own, after its indentation
void lines(NppHandle view, Mode mode)
{
	const auto selStart = sci(view, SCI_GETSELECTIONSTART), selEnd = sci(view, SCI_GETSELECTIONEND);
	const auto first = sci(view, SCI_LINEFROMPOSITION, selStart);
	auto last = sci(view, SCI_LINEFROMPOSITION, selEnd);
	if (last > first && sci(view, SCI_POSITIONFROMLINE, last) == selEnd)
		--last; // it isn't selected
	sci(view, SCI_BEGINUNDOACTION);
	for (auto line = last; line >= first; --line)
	{
		const auto start = sci(view, SCI_POSITIONFROMLINE, line), end = sci(view, SCI_GETLINEENDPOSITION, line);
		const QString text = editor::range(view, start, end);
		qsizetype indent = 0;
		while (indent < text.size() && (text[indent] == QLatin1Char(' ') || text[indent] == QLatin1Char('\t')))
			++indent;
		const QString body = text.mid(indent);
		if (blank(body))
			continue;
		const bool commented = isWrapped(body);
		if (mode == Mode::Comment || (mode == Mode::Toggle && !commented))
			editor::replace(view, start, end, text.left(indent) + QStringLiteral("/* ") + trimEnd(body) + QStringLiteral(" */"));
		else if (commented)
			editor::replace(view, start, end, text.left(indent) + unwrap(body));
	}
	sci(view, SCI_ENDUNDOACTION);
	if (first != last)
		sci(view, SCI_SETSEL, sci(view, SCI_POSITIONFROMLINE, first), sci(view, SCI_GETLINEENDPOSITION, last));
}

void block(NppHandle view, bool comment)
{
	const auto start = sci(view, SCI_GETSELECTIONSTART), end = sci(view, SCI_GETSELECTIONEND);
	if (start == end)
		return lines(view, comment ? Mode::Comment : Mode::Uncomment);
	QString text = editor::range(view, start, end);
	if (comment)
	{
		sci(view, SCI_BEGINUNDOACTION);
		editor::replace(view, end, end, QStringLiteral(" */"));
		editor::replace(view, start, start, QStringLiteral("/* "));
		sci(view, SCI_ENDUNDOACTION);
		return;
	}
	const QString trimmed = text.trimmed();
	if (!isWrapped(trimmed))
		return;
	const qsizetype lead = text.indexOf(trimmed);
	editor::replace(view, start, end, text.left(lead) + unwrap(trimmed) + text.mid(lead + trimmed.size()));
}
} // namespace

void attach()
{
	// NPLX: NotePadLX does nothing for a language without comment markers, so this only adds to its commands
	const std::pair<int, std::function<void(NppHandle)>> commands[] = {
		{ IDM_EDIT_BLOCK_COMMENT, [](NppHandle v) { lines(v, Mode::Toggle); } },
		{ IDM_EDIT_BLOCK_COMMENT_SET, [](NppHandle v) { lines(v, Mode::Comment); } },
		{ IDM_EDIT_BLOCK_UNCOMMENT, [](NppHandle v) { lines(v, Mode::Uncomment); } },
		{ IDM_EDIT_STREAM_COMMENT, [](NppHandle v) { block(v, true); } },
		{ IDM_EDIT_STREAM_UNCOMMENT, [](NppHandle v) { block(v, false); } },
	};
	for (const auto& [id, fn] : commands)
		if (QAction* a = toolbar::action(id))
			QObject::connect(a, &QAction::triggered, a, [fn] {
				if (applies())
					fn(nplx::host().currentView());
			});
}
} // namespace comments

} // namespace calc
