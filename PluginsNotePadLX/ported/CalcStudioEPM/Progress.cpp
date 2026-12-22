// The steps of a pull, a deployment or a run, while they happen. GPL v3, see CalcStudioEPM.cpp.

#include "Ui.h"

#include <QCloseEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QTextEdit>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "NplxTheme.h"

namespace calc::ui
{

namespace
{

QString cloudName(const Connection& c) { return blank(c.name) ? QStringLiteral("EPM Cloud") : c.name; }

class Progress : public Window
{
public:
	enum class State { Pending, Running, Done, Warning, Failed };

	Progress(const QString& title, const QString& headline, const QString& failHeadline, const QStringList& steps, bool withResponse = false)
		: Window("Progress", title, nullptr), _steps(steps), _failHeadline(failHeadline), _states(steps.size(), State::Pending)
	{
		auto* v = new QVBoxLayout(this);
		_headline = heading(headline);
		_headline->setObjectName(QStringLiteral("headline"));
		_headline->setWordWrap(true);
		v->addWidget(_headline);
		auto* rows = new QGridLayout;
		rows->setColumnStretch(1, 1);
		rows->setContentsMargins(4, 4, 0, 4);
		for (int i = 0; i < steps.size(); ++i)
		{
			auto* icon = new QLabel;
			icon->setFixedWidth(24);
			icon->setAlignment(Qt::AlignCenter);
			QLabel* text = wrapped(steps[i]);
			text->setObjectName(QStringLiteral("step%1").arg(i));
			rows->addWidget(icon, i, 0);
			rows->addWidget(text, i, 1);
			_icons.append(icon);
			_texts.append(text);
			setState(i, State::Pending);
		}
		v->addLayout(rows);
		_summary = wrapped(QString());
		_summary->setObjectName(QStringLiteral("summary"));
		_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
		v->addWidget(_summary);
		_alert = wrapped(QString());
		_alert->setObjectName(QStringLiteral("alert"));
		_alert->setStyleSheet(QStringLiteral("color: %1; border: 1px solid %1; padding: 6px; font-weight: bold;").arg(nplx::errorColor().name()));
		_alert->hide();
		v->addWidget(_alert);
		if (withResponse)
		{
			_responseLink = link(QStringLiteral("Response ▴"), [this] { showResponse(!_response->isVisible()); });
			_responseLink->hide();
			v->addWidget(_responseLink);
			_response = new QPlainTextEdit;
			_response->setObjectName(QStringLiteral("response"));
			_response->setReadOnly(true);
			_response->setFont(monospace());
			_response->hide();
			v->addWidget(_response, 1);
		}
		_details = link(QStringLiteral("Show details ▾"), [this] { showDetails(!_log->isVisible()); });
		_details->setObjectName(QStringLiteral("details"));
		_close = button(QStringLiteral("Close"), [this] { accept(); }, "close");
		_close->setEnabled(false); // until the work ends
		v->addLayout(buttonRow({ _close }, { _details }));
		_log = new QTextEdit;
		_log->setObjectName(QStringLiteral("log"));
		_log->setReadOnly(true);
		_log->setFont(monospace());
		_log->hide();
		v->addWidget(_log, 2);
		_end = new QWidget; // takes the height while no box is open
		v->addWidget(_end, 1);
		QObject::connect(&_spinner, &QTimer::timeout, this, [this] {
			_frame = (_frame + 1) % 10;
			bool running = false;
			for (int i = 0; i < _states.size(); ++i)
				if (_states[i] == State::Running)
				{
					_icons[i]->setText(spinner());
					running = true;
				}
			if (_finished && !running)
				_spinner.stop();
		});
		initialSize(560, 0);
		fitHeight();
	}

	bool runAll()
	{
		_spinner.start(80);
		QTimer::singleShot(0, this, [this] {
			tasks::run([this] { // the window can't close before the work ends
				std::exception_ptr failure;
				try { work([this](const QString& m) { gui([this, m] { append(m); }); }); }
				catch (...) { failure = std::current_exception(); }
				tasks::inGui([this, failure] { finish(failure); });
			});
		});
		exec();
		return _succeeded;
	}

	void reject() override { if (_finished) Window::reject(); }
	void closeEvent(QCloseEvent* e) override { if (_finished) Window::closeEvent(e); else e->ignore(); }

protected:
	virtual void work(const Log& log) = 0;       // in the thread
	virtual void succeeded() = 0;
	virtual void failed(const std::exception_ptr&) {}
	virtual int failedStep(const std::exception_ptr&, int current) { return current; }

