// NotePadLX rewrite of NavigateTo 2 (NppNavigateTo, C#, Apache-2.0) by Oleksii Maryshchenko (young-developer) and molsonkiko,
// https://github.com/young-developer/nppNavigateTo
//
// A docked "Navigate To" panel (Ctrl+,): a search box over the open tabs (Name / Path / Source), and optionally the
// files of the current file's folder (or its whole tree) and the menu commands. The search is NavigateTo's glob
// syntax: space separated words all must match the name or the path ("foo bar txt"), "*" (not across "/"), "**",
// "?", "[abc]", "[!abc]", "{a,b}" (a glob with a metacharacter is anchored at the end), "|" for OR, "!" to negate,
// "<...>" to group. When nothing matches, the fuzzy search (longest common subsequence, with a tolerance) can take
// over. Enter or a double-click goes to the row (a tab, a file of the folder, or runs a menu command); Shift+Up/Down
// previews the rows; Esc hides the panel; the right-click menu closes the selected tabs. The words found are
// highlighted. Search history, settings dialog (the upstream options), in <config>/NavigateTo.ini.
//
// NPLX: the menu commands are the main window's menu bar actions ("File > Open..."); paths use "/".

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <functional>
#include <memory>
#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
constexpr const char* kName = "NavigateTo";
const QString kTabs = QStringLiteral("Tabs"), kCmd = QStringLiteral("Cmd"), kTop = QStringLiteral("Top Directory"), kSub = QStringLiteral("Sub Directories");

std::string pluginDir()
{
	Dl_info info{};
	dladdr(reinterpret_cast<void*>(&pluginDir), &info);
	const std::string p = info.dli_fname ? info.dli_fname : "";
	return p.substr(0, p.find_last_of('/'));
}

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

// ------------------------------------------------------------------------------------------------ settings
nplx::Settings& ini()
{
	static nplx::Settings s("NavigateTo");
	return s;
}

struct Defaults
{
	const char* key;
	int value;
};
const Defaults kDefaults[] = { { "keepDlgOpen", 1 }, { "columnNameWidth", 30 }, { "columnPathWidth", 60 }, { "columnSourceWidth", 10 }, { "gridMinWidth", 300 },
	{ "searchInCurrentFolder", 0 }, { "searchInSubDirs", 0 }, { "searchMenuCommands", 0 }, { "highlightColorBackground", -23296 }, { "minTypeCharLimit", 2 },
	{ "clearOnClose", 0 }, { "selectFirstRowOnFilter", 0 }, { "preferFilenameResults", 0 }, { "sortAfterFilterBy", -1 }, { "sortOrderAfterFilterBy", 0 },
	{ "fuzzySearch", 0 }, { "fuzzynessTolerance", 1 }, { "secondsBetweenDirectoryScans", 5 }, { "maxResultsHighlightingEnabled", 5000 }, { "searchDelayMs", 300 },
	{ "reloadDelayMs", 300 } };

int setting(const char* key)
{
	for (const auto& d : kDefaults)
		if (qstrcmp(d.key, key) == 0)
			return ini().getInt(kName, key, d.value);
	return ini().getInt(kName, key, 0);
}
bool flag(const char* key) { return setting(key) != 0; }
void setSetting(const char* key, int value) { ini().setInt(kName, key, value); }

// ------------------------------------------------------------------------------------------------ the glob syntax
struct GlobFunction
{
	std::function<bool(const QString&)> matcher;
	bool orWith = false, negated = false, metachars = false;
};
using Matcher = std::function<bool(const QString&)>;

Matcher combine(const QList<GlobFunction>& funcs)
{
	if (funcs.isEmpty())
		return [](const QString&) { return true; };
	if (funcs.size() == 1)
	{
		const GlobFunction f = funcs.first();
		return [f](const QString& x) { return f.matcher(x) != f.negated; };
	}
	return [funcs](const QString& x) {
		int result = -1; // undecided
		for (const GlobFunction& f : funcs)
		{
			if (f.orWith && result == 1)
				continue;
			if (!f.orWith && result == 0)
				continue;
			result = (f.matcher(x) != f.negated) ? 1 : 0;
		}
		return result != 0;
	};
}

class Glob
{
public:
	QStringList globs;
	QList<GlobFunction> functions;

	Matcher parse(const QString& inp)
	{
		globs.clear();
		functions.clear();
		_i = 0;
		return parseFrom(inp, functions);
	}

private:
	qsizetype _i = 0;

	QChar peek(const QString& s) const { return _i < s.size() - 1 ? s[_i + 1] : QChar(); }

