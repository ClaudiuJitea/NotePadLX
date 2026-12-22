// AnalysePlugin for NotePadLX: a port to Linux/Qt of the AnalysePlugin Notepad++ plugin 1.14.
// Copyright (c) 2022 Matthias H. GPL v3 or later, see LICENSE.
//
// Searches a list of patterns at once: the matching lines go to a result window, each pattern with its colors.
// From AnalysePlugin.cpp (settings, search), FindDlg (the pattern panel), tclTableview, tclFindResultDlg and
// ScintillaSearchView (the result window, rich text), tclFindResultSearchDlg, ConfigDialog, AddCtxDlg and HelpDialog.
// Patterns and configuration files are in ApCore.cpp.
//
// NPLX: the result text is built in one go after a search or a change of the patterns (upstream inserts and deletes
//       single lines); it uses LF line ends, also in the file of "Save to file...".
// NPLX: a search repeats every pattern when the document was changed since the last one (upstream: only the changed
//       patterns, whose results then no longer fit the other ones).
// NPLX: only the bookmarks set by this plugin are removed (upstream removes every bookmark of the document).
// NPLX: "escaped" patterns are found (upstream's conversion always gives an empty text), also in "Search in Result".
// NPLX: a match over several lines colors its part of each line with "Selection On: text" (upstream: the first line).
// NPLX: Escape cancels a running search; other input waits until it ends (upstream: a cancel thread).
// NPLX: NotePadLX remembers whether the panels are open; doAnalyse is written to the settings but not read. The
//       patterns of the last session are only saved if the panel was opened (upstream: always, losing them otherwise).
// NPLX: dblclkJumps2EditView keeps its own value (upstream overwrites it with findFileCaption when saving).
// NPLX: "Add selection as patterns" shows the panel. The options dialog is modal. No toolbar button.
// NPLX: rich text is put on the clipboard with characters outside ASCII as \u (upstream: the raw bytes).

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>
#include <functional>
#include <map>

#include "ApCore.h"
#include "ApTexts.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace Scintilla
{
struct NotificationData; // the same layout as SCNotification
}

namespace
{

using namespace ap;
using nplx::host;

// BoostRegexSearch.h of the host
constexpr int REGEXP_EMPTYMATCH_ALL = 0x40000000;
constexpr int REGEXP_DOTMATCHESNL = 0x10000000;
constexpr int REGEXP_SKIPCRLFASONE = 0x08000000;

enum Cmd { ShowFindDlg, Sep1, AddSelToPatt, RunSearch, Sep2, ShowOptions, ShowHelp, CmdCount };
FuncItem g_funcs[CmdCount];
constexpr int RESULT_DOCK_ID = 100; // no command: NotePadLX reopens both panels with ShowFindDlg

constexpr const char* SECTION = "Analyse Plugin";
constexpr int CUSTOM_COLORS = 16;
constexpr int MAX_STYLES = 247;
const char* const ON_ENTER[] = { "just search", "update line", "add line" };
enum OnEnter { EnterJustSearch, EnterUpdate, EnterAdd };

struct Config
{
	bool resultVisible = true;
	bool useBookmark = true;
	bool wrap = false;
	bool lineNumbers = true;
	bool autoUpdate = false;
	bool syncScroll = true;
	bool dblClickJumps = true;
	int onEnter = EnterJustSearch;
	QString fontName;
	int fontSize = 8;
	Color customColors[CUSTOM_COLORS] = {};
	int maxConfigFiles = 4;
	QStringList configFiles;
	bool caption = false;
	QString searchHistory, commentHistory, groupHistory;
	QString columnWidths, columnOrder;
	int orderHideWidth = 0;
	Pattern defPattern;
} g_cfg;

struct FoundLine
{
	Sci_Position start = 0; // in the document
	std::string text;
};

Entries g_entries;
std::map<Sci_Position, FoundLine> g_lines; // the text of the found lines
QString g_searchedFile;
UINT_PTR g_searchedBuffer = 0;
int g_lineNumSize = 1;
bool g_docModified = false;   // since the last search
bool g_searching = false;
bool g_ignoreModify = false;  // a file is being loaded
std::map<UINT_PTR, std::vector<int>> g_bookmarks; // the marker handles set in each document

class FindPanel;
class ResultPanel;
QPointer<FindPanel> g_find;
QPointer<ResultPanel> g_result;
QTimer* g_updateTimer = nullptr;

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }
UINT_PTR currentBuffer() { return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)); }
QColor toQColor(Color c) { return QColor(int(c & 0xFF), int((c >> 8) & 0xFF), int((c >> 16) & 0xFF)); }
Color fromQColor(const QColor& c) { return Color(c.red()) | (Color(c.green()) << 8) | (Color(c.blue()) << 16); }
void message(const QString& title, const QString& text, bool warning = false) { nplx::messageBox(title.toStdString(), text.toStdString(), warning); }
QString xmlPath() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/AnalysePlugin.xml"); }

void doSearch(bool fromPanel);
void rebuildResult();
void clearResult();
void showOptions();
void showPanels(bool findPanel, bool resultPanel);

// ---- a color square: click for the named colors, "More Colors..." for the color dialog (ColourPicker2, ColourPopup)

class ColorButton : public QToolButton
{
public:
	explicit ColorButton(const char* name)
	{
		setObjectName(QLatin1String(name));
		setColor(0);
		connect(this, &QToolButton::clicked, this, [this] { popup(); });
	}

	Color color() const { return _color; }
	void setColor(Color c)
	{
		_color = c;
		QPixmap pixmap(16, 16);
		pixmap.fill(toQColor(c));
		setIcon(QIcon(pixmap));
		setToolTip(colorName(c));
	}

private:
	void popup()
	{
		QMenu menu(this);
		menu.setObjectName(QStringLiteral("AnalysePluginColors"));
		auto* grid = new QWidget;
		auto* layout = new QGridLayout(grid);
		layout->setSpacing(1);
		layout->setContentsMargins(3, 3, 3, 3);
		for (int i = 0; i < COLOR_COUNT; ++i)
		{
			auto* b = new QToolButton;
			QPixmap pixmap(14, 14);
			pixmap.fill(toQColor(COLOR_VALUES[i]));
			b->setIcon(QIcon(pixmap));
			b->setAutoRaise(true);
			b->setObjectName(QLatin1String(COLOR_NAMES[i]));
			b->setToolTip(QLatin1String(COLOR_NAMES[i]));
			connect(b, &QToolButton::clicked, &menu, [this, i, &menu] {
				setColor(COLOR_VALUES[i]);
				menu.close();
			});
			layout->addWidget(b, i / 6, i % 6);
		}
		auto* action = new QWidgetAction(&menu);
		action->setDefaultWidget(grid);
		menu.addAction(action);
		QAction* more = menu.addAction(QStringLiteral("More Colors..."));
		if (menu.exec(mapToGlobal(QPoint(0, height()))) != more)
			return;
		for (int i = 0; i < CUSTOM_COLORS; ++i)
			QColorDialog::setCustomColor(i, toQColor(g_cfg.customColors[i]));
		const QColor c = QColorDialog::getColor(toQColor(_color), this);
		for (int i = 0; i < CUSTOM_COLORS; ++i)
			g_cfg.customColors[i] = fromQColor(QColorDialog::customColor(i));
		if (c.isValid())
			setColor(fromQColor(c));
	}

	Color _color = 0;
};

// tclComboBoxCtrl::addText2Combo: selects the text, added first when it is new
void setComboText(QComboBox* combo, const QString& text)
{
	int i = combo->findText(text, Qt::MatchExactly | Qt::MatchCaseSensitive);
	if (i < 0 && !text.isEmpty())
	{
		combo->insertItem(0, text);
		i = 0;
	}
	combo->setCurrentIndex(i);
	if (combo->isEditable())
		combo->setEditText(text);
}

QStringList comboItems(const QComboBox* combo)
{
	QStringList items;
	for (int i = 0; i < combo->count(); ++i)
		items << combo->itemText(i);
	return items;
}

void fillTypes(QComboBox* combo, const char* const* names, int count)
{
	for (int i = 0; i < count; ++i)
		combo->addItem(QLatin1String(names[i]));
}

// ---- the pattern panel (FindDlg, tclTableview)

enum Column { ColHits, ColActive, ColOrder, ColSearch, ColGroup, ColColor, ColBgColor, ColType, ColCase, ColWord, ColSelect, ColHide, ColComment, ColumnCount };
struct ColumnInfo { const char* name; int width; };
const ColumnInfo COLUMNS[ColumnCount] = {
	{ "Hits", 40 }, { "Active", 45 }, { "Order", 45 }, { "Search", 100 }, { "Group", 50 }, { "Color", 45 }, { "BgCol", 45 },
	{ "Type", 60 }, { "Case", 40 }, { "Word", 40 }, { "Select", 45 }, { "Hide", 40 }, { "Comment", 200 },
};

