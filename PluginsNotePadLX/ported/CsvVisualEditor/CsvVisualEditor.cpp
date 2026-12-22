// CSV Visual Editor for NotePadLX
// Copyright (C) Zolnai Zsolt. GNU General Public License v3, see LICENSE.
// https://github.com/zzsolt/notepadplusplus-csv-visual-editor
//
// CSV Visual Editor 1.0.1 (C#, .NET WinForms) rewritten in C++ on the plugin kit and Qt, following upstream's
// sources: Main.cs (the 7 menu items, "Open Visual Table" Alt+F10 toggles the docking window, opened on the right),
// CsvGridForm*.cs, CsvCommandSurface.cs, CsvGridClipboardToolbar.cs, CsvGridContextMenu.cs, CsvSearchBar.cs (the
// window: menus Table / Edit / View / CSV / Search / About, the command and view tool bars, the search bar, the
// Table and Diagnostics tabs, the status line), CsvDataViewDialog.cs, CsvColumnSummaryDialog.cs,
// CsvTransformDialog.cs, CsvCellDetailsDialog.cs, CsvGridClipboardController.cs, CsvGridSourceNavigationController.cs
// and the Core library (CveCore.cpp): the same parser, delimiter detection (comma, semicolon, tab, with confidence),
// header and column names, limits (64 MiB snapshot; 10,000 rows, 512 columns, 250,000 cells), search, filter and
// sort rules, column summary, cell text notation, transforms, clipboard rectangles, and Apply (unchanged records
// keep their exact source text; one undo action).
// NPLX: reading and parsing happen on the GUI thread (upstream: a background task).
// NPLX: Apply writes UTF-8 documents only (upstream also Windows-1250, a Windows code page); another code page
//       reports that Apply is not enabled for it, as upstream does for the code pages it doesn't support.
// NPLX: copied cells use LF between rows (upstream: CRLF for the Windows clipboard); pasted text may use either.
// NPLX: the Edit tab of Cell details shows line breaks as LF, as Qt text boxes do; the cell keeps its own line
//       endings, and new line breaks use the cell's first convention, or CRLF (as upstream).
// NPLX: the grid shows a line break inside a cell as "↵" and cuts very long values for display (upstream wraps
//       them off); in-grid editing is one line, Cell details edits multi-line values (as upstream suggests).
// NPLX: the interface is English only (upstream: 7 languages from the Notepad++ language); it follows the Qt
//       palette instead of upstream's dark-mode colors; the tool bar buttons are text, without upstream's icons.
// NPLX: no Plugins Admin / GitHub links and no developer e-mail in the About box (NotePadLX's About box instead).

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>
#include <memory>
#include <set>

#include "CveCore.h"
#include "NplxPluginKit.h"
#include "NplxTheme.h"
#include "PluginDockingQt.h"
#include "nplx_port_info.h"

using nplx::host;
using namespace cve;

namespace
{
const QString kTitle = QStringLiteral("CSV Visual Editor");
constexpr int kMaxRows = 10000, kMaxColumns = 512, kMaxCells = 250000;
constexpr long long kMaxSnapshotBytes = 64LL * 1024 * 1024;

QWidget* mainWindow()
{
	return static_cast<QWidget*>(host().data()._nppHandle);
}

QString n0(long long n)
{
	return formatNumber(n);
}

// ---------------------------------------------------------------------------------------------------------------
// ActiveDocumentSnapshot (NotepadActiveDocumentReader)

struct Snapshot
{
	QString path;
	QString displayName;
	QString text;
	long long bytes = 0;
	int codePage = 0;
	Sci_Position caret = 0, anchor = 0;
	UINT_PTR buffer = 0;
	QByteArray sha;
};

QString decode(const std::string& bytes, int codePage)
{
	if (codePage == SC_CP_UTF8)
		return QString::fromUtf8(bytes.data(), static_cast<qsizetype>(bytes.size()));
	return QString::fromLatin1(bytes.data(), static_cast<qsizetype>(bytes.size()));
}

QByteArray encode(const QString& text, int codePage)
{
	return codePage == SC_CP_UTF8 ? text.toUtf8() : text.toLatin1();
}

Snapshot readSnapshot()
{
	Snapshot s;
	s.bytes = host().sci(SCI_GETLENGTH);
	if (s.bytes > kMaxSnapshotBytes)
		throw UserError(QStringLiteral("The active document is %1 bytes. The current safe snapshot limit is %2 bytes.").arg(n0(s.bytes), n0(kMaxSnapshotBytes)));
	s.codePage = static_cast<int>(host().sci(SCI_GETCODEPAGE));
	const std::string bytes = host().text();
	s.text = decode(bytes, s.codePage);
	s.sha = QCryptographicHash::hash(QByteArray::fromRawData(bytes.data(), static_cast<qsizetype>(bytes.size())), QCryptographicHash::Sha256);
	s.caret = host().sci(SCI_GETCURRENTPOS);
	s.anchor = host().sci(SCI_GETANCHOR);
	s.buffer = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
	s.path = QString::fromStdString(host().currentPath());
	s.displayName = QFileInfo(s.path).fileName();
	if (s.displayName.isEmpty())
		s.displayName = s.path;
	return s;
}

QString displayValue(const QString& v)
{
	QString s = v.left(1000);
	s.replace(QStringLiteral("\r\n"), QStringLiteral("\u21B5")).replace(QLatin1Char('\n'), QStringLiteral("\u21B5")).replace(QLatin1Char('\r'), QStringLiteral("\u21B5"));
	if (v.size() > 1000)
		s += QChar(0x2026);
	return s;
}

// ---------------------------------------------------------------------------------------------------------------
// the grid model: the metadata rows (Property / Value), the table rows (read-only view) or the edit rows

struct GridRow
{
	QStringList values;
	QString label;
	QString tip;
	long long tag = 0; // the source record (read-only) or the edit row id
};

class GridModel : public QAbstractTableModel
{
public:
	using QAbstractTableModel::QAbstractTableModel;

	void reset(const QStringList& headers, std::vector<GridRow> rows, bool rowLabels)
	{
		beginResetModel();
		_headers = headers;
		_rows = std::move(rows);
		_rowLabels = rowLabels;
		endResetModel();
	}
	void setEditable(bool on) { _editable = on; }
	void setHeaderTips(const QStringList& tips)
	{
		_headerTips = tips;
		if (!_headers.isEmpty())
			emit headerDataChanged(Qt::Horizontal, 0, static_cast<int>(_headers.size()) - 1);
	}
	void setRowLabel(int row, const QString& label, const QString& tip)
	{
		_rows[static_cast<size_t>(row)].label = label;
		_rows[static_cast<size_t>(row)].tip = tip;
		emit headerDataChanged(Qt::Vertical, row, row);
	}
	void setValue(int row, int column, const QString& value)
	{
		_rows[static_cast<size_t>(row)].values[column] = value;
		emit dataChanged(index(row, column), index(row, column));
	}
	const GridRow& gridRow(int row) const { return _rows[static_cast<size_t>(row)]; }
	int rows() const { return static_cast<int>(_rows.size()); }
	std::function<void(int, int, const QString&)> onEdited;
	std::set<std::pair<int, int>> hits;

	int rowCount(const QModelIndex& parent = QModelIndex()) const override { return parent.isValid() ? 0 : static_cast<int>(_rows.size()); }
	int columnCount(const QModelIndex& parent = QModelIndex()) const override { return parent.isValid() ? 0 : static_cast<int>(_headers.size()); }
	QVariant data(const QModelIndex& i, int role) const override
	{
		if (!i.isValid())
			return {};
		const QString& v = _rows[static_cast<size_t>(i.row())].values.at(i.column());
		if (role == Qt::DisplayRole)
			return displayValue(v);
		if (role == Qt::EditRole)
			return v;
		if (role == Qt::UserRole)
			return hits.count({i.row(), i.column()}) > 0;
		return {};
	}
	QVariant headerData(int section, Qt::Orientation o, int role) const override
	{
		if (o == Qt::Horizontal)
		{
			if (role == Qt::DisplayRole && section < _headers.size())
				return _headers.at(section);
			if (role == Qt::ToolTipRole && section < _headerTips.size() && !_headerTips.at(section).isEmpty())
				return _headerTips.at(section);
			return {};
		}
		if (section >= static_cast<int>(_rows.size()))
			return {};
		if (role == Qt::DisplayRole)
			return _rowLabels ? _rows[static_cast<size_t>(section)].label : QVariant();
		if (role == Qt::ToolTipRole)
			return _rows[static_cast<size_t>(section)].tip;
		return {};
	}
	Qt::ItemFlags flags(const QModelIndex& i) const override
	{
		Qt::ItemFlags f = QAbstractTableModel::flags(i);
		return _editable ? f | Qt::ItemIsEditable : f;
	}
	bool setData(const QModelIndex& i, const QVariant& value, int role) override
	{
		if (!_editable || role != Qt::EditRole || !i.isValid())
			return false;
		const QString v = value.toString();
		if (_rows[static_cast<size_t>(i.row())].values.at(i.column()) == v)
			return false;
		_rows[static_cast<size_t>(i.row())].values[i.column()] = v;
		emit dataChanged(i, i);
		if (onEdited)
			onEdited(i.row(), i.column(), v);
		return true;
	}

private:
	QStringList _headers;
	QStringList _headerTips;
	std::vector<GridRow> _rows;
	bool _rowLabels = false;
	bool _editable = false;
};

// CsvWhitespaceCellPainter: small solid orange dots for spaces (display only); search hits highlighted
class CellDelegate : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;
	bool showSpaces = true;

	void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		QStyleOptionViewItem opt(option);
		initStyleOption(&opt, index);
		if (index.data(Qt::UserRole).toBool() && !(opt.state & QStyle::State_Selected))
			opt.backgroundBrush = QColor(255, 236, 140);
		const QString text = opt.text;
		if (!showSpaces || !text.contains(QLatin1Char(' ')))
		{
			QStyledItemDelegate::paint(p, opt, index);
			return;
		}
		opt.text.clear();
		QStyle* style = opt.widget ? opt.widget->style() : QApplication::style();
		style->drawControl(QStyle::CE_ItemViewItem, &opt, p, opt.widget);
		const QRect r = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, opt.widget).adjusted(3, 0, -3, 0);
		p->save();
		p->setClipRect(r);
		p->setFont(opt.font);
		const QFontMetrics fm(opt.font);
		const QColor textColor = opt.palette.color(opt.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text);
		const int spaceWidth = std::max(fm.horizontalAdvance(QLatin1Char(' ')), fm.height() / 3); // expanded for readability
		int x = r.left();
		const int baseline = r.top() + (r.height() + fm.ascent() - fm.descent()) / 2;
		QString run;
		auto flush = [&] {
			if (run.isEmpty())
				return;
			p->setPen(textColor);
			p->drawText(x, baseline, run);
			x += fm.horizontalAdvance(run);
			run.clear();
		};
		for (const QChar c : text)
		{
			if (c != QLatin1Char(' '))
			{
				run += c;
				continue;
			}
			flush();
			const int d = std::max(3, fm.height() / 6);
			p->setPen(Qt::NoPen);
			p->setBrush(QColor(255, 140, 0));
			p->drawEllipse(QPoint(x + spaceWidth / 2, r.top() + r.height() / 2), d / 2, d / 2);
			x += spaceWidth;
			if (x > r.right())
				break;
		}
		flush();
		p->restore();
	}
};

class Grid : public QTableView
{
public:
	using QTableView::QTableView;
	std::function<bool(QKeyEvent*)> keyHandler;
	int columnHint(int column) const { return sizeHintForColumn(column); }

	// DataGridView.EndEdit
	bool commitPending()
	{
		if (state() != QAbstractItemView::EditingState)
			return true;
		QWidget* editor = QApplication::focusWidget();
		if (editor && isAncestorOf(editor))
		{
			commitData(editor);
			closeEditor(editor, QAbstractItemDelegate::NoHint);
		}
		return true;
	}

protected:
	void keyPressEvent(QKeyEvent* e) override
	{
		if (state() != QAbstractItemView::EditingState && keyHandler && keyHandler(e))
			return;
		QTableView::keyPressEvent(e);
	}
};

QLabel* wrapLabel(const QString& text, QWidget* parent, const QString& name = QString())
{
	auto* l = new QLabel(text, parent);
	l->setWordWrap(true);
	l->setTextFormat(Qt::PlainText);
	if (!name.isEmpty())
		l->setObjectName(name);
	return l;
}

QComboBox* combo(const QString& name, const QStringList& items, QWidget* parent)
{
	auto* c = new QComboBox(parent);
	c->setObjectName(name);
	c->addItems(items);
	c->setCurrentIndex(items.isEmpty() ? -1 : 0);
	return c;
}

QPushButton* button(const QString& text, const QString& name, QWidget* parent)
{
	auto* b = new QPushButton(text, parent);
	b->setObjectName(name);
	b->setAutoDefault(false);
	return b;
}

