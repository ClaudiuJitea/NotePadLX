// The Dimension Navigator. GPL v3, see CalcStudioEPM.cpp.

#include "Ui.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace calc::ui
{

class Navigator : public Window
{
public:
	Navigator(const Connection& c, const std::function<void(const QString&)>& insertText) : Window("DimensionNavigator", QStringLiteral("Dimension Navigator"), nullptr), _insertText(insertText)
	{
		setAttribute(Qt::WA_DeleteOnClose);
		auto* v = new QVBoxLayout(this);
		auto* top = new QHBoxLayout;
		const auto combo = [](const char* name) {
			auto* b = new QComboBox;
			b->setObjectName(QLatin1String(name));
			b->setMinimumWidth(140);
			return b;
		};
		top->addWidget(new QLabel(QStringLiteral("Cube:")));
		top->addWidget(_cube = combo("cube"));
		top->addWidget(new QLabel(QStringLiteral("Dimension:")));
		top->addWidget(_dimension = combo("dimension"));
		// as Planning reports it (read only), or chosen here for dimensions downloaded before that was kept; for the FIX( list
		top->addWidget(_dense = new QCheckBox);
		_dense->setObjectName(QStringLiteral("dense"));
		top->addWidget(new QLabel(QStringLiteral("Search:")));
		top->addWidget(_search = new QLineEdit, 1);
		_search->setObjectName(QStringLiteral("search"));
		top->addWidget(_aliases = new QCheckBox(QStringLiteral("Show aliases")));
		_aliases->setObjectName(QStringLiteral("aliases"));
		_aliases->setChecked(true);
		v->addLayout(top);

		auto* split = new QSplitter;
		_tree = new QTreeWidget;
		_tree->setObjectName(QStringLiteral("tree"));
		_tree->setHeaderHidden(true);
		_tree->setUniformRowHeights(true);
		_tree->setExpandsOnDoubleClick(false);
		split->addWidget(_tree);
		auto* right = new QSplitter(Qt::Vertical);
		_results = listView("results", { QStringLiteral("Member"), QStringLiteral("Alias"), QStringLiteral("Dimension"), QStringLiteral("Parent"), QStringLiteral("UDAs") }, { 150, 130, 90, 110, 110 });
		right->addWidget(_results);
		_details = new QPlainTextEdit;
		_details->setObjectName(QStringLiteral("details"));
		_details->setReadOnly(true);
		_details->setFont(monospace());
		right->addWidget(_details);
		split->addWidget(right);
		split->setSizes({ 400, 480 });
		right->setSizes({ 300, 240 });
		v->addWidget(split, 1);

		_status = wrapped(QString(), true);
		_status->setObjectName(QStringLiteral("status"));
		auto* bottom = new QHBoxLayout;
		bottom->addWidget(_status, 1);
		bottom->addWidget(_quotes = new QCheckBox(QStringLiteral("Insert with \"quotes\"")));
		_quotes->setObjectName(QStringLiteral("quotes"));
		_quotes->setChecked(true);
		bottom->addWidget(_insert = button(QStringLiteral("Insert"), [this] { insert(); }, "insert"));
		bottom->addWidget(_copy = button(QStringLiteral("Copy"), [this] {
			if (_selected.dimension)
				QApplication::clipboard()->setText(selectedName());
		}, "copy"));
		bottom->addWidget(button(QStringLiteral("Close"), [this] { close(); }, "close"));
		v->addLayout(bottom);

		_searchDelay.setSingleShot(true);
		_searchDelay.setInterval(300);
		QObject::connect(&_searchDelay, &QTimer::timeout, this, [this] { find(); });
		QObject::connect(_search, &QLineEdit::textChanged, &_searchDelay, qOverload<>(&QTimer::start));
		QObject::connect(_search, &QLineEdit::returnPressed, this, [this] { _searchDelay.stop(); find(); });
		QObject::connect(_cube, &QComboBox::currentIndexChanged, this, [this] { fillDimensions(); fillTree(); find(); showDensity(); });
		QObject::connect(_dimension, &QComboBox::currentIndexChanged, this, [this] { fillTree(); find(); showDensity(); });
		QObject::connect(_aliases, &QCheckBox::toggled, this, [this] { fillTree(); find(); });
		QObject::connect(_dense, &QCheckBox::clicked, this, [this](bool on) {
			try { density::setDense(_c.folder, *_md, cube(), dimension(), on); }
			catch (const std::exception& e) { _status->setText(QStringLiteral("Could not save dense / sparse: ") + messageOf(e)); }
			showDensity();
		});
		QObject::connect(_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* i) { loadChildren(i); });
		QObject::connect(_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* i) { select(refOf(i)); });
		QObject::connect(_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i) {
			if (refOf(i).named())
				insert();
			else
				i->setExpanded(!i->isExpanded());
		});
		QObject::connect(_results, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* i) {
			if (!i)
				return;
			const Ref r = _found[i->data(0, Qt::UserRole).toInt()];
			reveal(r);
			select(r);
		});
		QObject::connect(_results, &QTreeWidget::itemActivated, this, [this] { insert(); });
		initialSize(900, 600);
		showConnection(c);
	}

	QString folder() const { return _c.folder; }

	void showConnection(const Connection& c)
	{
		_c = c;
		clear();
		_md = EpmMetadata::load(c.folder);
		setWindowTitle(QStringLiteral("Dimension Navigator — ") + (blank(c.name) ? QStringLiteral("EPM Cloud") : c.name));
		{
			const QSignalBlocker block(_cube);
			_cube->clear();
			_cube->addItem(QStringLiteral("(all cubes)"));
			_cube->addItems(sortedCi(_md->cubes.keys()));
			_cube->setCurrentIndex(0);
		}
		fillDimensions();
		fillTree();
		find();
		showDensity();
		if (!_md->hasDimensions())
		{
			_status->setText(QStringLiteral("No dimensions downloaded for this connection. Tick \"Download dimensions and members on Pull\" in the Connections window, then Pull with "
				"\"update dimensions and members\" ticked."));
			return;
		}
		qint64 members = 0;
		bool flat = false;
		for (const auto& [name, d] : _md->byName)
		{
			members += d->members.size();
			flat = flat || (d->nodes.isEmpty() && !d->members.isEmpty());
		}
		_status->setText(QStringLiteral("%1 dimensions, %2 members, downloaded %3").arg(_md->byName.size()).arg(number(members), shortDate(_md->dimensionsPulled))
			+ (flat ? QStringLiteral(" — pull dimensions again to see the hierarchy") : QString()));
	}

