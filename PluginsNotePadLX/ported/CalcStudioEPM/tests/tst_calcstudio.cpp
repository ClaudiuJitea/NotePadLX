// Upstream's tests (CalcStudioEPM.Tests), in Qt Test: what needs neither NotePadLX nor EPM. GPL v3, see CalcStudioEPM.cpp.
// The fixtures are upstream's: a part of Oracle's EPBCS demo export and a made-up IPM package.

#include <QtTest>

#include "../CsXml.h"
#include "../Ipm.h"
#include "../Rules.h"
#include "../Validation.h"

using namespace calc;

namespace
{

const QString fixtures = QStringLiteral(CALCSTUDIO_FIXTURES);

QString show(const QList<Change>& changes)
{
	QStringList l;
	for (const Change& c : changes)
		l << c.relative + QStringLiteral(": ") + c.reason;
	return l.join(QLatin1Char('\n'));
}

QStringList rules(const QList<Issue>& issues)
{
	QStringList l;
	for (const Issue& i : issues)
		l << i.rule;
	return l;
}
bool anyError(const QList<Issue>& issues) { return std::any_of(issues.begin(), issues.end(), [](const Issue& i) { return i.isError(); }); }
QStringList sorted(QStringList l) { l.sort(); return l; }

QList<Issue> calcIssues(const char* s) { return validateCalcScript(QString::fromUtf8(s), CalcCatalog::defaults()); }
QList<Issue> groovyIssues(const char* s) { return validateGroovy(QString::fromUtf8(s), GroovyRules::defaults()); }

QJsonObject mapping(const QString& xml) { return QJsonDocument::fromJson(valueOf(child(parseXml(xml), "MLModelMapping")).toUtf8()).object(); }
QJsonObject feature(const QJsonObject& m, const char* group, const char* name)
{
	for (const QJsonValue& f : m[QLatin1String(group)][QLatin1String("feature")].toArray())
		if (f[QLatin1String("featureName")].toString() == QLatin1String(name))
			return f.toObject();
	return {};
}
QStringList strings(const QJsonValue& array)
{
	QStringList l;
	for (const QJsonValue& v : array.toArray())
		l << v.toString();
	return l;
}
QStringList members(const QJsonObject& f, const char* dimension)
{
	for (const QJsonValue& d : f[QLatin1String("dimMappings")].toArray())
		if (d[QLatin1String("dimension")].toString() == QLatin1String(dimension))
			return strings(d[QLatin1String("members")]);
	return {};
}

} // namespace

class TestCalcStudio : public QObject
{
	Q_OBJECT

	std::unique_ptr<QTemporaryDir> _dir;
	Connection _c;

	void use(const char* fixture, const char* name, const char* application)
	{
		_c = {};
		_c.name = QString::fromLatin1(name);
		_c.application = QString::fromLatin1(application);
		_c.username = QStringLiteral("demo.user");
		_c.folder = _dir->path();
		copy(join(fixtures, QString::fromLatin1(fixture)), _c.folder);
	}
	static void copy(const QString& from, const QString& to)
	{
		for (const QString& f : filesUnder(from))
		{
			const QString target = join(to, QDir(from).relativeFilePath(f));
			makeDir(dirOf(target));
			copyFile(f, target);
		}
	}
	QString scripts() const { return paths::scriptsRoot(_c.folder, _c.name); }
	QString file(const char* relative) const { return join(scripts(), QString::fromUtf8(relative)); }
	QString demo()
	{
		use("Demo", "Demo", "EPBCS");
		QStringList log;
		const Extracted r = extractScripts(_c.folder, _c.name, [&log](const QString& l) { log << l; });
		return r.skipped ? log.join(QLatin1Char('\n')) : QString();
	}
	QString edit() const { return ipm::editDir(_c); }
	QString job(const char* name) const { return join(edit(), ipm::autoPredictFolder, QString::fromLatin1(name) + ipm::autoPredictSuffix); }
	void ipmFixture()
	{
		use("Ipm", "Test", "Vision");
		IpmPullResult r;
		ipm::writeEditFiles(_c, r, {});
	}
	static bool change(const QString& path, const char* from, const char* to)
	{
		QString t = readText(path);
		if (!t.contains(QString::fromUtf8(from)))
			return false;
		writeText(path, t.replace(QString::fromUtf8(from), QString::fromUtf8(to)));
		return true;
	}

private slots:
	void init()
	{
		_dir = std::make_unique<QTemporaryDir>();
		config::setDir(_dir->filePath(QStringLiteral("settings")));
	}