	// a glob up to the next separator; nullptr regex for an invalid one
	std::shared_ptr<QRegularExpression> toRegex(const QString& s, bool* metachars)
	{
		QString sb;
		bool charClass = false, alternation = false;
		*metachars = false;
		for (; _i < s.size(); ++_i)
		{
			const QChar c = s[_i];
			switch (c.unicode())
			{
				case '\\':
					sb += (peek(s) == QLatin1Char('x') || (peek(s) == QLatin1Char(']') && charClass)) ? QStringLiteral("\\") : QStringLiteral("\\\\");
					break;
				case '*':
					*metachars = true;
					if (charClass)
						sb += QStringLiteral("\\*");
					else if (sb.isEmpty())
						break; // globs are only anchored at the end
					else if (peek(s) == QLatin1Char('*'))
					{
						++_i;
						sb += QStringLiteral(".*");
					}
					else
						sb += QStringLiteral("[^/]*");
					break;
				case '[':
					*metachars = true;
					sb += QLatin1Char('[');
					if (!charClass && peek(s) == QLatin1Char('!'))
					{
						sb += QStringLiteral("^/");
						++_i;
					}
					charClass = true;
					break;
				case ']':
					charClass = false;
					sb += QLatin1Char(']');
					break;
				case '{':
					if (charClass)
						sb += QStringLiteral("\\{");
					else
					{
						*metachars = true;
						alternation = true;
						sb += QStringLiteral("(?:");
					}
					break;
				case '}':
					if (charClass)
						sb += QStringLiteral("\\}");
					else
					{
						sb += QLatin1Char(')');
						alternation = false;
					}
					break;
				case ',':
					sb += alternation ? QLatin1Char('|') : QLatin1Char(',');
					break;
				case '.':
				case '$':
				case '(':
				case ')':
				case '^':
				case '+':
					sb += QLatin1Char('\\');
					sb += c;
					break;
				case '?':
					if (charClass)
						sb += QLatin1Char('?');
					else
					{
						*metachars = true;
						sb += QStringLiteral("[^/]");
					}
					break;
				case '|':
				case '<':
				case '>':
				case ';':
				case '\t':
					goto end;
				case ' ':
				case '!':
					if (!charClass)
						goto end;
					sb += c;
					break;
				default:
					sb += c;
					break;
			}
		}
	end:
		if (*metachars)
			sb += QLatin1Char('$');
		auto rx = std::make_shared<QRegularExpression>(sb, QRegularExpression::CaseInsensitiveOption);
		if (!rx->isValid())
			return nullptr;
		globs << sb;
		return rx;
	}

	Matcher parseFrom(const QString& s, QList<GlobFunction>& funcs)
	{
		bool orWith = false, negated = false;
		while (_i < s.size())
		{
			const QChar c = s[_i];
			if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char(';'))
			{
			}
			else if (c == QLatin1Char('|'))
				orWith = true;
			else if (c == QLatin1Char('!'))
				negated = !negated;
			else if (c == QLatin1Char('<'))
			{
				++_i;
				QList<GlobFunction> sub;
				funcs << GlobFunction{ parseFrom(s, sub), orWith, negated, true };
				negated = orWith = false;
				continue;
			}
			else if (c == QLatin1Char('>'))
				break;
			else
			{
				bool meta = false;
				auto rx = toRegex(s, &meta);
				if (!rx)
					continue; // an invalid glob is ignored
				funcs << GlobFunction{ [rx](const QString& x) { return rx->match(x).hasMatch(); }, orWith, negated, meta };
				--_i;
				negated = orWith = false;
			}
			++_i;
		}
		++_i;
		return combine(funcs);
	}
};

int lcsLength(const QString& a, const QString& b)
{
	const qsizetype m = a.size(), n = b.size();
	if (!m || !n)
		return 0;
	QList<int> prev(n + 1, 0), cur(n + 1, 0);
	for (qsizetype i = 1; i <= m; ++i)
	{
		for (qsizetype j = 1; j <= n; ++j)
			cur[j] = a[i - 1] == b[j - 1] ? prev[j - 1] + 1 : qMax(cur[j - 1], prev[j]);
		std::swap(prev, cur);
	}
	return prev[n];
}

// ------------------------------------------------------------------------------------------------ the rows
struct Entry
{
	QString name, path, source;
	UINT_PTR buffer = 0;
	int view = 0;
	QAction* action = nullptr;
};

QList<Entry> openTabs()
{
	QList<Entry> out;
	for (int view : { MAIN_VIEW, SUB_VIEW })
	{
		const int n = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
		for (int i = 0; i < n; ++i)
		{
			const LRESULT id = host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(i), view);
			if (!id)
				continue;
			const QString p = QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(id)));
			if (i == 0 && n == 1 && p.contains(QLatin1String("new ")) && !QFileInfo(p).isAbsolute())
				continue; // the phantom empty tab
			out << Entry{ QFileInfo(p).fileName().isEmpty() ? p : QFileInfo(p).fileName(), p, kTabs, static_cast<UINT_PTR>(id), view, nullptr };
		}
	}
	return out;
}

void menuActions(QMenu* menu, const QString& prefix, QList<Entry>* out)
{
	for (QAction* a : menu->actions())
	{
		if (a->isSeparator() || !a->isVisible())
			continue;
		const QString text = a->text().remove(QLatin1Char('&')).section(QLatin1Char('\t'), 0, 0);
		const QString path = prefix.isEmpty() ? text : prefix + QStringLiteral(" > ") + text;
		if (a->menu())
			menuActions(a->menu(), path, out);
		else if (!text.isEmpty())
			out->append(Entry{ text, path, kCmd, 0, 0, a });
	}
}

