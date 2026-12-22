// CalcStudio for Oracle EPM 0.15.5 - Calculation Manager rules of Oracle EPM Cloud in the editor, for NotePadLX (Linux).
// Copyright (c) 2026 Rafael Lorenzoni, GNU GPL v3.0 or later (see LICENSE). https://github.com/rlorenzoni/CalcStudioEPM
//
// A rewrite in C++/Qt of upstream's C# plugin with the same menu, toolbar, windows, texts and files: connections, pull,
// deploy (rules, graphical rules, RuleSets, IPM), execute with runtime prompts, variables, dimension navigator, local
// validation, completion and the Calc Script language. groovy_api.json is upstream's. An independent project, not an
// Oracle product.
//
// NPLX: passwords are encrypted with a key in the desktop's keyring (secret-tool), or in a file only the user can read
//       when there is no keyring; upstream uses Windows' DPAPI. Its connections.json can't be shared for that reason:
//       export the connections there with a key, and import that file here.
// NPLX: no update check at GitHub: Plugins Admin updates the plugin. No warning about the old NppEPMPlugin either.
// NPLX: a sign-in goes through no proxy window or Windows account: Qt's network with the system's proxy settings.
// NPLX: the tables of the Configure window have buttons to add and remove rows; Windows' grids have an empty last row.
// NPLX: the toolbar buttons have neutral icons of their own.

#include "Editor.h"
#include "NplxIcons.h"
#include "Ui.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QMainWindow>
#include <QStandardPaths>
#include <QTimer>

#include <dlfcn.h>

#include "NplxTheme.h"

using namespace calc;
using nplx::host;

namespace
{

enum Command { cmdConnections, cmdPull, cmdExecute, cmdWorkspace, cmdDeploy, cmdVariables, cmdValidate, cmdNavigator, cmdSeparator1, cmdSettings, cmdSeparator2, cmdAbout, cmdCount };
FuncItem g_items[cmdCount];
bool g_ready = false;
QString g_lastDetected; // the folder of the connection a tab made active

const QString kTitle = QString::fromLatin1(pluginName);

void log(const QString& message)
{
	// NPLX: in the settings folder instead of the shared temporary one
	QFile f(config::file("CalcStudioEPM.log"));
	if (f.size() > 1024 * 1024)
		f.remove();
	if (f.open(QIODevice::Append))
		f.write((QDateTime::currentDateTime().toString(QStringLiteral("[yyyy-MM-dd HH:mm:ss.zzz] ")) + message + QLatin1Char('\n')).toUtf8());
}

const std::string& pluginDir()
{
	static const std::string dir = [] {
		Dl_info i {};
		dladdr(reinterpret_cast<void*>(&pluginDir), &i);
		const std::string p = i.dli_fname ? i.dli_fname : "";
		return p.substr(0, p.find_last_of('/'));
	}();
	return dir;
}

void safely(const char* command, const std::function<void()>& action)
{
	try { action(); }
	catch (const std::exception& e)
	{
		const QString name = QString::fromUtf8(command);
		log(name + QStringLiteral(": ") + messageOf(e));
		ui::error(nullptr, name, QStringLiteral("An unexpected error occurred:\n\n") + messageOf(e));
	}
	credentials::endAction(); // a password given "for this action only" ends with the command
}

// ---- the active tab

QString activePath() { return QString::fromStdString(host().currentPath()); } // only a name for a new document
bool isFilePath(const QString& path) { return QDir::isAbsolutePath(path); }
QString activeText() { return editor::text(host().currentView()); }

std::optional<Connection> connectionOfTab() { return connectionOf(activePath()); }

std::optional<Connection> activeConnection()
{
	try
	{
		if (const auto c = config::active())
			return c;
	}
	catch (const std::exception& e)
	{
		ui::warn(nullptr, kTitle, QStringLiteral("Could not load connection settings:\n%1\n\nPlease reconfigure via 'Configure EPM Connection'.").arg(messageOf(e)));
		return std::nullopt;
	}
	ui::info(nullptr, kTitle, QStringLiteral("No connection settings found.\nPlease use 'Configure EPM Connection' to add one."));
	return std::nullopt;
}

std::optional<Connection> connectionForTab()
{
	const auto c = connectionOfTab();
	return c ? c : activeConnection();
}

const QString kRulePlace = QStringLiteral("  {Local Folder}/CalcManager/{Connection}.Scripts/Planning/{PlanType}/{Cube}/Rules/{Name}.csc|js");

std::optional<Connection> connectionForRuleTab(const QString& title)
{
	if (const auto c = connectionOfTab())
		return c;
	const QString path = activePath();
	if (path.isEmpty() || !isFilePath(path) || config::all().isEmpty())
		return activeConnection(); // explains when there are none
	ui::error(nullptr, title, QStringLiteral("'%1' is not inside any connection's local folder, so it is not clear which EPM connection it belongs to.\n\n"
		"Open the rule from its connection's folder:\n").arg(nameOf(path)) + kRulePlace);
	return std::nullopt;
}

void openInNpp(const QString& path) { host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.toUtf8().constData())); }

void updateDeploy() // disabled for a read-only connection
{
	try
	{
		auto c = connectionOfTab();
		if (!c)
			c = config::active();
		if (QAction* a = toolbar::action(g_items[cmdDeploy]._cmdID))
			a->setEnabled(!(c && c->readOnly));
	}
	catch (const std::exception& e) { log(QStringLiteral("updateDeploy: ") + messageOf(e)); }
}