class FindPanel : public QWidget
{
public:
	FindPanel()
	{
		setObjectName(QStringLiteral("AnalysePlugin"));
		setAcceptDrops(true);
		auto editCombo = [](const char* name, const QString& history) {
			auto* c = new QComboBox;
			c->setObjectName(QLatin1String(name));
			c->setEditable(true);
			c->setInsertPolicy(QComboBox::NoInsert);
			c->setCompleter(nullptr);
			c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
			c->setMinimumContentsLength(8);
			c->addItems(splitHistory(history));
			c->setCurrentIndex(-1);
			return c;
		};
		auto check = [](const char* name, const char* text) {
			auto* c = new QCheckBox(QLatin1String(text));
			c->setObjectName(QLatin1String(name));
			return c;
		};
		_searchText = editCombo("SearchText", g_cfg.searchHistory);
		_comment = editCombo("Comment", g_cfg.commentHistory);
		_group = editCombo("Group", g_cfg.groupHistory);
		_searchType = new QComboBox;
		_searchType->setObjectName(QStringLiteral("SearchType"));
		fillTypes(_searchType, SEARCH_TYPES, SearchTypeCount);
		_selection = new QComboBox;
		_selection->setObjectName(QStringLiteral("SelectionOn"));
		fillTypes(_selection, SELECTION_TYPES, SelectionTypeCount);
		_orderNum = new QLineEdit;
		_orderNum->setObjectName(QStringLiteral("OrderNum"));
		_orderNum->setMaxLength(20);
		_case = check("MatchCase", "Case");
		_word = check("WholeWord", "Whole word");
		_doSearch = check("DoSearch", "Do Search");
		_hide = check("HideText", "Hide Text");
		_fg = new ColorButton("ColorFg");
		_bg = new ColorButton("ColorBg");

		auto* top = new QVBoxLayout(this);
		top->setContentsMargins(3, 3, 3, 3);
		auto* form = new QGridLayout;
		form->addWidget(_searchText, 0, 0, 1, 4);
		form->addWidget(new QLabel(QStringLiteral("Search type")), 1, 0);
		form->addWidget(_searchType, 1, 1, 1, 3);
		form->addWidget(_case, 2, 0);
		form->addWidget(_word, 2, 1, 1, 3);
		form->addWidget(new QLabel(QStringLiteral("Order#")), 3, 0);
		form->addWidget(_orderNum, 3, 1, 1, 3);
		form->addWidget(new QLabel(QStringLiteral("Group")), 4, 0);
		form->addWidget(_group, 4, 1, 1, 3);
		form->addWidget(new QLabel(QStringLiteral("Comment")), 5, 0);
		form->addWidget(_comment, 5, 1, 1, 3);
		form->addWidget(_doSearch, 6, 0);
		form->addWidget(_hide, 6, 1, 1, 3);
		form->addWidget(new QLabel(QStringLiteral("Colour FG")), 7, 0);
		form->addWidget(_fg, 7, 1);
		form->addWidget(new QLabel(QStringLiteral("Selection On")), 7, 2, 1, 2);
		form->addWidget(new QLabel(QStringLiteral("Colour BG")), 8, 0);
		form->addWidget(_bg, 8, 1);
		form->addWidget(_selection, 8, 2, 1, 2);
		top->addLayout(form);

		_buttons = new QWidget;
		auto* buttons = new QGridLayout(_buttons);
		buttons->setContentsMargins(0, 0, 0, 0);
		auto button = [&](const char* text, const char* name, int row, int col, int span, std::function<void()> fn) {
			auto* b = new QPushButton(QLatin1String(text));
			b->setObjectName(QLatin1String(name));
			b->setMinimumWidth(10);
			connect(b, &QPushButton::clicked, this, std::move(fn));
			buttons->addWidget(b, row, col, 1, span);
			return b;
		};
		button("Add", "Add", 0, 0, 2, [this] { add(); });
		button("^", "MoveUp", 0, 2, 1, [this] { move(-1); });
		button("v", "MoveDown", 0, 3, 1, [this] { move(1); });
		_loadButton = button("Load", "Load", 0, 4, 2, [this] { loadMenu(); });
		button("Update", "Update", 1, 0, 2, [this] { update(); });
		_orderButton = button("Order", "Order", 1, 2, 2, [this] { orderMenu(); });
		_saveButton = button("Save", "Save", 1, 4, 2, [this] { saveMenu(); });
		button("Delete", "Delete", 2, 0, 2, [this] { remove(); });
		button("Clear", "Clear", 2, 2, 2, [this] { clear(); });
		button("Search", "Search", 2, 4, 2, [] {
			doSearch(true);
			static_cast<QWidget*>(host().currentView())->setFocus();
		});
		top->addWidget(_buttons);

		_wait = new QWidget;
		_wait->setObjectName(QStringLiteral("PleaseWait"));
		auto* wait = new QVBoxLayout(_wait);
		wait->setContentsMargins(0, 0, 0, 0);
		wait->addWidget(new QLabel(QStringLiteral("Search in progress... (Esc: cancel)")));
		_progress = new QProgressBar;
		wait->addWidget(_progress);
		_wait->hide();
		top->addWidget(_wait);

		_table = new QTableWidget(0, ColumnCount);
		_table->setObjectName(QStringLiteral("Patterns"));
		QStringList names;
		for (const ColumnInfo& c : COLUMNS)
			names << QLatin1String(c.name);
		_table->setHorizontalHeaderLabels(names);
		_table->verticalHeader()->hide();
		_table->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 4);
		_table->horizontalHeader()->setSectionsMovable(true);
		_table->horizontalHeader()->setMinimumSectionSize(10);
		_table->setSelectionBehavior(QAbstractItemView::SelectRows);
		_table->setSelectionMode(QAbstractItemView::SingleSelection);
		_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		_table->setContextMenuPolicy(Qt::CustomContextMenu);
		_table->setWordWrap(false);
		top->addWidget(_table, 1);
		restoreColumns();

		connect(_table, &QTableWidget::currentCellChanged, this, [this](int row, int, int previous, int) {
			if (row != previous)
				lineToDialog();
		});
		connect(_table, &QTableWidget::cellClicked, this, [this] { lineToDialog(); });
		connect(_table, &QTableWidget::cellDoubleClicked, this, [this] { toggleSearch(); });
		connect(_table, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& p) { tableMenu(p); });
		for (QComboBox* c : { _searchText, _comment, _group })
			connect(c->lineEdit(), &QLineEdit::returnPressed, this, [] { doSearch(true); });
		connect(_orderNum, &QLineEdit::returnPressed, this, [] { doSearch(true); });
		setDialog(g_cfg.defPattern);
	}

	int row() const { return _table->currentRow(); }
	bool hitsVisible() const { return _hitsVisible; }

	// the table from g_entries
	void refill(int selected)
	{
		_updating = true;
		_table->setRowCount(int(g_entries.size()));
		bool hasOrder = false, hasGroup = false;
		for (int i = 0; i < int(g_entries.size()); ++i)
		{
			const Entry& e = g_entries[size_t(i)];
			const Pattern& p = e.pattern;
			auto x = [](bool on) { return on ? QStringLiteral("X") : QString(); };
			const QString cells[ColumnCount] = {
				_hitsVisible && p.doSearch && !e.dirty ? QString::number(e.found.size()) : QString(), x(p.doSearch), p.orderNum, p.searchText, p.group,
				colorName(p.color), colorName(p.bgColor), QLatin1String(SEARCH_TYPES[p.searchType]), x(p.matchCase), x(p.wholeWord),
				QLatin1String(SELECTION_TYPES[p.selection]), x(p.hideText), p.comment };
			for (int c = 0; c < ColumnCount; ++c)
			{
				auto* item = new QTableWidgetItem(cells[c]);
				item->setForeground(toQColor(p.color));
				item->setBackground(toQColor(p.bgColor));
				_table->setItem(i, c, item);
			}
			hasOrder = hasOrder || !p.orderNum.isEmpty();
			hasGroup = hasGroup || !p.group.isEmpty();
		}
		_table->setColumnHidden(ColHits, !_hitsVisible);
		_table->setColumnHidden(ColOrder, !hasOrder);
		_table->setColumnHidden(ColGroup, !hasGroup);
		selected = std::min(selected, int(g_entries.size()) - 1);
		_table->setCurrentCell(selected, selected < 0 ? -1 : int(ColSearch));
		_updating = false;
	}

	void setHitsVisible(bool on)
	{
		_hitsVisible = on;
		refill(row());
	}

	// loaded or sorted: the results are cleared
	void patternsReplaced()
	{
		_hitsVisible = false;
		for (Entry& e : g_entries)
			e = Entry{ e.pattern, true, {} };
		clearResult();
		refill(0);
		if (!lineToDialog())
			setDialog(g_cfg.defPattern);
	}

	void setDialog(const Pattern& p)
	{
		setComboText(_searchText, p.searchText);
		setComboText(_comment, p.comment);
		setComboText(_group, p.group);
		_orderNum->setText(p.orderNum);
		_searchType->setCurrentIndex(p.searchType);
		_selection->setCurrentIndex(p.selection);
		_case->setChecked(p.matchCase);
		_word->setChecked(p.wholeWord);
		_doSearch->setChecked(p.doSearch);
		_hide->setChecked(p.hideText);
		_fg->setColor(p.color);
		_bg->setColor(p.bgColor);
	}

	// base: for the attributes that are not in the panel
	Pattern dialogPattern(Pattern base) const
	{
		base.searchText = _searchText->currentText();
		base.comment = _comment->currentText();
		base.group = _group->currentText();
		base.orderNum = _orderNum->text();
		base.searchType = static_cast<SearchType>(_searchType->currentIndex());
		base.selection = static_cast<SelectionType>(_selection->currentIndex());
		base.matchCase = _case->isChecked();
		base.wholeWord = _word->isChecked();
		base.doSearch = _doSearch->isChecked();
		base.hideText = _hide->isChecked();
		base.color = _fg->color();
		base.bgColor = _bg->color();
		return base;
	}

	bool lineToDialog()
	{
		if (_updating || row() < 0 || row() >= int(g_entries.size()))
			return false;
		setDialog(g_entries[size_t(row())].pattern);
		return true;
	}

	void dialogToLine()
	{
		const int i = row();
		if (i < 0)
			return;
		Entry& e = g_entries[size_t(i)];
		const Pattern p = dialogPattern(e.pattern);
		if (!p.sameSearch(e.pattern))
			e.dirty = true;
		e.pattern = p;
		setComboText(_searchText, p.searchText);
		setComboText(_comment, p.comment);
		setComboText(_group, p.group);
		refill(i);
		patternsChanged();
		rebuildResult(); // the colors, or the lines of a pattern that has to be searched again
	}

	void add()
	{
		const int at = row() < 0 ? int(g_entries.size()) : row() + 1;
		g_entries.insert(g_entries.begin() + at, Entry{ dialogPattern(g_cfg.defPattern), true, {} });
		refill(at);
		dialogToLine();
	}

	void addText(const QString& text)
	{
		setComboText(_searchText, text);
		add();
	}

	void update()
	{
		if (g_entries.empty())
			add();
		else
			dialogToLine();
	}

	void remove()
	{
		const int i = row();
		if (i < 0)
			return;
		g_entries.erase(g_entries.begin() + i);
		refill(i);
		if (g_entries.empty())
			clearResult();
		else
		{
			lineToDialog();
			rebuildResult();
		}
		patternsChanged();
	}

	void move(int by)
	{
		const int i = row();
		if (i < 0 || i + by < 0 || i + by >= int(g_entries.size()))
			return;
		std::swap(g_entries[size_t(i)], g_entries[size_t(i + by)]);
		refill(i + by);
		patternsChanged();
		rebuildResult();
	}

	void clear()
	{
		g_entries.clear();
		patternsReplaced();
		setCaption(false);
		patternsChanged();
	}

	// the action of the Search button on the edited fields; false: nothing to search
	bool beforeSearch()
	{
		const Pattern shown = dialogPattern(row() >= 0 ? g_entries[size_t(row())].pattern : g_cfg.defPattern);
		if (g_entries.empty())
		{
			if (shown.searchText.isEmpty())
				return false;
			add();
			return true;
		}
		const bool hasRow = row() >= 0;
		const bool equal = hasRow && shown == g_entries[size_t(row())].pattern;
		switch (g_cfg.onEnter)
		{
			case EnterUpdate:
				if (!equal)
					update();
				break;
			case EnterAdd:
				if (!hasRow || shown.searchText != g_entries[size_t(row())].pattern.searchText)
					add();
				else if (!equal)
					update();
				break;
			default:
				if (g_entries.size() == 1)
				{
					if (!hasRow)
						_table->setCurrentCell(0, ColSearch);
					if (!equal && hasRow)
						update();
				}
				else
					lineToDialog();
		}
		return true;
	}

	void setSearching(bool on, int count)
	{
		_buttons->setVisible(!on);
		_wait->setVisible(on);
		_progress->setRange(0, std::max(count, 1));
		_progress->setValue(0);
	}
	void setProgress(int i) { _progress->setValue(i); }

	void selectPattern(int i)
	{
		if (i >= 0 && i < int(g_entries.size()))
			_table->setCurrentCell(i, ColSearch);
		lineToDialog();
	}

	// ---- configuration files

	void rememberConfigFile(const QString& path)
	{
		g_cfg.configFiles.removeAll(path);
		g_cfg.configFiles.prepend(path);
		while (g_cfg.configFiles.size() > g_cfg.maxConfigFiles)
			g_cfg.configFiles.removeLast();
	}

	void setCaption(bool on)
	{
		g_cfg.caption = on && !g_cfg.configFiles.isEmpty();
		updateTitle();
	}
	void updateTitle();

	enum Where { Replace, Prepend, Append };
	bool loadConfig(const QString& path, Where where, bool showError = true)
	{
		std::vector<Pattern> patterns;
		QString error;
		if (!readConfig(path, patterns, &error))
		{
			if (showError)
				message(QStringLiteral("Analyse Plugin Loading Error"), error + QStringLiteral(" while loading: ") + path, true);
			return false;
		}
		Entries loaded;
		for (const Pattern& p : patterns)
			loaded.push_back(Entry{ p, true, {} });
		if (where == Replace)
			g_entries.clear();
		g_entries.insert(where == Prepend ? g_entries.begin() : g_entries.end(), loaded.begin(), loaded.end());
		patternsReplaced();
		patternsChanged();
		return true;
	}

	QString fileDialog(bool save)
	{
		QFileDialog dlg(this, save ? QStringLiteral("Save Analyse Config File") : QStringLiteral("Open Analyse Config File"));
		dlg.setObjectName(save ? QStringLiteral("AnalysePluginSave") : QStringLiteral("AnalysePluginLoad"));
		dlg.setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
		dlg.setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
		dlg.setNameFilters({ QStringLiteral("XML Files (*.xml)"), QStringLiteral("All (*)") });
		if (save)
			dlg.setDefaultSuffix(QStringLiteral("xml"));
		if (!g_cfg.configFiles.isEmpty())
		{
			dlg.setDirectory(QFileInfo(g_cfg.configFiles.first()).path());
			if (save)
				dlg.selectFile(g_cfg.configFiles.first());
		}
		return dlg.exec() == QDialog::Accepted ? dlg.selectedFiles().value(0) : QString();
	}

	void openConfig(Where where)
	{
		const QString path = fileDialog(false);
		if (path.isEmpty())
			return;
		rememberConfigFile(path);
		if (loadConfig(path, where))
			setCaption(where == Replace); // two files joined: no caption
	}

	void saveConfig(bool hits)
	{
		const QString path = fileDialog(true);
		if (path.isEmpty())
			return;
		rememberConfigFile(path);
		const bool ok = writeConfig(path, g_entries, hits);
		if (!ok)
			message(QStringLiteral("AnalysePlugin"), QStringLiteral("The file could not be written: ") + path, true);
		setCaption(ok);
	}

	void saveState() // the settings that live in the panel
	{
		g_cfg.searchHistory = joinHistory(comboItems(_searchText));
		g_cfg.commentHistory = joinHistory(comboItems(_comment));
		g_cfg.groupHistory = joinHistory(comboItems(_group));
		QStringList widths, order;
		const QHeaderView* header = _table->horizontalHeader();
		for (int i = 0; i < ColumnCount; ++i)
		{
			widths << QString::number(_table->columnWidth(i)); // 0 for a hidden one
			order << QString::number(header->logicalIndex(i));
		}
		g_cfg.columnWidths = widths.join(QLatin1Char(','));
		g_cfg.columnOrder = order.join(QLatin1Char(','));
		if (_table->isColumnHidden(ColOrder))
		{
			if (!g_cfg.orderHideWidth)
				g_cfg.orderHideWidth = COLUMNS[ColOrder].width;
		}
		else
			g_cfg.orderHideWidth = 0;
	}

	void patternsChanged();