QList<Entry> menuCommands()
{
	QList<Entry> out;
	auto* mw = qobject_cast<QMainWindow*>(mainWindow());
	QMenuBar* bar = mw ? mw->menuBar() : mainWindow()->findChild<QMenuBar*>();
	if (!bar)
		return out;
	for (QAction* a : bar->actions())
		if (a->menu())
			menuActions(a->menu(), a->text().remove(QLatin1Char('&')), &out);
	return out;
}

// ------------------------------------------------------------------------------------------------ highlighting
class HighlightDelegate : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;
	QStringList words;

	void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		if (words.isEmpty() || index.column() > 1)
			return QStyledItemDelegate::paint(painter, option, index);
		QStyleOptionViewItem opt = option;
		initStyleOption(&opt, index);
		const QString text = opt.text;
		opt.text.clear();
		QStyle* style = opt.widget ? opt.widget->style() : QApplication::style();
		style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);
		const QRect r = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, opt.widget).adjusted(3, 0, -3, 0);
		const QString shown = opt.fontMetrics.elidedText(text, opt.textElideMode, r.width());
		QList<QTextLayout::FormatRange> formats;
		QTextCharFormat hl;
		hl.setBackground(QColor::fromRgba(static_cast<QRgb>(setting("highlightColorBackground"))));
		hl.setForeground(Qt::black);
		for (const QString& w : words)
			for (qsizetype at = shown.indexOf(w, 0, Qt::CaseInsensitive); at >= 0 && !w.isEmpty(); at = shown.indexOf(w, at + w.size(), Qt::CaseInsensitive))
				formats << QTextLayout::FormatRange{ static_cast<int>(at), static_cast<int>(w.size()), hl };
		QTextLayout layout(shown, opt.font);
		layout.setFormats(formats);
		layout.beginLayout();
		QTextLine line = layout.createLine();
		line.setLineWidth(r.width());
		layout.endLayout();
		painter->save();
		painter->setPen(opt.palette.color(opt.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text));
		layout.draw(painter, QPointF(r.left(), r.top() + (r.height() - line.height()) / 2));
		painter->restore();
	}
};

// ------------------------------------------------------------------------------------------------ the panel
class Panel;
QPointer<Panel> g_panel;
FuncItem g_funcs[5];
void setVisible(bool visible);

class Panel : public QWidget
{
public:
	Panel()
	{
		setObjectName(QStringLiteral("NavigateTo"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		_search = new QComboBox(this);
		_search->setObjectName(QStringLiteral("search"));
		_search->setEditable(true);
		_search->setInsertPolicy(QComboBox::NoInsert);
		_search->lineEdit()->setPlaceholderText(QStringLiteral("Search tabs, files, commands..."));
		_search->lineEdit()->installEventFilter(this);
		layout->addWidget(_search);
		_list = new QTreeWidget(this);
		_list->setObjectName(QStringLiteral("results"));
		_list->setHeaderLabels({ QStringLiteral("Name"), QStringLiteral("Path"), QStringLiteral("Source") });
		_list->setRootIsDecorated(false);
		_list->setUniformRowHeights(true);
		_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
		_list->setSortingEnabled(false);
		_list->header()->setSectionsClickable(true);
		_list->setContextMenuPolicy(Qt::CustomContextMenu);
		_list->installEventFilter(this);
		_delegate = new HighlightDelegate(_list);
		_list->setItemDelegate(_delegate);
		layout->addWidget(_list, 1);
		_count = new QLabel(this);
		_count->setObjectName(QStringLiteral("count"));
		layout->addWidget(_count);

		_searchTimer.setSingleShot(true);
		_reloadTimer.setSingleShot(true);
		connect(&_searchTimer, &QTimer::timeout, this, [this] { search(); });
		connect(&_reloadTimer, &QTimer::timeout, this, [this] {
			reloadTabs();
			filter();
		});
		connect(_search, &QComboBox::editTextChanged, this, [this] {
			_searchTimer.start(setting("searchDelayMs"));
		});
		connect(_list, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem*) { execute(); });
		connect(_list->header(), &QHeaderView::sectionClicked, this, [this](int column) {
			const Qt::SortOrder order = _list->header()->sortIndicatorSection() == column && _list->header()->sortIndicatorOrder() == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
			_list->sortItems(column, order);
			_list->header()->setSortIndicatorShown(true);
			_list->header()->setSortIndicator(column, order);
		});
		connect(_list, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
			QMenu menu(this);
			menu.addAction(QStringLiteral("Close Selected Tabs"), this, [this] { closeSelected(); });
			menu.exec(_list->viewport()->mapToGlobal(pos));
		});
		loadHistory();
		reloadTabs();
		filter();
	}

	QComboBox* searchBox() const { return _search; }