	void gui(std::function<void()> fn) { tasks::inGui(std::move(fn)); }
	// from the thread: a step begins, the ones before are done
	void started(int step)
	{
		gui([this, step] {
			if (_finished || step < 0 || step >= _steps.size())
				return;
			for (int i = qMax(_current, 0); i < step; ++i)
				if (!_parallel.contains(i))
					setState(i, State::Done);
			_current = step;
			if (!_parallel.contains(step))
				setState(step, State::Running);
		});
	}
	void parallelStatus(int i, const QString& text)
	{
		gui([this, i, text] {
			if (!_parallelDone.contains(i))
				setState(i, State::Running, text);
		});
	}
	void parallelDone(int i, State s, const QString& text)
	{
		gui([this, i, s, text] {
			_parallelDone.insert(i);
			setState(i, s, text);
		});
	}

	void setState(int i, State s, const QString& suffix = {})
	{
		_states[i] = s;
		static const char* icons[] = { "○", "", "✔", "⚠", "✘" };
		const QColor colors[] = { grayColor(), nplx::infoColor(), nplx::successColor(), warningColor(), nplx::errorColor() };
		_icons[i]->setText(s == State::Running ? spinner() : qs(icons[int(s)]));
		_icons[i]->setStyleSheet(nplx::textColorSheet(colors[int(s)]));
		_texts[i]->setStyleSheet(s == State::Pending ? nplx::textColorSheet(grayColor()) : s == State::Running ? QStringLiteral("font-weight: bold;") : QString());
		if (!suffix.isNull())
			_texts[i]->setText(_steps[i] + QStringLiteral(" — ") + suffix);
	}
	void setHeadline(const QString& text, const QColor& c)
	{
		_headline->setText(text);
		_headline->setStyleSheet(nplx::textColorSheet(c));
	}
	void setHeadline(const QString& text, bool warnings) { setHeadline(text, warnings ? warningColor() : nplx::successColor()); }
	void setSummary(const QString& text) { _summary->setText(text); }
	void setAlert(const QString& text)
	{
		_alert->setText(text);
		_alert->setVisible(!text.isEmpty());
	}
	void setResponse(const QString& text)
	{
		_response->setPlainText(text.isEmpty() ? QStringLiteral("(no response)") : lf(text));
		_responseLink->show();
		showResponse(true);
	}

	QSet<int> _parallel;                         // rows with a state of their own
	QString _failure;

private:
	QString spinner() const { return QStringLiteral("⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏").mid(_frame, 1); }

	QToolButton* link(const QString& text, std::function<void()> clicked)
	{
		auto* b = new QToolButton;
		b->setText(text);
		b->setAutoRaise(true);
		QObject::connect(b, &QToolButton::clicked, this, [clicked = std::move(clicked)] { clicked(); });
		return b;
	}

	void finish(const std::exception_ptr& failure)
	{
		_finished = true;
		if (!failure)
		{
			_succeeded = true;
			for (int i = 0; i < _steps.size(); ++i)
				if (!_parallelDone.contains(i))
					setState(i, State::Done);
			succeeded();
		}
		else
		{
			try { std::rethrow_exception(failure); }
			catch (const std::exception& e) { _failure = messageOf(e); }
			catch (...) { _failure = QStringLiteral("unknown error"); }
			append(QStringLiteral("ERROR: ") + _failure);
			const int step = qBound(0, failedStep(failure, _current), int(_steps.size()) - 1);
			setState(step, State::Failed);
			setHeadline(_failHeadline, nplx::errorColor());
			setSummary(QStringLiteral("Stopped at \"%1\": %2").arg(_steps[step], oneLine(_failure)));
			showDetails(true);
			failed(failure);
		}
		_close->setEnabled(true);
		_close->setDefault(true);
		_close->setFocus();
		fitHeight();
	}