void updateStatusBar()
{
	try
	{
		if (config::all().isEmpty())
			return showConnectionInStatusBar({});
		const auto tab = connectionOfTab();
		if (tab && !same(g_lastDetected, tab->folder))
		{
			config::setActive(tab->folder);
			g_lastDetected = tab->folder;
		}
		const auto shown = tab ? tab : config::active();
		showConnectionInStatusBar(shown ? shown->display() + (shown->readOnly ? QStringLiteral(" (read only)") : QString()) : QString());
	}
	catch (const std::exception& e) { log(QStringLiteral("updateStatusBar: ") + messageOf(e)); }
}

// ---- local validation

struct ActiveScript { ui::Script kind = ui::Script::None; QString file; bool isTemplate = false; };

ActiveScript activeScript()
{
	const QString path = activePath(), ext = extOf(path).toLower();
	ActiveScript s;
	s.kind = ext == QLatin1String(".js") ? ui::Script::Groovy : ext == QLatin1String(".csc") ? ui::Script::CalcScript : ui::Script::None;
	s.file = path.isEmpty() ? QStringLiteral("this script") : nameOf(path);
	s.isTemplate = path.contains(QLatin1String("/Templates/"), Qt::CaseInsensitive) || !graphical::ruleFolderOf(path).isNull(); // a fragment
	return s;
}

QList<Issue> validate(const std::optional<Connection>& c, const QString& content, const ActiveScript& script)
{
	const QString text = package::resolveScript(content);
	const auto dictionary = c ? VariableDictionary::loadOrRebuild(c->folder) : std::nullopt;
	QString cube;
	try { cube = package::parseScriptPath(activePath()).cube; }
	catch (const std::exception&) {}
	const ValidationContext context = ValidationContext::of(c ? c->folder : QString(), cube);
	const VariableDictionary* d = dictionary ? &*dictionary : nullptr;
	return script.kind == ui::Script::Groovy ? validateGroovy(text, GroovyRules::load(), d, context) : validateCalcScript(text, CalcCatalog::load(), d, script.isTemplate, context);
}

void goTo(const Issue& issue)
{
	const NppHandle view = host().currentView();
	const LRESULT line = qMax(issue.line - 1, 0);
	host().sciOn(view, SCI_ENSUREVISIBLEENFORCEPOLICY, line);
	const LRESULT start = host().sciOn(view, SCI_POSITIONFROMLINE, line);
	LRESULT pos = host().sciOn(view, SCI_POSITIONRELATIVE, start, qMax(issue.column - 1, 0)); // columns are characters
	if (pos <= 0 && issue.column > 1)
		pos = start;
	host().sciOn(view, SCI_GOTOPOS, pos);
	host().sciOn(view, SCI_GRABFOCUS);
}

QString rulesFileFor(ui::Script kind)
{
	if (kind == ui::Script::Groovy)
	{
		if (!isFile(GroovyRules::path()))
			GroovyRules::defaults().save();
		return GroovyRules::path();
	}
	if (!isFile(CalcCatalog::path()))
		CalcCatalog::defaults().save();
	return CalcCatalog::path();
}

// ---- before a deployment

bool ensureSaved(const QString& title)
{
	const NppHandle view = host().currentView();
	const QString path = activePath();
	const auto modified = [view] { return host().sciOn(view, SCI_GETMODIFY) != 0; };
	if (!modified())
		return true;
	if (!ui::saveUnsaved(path.isEmpty() ? QStringLiteral("This document") : nameOf(path)))
		return false;
	const bool onDisk = isFilePath(path) && isFile(path);
	if (onDisk)
		host().npp(NPPM_SAVEFILE_UTF8, 0, reinterpret_cast<LPARAM>(path.toUtf8().constData()));
	else
		host().npp(NPPM_SAVECURRENTFILE);
	// saved: the editor has no changes and the file has what the editor shows
	if (modified() || (onDisk && lf(readText(path)) != lf(editor::text(view))))
	{
		log(title + QStringLiteral(": could not save ") + path);
		ui::error(nullptr, title, QStringLiteral("The file could not be saved, so nothing was deployed.\n\nFile: %1\n\nSave it manually (Ctrl+S), check it isn't read-only, and try again.").arg(path));
		return false;
	}
	return true;
}

std::optional<QString> contentToDeploy(const Connection& c, const QString& title)
{
	if (!ensureSaved(title))
		return std::nullopt;
	const QString content = activeText();
	if (blank(content))
	{
		ui::error(nullptr, title, QStringLiteral("The active document appears to be empty."));
		return std::nullopt;
	}
	const ActiveScript script = activeScript();
	if (script.kind != ui::Script::None)
		if (const QList<Issue> issues = validate(c, content, script); !issues.isEmpty())
		{
			const ui::ValidationAnswer answer = ui::validation(script.file, issues, true);
			if (answer.jumpTo)
				goTo(*answer.jumpTo);
			if (!answer.deployAnyway)
				return std::nullopt;
			log(QStringLiteral("%1: deployed despite %2 local validation issue(s): 'deploy anyway' was ticked").arg(title).arg(issues.size()));
		}
	return content;
}