protected:
	void keyPressEvent(QKeyEvent* e) override
	{
		if (e->key() == Qt::Key_Escape && !g_searching)
		{
			if (!lineToDialog())
				setDialog(g_cfg.defPattern);
			return;
		}
		QWidget::keyPressEvent(e);
	}

	void dragEnterEvent(QDragEnterEvent* e) override
	{
		if (e->mimeData()->hasUrls())
			e->acceptProposedAction();
	}

	void dropEvent(QDropEvent* e) override
	{
		bool isFirst = true;
		for (const QUrl& url : e->mimeData()->urls())
		{
			const QString path = url.toLocalFile();
			if (path.isEmpty())
				continue;
			if (loadConfig(path, isFirst ? Replace : Append))
			{
				if (isFirst)
					rememberConfigFile(path);
				setCaption(isFirst);
			}
			isFirst = false;
		}
		e->acceptProposedAction();
	}

private:
	void popup(QMenu& menu, QWidget* button) { menu.exec(button->mapToGlobal(QPoint(0, button->height()))); }

	void loadMenu()
	{
		QMenu menu(this);
		menu.addAction(QStringLiteral("Load file..."), this, [this] { openConfig(Replace); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Prepend file..."), this, [this] { openConfig(Prepend); });
		menu.addAction(QStringLiteral("Append file..."), this, [this] { openConfig(Append); });
		if (!g_cfg.configFiles.isEmpty())
		{
			menu.addSeparator();
			for (const QString& path : std::as_const(g_cfg.configFiles))
				menu.addAction(QFileInfo(path).fileName(), this, [this, path = path] {
					rememberConfigFile(path);
					setCaption(loadConfig(path, Replace));
				})->setToolTip(path);
			menu.addSeparator();
			menu.addAction(QStringLiteral("Reset this list"), this, [this] {
				g_cfg.configFiles.clear();
				setCaption(false);
			});
		}
		popup(menu, _loadButton);
	}

	void saveMenu()
	{
		if (!_hitsVisible)
		{
			saveConfig(false);
			return;
		}
		QMenu menu(this);
		menu.addAction(QStringLiteral("Save Config..."), this, [this] { saveConfig(false); });
		menu.addAction(QStringLiteral("Save Config with Hits..."), this, [this] { saveConfig(true); });
		popup(menu, _saveButton);
	}

	void orderMenu()
	{
		QMenu menu(this);
		struct Key { const char* name; QString Pattern::*member; };
		for (const Key& k : { Key{ "order#", &Pattern::orderNum }, Key{ "group", &Pattern::group }, Key{ "search text", &Pattern::searchText }, Key{ "comment", &Pattern::comment } })
			for (bool ascending : { true, false })
				menu.addAction(QStringLiteral("Sort %1 %2").arg(QLatin1String(k.name), ascending ? QStringLiteral("asc") : QStringLiteral("desc")), this,
					[this, member = k.member, ascending] {
						std::stable_sort(g_entries.begin(), g_entries.end(), [member](const Entry& a, const Entry& b) { return a.pattern.*member < b.pattern.*member; });
						if (!ascending)
							std::reverse(g_entries.begin(), g_entries.end());
						patternsReplaced();
						patternsChanged();
					});
		menu.addSeparator();
		menu.addAction(QStringLiteral("Apply order# to list"), this, [this] { applyOrderNums(); });
		popup(menu, _orderButton);
	}

	void applyOrderNums()
	{
		if (std::any_of(g_entries.begin(), g_entries.end(), [](const Entry& e) { return !e.pattern.orderNum.isEmpty(); })
			&& !nplx::askYesNo("Analyse Plugin Question", "Some Patterns have already an order number defined.\n\nDo you really want to overide all with sequential numbers?"))
			return;
		const int digits = int(QString::number(g_entries.size()).size());
		int n = 0;
		for (Entry& e : g_entries)
			e.pattern.orderNum = QStringLiteral("%1").arg(++n, digits, 10, QLatin1Char('0'));
		patternsReplaced();
	}

	void toggleSearch()
	{
		if (!lineToDialog())
			return;
		_doSearch->setChecked(!_doSearch->isChecked());
		dialogToLine();
	}

	void setAllDoSearch(bool on, const QString& group = QString())
	{
		for (Entry& e : g_entries)
			if ((group.isEmpty() || e.pattern.group == group) && e.pattern.doSearch != on)
			{
				e.pattern.doSearch = on;
				e.dirty = true;
			}
		refill(row());
		lineToDialog();
		rebuildResult();
	}

	void tableMenu(const QPoint& pos)
	{
		const int at = _table->rowAt(pos.y());
		QMenu menu(this);
		if (at >= 0)
		{
			_table->setCurrentCell(at, ColSearch);
			menu.addAction(QStringLiteral("Toggle this"), this, [this] { toggleSearch(); });
			menu.addAction(QStringLiteral("Delete this"), this, [this] { remove(); });
			menu.addAction(QStringLiteral("Move this up"), this, [this] { move(-1); });
			menu.addAction(QStringLiteral("Move this down"), this, [this] { move(1); });
			menu.addSeparator();
		}
		menu.addAction(QStringLiteral("Enable All"), this, [this] { setAllDoSearch(true); });
		menu.addAction(QStringLiteral("Disable All"), this, [this] { setAllDoSearch(false); });
		menu.addAction(QStringLiteral("Clear All"), this, [this] { clear(); });
		if (const QString group = at >= 0 ? g_entries[size_t(at)].pattern.group : QString(); !group.isEmpty())
		{
			menu.addSeparator();
			menu.addAction(QStringLiteral("Enable This Group"), this, [this, group] { setAllDoSearch(true, group); });
			menu.addAction(QStringLiteral("Disable This Group"), this, [this, group] { setAllDoSearch(false, group); });
		}
		menu.addSeparator();
		menu.addAction(QStringLiteral("Options..."), this, [] { showOptions(); });
		menu.addAction(QStringLiteral("Save Config..."), this, [this] { saveConfig(false); });
		if (_hitsVisible)
			menu.addAction(QStringLiteral("Save Config with Hits..."), this, [this] { saveConfig(true); });
		menu.addAction(QStringLiteral("Reset column layout"), this, [this] { resetColumns(); });
		menu.exec(_table->viewport()->mapToGlobal(pos));
	}

	void resetColumns()
	{
		QHeaderView* header = _table->horizontalHeader();
		for (int i = 0; i < ColumnCount; ++i)
		{
			header->moveSection(header->visualIndex(i), i);
			if (!_table->isColumnHidden(i))
				_table->setColumnWidth(i, COLUMNS[i].width);
		}
	}

	void restoreColumns()
	{
		const QStringList widths = g_cfg.columnWidths.split(QLatin1Char(','));
		for (int i = 0; i < ColumnCount; ++i)
		{
			int width = widths.value(i).toInt();
			if (i == ColOrder && width <= 0)
				width = g_cfg.orderHideWidth;
			_table->setColumnWidth(i, width > 0 ? std::min(width, 90000) : COLUMNS[i].width);
		}
		const QStringList order = g_cfg.columnOrder.split(QLatin1Char(','));
		QStringList sorted = order;
		std::sort(sorted.begin(), sorted.end(), [](const QString& a, const QString& b) { return a.toInt() < b.toInt(); });
		bool valid = order.size() == ColumnCount;
		for (int i = 0; valid && i < ColumnCount; ++i)
			valid = sorted[i] == QString::number(i);
		QHeaderView* header = _table->horizontalHeader();
		for (int i = 0; valid && i < ColumnCount; ++i)
			header->moveSection(header->visualIndex(order[i].toInt()), i);
		_table->setColumnHidden(ColHits, true);
		_table->setColumnHidden(ColOrder, true);
		_table->setColumnHidden(ColGroup, true);
	}

	QComboBox *_searchText, *_comment, *_group, *_searchType, *_selection;
	QLineEdit* _orderNum;
	QCheckBox *_case, *_word, *_doSearch, *_hide;
	ColorButton *_fg, *_bg;
	QWidget *_buttons, *_wait;
	QPushButton *_loadButton, *_orderButton, *_saveButton;
	QProgressBar* _progress;
	QTableWidget* _table;
	bool _hitsVisible = false;
	bool _updating = false;
};

// ---- the result window (tclFindResultDlg, ScintillaSearchView)

class SearchInResult;

class ResultPanel : public QWidget
{
	Q_OBJECT
public:
	ResultPanel()
	{
		setObjectName(QStringLiteral("AnalyseResult"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		_view = reinterpret_cast<NppHandle>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(this))));
		QWidget* w = widget();
		w->setObjectName(QStringLiteral("AnalyseResultView"));
		w->installEventFilter(this);
		if (auto* area = qobject_cast<QAbstractScrollArea*>(w))
			area->viewport()->installEventFilter(this);
		layout->addWidget(w);
		w->show();
		connect(w, SIGNAL(notify(Scintilla::NotificationData*)), this, SLOT(onNotify(Scintilla::NotificationData*)));
		S(SCI_SETILEXER, 0, 0);
		S(SCI_SETUNDOCOLLECTION, 0);
		S(SCI_USEPOPUP, 0);
		S(SCI_SETREADONLY, 1);
		S(SCI_SETSCROLLWIDTHTRACKING, 1);
		S(SCI_SETSCROLLWIDTH, 1);
		for (int m = 0; m < 5; ++m)
			S(SCI_SETMARGINWIDTHN, static_cast<WPARAM>(m), 0);
		applyWrap();
		applyStyles();
	}

	LRESULT S(UINT msg, WPARAM w = 0, LPARAM l = 0) const { return host().sciOn(_view, msg, w, l); }
	QWidget* widget() const { return static_cast<QWidget*>(_view); }

	void applyWrap() { S(SCI_SETWRAPMODE, g_cfg.wrap ? SC_WRAP_WORD : SC_WRAP_NONE); }

	// the style of the pattern at an index: 1-31, then 40-255 (32-39 are Scintilla's); the default style beyond
	static int styleOf(int index) { return index < 31 ? index + 1 : index < MAX_STYLES ? index + 9 : STYLE_DEFAULT; }

	void applyStyles()
	{
		QByteArray font = g_cfg.fontName.toUtf8();
		if (font.isEmpty())
		{
			font.resize(int(host().sci(SCI_STYLEGETFONT, STYLE_DEFAULT)) + 1);
			host().sci(SCI_STYLEGETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>(font.data()));
		}
		auto apply = [&](int style, const Pattern& p) {
			const auto id = static_cast<WPARAM>(style);
			S(SCI_STYLESETFONT, id, reinterpret_cast<LPARAM>(font.constData()));
			S(SCI_STYLESETSIZE, id, g_cfg.fontSize);
			S(SCI_STYLESETVISIBLE, id, !p.hideText);
			S(SCI_STYLESETBOLD, id, p.bold);
			S(SCI_STYLESETITALIC, id, p.italic);
			S(SCI_STYLESETUNDERLINE, id, p.underlined);
			S(SCI_STYLESETFORE, id, p.color);
			S(SCI_STYLESETBACK, id, p.bgColor);
			S(SCI_STYLESETEOLFILLED, id, p.selection == SelectLine);
		};
		Pattern def = g_cfg.defPattern;
		def.hideText = false; // the line numbers stay visible
		apply(STYLE_DEFAULT, def);
		S(SCI_SETCARETFORE, def.color);
		for (int i = 0; i < int(g_entries.size()) && i < MAX_STYLES; ++i)
			apply(styleOf(i), g_entries[size_t(i)].pattern);
	}

	void rebuild()
	{
		const Sci_Position top = S(SCI_GETFIRSTVISIBLELINE);
		const Sci_Position pos = S(SCI_GETCURRENTPOS);
		applyStyles();
		_mainLines.clear();
		_linePatterns.clear();

		struct Hit { int entry; const Position* position; };
		std::map<Sci_Position, std::vector<Hit>> lines;
		for (int i = 0; i < int(g_entries.size()); ++i)
		{
			const Entry& e = g_entries[size_t(i)];
			if (e.dirty || !e.pattern.doSearch)
				continue;
			for (const Position& p : e.found)
				lines[p.line].push_back({ i, &p });
		}

		std::string cells; // character, style, character, style...
		for (const auto& [line, hits] : lines)
		{
			const auto found = g_lines.find(line);
			if (found == g_lines.end())
				continue;
			std::string text;
			if (g_cfg.lineNumbers)
			{
				const std::string number = std::to_string(line + 1);
				text.assign(size_t(std::max(0, g_lineNumSize - int(number.size()))), ' ');
				text += number + ": ";
			}
			const size_t head = text.size();
			text += found->second.text;
			const size_t end = text.size();
			text += '\n';
			std::string styles(text.size(), char(STYLE_DEFAULT));
			std::vector<int> patterns;
			for (const Hit& h : hits)
			{
				if (patterns.empty() || patterns.back() != h.entry)
					patterns.push_back(h.entry);
				size_t from = head, to = text.size();
				if (g_entries[size_t(h.entry)].pattern.selection == SelectText)
				{
					const Sci_Position length = Sci_Position(end - head);
					from = head + size_t(std::clamp<Sci_Position>(h.position->start - found->second.start, 0, length));
					to = head + size_t(std::clamp<Sci_Position>(h.position->end - found->second.start, 0, length));
				}
				std::fill(styles.begin() + long(from), styles.begin() + long(std::max(from, to)), char(styleOf(h.entry)));
			}
			for (size_t i = 0; i < text.size(); ++i)
			{
				cells += text[i];
				cells += styles[i];
			}
			_mainLines.push_back(line);
			_linePatterns.push_back(std::move(patterns));
		}
		S(SCI_SETCODEPAGE, static_cast<WPARAM>(host().sci(SCI_GETCODEPAGE)));
		S(SCI_SETREADONLY, 0);
		S(SCI_CLEARALL);
		S(SCI_ADDSTYLEDTEXT, cells.size(), reinterpret_cast<LPARAM>(cells.data()));
		S(SCI_SETREADONLY, 1);
		S(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(std::min<Sci_Position>(pos, S(SCI_GETLENGTH))));
		scrollTo(top);
		saveToFile();
	}

	// the text of the main view was scrolled: the first found line at or after its top line (tclFindResultDlg::updateViewScrollState)
	void syncFromMain(bool force)
	{
		const Sci_Position top = host().sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(host().sci(SCI_GETFIRSTVISIBLELINE)));
		if (!force && (top == _mainTop || _mainLines.empty()))
			return;
		_mainTop = top;
		const auto it = std::lower_bound(_mainLines.begin(), _mainLines.end(), top);
		scrollTo(S(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(it - _mainLines.begin())));
	}

	void updateTitle();

	Sci_Position currentLine() const { return S(SCI_LINEFROMPOSITION, static_cast<WPARAM>(S(SCI_GETCURRENTPOS))); }

	// a double click on a line, or a match of "Search in Result"
	void jumpToMain(bool mayFocus)
	{
		const auto line = size_t(currentLine());
		if (line >= _mainLines.size())
			return;
		const std::string path = g_searchedFile.toStdString();
		bool ok = host().npp(NPPM_SWITCHTOFILE_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str())) != 0;
		if (!ok && QFile::exists(g_searchedFile))
			ok = host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str())) != 0;
		if (!ok)
		{
			message(QStringLiteral("Analyse Plugin - Sorry"), QStringLiteral("File could not be opened, were this search result comes from. \nRestart search with [Search]"));
			return;
		}
		host().sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(_mainLines[line]));
		host().sci(SCI_GOTOLINE, static_cast<WPARAM>(_mainLines[line]));
		_mainTop = host().sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(host().sci(SCI_GETFIRSTVISIBLELINE)));
		if (mayFocus)
			(g_cfg.dblClickJumps ? static_cast<QWidget*>(host().currentView()) : widget())->setFocus();
	}

	void searchInResult();
	void patternsChanged();

	void copy()
	{
		const Sci_Position from = S(SCI_GETSELECTIONSTART), to = S(SCI_GETSELECTIONEND);
		if (from == to)
			return;
		auto* mime = new QMimeData;
		std::string text(size_t(to - from) + 1, '\0');
		Sci_TextRangeFull range{ { from, to }, text.data() };
		S(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
		text.pop_back();
		mime->setText(QString::fromStdString(text));
		const QByteArray rtf = richText(from, to);
		mime->setData(QStringLiteral("text/rtf"), rtf);
		mime->setData(QStringLiteral("application/rtf"), rtf);
		QApplication::clipboard()->setMimeData(mime);
	}

	void setLineNumbers(bool on)
	{
		g_cfg.lineNumbers = on;
		rebuild();
	}

public slots:
	void onNotify(Scintilla::NotificationData* data)
	{
		const auto* n = reinterpret_cast<const SCNotification*>(data);
		if (n->nmhdr.code == SCN_DOUBLECLICK)
			nplx::post([this] { jumpToMain(true); });
		else if (n->nmhdr.code == SCN_UPDATEUI && (n->updated & SC_UPDATE_V_SCROLL) && g_cfg.syncScroll)
		{
			const Sci_Position top = S(SCI_GETFIRSTVISIBLELINE);
			if (top == _resultTop) // scrolled by the main view
				return;
			_resultTop = top;
			const auto line = size_t(S(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(top)));
			if (line >= _mainLines.size() || g_searching || currentBuffer() != g_searchedBuffer)
				return;
			host().sci(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<WPARAM>(_mainLines[line]));
			_mainTop = host().sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(host().sci(SCI_GETFIRSTVISIBLELINE)));
		}
	}