QStringList columnChoices(const Projection& p)
{
	QStringList items;
	for (const Column& c : p.columns)
		items << QStringLiteral("%1: %2").arg(c.index + 1).arg(c.displayName());
	return items;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvDataViewDialog ("Filter and sort")

class DataViewDialog : public QDialog
{
public:
	std::optional<DataView> result;

	DataViewDialog(const Projection& projection, const DataView& definition, const QString& searchText, std::optional<int> searchColumn, QWidget* parent)
		: QDialog(parent), _projection(projection), _searchText(searchText), _searchColumn(searchColumn)
	{
		setObjectName(QStringLiteral("CsvDataViewDialog"));
		setWindowTitle(QStringLiteral("Filter and sort"));
		resize(820, 530);
		auto* root = new QVBoxLayout(this);
		root->addWidget(wrapLabel(QStringLiteral("View only - CSV values and source order are unchanged. %1 displayed rows.\n").arg(n0(projection.displayedRows()))
				+ (projection.rowLimited ? QStringLiteral("The projection is limited; undisplayed rows are not included. ") : QString())
				+ QStringLiteral("Rules also respect the current search. Cancel keeps the active view."),
			this));
		_tabs = new QTabWidget(this);
		_tabs->setObjectName(QStringLiteral("CsvViewRuleTabs"));
		root->addWidget(_tabs, 1);

		auto* filterPage = new QWidget(_tabs);
		auto* fl = new QVBoxLayout(filterPage);
		auto* modeRow = new QHBoxLayout();
		_combination = combo(QStringLiteral("CsvFilterCombination"), {QStringLiteral("Match ALL conditions"), QStringLiteral("Match ANY condition")}, filterPage);
		_addFilter = button(QStringLiteral("Add condition"), QStringLiteral("CsvAddFilter"), filterPage);
		modeRow->addWidget(_combination);
		modeRow->addWidget(_addFilter);
		modeRow->addStretch(1);
		fl->addLayout(modeRow);
		auto* headings = new QHBoxLayout();
		for (const char* h : {"Column", "Condition", "Value (literal, including spaces)", "Case"})
			headings->addWidget(new QLabel(QString::fromUtf8(h), filterPage), QString::fromUtf8(h).startsWith(QLatin1String("Value")) ? 2 : 1);
		headings->addSpacing(40);
		fl->addLayout(headings);
		_filters = makeRows(QStringLiteral("CsvFilterRows"), filterPage, fl);
		fl->addWidget(wrapLabel(QStringLiteral("Empty = zero characters. Whitespace only = non-empty spaces/tabs/line breaks.\nNumbers use a decimal dot (-12.5), without grouping or exponents; precision must be exact."), filterPage));
		_tabs->addTab(filterPage, QStringLiteral("Filters"));

		auto* sortPage = new QWidget(_tabs);
		auto* sl = new QVBoxLayout(sortPage);
		auto* sortHeading = new QHBoxLayout();
		_addSort = button(QStringLiteral("Add sort level"), QStringLiteral("CsvAddSort"), sortPage);
		sortHeading->addWidget(_addSort);
		sortHeading->addWidget(new QLabel(QStringLiteral("Top level wins; later levels break ties. Maximum 3."), sortPage), 1);
		sl->addLayout(sortHeading);
		_sorts = makeRows(QStringLiteral("CsvSortRows"), sortPage, sl);
		sl->addWidget(wrapLabel(QStringLiteral("Text: case-insensitive ordinal order. Number: exact decimals; invalid/empty values last.\nEqual keys retain source order. Remove all levels to restore source order."), sortPage));
		_tabs->addTab(sortPage, QStringLiteral("Sorting"));

		_result = wrapLabel(QString(), this, QStringLiteral("CsvViewPreview"));
		root->addWidget(_result);
		auto* buttons = new QHBoxLayout();
		auto* reset = button(QStringLiteral("Reset rules"), QStringLiteral("CsvResetRules"), this);
		auto* preview = button(QStringLiteral("Preview"), QStringLiteral("CsvPreviewView"), this);
		auto* apply = button(QStringLiteral("Apply view"), QStringLiteral("CsvApplyView"), this);
		auto* cancel = button(QStringLiteral("Cancel"), QStringLiteral("CsvCancelView"), this);
		apply->setDefault(true);
		buttons->addStretch(1);
		for (QPushButton* b : {reset, preview, apply, cancel})
			buttons->addWidget(b);
		root->addLayout(buttons);

		_combination->setCurrentIndex(definition.any ? 1 : 0);
		for (const ColumnFilter& f : definition.filters)
			addFilter(&f);
		for (const SortKey& k : definition.sortKeys)
			addSort(&k);
		connect(_combination, &QComboBox::currentIndexChanged, this, [this] { draftChanged(); });
		connect(_addFilter, &QPushButton::clicked, this, [this] { addFilter(nullptr); });
		connect(_addSort, &QPushButton::clicked, this, [this] { addSort(nullptr); });
		connect(preview, &QPushButton::clicked, this, [this] { validate(false); });
		connect(apply, &QPushButton::clicked, this, [this] { validate(true); });
		connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
		connect(reset, &QPushButton::clicked, this, [this] {
			for (FilterRow& r : _filterRows)
				delete r.widget;
			for (SortRow& r : _sortRows)
				delete r.widget;
			_filterRows.clear();
			_sortRows.clear();
			_combination->setCurrentIndex(0);
			draftChanged();
		});
		draftChanged();
	}

private:
	static const std::vector<std::pair<FilterOp, QString>>& operators()
	{
		static const std::vector<std::pair<FilterOp, QString>> ops = {
			{FilterOp::Contains, QStringLiteral("Contains")}, {FilterOp::DoesNotContain, QStringLiteral("Does not contain")},
			{FilterOp::Equals, QStringLiteral("Equals")}, {FilterOp::DoesNotEqual, QStringLiteral("Does not equal")},
			{FilterOp::StartsWith, QStringLiteral("Starts with")}, {FilterOp::EndsWith, QStringLiteral("Ends with")},
			{FilterOp::IsEmpty, QStringLiteral("Is empty")}, {FilterOp::IsNotEmpty, QStringLiteral("Is not empty")},
			{FilterOp::IsWhitespace, QStringLiteral("Is whitespace only")}, {FilterOp::IsNotWhitespace, QStringLiteral("Is not whitespace only")},
			{FilterOp::NumberEquals, QStringLiteral("Number =")}, {FilterOp::GreaterThan, QStringLiteral("Number >")},
			{FilterOp::GreaterThanOrEqual, QStringLiteral("Number >=")}, {FilterOp::LessThan, QStringLiteral("Number <")},
			{FilterOp::LessThanOrEqual, QStringLiteral("Number <=")}};
		return ops;
	}
	struct FilterRow
	{
		QWidget* widget;
		QComboBox* column;
		QComboBox* op;
		QLineEdit* value;
		QCheckBox* matchCase;
	};
	struct SortRow
	{
		QWidget* widget;
		QComboBox* column;
		QComboBox* kind;
		QComboBox* direction;
	};

	QVBoxLayout* makeRows(const QString& name, QWidget* page, QVBoxLayout* into)
	{
		auto* scroll = new QScrollArea(page);
		scroll->setWidgetResizable(true);
		auto* holder = new QWidget(scroll);
		holder->setObjectName(name);
		auto* l = new QVBoxLayout(holder);
		l->setContentsMargins(0, 0, 0, 0);
		l->addStretch(1);
		scroll->setWidget(holder);
		into->addWidget(scroll, 1);
		return l;
	}

	void addFilter(const ColumnFilter* f)
	{
		if (_projection.columnCount() == 0 || _filterRows.size() >= static_cast<size_t>(DataView::MaximumFilters))
			return;
		auto* w = new QWidget();
		w->setObjectName(QStringLiteral("CsvFilterRow"));
		auto* l = new QHBoxLayout(w);
		l->setContentsMargins(0, 2, 0, 2);
		FilterRow r{w, combo(QStringLiteral("CsvFilterColumn"), columnChoices(_projection), w), nullptr, new QLineEdit(w), new QCheckBox(w)};
		QStringList ops;
		for (const auto& o : operators())
			ops << o.second;
		r.op = combo(QStringLiteral("CsvFilterOperator"), ops, w);
		r.value->setObjectName(QStringLiteral("CsvFilterValue"));
		r.value->setMaxLength(ColumnFilter::MaximumValueLength);
		r.value->setToolTip(QStringLiteral("Literal text, including spaces. Numeric rules require an exact decimal with a dot."));
		r.matchCase->setObjectName(QStringLiteral("CsvFilterMatchCase"));
		r.matchCase->setToolTip(QStringLiteral("Case-sensitive text comparison. Spaces in values are literal."));
		auto* remove = button(QStringLiteral("X"), QStringLiteral("CsvRemoveFilter"), w);
		remove->setToolTip(QStringLiteral("Remove condition"));
		l->addWidget(r.column, 1);
		l->addWidget(r.op, 1);
		l->addWidget(r.value, 2);
		l->addWidget(r.matchCase);
		l->addWidget(remove);
		if (f)
		{
			r.column->setCurrentIndex(f->column);
			for (size_t i = 0; i < operators().size(); i++)
				if (operators()[i].first == f->op)
					r.op->setCurrentIndex(static_cast<int>(i));
			r.value->setText(f->value);
			r.matchCase->setChecked(f->matchCase);
		}
		auto sync = [r] {
			const FilterOp op = operators()[static_cast<size_t>(r.op->currentIndex())].first;
			r.value->setEnabled(ColumnFilter::requiresValue(op));
			r.matchCase->setEnabled(r.value->isEnabled() && !ColumnFilter::isNumeric(op));
		};
		connect(r.op, &QComboBox::currentIndexChanged, this, [this, sync] {
			sync();
			draftChanged();
		});
		connect(r.column, &QComboBox::currentIndexChanged, this, [this] { draftChanged(); });
		connect(r.value, &QLineEdit::textChanged, this, [this] { draftChanged(); });
		connect(r.matchCase, &QCheckBox::toggled, this, [this] { draftChanged(); });
		connect(remove, &QPushButton::clicked, this, [this, w] {
			for (size_t i = 0; i < _filterRows.size(); i++)
				if (_filterRows[i].widget == w)
					_filterRows.erase(_filterRows.begin() + static_cast<std::ptrdiff_t>(i));
			w->deleteLater();
			draftChanged();
		});
		sync();
		_filters->insertWidget(_filters->count() - 1, w);
		_filterRows.push_back(r);
		draftChanged();
	}

	void addSort(const SortKey* k)
	{
		if (_projection.columnCount() == 0 || _sortRows.size() >= static_cast<size_t>(DataView::MaximumSortKeys))
			return;
		auto* w = new QWidget();
		w->setObjectName(QStringLiteral("CsvSortRow"));
		auto* l = new QHBoxLayout(w);
		l->setContentsMargins(0, 2, 0, 2);
		SortRow r{w, combo(QStringLiteral("CsvSortColumn"), columnChoices(_projection), w),
			combo(QStringLiteral("CsvSortKind"), {QStringLiteral("Text"), QStringLiteral("Number (decimal)")}, w),
			combo(QStringLiteral("CsvSortDirection"), {QStringLiteral("Ascending"), QStringLiteral("Descending")}, w)};
		auto* remove = button(QStringLiteral("X"), QStringLiteral("CsvRemoveSort"), w);
		remove->setToolTip(QStringLiteral("Remove sort level"));
		l->addWidget(r.column, 3);
		l->addWidget(r.kind, 2);
		l->addWidget(r.direction, 2);
		l->addWidget(remove);
		if (k)
		{
			r.column->setCurrentIndex(k->column);
			r.kind->setCurrentIndex(k->kind == SortKind::Text ? 0 : 1);
			r.direction->setCurrentIndex(k->direction == SortDirection::Ascending ? 0 : 1);
		}
		for (QComboBox* c : {r.column, r.kind, r.direction})
			connect(c, &QComboBox::currentIndexChanged, this, [this] { draftChanged(); });
		connect(remove, &QPushButton::clicked, this, [this, w] {
			for (size_t i = 0; i < _sortRows.size(); i++)
				if (_sortRows[i].widget == w)
					_sortRows.erase(_sortRows.begin() + static_cast<std::ptrdiff_t>(i));
			w->deleteLater();
			draftChanged();
		});
		_sorts->insertWidget(_sorts->count() - 1, w);
		_sortRows.push_back(r);
		draftChanged();
	}

	void draftChanged()
	{
		result.reset();
		_result->setStyleSheet(QString());
		_result->setText(QStringLiteral("%1 / 8 conditions; %2 / 3 sort levels. Preview to check matching rows.").arg(_filterRows.size()).arg(_sortRows.size()));
		_addFilter->setEnabled(_projection.columnCount() > 0 && _filterRows.size() < static_cast<size_t>(DataView::MaximumFilters));
		_addSort->setEnabled(_projection.columnCount() > 0 && _sortRows.size() < static_cast<size_t>(DataView::MaximumSortKeys));
	}

	void validate(bool close)
	{
		try
		{
			std::vector<ColumnFilter> filters;
			for (const FilterRow& r : _filterRows)
				filters.emplace_back(r.column->currentIndex(), operators()[static_cast<size_t>(r.op->currentIndex())].first, r.value->text(), r.matchCase->isChecked());
			std::vector<SortKey> keys;
			for (const SortRow& r : _sortRows)
				keys.push_back({r.column->currentIndex(), r.direction->currentIndex() == 0 ? SortDirection::Ascending : SortDirection::Descending,
					r.kind->currentIndex() == 0 ? SortKind::Text : SortKind::Number});
			DataView definition(filters, _combination->currentIndex() == 1, keys);
			ViewOptions o;
			o.searchText = _searchText;
			o.searchColumn = _searchColumn;
			o.dataView = definition;
			const ViewResult view = buildView(_projection, o);
			_result->setStyleSheet(QString());
			_result->setText(QStringLiteral("Preview: %1 of %2 displayed rows. CSV unchanged.").arg(n0(static_cast<long long>(view.rows.size())), n0(view.totalRows)));
			if (!close)
				return;
			result = definition;
			accept();
		}
		catch (const UserError& e)
		{
			result.reset();
			_result->setStyleSheet(nplx::textColorSheet(nplx::errorColor()));
			_result->setText(QStringLiteral("Check the rules: %1").arg(e.text));
		}
	}

	const Projection& _projection;
	QString _searchText;
	std::optional<int> _searchColumn;
	QTabWidget* _tabs;
	QComboBox* _combination;
	QPushButton* _addFilter;
	QPushButton* _addSort;
	QVBoxLayout* _filters;
	QVBoxLayout* _sorts;
	QLabel* _result;
	std::vector<FilterRow> _filterRows;
	std::vector<SortRow> _sortRows;
};

// ---------------------------------------------------------------------------------------------------------------
// CsvColumnSummaryDialog

QString describeSpaces(const QString& value)
{
	int count = 0, leading = 0, trailing = 0;
	for (const QChar c : value)
		if (c == QLatin1Char(' '))
			count++;
	while (leading < value.size() && value.at(leading) == QLatin1Char(' '))
		leading++;
	while (trailing < value.size() && value.at(value.size() - trailing - 1) == QLatin1Char(' '))
		trailing++;
	return QStringLiteral("Spaces: %1; leading: %2; trailing: %3. Length: %4 UTF-16 units.\nOrange dots mark real spaces. Their display spacing is expanded for readability; CSV characters are unchanged. Leading/trailing counts overlap for an all-space cell.")
		.arg(count)
		.arg(leading)
		.arg(trailing)
		.arg(value.size());
}

class SummaryDialog : public QDialog
{
public:
	SummaryDialog(const Projection& projection, const ViewResult& view, int column, QWidget* parent) : QDialog(parent), _view(view)
	{
		setObjectName(QStringLiteral("CsvColumnSummaryDialog"));
		setWindowTitle(QStringLiteral("Column summary"));
		resize(680, 520);
		auto* root = new QVBoxLayout(this);
		_column = combo(QStringLiteral("CsvProfileColumn"), columnChoices(projection), this);
		root->addWidget(_column);
		root->addWidget(wrapLabel(QStringLiteral("Current view: %1 of %2 displayed rows.").arg(n0(static_cast<long long>(view.rows.size())), n0(projection.displayedRows()))
				+ (projection.rowLimited ? QStringLiteral(" Projection limited; this is NOT the whole file.") : QString()),
			this, QStringLiteral("CsvProfileScope")));
		_counts = wrapLabel(QString(), this, QStringLiteral("CsvColumnCounts"));
		_range = wrapLabel(QString(), this, QStringLiteral("CsvColumnRange"));
		root->addWidget(_counts);
		root->addWidget(_range);
		_frequent = new QTableWidget(0, 3, this);
		_frequent->setObjectName(QStringLiteral("CsvFrequentValues"));
		_frequent->setHorizontalHeaderLabels({QStringLiteral("Most frequent values (up to 20)"), QStringLiteral("Rows"), QStringLiteral("Kind")});
		_frequent->verticalHeader()->setVisible(false);
		_frequent->setEditTriggers(QAbstractItemView::NoEditTriggers);
		_frequent->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
		_frequent->setItemDelegateForColumn(0, new CellDelegate(_frequent));
		root->addWidget(_frequent, 1);
		root->addWidget(wrapLabel(QStringLiteral("Distinct values use exact, case-sensitive text, including empty values.\nRepeated rows = rows minus distinct values. Numeric range uses exact dot-decimal values."), this));
		auto* close = button(QStringLiteral("Close"), QStringLiteral("CsvCloseSummary"), this);
		close->setDefault(true);
		auto* buttons = new QHBoxLayout();
		buttons->addStretch(1);
		buttons->addWidget(close);
		root->addLayout(buttons);
		connect(close, &QPushButton::clicked, this, &QDialog::accept);
		connect(_column, &QComboBox::currentIndexChanged, this, [this] { refresh(); });
		if (projection.columnCount() > 0)
			_column->setCurrentIndex(std::clamp(column, 0, projection.columnCount() - 1));
		refresh();
	}

private:
	void refresh()
	{
		if (_column->currentIndex() < 0)
			return;
		const ColumnProfile p = buildProfile(_view.rows, _column->currentIndex());
		_counts->setText(QStringLiteral("Rows: %1     Empty: %2     Whitespace only: %3\nDistinct: %4     Repeated rows: %5     Numeric: %6")
				.arg(n0(p.rows), n0(p.empty), n0(p.whitespace), n0(p.distinct), n0(p.rows - p.distinct), n0(p.numeric)));
		auto fmt = [](const std::optional<Decimal>& d) { return d ? d->toString() : QStringLiteral("Not available"); };
		_range->setText(QStringLiteral("Numeric minimum: %1     Maximum: %2\nLongest value: %3 UTF-16 units. %4 values appear more than once.")
				.arg(fmt(p.minimum), fmt(p.maximum), n0(p.maximumLength), n0(p.repeatedValues)));
		_frequent->setRowCount(0);
		for (const auto& [value, count] : p.mostFrequent)
		{
			const int r = _frequent->rowCount();
			_frequent->insertRow(r);
			auto* item = new QTableWidgetItem(displayValue(value));
			item->setToolTip(describeSpaces(value));
			_frequent->setItem(r, 0, item);
			_frequent->setItem(r, 1, new QTableWidgetItem(n0(count)));
			_frequent->setItem(r, 2, new QTableWidgetItem(value.isEmpty() ? QStringLiteral("Empty") : isWhitespaceOnly(value) ? QStringLiteral("Whitespace") : QStringLiteral("Value")));
		}
	}

	const ViewResult& _view;
	QComboBox* _column;
	QLabel* _counts;
	QLabel* _range;
	QTableWidget* _frequent;
};

// ---------------------------------------------------------------------------------------------------------------
// CsvTransformDialog

enum class TransformScope { SelectedCells, CurrentColumn, AllDataCells };

class TransformDialog : public QDialog
{
public:
	TransformDialog(std::function<TransformPlan(TransformScope, const Transform&)> create, std::function<void(const TransformPlan&)> apply, bool showSpaces, QWidget* parent)
		: QDialog(parent), _create(std::move(create)), _apply(std::move(apply)), _showSpaces(showSpaces)
	{
		setObjectName(QStringLiteral("CsvTransformDialog"));
		setWindowTitle(QStringLiteral("Transform CSV cells"));
		resize(860, 600);
		auto* root = new QVBoxLayout(this);
		root->addWidget(wrapLabel(QStringLiteral("Preview first. Accept changes updates pending edits; the toolbar Apply writes to NotePadLX.\nHeaders are excluded when Header = First record. Casing is culture independent."), this));
		auto* options = new QHBoxLayout();
		_operation = combo(QStringLiteral("CsvTransformOperation"),
			{QStringLiteral("Replace text (literal)"), QStringLiteral("Trim outer whitespace"), QStringLiteral("UPPERCASE"), QStringLiteral("lowercase")}, this);
		_scope = combo(QStringLiteral("CsvTransformScope"), {QStringLiteral("Selected cells / rows"), QStringLiteral("Current column"), QStringLiteral("All data cells")}, this);
		options->addWidget(new QLabel(QStringLiteral("Operation:"), this));
		options->addWidget(_operation);
		options->addWidget(new QLabel(QStringLiteral("Scope:"), this));
		options->addWidget(_scope);
		options->addStretch(1);
		root->addLayout(options);
		auto* text = new QHBoxLayout();
		_find = new QLineEdit(this);
		_find->setObjectName(QStringLiteral("CsvTransformFind"));
		_replacement = new QLineEdit(this);
		_replacement->setObjectName(QStringLiteral("CsvTransformReplace"));
		_matchCase = new QCheckBox(QStringLiteral("Match case"), this);
		_matchCase->setObjectName(QStringLiteral("CsvTransformMatchCase"));
		_matchCase->setChecked(true);
		text->addWidget(new QLabel(QStringLiteral("Find:"), this));
		text->addWidget(_find);
		text->addWidget(new QLabel(QStringLiteral("Replace with:"), this));
		text->addWidget(_replacement);
		text->addWidget(_matchCase);
		root->addLayout(text);
		_summary = wrapLabel(QString(), this, QStringLiteral("CsvTransformSummary"));
		root->addWidget(_summary);
		_samples = new QTableWidget(0, 4, this);
		_samples->setObjectName(QStringLiteral("CsvTransformSamples"));
		_samples->setHorizontalHeaderLabels({QStringLiteral("Record ID"), QStringLiteral("CSV column"), QStringLiteral("Before"), QStringLiteral("After")});
		_samples->verticalHeader()->setVisible(false);
		_samples->setEditTriggers(QAbstractItemView::NoEditTriggers);
		_samples->setSelectionBehavior(QAbstractItemView::SelectRows);
		_samples->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
		_samples->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
		root->addWidget(_samples, 1);
		auto* buttons = new QHBoxLayout();
		_preview = button(QStringLiteral("Preview"), QStringLiteral("CsvTransformPreview"), this);
		_preview->setDefault(true);
		_accept = button(QStringLiteral("Accept changes"), QStringLiteral("CsvTransformAccept"), this);
		auto* cancel = button(QStringLiteral("Cancel"), QStringLiteral("CsvTransformCancel"), this);
		buttons->addStretch(1);
		buttons->addWidget(_preview);
		buttons->addWidget(_accept);
		buttons->addWidget(cancel);
		root->addLayout(buttons);
		connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
		connect(_operation, &QComboBox::currentIndexChanged, this, [this] { invalidate(); });
		connect(_scope, &QComboBox::currentIndexChanged, this, [this] { invalidate(); });
		connect(_find, &QLineEdit::textChanged, this, [this] { invalidate(); });
		connect(_replacement, &QLineEdit::textChanged, this, [this] { invalidate(); });
		connect(_matchCase, &QCheckBox::toggled, this, [this] { invalidate(); });
		connect(_preview, &QPushButton::clicked, this, [this] { buildPreview(); });
		connect(_accept, &QPushButton::clicked, this, [this] { acceptChanges(); });
		invalidate();
	}

private:
	void invalidate()
	{
		_plan.reset();
		_accept->setEnabled(false);
		_samples->setRowCount(0);
		_summary->setText(QStringLiteral("Choose an operation and scope, then click Preview."));
		const bool replace = _operation->currentIndex() == 0;
		_find->setEnabled(replace);
		_replacement->setEnabled(replace);
		_matchCase->setEnabled(replace);
	}

	void buildPreview()
	{
		invalidate();
		try
		{
			Transform t{static_cast<TransformKind>(_operation->currentIndex()), _find->text(), _replacement->text(), _matchCase->isChecked()};
			_plan = _create(static_cast<TransformScope>(_scope->currentIndex()), t);
			int shown = 0;
			for (const TransformChange& c : _plan->changes)
			{
				if (shown++ == 50)
					break;
				const int r = _samples->rowCount();
				_samples->insertRow(r);
				const RowId id = c.address.row;
				_samples->setItem(r, 0, new QTableWidgetItem(id < 0 ? QStringLiteral("new:%1").arg(-id) : QString::number(id + 1)));
				_samples->setItem(r, 1, new QTableWidgetItem(QString::number(c.address.column + 1)));
				_samples->setItem(r, 2, new QTableWidgetItem(transformSample(c.before)));
				_samples->setItem(r, 3, new QTableWidgetItem(transformSample(c.after)));
			}
			_summary->setText(QStringLiteral("%1 target cells; %2 changes in %3 rows. Showing the first 50 changes; ")
					.arg(n0(_plan->targetCells), n0(static_cast<long long>(_plan->changes.size())), n0(_plan->changedRows))
				+ (_showSpaces ? QStringLiteral("solid orange dots mark empty spaces. ") : QStringLiteral("space indicators are hidden. "))
				+ QStringLiteral("Other whitespace is escaped; lengths count UTF-16 units. Long values are shortened."));
			_accept->setEnabled(!_plan->changes.empty());
		}
		catch (const std::exception&)
		{
			_plan.reset();
			_summary->setText(QStringLiteral("Preview could not be created. Check the scope and find text, or select a smaller scope (250,000 cells / 16 Mi characters maximum)."));
		}
	}

	void acceptChanges()
	{
		if (!_plan)
			return;
		try
		{
			_apply(*_plan);
			accept();
		}
		catch (const std::exception&)
		{
			invalidate();
			_summary->setText(QStringLiteral("The preview is no longer valid. Check the Edit session and create a new preview."));
		}
	}

	std::function<TransformPlan(TransformScope, const Transform&)> _create;
	std::function<void(const TransformPlan&)> _apply;
	bool _showSpaces;
	std::optional<TransformPlan> _plan;
	QComboBox* _operation;
	QComboBox* _scope;
	QLineEdit* _find;
	QLineEdit* _replacement;
	QCheckBox* _matchCase;
	QLabel* _summary;
	QTableWidget* _samples;
	QPushButton* _preview;
	QPushButton* _accept;
};

// ---------------------------------------------------------------------------------------------------------------
// CsvCellDetailsDialog

class CellDetailsDialog : public QDialog
{
public:
	std::optional<QString> result;

	CellDetailsDialog(const QString& value, const QString& location, bool editable, QWidget* parent)
		: QDialog(parent), _raw(value), _preferredLineEnding(preferredLineEnding(value)), _editable(editable)
	{
		setObjectName(QStringLiteral("CsvCellDetailsDialog"));
		setWindowTitle(QStringLiteral("Cell details"));
		resize(800, 600);
		auto* root = new QVBoxLayout(this);
		root->addWidget(wrapLabel(location, this, QStringLiteral("CsvCellLocation")));
		root->addWidget(wrapLabel(editable ? QStringLiteral("Changes stay pending until Apply in the table. Ctrl+Enter accepts this cell; Esc discards this window's changes.")
										   : QStringLiteral("Read-only inspection. To change a value, close this window and enter Edit mode in the table."),
			this));
		auto* notation = wrapLabel(QStringLiteral("\u00b7 = space; \\t = tab; \\r = CR; \\n = LF; \\\\ = backslash; \\uXXXX = UTF-16 unit. A literal middle dot is \\u00B7. Preview is display-only."), this);
		root->addWidget(notation);
		_tabs = new QTabWidget(this);
		_tabs->setObjectName(QStringLiteral("CsvCellTabs"));
		_exact = new QPlainTextEdit(_tabs);
		_exact->setObjectName(QStringLiteral("CsvCellValueEditor"));
		_natural = new QPlainTextEdit(_tabs);
		_natural->setObjectName(QStringLiteral("CsvCellValuePreview"));
		for (QPlainTextEdit* e : {_exact, _natural})
		{
			e->setReadOnly(!editable);
			e->setTabChangesFocus(true);
		}
		_tabs->addTab(_exact, QStringLiteral("Exact text"));
		_tabs->addTab(_natural, editable ? QStringLiteral("Edit") : QStringLiteral("Preview"));
		root->addWidget(_tabs, 1);
		_metrics = wrapLabel(QString(), this, QStringLiteral("CsvCellMetrics"));
		_validation = wrapLabel(QString(), this, QStringLiteral("CsvCellValidation"));
		root->addWidget(_metrics);
		root->addWidget(_validation);
		auto* buttons = new QHBoxLayout();
		auto* wrap = new QCheckBox(QStringLiteral("Wrap text"), this);
		wrap->setObjectName(QStringLiteral("CsvCellWrap"));
		wrap->setChecked(true);
		_accept = button(QStringLiteral("Accept changes"), QStringLiteral("CsvCellAccept"), this);
		_accept->setVisible(editable);
		auto* close = button(editable ? QStringLiteral("Cancel") : QStringLiteral("Close"), QStringLiteral("CsvCellCancel"), this);
		buttons->addWidget(wrap);
		buttons->addStretch(1);
		buttons->addWidget(_accept);
		buttons->addWidget(close);
		root->addLayout(buttons);
		connect(wrap, &QCheckBox::toggled, this, [this](bool on) {
			for (QPlainTextEdit* e : {_exact, _natural})
				e->setLineWrapMode(on ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
		});
		connect(close, &QPushButton::clicked, this, &QDialog::reject);
		connect(_accept, &QPushButton::clicked, this, [this] { acceptValue(); });
		auto* ctrlEnter = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
		connect(ctrlEnter, &QShortcut::activated, this, [this] {
			if (_editable)
				acceptValue();
		});
		auto* ctrlEnter2 = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Enter), this);
		connect(ctrlEnter2, &QShortcut::activated, this, [this] {
			if (_editable)
				acceptValue();
		});
		_exact->setPlainText(encodeExact(value));
		_natural->setPlainText(naturalDisplay(value));
		connect(_exact, &QPlainTextEdit::textChanged, this, [this] { exactChanged(); });
		connect(_natural, &QPlainTextEdit::textChanged, this, [this] { naturalChanged(); });
		connect(_tabs, &QTabWidget::currentChanged, this, [this, notation](int i) {
			notation->setVisible(i == 0);
			validate();
		});
		_tabs->setCurrentIndex(editable ? 1 : 0);
		notation->setVisible(!editable);
		validate();
	}

	bool validate()
	{
		if (_naturalTooLarge)
		{
			_accept->setEnabled(false);
			_metrics->clear();
			_validation->setText(QStringLiteral("Cell details is limited to %1 UTF-16 units. No data was truncated or changed.").arg(n0(MaximumCellLength)));
			return false;
		}
		QString value;
		int offset = -1;
		if (!decodeExact(_exact->toPlainText(), value, offset))
		{
			_accept->setEnabled(false);
			_metrics->clear();
			_validation->setText(offset < 0 ? QStringLiteral("Cell details is limited to %1 UTF-16 units. No data was truncated or changed.").arg(n0(MaximumCellLength))
											: QStringLiteral("Invalid escape at character %1. Use \\\\, \\t, \\r, \\n or \\uXXXX. No change has been accepted.").arg(n0(offset + 1)));
			return false;
		}
		const TextMetrics m = measure(value);
		_metrics->setText(QStringLiteral("Length: %1 UTF-16 units | Spaces: %2 | Tabs: %3\nLine endings: CRLF %4 | LF %5 | CR %6")
				.arg(n0(m.length), n0(m.spaces), n0(m.tabs), n0(m.crlf), n0(m.lf), n0(m.cr)));
		_validation->setText(value.isEmpty() ? QStringLiteral("Empty value (zero characters).")
				: isWhitespaceOnly(value)    ? QStringLiteral("This value contains only whitespace; it is not empty.")
											 : QString());
		_raw = value;
		setNatural(naturalDisplay(value));
		_accept->setEnabled(_editable);
		return true;
	}

private:
	void exactChanged()
	{
		if (_syncing)
			return;
		_naturalTooLarge = false;
		QString value;
		int offset = -1;
		if (decodeExact(_exact->toPlainText(), value, offset))
		{
			_raw = value;
			setNatural(naturalDisplay(value));
		}
		validate();
	}

	void naturalChanged()
	{
		if (_syncing)
			return;
		QString value;
		// the box holds LF line breaks; upstream's Windows text box held CRLF
		if (!naturalApply(_raw, _natural->toPlainText().replace(QLatin1Char('\n'), QStringLiteral("\r\n")), _preferredLineEnding, value))
		{
			_naturalTooLarge = true;
			validate();
			return;
		}
		_naturalTooLarge = false;
		_raw = value;
		_syncing = true;
		_exact->setPlainText(encodeExact(value));
		_syncing = false;
		validate();
	}

	void setNatural(const QString& text)
	{
		if (_natural->toPlainText() == text)
			return;
		_syncing = true;
		_natural->setPlainText(text);
		_syncing = false;
	}

	void acceptValue()
	{
		if (!validate())
			return;
		result = _raw;
		accept();
	}

	QString _raw;
	QString _preferredLineEnding;
	bool _editable;
	bool _syncing = false;
	bool _naturalTooLarge = false;
	QTabWidget* _tabs;
	QPlainTextEdit* _exact;
	QPlainTextEdit* _natural;
	QLabel* _metrics;
	QLabel* _validation;
	QPushButton* _accept;
};

