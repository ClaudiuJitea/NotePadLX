// The Configure window. GPL v3, see CalcStudioEPM.cpp.

#include "Ui.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "NplxPluginKit.h"
#include "NplxTheme.h"

namespace calc::ui
{

namespace
{

const QStringList severities { QStringLiteral("error"), QStringLiteral("warning"), QStringLiteral("off") };

QTableWidgetItem* cell(const QString& text, bool editable = true)
{
	auto* i = new QTableWidgetItem(text);
	if (!editable)
	{
		i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
		i->setToolTip(text);
	}
	return i;
}

QString textOf(const QTableWidget* g, int row, int column) { return g->item(row, column) ? g->item(row, column)->text().trimmed() : QString(); }

void severityCell(QTableWidget* g, int row, const QString& severity)
{
	auto* b = new QComboBox;
	b->addItems(severities);
	b->setCurrentIndex(qMax(0, severities.contains(severity.trimmed().toLower()) ? int(severities.indexOf(severity.trimmed().toLower())) : 1));
	g->setCellWidget(row, 2, b);
}
QString severityOf(const QTableWidget* g, int row)
{
	const auto* b = static_cast<const QComboBox*>(g->cellWidget(row, 2));
	return b ? b->currentText() : QStringLiteral("warning");
}

void fillRules(QTableWidget* g, const CiMap<QString>& rules, const Kvs& descriptions)
{
	g->setRowCount(0);
	for (const QString& id : sortedCi(rules.keys()))
	{
		QString description;
		for (const Kv& d : descriptions)
			if (same(d.first, id))
				description = d.second;
		const int row = g->rowCount();
		g->insertRow(row);
		g->setItem(row, 0, cell(id, false));
		g->setItem(row, 1, cell(description, false));
		severityCell(g, row, rules.value(id));
	}
}
CiMap<QString> readRules(const QTableWidget* g)
{
	CiMap<QString> r;
	for (int row = 0; row < g->rowCount(); ++row)
		r[textOf(g, row, 0)] = severityOf(g, row);
	return r;
}

QStringList linesOf(const QPlainTextEdit* t)
{
	QStringList l;
	for (const QString& s : t->toPlainText().split(QLatin1Char('\n')))
		if (!blank(s))
			l << s.trimmed();
	return distinctCi(l);
}
QStringList upper(QStringList l)
{
	for (QString& s : l)
		s = s.toUpper();
	return l;
}

QByteArray fingerprint(const CalcCatalog& c) // of what the language is generated from
{
	return (calcLanguage::build(c, false) + calcLanguage::build(c, true)).toUtf8();
}

class SettingsWindow : public Window
{
public:
	SettingsWindow(const QString& settingsDir, const std::function<void(const QString&)>& open, const Log& log)
		: Window("Settings", QStringLiteral("CalcStudio for Oracle EPM — Configure"), nullptr), _settingsDir(settingsDir), _open(open), _log(log)
	{
		auto* v = new QVBoxLayout(this);
		auto* tabs = new QTabWidget;
		tabs->setObjectName(QStringLiteral("pages"));
		tabs->addTab(generalPage(), QStringLiteral("General"));
		tabs->addTab(connectionsPage(), QStringLiteral("Connections"));
		tabs->addTab(languagePage(), QStringLiteral("Calc Script language"));
		tabs->addTab(calcPage(), QStringLiteral("Calc Script validation"));
		tabs->addTab(groovyPage(), QStringLiteral("Groovy validation"));
		tabs->addTab(helpersPage(), QStringLiteral("Syntax helpers"));
		v->addWidget(tabs, 1);
		QPushButton* save = button(QStringLiteral("Save"), [this] {
			if (saveAll())
				accept();
		}, "ok");
		save->setDefault(true);
		auto* row = new QHBoxLayout;
		row->addWidget(wrapped(QStringLiteral("Save writes the options and both validation files. Buttons inside a page act straight away."), true), 1);
		row->addWidget(save);
		row->addWidget(button(QStringLiteral("Close"), [this] { reject(); }, "cancel"));
		v->addLayout(row);
		loadAll();
		initialSize(880, 600);
	}

private:
	struct Page { QWidget* widget; QVBoxLayout* layout; };
	static Page page()
	{
		auto* w = new QWidget;
		return { w, new QVBoxLayout(w) };
	}
	static QCheckBox* option(const char* name, const QString& text)
	{
		auto* c = new QCheckBox(text);
		c->setObjectName(QLatin1String(name));
		return c;
	}
	static QPlainTextEdit* words(const char* name)
	{
		auto* t = new QPlainTextEdit;
		t->setObjectName(QLatin1String(name));
		t->setFont(monospace());
		t->setLineWrapMode(QPlainTextEdit::NoWrap);
		return t;
	}
	bool confirm(const QString& text) { return ask(this, windowTitle(), text); }
	void failed(const QString& text) { error(this, windowTitle(), text); }
	void act(const std::function<void()>& fn)
	{
		try { fn(); }
		catch (const std::exception& e) { failed(messageOf(e)); }
	}
	void openFolder(const QString& folder)
	{
		act([&] {
			makeDir(folder);
			nplx::openUrl(folder.toStdString());
		});
	}
	void openFile(const QString& path)
	{
		if (!isFile(path))
			return failed(QStringLiteral("The file does not exist yet: ") + path);
		if (confirm(QStringLiteral("Open the file in NotePadLX and close this window?\n\nUnsaved changes here are discarded.")))
		{
			_open(path);
			reject();
		}
	}
	// a grid with buttons for its rows (instead of WinForms' empty last row)
	QWidget* editable(QTableWidget* g, bool severity = false)
	{
		Page p = page();
		p.layout->setContentsMargins(0, 0, 0, 0);
		p.layout->addWidget(g, 1);
		p.layout->addLayout(buttonRow({}, { button(QStringLiteral("Add row"), [g, severity] {
				const int row = g->rowCount();
				g->insertRow(row);
				if (severity)
					severityCell(g, row, QStringLiteral("warning"));
				g->setCurrentCell(row, 0);
				g->scrollToBottom();
			}, "addRow"),
			button(QStringLiteral("Remove row"), [g] {
				if (g->currentRow() >= 0)
					g->removeRow(g->currentRow());
			}, "removeRow") }));
		return p.widget;
	}
	static QTableWidget* rulesGrid(const char* name) { return grid(name, { QStringLiteral("Rule"), QStringLiteral("What it checks"), QStringLiteral("Severity") }, { 28, 70, 15 }); }