protected:
	bool eventFilter(QObject* watched, QEvent* e) override
	{
		if (e->type() == QEvent::ContextMenu)
		{
			contextMenu(static_cast<QContextMenuEvent*>(e)->globalPos());
			return true;
		}
		if (e->type() == QEvent::ShortcutOverride || e->type() == QEvent::KeyPress)
		{
			auto* key = static_cast<QKeyEvent*>(e);
			const bool isCopy = key->matches(QKeySequence::Copy), isFind = key->matches(QKeySequence::Find), isAll = key->matches(QKeySequence::SelectAll);
			if (isCopy || isFind || isAll)
			{
				e->accept();
				if (e->type() == QEvent::KeyPress)
				{
					if (isCopy)
						copy();
					else if (isFind)
						searchInResult();
					else
						S(SCI_SELECTALL);
				}
				return true;
			}
		}
		return QWidget::eventFilter(watched, e);
	}

private:
	void scrollTo(Sci_Position visibleLine)
	{
		S(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(visibleLine));
		_resultTop = S(SCI_GETFIRSTVISIBLELINE);
	}

	void contextMenu(const QPoint& globalPos)
	{
		QMenu menu(this);
		menu.setObjectName(QStringLiteral("AnalyseResultMenu"));
		menu.addAction(QStringLiteral("Copy"), this, [this] { copy(); });
		menu.addAction(QStringLiteral("Select All"), this, [this] { S(SCI_SELECTALL); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Find... [Ctrl+F]"), this, [this] { searchInResult(); });
		menu.addAction(QStringLiteral("Save to file..."), this, [this] {
			const QString path = saveDialog(QStringLiteral("Save Analyse Search Result to File"), _saveFile, QStringLiteral("All (*)"), QString());
			if (!path.isEmpty())
			{
				_saveFile = path;
				updateTitle();
				saveToFile();
			}
		});
		menu.addAction(QStringLiteral("Reset save file"), this, [this] {
			_saveFile.clear();
			updateTitle();
		});
		menu.addAction(QStringLiteral("Save once as Richtext..."), this, [this] {
			const QString path = saveDialog(QStringLiteral("Save Analyse Search Result once as Richtext File"), _rtfFile, QStringLiteral("Richtext (*.rtf)"), QStringLiteral("rtf"));
			if (!path.isEmpty())
			{
				_rtfFile = path;
				write(path, richText(0, S(SCI_GETLENGTH)));
			}
		});
		menu.addSeparator();
		QAction* wrap = menu.addAction(QStringLiteral("Word Wrap"), this, [this] {
			g_cfg.wrap = !g_cfg.wrap;
			applyWrap();
		});
		wrap->setCheckable(true);
		wrap->setChecked(g_cfg.wrap);
		QAction* numbers = menu.addAction(QStringLiteral("Show line numbers"), this, [this] { setLineNumbers(!g_cfg.lineNumbers); });
		numbers->setCheckable(true);
		numbers->setChecked(g_cfg.lineNumbers);
		menu.addAction(QStringLiteral("Options..."), this, [] { showOptions(); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("matching patterns:"))->setEnabled(false);
		if (const auto line = size_t(currentLine()); line < _linePatterns.size())
			for (int i : _linePatterns[line])
				menu.addAction(QStringLiteral("Pat. %1:%2").arg(i + 1).arg(QString(g_entries[size_t(i)].pattern.searchText).replace(QLatin1Char('&'), QLatin1String("&&"))), this, [i] {
					if (g_find)
						g_find->selectPattern(i);
				});
		menu.exec(globalPos);
	}

	QString saveDialog(const QString& title, const QString& file, const QString& filter, const QString& suffix)
	{
		QFileDialog dlg(this, title);
		dlg.setObjectName(QStringLiteral("AnalyseResultSave"));
		dlg.setAcceptMode(QFileDialog::AcceptSave);
		dlg.setFileMode(QFileDialog::AnyFile);
		dlg.setNameFilter(filter);
		dlg.setDefaultSuffix(suffix);
		if (!file.isEmpty())
			dlg.selectFile(file);
		return dlg.exec() == QDialog::Accepted ? dlg.selectedFiles().value(0) : QString();
	}

	bool write(const QString& path, const QByteArray& data)
	{
		QFile f(path);
		if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.flush())
			return true;
		message(QStringLiteral("AnalysePlugin"), QStringLiteral("Problem in save"), true);
		return false;
	}

	// tclFindResultDlg::saveSearchDoc: the bound file gets every new result, in UTF-8 with a BOM
	void saveToFile()
	{
		if (_saveFile.isEmpty())
			return;
		std::string text(size_t(S(SCI_GETLENGTH)) + 1, '\0');
		S(SCI_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()));
		text.pop_back();
		if (!write(_saveFile, "\xEF\xBB\xBF" + QByteArray::fromStdString(text)))
		{
			_saveFile.clear(); // not again at each search
			updateTitle();
		}
	}

	// ScintillaSearchView::doRichTextCopy: colors 2n (text) and 2n+1 (background) for each style
	QByteArray richText(Sci_Position from, Sci_Position to) const
	{
		QByteArray rtf = "{\\rtf1\\ansi\\ansicpg1252\\lang1024\\noproof\\uc1 \\deff0{\\fonttbl{\\f0\\fnil\\fcharset0\\fprq1 Courier New;}}\n{\\colortbl";
		auto addColor = [&rtf](Color c) {
			rtf += "\n\\red" + QByteArray::number(c & 0xFF) + "\\green" + QByteArray::number((c >> 8) & 0xFF) + "\\blue" + QByteArray::number((c >> 16) & 0xFF) + ";";
		};
		addColor(g_cfg.defPattern.color);
		addColor(g_cfg.defPattern.bgColor);
		for (const Entry& e : g_entries)
		{
			addColor(e.pattern.color);
			addColor(e.pattern.bgColor);
		}
		rtf += "}\n\\fs20\\sa0\\sl0\n";
		std::string cells(size_t(to - from) * 2 + 2, '\0');
		Sci_TextRangeFull range{ { from, to }, cells.data() };
		S(SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&range));
		int previous = -1;
		for (size_t i = 0; i < size_t(to - from);)
		{
			const auto c = static_cast<unsigned char>(cells[i * 2]);
			const int style = static_cast<unsigned char>(cells[i * 2 + 1]);
			if (style != previous)
			{
				const int color = style == STYLE_DEFAULT ? 0 : style < STYLE_DEFAULT ? style : style - 8;
				rtf += "\\cf" + QByteArray::number(color * 2) + "\\highlight" + QByteArray::number(color * 2 + 1) + " ";
				previous = style;
			}
			if (c < 0x80)
			{
				if (c == '\n')
					rtf += "\\par ";
				else if (c != '\r' && c != 0)
				{
					if (c == '\\' || c == '{' || c == '}')
						rtf += '\\';
					rtf += char(c);
				}
				++i;
				continue;
			}
			const size_t length = std::min<size_t>(c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2, size_t(to - from) - i);
			QByteArray sequence;
			for (size_t k = 0; k < length; ++k)
				sequence += cells[(i + k) * 2];
			for (const QChar u : QString::fromUtf8(sequence))
				rtf += "\\u" + QByteArray::number(static_cast<short>(u.unicode())) + "?";
			i += length;
		}
		return rtf + "\\par }";
	}

	NppHandle _view;
	std::vector<Sci_Position> _mainLines;        // the line of the document of each result line
	std::vector<std::vector<int>> _linePatterns; // its patterns, in the order of the list
	Sci_Position _mainTop = 0, _resultTop = 0;   // the last synchronized positions
	QString _saveFile, _rtfFile;
	QPointer<SearchInResult> _search;
};