QString ruleNameIn(const QString& content) // of a tab with the XML of a rule
{
	for (const char* pattern : { "<deployobject\\b[^>]*\\bname=\"([^\"]+)\"", "<rule\\b[^>]*\\bname=\"([^\"]+)\"" })
		if (const auto m = rx(pattern, QRegularExpression::CaseInsensitiveOption).match(content); m.hasMatch())
			return m.captured(1);
	return {};
}

std::optional<ScriptPath> activeRule(const Connection& c, const QString& title, const QString& content)
{
	QString path = activePath();
	if (!isFilePath(path))
	{
		path.clear();
		if (const QString name = ruleNameIn(content); !name.isEmpty())
			for (const char* ext : { ".csc", ".js" })
			{
				const QStringList found = filesUnder(join(paths::scriptsRoot(c.folder, c.name), paths::planningDir), true, paths::toFileName(name) + QLatin1String(ext));
				if (path.isEmpty() && found.size() == 1)
					path = found[0];
			}
	}
	if (path.isEmpty())
	{
		ui::error(nullptr, title, QStringLiteral("Could not locate this file in your connection's scripts folder.\n\nMake sure the rule has been pulled (Pull Calculations) and open it from:\n") + kRulePlace);
		return std::nullopt;
	}
	try { return package::parseScriptPath(path); }
	catch (const EpmException& e)
	{
		ui::error(nullptr, title, messageOf(e));
		return std::nullopt;
	}
}

std::optional<DeployPlan> planDeploy(const Connection& c, const ScriptPath& rule, const QString& content, DeployMethod method, bool forExecute)
{
	const DeployPlan plan = DeployPlan::create(c.folder, content, method);
	log(QStringLiteral("Deploy plan for '%1': %2 → %3").arg(rule.rule, deployMethodShort(method), plan.targets())
		+ (plan.inlinedTemplates.isEmpty() ? QString() : QStringLiteral("; inlined ") + plan.inlinedTemplates.join(QStringLiteral(", ")))
		+ (plan.planningBlockers.isEmpty() ? QString() : QStringLiteral("; blocked by ") + plan.planningBlockers.join(QStringLiteral(" | "))));
	if (plan.actionNeeded() && !ui::planningBlocked(rule.rule, plan.planningBlockers, forExecute))
		return std::nullopt;
	return plan;
}