	void append(const QString& message)
	{
		const QString m = message.trimmed();
		const auto starts = [&m](const char* s) { return m.startsWith(QLatin1String(s), Qt::CaseInsensitive); };
		const bool isError = starts("ERROR") || starts("[WARN]") || starts("[ERROR]");
		const bool isSuccess = starts("Pull complete") || starts("Scripts ready") || (starts("Rule '") && m.contains(QLatin1String("deployed")));
		const bool isOutput = m.startsWith(QStringLiteral("»")) || m.startsWith(QStringLiteral("────"));
		QTextCharFormat f;
		if (isError || isSuccess || isOutput)
			f.setForeground(isError ? nplx::errorColor() : isSuccess ? nplx::successColor() : nplx::infoColor());
		QTextCursor c(_log->document());
		c.movePosition(QTextCursor::End);
		c.insertText(QStringLiteral("[%1] %2\n").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), message), f);
		if (_log->isVisible())
			_log->verticalScrollBar()->setValue(_log->verticalScrollBar()->maximum());
	}

	void showDetails(bool on)
	{
		_log->setVisible(on);
		_details->setText(on ? QStringLiteral("Hide details ▴") : QStringLiteral("Show details ▾"));
		if (on)
			_log->verticalScrollBar()->setValue(_log->verticalScrollBar()->maximum());
		fitHeight();
	}
	void showResponse(bool on)
	{
		_response->setVisible(on);
		_responseLink->setText(on ? QStringLiteral("Response ▴") : QStringLiteral("Response ▾"));
		fitHeight();
	}
	void fitHeight()
	{
		const bool box = !_log->isHidden() || (_response && !_response->isHidden());
		_end->setVisible(!box);
		layout()->activate();
		const int natural = qMax(layout()->totalHeightForWidth(width()), layout()->minimumSize().height());
		resize(width(), box ? qMax(height(), natural + 160) : natural);
	}

	QStringList _steps;
	QString _failHeadline;
	QList<State> _states;
	QList<QLabel*> _icons, _texts;
	QLabel* _headline = nullptr;
	QLabel* _summary = nullptr;
	QLabel* _alert = nullptr;
	QToolButton* _responseLink = nullptr;
	QToolButton* _details = nullptr;
	QPlainTextEdit* _response = nullptr;
	QTextEdit* _log = nullptr;
	QWidget* _end = nullptr;
	QPushButton* _close = nullptr;
	QTimer _spinner;
	int _frame = 0, _current = -1;
	bool _finished = false, _succeeded = false;
	QSet<int> _parallelDone;
};

// ---- deploy

QString actionNeededText(const QString& rule, const DeployPlan& plan)
{
	return plan.actionNeeded()
		? QStringLiteral("ACTION NEEDED: open Calculation Manager and deploy '%1' to Planning.\nIt uses complex templates, which only Calculation Manager can deploy to Planning, "
			"so Planning still runs the previous version.").arg(rule)
		: QStringLiteral("ACTION NEEDED: Planning still runs the previous version of '%1'. Deploy it to Planning from Calculation Manager, or with 'Deploy CM+HP'.").arg(rule);
}

class DeployWindow : public Progress
{
public:
	DeployWindow(const Connection& c, const ScriptPath& rule, const DeployPlan& plan)
		: Progress(QStringLiteral("Deploy — ") + rule.rule, QStringLiteral("Deploying '%1' to %2 (%3)…").arg(rule.rule, cloudName(c), plan.targets()), QStringLiteral("Deploy failed"),
			{ QStringLiteral("Build the deployment package"), QStringLiteral("Upload the package to EPM Cloud"),
				plan.isRuleSet ? QStringLiteral("Import the RuleSet into Calculation Manager")
					: plan.includesPlanning() ? QStringLiteral("Import the rule into Calculation Manager and Planning") : QStringLiteral("Import the rule into Calculation Manager"),
				QStringLiteral("Remove the temporary snapshot from EPM Cloud") }),
		_c(c), _rule(rule), _plan(plan)
	{
	}

protected:
	void work(const Log& log) override
	{
		const DeploySteps step = [this](DeployStep s) { started(int(s)); };
		_result = _plan.isRuleSet ? deployRuleSet(_c, _rule.planType, _rule.rule, _plan, log, step) : deployRule(_c, _rule, _plan, log, step);
	}
	void succeeded() override
	{
		if (!_result.jobId.isEmpty())
			setState(int(DeployStep::Import), State::Done, QStringLiteral("job ") + _result.jobId);
		const bool warnings = !_result.cleanupError.isNull() || _plan.actionNeeded();
		if (!_result.cleanupError.isNull())
			setState(int(DeployStep::CleanUp), State::Warning, QStringLiteral("could not remove it (see details)"));
		setHeadline(warnings ? QStringLiteral("Deploy complete, with warnings") : QStringLiteral("Deploy complete"), warnings);
		setSummary(QStringLiteral("'%1' (%2%3) is now deployed to %4: %5.").arg(_rule.rule, _rule.planType, _plan.isRuleSet ? QStringLiteral(" RuleSet") : QStringLiteral(" / ") + _rule.cube, cloudName(_c), _plan.targets())
			+ (_plan.inlinedTemplates.isEmpty() ? QString() : QStringLiteral("\nPlanning copy built with %1 template(s) inlined.").arg(_plan.inlinedTemplates.size()))
			+ (_plan.isRuleSet ? QStringLiteral("\nDeploy it to Planning from Calculation Manager when you want Planning to run this version.") : QString())
			+ (_result.importDetails.isNull() ? QString() : QStringLiteral("\nEPM Cloud reported: ") + _result.importDetails));
		if (_plan.actionNeeded())
			setAlert(actionNeededText(_rule.rule, _plan));
	}

private:
	Connection _c;
	ScriptPath _rule;
	DeployPlan _plan;
	DeployResult _result;
};