	void focusSearch()
	{
		_search->lineEdit()->setFocus();
		_search->lineEdit()->selectAll();
	}

	void shown()
	{
		applyColumns();
		reloadTabs();
		filter();
		focusSearch();
	}

	void hidden()
	{
		if (flag("clearOnClose"))
			_search->setEditText(QString());
	}

	void filesChanged()
	{
		_dirStale = true;
		if (isVisible())
			_reloadTimer.start(setting("reloadDelayMs"));
		else
			_tabsStale = true;
	}

	// runs the search now (the tests; the timer otherwise)
	void search()
	{
		_searchTimer.stop();
		const QString text = _search->currentText();
		const bool empty = text.trimmed().isEmpty();
		if (empty || _tabsStale)
			reloadTabs();
		if (text.size() >= setting("minTypeCharLimit") || empty)
			filter();
		if (flag("selectFirstRowOnFilter"))
			selectRow(0);
	}

	void filter()
	{
		const QString text = _search->currentText();
		QSet<QString> selected;
		for (QTreeWidgetItem* it : _list->selectedItems())
			selected << it->text(1);
		QList<Entry> rows;
		bool fuzzy = false;
		bool empty = text.trimmed().isEmpty();
		Matcher match;
		if (!empty)
		{
			match = _glob.parse(text);
			empty = _glob.globs.isEmpty();
		}
		if (empty)
			rows = _tabs;
		else
			rows = filterAll(text, match, &fuzzy);
		_list->setUpdatesEnabled(false);
		_list->clear();
		_list->header()->setSortIndicatorShown(false);
		QList<QTreeWidgetItem*> items;
		items.reserve(rows.size());
		for (int i = 0; i < rows.size(); ++i)
		{
			auto* it = new QTreeWidgetItem({ rows[i].name, rows[i].path, rows[i].source });
			it->setData(0, Qt::UserRole, i);
			it->setToolTip(1, rows[i].path);
			items << it;
		}
		_rows = rows;
		_list->addTopLevelItems(items);
		const int sortBy = setting("sortAfterFilterBy");
		if (sortBy >= 0 && sortBy < 3)
			_list->sortItems(sortBy, setting("sortOrderAfterFilterBy") == 0 ? Qt::AscendingOrder : Qt::DescendingOrder);
		_delegate->words.clear();
		if (!empty && rows.size() < setting("maxResultsHighlightingEnabled"))
			_delegate->words = highlightWords(text, fuzzy);
		bool any = false;
		for (int i = 0; i < _list->topLevelItemCount(); ++i)
			if (selected.contains(_list->topLevelItem(i)->text(1)))
			{
				_list->topLevelItem(i)->setSelected(true);
				any = true;
			}
		if (!any && !empty && !rows.isEmpty())
			selectRow(0);
		_list->setUpdatesEnabled(true);
		_count->setText(QStringLiteral("%1 result%2%3").arg(rows.size()).arg(rows.size() == 1 ? "" : "s").arg(fuzzy ? QStringLiteral(" (fuzzy)") : QString()));
	}

	// Enter: the selected row, or the typed path of an existing file
	void execute()
	{
		QTreeWidgetItem* it = currentRow();
		if (!it)
		{
			QString name = _search->currentText().trimmed();
			if (name.size() > 1 && name.startsWith(QLatin1Char('"')) && name.endsWith(QLatin1Char('"')))
				name = name.mid(1, name.size() - 2);
			if (QFileInfo(name).isFile())
				host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(nplx::widen(name.toStdString()).c_str()));
			return;
		}
		const Entry e = _rows.value(it->data(0, Qt::UserRole).toInt());
		rememberSearch(e.path);
		if (e.source == kCmd)
		{
			if (e.action)
				e.action->trigger();
			return;
		}
		goTo(e);
		if (!flag("keepDlgOpen"))
			setVisible(false);
		else
			focusSearch();
	}

	void closeSelected()
	{
		QList<Entry> targets;
		for (QTreeWidgetItem* it : _list->selectedItems())
		{
			const Entry e = _rows.value(it->data(0, Qt::UserRole).toInt());
			if (e.source == kTabs)
				targets << e;
		}
		for (const Entry& e : targets)
		{
			const LRESULT posView = host().npp(NPPM_GETPOSFROMBUFFERID, e.buffer, e.view);
			if (posView == -1)
				continue;
			host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(posView >> 30), posView & 0x3FFFFFFF);
			if (static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID, 0, 0)) != e.buffer)
				continue;
			const int before = tabCount();
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_CLOSE);
			if (tabCount() != before - 1)
				break; // a cancelled save prompt
		}
		reloadTabs();
		filter();
	}