bool notChangedInEpm(const Connection& c, const QString& title, const ScriptPath& rule)
{
	auto result = std::make_shared<changeCheck::Result>(); // the thread may outlive the wait
	try
	{
		if (!tasks::wait([c, rule, result] { *result = changeCheck::check(c, rule); }, 30000))
		{
			result = std::make_shared<changeCheck::Result>();
			result->note = QStringLiteral("not checked: EPM took too long to answer");
		}
	}
	catch (const std::exception& e)
	{
		result = std::make_shared<changeCheck::Result>();
		result->note = QStringLiteral("not checked: ") + messageOf(e);
	}
	if (!result->conflict)
	{
		log(QStringLiteral("%1: change check for '%2': %3").arg(title, rule.rule, result->note));
		return true;
	}
	const ArtifactUpdate& u = *result->conflict;
	log(QStringLiteral("%1: '%2' changed in EPM by %3 on %4").arg(title, rule.rule, u.modifiedBy, u.modifiedDate));
	return ui::ask(nullptr, title, QStringLiteral("'%1' was changed in EPM by %2 on %3, after your last pull (%4 UTC).\n\n"
		"Deploying now overwrites that change. To keep it, cancel and Pull Calculations first.\n\nDeploy anyway?")
		.arg(rule.rule, u.modifiedBy, changeCheck::showDate(u.modifiedDate), result->pulledAt.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm"))), true, true);
}

QString changedList(const QStringList& changes, const QString& none, int max) { return changes.isEmpty() ? none : QStringLiteral("Changed:\n") + bullets(changes, max); }
QString noteList(const QStringList& notes, int max) { return notes.isEmpty() ? QString() : QStringLiteral("\n\nNote:\n") + bullets(notes, max); }

// ---- the commands

void configureConnections()
{
	ui::connections(nullptr);
	updateStatusBar();
	updateDeploy();
}

enum class PullDecision { Pull, Cancel, MetadataOnly };

PullDecision isPullNeeded(const Connection& c)
{
	auto check = std::make_shared<std::optional<changeCheck::SincePull>>();
	try
	{
		if (!tasks::wait([c, check] { *check = changeCheck::changesSincePull(c); }, 30000) || !*check)
		{
			log(QStringLiteral("Pull: change check not possible (no change-tracking data, or EPM too slow)"));
			return PullDecision::Pull;
		}
	}
	catch (const std::exception& e)
	{
		log(QStringLiteral("Pull: change check not possible: ") + messageOf(e));
		return PullDecision::Pull;
	}
	if (const auto& changed = (*check)->changed; !changed.isEmpty())
	{
		log(QStringLiteral("Pull: %1 Calculation Manager change(s) since the last pull").arg(changed.size()));
		return PullDecision::Pull;
	}
	const int choice = ui::choose(nullptr, QStringLiteral("Pull Calculations"), QStringLiteral("No calculations have changed in EPM since your last pull (%1), apart from your own deploys.")
		.arg(ui::shortDate((*check)->pulledAt)), { c.pullDimensions ? QStringLiteral("Update only dimensions and variables") : QStringLiteral("Update only variables"),
			QStringLiteral("Pull anyway"), QStringLiteral("Cancel") }, 0, 2);
	return choice == 0 ? PullDecision::MetadataOnly : choice == 1 ? PullDecision::Pull : PullDecision::Cancel;
}

void pullCommand()
{
	const QString title = QStringLiteral("Pull Calculations");
	auto active = activeConnection();
	if (!active)
		return;
	Connection c = *active;
	const auto listed = [](const char* what, const std::function<QList<Change>()>& fn) {
		try { return fn(); }
		catch (const std::exception& e) { log(QStringLiteral("Pull Calculations: could not check %1: %2").arg(QString::fromUtf8(what), messageOf(e))); }
		return QList<Change>();
	};
	// the "keep both" copies of earlier pulls stay, unless they are cleared
	QList<Change> copies = listed("the local copies", [&] { return localChanges::copies(c); });
	const QList<Change> ipmCopies = c.pullIpm ? listed("the IPM local copies", [&] { return ipm::copies(c); }) : QList<Change>();
	auto choice = ui::pullOptions(c, int(copies.size() + ipmCopies.size()));
	if (!choice || !ui::ensurePassword(nullptr, c))
		return;
	if (choice->calculations)
		switch (isPullNeeded(c))
		{
			case PullDecision::Cancel:
				return;
			case PullDecision::MetadataOnly:
				choice->calculations = false;
				choice->metadata = true;
				break;
			case PullDecision::Pull:
				break;
		}
	// saved edits that weren't deployed would be replaced: overwrite, or keep both as {name}.local.NNN{ext}
	QList<Change> changes;
	if (choice->calculations)
		changes = listed("for undeployed changes", [&] { return localChanges::scan(c); });
	else
		copies.clear();
	if (choice->ipm)
	{
		copies += ipmCopies;
		changes += listed("IPM for undeployed changes", [&] { return ipm::scan(c); });
	}
	const QList<Change> back = choice->clearCopies ? QList<Change>() : copies; // cleared ones are still backed up
	QList<Change> keepBoth;
	if (!changes.isEmpty())
	{
		const auto keep = ui::localChangesToKeep(c.title(), changes);
		if (!keep)
			return;
		keepBoth = *keep;
	}
	QString backup;
	if (!keepBoth.isEmpty() || !copies.isEmpty())
		try { backup = localChanges::backup(c, keepBoth + copies); }
		catch (const std::exception& e) { return ui::error(nullptr, title, QStringLiteral("Could not back up your files, so the pull was not started:\n") + messageOf(e)); }
	PullOptions options;
	options.calculations = choice->calculations;
	options.metadata = choice->metadata;
	options.dimensions = choice->metadata && c.pullDimensions;
	options.ipm = choice->ipm;
	const bool succeeded = ui::pull(c, options);
	if (backup.isEmpty())
		return;
	try
	{
		if (!succeeded)
		{
			localChanges::restoreAfterFailedPull(c, backup, keepBoth + copies);
			return;
		}
		const QStringList written = localChanges::restoreAfterPull(c, backup, keepBoth, back);
		log(QStringLiteral("Pull Calculations: %1 file(s) copied back from %2").arg(written.size()).arg(backup));
		if (keepBoth.isEmpty())
			return;
		QStringList names;
		for (const QString& f : written.mid(back.size()))
			names << nameOf(f);
		ui::info(nullptr, title, QStringLiteral("Your version of %1 file(s) is beside EPM's, ready to compare:\n%2\n\nBackup: %3").arg(keepBoth.size()).arg(bullets(names, 15), backup));
	}
	catch (const std::exception& e) { ui::error(nullptr, title, QStringLiteral("Your files are safe in\n%1\nbut could not be copied back: %2").arg(backup, messageOf(e))); }
}

void executeIpm(Connection c, const QString& title, const QString& path)
{
	QString job;
	if (ipm::kindOf(path, &job) != ipm::Kind::AutoPredict)
		return ui::info(nullptr, title, QStringLiteral("Calendars and events are deployed (Deploy Active Tab), not executed.\n\nTo run an Auto Predict job, open its file: …/IPM/Auto Predict/{job}")
			+ ipm::autoPredictSuffix);
	if (ipm::pulledAutoPredict(c.folder, job).isNull())
		return ui::error(nullptr, title, QStringLiteral("'%1' isn't in the last IPM pull, so it isn't known to be in EPM. Pull IPM first.").arg(job));
	if (!ensureSaved(title))
		return;
	std::optional<ipm::Plan> plan, deployFirst;
	try { plan = ipm::plan(c, path); }
	catch (const EpmException& e)
	{
		if (!ui::ask(nullptr, title, messageOf(e) + QStringLiteral("\n\nRun the deployed version of '%1'?").arg(job), true))
			return;
	}
	if (plan && !plan->changes.isEmpty())
	{
		const QString pending = bullets(plan->changes, 12);
		if (c.readOnly)
		{
			if (!ui::ask(nullptr, title, QStringLiteral("'%1' has changes that aren't deployed, but '%2' is a read-only connection, so they can't be deployed:\n%3\n\nRun the deployed version?")
					.arg(job, c.display(), pending)))
				return;
		}
		else
		{
			const int choice = ui::choose(nullptr, title, QStringLiteral("'%1' has changes that aren't deployed:\n%2\n\nDeploy them to Planning first, or run the version EPM has?").arg(job, pending),
				{ QStringLiteral("Deploy and run"), QStringLiteral("Run deployed"), QStringLiteral("Cancel") }, 0, 2);
			if (choice == 0)
				deployFirst = plan;
			else if (choice != 1)
				return;
		}
	}
	const QString forceKey = QStringLiteral("Auto Predict|%1|forceRun").arg(job), dimensionKey = QStringLiteral("Auto Predict|%1|paginatedDim").arg(job);
	const CiMap<QString> last = promptValues::load(c.folder);
	const auto run = ui::autoPredictRun(job, ipm::paginationDimensions(c, job), last.value(forceKey), last.value(dimensionKey));
	if (!run)
		return;
	CiMap<QString> values;
	values[forceKey] = run->force ? QStringLiteral("true") : QStringLiteral("false");
	values[dimensionKey] = run->dimension;
	promptValues::save(c.folder, values);
	if (ui::ensurePassword(nullptr, c))
		ui::runIpm(c, deployFirst, job, run->force, run->dimension);
}

void executeCommand()
{
	const QString title = QStringLiteral("Execute Deployed Calculation");
	const auto found = connectionForRuleTab(title);
	if (!found)
		return;
	Connection c = *found;
	const QString path = activePath();
	if (ipm::kindOf(path) != ipm::Kind::None)
		return executeIpm(c, title, path);
	const QString content = activeText();
	const auto rule = activeRule(c, title, content);
	if (!rule)
		return;
	const QString deployed = package::readDeployedRuleXml(c.folder, *rule);
	if (deployed.isNull())
		return ui::error(nullptr, title, QStringLiteral("No deployed copy of '%1' was found locally.\n\nRun 'Pull Calculations' (or deploy the rule) first.").arg(rule->rule));
	std::optional<DeployPlan> plan; // to deploy first
	if (const QString folder = graphical::ruleFolderOf(path); !folder.isNull())
	{
		QStringList pending;
		try { pending = graphical::apply(deployed, folder).changes; }
		catch (const EpmException&) { pending << QStringLiteral("(the rule's files have problems — see Deploy)"); }
		if (!pending.isEmpty() && !ui::ask(nullptr, title, QStringLiteral("'%1' is a graphical rule with changes that aren't deployed:\n%2\n\n"
				"Deploy them (to Calculation Manager), then deploy the rule to Planning from Calculation Manager. Run the deployed version now?").arg(rule->rule, bullets(pending, 1000))))
			return;
	}
	else if (package::hasUndeployedChanges(content, deployed))
	{
		if (c.readOnly)
		{
			if (!ui::ask(nullptr, title, QStringLiteral("This tab differs from the deployed version of '%1', but '%2' is a read-only connection, so the changes can't be deployed.\n\n"
					"Run the deployed version?").arg(rule->rule, c.display())))
				return;
		}
		else
		{
			bool deployFirst = false;
			if (!ui::undeployedChanges(rule->rule, deployFirst))
				return;
			if (deployFirst)
			{
				const auto edited = contentToDeploy(c, title);
				if (!edited)
					return;
				plan = planDeploy(c, *rule, *edited, DeployMethod::CmAndHp, true); // Planning's copy runs
				if (!plan)
					return;
			}
		}
	}
	if (!plan && planningPending::isPending(c.folder, rule->planType, rule->cube, rule->rule))
	{
		// NPLX: buttons that say what they do, instead of Yes / No / Cancel
		const int answer = ui::choose(nullptr, title, QStringLiteral("The last deploy of '%1' from NotePadLX reached Calculation Manager only.\n\n"
			"Unless it was deployed to Planning from Calculation Manager since, Planning will run the previous version.").arg(rule->rule),
			{ QStringLiteral("It is deployed now: execute"), QStringLiteral("Execute anyway"), QStringLiteral("Cancel") }, 2, 2);
		if (answer == 0)
			planningPending::set(c.folder, rule->planType, rule->cube, rule->rule, false);
		else if (answer != 1)
			return;
	}
	// the prompts EPM has, or those the deployment is about to give the rule
	const QString xml = plan ? package::buildRuleXml(c.folder, *rule, plan->content, {}) : deployed;
	QList<RuntimePrompt> prompts = promptsOf(xml, rule->rule);
	prompts.removeIf([](const RuntimePrompt& p) { return p.hidden; });
	CiMap<QString> values;
	if (!prompts.isEmpty())
	{
		const auto given = ui::runtimePrompts(prompts, rule->rule, promptValues::load(c.folder));
		if (!given)
			return;
		values = *given;
		promptValues::save(c.folder, values);
	}
	if (!ui::ensurePassword(nullptr, c) || (plan && !notChangedInEpm(c, title, *rule)))
		return;
	ui::execute(c, *rule, plan, values);
}

void workspaceCommand()
{
	const QString title = QStringLiteral("Toggle Folder as Workspace");
	const auto c = activeConnection();
	if (!c)
		return;
	const QString folder = paths::scriptsRoot(c->folder, c->name);
	if (workspace::contains(folder))
	{
		workspace::remove(folder);
		return;
	}
	if (!isDir(folder))
		return ui::info(nullptr, kTitle, QStringLiteral("Scripts folder not found:\n%1\n\nRun 'Pull Calculations' first to populate it.").arg(folder));
	if (workspace::add(folder))
		return;
	// a dropped folder's files are opened (an option): the command for the folder of the active file
	log(title + QStringLiteral(": the folder drop didn't add the folder, using the marker file"));
	const QString marker = join(folder, paths::workspaceSentinel);
	if (!isFile(marker))
		writeText(marker, QStringLiteral("EPM Plugin workspace marker — safe to delete\n"));
	openInNpp(marker);
	host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_CONTAININGFOLDERASWORKSPACE);
}

void deployIpm(Connection c, const QString& title, const QString& path)
{
	if (!ensureSaved(title))
		return;
	std::optional<ipm::Plan> plan;
	try { plan = ipm::plan(c, path); }
	catch (const EpmException& e) { return ui::error(nullptr, title, messageOf(e)); }
	if (!plan || !ui::ask(nullptr, title, QStringLiteral("Deploy %1 to Planning?\n\n%2%3\n\nIPM is not part of Calculation Manager: it is imported into Planning only. Only saved files are deployed.")
			.arg(plan->label(), changedList(plan->changes, QStringLiteral("Nothing changed since the last pull or deploy."), 15), noteList(plan->notes, 15))))
		return;
	if (ui::ensurePassword(nullptr, c))
		ui::runIpm(c, plan);
}

void deployRuleSet(Connection c, const QString& title, const QString& ini)
{
	if (!ensureSaved(title))
		return;
	QString app, name;
	ruleSet::Assembled a;
	try
	{
		std::tie(app, name) = ruleSet::parseIniPath(ini);
		if (!same(app, c.application))
			return ui::error(nullptr, title, QStringLiteral("'%1' belongs to application %2, but the connection '%3' is for %4.").arg(name, app, c.display(), c.application));
		a = ruleSet::assemble(c.folder, app, name, dirOf(ini));
	}
	catch (const EpmException& e) { return ui::error(nullptr, title, messageOf(e)); }
	const QString sets = a.ruleSets.size() > 1 ? QStringLiteral(" and %1 RuleSet(s) it runs").arg(a.ruleSets.size() - 1) : QString();
	if (!ui::ask(nullptr, title, QStringLiteral("Deploy the RuleSet '%1' to Calculation Manager?\n\n%2%3\n\nIt is put together from the deployed version of its %4 rule(s)%5. "
			"RuleSets are deployed to Calculation Manager only: deploy it to Planning from Calculation Manager afterwards. Only saved files are deployed.")
			.arg(name, changedList(a.changes, QStringLiteral("No settings or runtime prompts changed since the last pull or deploy."), 12), noteList(a.notes, 12)).arg(a.rules.size()).arg(sets)))
		return;
	const ScriptPath rule { app, ruleSet::folderName, name };
	if (ui::ensurePassword(nullptr, c) && notChangedInEpm(c, title, rule))
		ui::deploy(c, rule, DeployPlan::forRuleSet(a.xml));
}

void deployGraphical(Connection c, const QString& title, const QString& folder)
{
	if (!ensureSaved(title))
		return;
	const auto rule = activeRule(c, title, {});
	if (!rule)
		return;
	for (const QString& file : graphical::stepFiles(folder))
	{
		if (!isFile(file))
			continue; // apply() below reports it
		const ActiveScript step { ui::Script::CalcScript, nameOf(file), true };
		const QList<Issue> issues = validate(c, readText(file), step);
		if (issues.isEmpty())
			continue;
		const ui::ValidationAnswer answer = ui::validation(step.file, issues, true);
		if (answer.jumpTo)
		{
			openInNpp(file);
			goTo(*answer.jumpTo);
		}
		if (!answer.deployAnyway)
			return;
		log(QStringLiteral("%1: '%2' step %3 deployed despite %4 local validation issue(s)").arg(title, rule->rule, step.file).arg(issues.size()));
	}
	const QString deployed = package::readDeployedRuleXml(c.folder, *rule);
	if (deployed.isNull())
		return ui::error(nullptr, title, QStringLiteral("The pulled XML of '%1' was not found. Pull Calculations again.").arg(rule->rule));
	graphical::Applied a;
	try { a = graphical::apply(deployed, folder); }
	catch (const EpmException& e) { return ui::error(nullptr, title, messageOf(e)); }
	const QString xml = graphical::finish(a, c.folder, *rule);
	const QString ignored = a.ignored.isEmpty() ? QString() : QStringLiteral("\n\nNot part of the rule (ignored):\n") + bullets(a.ignored, 15);
	if (!ui::ask(nullptr, title, QStringLiteral("Deploy the graphical rule '%1' to Calculation Manager?\n\n%2%3\n\n"
			"Graphical rules are deployed to Calculation Manager only: deploy the rule to Planning from Calculation Manager afterwards. Only saved files are deployed.")
			.arg(rule->rule, changedList(a.changes, QStringLiteral("Nothing changed since the last pull or deploy."), 25), ignored)))
		return;
	if (ui::ensurePassword(nullptr, c) && notChangedInEpm(c, title, *rule))
		ui::deploy(c, *rule, DeployPlan::forGraphical(xml));
}

void deployCommand(std::optional<DeployMethod> method)
{
	const QString title = QStringLiteral("Deploy Active Tab");
	const auto found = connectionForRuleTab(title);
	if (!found)
		return;
	Connection c = *found;
	if (c.readOnly)
		return ui::info(nullptr, title, QStringLiteral("'%1' is a read-only connection, so deploying is disabled.\n\nTo deploy, untick Read only in Configure EPM Connection.").arg(c.display()));
	const QString path = activePath();
	if (ipm::kindOf(path) != ipm::Kind::None)
		return deployIpm(c, title, path);
	if (ruleSet::isIni(path))
		return deployRuleSet(c, title, path);
	if (const QString folder = graphical::ruleFolderOf(path); !folder.isNull())
	{
		if (graphical::isTemplateFolder(folder))
			return ui::info(nullptr, title, QStringLiteral("This is a graphical template, pulled read only: templates are changed in Calculation Manager.\n\n"
				"The values a rule passes to the template's prompts are set in that rule's 00 - Rule.ini."));
		return deployGraphical(c, title, folder);
	}
	const auto content = contentToDeploy(c, title);
	if (!content)
		return;
	const auto rule = activeRule(c, title, *content);
	if (!rule)
		return;
	const auto plan = planDeploy(c, *rule, *content, method.value_or(c.deployMethod), false);
	if (plan && ui::ensurePassword(nullptr, c) && notChangedInEpm(c, title, *rule))
		ui::deploy(c, *rule, *plan);
}

void insertVariable(const ui::PickedVariable& v, bool groovy)
{
	const NppHandle view = host().currentView();
	host().sciOn(view, SCI_BEGINUNDOACTION);
	host().sciOn(view, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(v.text.toUtf8().constData()));
	if (groovy)
	{
		// one character per byte, so that the positions are Scintilla's
		const QByteArray bytes = editor::text(view).toUtf8();
		const auto mode = host().sciOn(view, SCI_GETEOLMODE);
		const QString eol = mode == SC_EOL_CR ? QStringLiteral("\r") : mode == SC_EOL_LF ? QStringLiteral("\n") : QStringLiteral("\r\n");
		if (const auto edit = rtpsHeader::planAdd(QString::fromLatin1(bytes), v.name, eol))
			editor::replace(view, edit->start, edit->end, edit->text);
	}
	host().sciOn(view, SCI_ENDUNDOACTION);
}

void variablesCommand()
{
	const auto c = connectionForTab();
	if (!c)
		return;
	const auto dictionary = VariableDictionary::loadOrRebuild(c->folder);
	if (!dictionary || dictionary->variables.isEmpty())
		return ui::info(nullptr, QStringLiteral("Variables"), QStringLiteral("No variables found for this connection yet.\n\nRun 'Pull Calculations' to build the variable dictionary."));
	const ActiveScript script = activeScript();
	if (const auto picked = ui::variables(*c, *dictionary, script.kind, script.file))
		insertVariable(*picked, script.kind == ui::Script::Groovy);
}

void validateCommand()
{
	const QString title = QStringLiteral("Local Syntax Validation");
	ui::validationNotice();
	const ActiveScript script = activeScript();
	if (script.kind == ui::Script::None)
		return ui::info(nullptr, title, QStringLiteral("Local validation is available for Groovy (.js) and Calc script (.csc) rules."));
	auto c = connectionOfTab(); // without a connection, what needs its variables isn't checked
	if (!c)
		c = config::active();
	const QList<Issue> issues = validate(c, activeText(), script);
	if (issues.isEmpty())
		return ui::info(nullptr, title, QStringLiteral("No problems found in %1.").arg(script.file)
			+ (script.isTemplate ? QStringLiteral("\n\n(Template: functions and prompts were checked; block structure is not, as templates are fragments.)") : QString()));
	const ui::ValidationAnswer answer = ui::validation(script.file, issues, false);
	if (answer.jumpTo)
		goTo(*answer.jumpTo);
	if (answer.editRules)
		openInNpp(rulesFileFor(script.kind));
}

void navigatorCommand()
{
	if (const auto c = connectionForTab())
		ui::openNavigator(*c, [](const QString& text) {
			host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(text.toUtf8().constData()));
			host().sci(SCI_GRABFOCUS);
		});
}

