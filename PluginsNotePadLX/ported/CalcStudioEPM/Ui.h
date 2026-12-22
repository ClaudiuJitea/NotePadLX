// The windows of CalcStudio. GPL v3, see CalcStudioEPM.cpp.

#pragma once

#include <QDialog>

#include <functional>
#include <optional>

#include "Ipm.h"
#include "Validation.h"

class QHBoxLayout;
class QLabel;
class QPushButton;
class QTableWidget;
class QTreeWidget;

namespace calc
{

// work in threads that end before the plugin does
namespace tasks
{
void run(std::function<void()> work);            // work must not throw
void inGui(std::function<void()> fn);            // from a worker: in the GUI thread, later
void stop();                                     // at the end of NotePadLX: cancels the network and waits for the threads
// runs work in a thread while the GUI waits (without input); false after the given time, rethrows what work throws
bool wait(std::function<void()> work, int milliseconds);
} // namespace tasks

namespace ui
{

enum class Script { None, CalcScript, Groovy };

// a window that remembers its size (UiState.windowSizes) under a key, as the original
class Window : public QDialog
{
public:
	Window(const char* key, const QString& title, QWidget* parent, bool remembersSize = true);
	void done(int result) override;
	void initialSize(int w, int h);

private:
	void rememberSize();
	QString _key;
	bool _remembers;
};

QWidget* mainWindow();
QWidget* parentOr(QWidget* parent);              // the main window for null
QColor grayColor();
QColor warningColor();
QLabel* wrapped(const QString& text, bool gray = false);
QLabel* heading(const QString& text);
QPushButton* button(const QString& text, std::function<void()> clicked, const char* name = nullptr);
QHBoxLayout* buttonRow(const QList<QPushButton*>& right, const QList<QWidget*>& left = {});
QTreeWidget* listView(const char* name, const QStringList& columns, const QList<int>& widths);
QTableWidget* grid(const char* name, const QStringList& columns, const QList<int>& weights);
QFont monospace();
QString plural(int n, const QString& word);
QString number(qint64 n);                        // 12,345
QString shortDate(const QDateTime& d);

void info(QWidget* parent, const QString& title, const QString& text);
void warn(QWidget* parent, const QString& title, const QString& text);
void error(QWidget* parent, const QString& title, const QString& text); // title " — Error"
bool ask(QWidget* parent, const QString& title, const QString& text, bool warning = false, bool defaultNo = false);
int choose(QWidget* parent, const QString& title, const QString& text, const QStringList& buttons, int defaultButton, int cancelButton);

// ---- small dialogs (Dialogs.cpp)

bool ensurePassword(QWidget* parent, Connection& c, bool allowSave = true);
bool saveUnsaved(const QString& fileName);
bool undeployedChanges(const QString& rule, bool& deployFirst);
bool planningBlocked(const QString& rule, const QStringList& blockers, bool forExecute);
void validationNotice();                         // the first times, then until "don't show me again"
struct AutoPredictRun { bool force = false; QString dimension; };
std::optional<AutoPredictRun> autoPredictRun(const QString& job, const QStringList& dimensions, const QString& lastForce, const QString& lastDimension);
std::optional<CiMap<QString>> runtimePrompts(const QList<RuntimePrompt>& prompts, const QString& rule, const CiMap<QString>& last);
struct PullChoice { bool calculations = true, metadata = true, ipm = false, clearCopies = false; };
std::optional<PullChoice> pullOptions(const Connection& c, int localCopies);
std::optional<QList<Change>> localChangesToKeep(const QString& connection, const QList<Change>& changes); // null: cancelled
struct ValidationAnswer { bool deployAnyway = false, editRules = false; std::optional<Issue> jumpTo; };
ValidationAnswer validation(const QString& fileName, const QList<Issue>& issues, bool gate);

// ---- the steps of an action, while they run (Progress.cpp)

bool pull(const Connection& c, const PullOptions& options);
void deploy(const Connection& c, const ScriptPath& rule, const DeployPlan& plan);                      // a RuleSet: no cube
void execute(const Connection& c, const ScriptPath& rule, const std::optional<DeployPlan>& deployFirst, const CiMap<QString>& values);
void runIpm(const Connection& c, const std::optional<ipm::Plan>& deploy, const QString& job = {}, bool force = false, const QString& dimension = {});

// ---- larger windows

void connections(QWidget* parent);               // Connections.cpp
QString describe(const Connection& c);
void settings(const QString& nppSettingsDir, const std::function<void(const QString&)>& openInNpp, const Log& log); // SettingsDialog.cpp
bool syntaxHelpers(QWidget* parent, const QStringList& extraTypes = {}); // true when they were saved
struct PickedVariable { QString name, text; };
std::optional<PickedVariable> variables(const Connection& c, const VariableDictionary& dictionary, Script script, const QString& fileName);

class Navigator;                                 // Navigator.cpp, modeless
void openNavigator(const Connection& c, const std::function<void(const QString&)>& insert);
void navigatorFollows(const Connection& c);      // another tab, maybe of another connection
void closeNavigator();

} // namespace ui
} // namespace calc