	// ---- pull and read back

	void everyKindIsExtracted()
	{
		QCOMPARE(demo(), QString());
		for (const char* f : { "Plan1/Rules/DataExport_Test.csc", "OEP_FS/Rules/I%2FC Eliminations.csc", "OEP_FS/Rules/Planning to SM.js", "Plan1/Rules/Clear Actuals/.flow.json",
				"Plan1/Rules/Clear Actuals/00 - Rule.ini", "Plan1/Rules/Nested Branches/.flow.json", "Plan1/Rules/Nested Branches/01 1-THEN 01 - Level 1 step.csc",
				"Plan1/Rules/Empty Rule.csc", "RuleSets/Update Rates.ruleset.ini" })
			QVERIFY2(isFile(join(file("Planning/EPBCS"), QString::fromUtf8(f))), f);
		QCOMPARE(show(localChanges::scan(_c)), QString());
	}

	void editsAreReported()
	{
		QCOMPARE(demo(), QString());
		const QString rule = file("Planning/EPBCS/Plan1/Rules/DataExport_Test.csc");
		const QString text = readText(rule);
		writeText(rule, text + QStringLiteral("\n/* edited */\n"));
		QCOMPARE(show(localChanges::scan(_c)).section(QLatin1Char('/'), -1), QStringLiteral("DataExport_Test.csc: changed"));
		writeText(rule, text);
		const QString ini = file("Planning/EPBCS/RuleSets/Update Rates.ruleset.ini");
		QVERIFY(change(ini, "Run in parallel = false", "Run in parallel = true") || change(ini, "Run in parallel = true", "Run in parallel = false"));
		QList<Change> changes = localChanges::scan(_c);
		QCOMPARE(changes.size(), 1);
		QVERIFY(changes[0].relative.endsWith(ruleSet::iniSuffix));
	}