QString settingsDir() // of NotePadLX: userDefineLangs is in it
{
	std::string s(static_cast<size_t>(host().npp(NPPM_GETNPPSETTINGSDIRPATH_UTF8)) + 1, '\0');
	host().npp(NPPM_GETNPPSETTINGSDIRPATH_UTF8, s.size(), reinterpret_cast<LPARAM>(s.data()));
	return QString::fromUtf8(s.c_str());
}

void aboutCommand()
{
	nplx::showAbout(NPLX_PORT_INFO, "Oracle EPM Cloud (Planning) Calculation Manager: pull, edit, validate locally, deploy and execute business rules.\n\n"
		"An independent, community project. It is not an Oracle product, and is not affiliated with, endorsed, sponsored or supported by Oracle Corporation. "
		"It only uses the REST APIs that Oracle EPM Cloud publicly exposes, with your own credentials and the permissions of your EPM account.\n\n"
		"GNU General Public License v3.0", ui::mainWindow());
}

void installLanguage()
{
	if (!PluginSettings::current().installCalcScriptLanguage)
		return;
	const calcLanguage::Installed r = calcLanguage::ensureInstalled(settingsDir(), log);
	if (r.installed)
	{
		QStringList others = r.othersForCsc;
		for (QString& o : others)
			o = QStringLiteral("'%1'").arg(o);
		ui::info(nullptr, kTitle, QStringLiteral("The '%1' language (with a dark mode version) was installed for .csc files: Essbase functions, commands, SET options, member names, runtime prompts and "
			"FIX/IF/LOOP folding.\n\nRestart NotePadLX to start using it.").arg(calcLanguage::name)
			+ (others.isEmpty() ? QString() : QStringLiteral("\n\nThese user languages are also set for .csc files: %1. Remove \"csc\" from their extension (Language › User Defined Language › "
				"Define your language…) so NotePadLX uses %2.").arg(others.join(QStringLiteral(", ")), calcLanguage::name)));
	}
	else if (r.updated)
		ui::info(nullptr, kTitle, QStringLiteral("The '%1' language was updated by this version of %2.\n\nRestart NotePadLX to see the new colours.").arg(calcLanguage::name, kTitle));
}