	// ---- general

	QWidget* generalPage()
	{
		Page p = page();
		p.layout->addWidget(heading(QStringLiteral("Settings files")));
		auto* files = new QHBoxLayout;
		files->addWidget(wrapped(QStringLiteral("All plugin settings are in ") + config::dir(), true), 1);
		files->addWidget(button(QStringLiteral("Open settings folder"), [this] { openFolder(config::dir()); }));
		p.layout->addLayout(files);
		p.layout->addWidget(heading(QStringLiteral("Autocomplete")));
		p.layout->addWidget(_autoCalc = option("autoCalc", QStringLiteral("Calc Script (.csc): @ lists functions, SET lists SET options, { lists runtime prompts")));
		p.layout->addWidget(_autoGroovy = option("autoGroovy", QStringLiteral("Groovy rules: after a dot, the EPM methods of that object's type, then all others; rtps. lists prompts")));
		// NPLX: no "Updates": Plugins Admin updates the port
		p.layout->addWidget(heading(QStringLiteral("Data CalcStudio remembers")));
		auto* g = new QGridLayout;
		g->setColumnStretch(0, 1);
		const auto row = [&](const char* name, const QString& text, std::function<void()> action) {
			const int r = g->rowCount();
			QLabel* l = wrapped(QString());
			g->addWidget(l, r, 0);
			g->addWidget(button(text, [this, action = std::move(action)] {
				act(action);
				refreshGeneral();
			}, name), r, 1);
			return l;
		};
		_prompts = row("forgetValues", QStringLiteral("Forget values"), [this] {
			if (confirm(QStringLiteral("Forget the runtime prompt values remembered for every connection?")))
				promptValues::clear();
		});
		_sorts = row("resetSorting", QStringLiteral("Reset sorting"), [this] {
			if (confirm(QStringLiteral("Reset the Variables window sorting of every connection to the default?")))
				variablesView::clear();
		});
		_pending = row("clearReminders", QStringLiteral("Clear reminders"), [this] {
			if (confirm(QStringLiteral("Clear every \"Planning may run an older version\" reminder?\n\nOnly do this when those rules have been deployed to Planning from Calculation Manager.")))
				planningPending::clear();
		});
		_sizes = row("resetSizes", QStringLiteral("Reset sizes"), [] {
			UiState s = UiState::load();
			s.windowSizes.clear();
			s.save();
		});
		_notice = row("showNotice", QStringLiteral("Show it again"), [] {
			UiState s = UiState::load();
			s.noticeDismissed = false;
			s.noticeCount = 0;
			s.save();
		});
		p.layout->addLayout(g);
		p.layout->addStretch(1);
		return p.widget;
	}
	void refreshGeneral()
	{
		const UiState s = UiState::load();
		_prompts->setText(QStringLiteral("Runtime prompt values entered before an execution: %1 remembered").arg(promptValues::count()));
		_sorts->setText(QStringLiteral("Variables window sort order: remembered for %1 connection(s)").arg(variablesView::count()));
		_pending->setText(QStringLiteral("Rules deployed to Calculation Manager only (Execute warns about them): %1").arg(planningPending::count()));
		_sizes->setText(QStringLiteral("Dialog sizes you changed: %1 remembered").arg(s.windowSizes.size()));
		_notice->setText(s.noticeDismissed ? QStringLiteral("Local Syntax Validation notice: hidden (\"Don't show me again\")")
			: QStringLiteral("Local Syntax Validation notice: shown %1 time(s)").arg(s.noticeCount));
	}