// ---- "Search in Result" (tclFindResultSearchDlg)

class SearchInResult : public QDialog
{
public:
	explicit SearchInResult(ResultPanel* panel) : QDialog(panel), _panel(panel)
	{
		setObjectName(QStringLiteral("AnalysePluginFindResult"));
		setWindowTitle(QStringLiteral("Search in Result"));
		_text = new QComboBox;
		_text->setObjectName(QStringLiteral("SearchText"));
		_text->setEditable(true);
		_text->setInsertPolicy(QComboBox::NoInsert);
		_text->setCompleter(nullptr);
		_type = new QComboBox;
		_type->setObjectName(QStringLiteral("SearchType"));
		fillTypes(_type, SEARCH_TYPES, SearchTypeCount);
		_word = new QCheckBox(QStringLiteral("Whole word"));
		_word->setObjectName(QStringLiteral("WholeWord"));
		_case = new QCheckBox(QStringLiteral("Case"));
		_case->setObjectName(QStringLiteral("MatchCase"));
		_wrap = new QCheckBox(QStringLiteral("Wrap around"));
		_wrap->setObjectName(QStringLiteral("Wrap"));
		_wrap->setChecked(true);
		auto* direction = new QGroupBox(QStringLiteral("Search Direction"));
		_up = new QRadioButton(QStringLiteral("&Up"));
		_up->setObjectName(QStringLiteral("Up"));
		auto* down = new QRadioButton(QStringLiteral("&Down"));
		down->setObjectName(QStringLiteral("Down"));
		down->setChecked(true);
		auto* directionLayout = new QVBoxLayout(direction);
		directionLayout->addWidget(_up);
		directionLayout->addWidget(down);
		_patterns = new QListWidget;
		_patterns->setObjectName(QStringLiteral("Patterns"));

		auto* top = new QHBoxLayout(this);
		auto* left = new QVBoxLayout;
		auto* grid = new QGridLayout;
		grid->addWidget(_text, 0, 0, 1, 3);
		grid->addWidget(_word, 1, 0, 1, 2);
		grid->addWidget(_case, 2, 0, 1, 2);
		grid->addWidget(direction, 1, 2, 2, 1);
		grid->addWidget(new QLabel(QStringLiteral("Search type")), 3, 0);
		grid->addWidget(_type, 3, 1);
		grid->addWidget(_wrap, 3, 2);
		left->addLayout(grid);
		left->addStretch();
		auto* buttons = new QHBoxLayout;
		auto button = [&](const char* text, const char* name, std::function<void()> fn) {
			auto* b = new QPushButton(QLatin1String(text));
			b->setObjectName(QLatin1String(name));
			connect(b, &QPushButton::clicked, this, std::move(fn));
			buttons->addWidget(b);
			return b;
		};
		button("Find", "Find", [this] { findNext(); })->setDefault(true);
		button("Find First", "FindFirst", [this] { findFirst(); });
		button("&Count", "Count", [this] { count(); });
		button("Close", "Close", [this] { hide(); });
		left->addLayout(buttons);
		top->addLayout(left);
		top->addWidget(_patterns, 1);
		connect(_patterns, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
			const int i = _patterns->row(item);
			if (i >= 0 && i < int(g_entries.size()))
				setPattern(g_entries[size_t(i)].pattern);
		});
		Pattern def = g_cfg.defPattern;
		setPattern(def);
		refill();
	}

	void refill()
	{
		_patterns->clear();
		for (const Entry& e : g_entries)
		{
			auto* item = new QListWidgetItem(e.pattern.searchText, _patterns);
			item->setForeground(toQColor(e.pattern.color));
			item->setBackground(toQColor(e.pattern.bgColor));
		}
	}