// ---- run

class ExecuteWindow : public Progress
{
public:
	ExecuteWindow(const Connection& c, const ScriptPath& rule, const std::optional<DeployPlan>& deployFirst, const CiMap<QString>& values)
		: Progress(QStringLiteral("Execute — ") + rule.rule, QStringLiteral("Running '%1' in %2…").arg(rule.rule, cloudName(c)), QStringLiteral("Execution failed"),
			(deployFirst ? QStringList { QStringLiteral("Deploy your changes to EPM Cloud") } : QStringList())
				+ QStringList { QStringLiteral("Start the rule in EPM Cloud"), QStringLiteral("Wait for the rule to finish") }, true),
		_c(c), _rule(rule), _plan(deployFirst), _values(values)
	{
	}

protected:
	int row(ExecuteStep s) const { return _plan ? int(s) : int(s) - 1; }
	void work(const Log& log) override
	{
		if (_plan)
		{
			started(row(ExecuteStep::Deploy));
			log(QStringLiteral("──── Deploying your changes ────"));
			_deployed = deployRule(_c, _rule, *_plan, log, {});
			log(QStringLiteral("──── Executing ────"));
		}
		QJsonObject parameters;
		for (const auto& [name, value] : _values)
			parameters.insert(name, value);
		_result = executeJob(_c, QStringLiteral("RULES"), _rule.rule, parameters, QStringLiteral("Rule"), log, [this](ExecuteStep s) { started(row(s)); });
	}
	void succeeded() override
	{
		if (_plan)
		{
			const bool warning = !_deployed.cleanupError.isNull();
			setState(row(ExecuteStep::Deploy), warning ? State::Warning : State::Done, (_deployed.jobId.isEmpty() ? QStringLiteral("deployed") : QStringLiteral("import job ") + _deployed.jobId)
				+ (warning ? QStringLiteral("; temporary snapshot not removed (see details)") : QString()));
		}
		setState(row(ExecuteStep::Run), State::Done, QStringLiteral("%1 (job %2)").arg(_result.statusText).arg(_result.jobId));
		setHeadline(QStringLiteral("'%1' completed").arg(_rule.rule), false);
		setSummary(QStringLiteral("Job %1 finished: %2.").arg(_result.jobId).arg(_result.statusText) + (!_plan ? QString()
			: _plan->includesPlanning() ? QStringLiteral("\nYour changes were deployed to Calculation Manager and Planning before running.")
				: QStringLiteral("\nYour changes were deployed to Calculation Manager only; Planning ran its previous version.")));
		if (_plan && !_plan->includesPlanning())
			setAlert(actionNeededText(_rule.rule, *_plan));
		setResponse(_result.response);
	}
	void failed(const std::exception_ptr& failure) override
	{
		// the rule ran but failed: what it returned usually explains why
		try { std::rethrow_exception(failure); }
		catch (const RuleFailed& f) { setResponse(f.result.response); }
		catch (...) {}
	}

private:
	Connection _c;
	ScriptPath _rule;
	std::optional<DeployPlan> _plan;
	CiMap<QString> _values;
	DeployResult _deployed;
	ExecuteResult _result;
};

// ---- IPM: deploy, run an Auto Predict job, or both