// ---------------------------------------------------------------------------------------------------------------
// CsvGridForm: the docking window

class GridForm : public QWidget
{
public:
	GridForm()
	{
		setObjectName(QStringLiteral("CsvGridForm"));
		setWindowTitle(kTitle);
		auto* root = new QVBoxLayout(this);
		root->setContentsMargins(0, 0, 0, 0);
		root->setSpacing(0);

		auto action = [this](const QString& text, const QString& name, const QString& tip, std::function<void()> fn) {
			auto* a = new QAction(text, this);
			a->setObjectName(name);
			a->setToolTip(tip.isEmpty() ? text : text + QStringLiteral(": ") + tip);
			connect(a, &QAction::triggered, this, [fn] { fn(); });
			return a;
		};
		aRefresh = action(QStringLiteral("Refresh"), QStringLiteral("CsvRefreshButton"), QStringLiteral("Read and render the current active NotePadLX editor buffer"), [this] {
			if (!_editMode)
				load();
		});
		aEdit = action(QStringLiteral("Edit"), QStringLiteral("CsvEditButton"), QStringLiteral("Enter explicit cell and row editing mode"), [this] { toggleEditMode(); });
		aEdit->setCheckable(true);
		aAddRow = action(QStringLiteral("Add Row"), QStringLiteral("CsvAddRowButton"), QStringLiteral("Insert a new row after the selected row, or append when no row is selected"), [this] { addRow(); });
		aDeleteRow = action(QStringLiteral("Delete Row"), QStringLiteral("CsvDeleteRowButton"), QStringLiteral("Delete the selected stable data row or rows from the pending edit session"), [this] { deleteRows(); });
		aApply = action(QStringLiteral("Apply"), QStringLiteral("CsvApplyButton"), QStringLiteral("Apply all cell and row edits to the active editor as one undoable action"), [this] { requestApply(); });
		aRevert = action(QStringLiteral("Revert All"), QStringLiteral("CsvRevertAllButton"), QStringLiteral("Discard every pending cell insertion and deletion change"), [this] { revertAll(); });
		aCopy = action(QStringLiteral("Copy"), QStringLiteral("CsvClipboardCopyButton"), QStringLiteral("Copy the selected CSV-cell rectangle to the clipboard (Ctrl+C)"), [this] { copySelection(); });
		aCut = action(QStringLiteral("Cut"), QStringLiteral("CsvClipboardCutButton"), QStringLiteral("Copy the selected CSV cells and clear them in the pending Edit session (Ctrl+X)"), [this] { cutSelection(); });
		aPaste = action(QStringLiteral("Paste"), QStringLiteral("CsvClipboardPasteButton"), QStringLiteral("Paste spreadsheet cells into the selected CSV cell or rectangle (Ctrl+V)"), [this] { pasteClipboard(); });
		aSource = action(QStringLiteral("Source"), QStringLiteral("CsvGoToSourceButton"), QStringLiteral("Select the current CSV cell or row in the NotePadLX source buffer"), [this] { goToSource(); });
		aTransform = action(QStringLiteral("Transform"), QStringLiteral("CsvTransformButton"), QStringLiteral("Preview text replacement, trimming or casing in pending CSV edits"), [this] { showTransform(); });
		aCellDetails = action(QStringLiteral("Cell details"), QStringLiteral("CsvCellDetailsButton"), QStringLiteral("Inspect or edit the complete selected cell (Alt+Enter). Changes stay pending until Apply."), [this] { showCellDetails(); });
		aSpaces = action(QStringLiteral("Show spaces"), QStringLiteral("CsvShowSpacesButton"), QStringLiteral("Show spaces: small solid orange dots. Display only; CSV values do not change."), [this] {
			_delegate->showSpaces = aSpaces->isChecked();
			_grid->viewport()->update();
		});
		aSpaces->setCheckable(true);
		aSpaces->setChecked(true);
		aReset = action(QStringLiteral("Reset view"), QStringLiteral("CsvResetViewButton"), QStringLiteral("Reset view: clear search, column conditions and all sorting."), [this] {
			if (_editMode)
				return;
			clearViewState();
			applyView();
		});
		aDiagnostics = action(QStringLiteral("Diagnostics (0)"), QStringLiteral("CsvDiagnosticsButton"), QStringLiteral("Show detailed parser and delimiter diagnostics"), [this] { _tabs->setCurrentIndex(1); });
		aFilter = action(QStringLiteral("Filter and sort"), QStringLiteral("CsvDataViewButton"), QStringLiteral("Filter and sort: combine column rules and up to three text/numeric sort levels. View only."), [this] { showDataViewDialog(); });
		aFilter->setCheckable(true);
		connect(aFilter, &QAction::triggered, this, [this] { aFilter->setChecked(_dataView.isActive()); });
		aSummary = action(QStringLiteral("Column summary"), QStringLiteral("CsvColumnSummaryButton"), QStringLiteral("Column summary: counts, distinct values, numeric range and frequent values in the current view."), [this] { showColumnSummary(); });

		_delimiter = combo(QStringLiteral("CsvDelimiterCombo"), {QStringLiteral("Auto detect"), QStringLiteral("Comma (,)"), QStringLiteral("Semicolon (;)"), QStringLiteral("Tab")}, this);
		_delimiter->setToolTip(QStringLiteral("Use reliable automatic detection or choose a delimiter explicitly"));
		_header = combo(QStringLiteral("CsvHeaderCombo"), {QStringLiteral("First row is header"), QStringLiteral("No header row")}, this);
		_header->setToolTip(QStringLiteral("Choose explicitly whether the first logical record is a header"));
		connect(_delimiter, &QComboBox::currentIndexChanged, this, [this] { displayOptionChanged(); });
		connect(_header, &QComboBox::currentIndexChanged, this, [this] { displayOptionChanged(); });
		_dirty = new QLabel(QStringLiteral("0 changes"), this);
		_dirty->setObjectName(QStringLiteral("CsvDirtyLabel"));
		_dirty->setToolTip(QStringLiteral("Pending cell and structural row changes"));

		// the menus (CsvCommandSurface)
		_menu = new QMenuBar(this);
		_menu->setObjectName(QStringLiteral("CsvMenu"));
		_menu->setNativeMenuBar(false);
		QMenu* table = _menu->addMenu(QStringLiteral("&Table"));
		QMenu* edit = _menu->addMenu(QStringLiteral("&Edit"));
		QMenu* view = _menu->addMenu(QStringLiteral("&View"));
		QMenu* csv = _menu->addMenu(QStringLiteral("&CSV"));
		QMenu* search = _menu->addMenu(QStringLiteral("&Search"));
		QAction* about = _menu->addAction(QStringLiteral("&About"));
		about->setObjectName(QStringLiteral("CsvAboutMenu"));
		connect(about, &QAction::triggered, this, [this] { showAboutBox(this); });
		table->addAction(aRefresh);
		table->addAction(aSource);
		table->addAction(aCellDetails);
		QAction* showTable = table->addAction(QStringLiteral("Show &table"));
		connect(showTable, &QAction::triggered, this, [this] { _tabs->setCurrentIndex(0); });
		for (QAction* a : {aPaste, aCut, aCopy, aEdit, aAddRow, aDeleteRow, aTransform, aApply, aRevert})
			edit->addAction(a);
		for (QAction* a : {aDiagnostics, aReset, aFilter, aSummary, aSpaces})
			view->addAction(a);
		QMenu* sortBy = view->addMenu(QStringLiteral("&Sort by"));
		connect(view, &QMenu::aboutToShow, this, [this, sortBy] { sortBy->setEnabled(!_editMode && _projection); });
		connect(sortBy, &QMenu::aboutToShow, this, [this, sortBy] { fillSortMenu(sortBy); });
		addComboMenu(csv, QStringLiteral("&Delimiter"), _delimiter);
		addComboMenu(csv, QStringLiteral("&Header"), _header);

		// the tool bars
		_commands = new QToolBar(this);
		_commands->setObjectName(QStringLiteral("CsvCommandStrip"));
		for (QAction* a : {aPaste, aCut, aCopy, aSource})
			_commands->addAction(a);
		_commands->addSeparator();
		for (QAction* a : {aEdit, aAddRow, aDeleteRow, aTransform})
			_commands->addAction(a);
		_commands->addSeparator();
		_commands->addAction(aApply);
		_commands->addAction(aRevert);
		_commands->addWidget(_dirty);
		_commands->addAction(aCellDetails);
		_commands->addAction(aSpaces);
		_viewBar = new QToolBar(this);
		_viewBar->setObjectName(QStringLiteral("CsvInterpretationStrip"));
		_viewBar->addAction(aRefresh);
		_viewBar->addSeparator();
		_viewBar->addWidget(new QLabel(QStringLiteral("Delimiter:"), this));
		_viewBar->addWidget(_delimiter);
		_viewBar->addSeparator();
		_viewBar->addWidget(new QLabel(QStringLiteral("Header:"), this));
		_viewBar->addWidget(_header);
		_viewBar->addSeparator();
		_viewBar->addAction(aReset);
		_viewBar->addSeparator();
		_viewBar->addAction(aDiagnostics);
		_viewBar->addSeparator();
		_viewBar->addAction(aFilter);
		_viewBar->addAction(aSummary);

		// the search bar (CsvSearchBar)
		auto* searchBar = new QWidget(this);
		searchBar->setObjectName(QStringLiteral("CsvSearchBar"));
		auto* sb = new QHBoxLayout(searchBar);
		sb->setContentsMargins(4, 2, 4, 2);
		_search = new QLineEdit(searchBar);
		_search->setObjectName(QStringLiteral("CsvSearchBox"));
		_search->setPlaceholderText(QStringLiteral("Search in table..."));
		_search->setToolTip(QStringLiteral("Search in displayed CSV rows (Ctrl+F). Values and source text are unchanged.\nFilters displayed rows. Enter: next matching cell. Shift+Enter: previous. Escape: clear."));
		_search->installEventFilter(this);
		_searchColumn = combo(QStringLiteral("CsvSearchColumn"), {QStringLiteral("All columns")}, searchBar);
		_searchColumn->setToolTip(QStringLiteral("Search all data columns or choose one column."));
		_previous = new QToolButton(searchBar);
		_previous->setObjectName(QStringLiteral("CsvSearchPrevious"));
		_previous->setText(QStringLiteral("\u25B2"));
		_previous->setToolTip(QStringLiteral("Previous matching cell (Shift+F3 / Shift+Enter)"));
		_next = new QToolButton(searchBar);
		_next->setObjectName(QStringLiteral("CsvSearchNext"));
		_next->setText(QStringLiteral("\u25BC"));
		_next->setToolTip(QStringLiteral("Next matching cell (F3 / Enter)"));
		_searchCount = new QLabel(searchBar);
		_searchCount->setObjectName(QStringLiteral("CsvSearchCount"));
		_clearSearch = new QToolButton(searchBar);
		_clearSearch->setObjectName(QStringLiteral("CsvSearchClear"));
		_clearSearch->setText(QStringLiteral("\u2715"));
		_clearSearch->setToolTip(QStringLiteral("Clear search (Esc). Keep column scope and sorting."));
		sb->addWidget(_search, 1);
		sb->addWidget(_searchColumn);
		sb->addWidget(_previous);
		sb->addWidget(_next);
		sb->addWidget(_searchCount);
		sb->addWidget(_clearSearch);
		connect(_search, &QLineEdit::textChanged, this, [this] { searchTextChanged(); });
		connect(_searchColumn, &QComboBox::currentIndexChanged, this, [this] {
			if (!_updatingView && _projection && !_editMode)
				applyView();
		});
		connect(_previous, &QToolButton::clicked, this, [this] { navigateSearch(true); });
		connect(_next, &QToolButton::clicked, this, [this] { navigateSearch(false); });
		connect(_clearSearch, &QToolButton::clicked, this, [this] { _search->clear(); });
		_searchTimer.setSingleShot(true);
		_searchTimer.setInterval(250);
		connect(&_searchTimer, &QTimer::timeout, this, [this] {
			if (!_editMode)
				applyView();
		});
		QAction* find = search->addAction(QStringLiteral("&Find in table"));
		find->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
		find->setShortcutContext(Qt::WidgetWithChildrenShortcut);
		addAction(find);
		connect(find, &QAction::triggered, this, [this] {
			if (_search->isEnabled())
			{
				_search->setFocus();
				_search->selectAll();
			}
		});
		QAction* next = search->addAction(QStringLiteral("&Next matching cell"));
		next->setShortcut(QKeySequence(Qt::Key_F3));
		next->setShortcutContext(Qt::WidgetWithChildrenShortcut);
		addAction(next);
		connect(next, &QAction::triggered, this, [this] { navigateSearch(false); });
		QAction* previous = search->addAction(QStringLiteral("&Previous matching cell"));
		previous->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F3));
		previous->setShortcutContext(Qt::WidgetWithChildrenShortcut);
		addAction(previous);
		connect(previous, &QAction::triggered, this, [this] { navigateSearch(true); });
		QAction* clear = search->addAction(QStringLiteral("&Clear search"));
		connect(clear, &QAction::triggered, this, [this] { _search->clear(); });
		addComboMenu(search, QStringLiteral("Search &column"), _searchColumn);
		connect(search, &QMenu::aboutToShow, this, [this, find, next, previous, clear] {
			find->setEnabled(_search->isEnabled());
			next->setEnabled(_search->isEnabled() && !_hits.empty());
			previous->setEnabled(next->isEnabled());
			clear->setEnabled(_search->isEnabled() && !_search->text().isEmpty());
		});

		// the Table and Diagnostics tabs
		_tabs = new QTabWidget(this);
		_tabs->setObjectName(QStringLiteral("CsvTabs"));
		auto* tablePage = new QWidget(_tabs);
		auto* tl = new QVBoxLayout(tablePage);
		tl->setContentsMargins(0, 0, 0, 0);
		_grid = new Grid(tablePage);
		_grid->setObjectName(QStringLiteral("CsvGrid"));
		_model = new GridModel(_grid);
		_grid->setModel(_model);
		_delegate = new CellDelegate(_grid);
		_grid->setItemDelegate(_delegate);
		_grid->setSelectionMode(QAbstractItemView::ExtendedSelection);
		_grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
		_grid->setWordWrap(false);
		_grid->setContextMenuPolicy(Qt::CustomContextMenu);
		_grid->horizontalHeader()->setSectionsClickable(true);
		_grid->horizontalHeader()->setStretchLastSection(true);
		_grid->verticalHeader()->setDefaultSectionSize(22);
		_grid->keyHandler = [this](QKeyEvent* e) { return gridKey(e); };
		_model->onEdited = [this](int row, int column, const QString& value) { cellEdited(row, column, value); };
		connect(_grid->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int c) { headerClicked(c); });
		connect(_grid, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) { showContextMenu(p); });
		connect(_grid->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { updateControls(); });
		connect(_grid->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] {
			updateSearchSummary();
			updateControls();
		});
		_noMatches = new QLabel(QStringLiteral("No matching rows.\nTry another search text or column."), tablePage);
		_noMatches->setObjectName(QStringLiteral("CsvNoMatches"));
		_noMatches->setAlignment(Qt::AlignCenter);
		_noMatches->setVisible(false);
		tl->addWidget(_grid, 1);
		tl->addWidget(_noMatches, 1);
		_tabs->addTab(tablePage, QStringLiteral("Table"));
		auto* diagPage = new QWidget(_tabs);
		auto* dl = new QVBoxLayout(diagPage);
		dl->setContentsMargins(0, 0, 0, 0);
		_diagnostics = new QTableWidget(0, 4, diagPage);
		_diagnostics->setObjectName(QStringLiteral("CsvDiagnosticsGrid"));
		_diagnostics->setHorizontalHeaderLabels({QStringLiteral("Severity"), QStringLiteral("Code"), QStringLiteral("Record"), QStringLiteral("Message")});
		_diagnostics->verticalHeader()->setVisible(false);
		_diagnostics->setEditTriggers(QAbstractItemView::NoEditTriggers);
		_diagnostics->setSelectionBehavior(QAbstractItemView::SelectRows);
		_diagnostics->setSelectionMode(QAbstractItemView::SingleSelection);
		_diagnostics->horizontalHeader()->setStretchLastSection(true);
		_diagnosticsEmpty = new QLabel(QStringLiteral("No diagnostics to display."), diagPage);
		_diagnosticsEmpty->setAlignment(Qt::AlignCenter);
		dl->addWidget(_diagnostics, 1);
		dl->addWidget(_diagnosticsEmpty, 1);
		_tabs->addTab(diagPage, QStringLiteral("Diagnostics (0)"));
		connect(_tabs, &QTabWidget::currentChanged, this, [this] { updateControls(); });

		_status = new QLabel(this);
		_status->setObjectName(QStringLiteral("CsvStatus"));
		_status->setTextFormat(Qt::PlainText);
		_status->setWordWrap(true);
		_status->setContentsMargins(4, 2, 4, 2);

		root->addWidget(_menu);
		root->addWidget(_commands);
		root->addWidget(_viewBar);
		root->addWidget(searchBar);
		root->addWidget(_tabs, 1);
		root->addWidget(_status);

		auto* altEnter = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Return), _grid, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
		connect(altEnter, &QShortcut::activated, this, [this] { showCellDetails(); });
		populateDiagnostics({});
		showBootstrap();
	}

	bool isEditMode() const { return _editMode; }
	std::function<void(QWidget*)> showAboutBox;

	// Main.LoadActiveDocumentTable + PresentTableBuildResult
	void load()
	{
		Snapshot snapshot;
		try
		{
			snapshot = readSnapshot();
		}
		catch (const UserError& e)
		{
			showSnapshotError(e.text);
			return;
		}
		catch (const std::exception&)
		{
			showSnapshotError(QStringLiteral("The active NotePadLX document could not be read. No editor content was changed."));
			return;
		}
		showLoading(snapshot);
		try
		{
			if (snapshot.text.isEmpty())
			{
				showEmpty(snapshot);
				return;
			}
			std::optional<DetectionResult> detection;
			QChar delimiter;
			const bool automatic = !selectedDelimiter();
			if (!automatic)
				delimiter = *selectedDelimiter();
			else
			{
				detection = detect(snapshot.text);
				if (!detection->isReliable() || !detection->suggested)
				{
					showDelimiterRequired(snapshot, *detection);
					return;
				}
				delimiter = *detection->suggested;
			}
			ParseResult parsed = parse(snapshot.text, delimiter);
			Projection projection = project(parsed, selectedHeader(), kMaxRows, kMaxColumns, kMaxCells);
			showVisualTable(snapshot, std::move(parsed), std::move(projection), detection, automatic);
		}
		catch (const UserError& e)
		{
			showTableError(e.text);
		}
		catch (const std::exception&)
		{
			showTableError(QStringLiteral("The editor buffer could not be converted into a visual table. Choose an explicit delimiter or refresh after correcting the document."));
		}
	}

	void showDataViewDialog()
	{
		if (_editMode || !_projection)
		{
			setStatus(QStringLiteral("Filter and sort requires a ready, read-only table. Exit Edit mode first."));
			return;
		}
		if (_searchTimer.isActive())
			applyView();
		std::vector<SortKey> keys = _dataView.sortKeys;
		if (keys.empty() && _sortColumn && _sortDirection != SortDirection::None)
			keys.push_back({*_sortColumn, _sortDirection, SortKind::Text});
		DataView definition(_dataView.filters, _dataView.any, keys);
		DataViewDialog dialog(*_projection, definition, _search->text(), searchColumnIndex(), this);
		if (dialog.exec() != QDialog::Accepted || !dialog.result)
			return;
		_dataView = *dialog.result;
		_sortColumn.reset();
		_sortDirection = SortDirection::None;
		applyView();
	}

	void showColumnSummary()
	{
		if (_editMode || !_projection || _projection->columnCount() == 0)
		{
			setStatus(QStringLiteral("Column summary requires a ready, read-only table. Exit Edit mode first."));
			return;
		}
		if (_searchTimer.isActive())
			applyView();
		if (!_lastView)
			return;
		int column = _grid->currentIndex().isValid() ? _grid->currentIndex().column() : 0;
		if (column < 0 || column >= _projection->columnCount())
			column = 0;
		SummaryDialog dialog(*_projection, *_lastView, column, this);
		dialog.exec();
	}

	void showCellDetails()
	{
		if (_searchTimer.isActive())
			applyView();
		if (!hasDataCell())
		{
			setStatus(QStringLiteral("Select a CSV data cell first. Row indicators and diagnostic cells cannot be edited here."));
			return;
		}
		_grid->commitPending();
		const QModelIndex cell = _grid->currentIndex();
		const int column = cell.column();
		const GridRow& gridRow = _model->gridRow(cell.row());
		const bool editable = _editMode && _edit;
		const RowId rowId = gridRow.tag;
		const QString before = editable ? _edit->row(rowId).values.at(column) : gridRow.values.at(column);
		if (before.size() > MaximumCellLength)
		{
			setStatus(QStringLiteral("Cell details is limited to %1 UTF-16 units. No data was truncated or changed.").arg(n0(MaximumCellLength)));
			return;
		}
		const QString rowName = editable ? (rowId < 0 ? QStringLiteral("new:%1").arg(-rowId) : QString::number(rowId + 1)) : QString::number(gridRow.tag + 1);
		CellDetailsDialog dialog(before, QStringLiteral("Record %1 | Column %2").arg(rowName).arg(column + 1), editable, this);
		if (dialog.exec() != QDialog::Accepted || !dialog.result)
			return;
		try
		{
			if (!editable || !_editMode || !_edit || _edit->row(rowId).values.at(column) != before)
				throw std::runtime_error("changed");
			if (!_edit->setCellValue(rowId, column, *dialog.result))
				return;
			const int row = rowOf(rowId);
			if (row >= 0)
				_model->setValue(row, column, *dialog.result);
			updateDirty();
			setStatus(QStringLiteral("Cell change accepted into pending edits. Use Apply to update NotePadLX or Revert All to discard pending edits."));
			_grid->setFocus();
		}
		catch (const std::exception&)
		{
			setStatus(QStringLiteral("The table or cell changed while this window was open. No cell change was accepted; open Cell details again."));
		}
	}

	void refreshCommand()
	{
		if (_editMode)
		{
			nplx::messageBox(kTitle.toStdString(), "Refresh is disabled while Edit mode is active. Apply or Revert All pending changes first.");
			return;
		}
		load();
	}