private:
	void setPattern(const Pattern& p)
	{
		setComboText(_text, p.searchText);
		_type->setCurrentIndex(p.searchType);
		_word->setChecked(p.wholeWord);
		_case->setChecked(p.matchCase);
	}

	// -1: not found; -2: nothing to search for
	Sci_Position search(Sci_Position from, Sci_Position to)
	{
		const QString text = _text->currentText();
		if (text.isEmpty())
		{
			message(QStringLiteral("Find in Result"), QStringLiteral("Search string empty!"));
			return -2;
		}
		setComboText(_text, text);
		const int type = _type->currentIndex();
		int flags = (_case->isChecked() ? SCFIND_MATCHCASE : 0) | (_word->isChecked() ? SCFIND_WHOLEWORD : 0);
		if (type == Regex || type == RegexMultiline)
			flags |= SCFIND_REGEXP | SCFIND_POSIX | (type == RegexMultiline ? REGEXP_DOTMATCHESNL : 0);
		const std::string needle = type == Escaped ? unescape(text) : text.toStdString();
		_panel->S(SCI_SETSEARCHFLAGS, static_cast<WPARAM>(flags));
		_panel->S(SCI_SETTARGETRANGE, static_cast<WPARAM>(from), to);
		const Sci_Position at = _panel->S(SCI_SEARCHINTARGET, needle.size(), reinterpret_cast<LPARAM>(needle.data()));
		_panel->S(SCI_SETSTATUS, SC_STATUS_OK);
		return at < 0 ? -1 : at;
	}

	bool isEmptyResult()
	{
		if (_panel->S(SCI_GETLENGTH) > 0)
			return false;
		message(QStringLiteral("Find in Result"), QStringLiteral("Result window empty!"));
		return true;
	}

	void showMatch(Sci_Position start)
	{
		if (start == -1)
			message(QStringLiteral("Find in Result"), QStringLiteral("Can't find the text!"));
		if (start < 0)
			return;
		const Sci_Position end = _panel->S(SCI_GETTARGETEND);
		_panel->S(SCI_SETSEL, static_cast<WPARAM>(end), start);
		_panel->jumpToMain(false);
	}

	void findFirst()
	{
		if (!isEmptyResult())
			showMatch(search(0, _panel->S(SCI_GETLENGTH)));
	}

	void findNext()
	{
		if (isEmptyResult())
			return;
		const Sci_Position length = _panel->S(SCI_GETLENGTH);
		const bool down = !_up->isChecked();
		Sci_Position at = down ? search(_panel->S(SCI_GETSELECTIONEND), length) : search(_panel->S(SCI_GETSELECTIONSTART), 0);
		if (at == -1 && _wrap->isChecked())
			at = down ? search(0, length) : search(length, 0);
		showMatch(at);
	}

	void count()
	{
		const Sci_Position length = _panel->S(SCI_GETLENGTH);
		int n = 0;
		for (Sci_Position from = 0; from < length;)
		{
			const Sci_Position at = search(from, length);
			if (at == -2)
				return;
			if (at < 0)
				break;
			++n;
			const Sci_Position end = _panel->S(SCI_GETTARGETEND);
			from = end > at ? end : _panel->S(SCI_POSITIONAFTER, static_cast<WPARAM>(end));
		}
		message(QStringLiteral("Count Instances"), QStringLiteral("%1 instances found.").arg(n));
	}

	ResultPanel* _panel;
	QComboBox *_text, *_type;
	QCheckBox *_word, *_case, *_wrap;
	QRadioButton* _up;
	QListWidget* _patterns;
};

void ResultPanel::searchInResult()
{
	if (!_search)
		_search = new SearchInResult(this);
	_search->show();
	_search->raise();
	_search->activateWindow();
	_search->findChild<QComboBox*>(QStringLiteral("SearchText"))->setFocus();
}

void ResultPanel::patternsChanged()
{
	if (_search)
		_search->refill();
}

// ---- the docks

QByteArray g_findInfo, g_resultInfo;
DockedWidgetData g_findDock, g_resultDock;

void FindPanel::updateTitle()
{
	g_findInfo = g_cfg.caption ? QFileInfo(g_cfg.configFiles.first()).fileName().toUtf8() : QByteArray();
	g_findDock.pszAddInfo = g_findInfo.constData();
	host().npp(NPPM_DMMUPDATEDISPINFO, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(this)));
}

void FindPanel::patternsChanged()
{
	if (g_result)
		g_result->patternsChanged();
}

void ResultPanel::updateTitle()
{
	QString s = g_searchedFile;
	if (!_saveFile.isEmpty())
		s += QStringLiteral(" -> ") + _saveFile;
	g_resultInfo = s.toUtf8();
	g_resultDock.pszAddInfo = g_resultInfo.constData();
	host().npp(NPPM_DMMUPDATEDISPINFO, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(this)));
}

void registerDock(DockedWidgetData& dock, QWidget* w, const char* name, int id, UINT side, const char* info)
{
	dock = DockedWidgetData();
	dock.hClient = w;
	dock.pszName = name;
	dock.dlgID = id;
	dock.uMask = side | DWS_ADDINFO;
	dock.pszAddInfo = info;
	dock.pszModuleName = "AnalysePlugin.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
}

void ensurePanels()
{
	if (!g_result)
	{
		g_result = new ResultPanel;
		registerDock(g_resultDock, g_result, "Analyse Result", RESULT_DOCK_ID, DWS_DF_CONT_BOTTOM, g_resultInfo.constData());
	}
	if (!g_find)
	{
		g_find = new FindPanel;
		registerDock(g_findDock, g_find, "Analyse Plugin", ShowFindDlg, DWS_DF_CONT_RIGHT, g_findInfo.constData());
		const bool hasCaption = g_cfg.caption;
		if (g_entries.empty() && QFile::exists(xmlPath()))
			g_find->loadConfig(xmlPath(), FindPanel::Replace, false); // the patterns of the last session
		g_find->setCaption(hasCaption);
	}
}

bool isShown() { return g_find && g_find->isVisible(); }

void showPanels(bool findPanel, bool resultPanel)
{
	if (findPanel || resultPanel)
		ensurePanels();
	if (g_result)
		host().npp(resultPanel ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_result)));
	if (g_find)
		host().npp(findPanel ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_find)));
	host().setMenuCheck(g_funcs[ShowFindDlg], findPanel);
}

// ---- the search

// bookmarks at the found lines of the searched document, when it is the current one
void updateBookmarks()
{
	if (!g_searchedBuffer || currentBuffer() != g_searchedBuffer)
		return;
	const LRESULT id = host().npp(NPPM_GETBOOKMARKID);
	std::vector<int>& handles = g_bookmarks[g_searchedBuffer];
	for (int handle : handles)
		host().sci(SCI_MARKERDELETEHANDLE, static_cast<WPARAM>(handle));
	handles.clear();
	if (!g_cfg.useBookmark)
		return;
	std::vector<Sci_Position> lines;
	for (const Entry& e : g_entries)
		if (!e.dirty && e.pattern.doSearch)
			for (const Position& p : e.found)
				lines.push_back(p.line);
	std::sort(lines.begin(), lines.end());
	lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
	for (Sci_Position line : lines)
	{
		if (host().sci(SCI_MARKERGET, static_cast<WPARAM>(line)) & (1 << id))
			continue; // the user's own bookmark
		const LRESULT handle = host().sci(SCI_MARKERADD, static_cast<WPARAM>(line), id);
		if (handle >= 0)
			handles.push_back(int(handle));
	}
}

void rebuildResult()
{
	if (g_searching)
		return;
	updateBookmarks();
	if (g_result)
		g_result->rebuild();
}

void clearResult()
{
	for (Entry& e : g_entries)
	{
		e.dirty = true;
		e.found.clear();
	}
	g_lines.clear();
	rebuildResult();
	g_searchedFile.clear();
	g_searchedBuffer = 0;
	if (g_result)
		g_result->updateTitle();
}

// while a search runs: Escape cancels it, no other input gets through
class SearchGuard : public QObject
{
public:
	SearchGuard()
	{
		qApp->installEventFilter(this);
		_timer.start();
	}
	bool canceled()
	{
		if (_timer.elapsed() > 200)
		{
			QApplication::processEvents();
			_timer.restart();
		}
		return _canceled;
	}

protected:
	bool eventFilter(QObject*, QEvent* e) override
	{
		switch (e->type())
		{
			case QEvent::KeyPress:
				if (static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape)
					_canceled = true;
				return true;
			case QEvent::KeyRelease:
			case QEvent::Shortcut:
			case QEvent::MouseButtonPress:
			case QEvent::MouseButtonRelease:
			case QEvent::MouseButtonDblClick:
			case QEvent::Wheel:
			case QEvent::ContextMenu:
			case QEvent::Drop:
				return true;
			case QEvent::Close:
				e->ignore();
				return true;
			default:
				return false;
		}
	}

private:
	QElapsedTimer _timer;
	bool _canceled = false;
};

// AnalysePlugin::doFindPattern; false: canceled
bool findPattern(Entry& e, SearchGuard& guard, QStringList& errors)
{
	e.found.clear();
	const Pattern& p = e.pattern;
	const NppHandle view = host().currentView();
	auto S = [view](UINT msg, WPARAM w = 0, LPARAM l = 0) { return host().sciOn(view, msg, w, l); };
	const std::string text = p.searchType == Escaped ? unescape(p.searchText) : p.searchText.toStdString();
	const Sci_Position length = S(SCI_GETLENGTH);
	if (!p.doSearch || text.empty() || length < 1)
	{
		e.dirty = false;
		return true;
	}
	int flags = REGEXP_EMPTYMATCH_ALL | REGEXP_SKIPCRLFASONE;
	if (p.searchType == Regex || p.searchType == RegexMultiline)
		flags |= SCFIND_REGEXP | SCFIND_POSIX | (p.searchType == RegexMultiline ? REGEXP_DOTMATCHESNL : 0);
	flags |= (p.matchCase ? SCFIND_MATCHCASE : 0) | (p.wholeWord ? SCFIND_WHOLEWORD : 0);
	Sci_Position from = 0;
	while (from <= length)
	{
		if (guard.canceled())
		{
			e.found.clear();
			return false;
		}
		S(SCI_SETSEARCHFLAGS, static_cast<WPARAM>(flags));
		S(SCI_SETTARGETRANGE, static_cast<WPARAM>(from), length);
		const Sci_Position at = S(SCI_SEARCHINTARGET, text.size(), reinterpret_cast<LPARAM>(text.data()));
		const LRESULT status = S(SCI_GETSTATUS);
		if (status != SC_STATUS_OK)
			S(SCI_SETSTATUS, SC_STATUS_OK);
		if (at == -2 || status == SC_STATUS_WARN_REGEX)
		{
			errors << QStringLiteral("Invalid regular expression: ") + p.searchText;
			break;
		}
		if (at < 0)
			break;
		const Sci_Position start = S(SCI_GETTARGETSTART), end = S(SCI_GETTARGETEND);
		const Sci_Position last = S(SCI_LINEFROMPOSITION, static_cast<WPARAM>(end));
		for (Sci_Position line = S(SCI_LINEFROMPOSITION, static_cast<WPARAM>(start)); line <= last; ++line)
			e.found.push_back({ start, end, line });
		if (end > start)
			from = end;
		else if (end >= length)
			break;
		else
			from = S(SCI_POSITIONAFTER, static_cast<WPARAM>(end));
	}
	e.dirty = false;
	return true;
}