protected:
	bool eventFilter(QObject* o, QEvent* ev) override
	{
		if (ev->type() == QEvent::ShortcutOverride)
		{
			auto* k = static_cast<QKeyEvent*>(ev);
			if (k->key() == Qt::Key_Escape || k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter || k->key() == Qt::Key_Up || k->key() == Qt::Key_Down)
				ev->accept();
			return false;
		}
		if (ev->type() != QEvent::KeyPress)
			return QWidget::eventFilter(o, ev);
		auto* k = static_cast<QKeyEvent*>(ev);
		const bool shift = k->modifiers() & Qt::ShiftModifier;
		switch (k->key())
		{
			case Qt::Key_Escape:
				setVisible(false);
				return true;
			case Qt::Key_Return:
			case Qt::Key_Enter:
				if (_searchTimer.isActive())
					search();
				execute();
				return true;
			case Qt::Key_Down:
			case Qt::Key_Up:
				if (o == _list && !shift)
					return false;
				move(k->key() == Qt::Key_Down ? 1 : -1, shift);
				return true;
			case Qt::Key_Backspace:
				if (o == _search->lineEdit() && (k->modifiers() & Qt::ControlModifier))
				{
					// Ctrl+Backspace: removes the last word
					QString t = _search->currentText();
					t = t.left(t.trimmed().lastIndexOf(QLatin1Char(' ')) + 1);
					_search->setEditText(t);
					return true;
				}
				break;
			default:
				if (o == _list && !k->text().isEmpty() && k->text()[0].isPrint() && !(k->modifiers() & (Qt::ControlModifier | Qt::AltModifier)))
				{
					focusSearch();
					_search->setEditText(k->text());
					return true;
				}
				break;
		}
		return QWidget::eventFilter(o, ev);
	}

	void hideEvent(QHideEvent* e) override
	{
		hidden();
		host().setMenuCheck(g_funcs[0], false);
		QWidget::hideEvent(e);
	}