private:
	struct Ref // a dimension or a member; flat: a member of a download without parents
	{
		Dimension dimension;
		const MemberNode* node = nullptr;
		QString flat;
		bool named() const { return node || !flat.isEmpty(); }
		QString name() const { return node ? node->name : !flat.isEmpty() ? flat : dimension ? dimension->name : QString(); }
	};
	static constexpr int maxResults = 1000;

	QString cube() const { return _cube->currentIndex() > 0 ? _cube->currentText() : QString(); }
	QString dimension() const { return _dimension->currentIndex() > 0 ? _dimension->currentText() : QString(); }

	Ref refOf(const QTreeWidgetItem* i) const { return i && i->data(0, Qt::UserRole).isValid() ? _refs[i->data(0, Qt::UserRole).toInt()] : Ref(); }
	QTreeWidgetItem* item(QTreeWidgetItem* parent, const QString& text, const Ref& r)
	{
		auto* i = new QTreeWidgetItem({ text });
		i->setData(0, Qt::UserRole, int(_refs.size()));
		_refs.append(r);
		if (parent)
			parent->addChild(i);
		else
			_tree->addTopLevelItem(i);
		return i;
	}

	static bool isShared(const Dimension& d, const MemberNode* n)
	{
		const auto positions = d->positionsOf(n->name);
		return positions.size() > 1 && positions[0] != n;
	}

	QList<Dimension> inScope() const
	{
		QStringList names = cube().isEmpty() ? _md->byName.keys() : _md->cubes.value(cube());
		if (!dimension().isEmpty())
			names.removeIf([this](const QString& n) { return !same(n, dimension()); });
		QList<Dimension> list;
		for (const QString& n : sortedCi(names))
			if (Dimension d = _md->get(cube(), n)) // a cube shows its own members; all cubes, the union
				list.append(d);
		return list;
	}

	void showDensity()
	{
		const Dimension d = cube().isEmpty() || dimension().isEmpty() ? nullptr : _md->get(cube(), dimension());
		_dense->setVisible(d && !density::isAttribute(d));
		if (!_dense->isVisibleTo(this))
			return;
		const bool fromEpm = density::fromEpm(*_md, cube(), dimension());
		_dense->setText(QStringLiteral("Dense in %1").arg(cube()) + (fromEpm ? QStringLiteral(" (from EPM)") : density::isChosen(_c.folder, cube()) ? QString() : QStringLiteral(" (default)")));
		_dense->setChecked(density::isDense(_c.folder, *_md, cube(), dimension()));
		_dense->setEnabled(!fromEpm);
	}

	void fillDimensions()
	{
		const QSignalBlocker block(_dimension);
		const QString keep = _dimension->currentText();
		_dimension->clear();
		_dimension->addItem(QStringLiteral("(all dimensions)"));
		_dimension->addItems(sortedCi(cube().isEmpty() ? _md->byName.keys() : _md->cubes.value(cube())));
		_dimension->setCurrentIndex(qMax(0, _dimension->findText(keep)));
	}

	void clear()
	{
		{
			const QSignalBlocker a(_tree), b(_results);
			_tree->clear();
			_results->clear();
		}
		_refs.clear();
		_found.clear();
		select({});
	}

	void fillTree()
	{
		{
			const QSignalBlocker block(_tree);
			_tree->clear();
			_refs.clear();
			const QList<Dimension> dims = inScope();
			for (const Dimension& d : dims)
			{
				QTreeWidgetItem* i = item(nullptr, QStringLiteral("%1  (%2, %3 members)").arg(d->name, d->dimType, number(d->members.size())), { d, nullptr, {} });
				QFont f = i->font(0);
				f.setBold(true);
				i->setFont(0, f);
				if (d->nodes.isEmpty() ? !d->members.isEmpty() : !d->childrenOf(d->name).isEmpty())
					i->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
			}
		}
		if (_tree->topLevelItemCount() == 1)
			_tree->topLevelItem(0)->setExpanded(true);
		select({}); // the selection was of the old tree, maybe another cube's copy
	}

	void loadChildren(QTreeWidgetItem* parent)
	{
		if (parent->childCount())
			return;
		const Ref r = refOf(parent);
		if (r.dimension->nodes.isEmpty())
		{
			// an old download without parents: a flat, sorted list
			for (const QString& m : sortedCi(r.dimension->members).mid(0, 5000))
				item(parent, m, { r.dimension, nullptr, m });
			return;
		}
		for (const MemberNode* n : r.dimension->childrenOf(r.name()))
		{
			const bool shared = isShared(r.dimension, n);
			QTreeWidgetItem* i = item(parent, n->name + (_aliases->isChecked() && !n->alias.isEmpty() ? QStringLiteral("  —  ") + n->alias : QString()) + (shared ? QStringLiteral("  (shared)") : QString()),
				{ r.dimension, n, {} });
			if (shared)
				i->setForeground(0, grayColor());
			else if (!r.dimension->childrenOf(n->name).isEmpty())
				i->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
		}
	}

	void reveal(const Ref& r)
	{
		if (!r.node)
			return;
		QTreeWidgetItem* at = nullptr;
		for (int i = 0; i < _tree->topLevelItemCount(); ++i)
			if (refOf(_tree->topLevelItem(i)).dimension == r.dimension)
				at = _tree->topLevelItem(i);
		const QStringList path = r.dimension->pathOf(*r.node);
		for (qsizetype p = 1; p < path.size() && at; ++p)
		{
			at->setExpanded(true);
			QTreeWidgetItem* next = nullptr;
			for (int i = 0; i < at->childCount(); ++i)
			{
				const Ref child = refOf(at->child(i));
				if (child.node == r.node)
				{
					next = at->child(i);
					break;
				}
				if (!next && same(child.name(), path[p]))
					next = at->child(i);
			}
			at = next;
		}
		if (at)
		{
			_tree->setCurrentItem(at);
			_tree->scrollToItem(at);
		}
	}

	static QString udas(const MemberNode* n)
	{
		for (const auto& [name, value] : n->fields)
			if (name == QLatin1String("udas"))
			{
				const QJsonDocument j = QJsonDocument::fromJson(value.toUtf8());
				if (!j.isArray())
					return value;
				QStringList l;
				for (const QJsonValue& u : j.array())
					l << u.toVariant().toString();
				return l.join(QStringLiteral(", "));
			}
		return {};
	}

	void find()
	{
		const QString q = _search->text().trimmed();
		const QSignalBlocker block(_results);
		_results->clear();
		_found.clear();
		if (q.isEmpty())
			return;
		bool more = false;
		const auto add = [&](const Ref& r, const QStringList& columns) {
			if (_found.size() == maxResults)
			{
				more = true;
				return false;
			}
			auto* i = new QTreeWidgetItem(_results, columns);
			i->setData(0, Qt::UserRole, int(_found.size()));
			_found.append(r);
			return true;
		};
		for (const Dimension& d : inScope())
		{
			if (d->nodes.isEmpty())
			{
				for (const QString& m : d->members)
					if (m.contains(q, Qt::CaseInsensitive) && !add({ d, nullptr, m }, { m, QString(), d->name, d->name, QString() }))
						break;
			}
			else
				for (const MemberNode& n : d->nodes)
				{
					if (isShared(d, &n))
						continue;
					const QString u = udas(&n);
					if ((n.name.contains(q, Qt::CaseInsensitive) || n.alias.contains(q, Qt::CaseInsensitive) || u.contains(q, Qt::CaseInsensitive) || same(n.id(), q)) // an id that was pasted
						&& !add({ d, &n, {} }, { n.name, n.alias, d->name, n.parent, u }))
						break;
				}
			if (more)
				break;
		}
		const int found = int(_found.size());
		_status->setText(found == 0 ? QStringLiteral("No member, alias, UDA or member ID matches \"%1\".").arg(q)
			: more ? QStringLiteral("More than %1 matches — showing the first %1. Type more to narrow it.").arg(maxResults)
			: QStringLiteral("%1 match%2 for \"%3\".").arg(found).arg(found == 1 ? QString() : QStringLiteral("es"), q));
	}

	void select(const Ref& r)
	{
		_selected = r;
		_insert->setEnabled(r.dimension != nullptr);
		_copy->setEnabled(r.dimension != nullptr);
		if (!r.dimension)
			return _details->clear();
		const DimensionInfo& d = *r.dimension;
		QStringList cubes;
		for (const auto& [name, dims] : _md->cubes)
			if (containsCi(dims, d.name))
				cubes << name;
		const auto names = [](const QList<const MemberNode*>& nodes, int max) {
			QStringList l;
			for (const MemberNode* n : nodes.mid(0, max))
				l << n->name;
			return l.join(QStringLiteral(", "));
		};
		QStringList s;
		const auto line = [&s](const char* label, const QString& value) { s << QString::fromLatin1(label).leftJustified(12) + value; };
		if (!r.named())
		{
			line("Dimension:", d.name);
			line("Type:", d.dimType);
			line("Members:", number(d.members.size()));
			line("Top level:", names(d.childrenOf(d.name), 20));
		}
		else
		{
			line("Member:", r.name());
			if (r.node && !r.node->alias.isEmpty())
				line("Alias:", r.node->alias);
			line("Dimension:", QStringLiteral("%1 (%2)").arg(d.name, d.dimType));
			if (r.node)
			{
				const auto kids = d.childrenOf(r.node->name);
				const auto positions = d.positionsOf(r.node->name);
				line("Parent:", r.node->parent);
				line("Path:", d.pathOf(*r.node).join(QStringLiteral(" › ")));
				line("Children:", QString::number(kids.size()) + (kids.isEmpty() ? QStringLiteral("  (level 0)") : QString()));
				if (!kids.isEmpty())
					line("", names(kids, 15) + (kids.size() > 15 ? QStringLiteral(", …") : QString()));
				if (positions.size() > 1)
				{
					QStringList parents;
					for (const MemberNode* p : positions)
						parents << p->parent;
					line("Shared:", QStringLiteral("under %1 parents — %2").arg(positions.size()).arg(parents.join(QStringLiteral(", "))));
				}
			}
		}
		line("In cubes:", sortedCi(cubes).join(QStringLiteral(", ")));
		s << QString();
		const Kvs& fields = r.node ? r.node->fields : d.fields;
		if (fields.isEmpty() || (r.named() && !r.node))
			line("From EPM:", QStringLiteral("pull dimensions and members again to see the member's ID and properties"));
		else
		{
			s << QStringLiteral("From EPM:");
			qsizetype width = 0;
			for (const Kv& f : fields)
				width = qMax(width, f.first.size());
			width = qMin<qsizetype>(28, width);
			for (const Kv& f : fields)
				s << QStringLiteral("  %1  %2").arg(f.first.leftJustified(width), lf(f.second).replace(QLatin1Char('\n'), QLatin1Char('\n') + QString(width + 4, QLatin1Char(' '))));
		}
		_details->setPlainText(s.join(QLatin1Char('\n')));
	}

	QString selectedName() const { return _selected.name(); }

	void insert()
	{
		if (_selected.dimension && _insertText)
			_insertText(_quotes->isChecked() ? QStringLiteral("\"%1\"").arg(selectedName()) : selectedName());
	}

	std::function<void(const QString&)> _insertText;
	Connection _c;
	std::shared_ptr<const EpmMetadata> _md = EpmMetadata::load({});
	QComboBox *_cube, *_dimension;
	QCheckBox *_dense, *_aliases, *_quotes;
	QLineEdit* _search;
	QTreeWidget *_tree, *_results;
	QPlainTextEdit* _details;
	QLabel* _status;
	QPushButton *_insert, *_copy;
	QTimer _searchDelay;
	QList<Ref> _refs, _found;
	Ref _selected;
};

namespace { QPointer<Navigator> navigator; }

void openNavigator(const Connection& c, const std::function<void(const QString&)>& insert)
{
	if (navigator)
		navigator->showConnection(c); // the tab's connection may have changed
	else
		navigator = new Navigator(c, insert);
	navigator->show();
	navigator->raise();
	navigator->activateWindow();
}

void navigatorFollows(const Connection& c)
{
	if (navigator && !config::sameFolder(c.folder, navigator->folder()))
		navigator->showConnection(c);
}

void closeNavigator() { delete navigator.data(); }

} // namespace calc::ui