QList<toolbar::Item> connectionItems()
{
	QList<toolbar::Item> items;
	const auto active = config::active();
	for (const Connection& c : config::all())
		items.append({ c.display(), active && config::sameFolder(active->folder, c.folder) });
	return items;
}

QList<toolbar::Item> deployItems()
{
	auto c = connectionOfTab();
	if (!c)
		c = config::active();
	const DeployMethod def = c ? c->deployMethod : DeployMethod::CmOnly;
	QList<toolbar::Item> items;
	for (DeployMethod m : { DeployMethod::CmOnly, DeployMethod::CmAndHp })
		items.append({ deployMethodShort(m) + (m == def ? QStringLiteral(" (Connection Default)") : QString()) });
	return items;
}

void ready()
{
	g_ready = true;
	comments::attach();
	toolbar::addMenu(g_items[cmdConnections]._cmdID, connectionItems, [](int i) {
		safely("Select EPM Connection", [i] {
			const QList<Connection> all = config::all();
			if (i < 0 || i >= all.size())
				return;
			config::setActive(all[i].folder);
			updateStatusBar();
			updateDeploy();
		});
	}, QStringLiteral("No connections configured"), true);
	toolbar::addMenu(g_items[cmdDeploy]._cmdID, deployItems, [](int i) { safely("Deploy Active Tab", [i] { deployCommand(DeployMethod(i)); }); }, {}, false);
	updateStatusBar();
	updateDeploy();
	safely("Calc Script language", installLanguage);
}

