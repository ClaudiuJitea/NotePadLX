// The small dialogs of CalcStudio. GPL v3, see CalcStudioEPM.cpp.

#include "Ui.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QStyle>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <atomic>
#include <list>
#include <thread>

#include "NplxPluginKit.h"
#include "NplxTheme.h"

namespace calc
{

// ---- threads

namespace tasks
{
namespace
{
struct Worker { std::thread thread; std::shared_ptr<std::atomic_bool> done; };
std::list<Worker>& workers()
{
	static std::list<Worker> w;
	return w;
}
} // namespace

void run(std::function<void()> work)
{
	workers().remove_if([](Worker& w) {
		if (!*w.done)
			return false;
		w.thread.join();
		return true;
	});
	auto done = std::make_shared<std::atomic_bool>(false);
	workers().push_back({ std::thread([work = std::move(work), done] { work(); *done = true; }), done });
}

void inGui(std::function<void()> fn)
{
	QMetaObject::invokeMethod(qApp, [fn = std::move(fn)] { fn(); }, Qt::QueuedConnection);
}

void stop()
{
	cancelNetwork(true);
	for (Worker& w : workers())
		w.thread.join();
	workers().clear();
}

bool wait(std::function<void()> work, int milliseconds)
{
	struct State { std::exception_ptr error; bool finished = false; QEventLoop* loop = nullptr; };
	auto state = std::make_shared<State>(); // the fields are only used in the GUI thread
	QApplication::setOverrideCursor(Qt::WaitCursor);
	run([work = std::move(work), state] {
		std::exception_ptr error;
		try { work(); }
		catch (...) { error = std::current_exception(); }
		inGui([state, error] {
			state->error = error;
			state->finished = true;
			if (state->loop)
				state->loop->quit();
		});
	});
	QEventLoop loop;
	state->loop = &loop;
	QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
	if (!state->finished)
		loop.exec(QEventLoop::ExcludeUserInputEvents);
	state->loop = nullptr;
	QApplication::restoreOverrideCursor();
	if (state->error)
		std::rethrow_exception(state->error);
	return state->finished;
}
} // namespace tasks

namespace ui
{

// ---- helpers

QWidget* mainWindow() { return static_cast<QWidget*>(nplx::host().data()._nppHandle); }
QWidget* parentOr(QWidget* parent) { return parent ? parent : mainWindow(); }
QColor grayColor() { return nplx::darkTheme() ? QColor(0x9a, 0x9a, 0x9a) : QColor(0x6a, 0x6a, 0x6a); }
QColor warningColor() { return nplx::darkTheme() ? QColor(0xff, 0xb4, 0x54) : QColor(0xb3, 0x5c, 0x00); }
QString plural(int n, const QString& word) { return QStringLiteral("%1 %2%3").arg(n).arg(word, n == 1 ? QString() : QStringLiteral("s")); }
QString number(qint64 n) { return QLocale(QLocale::English).toString(n); }
QString shortDate(const QDateTime& d) { return QLocale().toString(d.toLocalTime(), QLocale::ShortFormat); }

QFont monospace()
{
	QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	f.setPointSizeF(QApplication::font().pointSizeF());
	return f;
}

QLabel* wrapped(const QString& text, bool gray)
{
	auto* l = new QLabel(text);
	l->setTextFormat(Qt::PlainText);
	l->setWordWrap(true);
	if (gray)
		l->setStyleSheet(nplx::textColorSheet(grayColor()));
	return l;
}

QLabel* heading(const QString& text)
{
	auto* l = new QLabel(text);
	l->setTextFormat(Qt::PlainText);
	QFont f = l->font();
	f.setBold(true);
	l->setFont(f);
	return l;
}

QPushButton* button(const QString& text, std::function<void()> clicked, const char* name)
{
	auto* b = new QPushButton(text);
	b->setAutoDefault(false);
	if (name)
		b->setObjectName(QLatin1String(name));
	if (clicked)
		QObject::connect(b, &QPushButton::clicked, b, [clicked = std::move(clicked)] { clicked(); });
	return b;
}

QHBoxLayout* buttonRow(const QList<QPushButton*>& right, const QList<QWidget*>& left)
{
	auto* row = new QHBoxLayout;
	for (QWidget* w : left)
		row->addWidget(w);
	row->addStretch(1);
	for (QPushButton* b : right)
		row->addWidget(b);
	return row;
}

QTreeWidget* listView(const char* name, const QStringList& columns, const QList<int>& widths)
{
	auto* t = new QTreeWidget;
	t->setObjectName(QLatin1String(name));
	t->setHeaderLabels(columns);
	t->setRootIsDecorated(false);
	t->setUniformRowHeights(true);
	t->setAllColumnsShowFocus(true);
	for (int i = 0; i < widths.size(); ++i)
		t->setColumnWidth(i, widths[i]);
	return t;
}

QTableWidget* grid(const char* name, const QStringList& columns, const QList<int>& weights)
{
	auto* t = new QTableWidget(0, int(columns.size()));
	t->setObjectName(QLatin1String(name));
	t->setHorizontalHeaderLabels(columns);
	t->verticalHeader()->hide();
	t->horizontalHeader()->setStretchLastSection(true);
	for (int i = 0; i < weights.size(); ++i)
		t->setColumnWidth(i, weights[i] * 7);
	return t;
}

Window::Window(const char* key, const QString& title, QWidget* parent, bool remembersSize)
	: QDialog(parentOr(parent)), _key(QLatin1String(key)), _remembers(remembersSize)
{
	setObjectName(QStringLiteral("CalcStudio") + _key);
	setWindowTitle(title);
}

void Window::initialSize(int w, int h)
{
	const QList<int> saved = _remembers ? UiState::load().windowSizes.value(_key) : QList<int>();
	if (saved.size() == 2)
		resize(qMax(200, saved[0]), qMax(80, saved[1]));
	else
		resize(w, h);
}

void Window::rememberSize()
{
	if (!_remembers || isMaximized())
		return;
	UiState state = UiState::load();
	const QList<int> now { width(), height() };
	if (state.windowSizes.value(_key) == now)
		return;
	state.windowSizes[_key] = now;
	try { state.save(); }
	catch (const std::exception&) {} // the size isn't worth a message
}

void Window::done(int result)
{
	rememberSize();
	QDialog::done(result);
}

namespace
{
int box(QWidget* parent, QMessageBox::Icon icon, const QString& title, const QString& text, QMessageBox::StandardButtons buttons, QMessageBox::StandardButton def)
{
	QMessageBox b(icon, title, QString(), buttons, parentOr(parent));
	b.setObjectName(QStringLiteral("CalcStudioMessage"));
	b.setTextFormat(Qt::PlainText); // names from EPM are not markup
	b.setText(text);
	b.setDefaultButton(def);
	return b.exec();
}

QLabel* standardIcon(QStyle::StandardPixmap p)
{
	auto* l = new QLabel;
	l->setPixmap(QApplication::style()->standardIcon(p).pixmap(32, 32));
	l->setAlignment(Qt::AlignTop);
	return l;
}

// [icon] | content, above the buttons
QVBoxLayout* iconLayout(QDialog* d, QStyle::StandardPixmap icon)
{
	auto* outer = new QVBoxLayout(d);
	auto* row = new QHBoxLayout;
	row->addWidget(standardIcon(icon), 0, Qt::AlignTop);
	auto* content = new QVBoxLayout;
	row->addSpacing(8);
	row->addLayout(content, 1);
	outer->addLayout(row, 1);
	return content;
}

void addButtons(QDialog* d, const QList<QPushButton*>& right, const QList<QWidget*>& left = {})
{
	static_cast<QVBoxLayout*>(d->layout())->addLayout(buttonRow(right, left));
}

QPushButton* accepting(QDialog* d, const QString& text, bool isDefault = true)
{
	QPushButton* b = button(text, [d] { d->accept(); }, "ok");
	if (isDefault)
		b->setDefault(true);
	return b;
}
QPushButton* rejecting(QDialog* d, const QString& text = QStringLiteral("Cancel")) { return button(text, [d] { d->reject(); }, "cancel"); }
} // namespace

void info(QWidget* parent, const QString& title, const QString& text) { box(parent, QMessageBox::Information, title, text, QMessageBox::Ok, QMessageBox::Ok); }
void warn(QWidget* parent, const QString& title, const QString& text) { box(parent, QMessageBox::Warning, title, text, QMessageBox::Ok, QMessageBox::Ok); }
void error(QWidget* parent, const QString& title, const QString& text) { box(parent, QMessageBox::Critical, title + QStringLiteral(" — Error"), text, QMessageBox::Ok, QMessageBox::Ok); }
bool ask(QWidget* parent, const QString& title, const QString& text, bool warning, bool defaultNo)
{
	return box(parent, warning ? QMessageBox::Warning : QMessageBox::Question, title, text, QMessageBox::Yes | QMessageBox::No, defaultNo ? QMessageBox::No : QMessageBox::Yes) == QMessageBox::Yes;
}

int choose(QWidget* parent, const QString& title, const QString& text, const QStringList& buttons, int defaultButton, int cancelButton)
{
	Window d("Choice", title, parent, false);
	QVBoxLayout* content = iconLayout(&d, QStyle::SP_MessageBoxQuestion);
	QLabel* l = wrapped(text);
	l->setMinimumWidth(420);
	content->addWidget(l);
	int choice = cancelButton;
	QList<QPushButton*> row;
	for (int i = 0; i < buttons.size(); ++i)
	{
		QPushButton* b = button(buttons[i], [&d, &choice, i, cancelButton] { choice = i; d.done(i == cancelButton ? QDialog::Rejected : QDialog::Accepted); });
		b->setObjectName(QStringLiteral("choice%1").arg(i));
		if (i == defaultButton)
		{
			b->setDefault(true);
			b->setFocus();
		}
		row.append(b);
	}
	addButtons(&d, row);
	d.exec();
	return d.result() == QDialog::Accepted ? choice : cancelButton;
}

// ---- the password

bool ensurePassword(QWidget* parent, Connection& c, bool allowSave)
{
	if (!credentials::password(c).isNull())
		return true;
	const QString key = (!blank(c.folder) ? trimEndOf(c.folder.trimmed(), "\\/") : c.serviceUrl + QLatin1Char('|') + c.username).toLower();
	Window d("Password", QStringLiteral("EPM password — ") + c.title(), parent, false);
	QVBoxLayout* v = iconLayout(&d, QStyle::SP_MessageBoxQuestion);
	QLabel* l = wrapped(QStringLiteral("Enter the EPM Cloud password of '%1' for the connection '%2'.").arg(c.username, c.title()));
	l->setMinimumWidth(440);
	v->addWidget(l);
	auto* form = new QFormLayout;
	auto* password = new QLineEdit;
	password->setObjectName(QStringLiteral("password"));
	password->setEchoMode(QLineEdit::Password);
	form->addRow(QStringLiteral("Password:"), password);
	v->addLayout(form);
	v->addWidget(new QLabel(QStringLiteral("Keep the password:")));
	auto* action = new QRadioButton(QStringLiteral("For this action only — ask again next time"));
	auto* session = new QRadioButton(QStringLiteral("For this NotePadLX session (kept encrypted in memory)"));
	auto* saved = new QRadioButton(QStringLiteral("Saved on the connection (encrypted) — don't ask again"));
	action->setObjectName(QStringLiteral("keepAction"));
	session->setObjectName(QStringLiteral("keepSession"));
	saved->setObjectName(QStringLiteral("keepSaved"));
	for (QRadioButton* r : { action, session, saved })
		v->addWidget(r);
	saved->setVisible(allowSave);
	const QString last = UiState::load().passwordKeep.value(key);
	(last == QLatin1String("ThisAction") ? action : last == QLatin1String("Connection") && allowSave ? saved : session)->setChecked(true);
	QPushButton* ok = accepting(&d, QStringLiteral("OK"));
	ok->setEnabled(false);
	QObject::connect(password, &QLineEdit::textChanged, ok, [ok](const QString& t) { ok->setEnabled(!t.isEmpty()); });
	addButtons(&d, { ok, rejecting(&d) });
	password->setFocus();
	if (d.exec() != QDialog::Accepted)
		return false;
	try
	{
		UiState state = UiState::load();
		state.passwordKeep[key] = saved->isChecked() ? QStringLiteral("Connection") : session->isChecked() ? QStringLiteral("Session") : QStringLiteral("ThisAction");
		state.save();
		if (saved->isChecked())
		{
			c.savePassword = true;
			c.encryptedPassword = config::encrypt(password->text());
			config::upsert(c);
		}
		else if (session->isChecked())
			credentials::rememberForSession(c, password->text());
		else
			credentials::useForThisAction(c, password->text());
	}
	catch (const std::exception& e)
	{
		error(parent, QStringLiteral("EPM password"), messageOf(e));
		return false;
	}
	return true;
}

// ---- questions before a deployment

bool saveUnsaved(const QString& fileName)
{
	Window d("UnsavedChanges", QStringLiteral("Unsaved changes"), nullptr);
	iconLayout(&d, QStyle::SP_MessageBoxWarning)->addWidget(wrapped(QStringLiteral("'%1' has unsaved changes.\n\nSave it and deploy the saved version to EPM Cloud?").arg(fileName)));
	addButtons(&d, { accepting(&d, QStringLiteral("Save and deploy")), rejecting(&d) });
	d.initialSize(440, 136);
	return d.exec() == QDialog::Accepted;
}

bool undeployedChanges(const QString& rule, bool& deployFirst)
{
	Window d("UndeployedChanges", QStringLiteral("Undeployed changes"), nullptr);
	QVBoxLayout* v = iconLayout(&d, QStyle::SP_MessageBoxWarning);
	v->addWidget(wrapped(QStringLiteral("'%1' has changes that are not deployed to EPM Cloud.\n\nExecuting now runs the version deployed in EPM Cloud, with its runtime "
		"prompts — not the script in the editor.").arg(rule)));
	auto* check = new QCheckBox(QStringLiteral("Deploy my changes first, then execute them"));
	check->setObjectName(QStringLiteral("deployFirst"));
	v->addWidget(check);
	addButtons(&d, { accepting(&d, QStringLiteral("Continue")), rejecting(&d) });
	d.initialSize(480, 196);
	const bool ok = d.exec() == QDialog::Accepted;
	deployFirst = check->isChecked();
	return ok;
}

bool planningBlocked(const QString& rule, const QStringList& blockers, bool forExecute)
{
	Window d("PlanningBlocked", QStringLiteral("ACTION NEEDED — Planning deploy not possible"), nullptr);
	auto* v = new QVBoxLayout(&d);
	QLabel* banner = heading(QStringLiteral("Complex templates cannot be deployed to Planning (HP)"));
	banner->setStyleSheet(QStringLiteral("background: #b00000; color: white; padding: 10px;"));
	v->addWidget(banner);
	v->addWidget(wrapped(QStringLiteral("'%1' calls templates that only Calculation Manager can expand when it deploys a rule to Planning. The deploy will only reach "
		"Calculation Manager.").arg(rule) + (forExecute ? QStringLiteral("\nThe execution will then run the version Planning already has.") : QString())));
	auto* list = new QPlainTextEdit(blockers.join(QLatin1Char('\n')));
	list->setObjectName(QStringLiteral("blockers"));
	list->setReadOnly(true);
	list->setFont(monospace());
	v->addWidget(list, 1);
	QLabel* needed = wrapped(QStringLiteral("ACTION NEEDED: after the deploy, open Calculation Manager and deploy '%1' to Planning.").arg(rule));
	needed->setStyleSheet(QStringLiteral("color: %1; border: 1px solid %1; padding: 6px; font-weight: bold;").arg(nplx::errorColor().name()));
	v->addWidget(needed);
	QPushButton* cancel = rejecting(&d);
	cancel->setDefault(true); // a deliberate choice: Enter doesn't deploy
	addButtons(&d, { accepting(&d, QStringLiteral("Deploy to Calculation Manager only"), false), cancel });
	cancel->setFocus();
	d.initialSize(560, 372);
	return d.exec() == QDialog::Accepted;
}

void validationNotice()
{
	constexpr int viewsBeforeOptOut = 3;
	UiState state = UiState::load();
	if (state.noticeDismissed)
		return;
	const int view = ++state.noticeCount;
	Window d("LocalValidationNotice", QStringLiteral("Local Syntax Validation"), nullptr);
	QVBoxLayout* v = iconLayout(&d, QStyle::SP_MessageBoxInformation);
	v->addWidget(wrapped(QStringLiteral("This is a simple, local syntax check — not an EPM validation.\n\nIt runs offline in NotePadLX and catches common mistakes (unclosed blocks "
		"and brackets, unknown functions, wrong number of parameters, undeclared variables…). A script that passes here can still fail EPM Cloud's own "
		"validation when you deploy or run it.")));
	const bool canOptOut = view > viewsBeforeOptOut;
	auto* check = new QCheckBox(canOptOut ? QStringLiteral("Don't show me again") : QStringLiteral("Don't show me again   (%1/%2)").arg(view).arg(viewsBeforeOptOut));
	check->setObjectName(QStringLiteral("dontShow"));
	check->setEnabled(canOptOut);
	v->addWidget(check);
	addButtons(&d, { accepting(&d, QStringLiteral("OK")) });
	d.initialSize(500, 200);
	d.exec();
	state = UiState::load(); // with the size of this window
	state.noticeCount = view;
	state.noticeDismissed = canOptOut && check->isChecked();
	try { state.save(); }
	catch (const std::exception&) {} // it is shown again
}

// ---- values for a run

namespace
{
QWidget* promptLabel(const QString& title, const QString& hint)
{
	auto* w = new QWidget;
	auto* v = new QVBoxLayout(w);
	v->setContentsMargins(0, 0, 8, 0);
	v->setSpacing(0);
	v->addWidget(heading(title));
	v->addWidget(wrapped(hint, true));
	return w;
}
} // namespace

std::optional<AutoPredictRun> autoPredictRun(const QString& job, const QStringList& dimensions, const QString& lastForce, const QString& lastDimension)
{
	Window d("AutoPredictRun", QStringLiteral("Run Auto Predict — ") + job, nullptr, false);
	auto* v = new QVBoxLayout(&d);
	v->addWidget(new QLabel(QStringLiteral("Enter the job's parameters, then click Execute.")));
	auto* form = new QGridLayout;
	form->setColumnStretch(1, 1);
	auto* force = new QComboBox;
	force->setObjectName(QStringLiteral("forceRun"));
	force->addItems({ QStringLiteral("true"), QStringLiteral("false") });
	force->setCurrentIndex(same(lastForce, QStringLiteral("true")) ? 0 : 1);
	form->addWidget(promptLabel(QStringLiteral("Force run"), QStringLiteral("forceRun · true or false")), 0, 0);
	form->addWidget(force, 0, 1);
	const bool listed = !dimensions.isEmpty();
	auto* dimension = new QComboBox;
	dimension->setObjectName(QStringLiteral("paginatedDim"));
	dimension->setEditable(!listed);
	dimension->addItems(dimensions);
	if (listed)
		dimension->setCurrentIndex(dimension->findText(lastDimension, Qt::MatchFixedString));
	else
		dimension->setEditText(lastDimension);
	form->addWidget(promptLabel(QStringLiteral("Paginated dimension"), listed ? QStringLiteral("paginatedDim · a dimension of the cube") : QStringLiteral("paginatedDim · type a dimension name")), 1, 0);
	form->addWidget(dimension, 1, 1);
	v->addLayout(form);
	v->addStretch(1);
	QPushButton* ok = accepting(&d, QStringLiteral("Execute"));
	const auto enable = [=] { ok->setEnabled(!blank(dimension->currentText())); };
	QObject::connect(dimension, &QComboBox::currentTextChanged, ok, enable);
	enable();
	addButtons(&d, { ok, rejecting(&d) });
	d.resize(520, 180);
	if (d.exec() != QDialog::Accepted)
		return std::nullopt;
	return AutoPredictRun { force->currentIndex() == 0, dimension->currentText().trimmed() };
}

std::optional<CiMap<QString>> runtimePrompts(const QList<RuntimePrompt>& prompts, const QString& rule, const CiMap<QString>& last)
{
	Window d("RuntimePrompts", QStringLiteral("Runtime prompts — ") + rule, nullptr);
	auto* v = new QVBoxLayout(&d);
	v->addWidget(new QLabel(QStringLiteral("Enter a value for each runtime prompt, then click Execute.")));
	auto* rows = new QWidget;
	auto* form = new QGridLayout(rows);
	form->setColumnStretch(1, 1);
	QList<QLineEdit*> boxes;
	for (const RuntimePrompt& p : prompts)
	{
		const int row = int(boxes.size());
		form->addWidget(promptLabel(p.text, p.name + QStringLiteral(" · ") + VariableEntry::labelFor(p.type) + (p.dimension.isEmpty() ? QString() : QStringLiteral(" · ") + p.dimension)), row, 0);
		const QString* lastValue = last.find(p.name);
		auto* edit = new QLineEdit(lastValue ? *lastValue : p.defaultValue);
		edit->setObjectName(QStringLiteral("prompt_") + p.name);
		form->addWidget(edit, row, 1);
		boxes.append(edit);
	}
	form->setRowStretch(int(boxes.size()), 1);
	auto* scroll = new QScrollArea;
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setWidgetResizable(true);
	scroll->setWidget(rows);
	v->addWidget(scroll, 1);
	addButtons(&d, { accepting(&d, QStringLiteral("Execute")), rejecting(&d) });
	d.initialSize(520, 110 + 52 * int(qMin<qsizetype>(prompts.size(), 8)));
	if (!boxes.isEmpty())
		boxes.first()->setFocus();
	if (d.exec() != QDialog::Accepted)
		return std::nullopt;
	CiMap<QString> values;
	for (qsizetype i = 0; i < prompts.size(); ++i)
		values[prompts[i].name] = boxes[i]->text().trimmed();
	return values;
}

// ---- pull

std::optional<PullChoice> pullOptions(const Connection& c, int localCopies)
{
	Window d("PullOptions", QStringLiteral("Pull Calculations — ") + c.title(), nullptr, false);
	auto* v = new QVBoxLayout(&d);
	v->addWidget(new QLabel(QStringLiteral("What to update from EPM Cloud:")));
	const auto add = [v](const char* name, const QString& text, bool on, const QString& note) {
		auto* b = new QCheckBox(text);
		b->setObjectName(QLatin1String(name));
		b->setChecked(on);
		v->addWidget(b);
		QLabel* l = wrapped(note, true);
		l->setContentsMargins(22, 0, 0, 8);
		l->setMinimumWidth(460);
		v->addWidget(l);
		return b;
	};
	const QDateTime pulled = EpmMetadata::dimensionsPulledAt(c.folder);
	QCheckBox* calculations = add("calculations", QStringLiteral("Update all calculations"), true,
		QStringLiteral("Exports Calculation Manager and writes the rules and templates to the scripts folder again."));
	QCheckBox* metadata = add("metadata", c.pullDimensions ? QStringLiteral("Update dimensions, members and substitution variables") : QStringLiteral("Update substitution and user variables"), true,
		c.pullDimensions ? QStringLiteral("Also the user variables. Used to check and autocomplete member names; a quick download. ")
				+ (pulled.isValid() ? QStringLiteral("Dimensions last updated %1.").arg(shortDate(pulled)) : QStringLiteral("Dimensions were never downloaded for this connection."))
			: QStringLiteral("Used by validation and autocomplete; a quick download. (This connection doesn't download dimensions and members — see Configure EPM Connection.)"));
	QCheckBox* withIpm = add("ipm", QStringLiteral("Update IPM configuration, calendar and events"), false,
		c.pullIpm ? QStringLiteral("Auto Predict jobs, calendars and events, exported as a package of their own and written to the scripts folder's IPM folder for editing "
			"(members by name when the dimensions are downloaded).") : QStringLiteral("This connection doesn't download IPM — see Configure EPM Connection."));
	withIpm->setEnabled(c.pullIpm);
	QCheckBox* clear = add("clearCopies", QStringLiteral("Clear local copies") + (localCopies > 0 ? QStringLiteral(" (%1)").arg(plural(localCopies, QStringLiteral("file"))) : QString()), false,
		localCopies > 0 ? QStringLiteral("The *.local.NNN.* files kept beside EPM's version by earlier pulls (\"keep both\"). Ticked, they are not copied back after this pull; "
			"a copy stays in the connection's .epm/backup folder.") : QStringLiteral("There are no *.local.NNN.* files from earlier pulls."));
	QPushButton* ok = accepting(&d, QStringLiteral("Pull"));
	const auto update = [=] {
		clear->setEnabled((calculations->isChecked() || withIpm->isChecked()) && localCopies > 0);
		ok->setEnabled(calculations->isChecked() || metadata->isChecked() || withIpm->isChecked());
	};
	for (QCheckBox* b : { calculations, metadata, withIpm })
		QObject::connect(b, &QCheckBox::toggled, ok, update);
	update();
	v->addStretch(1);
	addButtons(&d, { ok, rejecting(&d) });
	if (d.exec() != QDialog::Accepted)
		return std::nullopt;
	return PullChoice { calculations->isChecked(), metadata->isChecked(), withIpm->isEnabled() && withIpm->isChecked(), clear->isEnabled() && clear->isChecked() };
}

std::optional<QList<Change>> localChangesToKeep(const QString& connection, const QList<Change>& changes)
{
	enum { File, Folder, Overwrite, Keep };
	Window d("LocalChanges", QStringLiteral("Pull Calculations — ") + connection, nullptr);
	auto* v = new QVBoxLayout(&d);
	v->addWidget(wrapped(QStringLiteral("%1 file(s) have saved changes that weren't deployed, or aren't in EPM. A pull replaces the scripts folder with EPM's version. Choose for each file:").arg(changes.size())));
	QTableWidget* t = grid("files", { QStringLiteral("File"), QStringLiteral("Folder"), QStringLiteral("Overwrite"), QStringLiteral("Keep both") }, { 32, 42, 11, 11 });
	t->setSelectionMode(QAbstractItemView::NoSelection);
	t->setRowCount(int(changes.size()) + 1);
	const auto text = [t](int row, int column, const QString& s, const QString& tip = {}) {
		auto* i = new QTableWidgetItem(s);
		i->setFlags(Qt::ItemIsEnabled);
		i->setToolTip(tip);
		if (row == 0)
		{
			i->setForeground(grayColor());
			QFont f = t->font();
			f.setItalic(true);
			i->setFont(f);
		}
		t->setItem(row, column, i);
	};
	for (int row = 0; row <= changes.size(); ++row)
	{
		if (row == 0)
		{
			text(row, File, QString());
			text(row, Folder, QStringLiteral("Select all"));
		}
		else
		{
			const Change& c = changes[row - 1];
			text(row, File, nameOf(c.file), c.relative);
			text(row, Folder, dirOf(c.relative) + (c.reason == QLatin1String("changed") ? QString() : QStringLiteral("   (%1)").arg(c.reason)));
		}
		for (const int column : { Overwrite, Keep })
		{
			auto* i = new QTableWidgetItem;
			i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
			i->setCheckState(column == Keep ? Qt::Checked : Qt::Unchecked);
			t->setItem(row, column, i);
		}
	}
	// one choice per row; the first row sets them all
	QObject::connect(t, &QTableWidget::itemChanged, t, [t](QTableWidgetItem* i) {
		if (i->column() != Overwrite && i->column() != Keep)
			return;
		const QSignalBlocker block(t);
		const auto set = [t](int row, int column) {
			t->item(row, column)->setCheckState(Qt::Checked);
			t->item(row, column == Overwrite ? Keep : Overwrite)->setCheckState(Qt::Unchecked);
		};
		const int column = i->checkState() == Qt::Checked ? i->column() : i->column() == Overwrite ? Keep : Overwrite;
		if (i->row() > 0)
			set(i->row(), column);
		else
			for (int r = 1; r < t->rowCount(); ++r)
				set(r, column);
		for (const int c : { Overwrite, Keep })
		{
			bool all = true;
			for (int r = 1; r < t->rowCount(); ++r)
				all = all && t->item(r, c)->checkState() == Qt::Checked;
			t->item(0, c)->setCheckState(all ? Qt::Checked : Qt::Unchecked);
		}
		t->viewport()->update();
	});
	v->addWidget(t, 1);
	v->addWidget(wrapped(QStringLiteral("Overwrite: the file is replaced by EPM's version (as a pull always did).\nKeep both: the file is backed up to .epm/backup/, and after the pull it is "
		"copied back beside EPM's version as  {name}.local.001{ext}  — open both and compare them."), true));
	addButtons(&d, { accepting(&d, QStringLiteral("Pull")), rejecting(&d) });
	d.initialSize(760, 440);
	if (d.exec() != QDialog::Accepted)
		return std::nullopt;
	QList<Change> keep;
	for (int row = 1; row <= changes.size(); ++row)
		if (t->item(row, Keep)->checkState() == Qt::Checked)
			keep.append(changes[row - 1]);
	return keep;
}

// ---- the problems found by the local validation

ValidationAnswer validation(const QString& fileName, const QList<Issue>& issues, bool gate)
{
	ValidationAnswer answer;
	Window d("Validation", QStringLiteral("Local Syntax Validation — ") + fileName, nullptr);
	const int errors = int(std::count_if(issues.begin(), issues.end(), [](const Issue& i) { return i.isError(); }));
	const int warnings = int(issues.size()) - errors;
	const QString counts = plural(errors, QStringLiteral("error")) + (warnings > 0 ? QStringLiteral(", ") + plural(warnings, QStringLiteral("warning")) : QString());
	iconLayout(&d, errors ? QStyle::SP_MessageBoxCritical : QStyle::SP_MessageBoxWarning)
		->addWidget(wrapped(gate ? QStringLiteral("Local validation found %1 in %2.\nFix them first (double-click to go to the line), or deploy anyway.").arg(counts, fileName)
			: QStringLiteral("%1 in %2. Double-click an issue to go to its line.").arg(counts, fileName)));
	auto* v = static_cast<QVBoxLayout*>(d.layout());
	v->setStretch(0, 0);
	QTreeWidget* list = listView("issues", { QString(), QStringLiteral("Line"), QStringLiteral("Message"), QStringLiteral("Rule") }, { 30, 50, 500, 150 });
	for (qsizetype i = 0; i < issues.size(); ++i)
	{
		const Issue& issue = issues[i];
		auto* item = new QTreeWidgetItem(list, { issue.isError() ? QStringLiteral("✘") : QStringLiteral("⚠"), QString::number(issue.line), issue.message, issue.rule });
		item->setData(0, Qt::UserRole, int(i));
		item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
		item->setForeground(0, issue.isError() ? nplx::errorColor() : warningColor());
		item->setForeground(3, grayColor());
		item->setToolTip(2, issue.message);
	}
	QObject::connect(list, &QTreeWidget::itemActivated, &d, [&](QTreeWidgetItem* item) {
		answer.jumpTo = issues[item->data(0, Qt::UserRole).toInt()];
		d.reject(); // before a deployment: don't deploy, go fix it
	});
	v->addWidget(list, 1);
	if (gate)
	{
		auto* ignore = new QCheckBox(QStringLiteral("Ignore local validation and deploy anyway"));
		ignore->setObjectName(QStringLiteral("ignore"));
		v->addWidget(ignore);
		QPushButton* ok = accepting(&d, QStringLiteral("Deploy"), false);
		ok->setEnabled(false);
		QObject::connect(ignore, &QCheckBox::toggled, ok, &QPushButton::setEnabled);
		addButtons(&d, { ok, rejecting(&d) });
	}
	else
		addButtons(&d, { rejecting(&d, QStringLiteral("Close")) }, { button(QStringLiteral("Edit rules…"), [&] { answer.editRules = true; d.reject(); }, "editRules") });
	d.initialSize(760, 400);
	answer.deployAnyway = d.exec() == QDialog::Accepted;
	return answer;
}

} // namespace ui
} // namespace calc