private:
	QComboBox* _search;
	QTreeWidget* _list;
	QLabel* _count;
	HighlightDelegate* _delegate;
	QTimer _searchTimer, _reloadTimer;
	QList<Entry> _tabs, _rows;
	Glob _glob;
	bool _tabsStale = false, _dirStale = true;
	QString _dir;
	int _dirLevel = -1;
	QStringList _dirFiles;
	QElapsedTimer _dirScanned;
	QHash<QString, int> _levelOverrides; // 0 none, 1 top, 2 top don't ask, 3 recurse, 4 recurse don't ask

	static int tabCount() { return static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, ALL_OPEN_FILES)); }

	void reloadTabs()
	{
		_tabs = openTabs();
		_tabsStale = false;
	}

	QTreeWidgetItem* currentRow() const
	{
		const auto sel = _list->selectedItems();
		if (sel.isEmpty())
			return nullptr;
		QTreeWidgetItem* cur = _list->currentItem();
		return cur && cur->isSelected() ? cur : sel.first();
	}

	void selectRow(int row)
	{
		if (row < 0 || row >= _list->topLevelItemCount())
			return;
		_list->clearSelection();
		QTreeWidgetItem* it = _list->topLevelItem(row);
		_list->setCurrentItem(it);
		it->setSelected(true);
		_list->scrollToItem(it);
	}

	void move(int delta, bool preview)
	{
		const int n = _list->topLevelItemCount();
		if (!n)
			return;
		QTreeWidgetItem* cur = currentRow();
		if (!cur)
		{
			selectRow(0);
			return;
		}
		int row = _list->indexOfTopLevelItem(cur) + delta;
		row = row < 0 ? n - 1 : row >= n ? 0 : row;
		selectRow(row);
		if (preview)
		{
			const Entry e = _rows.value(_list->topLevelItem(row)->data(0, Qt::UserRole).toInt());
			if (e.source != kCmd)
				goTo(e);
			focusSearch();
			_search->lineEdit()->deselect();
		}
	}

	void goTo(const Entry& e)
	{
		const std::wstring w = nplx::widen(e.path.toStdString());
		if (e.source == kTabs)
		{
			const LRESULT posView = host().npp(NPPM_GETPOSFROMBUFFERID, e.buffer, e.view);
			if (posView != -1)
			{
				host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(posView >> 30), posView & 0x3FFFFFFF);
				return;
			}
			host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str()));
			return;
		}
		if (!host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str())))
			host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str()));
	}

	QList<Entry> filterAll(const QString& text, const Matcher& match, bool* fuzzy)
	{
		QList<Entry> found;
		QSet<QString> paths;
		auto add = [&](const Entry& e) {
			if (!paths.contains(e.path))
			{
				paths.insert(e.path);
				found << e;
			}
		};
		if (flag("preferFilenameResults"))
		{
			for (const Entry& e : _tabs)
				if (match(e.name))
					add(e);
			for (const Entry& e : _tabs)
				if (match(e.path))
					add(e);
		}
		else
			for (const Entry& e : _tabs)
				if (match(e.name) || match(e.path))
					add(e);
		if (found.isEmpty() && flag("fuzzySearch"))
		{
			found = fuzzySearch(text);
			for (const Entry& e : found)
				paths.insert(e.path);
			*fuzzy = true;
		}
		if (flag("searchInCurrentFolder"))
		{
			const QString dir = currentDir();
			if (!dir.isEmpty())
			{
				// a word that matches the folder itself matches all its files
				QList<GlobFunction> funcs = _glob.functions;
				for (GlobFunction& f : funcs)
					if (!f.metachars && f.matcher(dir))
						f.matcher = [](const QString&) { return true; };
				const Matcher dirMatch = combine(funcs);
				const QString source = _dirLevel >= 3 ? kSub : kTop;
				for (const QString& f : scanDirectory(dir))
					if (!paths.contains(f) && dirMatch(f))
						add(Entry{ QFileInfo(f).fileName(), f, source, 0, 0, nullptr });
			}
		}
		if (flag("searchMenuCommands"))
			for (const Entry& e : menuCommands())
				if (match(e.path))
					add(e);
		return found;
	}

	QList<Entry> fuzzySearch(const QString& text) const
	{
		const QString filter = text.toLower();
		const int threshold = static_cast<int>(filter.size()) - setting("fuzzynessTolerance");
		struct Scored
		{
			Entry e;
			int name, path;
		};
		QList<Scored> scored;
		for (const Entry& e : _tabs)
		{
			const int n = lcsLength(e.name.toLower(), filter), p = lcsLength(e.path.toLower(), filter);
			if (n >= threshold || p >= threshold)
				scored << Scored{ e, n, p };
		}
		QList<Entry> out;
		if (flag("preferFilenameResults"))
		{
			QList<Scored> byName, byPath;
			for (const Scored& s : scored)
			{
				if (s.name >= threshold)
					byName << s;
				if (s.path >= threshold)
					byPath << s;
			}
			std::stable_sort(byName.begin(), byName.end(), [](const Scored& a, const Scored& b) { return a.name > b.name; });
			std::stable_sort(byPath.begin(), byPath.end(), [](const Scored& a, const Scored& b) { return a.path > b.path; });
			QSet<QString> seen;
			for (const auto& list : { byName, byPath })
				for (const Scored& s : list)
					if (!seen.contains(s.e.path))
					{
						seen.insert(s.e.path);
						out << s.e;
					}
			return out;
		}
		std::stable_sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) { return a.name != b.name ? a.name > b.name : a.path > b.path; });
		for (const Scored& s : scored)
			out << s.e;
		return out;
	}

	static QString currentDir()
	{
		const QString path = QString::fromStdString(host().currentPath());
		return QFileInfo(path).isAbsolute() ? QFileInfo(path).absolutePath() : QString();
	}

	QStringList scanDirectory(const QString& dir)
	{
		int level = flag("searchInSubDirs") ? 3 : 1;
		const int over = _levelOverrides.value(dir, level);
		if (over != level && (level == 3 || over <= 2))
			level = over;
		const qint64 every = qint64(setting("secondsBetweenDirectoryScans")) * 1000;
		if (dir == _dir && level == _dirLevel && !_dirStale && _dirScanned.isValid() && _dirScanned.elapsed() < every)
			return _dirFiles;
		_dir = dir;
		_dirLevel = level;
		_dirStale = false;
		_dirScanned.start();
		_dirFiles.clear();
		if (level < 1)
			return _dirFiles;
		constexpr int kWarnAt = 5000;
		const bool recurse = level >= 3, ask = level == 1 || level == 3;
		QDirIterator it(dir, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, recurse ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
		while (it.hasNext())
		{
			_dirFiles << it.next();
			if (_dirFiles.size() == kWarnAt && ask)
			{
				const char* what = recurse ? "directory tree" : "top directory";
				const bool go = nplx::askYesNo(std::string("Very large ") + what,
					std::string("The ") + what + " under this file contains at least " + std::to_string(kWarnAt) + " files so it could cause severe latency when searching. Do you still want to search the " + what + "?");
				_levelOverrides[dir] = go ? (recurse ? 4 : 2) : (recurse ? 1 : 0);
				if (!go)
				{
					_dirScanned.invalidate();
					return scanDirectory(dir);
				}
			}
		}
		return _dirFiles;
	}

	static QStringList highlightWords(const QString& text, bool fuzzy)
	{
		if (fuzzy)
			return {};
		QStringList words;
		static const QRegularExpression split(QStringLiteral("[\\s|<>;!]+"));
		for (QString w : text.split(split, Qt::SkipEmptyParts))
		{
			if (w.contains(QRegularExpression(QStringLiteral("[*?\\[\\]{}]"))))
			{
				// the literal parts of a glob
				for (const QString& part : w.split(QRegularExpression(QStringLiteral("[*?\\[\\]{},]+")), Qt::SkipEmptyParts))
					if (part.size() > 1)
						words << part;
				continue;
			}
			words << w;
		}
		return words;
	}

	void applyColumns()
	{
		const int w = qMax(100, _list->viewport()->width());
		const int name = setting("columnNameWidth"), path = setting("columnPathWidth"), source = setting("columnSourceWidth");
		const int total = qMax(1, name + path + source);
		const bool narrow = _list->width() <= setting("gridMinWidth");
		_list->setColumnHidden(1, narrow);
		_list->setColumnHidden(2, narrow);
		if (narrow)
			return;
		_list->setColumnWidth(0, w * name / total);
		_list->setColumnWidth(1, w * path / total);
	}

	void loadHistory()
	{
		const QString hist = QString::fromStdString(ini().get(kName, "searchHistory", ""));
		for (const QString& s : hist.split(QStringLiteral("<|SEP|>"), Qt::SkipEmptyParts))
			if (_search->findText(s) < 0)
				_search->addItem(s);
		_search->setEditText(QString());
	}

	void rememberSearch(const QString& path)
	{
		const QString typed = _search->currentText();
		const QSignalBlocker block(_search);
		for (const QString& s : { path, typed })
		{
			if (s.trimmed().isEmpty())
				continue;
			const int at = _search->findText(s);
			if (at >= 0)
				_search->removeItem(at);
			_search->insertItem(0, s);
		}
		while (_search->count() > 20)
			_search->removeItem(_search->count() - 1);
		_search->setEditText(typed);
		QStringList list;
		for (int i = 0; i < _search->count(); ++i)
			list << _search->itemText(i);
		ini().set(kName, "searchHistory", list.join(QStringLiteral("<|SEP|>")).toStdString());
		ini().save();
	}
};