	// ---- connections

	QWidget* connectionsPage()
	{
		Page p = page();
		p.layout->addWidget(wrapped(QStringLiteral("Connections are stored in connections.json, passwords encrypted for your account."), true));
		_connections = listView("connections", { QStringLiteral("Name"), QStringLiteral("Service URL"), QStringLiteral("Application"), QStringLiteral("Username"), QStringLiteral("Password"),
			QStringLiteral("Default deploy"), QStringLiteral("Local folder") }, { 130, 240, 90, 160, 80, 110, 200 });
		const auto edit = [this] {
			ui::connections(this);
			refreshConnections();
		};
		QObject::connect(_connections, &QTreeWidget::itemDoubleClicked, this, edit);
		p.layout->addWidget(_connections, 1);
		p.layout->addLayout(buttonRow({}, { button(QStringLiteral("Edit connections…"), edit, "editConnections") }));
		return p.widget;
	}
	void refreshConnections()
	{
		_connections->clear();
		const auto active = config::active();
		for (const Connection& c : config::all())
			new QTreeWidgetItem(_connections, { c.name + (active && config::sameFolder(active->folder, c.folder) ? QStringLiteral("  (active)") : QString()), c.serviceUrl, c.application, c.username,
				credentials::isSaved(c) ? QStringLiteral("saved") : QStringLiteral("asked"), deployMethodShort(c.deployMethod), c.folder });
	}

	// ---- the user defined language