void searchPatterns()
{
	if (g_searching || !g_find)
		return;
	const UINT_PTR buffer = currentBuffer();
	const QString path = QString::fromStdString(host().currentPath());
	const bool allClean = std::none_of(g_entries.begin(), g_entries.end(), [](const Entry& e) { return e.dirty; });
	if (buffer != g_searchedBuffer || path != g_searchedFile || g_docModified || allClean)
	{
		g_lines.clear();
		for (Entry& e : g_entries)
		{
			e.dirty = true;
			e.found.clear();
		}
	}
	g_searchedBuffer = buffer;
	g_searchedFile = path;
	g_docModified = false;
	g_lineNumSize = int(std::to_string(host().sci(SCI_GETLINECOUNT)).size());

	g_searching = true;
	g_find->setSearching(true, int(g_entries.size()));
	QStringList errors;
	{
		SearchGuard guard;
		int i = 0;
		for (Entry& e : g_entries)
		{
			g_find->setProgress(i++);
			if (!e.dirty)
				continue;
			if (!findPattern(e, guard, errors))
				break;
			for (const Position& p : e.found)
			{
				FoundLine& line = g_lines[p.line];
				if (!line.text.empty())
					continue;
				line.start = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(p.line));
				line.text = host().textRange(line.start, host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(p.line)));
				std::replace(line.text.begin(), line.text.end(), '\0', ' ');
			}
		}
	}
	g_find->setSearching(false, 0);
	g_searching = false;
	rebuildResult();
	if (g_result)
	{
		g_result->updateTitle();
		g_result->syncFromMain(true);
	}
	g_find->setHitsVisible(true);
	if (!errors.isEmpty())
		message(QStringLiteral("Error in pattern"), errors.join(QLatin1Char('\n')), true);
}

// fromPanel: the edited fields are taken over first, as "Action on Enter" says
void doSearch(bool fromPanel)
{
	if (g_searching)
		return;
	ensurePanels();
	if (fromPanel && !g_find->beforeSearch())
		return;
	if (isShown())
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_result)));
	searchPatterns();
}

// ---- "Analyse Plugin Options" (ConfigDialog, AddCtxDlg)

void showContextMenuHelp()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("AnalysePluginContextMenu"));
	dlg.setWindowTitle(QStringLiteral("Analyse Plugin context menu commands"));
	auto* layout = new QVBoxLayout(&dlg);
	layout->addWidget(new QLabel(QStringLiteral("Please copy following lines into the clip board and add them into the context menu file.")));
	auto* text = new QPlainTextEdit(QStringLiteral(
		"<Item FolderName=\"AnalysePlugin\" PluginEntryName=\"AnalysePlugin\" PluginCommandItemName=\"Add selection as patterns\" />\n"
		"<Item FolderName=\"AnalysePlugin\" PluginEntryName=\"AnalysePlugin\" PluginCommandItemName=\"Search now\" />\n"));
	text->setReadOnly(true);
	text->setLineWrapMode(QPlainTextEdit::NoWrap);
	layout->addWidget(text);
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok);
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	layout->addWidget(box);
	dlg.resize(760, 160);
	dlg.exec();
}

void showOptions()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("AnalysePluginOptions"));
	dlg.setWindowTitle(QStringLiteral("Analyse Plugin Options"));
	auto check = [](const char* name, const char* text, bool on) {
		auto* c = new QCheckBox(QLatin1String(text));
		c->setObjectName(QLatin1String(name));
		c->setChecked(on);
		return c;
	};
	auto combo = [](const char* name) {
		auto* c = new QComboBox;
		c->setObjectName(QLatin1String(name));
		return c;
	};
	const Pattern& def = g_cfg.defPattern;

	auto* defaults = new QGroupBox(QStringLiteral("Default Values"));
	auto* d = new QGridLayout(defaults);
	QComboBox* searchType = combo("SearchType");
	fillTypes(searchType, SEARCH_TYPES, SearchTypeCount);
	searchType->setCurrentIndex(def.searchType);
	QCheckBox* matchCase = check("MatchCase", "Search case sensitive", def.matchCase);
	QCheckBox* wholeWord = check("WholeWord", "Search whole word", def.wholeWord);
	QCheckBox* doSearchBox = check("DoSearch", "Do Search", def.doSearch);
	QCheckBox* hide = check("HideText", "Hide text", def.hideText);
	auto* fg = new ColorButton("ColorFg");
	fg->setColor(def.color);
	auto* bg = new ColorButton("ColorBg");
	bg->setColor(def.bgColor);
	QComboBox* selection = combo("SelectionOn");
	fillTypes(selection, SELECTION_TYPES, SelectionTypeCount);
	selection->setCurrentIndex(def.selection);
	d->addWidget(new QLabel(QStringLiteral("Search type")), 0, 0);
	d->addWidget(searchType, 0, 1);
	d->addWidget(matchCase, 1, 0, 1, 2);
	d->addWidget(wholeWord, 2, 0, 1, 2);
	d->addWidget(doSearchBox, 3, 0, 1, 2);
	d->addWidget(hide, 4, 0, 1, 2);
	d->addWidget(new QLabel(QStringLiteral("Color Foreground")), 5, 0);
	d->addWidget(fg, 5, 1);
	d->addWidget(new QLabel(QStringLiteral("Color Background")), 6, 0);
	d->addWidget(bg, 6, 1);
	d->addWidget(new QLabel(QStringLiteral("Selection on")), 7, 0);
	d->addWidget(selection, 7, 1);

	auto* behaviour = new QGroupBox(QStringLiteral("Behaviour"));
	auto* b = new QGridLayout(behaviour);
	QCheckBox* bookmarks = check("UseBookmarks", "Use bookmarks in text", g_cfg.useBookmark);
	QCheckBox* autoUpdate = check("AutoUpdate", "Auto update on modify", g_cfg.autoUpdate);
	QCheckBox* sync = check("SyncScroll", "Synchronize view scrolling", g_cfg.syncScroll);
	QCheckBox* jump = check("DblClickJumps", "Dbl-Click jumps to EditView", g_cfg.dblClickJumps);
	QComboBox* onEnter = combo("OnEnter");
	fillTypes(onEnter, ON_ENTER, 3);
	onEnter->setCurrentIndex(g_cfg.onEnter);
	QComboBox* configFiles = combo("ConfigFiles");
	configFiles->setEditable(true);
	configFiles->setValidator(new QIntValidator(1, 30, configFiles));
	configFiles->addItems({ QStringLiteral("4"), QStringLiteral("10") });
	configFiles->setEditText(QString::number(g_cfg.maxConfigFiles));
	auto* addCommand = new QPushButton(QStringLiteral("add command"));
	addCommand->setObjectName(QStringLiteral("AddCommand"));
	b->addWidget(bookmarks, 0, 0, 1, 2);
	b->addWidget(autoUpdate, 1, 0, 1, 2);
	b->addWidget(sync, 2, 0, 1, 2);
	b->addWidget(jump, 3, 0, 1, 2);
	b->addWidget(new QLabel(QStringLiteral("Action on Enter")), 4, 0);
	b->addWidget(onEnter, 4, 1);
	b->addWidget(new QLabel(QStringLiteral("Recently used config files")), 5, 0);
	b->addWidget(configFiles, 5, 1);
	b->addWidget(new QLabel(QStringLiteral("Editor context menu")), 6, 0);
	b->addWidget(addCommand, 6, 1);

	auto* fontBox = new QGroupBox(QStringLiteral("Result Window Font"));
	auto* f = new QGridLayout(fontBox);
	auto* fontName = new QFontComboBox;
	fontName->setObjectName(QStringLiteral("FontName"));
	fontName->setEditText(g_cfg.fontName);
	QComboBox* fontSize = combo("FontSize");
	fontSize->setEditable(true);
	fontSize->setValidator(new QIntValidator(1, 200, fontSize));
	for (int size : { 6, 7, 8, 9, 10, 11, 12, 14, 16, 18, 20 })
		fontSize->addItem(QString::number(size));
	fontSize->setEditText(QString::number(g_cfg.fontSize));
	QCheckBox* lineNumbers = check("LineNumbers", "Show line numbers in result", g_cfg.lineNumbers);
	QCheckBox* wrap = check("WordWrap", "Word wrap mode in result", g_cfg.wrap);
	f->addWidget(new QLabel(QStringLiteral("Name")), 0, 0);
	f->addWidget(fontName, 0, 1);
	f->addWidget(new QLabel(QStringLiteral("Size")), 1, 0);
	f->addWidget(fontSize, 1, 1);
	f->addWidget(lineNumbers, 2, 0, 1, 2);
	f->addWidget(wrap, 3, 0, 1, 2);

	auto* layout = new QGridLayout(&dlg);
	layout->addWidget(defaults, 0, 0);
	layout->addWidget(behaviour, 0, 1);
	layout->addWidget(fontBox, 1, 0);
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	layout->addWidget(box, 1, 1, Qt::AlignBottom);
	QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	bool editContextMenu = false;
	QObject::connect(addCommand, &QPushButton::clicked, &dlg, [&] {
		editContextMenu = true;
		dlg.reject();
	});
	const bool accepted = dlg.exec() == QDialog::Accepted;
	if (editContextMenu)
	{
		host().npp(NPPM_MENUCOMMAND, 0, IDM_SETTING_EDITCONTEXTMENU);
		showContextMenuHelp();
	}
	if (!accepted)
		return;

	Pattern p = g_cfg.defPattern;
	p.searchType = static_cast<SearchType>(searchType->currentIndex());
	p.matchCase = matchCase->isChecked();
	p.wholeWord = wholeWord->isChecked();
	p.doSearch = doSearchBox->isChecked();
	p.hideText = hide->isChecked();
	p.color = fg->color();
	p.bgColor = bg->color();
	p.selection = static_cast<SelectionType>(selection->currentIndex());
	g_cfg.defPattern = p;
	g_cfg.useBookmark = bookmarks->isChecked();
	g_cfg.autoUpdate = autoUpdate->isChecked();
	g_cfg.syncScroll = sync->isChecked();
	g_cfg.dblClickJumps = jump->isChecked();
	g_cfg.onEnter = onEnter->currentIndex();
	g_cfg.maxConfigFiles = std::max(1, configFiles->currentText().toInt());
	while (g_cfg.configFiles.size() > g_cfg.maxConfigFiles)
		g_cfg.configFiles.removeLast();
	g_cfg.fontName = fontName->currentText();
	g_cfg.fontSize = std::max(1, fontSize->currentText().toInt());
	g_cfg.lineNumbers = lineNumbers->isChecked();
	g_cfg.wrap = wrap->isChecked();
	if (g_find && g_find->row() < 0)
		g_find->setDialog(p);
	if (g_result)
		g_result->applyWrap();
	rebuildResult();
}