void initMenu()
{
	static bool done = false;
	if (done)
		return;
	done = true;
	const auto item = [](Command c, const char* name, PFUNCPLUGINCMD fn) {
		nplx::setItemName(g_items[c], name);
		g_items[c]._pFunc = fn;
	};
	item(cmdConnections, "Configure EPM Connection", [] { safely("Configure EPM Connection", configureConnections); });
	item(cmdPull, "Pull Calculations", [] { safely("Pull Calculations", pullCommand); });
	item(cmdExecute, "Execute Deployed Calculation", [] { safely("Execute Deployed Calculation", executeCommand); });
	item(cmdWorkspace, "Toggle Folder as Workspace", [] { safely("Toggle Folder as Workspace", workspaceCommand); });
	item(cmdDeploy, "Deploy Active Tab", [] { safely("Deploy Active Tab", [] { deployCommand(std::nullopt); }); });
	item(cmdVariables, "Variables", [] { safely("Variables", variablesCommand); });
	item(cmdValidate, "Local Syntax Validation", [] { safely("Local Syntax Validation", validateCommand); });
	item(cmdNavigator, "Dimension Navigator", [] { safely("Dimension Navigator", navigatorCommand); });
	item(cmdSettings, "Configure…", [] {
		safely("Configure", [] {
			ui::settings(settingsDir(), openInNpp, log);
			updateStatusBar();
			updateDeploy();
		});
	});
	item(cmdAbout, "About CalcStudio…", [] { safely("About", aboutCommand); });
}