class IpmWindow : public Progress
{
public:
	IpmWindow(const Connection& c, const std::optional<ipm::Plan>& plan, const QString& job, bool force, const QString& dimension)
		: Progress(job.isEmpty() ? QStringLiteral("Deploy — ") + plan->artifact : QStringLiteral("Execute — ") + job,
			job.isEmpty() ? QStringLiteral("Deploying %1 to %2 (Planning)…").arg(plan->label(), cloudName(c)) : QStringLiteral("Running Auto Predict '%1' in %2…").arg(job, cloudName(c)),
			job.isEmpty() ? QStringLiteral("Deploy failed") : QStringLiteral("Execution failed"), rows(plan, job), !job.isEmpty()),
		_c(c), _plan(plan), _job(job), _dimension(dimension), _force(force)
	{
	}

protected:
	static QStringList rows(const std::optional<ipm::Plan>& plan, const QString& job)
	{
		QStringList s;
		if (plan)
			s = QStringList { QStringLiteral("Build the deployment package"), QStringLiteral("Upload the package to EPM Cloud"), QStringLiteral("Import %1 into Planning").arg(plan->label()),
				QStringLiteral("Remove the temporary snapshot from EPM Cloud") };
		if (!job.isEmpty())
			s += QStringList { QStringLiteral("Start the Auto Predict job in EPM Cloud"), QStringLiteral("Wait for the job to finish") };
		return s;
	}
	int offset() const { return _plan ? 4 : 0; }
	void work(const Log& log) override
	{
		if (_plan)
		{
			_deployed = ipm::deploy(_c, *_plan, log, [this](DeployStep s) { started(int(s)); });
			if (!_job.isEmpty())
				log(QStringLiteral("──── Executing ────"));
		}
		if (!_job.isEmpty())
			_ran = ipm::runAutoPredict(_c, _job, _force, _dimension, log, [this](ExecuteStep s) { started(offset() + int(s) - 1); });
	}
	void succeeded() override
	{
		bool warnings = false;
		QStringList summary;
		if (_plan)
		{
			if (!_deployed.jobId.isEmpty())
				setState(int(DeployStep::Import), State::Done, QStringLiteral("job ") + _deployed.jobId);
			if (!_deployed.cleanupError.isNull())
			{
				setState(int(DeployStep::CleanUp), State::Warning, QStringLiteral("could not remove it (see details)"));
				warnings = true;
			}
			const QString label = _plan->label();
			summary << label.left(1).toUpper() + label.mid(1) + QStringLiteral(" is now deployed to %1 (Planning).").arg(cloudName(_c))
					+ (_deployed.importDetails.isNull() ? QString() : QStringLiteral("\nEPM Cloud reported: ") + _deployed.importDetails);
		}
		if (!_job.isEmpty())
		{
			setState(offset() + 1, State::Done, QStringLiteral("%1 (job %2)").arg(_ran.statusText).arg(_ran.jobId));
			summary << QStringLiteral("Job %1 finished: %2.").arg(_ran.jobId).arg(_ran.statusText);
			setResponse(_ran.response);
		}
		setHeadline(!_job.isEmpty() ? QStringLiteral("'%1' completed").arg(_job) + (warnings ? QStringLiteral(", with warnings") : QString())
			: warnings ? QStringLiteral("Deploy complete, with warnings") : QStringLiteral("Deploy complete"), warnings);
		setSummary(summary.join(QLatin1Char('\n')));
	}
	void failed(const std::exception_ptr& failure) override
	{
		try { std::rethrow_exception(failure); }
		catch (const RuleFailed& f) { if (!_job.isEmpty()) setResponse(f.result.response); }
		catch (...) {}
	}

private:
	Connection _c;
	std::optional<ipm::Plan> _plan;
	QString _job, _dimension;
	bool _force;
	DeployResult _deployed;
	ExecuteResult _ran;
};

// ---- pull