	QWidget* languagePage()
	{
		Page p = page();
		p.layout->addWidget(heading(calcLanguage::name));
		p.layout->addWidget(wrapped(QStringLiteral("A user defined language for .csc files, generated from the Calc Script validation catalog: functions, commands, SET options, member names, runtime prompts, "
			"comments and FIX / IF / LOOP folding, with a dark mode version NotePadLX picks automatically."), true));
		p.layout->addWidget(_installLanguage = option("installLanguage", QStringLiteral("Install the language when NotePadLX starts, if it is missing")));
		p.layout->addWidget(wrapped(QStringLiteral("Untick to keep your own .csc language: CalcStudio then never writes the language files."), true));
		p.layout->addWidget(_comments = option("comments", QStringLiteral("Handle Ctrl+K / Ctrl+Shift+K / Ctrl+Shift+Q (comment / uncomment) for .csc files")));
		p.layout->addWidget(wrapped(QStringLiteral("The language defines /* */ as a delimiter (it keeps folding correct), so NotePadLX has no comment markers for it; CalcStudio applies them instead."), true));
		p.layout->addWidget(_languageStatus = wrapped(QString()));
		p.layout->addWidget(_otherLanguages = wrapped(QString()));
		_otherLanguages->setStyleSheet(nplx::textColorSheet(warningColor()));
		p.layout->addLayout(buttonRow({}, { button(QStringLiteral("Reinstall now (overwrite)"), [this] {
				if (!confirm(QStringLiteral("Write '%1' again from the current catalog?\n\nThis replaces the language files, including changes made to them in the User Defined Language dialog. "
						"Restart NotePadLX afterwards.").arg(calcLanguage::name)))
					return;
				act([this] { calcLanguage::reinstall(_settingsDir, _log); });
				refreshLanguage();
			}, "reinstall"),
			button(QStringLiteral("Remove"), [this] {
				if (!confirm(QStringLiteral("Delete the '%1' language files?\n\nUntick \"Install the language when NotePadLX starts\" as well, or it is installed again at the next start. "
						"Restart NotePadLX afterwards.").arg(calcLanguage::name)))
					return;
				act([this] { calcLanguage::remove(_settingsDir, _log); });
				refreshLanguage();
			}, "removeLanguage"),
			button(QStringLiteral("Open folder"), [this] { openFolder(join(_settingsDir, QStringLiteral("userDefineLangs"))); }) }));
		p.layout->addStretch(1);
		return p.widget;
	}
	void refreshLanguage()
	{
		const calcLanguage::Files f = calcLanguage::files(_settingsDir);
		_languageStatus->setText(QStringLiteral("Status: %1\nFolder: %2\nNotePadLX reads user languages when it starts: restart it after a change here.")
			.arg(f.lightExists && f.darkExists ? QStringLiteral("installed (light and dark mode)") : f.lightExists ? QStringLiteral("installed (light only — dark mode file missing)")
				: f.darkExists ? QStringLiteral("installed (dark only — light mode file missing)") : QStringLiteral("not installed"), dirOf(f.light)));
		QStringList others = calcLanguage::othersForCsc(_settingsDir);
		for (QString& o : others)
			o = QStringLiteral("'%1'").arg(o);
		_otherLanguages->setVisible(!others.isEmpty());
		_otherLanguages->setText(QStringLiteral("Also set for .csc files: %1. Remove \"csc\" from their extension (Language › User Defined Language › Define your language…) so NotePadLX uses %2, "
			"or untick the install option above to keep yours.").arg(others.join(QStringLiteral(", ")), calcLanguage::name));
	}

	// ---- calc script