void addToolbarButtons()
{
	static const std::pair<Command, const char*> buttons[] = { { cmdConnections, "gear" }, { cmdPull, "download" }, { cmdWorkspace, "folder_view" }, { cmdVariables, "variables" },
		{ cmdNavigator, "tree" }, { cmdValidate, "check_list" }, { cmdDeploy, "upload" }, { cmdExecute, "play" } };
	for (const auto& [command, name] : buttons)
	{
		nplx::addToolbarIcon(g_items[command]._cmdID, QString::fromLatin1(name));
	}
}

void onNotify(const SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_TBMODIFICATION:
			addToolbarButtons();
			break;
		case NPPN_READY:
			nplx::post(ready);
			break;
		case NPPN_BUFFERACTIVATED:
		case NPPN_LANGCHANGED:
			if (!g_ready)
				break;
			updateStatusBar();
			updateDeploy();
			try
			{
				if (const auto c = connectionOfTab())
					ui::navigatorFollows(*c);
			}
			catch (const std::exception& e) { log(QStringLiteral("navigator: ") + messageOf(e)); }
			break;
		case NPPN_SHUTDOWN:
			g_ready = false;
			ui::closeNavigator();
			tasks::stop();
			break;
		default:
			if (g_ready)
				try { autoComplete::notify(n); }
				catch (const std::exception& e) { log(QStringLiteral("completion: ") + messageOf(e)); }
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return 1; }

FuncItem* menuItems()
{
	config::setDir(QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/CalcStudioEPM"));
	initMenu();
	return g_items;
}

} // namespace

NPLX_PLUGIN_ENTRY_POINTS("CalcStudio for Oracle EPM", menuItems(), cmdCount, onNotify, onMessage)