class PullWindow : public Progress
{
public:
	PullWindow(const Connection& c, const PullOptions& o)
		: Progress(QStringLiteral("Pull Calculations — ") + cloudName(c),
			(o.calculations ? QStringLiteral("Pulling calculation scripts from %1…") : !o.metadata ? QStringLiteral("Pulling IPM configuration from %1…")
				: QStringLiteral("Updating variables") + (o.dimensions ? QStringLiteral(" and dimensions") : QString()) + (o.ipm ? QStringLiteral(" and IPM") : QString()) + QStringLiteral(" from %1…")).arg(cloudName(c)),
			QStringLiteral("Pull failed"), labels(o)),
		_c(c), _o(o), _rows(rows(o))
	{
		if (o.metadata)
			_parallel.insert(row(PullStep::Metadata));
	}

protected:
	static QList<PullStep> rows(const PullOptions& o)
	{
		QList<PullStep> r;
		if (o.calculations)
			r = { PullStep::RequestExport, PullStep::WaitForExport, PullStep::Download, PullStep::CleanUp, PullStep::ExtractScripts };
		if (o.metadata)
			r << PullStep::Metadata;
		if (o.ipm)
			r << PullStep::Ipm;
		return r;
	}
	static QStringList labels(const PullOptions& o)
	{
		QStringList l;
		for (const PullStep s : rows(o))
			switch (s)
			{
				case PullStep::RequestExport: l << QStringLiteral("Request an export from EPM Cloud"); break;
				case PullStep::WaitForExport: l << QStringLiteral("Wait for EPM Cloud to prepare the export"); break;
				case PullStep::Download: l << QStringLiteral("Download the export"); break;
				case PullStep::CleanUp: l << QStringLiteral("Remove the temporary export from EPM Cloud"); break;
				case PullStep::ExtractScripts: l << QStringLiteral("Extract the calculation scripts"); break;
				case PullStep::Ipm: l << QStringLiteral("Export IPM configuration, calendars and events, and extract them"); break;
				case PullStep::Metadata:
					l << (o.calculations ? QStringLiteral("In parallel: ") : QStringLiteral("Download "))
							+ (o.dimensions ? QStringLiteral("variables, dimensions and members") : QStringLiteral("substitution and user variables"));
					break;
			}
		return l;
	}
	int row(PullStep s) const { return int(_rows.indexOf(s)); }

	static bool metadataWarning(const MetadataResult& m) { return !m.variablesError.isNull() || !m.dimensionsError.isNull(); }
	static QString metadataText(const MetadataResult& m)
	{
		QStringList parts { m.variablesError.isNull() ? QStringLiteral("%1 substitution, %2 user variables").arg(m.substitution).arg(m.user) : QStringLiteral("variables failed") };
		if (m.dimensionsRequested)
			parts << (m.dimensionsError.isNull() ? QStringLiteral("%1 dimensions, %2 members").arg(m.dimensions).arg(number(m.members))
				: m.dimensions > 0 ? QStringLiteral("%1 dimensions, some failed").arg(m.dimensions) : QStringLiteral("dimensions failed"));
		return parts.join(QStringLiteral("; "));
	}

	void work(const Log& log) override
	{
		_result = pullCalculations(_c, _o, log, [this](PullStep s) { started(row(s)); },
			[this](const QString& s) { parallelStatus(row(PullStep::Metadata), s); },
			[this](const MetadataResult& m) { parallelDone(row(PullStep::Metadata), metadataWarning(m) ? State::Warning : State::Done, metadataText(m)); });
	}
	int failedStep(const std::exception_ptr& failure, int current) override
	{
		try { std::rethrow_exception(failure); }
		catch (const PullException& e) { return qMax(row(e.step), 0); }
		catch (...) { return current; }
	}
	void failed(const std::exception_ptr& failure) override
	{
		try { std::rethrow_exception(failure); }
		catch (const PullException& e)
		{
			if (row(PullStep::CleanUp) >= 0)
				setState(row(PullStep::CleanUp), e.cleanupError.isNull() ? State::Done : State::Warning, e.cleanupError.isNull() ? QStringLiteral("removed") : QStringLiteral("could not remove it (see details)"));
		}
		catch (...) {}
	}

	bool showIpm(QString& summary)
	{
		if (!_o.ipm)
			return false;
		const int r = row(PullStep::Ipm);
		if (!_result.ipm || !_result.ipmError.isNull())
		{
			setState(r, State::Warning, QStringLiteral("failed (see details)"));
			summary = QStringLiteral("\nIPM: ") + (_result.ipmError.isNull() ? QStringLiteral("not pulled") : _result.ipmError);
			return true;
		}
		const IpmPullResult& p = *_result.ipm;
		const QString text = plural(p.jobs, QStringLiteral("Auto Predict job")) + QStringLiteral(", ") + plural(p.calendars, QStringLiteral("calendar")) + (p.events ? QStringLiteral(", events") : QString());
		const bool warning = p.skipped > 0 || !p.cleanupError.isNull();
		setState(r, warning ? State::Warning : State::Done, text + (p.skipped > 0 ? QStringLiteral("; %1 skipped").arg(p.skipped) : QString())
				+ (p.cleanupError.isNull() ? QString() : QStringLiteral("; export not removed from EPM")));
		summary = QStringLiteral("\nIPM (%1) is ready to edit in %2").arg(text, p.folder);
		return warning;
	}