	QWidget* calcPage()
	{
		Page p = page();
		auto* tabs = new QTabWidget;
		tabs->addTab(_calcRules = rulesGrid("calcRules"), QStringLiteral("Rules"));

		Page f = page();
		auto* top = new QHBoxLayout;
		top->addWidget(new QLabel(QStringLiteral("Filter:")));
		_functionFilter = new QLineEdit;
		_functionFilter->setObjectName(QStringLiteral("functionFilter"));
		top->addWidget(_functionFilter);
		top->addWidget(wrapped(QStringLiteral("Min / Max = number of parameters; Max -1 = any number."), true), 1);
		f.layout->addLayout(top);
		_functions = grid("functions", { QStringLiteral("Name"), QStringLiteral("Min"), QStringLiteral("Max"), QStringLiteral("Syntax"), QStringLiteral("Source") }, { 22, 6, 6, 60, 16 });
		f.layout->addWidget(editable(_functions), 1);
		QObject::connect(_functionFilter, &QLineEdit::textChanged, this, [this] { filterFunctions(); });
		tabs->addTab(f.widget, QStringLiteral("Functions"));

		Page b = page();
		b.layout->addWidget(wrapped(QStringLiteral("Commands that open a block. Middle words are separated by spaces (ELSEIF ELSE). They also drive folding in the Calc Script language (Reinstall it after "
			"changing them)."), true));
		_blocks = grid("blocks", { QStringLiteral("Opens with"), QStringLiteral("Middle words"), QStringLiteral("Closes with"), QStringLiteral("Only inside a member block") }, { 25, 30, 25, 20 });
		b.layout->addWidget(editable(_blocks), 1);
		tabs->addTab(b.widget, QStringLiteral("Blocks"));

		auto* w = new QWidget;
		auto* g = new QGridLayout(w);
		g->addWidget(wrapped(QStringLiteral("Commands (one per line)"), true), 0, 0);
		g->addWidget(wrapped(QStringLiteral("SET options (one per line)"), true), 0, 1);
		g->addWidget(wrapped(QStringLiteral("Constants: @-names used as values"), true), 0, 2);
		g->addWidget(_commands = words("commands"), 1, 0);
		g->addWidget(_setOptions = words("setOptions"), 1, 1);
		g->addWidget(_constants = words("constants"), 1, 2);
		g->setRowStretch(1, 1);
		tabs->addTab(w, QStringLiteral("Commands and SET options"));

		p.layout->addWidget(tabs, 1);
		p.layout->addLayout(buttonRow({}, { button(QStringLiteral("Restore defaults"), [this] {
				if (confirm(QStringLiteral("Replace the Calc Script rules, functions, blocks and words with the defaults? (Written when you click Save.)")))
					show(CalcCatalog::defaults());
			}, "calcDefaults"),
			button(QStringLiteral("Open file in NotePadLX"), [this] { openFile(CalcCatalog::path()); }) }));
		return p.widget;
	}
	void filterFunctions()
	{
		const QString f = _functionFilter->text().trimmed();
		for (int r = 0; r < _functions->rowCount(); ++r)
			_functions->setRowHidden(r, !f.isEmpty() && !textOf(_functions, r, 0).contains(f, Qt::CaseInsensitive) && !textOf(_functions, r, 3).contains(f, Qt::CaseInsensitive)
				&& !textOf(_functions, r, 4).contains(f, Qt::CaseInsensitive));
	}
	void show(const CalcCatalog& c)
	{
		fillRules(_calcRules, c.rules, CalcCatalog::ruleDescriptions());
		QList<CalcFunction> functions = c.functions;
		std::stable_sort(functions.begin(), functions.end(), [](const CalcFunction& a, const CalcFunction& b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
		_functions->setRowCount(int(functions.size()));
		for (int r = 0; r < functions.size(); ++r)
		{
			const CalcFunction& f = functions[r];
			const QStringList cells { f.name, QString::number(f.minArgs), QString::number(f.maxArgs), f.syntax, f.source };
			for (int i = 0; i < cells.size(); ++i)
				_functions->setItem(r, i, cell(cells[i]));
		}
		filterFunctions();
		_blocks->setRowCount(int(c.blocks.size()));
		for (int r = 0; r < c.blocks.size(); ++r)
		{
			const CalcBlock& b = c.blocks[r];
			_blocks->setItem(r, 0, cell(b.open));
			_blocks->setItem(r, 1, cell(b.middle.join(QLatin1Char(' '))));
			_blocks->setItem(r, 2, cell(b.close));
			QTableWidgetItem* only = cell(QString());
			only->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
			only->setCheckState(b.requiresMemberBlock ? Qt::Checked : Qt::Unchecked);
			_blocks->setItem(r, 3, only);
		}
		_commands->setPlainText(c.commands.join(QLatin1Char('\n')));
		_setOptions->setPlainText(distinctCi(c.setOptions).join(QLatin1Char('\n')));
		_constants->setPlainText(c.constants.join(QLatin1Char('\n')));
	}
	std::optional<CalcCatalog> readCatalog(QString& problem) const
	{
		CalcCatalog c;
		CiSet seen;
		for (int r = 0; r < _functions->rowCount(); ++r)
		{
			QString name = textOf(_functions, r, 0);
			if (name.isEmpty())
				continue;
			if (!name.startsWith(QLatin1Char('@')))
				name.prepend(QLatin1Char('@'));
			bool okMin = false, okMax = false;
			const int min = textOf(_functions, r, 1).toInt(&okMin), max = textOf(_functions, r, 2).toInt(&okMax);
			if (!okMin || !okMax || min < 0 || (max != -1 && max < min))
			{
				problem = QStringLiteral("Function %1: Min must be 0 or more, and Max must be -1 (any number) or at least Min.").arg(name);
				return std::nullopt;
			}
			if (!seen.add(name))
			{
				problem = QStringLiteral("Function %1 is listed twice.").arg(name);
				return std::nullopt;
			}
			const QString source = textOf(_functions, r, 4);
			c.functions.append({ name, min, max, textOf(_functions, r, 3), source.isEmpty() ? QStringLiteral("custom") : source });
		}
		for (int r = 0; r < _blocks->rowCount(); ++r)
		{
			CalcBlock b;
			b.open = textOf(_blocks, r, 0).toUpper();
			b.close = textOf(_blocks, r, 2).toUpper();
			if (b.open.isEmpty() && b.close.isEmpty())
				continue;
			if (b.open.isEmpty() || b.close.isEmpty())
			{
				problem = QStringLiteral("Every block needs the word that opens it and the word that closes it.");
				return std::nullopt;
			}
			b.middle = textOf(_blocks, r, 1).toUpper().split(QRegularExpression(QStringLiteral("[ ,]+")), Qt::SkipEmptyParts);
			b.requiresMemberBlock = _blocks->item(r, 3) && _blocks->item(r, 3)->checkState() == Qt::Checked;
			c.blocks.append(b);
		}
		c.rules = readRules(_calcRules);
		c.commands = upper(linesOf(_commands));
		c.setOptions = upper(linesOf(_setOptions));
		c.constants = upper(linesOf(_constants));
		return c;
	}

	// ---- groovy

	QWidget* groovyPage()
	{
		Page p = page();
		auto* tabs = new QTabWidget;
		tabs->addTab(_groovyRules = rulesGrid("groovyRules"), QStringLiteral("Rules"));
		auto* w = new QWidget;
		auto* g = new QGridLayout(w);
		g->addWidget(wrapped(QStringLiteral("Names that exist without a declaration (one per line)"), true), 0, 0);
		g->addWidget(wrapped(QStringLiteral("Functions callable without a receiver (one per line)"), true), 0, 1);
		g->addWidget(wrapped(QStringLiteral("Known API members missing from Oracle's reference: Type.member or *.member"), true), 0, 2);
		g->addWidget(_globals = words("globals"), 1, 0);
		g->addWidget(_groovyFunctions = words("groovyFunctions"), 1, 1);
		g->addWidget(_knownApi = words("knownApi"), 1, 2);
		g->setRowStretch(1, 1);
		tabs->addTab(w, QStringLiteral("Known names"));
		Page r = page();
		r.layout->addWidget(wrapped(QStringLiteral("Regular expressions matched against code (not strings or comments), with the message shown."), true));
		_restricted = grid("restricted", { QStringLiteral("Pattern (regex)"), QStringLiteral("Message"), QStringLiteral("Severity") }, { 35, 60, 15 });
		r.layout->addWidget(editable(_restricted, true), 1);
		tabs->addTab(r.widget, QStringLiteral("Restricted code"));
		p.layout->addWidget(tabs, 1);
		p.layout->addLayout(buttonRow({}, { button(QStringLiteral("Restore defaults"), [this] {
				if (confirm(QStringLiteral("Replace the Groovy rules, known names and restricted code with the defaults? (Written when you click Save.)")))
					show(GroovyRules::defaults());
			}, "groovyDefaults"),
			button(QStringLiteral("Open file in NotePadLX"), [this] { openFile(GroovyRules::path()); }) }));
		return p.widget;
	}
	void show(const GroovyRules& g)
	{
		fillRules(_groovyRules, g.rules, GroovyRules::ruleDescriptions());
		_globals->setPlainText(g.knownGlobals.join(QLatin1Char('\n')));
		_groovyFunctions->setPlainText(g.knownFunctions.join(QLatin1Char('\n')));
		_knownApi->setPlainText(g.knownApiMembers.join(QLatin1Char('\n')));
		_restricted->setRowCount(0);
		for (const RestrictedPattern& p : g.restricted)
		{
			const int row = _restricted->rowCount();
			_restricted->insertRow(row);
			_restricted->setItem(row, 0, cell(p.pattern));
			_restricted->setItem(row, 1, cell(p.message));
			severityCell(_restricted, row, p.severity);
		}
	}

	// ---- syntax helpers

	QWidget* helpersPage()
	{
		Page p = page();
		p.layout->addWidget(wrapped(QStringLiteral("How the Variables window inserts a variable into a Groovy rule. {name} is the variable name."), true));
		_helpers = listView("helpers", { QStringLiteral("Helper"), QStringLiteral("Default template"), QStringLiteral("Type-specific templates") }, { 160, 260, 380 });
		const auto edit = [this] {
			syntaxHelpers(this); // saves by itself
			refreshHelpers();
		};
		QObject::connect(_helpers, &QTreeWidget::itemDoubleClicked, this, edit);
		p.layout->addWidget(_helpers, 1);
		p.layout->addLayout(buttonRow({}, { button(QStringLiteral("Edit syntax helpers…"), edit, "editHelpers") }));
		return p.widget;
	}
	void refreshHelpers()
	{
		_helpers->clear();
		for (const SyntaxHelper& h : SyntaxHelper::load())
		{
			QStringList types;
			for (const auto& [type, text] : h.typeTemplates)
				types << type + QStringLiteral(": ") + text;
			new QTreeWidgetItem(_helpers, { h.name, h.text, types.join(QStringLiteral(",  ")) });
		}
	}

	// ---- load and save

	void loadAll()
	{
		_settings = PluginSettings::load();
		_installLanguage->setChecked(_settings.installCalcScriptLanguage);
		_comments->setChecked(_settings.handleCalcScriptComments);
		_autoCalc->setChecked(_settings.autoCompleteCalcScript);
		_autoGroovy->setChecked(_settings.autoCompleteGroovy);
		show(CalcCatalog::load());
		QString unused;
		if (const auto c = readCatalog(unused))
			_catalogAtLoad = fingerprint(*c);
		_groovy = GroovyRules::load();
		show(_groovy);
		refreshGeneral();
		refreshConnections();
		refreshLanguage();
		refreshHelpers();
	}

	bool saveAll()
	{
		for (QTableWidget* g : { _functions, _blocks, _restricted }) // ends an open cell editor
			g->setCurrentCell(-1, -1);
		QString problem;
		const auto catalog = readCatalog(problem);
		if (!catalog)
		{
			warn(this, windowTitle(), problem);
			return false;
		}
		GroovyRules groovy = _groovy;
		groovy.rules = readRules(_groovyRules);
		groovy.knownGlobals = linesOf(_globals);
		groovy.knownFunctions = linesOf(_groovyFunctions);
		groovy.knownApiMembers = linesOf(_knownApi);
		groovy.restricted.clear();
		for (int r = 0; r < _restricted->rowCount(); ++r)
		{
			const QString pattern = textOf(_restricted, r, 0);
			if (pattern.isEmpty())
				continue;
			const QRegularExpression re(pattern);
			if (!re.isValid())
			{
				warn(this, windowTitle(), QStringLiteral("Restricted pattern %1 is not a valid regular expression:\n%2").arg(pattern, re.errorString()));
				return false;
			}
			groovy.restricted.append({ pattern, textOf(_restricted, r, 1), severityOf(_restricted, r) });
		}
		_settings.installCalcScriptLanguage = _installLanguage->isChecked();
		_settings.handleCalcScriptComments = _comments->isChecked();
		_settings.autoCompleteCalcScript = _autoCalc->isChecked();
		_settings.autoCompleteGroovy = _autoGroovy->isChecked();
		try
		{
			catalog->save();
			groovy.save();
			_settings.save();
			PluginSettings::current() = _settings;
		}
		catch (const std::exception& e)
		{
			warn(this, windowTitle(), QStringLiteral("Could not save: ") + messageOf(e));
			return false;
		}
		say(_log, QStringLiteral("Configure: settings saved"));
		// the language is generated from the catalog
		const calcLanguage::Files files = calcLanguage::files(_settingsDir);
		if (fingerprint(*catalog) != _catalogAtLoad && (files.lightExists || files.darkExists)
			&& confirm(QStringLiteral("The Calc Script catalog changed. Update the '%1' language with it?\n\nThis rewrites the language files (replacing changes made in the User Defined Language dialog). "
				"Restart NotePadLX to see the result.").arg(calcLanguage::name)))
			act([this] { calcLanguage::reinstall(_settingsDir, _log); });
		return true;
	}

	QString _settingsDir;
	std::function<void(const QString&)> _open;
	Log _log;
	PluginSettings _settings;
	GroovyRules _groovy;
	QByteArray _catalogAtLoad;
	QCheckBox *_autoCalc, *_autoGroovy, *_installLanguage, *_comments;
	QLabel *_prompts, *_sorts, *_pending, *_sizes, *_notice, *_languageStatus, *_otherLanguages;
	QTreeWidget *_connections, *_helpers;
	QTableWidget *_calcRules, *_functions, *_blocks, *_groovyRules, *_restricted;
	QLineEdit* _functionFilter;
	QPlainTextEdit *_commands, *_setOptions, *_constants, *_globals, *_groovyFunctions, *_knownApi;
};

} // namespace

void settings(const QString& nppSettingsDir, const std::function<void(const QString&)>& openInNpp, const Log& log) { SettingsWindow(nppSettingsDir, openInNpp, log).exec(); }

} // namespace calc::ui
