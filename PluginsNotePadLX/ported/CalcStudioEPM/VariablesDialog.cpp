// The Variables window and the Groovy syntax helpers. GPL v3, see CalcStudioEPM.cpp.

#include "Ui.h"

#include <QComboBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace calc::ui
{

namespace
{

// ---- the syntax helpers

class HelpersWindow : public Window
{
public:
	HelpersWindow(QWidget* parent, const QStringList& extraTypes) : Window("SyntaxHelpers", QStringLiteral("Groovy syntax helpers"), parent), _helpers(SyntaxHelper::load())
	{
		// Calc Manager's types, those of the connection and any a helper already uses
		CiSet types(SyntaxHelper::knownTypes());
		QStringList more = extraTypes;
		for (const SyntaxHelper& h : _helpers)
			more += h.typeTemplates.keys();
		for (const QString& t : more)
			if (!blank(t))
				types.add(t);
		_types = types.items();

		auto* outer = new QVBoxLayout(this);
		auto* columns = new QHBoxLayout;
		outer->addLayout(columns, 1);
		auto* left = new QVBoxLayout;
		_list = new QListWidget;
		_list->setObjectName(QStringLiteral("helpers"));
		_list->setMaximumWidth(200);
		left->addWidget(_list, 1);
		auto* buttons = new QGridLayout;
		buttons->addWidget(button(QStringLiteral("Add"), [this] {
			commit();
			SyntaxHelper h;
			h.name = QStringLiteral("New helper");
			h.text = QStringLiteral("rtps.{name}");
			_helpers.append(h);
			refresh(int(_helpers.size()) - 1);
			_name->setFocus();
			_name->selectAll();
		}, "add"), 0, 0);
		buttons->addWidget(_remove = button(QStringLiteral("Remove"), [this] {
			const int i = _list->currentRow();
			if (i < 0)
				return;
			_shown = -1;
			_helpers.removeAt(i);
			refresh(i);
		}, "remove"), 0, 1);
		buttons->addWidget(_up = button(QStringLiteral("▲ Up"), [this] { move(-1); }, "up"), 1, 0);
		buttons->addWidget(_down = button(QStringLiteral("▼ Down"), [this] { move(1); }, "down"), 1, 1);
		left->addLayout(buttons);
		columns->addLayout(left);

		auto* right = new QVBoxLayout;
		right->addWidget(new QLabel(QStringLiteral("Name")));
		right->addWidget(_name = new QLineEdit);
		_name->setObjectName(QStringLiteral("name"));
		right->addWidget(new QLabel(QStringLiteral("Default template — used for every type without its own template below")));
		right->addWidget(_template = new QLineEdit);
		_template->setObjectName(QStringLiteral("template"));
		_template->setFont(monospace());
		right->addWidget(new QLabel(QStringLiteral("Type-specific templates")));
		_grid = grid("types", { QStringLiteral("Variable type"), QStringLiteral("Template") }, { 32, 40 });
		right->addWidget(_grid, 1);
		right->addWidget(wrapped(QStringLiteral("{name} is replaced by the variable name. Add a row per type that needs different syntax."), true));
		right->addLayout(buttonRow({}, { button(QStringLiteral("Add type"), [this] {
				if (_shown >= 0)
					addRow(_types.value(0), QString());
			}, "addType"),
			button(QStringLiteral("Remove type"), [this] {
				if (_grid->currentRow() >= 0)
					_grid->removeRow(_grid->currentRow());
				commit();
			}, "removeType") }));
		right->addWidget(new QLabel(QStringLiteral("Preview for variable RTP_Year")));
		_preview = new QPlainTextEdit;
		_preview->setObjectName(QStringLiteral("preview"));
		_preview->setReadOnly(true);
		_preview->setFont(monospace());
		_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
		_preview->setMaximumHeight(100);
		right->addWidget(_preview);
		columns->addLayout(right, 1);
		outer->addLayout(buttonRow({ button(QStringLiteral("Save"), [this] { save(); }, "ok"), button(QStringLiteral("Cancel"), [this] { reject(); }, "cancel") },
			{ button(QStringLiteral("Restore defaults"), [this] {
				_shown = -1;
				_helpers = SyntaxHelper::defaults();
				refresh(0);
			}, "defaults") }));

		QObject::connect(_list, &QListWidget::currentRowChanged, this, [this](int row) {
			if (!_loading)
			{
				commit();
				show(row);
			}
		});
		QObject::connect(_name, &QLineEdit::textEdited, this, [this] { commit(); });
		QObject::connect(_template, &QLineEdit::textEdited, this, [this] { commit(); });
		QObject::connect(_grid, &QTableWidget::itemChanged, this, [this] { commit(); });
		refresh(0);
		initialSize(700, 520);
	}

private:
	void addRow(const QString& type, const QString& text)
	{
		const bool loading = std::exchange(_loading, true);
		const int row = _grid->rowCount();
		_grid->insertRow(row);
		auto* box = new QComboBox;
		for (const QString& t : _types)
		{
			const QString label = VariableEntry::labelFor(t);
			box->addItem(same(label, t) ? label : QStringLiteral("%1  (%2)").arg(label, t), t);
		}
		int index = 0;
		for (int i = 0; i < _types.size(); ++i)
			if (same(_types[i], type))
				index = i;
		box->setCurrentIndex(index);
		QObject::connect(box, &QComboBox::currentIndexChanged, this, [this] { commit(); });
		_grid->setCellWidget(row, 0, box);
		auto* item = new QTableWidgetItem(text);
		item->setFont(monospace());
		_grid->setItem(row, 1, item);
		_loading = loading;
	}

	QString typeOf(int row) const { return static_cast<QComboBox*>(_grid->cellWidget(row, 0))->currentData().toString(); }

	void refresh(int select)
	{
		_loading = true;
		_list->clear();
		for (const SyntaxHelper& h : _helpers)
			_list->addItem(h.name);
		select = _helpers.isEmpty() ? -1 : qBound(0, select, int(_helpers.size()) - 1);
		_list->setCurrentRow(select);
		_loading = false;
		show(select);
	}

	void show(int row)
	{
		_loading = true;
		_shown = row;
		const bool any = row >= 0 && row < _helpers.size();
		const SyntaxHelper h = any ? _helpers[row] : SyntaxHelper();
		_name->setText(h.name);
		_template->setText(h.text);
		_grid->setRowCount(0);
		for (const auto& [type, text] : h.typeTemplates)
			addRow(type, text);
		_loading = false;
		for (QWidget* w : { static_cast<QWidget*>(_name), static_cast<QWidget*>(_template), static_cast<QWidget*>(_grid), static_cast<QWidget*>(_remove) })
			w->setEnabled(any);
		_up->setEnabled(any && row > 0);
		_down->setEnabled(any && row < _helpers.size() - 1);
		preview();
	}

	void commit()
	{
		if (_loading || _shown < 0 || _shown >= _helpers.size())
			return;
		SyntaxHelper& h = _helpers[_shown];
		h.name = _name->text();
		h.text = _template->text();
		h.typeTemplates.clear();
		for (int r = 0; r < _grid->rowCount(); ++r)
			h.typeTemplates[typeOf(r)] = _grid->item(r, 1) ? _grid->item(r, 1)->text() : QString(); // a type twice: the lower row wins, see save()
		if (QListWidgetItem* i = _list->item(_shown))
			i->setText(h.name);
		preview();
	}

	void preview()
	{
		QStringList lines;
		if (_shown >= 0 && _shown < _helpers.size())
		{
			const SyntaxHelper& h = _helpers[_shown];
			const QString variable = QStringLiteral("RTP_Year");
			lines << QStringLiteral("(any other type)").leftJustified(26) + QLatin1Char(' ') + h.format(variable, QString());
			for (const auto& [type, text] : h.typeTemplates)
				if (!blank(text))
					lines << VariableEntry::labelFor(type).leftJustified(26) + QLatin1Char(' ') + h.format(variable, type);
		}
		_preview->setPlainText(lines.join(QLatin1Char('\n')));
	}

	void move(int by)
	{
		const int i = _list->currentRow(), j = i + by;
		if (i < 0 || j < 0 || j >= _helpers.size())
			return;
		commit();
		_shown = -1;
		_helpers.swapItemsAt(i, j);
		refresh(j);
	}

	void save()
	{
		QStringList twice; // before anything else redraws the grid
		CiSet seen;
		for (int r = 0; r < _grid->rowCount(); ++r)
			if (!seen.add(typeOf(r)))
				twice << VariableEntry::labelFor(typeOf(r));
		commit();
		QString problem;
		int bad = -1;
		if (!twice.isEmpty())
			problem = QStringLiteral("'%1' has more than one template for: %2.").arg(_helpers[_shown].name, distinctCi(twice).join(QStringLiteral(", ")));
		for (int i = 0; i < _helpers.size() && problem.isNull(); ++i)
			if (blank(_helpers[i].name) || blank(_helpers[i].text))
			{
				bad = i;
				problem = QStringLiteral("Every helper needs a name and a default template.");
			}
		if (_helpers.isEmpty())
			problem = QStringLiteral("Keep at least one helper.");
		if (!problem.isNull())
		{
			if (bad >= 0)
				_list->setCurrentRow(bad);
			return warn(this, windowTitle(), problem);
		}
		for (SyntaxHelper& h : _helpers) // a type without a template would only hide the default
			for (const QString& type : h.typeTemplates.keys())
				if (blank(h.typeTemplates.value(type)))
					h.typeTemplates.remove(type);
		try { SyntaxHelper::save(_helpers); }
		catch (const std::exception& e) { return error(this, windowTitle(), messageOf(e)); }
		accept();
	}

	QList<SyntaxHelper> _helpers;
	QStringList _types;
	QListWidget* _list;
	QLineEdit *_name, *_template;
	QTableWidget* _grid;
	QPlainTextEdit* _preview;
	QPushButton *_remove, *_up, *_down;
	int _shown = -1;
	bool _loading = false;
};

// ---- the variables

class VariablesWindow : public Window
{
public:
	PickedVariable picked;

	VariablesWindow(const Connection& c, const VariableDictionary& dictionary, Script script, const QString& fileName)
		: Window("Variables", QStringLiteral("Variables — ") + (blank(c.name) ? QStringLiteral("EPM Cloud") : c.name), nullptr), _c(c), _dictionary(dictionary), _script(script), _fileName(fileName),
		_helpers(SyntaxHelper::load()), _sort(variablesView::loadSort(c.folder))
	{
		auto* v = new QVBoxLayout(this);
		auto* top = new QHBoxLayout;
		top->addWidget(new QLabel(QStringLiteral("Filter:")));
		_filter = new QLineEdit;
		_filter->setObjectName(QStringLiteral("filter"));
		_filter->setMaximumWidth(260);
		top->addWidget(_filter, 1);
		top->addWidget(_count = wrapped(QString(), true), 1);
		top->addWidget(button(QStringLiteral("Groovy syntax helpers…"), [this] {
			QStringList types;
			for (const VariableEntry& e : _dictionary.variables)
				types << e.type;
			if (!syntaxHelpers(this, distinctCi(types)))
				return;
			_helpers = SyntaxHelper::load();
			loadHelpers();
		}, "helpers"));
		v->addLayout(top);
		_list = listView("variables", titles, { 210, 105, 120, 260, 70 });
		_list->header()->setSectionsClickable(true);
		v->addWidget(_list, 1);
		auto* bottom = new QHBoxLayout;
		bottom->addWidget(new QLabel(QStringLiteral("Insert as:")));
		_syntax = new QComboBox;
		_syntax->setObjectName(QStringLiteral("syntax"));
		_syntax->setMinimumWidth(200);
		bottom->addWidget(_syntax);
		_preview = new QLineEdit;
		_preview->setObjectName(QStringLiteral("preview"));
		_preview->setReadOnly(true);
		_preview->setFont(monospace());
		bottom->addWidget(_preview, 1);
		v->addLayout(bottom);
		v->addWidget(_note = wrapped(QString(), true));
		_insert = button(QStringLiteral("Insert"), [this] { insert(); }, "ok");
		_insert->setDefault(true);
		v->addLayout(buttonRow({ _insert, button(QStringLiteral("Close"), [this] { reject(); }, "cancel") }));

		QObject::connect(_filter, &QLineEdit::textChanged, this, [this] { populate(); });
		QObject::connect(_list->header(), &QHeaderView::sectionClicked, this, [this](int column) { sortBy(keys[column]); });
		QObject::connect(_list, &QTreeWidget::currentItemChanged, this, [this] { preview(); });
		QObject::connect(_list, &QTreeWidget::itemDoubleClicked, this, [this] { insert(); }); // Enter: the default button
		QObject::connect(_syntax, &QComboBox::currentIndexChanged, this, [this] { preview(); });
		loadHelpers();
		populate();
		initialSize(820, 520);
		_filter->setFocus();
	}

private:
	static inline const QStringList keys { QStringLiteral("Name"), QStringLiteral("Type"), QStringLiteral("Dimension"), QStringLiteral("Prompt"), QStringLiteral("UsedBy") };
	static inline const QStringList titles { QStringLiteral("Name"), QStringLiteral("Type"), QStringLiteral("Dimension"), QStringLiteral("Prompt text"), QStringLiteral("Used by") };
	static inline QString lastHelper; // for the session

	void loadHelpers()
	{
		const QSignalBlocker block(_syntax);
		_syntax->clear();
		if (_script == Script::CalcScript)
			_syntax->addItem(QStringLiteral("Calc script  {name}"));
		else if (_script == Script::Groovy)
		{
			for (const SyntaxHelper& h : _helpers)
				_syntax->addItem(h.name);
			_syntax->setCurrentIndex(qMax(0, _syntax->findText(lastHelper)));
		}
		_syntax->setEnabled(_script == Script::Groovy);
		preview();
	}

	static QString field(const VariableEntry& v, const QString& column)
	{
		return column == keys[1] ? v.typeLabel() : column == keys[2] ? v.dimension : column == keys[3] ? v.promptText : v.name;
	}

	const VariableEntry* current() const { return _list->currentItem() ? _dictionary.find(_list->currentItem()->text(0)) : nullptr; }

	void populate()
	{
		const QString keep = _list->currentItem() ? _list->currentItem()->text(0) : QString();
		const QString filter = _filter->text().trimmed();
		QList<const VariableEntry*> rows;
		for (const VariableEntry& v : _dictionary.variables)
			if (filter.isEmpty() || v.name.contains(filter, Qt::CaseInsensitive) || v.promptText.contains(filter, Qt::CaseInsensitive)
				|| v.dimension.contains(filter, Qt::CaseInsensitive) || v.typeLabel().contains(filter, Qt::CaseInsensitive))
				rows.append(&v);
		std::stable_sort(rows.begin(), rows.end(), [this](const VariableEntry* a, const VariableEntry* b) {
			for (const SortKey& k : _sort)
			{
				const int c = k.column == keys[4] ? a->usedBy - b->usedBy : field(*a, k.column).compare(field(*b, k.column), Qt::CaseInsensitive);
				if (c != 0)
					return k.ascending ? c < 0 : c > 0;
			}
			return a->name.compare(b->name, Qt::CaseInsensitive) < 0;
		});
		{
			const QSignalBlocker block(_list);
			_list->clear();
			for (const VariableEntry* v : rows)
			{
				auto* i = new QTreeWidgetItem(_list, { v->name, v->typeLabel(), v->dimension, v->promptText, QString::number(v->usedBy) });
				i->setTextAlignment(4, Qt::AlignRight | Qt::AlignVCenter);
				const QString used = QStringLiteral("Used in %1:\n").arg(v->usedBy) + v->usedIn.mid(0, 12).join(QLatin1Char('\n'))
					+ (v->usedIn.size() > 12 ? QStringLiteral("\n… and %1 more").arg(v->usedIn.size() - 12) : QString());
				for (int c = 0; c < 5; ++c)
					i->setToolTip(c, used);
				if (v->name == keep)
					_list->setCurrentItem(i);
			}
			if (!_list->currentItem() && _list->topLevelItemCount())
				_list->setCurrentItem(_list->topLevelItem(0));
		}
		if (_list->currentItem())
			_list->scrollToItem(_list->currentItem());
		_count->setText(filter.isEmpty() ? QStringLiteral("%1 variables").arg(_dictionary.variables.size()) : QStringLiteral("%1 of %2 variables").arg(rows.size()).arg(_dictionary.variables.size()));
		for (int i = 0; i < keys.size(); ++i)
			_list->headerItem()->setText(i, titles[i] + (!_sort.isEmpty() && _sort[0].column == keys[i] ? (_sort[0].ascending ? QStringLiteral(" ▲") : QStringLiteral(" ▼")) : QString()));
		preview();
	}

	void sortBy(const QString& column)
	{
		if (!_sort.isEmpty() && _sort[0].column == column)
			_sort[0].ascending = !_sort[0].ascending;
		else
		{
			_sort.removeIf([&](const SortKey& k) { return k.column == column; });
			_sort.prepend({ column, column != keys[4] });
			while (_sort.size() > 3)
				_sort.removeLast();
		}
		try { variablesView::saveSort(_c.folder, _sort); }
		catch (const std::exception&) {} // only the order is lost
		populate();
	}

	void preview()
	{
		const VariableEntry* v = current();
		_preview->setText(!v || _script == Script::None ? QString() : _script == Script::CalcScript ? QStringLiteral("{%1}").arg(v->name)
			: _syntax->currentIndex() >= 0 ? _helpers[_syntax->currentIndex()].format(v->name, v->type) : QString());
		_note->setText(_script == Script::None ? QStringLiteral("Open a .csc (Calc script) or .js (Groovy) rule to insert variables.")
			: !v ? QString() : _script == Script::Groovy ? QStringLiteral("Also adds {%1} to the /*RTPS: … */ header of %2.").arg(v->name, _fileName)
			: QStringLiteral("Inserts at the cursor in %1. Deploy adds the prompt to the rule.").arg(_fileName));
		if (_insert)
			_insert->setEnabled(!_preview->text().isEmpty());
	}

	void insert()
	{
		if (!_insert->isEnabled())
			return;
		picked = { current()->name, _preview->text() };
		if (_script == Script::Groovy)
			lastHelper = _syntax->currentText();
		accept();
	}

	Connection _c;
	VariableDictionary _dictionary;
	Script _script;
	QString _fileName;
	QList<SyntaxHelper> _helpers;
	QList<SortKey> _sort;
	QLineEdit *_filter, *_preview;
	QLabel *_count, *_note;
	QTreeWidget* _list;
	QComboBox* _syntax;
	QPushButton* _insert = nullptr;
};

} // namespace

bool syntaxHelpers(QWidget* parent, const QStringList& extraTypes) { return HelpersWindow(parent, extraTypes).exec() == QDialog::Accepted; }

std::optional<PickedVariable> variables(const Connection& c, const VariableDictionary& dictionary, Script script, const QString& fileName)
{
	VariablesWindow w(c, dictionary, script, fileName);
	if (w.exec() != QDialog::Accepted)
		return std::nullopt;
	return w.picked;
}

} // namespace calc::ui