// ------------------------------------------------------------------------------------------------ the menu
void ensurePanel()
{
	if (g_panel)
		return;
	g_panel = new Panel;
	static DockedWidgetData dock;
	static const std::string tab = pluginDir() + "/NavigateTo.png";
	dock.hClient = g_panel;
	dock.pszName = "Navigate To";
	dock.dlgID = 0;
	dock.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
	dock.pszIconTab = tab.c_str();
	dock.pszModuleName = "NavigateTo.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
}

void setVisible(bool visible)
{
	ensurePanel();
	host().npp(visible ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	host().setMenuCheck(g_funcs[0], visible);
	if (visible)
		QTimer::singleShot(0, g_panel, [] {
			if (g_panel)
				g_panel->shown();
		});
}

// the command toggles the panel, or gives the focus back to the search box
void navigateTo()
{
	if (g_panel && g_panel->isVisible())
	{
		if (g_panel->searchBox()->lineEdit()->hasFocus())
			setVisible(false);
		else
			g_panel->focusSearch();
		return;
	}
	setVisible(true);
}

void settingsDialog()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("NavigateToSettings"));
	dlg.setWindowTitle(QStringLiteral("Navigate To - Settings"));
	auto* form = new QFormLayout(&dlg);
	struct Check
	{
		const char* key;
		const char* label;
	};
	const Check checks[] = { { "keepDlgOpen", "Keep dialog visible" }, { "selectFirstRowOnFilter", "Keep First Row Selected" }, { "clearOnClose", "Clear search input" },
		{ "searchInCurrentFolder", "Search in current file folder ( Top directory only )" }, { "searchInSubDirs", "Search in sub directories too" },
		{ "preferFilenameResults", "Prefer filename over path" }, { "searchMenuCommands", "Search menu commands (experimental)" },
		{ "fuzzySearch", "Fuzzy search (Tabs Only)" } };
	QList<QPair<const char*, QCheckBox*>> boxes;
	for (const Check& c : checks)
	{
		auto* box = new QCheckBox(QLatin1String(c.label), &dlg);
		box->setObjectName(QLatin1String(c.key));
		box->setChecked(flag(c.key));
		form->addRow(box);
		boxes << qMakePair(c.key, box);
	}
	struct Spin
	{
		const char* key;
		const char* label;
		int min, max;
	};
	const Spin spins[] = { { "fuzzynessTolerance", "Fuzzy search tolerance", 0, 20 }, { "minTypeCharLimit", "Min Char Search", 0, 20 },
		{ "searchDelayMs", "Search delay (ms)", 0, 5000 }, { "reloadDelayMs", "Reload delay (ms)", 0, 5000 },
		{ "secondsBetweenDirectoryScans", "Re-search directory how often? (seconds)", 0, 3600 }, { "maxResultsHighlightingEnabled", "Disable highlighting if >= this many results", 0, 1000000 },
		{ "gridMinWidth", "Min Grid Width", 0, 5000 }, { "columnNameWidth", "Name column weight", 1, 100 }, { "columnPathWidth", "Path column weight", 1, 100 },
		{ "columnSourceWidth", "Source column weight", 1, 100 } };
	QList<QPair<const char*, QSpinBox*>> spinners;
	for (const Spin& s : spins)
	{
		auto* spin = new QSpinBox(&dlg);
		spin->setObjectName(QLatin1String(s.key));
		spin->setRange(s.min, s.max);
		spin->setValue(setting(s.key));
		form->addRow(QLatin1String(s.label), spin);
		spinners << qMakePair(s.key, spin);
	}
	auto* sortBy = new QComboBox(&dlg);
	sortBy->setObjectName(QStringLiteral("sortAfterFilterBy"));
	sortBy->addItems({ QStringLiteral("(none)"), QStringLiteral("Name"), QStringLiteral("Path"), QStringLiteral("Source") });
	sortBy->setCurrentIndex(setting("sortAfterFilterBy") + 1);
	auto* order = new QComboBox(&dlg);
	order->setObjectName(QStringLiteral("sortOrderAfterFilterBy"));
	order->addItems({ QStringLiteral("Ascending"), QStringLiteral("Descending") });
	order->setCurrentIndex(setting("sortOrderAfterFilterBy") ? 1 : 0);
	auto* sortRow = new QHBoxLayout;
	sortRow->addWidget(sortBy);
	sortRow->addWidget(order);
	form->addRow(QStringLiteral("Sort after search by:"), sortRow);
	QColor highlight = QColor::fromRgba(static_cast<QRgb>(setting("highlightColorBackground")));
	auto* color = new QPushButton(QStringLiteral("Highlight..."), &dlg);
	color->setObjectName(QStringLiteral("highlightColorBackground"));
	auto paint = [color, &highlight] { color->setStyleSheet(QStringLiteral("background:%1").arg(highlight.name())); };
	paint();
	QObject::connect(color, &QPushButton::clicked, &dlg, [&] {
		const QColor c = QColorDialog::getColor(highlight, &dlg);
		if (c.isValid())
		{
			highlight = c;
			paint();
		}
	});
	form->addRow(QStringLiteral("Highlight"), color);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Reset, &dlg);
	form->addRow(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, &dlg, [&] {
		auto def = [](const char* key) {
			for (const auto& d : kDefaults)
				if (qstrcmp(d.key, key) == 0)
					return d.value;
			return 0;
		};
		for (auto& b : boxes)
			b.second->setChecked(def(b.first) != 0);
		for (auto& s : spinners)
			s.second->setValue(def(s.first));
		sortBy->setCurrentIndex(0);
		order->setCurrentIndex(0);
		highlight = QColor::fromRgba(static_cast<QRgb>(def("highlightColorBackground")));
		paint();
	});
	if (dlg.exec() != QDialog::Accepted)
		return;
	for (auto& b : boxes)
		setSetting(b.first, b.second->isChecked() ? 1 : 0);
	for (auto& s : spinners)
		setSetting(s.first, s.second->value());
	setSetting("sortAfterFilterBy", sortBy->currentIndex() - 1);
	setSetting("sortOrderAfterFilterBy", order->currentIndex());
	setSetting("highlightColorBackground", static_cast<int>(highlight.rgba()));
	ini().save();
	if (g_panel && g_panel->isVisible())
		g_panel->shown();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Navigate quickly between the open tabs, the files of the current folder and the menu commands.\nBy Oleksii Maryshchenko and molsonkiko. Apache License 2.0.");
}