protected:
	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (o == _search && e->type() == QEvent::KeyPress)
		{
			auto* k = static_cast<QKeyEvent*>(e);
			if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter)
			{
				if (_searchTimer.isActive())
					applyView();
				navigateSearch(k->modifiers() & Qt::ShiftModifier);
				return true;
			}
			if (k->key() == Qt::Key_Escape)
			{
				_search->clear();
				return true;
			}
			if (k->key() == Qt::Key_Down)
			{
				_grid->setFocus();
				return true;
			}
		}
		return QWidget::eventFilter(o, e);
	}

private:
	// ---- the table states
	void resetContext()
	{
		_snapshot.reset();
		_parse.reset();
		_projection.reset();
		_detection.reset();
		_edit.reset();
		_editMode = false;
		_lastView.reset();
		_hits.clear();
		_model->hits.clear();
		_sortColumn.reset();
		_sortDirection = SortDirection::None;
		_dataView = DataView();
		_updatingView = true;
		_searchColumn->clear();
		_searchColumn->addItem(QStringLiteral("All columns"));
		_search->clear();
		_updatingView = false;
		populateDiagnostics({});
		updateControls();
	}

	void showMetadata(const std::vector<std::pair<QString, QString>>& rows)
	{
		std::vector<GridRow> grid;
		for (const auto& [p, v] : rows)
			grid.push_back({{p, v}, QString(), QString(), 0});
		_model->setEditable(false);
		_model->reset({QStringLiteral("Property"), QStringLiteral("Value")}, std::move(grid), false);
		_grid->verticalHeader()->setVisible(false);
		_grid->setVisible(true);
		_noMatches->setVisible(false);
		_grid->resizeColumnToContents(0);
	}

	void showBootstrap()
	{
		resetContext();
		showMetadata({{QStringLiteral("Status"), QStringLiteral("Waiting for the active NotePadLX document.")}});
		setStatus(QStringLiteral("Plugin ready. Reading the active editor buffer..."));
	}

	void showLoading(const Snapshot& s)
	{
		resetContext();
		showMetadata({{QStringLiteral("Document"), s.displayName},
			{QStringLiteral("Status"), QStringLiteral("Parsing and preparing a bounded visual table\u2026")},
			{QStringLiteral("Snapshot"), QStringLiteral("%1 characters / %2 editor bytes").arg(n0(s.text.size()), n0(s.bytes))}});
		_tabs->setCurrentIndex(0);
		setStatus(QStringLiteral("%1 \u2014 loading CSV data; NotePadLX remains responsive.").arg(s.displayName));
	}

	void showEmpty(const Snapshot& s)
	{
		resetContext();
		_model->reset({}, {}, true);
		_tabs->setCurrentIndex(0);
		setStatus(QStringLiteral("%1 \u2014 empty editor buffer; no CSV records to display.").arg(s.displayName));
	}

	void showDelimiterRequired(const Snapshot& s, const DetectionResult& d)
	{
		resetContext();
		QStringList scores;
		for (const CandidateScore& c : d.candidates)
			scores << QStringLiteral("%1=%2").arg(delimiterText(c.delimiter)).arg(c.score);
		showMetadata({{QStringLiteral("Document"), s.displayName},
			{QStringLiteral("Automatic detection"), QStringLiteral("No reliable delimiter could be selected safely.")},
			{QStringLiteral("Confidence"), confidenceText(d.confidence)},
			{QStringLiteral("Candidate scores"), scores.join(QStringLiteral(", "))},
			{QStringLiteral("Action"), QStringLiteral("Choose Comma, Semicolon, or Tab from the Delimiter list above.")}});
		populateDiagnostics(d.diagnostics);
		_tabs->setCurrentIndex(0);
		setStatus(QStringLiteral("%1 \u2014 automatic delimiter detection is not reliable; manual selection is required.").arg(s.displayName));
	}

	void showSnapshotError(const QString& message)
	{
		resetContext();
		showMetadata({{QStringLiteral("Snapshot error"), message}});
		setStatus(QStringLiteral("Active-document snapshot failed. No editor content was changed."));
	}

	void showTableError(const QString& message)
	{
		resetContext();
		showMetadata({{QStringLiteral("Table error"), message}});
		setStatus(QStringLiteral("The visual table could not be produced. The editor content was not changed."));
	}

	void showVisualTable(const Snapshot& s, ParseResult parsed, Projection projection, std::optional<DetectionResult> detection, bool automatic)
	{
		resetContext();
		_snapshot = s;
		_parse = std::move(parsed);
		_projection = std::move(projection);
		_detection = std::move(detection);
		_automatic = automatic;
		_updatingView = true;
		for (const Column& c : _projection->columns)
			_searchColumn->addItem(c.displayName());
		_updatingView = false;
		populateDiagnostics(allDiagnostics());
		aEdit->setToolTip(canStartEdit() ? QStringLiteral("Edit: Enter explicit cell and row editing mode. The full edit model is created only when requested.")
										 : QStringLiteral("Edit: ") + editUnavailableReason());
		applyView();
		_tabs->setCurrentIndex(0);
	}

	std::vector<Diagnostic> allDiagnostics() const
	{
		std::vector<Diagnostic> all;
		if (_detection)
			all = _detection->diagnostics;
		if (_parse)
			all.insert(all.end(), _parse->diagnostics.begin(), _parse->diagnostics.end());
		return all;
	}

	void populateDiagnostics(const std::vector<Diagnostic>& diagnostics)
	{
		_diagnostics->setRowCount(0);
		for (const Diagnostic& d : diagnostics)
		{
			const int r = _diagnostics->rowCount();
			_diagnostics->insertRow(r);
			_diagnostics->setItem(r, 0, new QTableWidgetItem(severityText(d.severity)));
			_diagnostics->setItem(r, 1, new QTableWidgetItem(d.code));
			_diagnostics->setItem(r, 2, new QTableWidgetItem(d.record ? QString::number(*d.record + 1) : QString()));
			_diagnostics->setItem(r, 3, new QTableWidgetItem(diagnosticText(d)));
		}
		const QString caption = QStringLiteral("Diagnostics (%1)").arg(diagnostics.size());
		_tabs->setTabText(1, caption);
		aDiagnostics->setText(caption);
		_diagnostics->setVisible(!diagnostics.empty());
		_diagnosticsEmpty->setVisible(diagnostics.empty());
	}

	std::optional<QChar> selectedDelimiter() const
	{
		switch (_delimiter->currentIndex())
		{
		case 1:
			return QLatin1Char(',');
		case 2:
			return QLatin1Char(';');
		case 3:
			return QLatin1Char('\t');
		default:
			return std::nullopt;
		}
	}

	HeaderMode selectedHeader() const { return _header->currentIndex() == 1 ? HeaderMode::NoHeader : HeaderMode::FirstRecord; }

	std::optional<int> searchColumnIndex() const
	{
		return _searchColumn->currentIndex() > 0 ? std::optional<int>(_searchColumn->currentIndex() - 1) : std::nullopt;
	}

	void displayOptionChanged()
	{
		if (_editMode)
			return;
		_sortColumn.reset();
		_sortDirection = SortDirection::None;
		_dataView = DataView();
		load();
	}

	void clearViewState()
	{
		_searchTimer.stop();
		_updatingView = true;
		_search->clear();
		if (_searchColumn->count() > 0)
			_searchColumn->setCurrentIndex(0);
		_updatingView = false;
		_sortColumn.reset();
		_sortDirection = SortDirection::None;
		_dataView = DataView();
	}

	void searchTextChanged()
	{
		if (_updatingView || !_projection || _editMode)
			return;
		_searchCount->setText(_search->text().isEmpty() ? QString() : QStringLiteral("Searching..."));
		_searchTimer.start();
		updateControls();
	}

	// ---- rendering (ApplyCurrentView)
	void applyView()
	{
		_searchTimer.stop();
		_hits.clear();
		_model->hits.clear();
		if (!_projection || !_snapshot || !_parse)
			return;
		if (_editMode && _edit)
		{
			renderEditRows();
			updateSearchSummary();
			updateDirty();
			return;
		}
		ViewOptions o;
		o.searchText = _search->text();
		o.searchColumn = searchColumnIndex();
		o.sortColumn = _sortColumn;
		o.sortDirection = _sortDirection;
		o.dataView = _dataView;
		_lastView = buildView(*_projection, o);
		std::vector<GridRow> rows;
		rows.reserve(_lastView->rows.size());
		for (const TableRow* r : _lastView->rows)
			rows.push_back({r->values, QString::number(r->sourceRecord + 1), QStringLiteral("Source logical record %1").arg(r->sourceRecord + 1), r->sourceRecord});
		_hits = searchCells(*_lastView);
		for (const SearchCell& c : _hits)
			_model->hits.insert({c.row, c.column});
		renderRows(std::move(rows));
		const bool noMatches = _lastView->isFiltered() && _lastView->rows.empty();
		_grid->setVisible(!noMatches);
		_noMatches->setVisible(noMatches);
		if (!_hits.empty())
			selectHit(0);
		else if (_model->rows() > 0)
			_grid->setCurrentIndex(_model->index(0, 0));
		updateSearchSummary();
		updateSortIndicators();
		updateDirty();
	}

	void renderRows(std::vector<GridRow> rows)
	{
		QStringList headers;
		for (const Column& c : _projection->columns)
			headers << c.displayName();
		_model->setEditable(_editMode);
		_model->reset(headers, std::move(rows), true);
		_grid->verticalHeader()->setVisible(true);
		_grid->setEditTriggers(_editMode ? QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed
										 : QAbstractItemView::NoEditTriggers);
		_grid->horizontalHeader()->resizeSections(QHeaderView::Interactive);
		for (int c = 0; c < _model->columnCount(); c++)
			_grid->setColumnWidth(c, std::max(90, std::min(260, _grid->columnHint(c))));
	}

	std::pair<QString, QString> editRowLabel(const EditRow& r) const
	{
		if (r.inserted())
			return {QStringLiteral("new:%1 *").arg(-r.id), QStringLiteral("Pending inserted row %1; not yet applied").arg(-r.id)};
		const bool dirty = _edit->isRecordDirty(static_cast<int>(r.id));
		return {QString::number(r.id + 1) + (dirty ? QStringLiteral(" *") : QString()),
			dirty ? QStringLiteral("Source logical record %1; modified in the pending edit session").arg(r.id + 1) : QStringLiteral("Source logical record %1").arg(r.id + 1)};
	}

	void renderEditRows()
	{
		std::vector<GridRow> rows;
		for (const EditRow& r : _edit->visibleRows())
		{
			const auto [label, tip] = editRowLabel(r);
			rows.push_back({r.values, label, tip, r.id});
		}
		renderRows(std::move(rows));
		_grid->setVisible(true);
		_noMatches->setVisible(false);
		updateSortIndicators();
	}

	int rowOf(RowId id) const
	{
		for (int r = 0; r < _model->rows(); r++)
			if (_model->gridRow(r).tag == id)
				return r;
		return -1;
	}

	void updateSortIndicators()
	{
		QHeaderView* h = _grid->horizontalHeader();
		QStringList tips;
		for (int c = 0; c < _model->columnCount(); c++)
			tips << QString();
		std::vector<SortKey> keys = _dataView.sortKeys;
		if (keys.empty() && _sortColumn && _sortDirection != SortDirection::None)
			keys.push_back({*_sortColumn, _sortDirection, SortKind::Text});
		if (_editMode)
			keys.clear();
		for (size_t i = 0; i < keys.size(); i++)
			if (keys[i].column < tips.size())
				tips[keys[i].column] = QStringLiteral("Sort level %1: %2, %3. View only.").arg(i + 1).arg(sortKindText(keys[i].kind), sortDirectionText(keys[i].direction));
		_model->setHeaderTips(tips);
		h->setSortIndicatorShown(!keys.empty());
		if (!keys.empty())
			h->setSortIndicator(keys[0].column, keys[0].direction == SortDirection::Ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
	}

	void headerClicked(int column)
	{
		if (!_projection || column < 0 || column >= _projection->columnCount() || _editMode)
			return;
		if (!_dataView.sortKeys.empty())
			_dataView = DataView(_dataView.filters, _dataView.any, {});
		if (_sortColumn != column)
		{
			_sortColumn = column;
			_sortDirection = SortDirection::Ascending;
		}
		else
		{
			_sortDirection = _sortDirection == SortDirection::Ascending ? SortDirection::Descending
				: _sortDirection == SortDirection::Descending           ? SortDirection::None
																		: SortDirection::Ascending;
			if (_sortDirection == SortDirection::None)
				_sortColumn.reset();
		}
		applyView();
	}

	void fillSortMenu(QMenu* sort)
	{
		sort->clear();
		if (!_projection)
			return;
		QAction* original = sort->addAction(QStringLiteral("Original order"));
		original->setCheckable(true);
		original->setChecked(!_sortColumn && _dataView.sortKeys.empty());
		connect(original, &QAction::triggered, this, [this] { setMenuSort(std::nullopt, SortDirection::None); });
		for (const Column& c : _projection->columns)
		{
			QMenu* m = sort->addMenu(QString(c.displayName()).replace(QLatin1Char('&'), QStringLiteral("&&")));
			for (const SortDirection d : {SortDirection::Ascending, SortDirection::Descending})
			{
				QAction* a = m->addAction(sortDirectionText(d));
				a->setCheckable(true);
				a->setChecked(_sortColumn == c.index && _sortDirection == d);
				const int index = c.index;
				connect(a, &QAction::triggered, this, [this, index, d] { setMenuSort(index, d); });
			}
		}
	}

	void setMenuSort(std::optional<int> column, SortDirection d)
	{
		if (_editMode || !_projection)
			return;
		_dataView = DataView(_dataView.filters, _dataView.any, {});
		_sortColumn = column;
		_sortDirection = d;
		applyView();
	}

	void addComboMenu(QMenu* parent, const QString& text, QComboBox* source)
	{
		QMenu* m = parent->addMenu(text);
		connect(m, &QMenu::aboutToShow, this, [m, source] {
			m->clear();
			for (int i = 0; i < source->count(); i++)
			{
				QAction* a = m->addAction(QString(source->itemText(i)).replace(QLatin1Char('&'), QStringLiteral("&&")));
				a->setCheckable(true);
				a->setChecked(source->currentIndex() == i);
				connect(a, &QAction::triggered, source, [source, i] {
					if (source->isEnabled() && i < source->count())
						source->setCurrentIndex(i);
				});
			}
		});
		connect(parent, &QMenu::aboutToShow, this, [m, source] { m->setEnabled(source->isEnabled()); });
	}

	// ---- search (CsvGridFormSearch)
	void selectHit(int i)
	{
		if (i < 0 || i >= static_cast<int>(_hits.size()))
			return;
		const QModelIndex index = _model->index(_hits[static_cast<size_t>(i)].row, _hits[static_cast<size_t>(i)].column);
		_grid->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
		_grid->scrollTo(index);
	}

	void navigateSearch(bool backwards)
	{
		if (_editMode || _hits.empty())
			return;
		const QModelIndex cur = _grid->currentIndex();
		selectHit(searchMove(_hits, cur.isValid() ? cur.row() : -1, cur.isValid() ? cur.column() : -1, backwards));
		updateSearchSummary();
	}

	void updateSearchSummary()
	{
		if (_editMode || !_lastView || _lastView->searchText.isEmpty())
		{
			_searchCount->clear();
			return;
		}
		if (_hits.empty())
		{
			_searchCount->setText(QStringLiteral("No matches"));
			return;
		}
		const QModelIndex cur = _grid->currentIndex();
		const int i = cur.isValid() ? searchFind(_hits, cur.row(), cur.column()) : -1;
		_searchCount->setText(i >= 0 ? QStringLiteral("%1 / %2 cells").arg(n0(i + 1), n0(static_cast<long long>(_hits.size())))
									 : QStringLiteral("%1 cells").arg(n0(static_cast<long long>(_hits.size()))));
	}

	// ---- controls and status (UpdateControlAvailability, UpdateStatus)
	bool canStartEdit() const
	{
		return _snapshot && _parse && _projection && _projection->columnCount() > 0 && !_parse->hasErrors() && !_projection->rowLimited
			&& _projection->displayedRows() == _projection->totalDataRecords;
	}

	QString editUnavailableReason() const
	{
		if (_parse && _parse->hasErrors())
			return QStringLiteral("Editing cannot start while the parsed CSV contains errors.");
		if (_projection && (_projection->rowLimited || _projection->displayedRows() != _projection->totalDataRecords))
			return QStringLiteral("Editing cannot start from a row-limited visual projection.");
		return QStringLiteral("Editing is unavailable for the current table.");
	}

	bool hasDataCell() const
	{
		const QModelIndex c = _grid->currentIndex();
		return _projection && _tabs->currentIndex() == 0 && c.isValid() && c.column() < _projection->columnCount() && c.row() < _model->rows();
	}

	std::vector<RowId> deletionTargets() const
	{
		std::vector<RowId> ids;
		if (!_editMode || !_edit)
			return ids;
		QModelIndexList rows = _grid->selectionModel()->selectedRows();
		std::sort(rows.begin(), rows.end(), [](const QModelIndex& a, const QModelIndex& b) { return a.row() < b.row(); });
		for (const QModelIndex& r : rows)
			ids.push_back(_model->gridRow(r.row()).tag);
		return ids;
	}

	void updateControls()
	{
		const bool hasTable = _projection.has_value();
		const bool canEdit = canStartEdit();
		const bool dirty = _edit && _edit->isDirty();
		const size_t deleteCount = deletionTargets().size();
		aRefresh->setEnabled(!_editMode);
		_delimiter->setEnabled(!_editMode);
		_header->setEnabled(!_editMode);
		_search->setEnabled(hasTable && !_editMode);
		_searchColumn->setEnabled(hasTable && !_editMode);
		_previous->setEnabled(hasTable && !_editMode && !_hits.empty());
		_next->setEnabled(_previous->isEnabled());
		_clearSearch->setEnabled(hasTable && !_editMode && !_search->text().isEmpty());
		aReset->setEnabled(hasTable && !_editMode
			&& (!_search->text().isEmpty() || _sortColumn || _dataView.isActive() || _searchColumn->currentIndex() > 0));
		aEdit->setEnabled(canEdit);
		aEdit->setText(_editMode ? QStringLiteral("Exit Edit") : QStringLiteral("Edit"));
		aEdit->setChecked(_editMode);
		aAddRow->setEnabled(_editMode && canEdit);
		aDeleteRow->setEnabled(deleteCount > 0);
		aDeleteRow->setText(deleteCount > 1 ? QStringLiteral("Delete Rows (%1)").arg(n0(static_cast<long long>(deleteCount))) : QStringLiteral("Delete Row"));
		aDeleteRow->setToolTip(deleteCount > 1 ? QStringLiteral("Delete every selected stable data row from the pending edit session")
											   : QStringLiteral("Delete the selected stable data row from the pending edit session"));
		aApply->setEnabled(_editMode && dirty);
		aRevert->setEnabled(_editMode && dirty);
		aCopy->setEnabled(hasTable && hasDataCell());
		aCut->setEnabled(_editMode && hasDataCell());
		aPaste->setEnabled(_editMode && hasDataCell());
		aTransform->setEnabled(_editMode && _edit);
		aSource->setEnabled(hasTable && hasDataCell());
		aCellDetails->setEnabled(hasDataCell());
		aFilter->setEnabled(!_editMode && hasTable && _projection->columnCount() > 0);
		aSummary->setEnabled(aFilter->isEnabled());
		aFilter->setChecked(_dataView.isActive());
		aFilter->setToolTip(_dataView.isActive() ? QStringLiteral("Filter and sort: %1 conditions, %2 sort levels. Reset view clears all rules.").arg(_dataView.filters.size()).arg(_dataView.sortKeys.size())
												 : QStringLiteral("Filter and sort: combine column rules and text/numeric sort levels. View only; CSV unchanged."));
	}

	void updateDirty()
	{
		if (!_edit || !_edit->isDirty())
			_dirty->setText(QStringLiteral("0 changes"));
		else
			_dirty->setText(QStringLiteral("%1 cells / %2 rows (+%3 / -%4)")
					.arg(n0(_edit->changedCellCount()), n0(_edit->changedRowCount()), n0(_edit->insertedRowCount()), n0(_edit->deletedRowCount())));
		if (_editMode && _edit)
			for (int r = 0; r < _model->rows(); r++)
			{
				const auto [label, tip] = editRowLabel(_edit->row(_model->gridRow(r).tag));
				if (label != _model->gridRow(r).label)
					_model->setRowLabel(r, label, tip);
			}
		updateControls();
		updateStatus();
	}

	void updateStatus()
	{
		if (!_projection || !_snapshot || !_parse)
			return;
		int errors = 0, warnings = 0;
		for (const Diagnostic& d : allDiagnostics())
		{
			if (d.severity == Severity::Error)
				errors++;
			else if (d.severity == Severity::Warning)
				warnings++;
		}
		QString rows;
		if (_editMode && _edit)
			rows = QStringLiteral("%1 pending rows").arg(n0(_edit->visibleRowCount()));
		else if (_lastView && _lastView->isFiltered())
			rows = QStringLiteral("%1 matching of %2 displayed rows").arg(n0(static_cast<long long>(_lastView->rows.size())), n0(_projection->displayedRows()));
		else if (_projection->rowLimited)
			rows = QStringLiteral("showing %1 of %2 rows").arg(n0(_projection->displayedRows()), n0(_projection->totalDataRecords));
		else
			rows = QStringLiteral("%1 rows").arg(n0(_projection->displayedRows()));
		const QString delimiterSource = _automatic ? QStringLiteral("automatic %1 confidence").arg(confidenceText(_detection ? std::optional<Confidence>(_detection->confidence) : std::nullopt))
												   : QStringLiteral("manual selection");
		const QString header = selectedHeader() == HeaderMode::FirstRecord ? QStringLiteral("first row as header") : QStringLiteral("no header row");
		const QString diagnostics = errors == 0 && warnings == 0 ? QStringLiteral("no parser diagnostics") : QStringLiteral("%1 errors, %2 warnings").arg(errors).arg(warnings);
		const QString sorted = !_editMode && _lastView && _lastView->isSorted()
			? QStringLiteral(" \u2014 sorted by %1 %2").arg(_projection->columns[static_cast<size_t>(*_lastView->sortColumn)].name, sortDirectionText(_lastView->sortDirection))
			: QString();
		const QString editText = _editMode && _edit
			? QStringLiteral(" \u2014 EDIT MODE: %1 cells, %2 rows, +%3 / -%4").arg(n0(_edit->changedCellCount()), n0(_edit->changedRowCount()), n0(_edit->insertedRowCount()), n0(_edit->deletedRowCount()))
			: QString();
		const QString viewText = !_editMode && _dataView.isActive()
			? QStringLiteral(" - %1 column conditions (%2), %3 sort levels").arg(_dataView.filters.size()).arg(_dataView.any ? QStringLiteral("ANY") : QStringLiteral("ALL")).arg(_dataView.sortKeys.size())
			: QString();
		const QString detailed = QStringLiteral("%1 \u2014 %2 \u00d7 %3 columns \u2014 %4, %5 \u2014 %6 \u2014 %7%8%9%10.")
									 .arg(_snapshot->displayName, rows, n0(_projection->columnCount()), delimiterText(_parse->delimiter), delimiterSource, header, diagnostics, sorted, viewText)
									 .arg(editText);
		_status->setText(QStringLiteral("%1 - %2 x %3 columns").arg(_snapshot->displayName, rows, n0(_projection->columnCount()))
			+ (_editMode ? QStringLiteral(" - Edit mode") : QStringLiteral(" - ") + diagnostics + viewText));
		_status->setToolTip(detailed);
	}

	void setStatus(const QString& text)
	{
		_status->setText(text);
		_status->setToolTip(text);
	}

	// ---- edit mode
	bool ensureEditModel()
	{
		if (_edit)
			return true;
		if (!canStartEdit())
		{
			aEdit->setToolTip(QStringLiteral("Edit: ") + editUnavailableReason());
			return false;
		}
		setStatus(QStringLiteral("Preparing the complete edit session\u2026"));
		try
		{
			_edit = std::make_unique<EditModel>(_snapshot->text, *_parse, *_projection);
			aEdit->setToolTip(QStringLiteral("Edit: Enter explicit cell and row editing mode. Apply writes only to the editor buffer."));
			return true;
		}
		catch (const UserError& e)
		{
			_edit.reset();
			aEdit->setToolTip(QStringLiteral("Edit: ") + e.text);
			setStatus(e.text);
			return false;
		}
	}

	void toggleEditMode()
	{
		if (_editMode)
		{
			if (_edit && _edit->isDirty())
			{
				setStatus(QStringLiteral("Edit mode contains pending changes. Use Apply or Revert All before leaving Edit mode."));
				updateControls();
				return;
			}
			_editMode = false;
			updateControls();
			applyView();
			return;
		}
		if (!_projection || !ensureEditModel())
		{
			setStatus(QStringLiteral("Edit mode is unavailable for the current table. Resolve parser errors or display limits first."));
			updateControls();
			return;
		}
		clearViewState();
		_editMode = true;
		updateControls();
		applyView();
		_grid->setFocus();
	}

	void cellEdited(int row, int column, const QString& value)
	{
		if (!_editMode || !_edit)
			return;
		try
		{
			_edit->setCellValue(_model->gridRow(row).tag, column, value);
		}
		catch (const std::exception&)
		{
			return;
		}
		updateDirty();
	}

	void addRow()
	{
		if (!_editMode || !_edit)
			return;
		_grid->commitPending();
		const QModelIndex cur = _grid->currentIndex();
		const RowId id = cur.isValid() ? _edit->insertRowAfter(_model->gridRow(cur.row()).tag) : _edit->appendRow();
		applyView();
		const int row = rowOf(id);
		if (row >= 0)
		{
			const QModelIndex index = _model->index(row, 0);
			_grid->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
			_grid->scrollTo(index);
			_grid->edit(index);
		}
		setStatus(QStringLiteral("A new row was added to the pending edit session. Apply writes it to the editor buffer; Revert All discards it."));
	}

	void deleteRows()
	{
		if (!_editMode || !_edit)
			return;
		_grid->commitPending();
		const std::vector<RowId> targets = deletionTargets();
		if (targets.empty())
			return;
		int preferred = _model->rows();
		for (const RowId id : targets)
			preferred = std::min(preferred, rowOf(id));
		DeleteResult result;
		try
		{
			result = _edit->deleteRows(targets);
		}
		catch (const std::exception&)
		{
			setStatus(QStringLiteral("The selected row set is no longer valid for this edit session. No rows were deleted."));
			return;
		}
		if (!result.hasChanges())
		{
			updateDirty();
			setStatus(QStringLiteral("The selected rows were already deleted. No additional change was made."));
			return;
		}
		applyView();
		if (_model->rows() > 0)
			_grid->setCurrentIndex(_model->index(std::clamp(preferred, 0, _model->rows() - 1), 0));
		if (result.deletedSource > 0 && result.cancelledInserted > 0)
			setStatus(QStringLiteral("%1 source rows are marked for deletion and %2 inserted rows were removed from the pending session.").arg(n0(result.deletedSource), n0(result.cancelledInserted)));
		else if (result.deletedSource > 0)
			setStatus(result.deletedSource == 1 ? QStringLiteral("The source row is marked for deletion. Apply writes the deletion; Revert All restores it.")
												: QStringLiteral("%1 source rows are marked for deletion. Apply writes the batch; Revert All restores every row.").arg(n0(result.deletedSource)));
		else
			setStatus(result.cancelledInserted == 1 ? QStringLiteral("The newly inserted row was removed from the pending session.")
													: QStringLiteral("%1 newly inserted rows were removed from the pending session.").arg(n0(result.cancelledInserted)));
	}

	void revertAll()
	{
		if (!_editMode || !_edit)
			return;
		_grid->commitPending();
		_edit->revertAll();
		applyView();
		setStatus(QStringLiteral("All pending cell and row edits were reverted. The NotePadLX editor buffer was not changed."));
	}

	// Main.OnApplyRequested + CsvHostApplyCoordinator
	void requestApply()
	{
		if (!_editMode || !_edit)
			return;
		_grid->commitPending();
		if (!_edit->isDirty())
		{
			setStatus(QStringLiteral("Nothing to apply: the edit session contains no pending changes."));
			updateDirty();
			return;
		}
		Snapshot current;
		try
		{
			current = readSnapshot();
		}
		catch (const std::exception&)
		{
			setStatus(QStringLiteral("Apply failed. The edit session remains open; verify the editor buffer before retrying or reverting."));
			return;
		}
		if (current.buffer != _snapshot->buffer)
		{
			setStatus(QStringLiteral("Apply blocked: another NotePadLX document is active. Return to the original document or Revert All."));
			return;
		}
		if (current.codePage != _snapshot->codePage)
		{
			setStatus(QStringLiteral("Apply blocked: the editor code page changed after Edit mode started. Revert and reopen Edit mode."));
			return;
		}
		if (current.sha != _snapshot->sha)
		{
			setStatus(QStringLiteral("Apply blocked: the editor buffer changed after Edit mode started. Revert and refresh before editing again."));
			return;
		}
		if (current.codePage != SC_CP_UTF8)
		{
			nplx::messageBox(kTitle.toStdString(),
				QStringLiteral("Apply is not yet enabled for Scintilla code page %1. No editor content was changed. Host writes are enabled only for UTF-8 (65001), after lossless validation. Use Revert All or convert the document to UTF-8 in NotePadLX, then reopen Edit mode.")
					.arg(current.codePage)
					.toStdString(),
				true);
			return;
		}
		const QByteArray bytes = encode(_edit->preview(), current.codePage);
		host().sci(SCI_BEGINUNDOACTION);
		host().sci(SCI_SETTARGETRANGE, 0, host().sci(SCI_GETLENGTH));
		host().sci(SCI_REPLACETARGET, static_cast<WPARAM>(bytes.size()), reinterpret_cast<LPARAM>(bytes.constData()));
		host().sci(SCI_ENDUNDOACTION);
		const Sci_Position length = static_cast<Sci_Position>(bytes.size());
		const bool restored = current.caret <= length && current.anchor <= length;
		host().sci(SCI_SETSEL, static_cast<WPARAM>(std::min(current.anchor, length)), static_cast<LPARAM>(std::min(current.caret, length)));
		load();
		if (!restored)
			nplx::messageBox(kTitle.toStdString(),
				"The CSV changes were applied successfully, but the previous caret or selection could not be restored. The document remains fully undoable as one action.");
	}

	// ---- clipboard (CsvGridClipboardController)
	struct Rect
	{
		int row, column, rows, columns;
	};

	bool wholeRowSelection() const { return _editMode && !_grid->selectionModel()->selectedRows().isEmpty(); }

	std::optional<Rect> selectionRect(bool useCurrentWhenEmpty) const
	{
		QModelIndexList cells = _grid->selectionModel()->selectedIndexes();
		if (cells.isEmpty() && useCurrentWhenEmpty && _grid->currentIndex().isValid())
			cells << _grid->currentIndex();
		if (cells.isEmpty())
			return std::nullopt;
		int r0 = INT_MAX, r1 = -1, c0 = INT_MAX, c1 = -1;
		for (const QModelIndex& i : cells)
		{
			r0 = std::min(r0, i.row());
			r1 = std::max(r1, i.row());
			c0 = std::min(c0, i.column());
			c1 = std::max(c1, i.column());
		}
		if (static_cast<long long>(r1 - r0 + 1) * (c1 - c0 + 1) != cells.size())
			return std::nullopt;
		return Rect{r0, c0, r1 - r0 + 1, c1 - c0 + 1};
	}

	bool copyRect(const Rect& r, bool showStatus)
	{
		ClipboardMatrix m;
		for (int row = r.row; row < r.row + r.rows; row++)
		{
			QStringList cells;
			for (int c = r.column; c < r.column + r.columns; c++)
			{
				const QString v = _model->gridRow(row).values.at(c);
				if (v.contains(QLatin1Char('\t')) || v.contains(QLatin1Char('\r')) || v.contains(QLatin1Char('\n')))
				{
					setStatus(QStringLiteral("Copy/Cut blocked: one selected cell contains a tab or line break that cannot be represented unambiguously as plain spreadsheet text."));
					return false;
				}
				cells << v;
			}
			m.rows.push_back(cells);
		}
		m.columnCount = r.columns;
		QApplication::clipboard()->setText(m.toTabSeparated(QStringLiteral("\n")));
		if (showStatus)
			setStatus(QStringLiteral("Copied %1 \u00d7 %2 CSV cells.").arg(r.rows).arg(r.columns));
		return true;
	}

	void copySelection()
	{
		if (!_projection)
			return;
		if (wholeRowSelection())
		{
			setStatus(QStringLiteral("Copy requires CSV cells, not complete-row deletion selection."));
			return;
		}
		_grid->commitPending();
		const auto r = selectionRect(true);
		if (!r)
		{
			setStatus(QStringLiteral("Copy requires one contiguous rectangular selection of CSV data cells."));
			return;
		}
		copyRect(*r, true);
	}

	std::optional<Rect> editableTarget(const QString& operation)
	{
		if (!_editMode)
		{
			setStatus(QStringLiteral("%1 is available only in Edit mode.").arg(operation));
			return std::nullopt;
		}
		if (!_edit)
		{
			setStatus(QStringLiteral("%1 is unavailable for the current table.").arg(operation));
			return std::nullopt;
		}
		if (wholeRowSelection())
		{
			setStatus(QStringLiteral("%1 requires a CSV-cell rectangle, not complete-row deletion selection.").arg(operation));
			return std::nullopt;
		}
		_grid->commitPending();
		const auto r = selectionRect(true);
		if (!r)
			setStatus(QStringLiteral("%1 requires one contiguous rectangular selection of CSV data cells.").arg(operation));
		return r;
	}

	// CsvClipboardPastePlan: a single value fills the whole target
	int applyMatrix(const Rect& target, const ClipboardMatrix& m, const QString& operation, bool& ok)
	{
		ok = false;
		const bool broadcast = m.isSingleCell();
		if (!broadcast && (m.rowCount() != target.rows || m.columnCount != target.columns))
		{
			setStatus(QStringLiteral("%1 blocked: clipboard and selected rectangles have different dimensions.").arg(operation));
			return 0;
		}
		if (target.row + target.rows > _model->rows() || target.column + target.columns > _edit->columnCount())
		{
			setStatus(QStringLiteral("%1 blocked: the target rectangle extends beyond the CSV table.").arg(operation));
			return 0;
		}
		int changed = 0;
		for (int r = 0; r < target.rows; r++)
			for (int c = 0; c < target.columns; c++)
			{
				const QString& v = broadcast ? m.rows[0].at(0) : m.rows[static_cast<size_t>(r)].at(c);
				const int row = target.row + r, column = target.column + c;
				if (_edit->setCellValue(_model->gridRow(row).tag, column, v))
				{
					changed++;
					_model->setValue(row, column, v);
				}
			}
		ok = true;
		updateDirty();
		return changed;
	}

	void cutSelection()
	{
		const auto target = editableTarget(QStringLiteral("Cut"));
		if (!target || !copyRect(*target, false))
			return;
		bool ok = false;
		const int changed = applyMatrix(*target, ClipboardMatrix::parse(QString()), QStringLiteral("Cut"), ok);
		if (!ok)
			return;
		setStatus(changed > 0 ? QStringLiteral("Cut %1 cells into the clipboard and cleared them in the pending edit session. Apply writes the clearing to NotePadLX.").arg(n0(changed))
							  : QStringLiteral("Cut completed; the selected cells were already empty. The clipboard contains their original values."));
	}

	void pasteClipboard()
	{
		const QString text = QApplication::clipboard()->text();
		if (text.isNull())
		{
			setStatus(QStringLiteral("The clipboard does not contain plain text cells."));
			return;
		}
		auto target = editableTarget(QStringLiteral("Paste"));
		if (!target)
			return;
		ClipboardMatrix m;
		try
		{
			m = ClipboardMatrix::parse(text);
		}
		catch (const UserError& e)
		{
			setStatus(QStringLiteral("Paste blocked: %1 No data was changed.").arg(e.text));
			return;
		}
		if (target->rows * target->columns == 1 && !m.isSingleCell())
			target = Rect{target->row, target->column, m.rowCount(), m.columnCount};
		bool ok = false;
		const int changed = applyMatrix(*target, m, QStringLiteral("Paste"), ok);
		if (!ok)
			return;
		setStatus(changed > 0 ? QStringLiteral("Pasted %1 changed cells into the pending edit session. Apply writes them to NotePadLX.").arg(n0(changed))
							  : QStringLiteral("Paste completed; all target values were already identical."));
	}

	bool gridKey(QKeyEvent* e)
	{
		const auto mods = e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
		if (mods == Qt::ControlModifier && e->key() == Qt::Key_C)
		{
			copySelection();
			return true;
		}
		if (mods == Qt::ControlModifier && e->key() == Qt::Key_X)
		{
			cutSelection();
			return true;
		}
		if (mods == Qt::ControlModifier && e->key() == Qt::Key_V)
		{
			pasteClipboard();
			return true;
		}
		if ((mods == Qt::ShiftModifier && e->key() == Qt::Key_F10) || e->key() == Qt::Key_Menu)
		{
			const QModelIndex c = _grid->currentIndex();
			if (c.isValid())
				showContextMenu(_grid->visualRect(c).bottomLeft() + QPoint(8, 0));
			return true;
		}
		return false;
	}

	// ---- go to source (CsvGridSourceNavigationController)
	void goToSource()
	{
		if (!_snapshot || !_parse)
		{
			setStatus(QStringLiteral("Go to source is unavailable until the current visual table has a complete source baseline. Refresh the table first."));
			return;
		}
		const QModelIndex cur = _grid->currentIndex();
		if (!hasDataCell())
		{
			setStatus(QStringLiteral("Go to source requires a current CSV row or cell."));
			return;
		}
		const long long tag = _model->gridRow(cur.row()).tag;
		if (_editMode && tag < 0)
		{
			setStatus(QStringLiteral("This pending inserted row has no source location until Apply completes."));
			return;
		}
		Snapshot now;
		try
		{
			now = readSnapshot();
		}
		catch (const std::exception&)
		{
			setStatus(QStringLiteral("Go to source failed: the active NotePadLX buffer could not be read. No document content was changed."));
			return;
		}
		if (now.buffer != _snapshot->buffer)
		{
			setStatus(QStringLiteral("Go to source blocked: another NotePadLX document is active. Return to the displayed CSV or Refresh the table."));
			return;
		}
		if (now.codePage != _snapshot->codePage)
		{
			setStatus(QStringLiteral("Go to source blocked: the editor code page changed after this table was rendered. Refresh the table first."));
			return;
		}
		if (now.sha != _snapshot->sha)
		{
			setStatus(QStringLiteral("Go to source blocked: the active editor content changed after this table was rendered. Refresh the table first."));
			return;
		}
		const int recordIndex = static_cast<int>(tag);
		if (recordIndex < 0 || recordIndex >= static_cast<int>(_parse->records.size()))
		{
			setStatus(QStringLiteral("Go to source blocked: the source logical record is unavailable in the retained parse result."));
			return;
		}
		const Record& record = _parse->records[static_cast<size_t>(recordIndex)];
		const bool field = cur.column() < record.fieldCount();
		const SourceSpan span = field ? record.cells[static_cast<size_t>(cur.column())].span : record.span;
		auto bytesBefore = [this](int chars) { return static_cast<Sci_Position>(encode(_snapshot->text.left(chars), _snapshot->codePage).size()); };
		const Sci_Position start = bytesBefore(span.start), end = bytesBefore(span.end());
		host().sci(SCI_SETSEL, static_cast<WPARAM>(start), static_cast<LPARAM>(end));
		host().sci(SCI_SCROLLCARET);
		setStatus(field ? QStringLiteral("Selected source record %1, column %2 in NotePadLX.").arg(recordIndex + 1).arg(cur.column() + 1)
						: QStringLiteral("Selected source record %1 in NotePadLX.").arg(recordIndex + 1));
	}

	// ---- transform (CsvGridFormTransforms)
	void showTransform()
	{
		if (!_editMode || !_edit)
			return;
		_grid->commitPending();
		auto create = [this](TransformScope scope, const Transform& t) {
			std::vector<CellAddress> addresses;
			if (scope == TransformScope::SelectedCells)
			{
				QModelIndexList cells = _grid->selectionModel()->selectedIndexes();
				if (cells.isEmpty() && _grid->currentIndex().isValid())
					cells << _grid->currentIndex();
				std::sort(cells.begin(), cells.end(), [](const QModelIndex& a, const QModelIndex& b) { return a.row() != b.row() ? a.row() < b.row() : a.column() < b.column(); });
				for (const QModelIndex& i : cells)
					addresses.push_back({_model->gridRow(i.row()).tag, i.column()});
			}
			else
			{
				const QModelIndex cur = _grid->currentIndex();
				if (scope == TransformScope::CurrentColumn && !cur.isValid())
					throw UserError(QStringLiteral("Select a CSV data column."));
				for (int r = 0; r < _model->rows(); r++)
					for (int c = 0; c < _edit->columnCount(); c++)
						if (scope == TransformScope::AllDataCells || c == cur.column())
							addresses.push_back({_model->gridRow(r).tag, c});
			}
			return createTransform(*_edit, addresses, t);
		};
		auto apply = [this](const TransformPlan& plan) {
			const int n = applyTransform(*_edit, plan);
			applyView();
			setStatus(QStringLiteral("Transformed %1 cells in the pending Edit session. Use Apply to update NotePadLX, or Revert All to discard pending edits.").arg(n0(n)));
		};
		TransformDialog dialog(create, apply, aSpaces->isChecked(), this);
		dialog.exec();
	}

	// ---- the cell context menu (CsvGridContextMenu)
	void showContextMenu(const QPoint& pos)
	{
		const QModelIndex index = _grid->indexAt(pos);
		if (!index.isValid() || !_projection || index.column() >= _projection->columnCount())
			return;
		if (!_grid->selectionModel()->isSelected(index))
			_grid->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
		else
			_grid->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
		_grid->setFocus();
		updateControls();
		const bool rectangle = !wholeRowSelection() && selectionRect(true).has_value();
		QMenu menu(this);
		menu.setObjectName(QStringLiteral("CsvCellContextMenu"));
		auto add = [&menu](QAction* source, bool allowed = true, const QString& shortcut = QString()) {
			QAction* a = menu.addAction(source->text() + (shortcut.isEmpty() ? QString() : QLatin1Char('\t') + shortcut));
			a->setObjectName(source->objectName());
			a->setEnabled(source->isEnabled() && allowed);
			a->setCheckable(source->isCheckable());
			a->setChecked(source->isChecked());
			QObject::connect(a, &QAction::triggered, source, [source] {
				if (source->isEnabled())
					source->trigger();
			});
		};
		add(aCellDetails, true, QStringLiteral("Alt+Enter"));
		add(aSource);
		menu.addSeparator();
		add(aCopy, rectangle, QStringLiteral("Ctrl+C"));
		if (_editMode)
		{
			add(aCut, rectangle, QStringLiteral("Ctrl+X"));
			add(aPaste, rectangle, QStringLiteral("Ctrl+V"));
			add(aTransform);
			menu.addSeparator();
			QAction* select = menu.addAction(QStringLiteral("Select complete rows for deletion"));
			select->setObjectName(QStringLiteral("CsvContextSelectRow"));
			const int row = index.row();
			connect(select, &QAction::triggered, this, [this, row] {
				_grid->selectionModel()->select(_model->index(row, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
				updateControls();
			});
			add(aAddRow);
			add(aDeleteRow);
			menu.addSeparator();
			add(aApply);
			add(aRevert);
		}
		else
		{
			menu.addSeparator();
			add(aSummary);
			add(aFilter);
			add(aReset);
			add(aRefresh);
		}
		menu.addSeparator();
		add(aSpaces);
		menu.exec(_grid->viewport()->mapToGlobal(pos));
	}

	QMenuBar* _menu;
	QToolBar* _commands;
	QToolBar* _viewBar;
	QAction *aRefresh, *aEdit, *aAddRow, *aDeleteRow, *aApply, *aRevert, *aCopy, *aCut, *aPaste, *aSource, *aTransform, *aCellDetails, *aSpaces, *aReset,
		*aDiagnostics, *aFilter, *aSummary;
	QComboBox* _delimiter;
	QComboBox* _header;
	QLabel* _dirty;
	QLineEdit* _search;
	QComboBox* _searchColumn;
	QToolButton* _previous;
	QToolButton* _next;
	QLabel* _searchCount;
	QToolButton* _clearSearch;
	QTimer _searchTimer;
	QTabWidget* _tabs;
	Grid* _grid;
	GridModel* _model;
	CellDelegate* _delegate;
	QLabel* _noMatches;
	QTableWidget* _diagnostics;
	QLabel* _diagnosticsEmpty;
	QLabel* _status;

	std::optional<Snapshot> _snapshot;
	std::optional<ParseResult> _parse;
	std::optional<Projection> _projection;
	std::optional<DetectionResult> _detection;
	bool _automatic = false;
	std::unique_ptr<EditModel> _edit;
	bool _editMode = false;
	std::optional<int> _sortColumn;
	SortDirection _sortDirection = SortDirection::None;
	DataView _dataView;
	std::optional<ViewResult> _lastView;
	std::vector<SearchCell> _hits;
	bool _updatingView = false;
};

QPointer<GridForm> g_form;
DockedWidgetData g_dock;

void showAboutDialog(QWidget* parent)
{
	nplx::showAbout(NPLX_PORT_INFO, "A visual CSV editor: view, filter, sort and edit CSV data in a docked table. Changes stay pending until Apply, which writes them to the document as one undo action.",
		parent ? parent : mainWindow());
}

// ---------------------------------------------------------------------------------------------------------------
// Main.cs: the plugin menu

enum MenuId
{
	CmdOpen = 0,
	CmdRefresh,
	CmdFilter,
	CmdSummary,
	CmdSep,
	CmdAbout,
	CmdCellDetails,
	CmdCount
};
FuncItem g_funcs[CmdCount];
ShortcutKey g_openKey{false, true, false, 0x79}; // Alt+F10

bool formVisible()
{
	return g_form && g_form->isVisible();
}

void showForm()
{
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_form.data()));
}