// ---- "Analyse Plugin Help Dialog" (HelpDialog)

void showHelp()
{
	const nplx::PortInfo port = NPLX_PORT_INFO;
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("AnalysePluginHelp"));
	dlg.setWindowTitle(QString::fromStdString(nplx::aboutTitle(port)));
	auto* layout = new QVBoxLayout(&dlg);
	auto* header = new QLabel(QStringLiteral("<b>%1</b> %2<br>A NotePadLX port: <a href=\"%3\">%3</a><br>Based on %4 by %5<br><a href=\"%6\">%6</a>")
			.arg(QString::fromStdString(nplx::portedName(port.folder)), QString::fromUtf8(port.version), QString::fromStdString(nplx::portUrl(port.folder)),
				QString::fromUtf8(port.name), QString::fromUtf8(port.author), QString::fromUtf8(port.upstream)));
	header->setObjectName(QStringLiteral("aboutHeader"));
	header->setOpenExternalLinks(true);
	header->setAlignment(Qt::AlignHCenter);
	layout->addWidget(header);
	auto* text = new QPlainTextEdit(QString::fromUtf8(AP_MANUAL));
	text->setObjectName(QStringLiteral("Description"));
	text->setReadOnly(true);
	text->setFont(QFont(QStringLiteral("Monospace")));
	auto* buttons = new QHBoxLayout;
	auto button = [&](const char* title, const char* content) {
		auto* b = new QPushButton(QLatin1String(title));
		b->setObjectName(QLatin1String(title));
		QObject::connect(b, &QPushButton::clicked, text, [text, content] { text->setPlainText(QString::fromUtf8(content)); });
		buttons->addWidget(b);
	};
	button("Manual", AP_MANUAL);
	button("Changes", AP_CHANGES);
	buttons->addStretch();
	auto* close = new QPushButton(QStringLiteral("Close"));
	close->setObjectName(QStringLiteral("Close"));
	close->setDefault(true);
	QObject::connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
	buttons->addWidget(close);
	layout->addLayout(buttons);
	layout->addWidget(text, 1);
	dlg.resize(760, 560);
	dlg.exec();
}

// ---- commands

void toggleShowFindDlg()
{
	const bool show = !isShown();
	// the first time as in the last session (showSearch), then both together
	showPanels(show, show && (g_result || g_cfg.resultVisible));
}

void addSelectionToPatterns()
{
	const QString selected = QString::fromStdString(host().selectedText());
	if (selected.isEmpty())
	{
		message(QStringLiteral("AnalysePlugin Selection to Patterns"), QStringLiteral("Please select a text or text block to be taken as patterns."));
		return;
	}
	if (!isShown())
		showPanels(true, g_result && g_result->isVisible());
	for (QString line : selected.split(QLatin1Char('\n')))
	{
		if (line.endsWith(QLatin1Char('\r')))
			line.chop(1);
		if (!line.isEmpty())
			g_find->addText(line);
	}
}

void runSearch()
{
	if (!isShown())
		showPanels(true, true);
	doSearch(true);
}

// ---- settings: AnalysePlugin.ini

void loadSettings()
{
	nplx::Settings s("AnalysePlugin");
	auto text = [&](const char* key) { return QString::fromStdString(s.get(SECTION, key)); };
	auto flag = [&](const char* key, bool def) { return s.getInt(SECTION, key, def ? 1 : 0) != 0; };
	g_cfg.resultVisible = flag("showSearch", true);
	g_cfg.searchHistory = text("searchHistory");
	g_cfg.commentHistory = text("commentHistory");
	g_cfg.groupHistory = text("groupHistory");
	g_cfg.defPattern.setOptions(text("defaultOptions"));
	g_cfg.useBookmark = flag("useBookmark", true);
	g_cfg.wrap = flag("resWinWordWrap", false);
	g_cfg.lineNumbers = flag("displayLineNo", true);
	g_cfg.autoUpdate = flag("onAutoUpdate", false);
	g_cfg.syncScroll = flag("syncedScrolling", true);
	g_cfg.dblClickJumps = flag("dblclkJumps2EditView", true);
	g_cfg.onEnter = std::clamp(s.getInt(SECTION, "onEnterAction", 0), 0, 2);
	g_cfg.fontName = text("resultFontName");
	g_cfg.fontSize = std::max(1, s.getInt(SECTION, "resultFontSize", 8));
	const QStringList colors = text("customColors").split(QLatin1Char(','), Qt::SkipEmptyParts);
	for (int i = 0; i < CUSTOM_COLORS && i < colors.size(); ++i)
		g_cfg.customColors[i] = colorFromName(colors[i]);
	g_cfg.maxConfigFiles = std::max(1, s.getInt(SECTION, "maxNumOfConfigFiles", 4));
	const int files = std::min(s.getInt(SECTION, "numberOfLastConfigFiles", 0), g_cfg.maxConfigFiles);
	g_cfg.configFiles.clear();
	for (int i = 0; i < files; ++i)
		if (const QString path = text(i ? ("lastSearchConfigFile" + std::to_string(i)).c_str() : "lastSearchConfigFile"); !path.isEmpty())
			g_cfg.configFiles << path;
	g_cfg.caption = flag("findFileCaption", false);
	g_cfg.columnWidths = text("configListColumnWidths");
	g_cfg.columnOrder = text("configListColumnOrder");
	g_cfg.orderHideWidth = s.getInt(SECTION, "orderNumHideColWidth", 0);
}

void saveSettings()
{
	if (g_find)
	{
		g_find->saveState();
		writeConfig(xmlPath(), g_entries, false);
	}
	nplx::Settings s("AnalysePlugin");
	auto text = [&](const std::string& key, const QString& value) { s.set(SECTION, key, value.toStdString()); };
	auto number = [&](const char* key, int value) { s.setInt(SECTION, key, value); };
	number("doAnalyse", isShown());
	if (g_result)
		number("showSearch", g_result->isVisible() || !isShown());
	text("lastFile", g_searchedFile);
	text("searchHistory", g_cfg.searchHistory);
	text("commentHistory", g_cfg.commentHistory);
	text("groupHistory", g_cfg.groupHistory);
	text("defaultOptions", g_cfg.defPattern.options());
	number("useBookmark", g_cfg.useBookmark);
	number("resWinWordWrap", g_cfg.wrap);
	number("displayLineNo", g_cfg.lineNumbers);
	number("onAutoUpdate", g_cfg.autoUpdate);
	number("syncedScrolling", g_cfg.syncScroll);
	number("dblclkJumps2EditView", g_cfg.dblClickJumps);
	number("onEnterAction", g_cfg.onEnter);
	text("resultFontName", g_cfg.fontName);
	number("resultFontSize", g_cfg.fontSize);
	QStringList colors;
	for (Color c : g_cfg.customColors)
		colors << QStringLiteral("#%1").arg(c, 6, 16, QLatin1Char('0'));
	text("customColors", colors.join(QLatin1Char(',')));
	number("maxNumOfConfigFiles", g_cfg.maxConfigFiles);
	text("configListColumnWidths", g_cfg.columnWidths);
	text("configListColumnOrder", g_cfg.columnOrder);
	number("numberOfLastConfigFiles", int(g_cfg.configFiles.size()));
	text("lastSearchConfigFile", g_cfg.configFiles.value(0));
	for (int i = 1; i < g_cfg.configFiles.size(); ++i)
		text("lastSearchConfigFile" + std::to_string(i), g_cfg.configFiles[i]);
	number("findFileCaption", g_cfg.caption);
	number("orderNumHideColWidth", g_cfg.orderHideWidth);
	s.save();
}

// ---- notifications

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			g_updateTimer = new QTimer(mainWindow());
			g_updateTimer->setSingleShot(true);
			g_updateTimer->setInterval(500);
			QObject::connect(g_updateTimer, &QTimer::timeout, mainWindow(), [] {
				if (isShown() && !g_entries.empty() && currentBuffer() == g_searchedBuffer)
					searchPatterns();
			});
			break;

		case NPPN_FILEBEFORELOAD:
			g_ignoreModify = true;
			break;

		case NPPN_FILECLOSED:
			g_bookmarks.erase(n->nmhdr.idFrom);
			if (n->nmhdr.idFrom == g_searchedBuffer)
				g_searchedBuffer = 0; // the result stays; a double click opens the file again
			break;

		case NPPN_SHUTDOWN:
			saveSettings();
			break;

		case SCN_MODIFIED:
			if (!(n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) || n->nmhdr.hwndFrom != host().currentView() || !g_searchedBuffer)
				break;
			if (currentBuffer() == g_searchedBuffer)
			{
				g_docModified = true;
				if (g_updateTimer && !g_ignoreModify && g_cfg.autoUpdate && isShown())
					g_updateTimer->start();
			}
			break;

		case SCN_UPDATEUI:
			if (n->nmhdr.hwndFrom != host().currentView())
				break;
			g_ignoreModify = false;
			if ((n->updated & SC_UPDATE_V_SCROLL) && g_cfg.syncScroll && g_result && !g_searching && g_searchedBuffer && currentBuffer() == g_searchedBuffer)
				g_result->syncFromMain(false);
			break;

		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }

FuncItem* functions()
{
	static bool isDone = false;
	if (!isDone)
	{
		isDone = true;
		auto item = [](Cmd cmd, const char* name, void (*fn)()) {
			nplx::setItemName(g_funcs[cmd], name);
			g_funcs[cmd]._pFunc = fn;
		};
		item(ShowFindDlg, "Show Analyse Dialog", toggleShowFindDlg);
		item(AddSelToPatt, "Add selection as patterns", addSelectionToPatterns);
		item(RunSearch, "Search now", runSearch);
		item(ShowOptions, "Options...", showOptions);
		item(ShowHelp, "Help...", showHelp);
		loadSettings();
	}
	return g_funcs;
}

}

NPLX_PLUGIN_ENTRY_POINTS("AnalysePlugin", functions(), CmdCount, onNotify, onMessage)

#include "AnalysePlugin.moc"