void checkUpdates() { nplx::openUrl("https://github.com/young-developer/nppNavigateTo/releases"); }

FuncItem* menuItems()
{
	static bool built = false;
	if (!built)
	{
		built = true;
		nplx::setItemName(g_funcs[0], "&NavigateTo");
		g_funcs[0]._pFunc = navigateTo;
		static ShortcutKey key{ true, false, false, static_cast<unsigned char>(0xBC) }; // Ctrl+, (VK_OEM_COMMA)
		g_funcs[0]._pShKey = &key;
		nplx::setItemName(g_funcs[1], "&Settings");
		g_funcs[1]._pFunc = settingsDialog;
		nplx::setItemName(g_funcs[3], "A&bout");
		g_funcs[3]._pFunc = about;
		nplx::setItemName(g_funcs[4], "Check &updates");
		g_funcs[4]._pFunc = checkUpdates;
	}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_TBMODIFICATION:
		{
			static const std::string png = pluginDir() + "/NavigateTo.png";
			toolbarIconsWithDarkMode tb{ nullptr, png.c_str(), png.c_str() };
			host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[0]._cmdID), reinterpret_cast<LPARAM>(&tb));
			break;
		}
		case NPPN_FILEOPENED:
		case NPPN_FILECLOSED:
		case NPPN_FILESAVED:
		case NPPN_FILERENAMED:
		case NPPN_FILEDELETED:
		case NPPN_DOCORDERCHANGED:
		case NPPN_BUFFERACTIVATED:
			if (g_panel && n->nmhdr.code != NPPN_BUFFERACTIVATED)
				g_panel->filesChanged();
			break;
		case NPPN_SHUTDOWN:
			g_panel = nullptr; // NotePadLX owns the docked widget
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 5, onNotify, onMessage)

// NPLX: for the tests: the panel; runs the pending search now
NPLX_PLUGIN_EXPORT void* nplxNavigateToWidget() { return static_cast<QWidget*>(g_panel.data()); }
NPLX_PLUGIN_EXPORT void nplxNavigateToSearch()
{
	if (g_panel)
		g_panel->search();
}
// glob test hook: does pattern match text
NPLX_PLUGIN_EXPORT int nplxNavigateToGlob(const char* pattern, const char* text)
{
	Glob g;
	return g.parse(QString::fromUtf8(pattern))(QString::fromUtf8(text)) ? 1 : 0;
}