// ToggleDialog
void toggleDialog()
{
	if (!g_form)
	{
		g_form = new GridForm();
		g_form->showAboutBox = [](QWidget* parent) { showAboutDialog(parent); };
		g_dock = DockedWidgetData();
		g_dock.hClient = g_form.data();
		g_dock.pszName = "CSV Visual Editor";
		g_dock.dlgID = CmdOpen;
		g_dock.uMask = DWS_DF_CONT_RIGHT;
		g_dock.pszModuleName = "CsvVisualEditor.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_dock));
		showForm();
		g_form->load();
		return;
	}
	if (formVisible())
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_form.data()));
	else
	{
		showForm();
		if (!g_form->isEditMode())
			g_form->load();
	}
}

void refreshTable()
{
	if (!g_form)
	{
		toggleDialog();
		return;
	}
	if (g_form->isEditMode())
	{
		g_form->refreshCommand();
		return;
	}
	if (!formVisible())
		showForm();
	g_form->load();
}

void openDataTool(bool summary)
{
	if (!g_form)
	{
		toggleDialog();
		return;
	}
	if (!formVisible())
		showForm();
	if (summary)
		g_form->showColumnSummary();
	else
		g_form->showDataViewDialog();
}

void cmdFilter()
{
	openDataTool(false);
}