	void succeeded() override
	{
		const bool metaWarning = _result.metadata && metadataWarning(*_result.metadata);
		const QString metaError = !metaWarning ? QString() : _result.metadata->variablesError.isNull() ? _result.metadata->dimensionsError : _result.metadata->variablesError;
		QString ipmText;
		bool warnings = showIpm(ipmText) || metaWarning;
		if (!_o.calculations)
		{
			setHeadline((_o.metadata ? QStringLiteral("Update complete") : QStringLiteral("Pull complete")) + (warnings ? QStringLiteral(", with warnings") : QString()), warnings);
			setSummary((!_o.metadata ? QString() : metaWarning ? metaError + QStringLiteral(" (see details; the previous data is kept).\n")
				: QStringLiteral("The variables%1 are up to date.\n").arg(_o.dimensions ? QStringLiteral(", dimensions and members") : QString()))
				+ QStringLiteral("The calculation scripts were left as they are.") + ipmText);
			return;
		}
		const int extracted = row(PullStep::ExtractScripts);
		if (_result.copied == 0)
			setState(extracted, State::Warning, QStringLiteral("no scripts found"));
		else if (_result.skipped > 0)
			setState(extracted, State::Warning, QStringLiteral("%1 extracted, %2 skipped").arg(_result.copied).arg(_result.skipped));
		else
			setState(extracted, State::Done, QStringLiteral("%1 scripts, %2 variables").arg(_result.copied).arg(_result.variables));
		if (!_result.cleanupError.isNull())
			setState(row(PullStep::CleanUp), State::Warning, QStringLiteral("could not remove it (see details)"));
		warnings = warnings || _result.copied == 0 || _result.skipped > 0 || !_result.cleanupError.isNull();
		setHeadline(warnings ? QStringLiteral("Pull complete, with warnings") : QStringLiteral("Pull complete"), warnings);
		QString changes; // in EPM since the previous pull, this computer's own deployments aside
		if (_result.changesChecked && _result.previousPull.isValid())
		{
			const QString when = shortDate(_result.previousPull);
			const int n = int(_result.changedSincePull.size());
			changes = n == 0 ? QStringLiteral("\nNo calculations had changed in EPM since your last pull (%1).").arg(when)
				: QStringLiteral("\n%1 changed in EPM since your last pull (%2): ").arg(plural(n, QStringLiteral("calculation")), when) + _result.changedSincePull.mid(0, 5).join(QStringLiteral(", "))
					+ (n > 5 ? QStringLiteral(" and %1 more (see details).").arg(n - 5) : QStringLiteral("."));
		}
		setSummary((_result.copied == 0 ? QStringLiteral("No calculation scripts were found in the export. Show details for the full log.")
			: QStringLiteral("%1 scripts are ready in %2").arg(_result.copied).arg(_result.scriptsDir)
				+ (_result.skipped > 0 ? QStringLiteral("\n%1 artifacts could not be extracted — show details for the list.").arg(_result.skipped) : QString())
				+ changes + (metaWarning ? QStringLiteral("\nValidation metadata: %1 (see details; the previous data is kept).").arg(metaError) : QString()) + ipmText));
	}

private:
	Connection _c;
	PullOptions _o;
	QList<PullStep> _rows;
	PullResult _result;
};

} // namespace

bool pull(const Connection& c, const PullOptions& options) { return PullWindow(c, options).runAll(); }
void deploy(const Connection& c, const ScriptPath& rule, const DeployPlan& plan) { DeployWindow(c, rule, plan).runAll(); }
void execute(const Connection& c, const ScriptPath& rule, const std::optional<DeployPlan>& deployFirst, const CiMap<QString>& values) { ExecuteWindow(c, rule, deployFirst, values).runAll(); }
void runIpm(const Connection& c, const std::optional<ipm::Plan>& plan, const QString& job, bool force, const QString& dimension) { IpmWindow(c, plan, job, force, dimension).runAll(); }

} // namespace calc::ui