	void deepSteps()
	{
		QCOMPARE(demo(), QString());
		const QStringList steps = filesUnder(file("Planning/EPBCS/Plan1/Rules/Nested Branches"), false).filter(QStringLiteral(".csc"));
		QCOMPARE(steps.size(), 12);
		const QString deepest = *std::max_element(steps.begin(), steps.end(), [](const QString& a, const QString& b) { return a.count(QLatin1String("ELSE")) + a.count(QLatin1String("-E")) < b.count(QLatin1String("ELSE")) + b.count(QLatin1String("-E")); });
		for (const QString& f : steps)
			QVERIFY(nameOf(f).toUtf8().size() < 256);
		QVERIFY(change(deepest, "CLEARDATA", "CLEARBLOCK ALL; CLEARDATA"));
		const QList<Change> changes = localChanges::scan(_c);
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes[0].file, deepest);
	}

	void emptyRule()
	{
		QCOMPARE(demo(), QString());
		const QString f = file("Planning/EPBCS/Plan1/Rules/Empty Rule.csc");
		QCOMPARE(readText(f), QStringLiteral(""));
		writeText(f, QStringLiteral("CLEARDATA \"OEP_Plan\";\n"));
		QCOMPARE(localChanges::scan(_c).size(), 1);
	}

	void pullLeavesIpmAlone()
	{
		use("Demo", "Demo", "EPBCS");
		const QString mine = file("IPM/Auto Predict/Job.autopredict.ini");
		makeDir(dirOf(mine));
		writeText(mine, QStringLiteral("[1 Types]\n"));
		QCOMPARE(extractScripts(_c.folder, _c.name, {}).skipped, 0);
		QVERIFY(isFile(mine));
		QCOMPARE(show(localChanges::scan(_c)), QString());
	}

	void graphicalRuleIsApplied()
	{
		QCOMPARE(demo(), QString());
		const ScriptPath rule { QStringLiteral("EPBCS"), QStringLiteral("Plan1"), QStringLiteral("Nested Branches") };
		const QString folder = file("Planning/EPBCS/Plan1/Rules/Nested Branches"), pulled = package::readDeployedRuleXml(_c.folder, rule);
		QVERIFY(!pulled.isEmpty());
		QCOMPARE(graphical::apply(pulled, folder).changes, QStringList());
		QVERIFY(change(join(folder, QStringLiteral("01 1-THEN 01 - Level 1 step.csc")), "CLEARDATA", "CLEARBLOCK ALL; CLEARDATA"));
		const graphical::Applied a = graphical::apply(pulled, folder);
		QCOMPARE(a.changes.size(), 1);
		const QString xml = graphical::finish(a, _c.folder, rule);
		QCOMPARE(xml.count(QLatin1String("CLEARBLOCK ALL; CLEARDATA")), 1);
		QVERIFY(parseXml(xml));
	}

	// ---- names

	void fileNames_data()
	{
		QTest::addColumn<QString>("artifact");
		QTest::addColumn<QString>("file");
		QTest::newRow("slash") << QStringLiteral("FCST/BUD - Online - DAB") << QStringLiteral("FCST%2FBUD - Online - DAB");
		QTest::newRow("all") << QStringLiteral("a:b*c?d\"e<f>g|h\\i") << QStringLiteral("a%3Ab%2Ac%3Fd%22e%3Cf%3Eg%7Ch%5Ci");
		QTest::newRow("plain") << QStringLiteral("Plain name") << QStringLiteral("Plain name");
	}
	void fileNames()
	{
		QFETCH(QString, artifact);
		QFETCH(QString, file);
		QCOMPARE(paths::toFileName(artifact), file);
		QCOMPARE(paths::fromFileName(file), artifact);
	}

	void safePaths()
	{
		QCOMPARE(paths::toFileName(QStringLiteral("..")), QStringLiteral("%2E%2E"));
		QCOMPARE(paths::fromFileName(QStringLiteral("Rate%20Table")), QStringLiteral("Rate%20Table"));
		QCOMPARE(paths::scriptsDirName(QStringLiteral("Prod: EU")), QStringLiteral("Prod_ EU.Scripts"));
		const QString root = _dir->path();
		QVERIFY(paths::isSafeRelative(root, QStringLiteral("Planning/Vision/Plan1/Rules")));
		for (const char* bad : { "../outside", "Planning/../../outside", "/etc", "Planning/./Rules", "", "..\\outside" })
			QVERIFY2(!paths::isSafeRelative(root, QString::fromLatin1(bad)), bad);
	}

	void lists()
	{
		QCOMPARE(ipm::split(QStringLiteral("Final, @Relative(Total Entity, 0), \"Cost, Freight\", [CC_1].[CC_2],No Product,")),
			QStringList({ QStringLiteral("Final"), QStringLiteral("@Relative(Total Entity, 0)"), QStringLiteral("\"Cost, Freight\""), QStringLiteral("[CC_1].[CC_2]"), QStringLiteral("No Product") }));
		QCOMPARE(ipm::quote(QStringLiteral("North")), QStringLiteral("North"));
		QCOMPARE(ipm::quote(QStringLiteral("Cost, Freight")), QStringLiteral("\"Cost, Freight\""));
		QCOMPARE(ipm::unquote(ipm::quote(QStringLiteral("Say \"hi\""))), QStringLiteral("Say \"hi\""));
	}

	// ---- validators

	void calcScript()
	{
		QVERIFY(!anyError(calcIssues("SET UPDATECALC OFF;\nFIX(\"Actual\", \"Working\")\n  \"Revenue\" = \"Units\" * \"Price\";\nENDFIX\n")));
		QVERIFY(rules(calcIssues("FIX(\"Actual\")\n  \"Revenue\" = 1;\n")).contains(QStringLiteral("block.unbalanced")));
		QVERIFY(rules(calcIssues("FIX(\"Actual\"\n  \"Revenue\" = 1;\nENDFIX\n")).contains(QStringLiteral("syntax.unbalanced-brackets")));
		QVERIFY(rules(calcIssues("FIX(\"Actual)\nENDFIX\n")).contains(QStringLiteral("syntax.unterminated-string")));
		QVERIFY(rules(calcIssues("FIX(@NOSUCHFUNCTION(\"Entity\"))\n  \"Revenue\" = 1;\nENDFIX\n")).contains(QStringLiteral("function.unknown")));
	}
	void groovy()
	{
		QVERIFY(!GroovyApi::instance().types.isEmpty());
		const auto clean = groovyIssues("def cube = operation.application.getCube(\"Plan1\")\nprintln \"cube: ${cube.name}\"\n");
		QVERIFY2(clean.isEmpty(), qPrintable(rules(clean).join(QLatin1Char(' '))));
		QVERIFY(rules(groovyIssues("if (true) {\n  println 'x'\n")).contains(QStringLiteral("syntax.unbalanced-brackets")));
		QVERIFY(!groovyIssues("def cube = operation.application.getCube(\"Plan1\")\ncube.noSuchThing()\n").isEmpty());
	}
	void demoScripts()
	{
		QCOMPARE(demo(), QString());
		int n = 0;
		for (const QString& f : filesUnder(scripts()))
			if (f.endsWith(QLatin1String(".csc")) || f.endsWith(QLatin1String(".js")))
			{
				const QByteArray text = readText(f).toUtf8();
				f.endsWith(QLatin1String(".js")) ? groovyIssues(text.constData()) : calcIssues(text.constData());
				++n;
			}
		QVERIFY(n >= 5);
	}

	// ---- IPM

	void ipmPull()
	{
		use("Ipm", "Test", "Vision");
		IpmPullResult r;
		ipm::writeEditFiles(_c, r, {});
		QCOMPARE(r.jobs, 2);
		QCOMPARE(r.calendars, 2);
		QVERIFY(r.events);
		QCOMPARE(r.skipped, 0);
		QCOMPARE(show(ipm::scan(_c)), QString());
		const QStringList files = filesUnder(edit());
		QCOMPARE(files.size(), 4);
		for (const QString& f : files)
		{
			const auto plan = ipm::plan(_c, f);
			QVERIFY(plan);
			QCOMPARE(plan->changes + plan->notes, QStringList());
		}
	}

	void ipmFollowsTheWizard()
	{
		ipmFixture();
		const QString ini = readText(job("Revenue - Advanced"));
		qsizetype at = -1;
		for (const char* section : { "[1 Types]", "[2 Calendar]", "[3 Historical Data]", "[3 Historical Data | Output | Revenue]", "[3 Historical Data | Driver | Units]",
				"[3 Historical Data | Driver | Price]", "[4 Future Data]", "[4 Future Data | Output | Revenue]", "[5 Prepare Data]", "[6 Model Settings]" })
		{
			const qsizetype next = ini.indexOf(QLatin1String(section));
			QVERIFY2(next > at, section);
			at = next;
		}
		for (const char* line : { "Generate predictions = Advanced Predictions", "Version = Final", "Entity = North, South", "Product = Product B", "Revenue | Missing values = zero", "algorithms = Auto" })
			QVERIFY2(ini.contains(QLatin1String(line)), line);
		QVERIFY(!ini.contains(QLatin1String("{id:")));
		QVERIFY(!ini.contains(QLatin1String("Best case")));
	}

	void ipmWithoutDimensions()
	{
		use("Ipm", "Test", "Vision");
		QVERIFY(QDir(join(_c.folder, paths::epmDir)).removeRecursively());
		IpmPullResult r;
		ipm::writeEditFiles(_c, r, {});
		QVERIFY(readText(job("Revenue - Advanced")).contains(QLatin1String("Account = {id:aaaaaaaa-0000-4000-8000-000000000001}")));
		QCOMPARE(show(ipm::scan(_c)), QString());
	}

	void ipmEditsAdvanced()
	{
		ipmFixture();
		const QString path = job("Revenue - Advanced");
		QVERIFY(change(path, "[3 Historical Data | Output | Revenue]\nInput type = Cell Value\nCalendar = Budget Calendar\nAccount = Revenue\nEntity = North, South",
			"[3 Historical Data | Output | Revenue]\nInput type = Cell Value\nCalendar = Budget Calendar\nAccount = Revenue\nEntity = North"));
		QString text = readText(path);
		for (const char* step : { "3 Historical Data", "4 Future Data" }) // without the driver Units
		{
			const qsizetype start = text.indexOf(QStringLiteral("[%1 | Driver | Units]").arg(QLatin1String(step))), end = text.indexOf(QLatin1String("\n["), start + 1);
			text.remove(start, end + 1 - start);
		}
		QStringList lines = text.split(QLatin1Char('\n'));
		lines.removeIf([](const QString& l) { return l.startsWith(QLatin1String("Units | ")); });
		text = lines.join(QLatin1Char('\n'));
		text.replace(QLatin1String("[4 Future Data]\n"), QLatin1String("[3 Historical Data | Driver | Freight]\nCalendar = Budget Calendar\nAccount = \"Cost, Freight\"\nEntity = No Entity\n\n[4 Future Data]\n"));
		text.replace(QLatin1String("Price | Outliers = three_sigma"), QLatin1String("Price | Outliers = none"));
		text.replace(QLatin1String("Start = FY26->Jan"), QLatin1String("Start = FY26->Mar"));
		text.replace(QLatin1String("Scenario = Plan"), QLatin1String("Scenario = Forecast"));
		writeText(path, text);
		const auto plan = ipm::plan(_c, path);
		QVERIFY(plan);
		QCOMPARE(sorted(plan->changes), sorted({ QStringLiteral("[2 Calendar] Start: FY26->Jan → FY26->Mar"),
			QStringLiteral("[4 Future Data] Model Scope: Predicted, Periodic, Plan → Predicted, Periodic, Forecast"), QStringLiteral("removed driver 'Units'"), QStringLiteral("added driver 'Freight'"),
			QStringLiteral("[3 Historical Data | Output | Revenue] Entity: North, South → North"), QStringLiteral("[5 Prepare Data] Price | Outliers: three_sigma → none") }));
		const QJsonObject m = mapping(plan->xml);
		const QStringList drivers { QStringLiteral("Price"), QStringLiteral("Freight") };
		QCOMPARE(strings(m[QLatin1String("features")][QLatin1String("inputFeatures")]), drivers);
		QCOMPARE(strings(m[QLatin1String("forecastFeatures")][QLatin1String("inputFeatures")]), drivers);
		QCOMPARE(members(feature(m, "features", "Revenue"), "Entity"), QStringList(QStringLiteral("eeeeeeee-0000-4000-8000-000000000001")));
		const QJsonObject freight = feature(m, "forecastFeatures", "Freight");
		QCOMPARE(members(freight, "Account"), QStringList(QStringLiteral("aaaaaaaa-0000-4000-8000-000000000004")));
		QCOMPARE(freight[QLatin1String("frequencyUuid")].toString(), QStringLiteral("11111111-0000-4000-8000-000000000002"));
		QCOMPARE(feature(m, "forecastFeatures", "Price")[QLatin1String("outliers")].toString(), QStringLiteral("none"));
		for (const El& s : calc::children(parseXml(plan->xml), "SliceMapping"))
			if (attr(s, "sliceDefType") == QLatin1String("Base prediction target slice"))
				QCOMPARE(valueOf(child(s, "MbrSelection")), QStringLiteral("Predicted,Periodic,Forecast"));
	}

	void ipmProblems()
	{
		ipmFixture();
		const QString path = job("Revenue - Advanced");
		QVERIFY(change(path, "Entity = North, South", "Entity = North, Atlantis"));
		QVERIFY(change(path, "Historical periods = 24", "Historical periods = many"));
		QVERIFY(change(path, "Generate predictions = Advanced Predictions", "Generate predictions = Auto Predict"));
		writeText(path, readText(path) + QStringLiteral("\n[7 Extras]\nFoo = 1\n"));
		QString message;
		try { ipm::plan(_c, path); }
		catch (const EpmException& e) { message = e.message(); }
		for (const char* m : { "'Atlantis' is not a member of Entity", "Historical periods must be a whole number", "switching to or from Advanced Predictions is done in EPM", "[7 Extras] is not a section" })
			QVERIFY2(message.contains(QLatin1String(m)), qPrintable(message));
	}

	void ipmEditsUnivariate()
	{
		ipmFixture();
		const QString path = job("Revenue - Forecast");
		QVERIFY(readText(path).contains(QLatin1String("Members = Actual, Final, Periodic, ILvl0Descendants(Total Revenue)")));
		QVERIFY(change(path, "Generate predictions = Auto Predict", "Generate predictions = None"));
		QVERIFY(change(path, "Prediction Insights = false", "Prediction Insights = true"));
		QVERIFY(change(path, "fillInMissingValues = true", "fillInMissingValues = false"));
		QCOMPARE(localChanges::scan(_c).size(), 0); // the calculations' check
		QCOMPARE(ipm::scan(_c).size(), 1);
		const auto plan = ipm::plan(_c, path);
		QVERIFY(plan);
		QCOMPARE(plan->changes.size(), 3);
		const El root = parseXml(plan->xml);
		QCOMPARE(attr(root, "isAutoPredictJob"), QStringLiteral("false"));
		QCOMPARE(attr(root, "isPredictionInsightJob"), QStringLiteral("true"));
		QVERIFY(child(root, "InsightResource"));
		const QJsonDocument options = QJsonDocument::fromJson(valueOf(child(root, "APPredictionOptions")).toUtf8());
		QVERIFY(options[QLatin1String("fillInMissingValues")].isBool());
		QVERIFY(!options[QLatin1String("fillInMissingValues")].toBool());
	}

	void ipmCalendars()
	{
		ipmFixture();
		const QString path = join(edit(), ipm::calendarsIni);
		QString text = readText(path);
		const qsizetype forecast = text.indexOf(QLatin1String("[Forecast Calendar]")), next = text.indexOf(QLatin1String("\n["), forecast + 1);
		text.remove(forecast, next + 1 - forecast);
		text.replace(QLatin1String("Future periods = 12"), QLatin1String("Future periods = 18"));
		writeText(path, text + QStringLiteral("\n[Quarterly]\nCubes = Plan1\nMembers = ILvl0Descendants(Years)->ILvl0Descendants(YearTotal)\nStart = FY25->Jan\nCurrent = FY26->Jan\nEnd = FY27->Dec\n"
			"Historical periods = 12\nFuture periods = 24\nDate mapping frequency = 3\nDimensions = Years, Period\n"));
		const auto plan = ipm::plan(_c, path);
		QVERIFY(plan);
		QCOMPARE(sorted(plan->changes), sorted({ QStringLiteral("[Budget Calendar] Future periods: 12 → 18"), QStringLiteral("new calendar [Quarterly]") }));
		QCOMPARE(plan->notes.size(), 1);
		QHash<QString, QString> ids;
		for (const ipm::Calendar& c : ipm::readCalendars(plan->xml))
			ids.insert(c.name, c.id);
		QCOMPARE(ids.size(), 3);
		QCOMPARE(ids.value(QStringLiteral("Budget Calendar")), QStringLiteral("11111111-0000-4000-8000-000000000002"));
		QVERIFY(!QUuid::fromString(ids.value(QStringLiteral("Quarterly"))).isNull());
	}

	void ipmPackage()
	{
		ipmFixture();
		const QString path = job("Revenue - Advanced");
		QVERIFY(change(path, "Future periods = 12", "Future periods = 6"));
		const auto plan = ipm::plan(_c, path);
		QVERIFY(plan);
		QHash<QString, QByteArray> zip;
		for (const auto& [name, bytes] : unzip(ipm::buildPackage(_c, *plan)))
			zip.insert(name, bytes);
		const QString artifact = QStringLiteral("HP-Vision/resource/Global Artifacts/Auto Predict/Revenue - Advanced.xml");
		QCOMPARE(sorted(zip.keys()), sorted({ QStringLiteral("Export.xml"), QStringLiteral("Import.xml"), QStringLiteral("HP-Vision/Import.xml"), QStringLiteral("HP-Vision/info/listing.xml"),
			QStringLiteral("HP-Vision/info/sourceInfo.xml"), artifact }));
		for (const char* manifest : { "Import.xml", "HP-Vision/Import.xml", "Export.xml" })
		{
			const Els found = descendants(parseXmlBytes(zip.value(QLatin1String(manifest))), "Artifact");
			QCOMPARE(found.size(), 1);
			QCOMPARE(attr(found[0], "parentPath"), QStringLiteral("/Global Artifacts/Auto Predict"));
			QCOMPARE(attr(found[0], "pattern"), QStringLiteral("Revenue - Advanced"));
		}
		QCOMPARE(QString::fromUtf8(zip.value(artifact)), plan->xml);
	}

	void ipmMemberLines()
	{
		QString d;
		const QString output = QStringLiteral("3 Historical Data | Output | Revenue");
		QVERIFY(ipm::isMemberLine(output, QStringLiteral("Entity"), d));
		QCOMPARE(d, QStringLiteral("Entity"));
		QVERIFY(!ipm::isMemberLine(output, QStringLiteral("Calendar"), d));
		QVERIFY(ipm::isMemberLine(QStringLiteral("4 Future Data"), QStringLiteral("Version"), d));
		QCOMPARE(d, QStringLiteral("Version"));
		QVERIFY(ipm::isMemberLine(QStringLiteral("3 Historical Data"), QStringLiteral("Members"), d));
		QVERIFY(d.isEmpty());
		QVERIFY(!ipm::isMemberLine(QStringLiteral("6 Model Settings"), QStringLiteral("algorithms"), d));
	}

	// ---- passwords (not in upstream's tests: this part is NPLX)

	void passwords()
	{
		const QString secret = QStringLiteral("päss wörd €");
		const QString stored = config::encrypt(secret);
		QVERIFY(!stored.contains(secret));
		QVERIFY(stored != config::encrypt(secret)); // another IV each time
		QCOMPARE(config::decrypt(stored), secret);
		QString broken = stored;
		broken[broken.size() / 2] = broken[broken.size() / 2] == QLatin1Char('A') ? QLatin1Char('B') : QLatin1Char('A');
		QVERIFY_THROWS_EXCEPTION(EpmException, config::decrypt(broken));
		QCOMPARE(int(QFileInfo(config::file("secret.key")).permissions() & (QFile::ReadGroup | QFile::ReadOther)), 0);

		Connection c;
		c.name = QStringLiteral("Prod");
		c.serviceUrl = QStringLiteral("https://example.test");
		c.folder = _dir->filePath(QStringLiteral("prod"));
		c.encryptedPassword = stored;
		const QString exported = _dir->filePath(QStringLiteral("c.json"));
		QCOMPARE(transfer::write(exported, { c }, QStringLiteral("a long key")), 1);
		QVERIFY(!readText(exported).contains(secret));
		const transfer::File f = transfer::read(exported);
		QVERIFY(f.hasPasswords());
		QVERIFY(!transfer::isKeyCorrect(f, QStringLiteral("another key")));
		QVERIFY(transfer::isKeyCorrect(f, QStringLiteral("a long key")));
		QCOMPARE(config::decrypt(transfer::toConnection(f, f.connections[0], QStringLiteral("a long key")).encryptedPassword), secret);
	}
};

QTEST_GUILESS_MAIN(TestCalcStudio)
#include "tst_calcstudio.moc"