void cmdSummary()
{
	openDataTool(true);
}

void cmdCellDetails()
{
	if (!g_form)
	{
		toggleDialog();
		return;
	}
	if (!formVisible())
		showForm();
	g_form->showCellDetails();
}

void cmdAbout()
{
	showAboutDialog(nullptr);
}

void setCommand(int i, const char* name, PFUNCPLUGINCMD fn)
{
	nplx::setItemName(g_funcs[i], name);
	g_funcs[i]._pFunc = fn;
}
} // namespace

extern "C" NPLX_PLUGIN_EXPORT int getAbiVersion()
{
	return NPLX_PLUGIN_ABI_VERSION;
}

extern "C" NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	host().setInfo(data);
	setCommand(CmdOpen, "Open Visual Table", toggleDialog);
	g_funcs[CmdOpen]._pShKey = &g_openKey;
	setCommand(CmdRefresh, "Refresh Table", refreshTable);
	setCommand(CmdFilter, "Filter and Sort", cmdFilter);
	setCommand(CmdSummary, "Column Summary", cmdSummary);
	setCommand(CmdSep, "---", nullptr);
	setCommand(CmdAbout, "About", cmdAbout);
	setCommand(CmdCellDetails, "Cell details", cmdCellDetails);
}

extern "C" NPLX_PLUGIN_EXPORT const char* getName()
{
	return "CSV Visual Editor";
}

extern "C" NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = CmdCount;
	return g_funcs;
}

extern "C" NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n)
{
	if (n->nmhdr.code == NPPN_SHUTDOWN)
		delete g_form.data();
}

extern "C" NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM)
{
	return TRUE;
}
