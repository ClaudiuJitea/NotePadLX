// Auto Predict jobs, calendars and events of IPM. GPL v3, see CalcStudioEPM.cpp.

#include "Ipm.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUuid>

#include <algorithm>

#include "Json.h"

namespace calc::ipm
{

// ---- lists and values

QStringList split(const QString& s)
{
	QStringList items;
	QString item;
	int depth = 0;
	bool quoted = false;
	for (const QChar c : s)
	{
		if (c == QLatin1Char('"'))
			quoted = !quoted;
		else if (!quoted && (c == QLatin1Char('(') || c == QLatin1Char('[')))
			++depth;
		else if (!quoted && (c == QLatin1Char(')') || c == QLatin1Char(']')))
			depth = std::max(0, depth - 1);
		else if (!quoted && depth == 0 && c == QLatin1Char(','))
		{
			items.append(item.trimmed());
			item.clear();
			continue;
		}
		item += c;
	}
	items.append(item.trimmed());
	items.removeAll(QString());
	return items;
}

QString joinItems(const QStringList& items) { return items.join(QStringLiteral(", ")); }

QString quote(const QString& name)
{
	if (!name.contains(QLatin1Char(',')) && !name.contains(QLatin1Char('"')) && name == name.trimmed())
		return name;
	return QLatin1Char('"') + QString(name).replace(QLatin1Char('"'), QLatin1String("\"\"")) + QLatin1Char('"');
}

QString unquote(const QString& item)
{
	const QString t = item.trimmed();
	return t.size() >= 2 && t.startsWith(QLatin1Char('"')) && t.endsWith(QLatin1Char('"')) ? t.mid(1, t.size() - 2).replace(QLatin1String("\"\""), QLatin1String("\"")) : t;
}

QString show(const QJsonValue& v)
{
	if (v.isArray())
		return QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact));
	if (v.isObject())
		return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact));
	return v.isBool() ? (v.toBool() ? QStringLiteral("true") : QStringLiteral("false")) : v.toVariant().toString();
}

static QString show(const Json* j)
{
	return !j || j->isNull() ? QString() : j->kind == Json::Array || j->kind == Json::Object ? j->write() : j->text;
}

static QString yes(bool b) { return b ? QStringLiteral("true") : QStringLiteral("false"); }

static bool toBool(const QString& v, bool& b)
{
	b = same(v.trimmed(), QStringLiteral("true"));
	return b || same(v.trimmed(), QStringLiteral("false"));
}

static Json parseLike(const Json& current, const QString& text, QString& problem)
{
	const QString v = text.trimmed();
	bool ok = false;
	switch (current.kind)
	{
	case Json::Bool:
		if (bool b; toBool(v, b))
			return Json::boolean(b);
		problem = QStringLiteral("must be true or false");
		return {};
	case Json::Int:
		if (const qlonglong n = v.toLongLong(&ok); ok)
			return Json::number(QString::number(n), true);
		problem = QStringLiteral("must be a whole number");
		return {};
	case Json::Float:
		if (v.toDouble(&ok); ok && !v.contains(QLatin1String("n"), Qt::CaseInsensitive)) // no nan, inf
			return Json::number(QString::number(v.toDouble(), 'g', 17).size() > v.size() ? v : QString::number(v.toDouble(), 'g', 17), false);
		problem = QStringLiteral("must be a number");
		return {};
	case Json::String:
	case Json::Null:
		return Json(QStringLiteral("") + v);
	default:
		try { return Json::parse(v); }
		catch (const EpmException&) { problem = QStringLiteral("must be JSON"); }
		return {};
	}
}

static QString xmlOf(const El& root) { return hpXml(root); }

static void setCData(const El& e, const QString& text)
{
	e->nodes.clear();
	add(e, newText(text, XNode::CData));
}

static CiMap<Kvs> iniOf(const QString& text, const QString& fileName)
{
	try { return parseIni(text); }
	catch (const FormatError& e) { throw EpmException(fileName + QStringLiteral(": ") + e.message()); }
}

static void refuse(const QString& fileName, const QStringList& problems)
{
	if (problems.isEmpty())
		return;
	QStringList once = problems;
	once.removeDuplicates();
	throw EpmException(QStringLiteral("%1 can't be deployed:\n\n• %2").arg(fileName, once.join(QStringLiteral("\n• "))));
}

// ---- files

QString packageDir(const QString& localFolder) { return join(localFolder, paths::ipmDir); }
QString editDir(const Connection& c) { return join(paths::scriptsRoot(c.folder, c.name), paths::ipmDir); }

static QString hpDir(const QString& localFolder)
{
	for (const QString& d : foldersIn(packageDir(localFolder)))
		if (nameOf(d).startsWith(QLatin1String("HP-")) && isFile(join(d, QStringLiteral("info"), QStringLiteral("listing.xml"))))
			return d;
	return {};
}

static QString globalDir(const QString& localFolder)
{
	const QString hp = hpDir(localFolder);
	return hp.isNull() ? QString() : join(hp, QStringLiteral("resource"), QStringLiteral("Global Artifacts"));
}

static QString pulledGlobal(const QString& localFolder, const char* name) // null when missing
{
	const QString g = globalDir(localFolder), f = g.isNull() ? QString() : join(g, QLatin1String(name));
	return isFile(f) ? f : QString();
}
static QString pulledCalendar(const QString& f) { return pulledGlobal(f, "Calendar.xml"); }
static QString pulledEvents(const QString& f) { return pulledGlobal(f, "Events.xml"); }

QString pulledAutoPredict(const QString& localFolder, const QString& job)
{
	const QString g = globalDir(localFolder);
	if (g.isNull())
		return {};
	const QString dir = join(g, autoPredictFolder), direct = join(dir, paths::toFileName(job) + QStringLiteral(".xml"));
	if (isFile(direct))
		return direct;
	for (const QString& f : filesUnder(dir, false))
	{
		if (!f.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
			continue;
		try
		{
			if (same(jobName(readText(f)), job))
				return f;
		}
		catch (const EpmException&) {}
	}
	return {};
}

static bool isIpmDir(const QString& dir)
{
	return same(nameOf(dir), paths::ipmDir) && nameOf(dirOf(dir)).endsWith(QLatin1String(".Scripts"), Qt::CaseInsensitive);
}

Kind kindOf(const QString& path, QString* job)
{
	if (job)
		*job = QString();
	if (path.isEmpty() || localChanges::isLocalCopy(path))
		return Kind::None;
	const QString file = nameOf(path), dir = dirOf(path);
	if (file.endsWith(autoPredictSuffix, Qt::CaseInsensitive) && same(nameOf(dir), autoPredictFolder) && isIpmDir(dirOf(dir)))
	{
		if (job)
			*job = paths::fromFileName(file.chopped(autoPredictSuffix.size()));
		return Kind::AutoPredict;
	}
	if (!isIpmDir(dir))
		return Kind::None;
	return same(file, calendarsIni) ? Kind::Calendars : same(file, eventsXml) ? Kind::Events : Kind::None;
}

bool isInEditDir(const QString& scriptsRoot, const QString& file) { return file.startsWith(join(scriptsRoot, paths::ipmDir) + QLatin1Char('/')); }

// ---- members and calendars

Context Context::of(const Connection& c)
{
	Context x { c.application, EpmMetadata::load(c.folder), {} };
	if (const QString f = pulledCalendar(c.folder); !f.isNull())
	{
		try { x.calendars = readCalendars(readText(f)); }
		catch (const EpmException&) {}
	}
	return x;
}

const Calendar* Context::calendar(const QString& name) const
{
	for (const Calendar& c : calendars)
		if (same(c.name, name))
			return &c;
	return nullptr;
}

QString Context::showMember(const QString& id) const
{
	const EpmMetadata::Hit hit = metadata->memberById(id);
	return hit.node ? quote(hit.node->name) : QStringLiteral("{id:%1}").arg(id);
}

QString Context::memberId(const QString& dimension, const QString& item, QString& problem) const
{
	static const QRegularExpression guid = rx("^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"),
		reference = rx("^\\{id:\\s*([^}]+?)\\s*\\}$", QRegularExpression::CaseInsensitiveOption);
	const QString v = unquote(item);
	if (const auto m = reference.match(v); m.hasMatch())
		return m.captured(1);
	if (guid.match(v).hasMatch())
		return v;
	if (!metadata->hasDimensions())
	{
		problem = QStringLiteral("'%1': member names need the dimensions and members (tick 'Download dimensions and members' in Configure EPM Connection and pull them).").arg(v);
		return {};
	}
	const Dimension d = metadata->byName.value(dimension);
	if (!d)
	{
		problem = QStringLiteral("'%1' is not a dimension of the application.").arg(dimension);
		return {};
	}
	for (const MemberNode* n : d->positionsOf(v))
		if (const QString id = n->id(); !id.isEmpty())
			return id;
	for (const MemberNode& n : d->nodes)
		if (!n.alias.isEmpty() && same(n.alias, v) && !n.id().isEmpty())
			return n.id();
	problem = containsCi(d->members, v) ? QStringLiteral("%1 '%2' has no member ID in the downloaded dimensions; pull the dimensions and members again.").arg(dimension, v)
		: QStringLiteral("'%1' is not a member of %2.").arg(v, dimension);
	return {};
}

static QString calendarNames(const Context& ctx)
{
	QStringList names;
	for (const Calendar& c : ctx.calendars)
		names.append(c.name);
	return names.isEmpty() ? QStringLiteral("none pulled") : joinItems(names);
}

// ---- Auto Predict jobs

namespace
{

const QString Types = QStringLiteral("1 Types"), CalendarStep = QStringLiteral("2 Calendar"), Historical = QStringLiteral("3 Historical Data"),
	Future = QStringLiteral("4 Future Data"), Prepare = QStringLiteral("5 Prepare Data"), Settings = QStringLiteral("6 Model Settings");
const QStringList steps { Types, CalendarStep, Historical, Future, Prepare, Settings };
const QString Bar = QStringLiteral(" | "), OutputRole = QStringLiteral("Output"), DriverRole = QStringLiteral("Driver"), InputTypeKey = QStringLiteral("Input type"),
	CalendarKey = QStringLiteral("Calendar"), MissingKey = QStringLiteral("Missing values"), OutliersKey = QStringLiteral("Outliers"),
	AutoPredict = QStringLiteral("Auto Predict"), Advanced = QStringLiteral("Advanced Predictions"), NoPrediction = QStringLiteral("None"), MembersKey = QStringLiteral("Members");

const std::pair<const char*, const char*> insights[] = {
	{ "Forecast Variance & Bias Insights", "isHistoricalInsightJob" },
	{ "Prediction Insights", "isPredictionInsightJob" },
	{ "Anomaly Insights", "isAnomalyInsightJob" },
	{ "Period Movement Variance Insights", "isMovementVarianceInsightJob" },
};

struct Slice { QString type, section, key; };
const QList<Slice> slices {
	{ QStringLiteral("Historical data source slice"), Historical, MembersKey },
	{ QStringLiteral("Historical forecast slice"), Historical, QStringLiteral("Historical forecast") },
	{ QStringLiteral("Base prediction target slice"), Future, MembersKey },
	{ QStringLiteral("Fitted Values Slice"), Future, QStringLiteral("Fitted values") },
	{ QStringLiteral("Best case prediction target slice"), Future, QStringLiteral("Best case") },
	{ QStringLiteral("Worst case prediction target slice"), Future, QStringLiteral("Worst case") },
	{ QStringLiteral("Future forecast slice"), Future, QStringLiteral("Future forecast") },
};
const QString BestCase = QStringLiteral("Best case prediction target slice"), WorstCase = QStringLiteral("Worst case prediction target slice");

El apRoot(const QString& xml)
{
	const El r = parseXml(xml);
	if (r->name != QLatin1String("APBatch"))
		throw EpmException(QStringLiteral("The file is not an Auto Predict job (no <APBatch>)."));
	return r;
}

bool flag(const El& e, const char* a) { return same(attr(e, a), QStringLiteral("true")); }
bool isMulti(const El& r) { return flag(r, "isMultivariateJob"); }
QString prediction(const El& r) { return isMulti(r) ? Advanced : flag(r, "isAutoPredictJob") ? AutoPredict : NoPrediction; }
int sliceIndex(const El& s)
{
	for (int i = 0; i < slices.size(); ++i)
		if (same(slices[i].type, attr(s, "sliceDefType")))
			return i;
	return -1;
}
QString membersOf(const El& s) { return valueOf(child(s, "MbrSelection")); }

Els shownSlices(const El& r)
{
	Els out;
	CiSet seen;
	for (const El& s : children(r, "SliceMapping"))
		if (sliceIndex(s) >= 0 && seen.add(attr(s, "sliceDefType")))
			out.append(s);
	std::stable_sort(out.begin(), out.end(), [](const El& a, const El& b) { return sliceIndex(a) < sliceIndex(b); });
	return out;
}

El bestCase(const El& r)
{
	for (const El& s : children(r, "SliceMapping"))
		if (attr(s, "sliceDefType") == BestCase)
			return s;
	return {};
}

std::optional<QStringList> scopeDimensions(const El& r)
{
	const El best = isMulti(r) ? bestCase(r) : El();
	return best ? std::optional(split(membersOf(best))) : std::nullopt;
}

bool isScopeHeader(const El& r, const El& s)
{
	const QString type = attr(s, "sliceDefType");
	if (!isMulti(r) || (type != BestCase && type != WorstCase))
		return false;
	const El best = bestCase(r);
	return best && membersOf(s) == membersOf(best);
}

bool perDimension(const El& s, const QString& key, const std::optional<QStringList>& scope)
{
	return scope && key == MembersKey && split(membersOf(s)).size() == scope->size();
}

std::optional<Json> jsonOf(const El& r, const char* name)
{
	const QString t = valueOf(child(r, name));
	return blank(t) ? std::nullopt : std::optional(Json::parse(t));
}

CiSet outputsOf(const Json* group) { return group ? CiSet(group->strings("outputFeatures")) : CiSet(); }

std::pair<QString, QString> optionKey(const QString& option, bool multi)
{
	if (multi)
	{
		if (option == QLatin1String("isImputeFutureValues"))
			return { Prepare, QStringLiteral("Predict missing input driver values") };
		if (option == QLatin1String("isEnableFeatureSelection"))
			return { Prepare, QStringLiteral("Enable automated feature engineering and selection") };
	}
	else if (option == QLatin1String("fillInMissingValues") || option == QLatin1String("minimumMissingValueThreshold")
		|| option == QLatin1String("fillMissingLastPeriodHistData") || option == QLatin1String("adjustOutliers"))
		return { Prepare, option };
	return { Settings, option };
}

QString period(const El& d) { return d ? attr(d, "year") + QStringLiteral("->") + attr(d, "period") : QString(); }

QString featureName(const Json& f) { return f.str("featureName"); }

Json* named(std::vector<Json>& list, const QString& n)
{
	for (Json& j : list)
		if (same(featureName(j), n))
			return &j;
	return nullptr;
}
const Json* named(const std::vector<Json>& list, const QString& n) { return named(const_cast<std::vector<Json>&>(list), n); }

struct Section { QString key, role, name; };
using Getter = std::function<QString(const QString&, const QString&)>;

QList<Section> sectionsOf(const CiMap<Kvs>& ini, const QString& step, QStringList& problems)
{
	QList<Section> list;
	for (const auto& [key, rows] : ini)
	{
		const qsizetype first = key.indexOf(Bar);
		if (first < 0 || !same(key.left(first).trimmed(), step))
			continue;
		const qsizetype second = key.indexOf(Bar, first + Bar.size());
		QString role = second < 0 ? QString() : key.mid(first + Bar.size(), second - first - Bar.size()).trimmed();
		const QString name = second < 0 ? QString() : key.mid(second + Bar.size()).trimmed();
		role = same(role, OutputRole) ? OutputRole : same(role, DriverRole) ? DriverRole : QString();
		if (role.isNull() || name.isEmpty())
		{
			problems.append(QStringLiteral("[%1] should be [%2%3%4%3name] or [%2%3%5%3name].").arg(key, step, Bar, OutputRole, DriverRole));
			continue;
		}
		if (std::any_of(list.cbegin(), list.cend(), [&](const Section& s) { return same(s.name, name); }))
		{
			problems.append(QStringLiteral("[%1]: '%2' has more than one section in %3.").arg(key, name, step));
			continue;
		}
		list.append({ key, role, name });
	}
	return list;
}

const Section* named(const QList<Section>& list, const QString& n)
{
	for (const Section& s : list)
		if (same(s.name, n))
			return &s;
	return nullptr;
}

void applyRows(Json& f, const QString& section, const CiMap<Kvs>& ini, const Context& ctx, const Getter& get, QStringList& problems)
{
	if (const QString type = get(section, InputTypeKey); !type.isEmpty())
		f[QStringLiteral("inputType")] = Json(type);
	if (const QString cal = get(section, CalendarKey); !cal.isNull() && !same(cal, f.str("frequency")))
	{
		if (const Calendar* c = ctx.calendar(cal))
		{
			f[QStringLiteral("frequency")] = Json(c->name);
			f[QStringLiteral("frequencyUuid")] = Json(c->id);
		}
		else
			problems.append(QStringLiteral("[%1] Calendar: '%2' is not a calendar in EPM (the pulled ones: %3).").arg(section, cal, calendarNames(ctx)));
	}
	std::vector<Json> maps = f.objects("dimMappings");
	for (const auto& [key, value] : *ini.find(section))
	{
		if (same(key, InputTypeKey) || same(key, CalendarKey))
			continue;
		const QStringList items = split(get(section, key));
		auto it = std::find_if(maps.begin(), maps.end(), [&](const Json& m) { return same(m.str("dimension"), key); });
		if (items.isEmpty())
		{
			if (it != maps.end())
				maps.erase(it); // an empty line removes the dimension
			continue;
		}
		// a member shown as it was keeps its ID: the positions of a shared member can differ
		CiMap<QString> before;
		if (it != maps.end())
			for (const QString& id : it->strings("members"))
				if (const QString shown = unquote(ctx.showMember(id)); !before.contains(shown))
					before[shown] = id;
		QStringList ids;
		for (const QString& item : items)
		{
			if (const QString* id = before.find(unquote(item)))
			{
				ids.append(*id);
				continue;
			}
			QString problem;
			const QString id = ctx.memberId(it != maps.end() ? it->str("dimension") : key, item, problem);
			if (id.isNull())
				problems.append(QStringLiteral("[%1] %2: %3").arg(section, key, problem));
			else
				ids.append(id);
		}
		if (it == maps.end())
		{
			maps.push_back(Json::object());
			it = maps.end() - 1;
			(*it)[QStringLiteral("dimension")] = Json(key);
		}
		(*it)[QStringLiteral("members")] = Json::array(ids);
	}
	Json all = Json::array();
	all.items = maps;
	f[QStringLiteral("dimMappings")] = all;
}

void describe(const std::vector<Json>& oldHist, const CiSet& oldOutputs, const std::vector<Json>& oldFut, const std::vector<Json>& newHist, const std::vector<Json>& newFut,
	const QList<Section>& sections, const Context& ctx, QStringList& changes)
{
	const auto role = [&](const QString& n) { return named(sections, n)->role; };
	QStringList kept, was;
	for (const Json& o : oldHist)
		if (!named(newHist, featureName(o)))
			changes.append(QStringLiteral("removed %1 '%2'").arg(oldOutputs.contains(featureName(o)) ? QStringLiteral("output") : QStringLiteral("driver"), featureName(o)));
		else
			was.append(featureName(o).toLower());
	for (const Json& n : newHist)
		if (!named(oldHist, featureName(n)))
			changes.append(QStringLiteral("added %1 '%2'").arg(role(featureName(n)).toLower(), featureName(n)));
		else
			kept.append(featureName(n).toLower());
	if (kept != was)
		changes.append(QStringLiteral("the order of the outputs and drivers"));
	const auto dims = [](const Json& f) {
		CiMap<QStringList> d;
		for (const Json& m : f.objects("dimMappings"))
			if (!d.contains(m.str("dimension")))
				d[m.str("dimension")] = m.strings("members");
		return d;
	};
	const auto lower = [](QStringList l) {
		for (QString& s : l)
			s = s.toLower();
		return l;
	};
	const auto shown = [&](const QStringList* ids) {
		if (!ids)
			return QStringLiteral("(none)");
		QStringList l;
		for (const QString& id : *ids)
			l.append(ctx.showMember(id));
		return joinItems(l);
	};
	for (const bool future : { false, true })
		for (const Json& n : future ? newFut : newHist)
		{
			const QString name = featureName(n);
			const Json* o = named(future ? oldFut : oldHist, name);
			if (!o)
				continue;
			const QString label = QStringLiteral("[%1%2%3%2%4]").arg(future ? Future : Historical, Bar, role(name), name);
			const auto compare = [&](const char* prop, const QString& what) {
				if (o->str(prop) != n.str(prop))
					changes.append(QStringLiteral("%1: %2 → %3").arg(what, o->str(prop), n.str(prop)));
			};
			compare("inputType", label + QLatin1Char(' ') + InputTypeKey);
			compare("frequency", label + QLatin1Char(' ') + CalendarKey);
			if (!future)
			{
				compare("missingValues", QStringLiteral("[%1] %2%3%4").arg(Prepare, name, Bar, MissingKey));
				compare("outliers", QStringLiteral("[%1] %2%3%4").arg(Prepare, name, Bar, OutliersKey));
			}
			const CiMap<QStringList> om = dims(*o), nm = dims(n);
			for (const QString& dim : distinctCi(om.keys() + nm.keys()))
			{
				const QStringList *a = om.find(dim), *b = nm.find(dim);
				if (!a || !b || lower(*a) != lower(*b))
					changes.append(QStringLiteral("%1 %2: %3 → %4").arg(label, dim, shown(a), shown(b)));
			}
		}
}

bool applyFeatures(Json& mapping, const CiMap<Kvs>& ini, const Context& ctx, const Getter& get, CiSet& used, QStringList& problems, QStringList& changes)
{
	const Json* h = mapping.find(QStringLiteral("features"));
	if (!h || h->kind != Json::Object)
		return false;
	Json hist = *h;
	const Json* fu = mapping.find(QStringLiteral("forecastFeatures"));
	std::optional<Json> fut = fu && fu->kind == Json::Object ? std::optional(*fu) : std::nullopt;
	const QString before = mapping.write();
	const QList<Section> histSections = sectionsOf(ini, Historical, problems), futSections = sectionsOf(ini, Future, problems);
	if (std::none_of(histSections.cbegin(), histSections.cend(), [](const Section& s) { return s.role == OutputRole; }))
	{
		problems.append(QStringLiteral("an output is needed: a [%1%2%3%2name] section.").arg(Historical, Bar, OutputRole));
		return false;
	}
	for (const Section& f : futSections)
	{
		const Section* s = named(histSections, f.name);
		if (!s)
			problems.append(QStringLiteral("[%1] has no [%2%3%4%3%5] section.").arg(f.key, Historical, Bar, f.role, f.name));
		else if (s->role != f.role)
			problems.append(QStringLiteral("[%1]: '%2' is an %3 in %4.").arg(f.key, f.name, s->role.toLower(), Historical));
	}
	const std::vector<Json> oldHist = hist.objects("feature"), oldFut = fut ? fut->objects("feature") : std::vector<Json>();
	const CiSet previousOutputs = outputsOf(&hist);
	std::vector<Json> newHist, newFut;
	for (const Section& s : histSections)
	{
		Json f = Json::object();
		if (const Json* old = named(oldHist, s.name))
			f = *old;
		else
		{
			// a new one: shaped like an existing one, with only the lines written
			const auto like = std::find_if(oldHist.cbegin(), oldHist.cend(), [&](const Json& x) { return previousOutputs.contains(featureName(x)) == (s.role == OutputRole); });
			if (like != oldHist.cend())
				f = *like;
			else if (!oldHist.empty())
				f = oldHist.front();
			f[QStringLiteral("label")] = Json(QStringLiteral(""));
			f[QStringLiteral("dimMappings")] = Json::array();
			f[QStringLiteral("missingValues")] = Json(QStringLiteral("none"));
			f[QStringLiteral("outliers")] = Json(QStringLiteral("none"));
		}
		f[QStringLiteral("featureName")] = Json(s.name);
		applyRows(f, s.key, ini, ctx, get, problems);
		newHist.push_back(f);
		// the future data starts from its own pulled version, or from the historical one
		const Json* oldF = named(oldFut, s.name);
		Json g = oldF ? *oldF : f;
		g[QStringLiteral("featureName")] = Json(s.name);
		if (const Section* fs = named(futSections, s.name))
			applyRows(g, fs->key, ini, ctx, get, problems);
		newFut.push_back(g);
	}
	if (const Kvs* rows = ini.find(Prepare)) // per output and driver, on both copies
		for (const auto& [key, value] : *rows)
		{
			const qsizetype bar = key.lastIndexOf(Bar);
			if (bar < 0)
				continue;
			const QString name = key.left(bar).trimmed(), what = key.mid(bar + Bar.size()).trimmed(),
				prop = same(what, MissingKey) ? QStringLiteral("missingValues") : same(what, OutliersKey) ? QStringLiteral("outliers") : QString();
			if (prop.isNull())
				continue; // reported as an unknown line
			used.add(Prepare + QChar(1) + key);
			Json* target = named(newHist, name);
			const QString v = value.trimmed();
			if (!target)
				problems.append(QStringLiteral("[%1] %2: '%3' is not an output or driver.").arg(Prepare, key, name));
			else if (v.isEmpty())
				problems.append(QStringLiteral("[%1] %2 can't be empty.").arg(Prepare, key));
			else
			{
				(*target)[prop] = Json(v);
				if (Json* f = named(newFut, name))
					(*f)[prop] = Json(v);
			}
		}
	const auto names = [&](const QString& role) {
		QStringList l;
		for (const Section& s : histSections)
			if (s.role == role)
				l.append(s.name);
		return Json::array(l);
	};
	const auto fill = [&](Json& group, const std::vector<Json>& features) {
		group[QStringLiteral("outputFeatures")] = names(OutputRole);
		group[QStringLiteral("inputFeatures")] = names(DriverRole);
		Json a = Json::array();
		a.items = features;
		group[QStringLiteral("feature")] = a;
	};
	fill(hist, newHist);
	if (!fut)
		fut = hist;
	fill(*fut, newFut);
	mapping[QStringLiteral("features")] = hist;
	mapping[QStringLiteral("forecastFeatures")] = *fut;
	if (mapping.write() == before)
		return false;
	describe(oldHist, previousOutputs, oldFut, newHist, newFut, histSections, ctx, changes);
	return true;
}

} // namespace

QString jobName(const QString& xml) { return attr(apRoot(xml), "name"); }

bool isMemberLine(const QString& section, const QString& key, QString& dimension)
{
	dimension = QString();
	if (section.contains(Bar))
	{
		if (same(key, InputTypeKey) || same(key, CalendarKey))
			return false;
		dimension = key;
		return !key.isEmpty();
	}
	if (!same(section, Historical) && !same(section, Future))
		return false;
	if (std::none_of(slices.cbegin(), slices.cend(), [&](const Slice& s) { return same(s.key, key); }))
		dimension = key; // a Model Scope line
	return !key.isEmpty();
}

QString autoPredictToIni(const QString& xml, const Context& ctx)
{
	const El r = apRoot(xml);
	const bool multi = isMulti(r);
	const std::optional<Json> mapping = multi ? jsonOf(r, "MLModelMapping") : std::nullopt, options = jsonOf(r, "APPredictionOptions");
	const std::optional<QStringList> scope = scopeDimensions(r);
	QStringList out {
		QStringLiteral("; %1 — Auto Predict · %2").arg(attr(r, "name"), ctx.application),
		QStringLiteral("; The sections follow EPM's Auto Predict wizard: 1 Types · 2 Calendar · 3 Historical Data ·"),
		QStringLiteral("; 4 Future Data · 5 Prepare Data · 6 Model Settings."),
		QStringLiteral("; Deploy (from this file) imports the job into Planning only: Auto Predict is not part of"),
		QStringLiteral("; Calculation Manager. Execute runs it as an Auto Predict job."),
		QStringLiteral("; Members by name, lists separated by commas: type a few letters for the member list. A line"),
		QStringLiteral("; left out keeps its value; settings not shown here (insight thresholds …) stay as in EPM."),
	};
	bool unnamed = false;
	QStringList body;
	const auto line = [&](const QString& key, const QString& value) { body.append(key + QStringLiteral(" = ") + value); };
	const auto section = [&](const QString& name) { body.append(QLatin1Char('[') + name + QLatin1Char(']')); };
	section(Types);
	line(QStringLiteral("Description"), oneLine(valueOf(child(r, "description"))));
	body.append(QStringLiteral("; %1, %2 or %3 (%2 is chosen when the job is created in EPM)").arg(AutoPredict, Advanced, NoPrediction));
	line(QStringLiteral("Generate predictions"), prediction(r));
	body.append(QStringLiteral("; Insights: true or false"));
	for (const auto& [label, a] : insights)
		line(QLatin1String(label), yes(flag(r, a)));
	body.append(QString());
	section(CalendarStep);
	if (!ctx.calendars.isEmpty())
		body.append(QStringLiteral("; Calendars (Calendars.ini): ") + calendarNames(ctx));
	line(CalendarKey, attr(r, "calendarName"));
	if (const El range = child(r, "APBatchDateRange"))
	{
		line(QStringLiteral("Historical periods"), attr(range, "historicalPeriod"));
		line(QStringLiteral("Future periods"), attr(range, "futurePeriod"));
		body.append(QStringLiteral("; Start and end of the prediction: year->period"));
		line(QStringLiteral("Start"), period(child(range, "startDate")));
		line(QStringLiteral("End"), period(child(range, "endDate")));
	}
	body.append(QString());
	for (const QString& step : { Historical, Future })
	{
		const bool historical = step == Historical;
		section(step);
		body.append(historical ? QStringLiteral("; Define Model Scope: where the historical data that trains the model is")
			: QStringLiteral("; Define Model Scope: where the prediction data is stored"));
		for (const El& s : shownSlices(r))
		{
			const Slice& k = slices[sliceIndex(s)];
			if (k.section != step || isScopeHeader(r, s))
				continue;
			const QStringList items = split(membersOf(s));
			if (perDimension(s, k.key, scope))
				for (qsizetype i = 0; i < scope->size(); ++i)
					line((*scope)[i], items[i]);
			else
			{
				if (k.key != MembersKey)
					body.append(QStringLiteral("; ") + k.type);
				line(k.key, joinItems(items));
			}
		}
		body.append(QString());
		if (!mapping)
			continue;
		const Json* group = mapping->find(historical ? QStringLiteral("features") : QStringLiteral("forecastFeatures"));
		const CiSet outputs = outputsOf(group);
		if (historical)
		{
			body.append(QStringLiteral("; Output to predict and drivers (inputs): one section each, in this order. Add a driver with a"));
			body.append(QStringLiteral("; new [%1%2%3%2name] section (and its %4 one, else it copies this").arg(Historical, Bar, DriverRole, Future));
			body.append(QStringLiteral("; one); delete both sections to remove it. An empty dimension line removes that dimension."));
			body.append(QString());
		}
		for (const Json& f : group ? group->objects("feature") : std::vector<Json>())
		{
			section(step + Bar + (outputs.contains(featureName(f)) ? OutputRole : DriverRole) + Bar + featureName(f));
			line(InputTypeKey, f.str("inputType"));
			line(CalendarKey, f.str("frequency"));
			for (const Json& d : f.objects("dimMappings"))
			{
				QStringList shown;
				for (const QString& id : d.strings("members"))
				{
					shown.append(ctx.showMember(id));
					unnamed = unnamed || shown.last().startsWith(QLatin1String("{id:"));
				}
				line(d.str("dimension"), joinItems(shown));
			}
			body.append(QString());
		}
	}
	const auto optionLines = [&](const QString& step) {
		if (options)
			for (qsizetype i = 0; i < options->keys.size(); ++i)
				if (const auto [s, key] = optionKey(options->keys[i], multi); s == step)
					line(key, show(&options->items[size_t(i)]));
	};
	section(Prepare);
	optionLines(Prepare);
	if (mapping)
	{
		body.append(QStringLiteral("; Per output and driver — %1: none, zero …  %2: none, three_sigma (Replace with z_score) …").arg(MissingKey, OutliersKey));
		if (const Json* group = mapping->find(QStringLiteral("features")))
			for (const Json& f : group->objects("feature"))
			{
				line(featureName(f) + Bar + MissingKey, f.str("missingValues"));
				line(featureName(f) + Bar + OutliersKey, f.str("outliers"));
			}
	}
	body.append(QString());
	section(Settings);
	body.append(QStringLiteral("; Prediction options as EPM stores them: true / false, numbers, text"));
	optionLines(Settings);
	if (unnamed)
		out.append(QStringLiteral("; {id:…} is a member whose name isn't known: download the dimensions and members (Configure EPM Connection), then pull IPM again. It is kept as it is."));
	out.append(QString());
	return trimEndOf((out + body).join(QLatin1Char('\n')), "\n") + QLatin1Char('\n');
}

static void reportRepeated(const CiMap<Kvs>& ini, QStringList& problems)
{
	for (const auto& [section, rows] : ini)
		for (const QString& k : repeatedKeys(rows))
			problems.append(QStringLiteral("[%1] '%2' appears more than once.").arg(section, k));
}

Applied applyAutoPredict(const QString& xml, const QString& iniText, const Context& ctx, const QString& fileName)
{
	const CiMap<Kvs> ini = iniOf(iniText, fileName);
	const El r = apRoot(xml);
	const bool multi = isMulti(r);
	QStringList problems, changes;
	CiSet used;
	reportRepeated(ini, problems);
	const Getter get = [&](const QString& section, const QString& key) -> QString {
		if (const Kvs* rows = ini.find(section))
			for (const auto& [k, v] : *rows)
				if (same(k, key))
				{
					used.add(section + QChar(1) + k);
					return QStringLiteral("") + v.trimmed();
				}
		return {};
	};
	const auto changed = [&](const QString& section, const QString& key, const QString& before, const QString& after) {
		changes.append(QStringLiteral("[%1] %2: %3 → %4").arg(section, key, before.isEmpty() ? QStringLiteral("(none)") : before, after.isEmpty() ? QStringLiteral("(none)") : after));
	};
	if (const QString v = get(Types, QStringLiteral("Description")); !v.isNull())
	{
		El d = child(r, "description");
		const QString before = valueOf(d);
		if (v != oneLine(before))
		{
			if (!d)
				addFirst(r, d = newElement(QStringLiteral("description")));
			setValue(d, v);
			changed(Types, QStringLiteral("Description"), before, v);
		}
	}
	if (const QString v = get(Types, QStringLiteral("Generate predictions")); !v.isNull())
	{
		const QString current = prediction(r);
		QString want;
		for (const QString& p : { AutoPredict, Advanced, NoPrediction })
			if (same(p, v))
				want = p;
		if (want.isNull())
			problems.append(QStringLiteral("[%1] Generate predictions must be %2, %3 or %4, not '%5'.").arg(Types, AutoPredict, Advanced, NoPrediction, v));
		else if (want != current)
		{
			if (want == Advanced || current == Advanced)
				problems.append(QStringLiteral("[%1] Generate predictions: switching to or from %2 is done in EPM (it needs outputs and drivers).").arg(Types, Advanced));
			else
			{
				setAttr(r, "isAutoPredictJob", yes(want == AutoPredict));
				changed(Types, QStringLiteral("Generate predictions"), current, want);
			}
		}
	}
	for (const auto& [text, a] : insights)
	{
		const QString label = QLatin1String(text), v = get(Types, label);
		bool on = false;
		if (v.isNull())
			continue;
		if (!toBool(v, on))
			problems.append(QStringLiteral("[%1] %2 must be true or false, not '%3'.").arg(Types, label, v));
		else if (on != flag(r, a))
		{
			changed(Types, label, yes(!on), yes(on));
			setAttr(r, a, yes(on));
		}
	}
	if (const QString v = get(CalendarStep, CalendarKey); !v.isNull() && !same(v, attr(r, "calendarName")))
	{
		if (const Calendar* c = ctx.calendar(v))
		{
			changed(CalendarStep, CalendarKey, attr(r, "calendarName"), c->name);
			setAttr(r, "calendarName", c->name);
			setAttr(r, "calendarUuid", c->id);
		}
		else
			problems.append(QStringLiteral("[%1] '%2' is not a calendar in EPM (the pulled ones: %3). A new calendar is deployed from Calendars.ini first.")
				.arg(CalendarStep, v, calendarNames(ctx)));
	}
	if (const El range = child(r, "APBatchDateRange"))
	{
		for (const auto& [key, a] : { std::pair("Historical periods", "historicalPeriod"), std::pair("Future periods", "futurePeriod") })
		{
			const QString k = QLatin1String(key), v = get(CalendarStep, k), before = attr(range, a);
			if (v.isNull() || v == before)
				continue;
			bool ok = false;
			const int n = v.toInt(&ok);
			if (!ok || n < 0)
			{
				problems.append(QStringLiteral("[%1] %2 must be a whole number, not '%3'.").arg(CalendarStep, k, v));
				continue;
			}
			changed(CalendarStep, k, before, QString::number(n));
			setAttr(range, a, QString::number(n));
		}
		for (const auto& [key, name] : { std::pair("Start", "startDate"), std::pair("End", "endDate") })
		{
			const QString k = QLatin1String(key), v = get(CalendarStep, k);
			const El d = child(range, name);
			if (v.isNull() || !d || QString(v).remove(QLatin1Char(' ')) == period(d).remove(QLatin1Char(' ')))
				continue;
			const qsizetype arrow = v.indexOf(QLatin1String("->"));
			const QString year = v.left(std::max(qsizetype(0), arrow)).trimmed(), p = arrow < 0 ? QString() : v.mid(arrow + 2).trimmed();
			if (year.isEmpty() || p.isEmpty())
			{
				problems.append(QStringLiteral("[%1] %2 must be year->period (e.g. FY26->Jan), not '%3'.").arg(CalendarStep, k, v));
				continue;
			}
			changed(CalendarStep, k, period(d), year + QStringLiteral("->") + p);
			setAttr(d, "year", year);
			setAttr(d, "period", p);
		}
	}
	const std::optional<QStringList> scope = scopeDimensions(r);
	QList<std::pair<El, QString>> selections; // after all are read: the best case one is the scope of the others
	for (const El& s : shownSlices(r))
	{
		const Slice& k = slices[sliceIndex(s)];
		if (isScopeHeader(r, s))
			continue;
		const QStringList items = split(membersOf(s));
		const bool each = perDimension(s, k.key, scope);
		QStringList after;
		if (each)
			for (qsizetype i = 0; i < scope->size(); ++i)
			{
				const QString v = get(k.section, (*scope)[i]);
				after.append(v.isNull() ? items[i] : split(v).join(QLatin1Char(',')));
			}
		else
		{
			const QString v = get(k.section, k.key);
			if (v.isNull())
				continue;
			after = split(v);
		}
		const QString what = each ? QStringLiteral("Model Scope") : k.key;
		if (after.isEmpty() || after.contains(QString()))
		{
			problems.append(QStringLiteral("[%1] %2 can't be empty.").arg(k.section, each ? QStringLiteral("the Model Scope lines") : k.key));
			continue;
		}
		const QString joined = after.join(QLatin1Char(','));
		if (joined == membersOf(s))
			continue;
		if (items.size() + after.size() <= 12)
			changed(k.section, what, joinItems(items), joinItems(after));
		else
		{
			QStringList added, removed, parts;
			for (const QString& x : after)
				if (!items.contains(x) && !added.contains(x))
					added.append(x);
			for (const QString& x : items)
				if (!after.contains(x) && !removed.contains(x))
					removed.append(x);
			if (!added.isEmpty())
				parts.append(QStringLiteral("added ") + joinItems(added));
			if (!removed.isEmpty())
				parts.append(QStringLiteral("removed ") + joinItems(removed));
			if (parts.isEmpty())
				parts.append(QStringLiteral("order changed"));
			changes.append(QStringLiteral("[%1] %2: %3").arg(k.section, what, parts.join(QStringLiteral("; "))));
		}
		selections.append({ s, joined });
	}
	for (const auto& [s, joined] : selections)
	{
		El m = child(s, "MbrSelection");
		if (!m)
			add(s, m = newElement(QStringLiteral("MbrSelection")));
		setValue(m, joined);
	}
	if (std::optional<Json> options = jsonOf(r, "APPredictionOptions"))
	{
		bool any = false;
		for (qsizetype i = 0; i < options->keys.size(); ++i)
		{
			const auto [section, key] = optionKey(options->keys[i], multi);
			Json& current = options->items[size_t(i)];
			const QString v = get(section, key);
			if (v.isNull())
				continue;
			QString problem;
			const Json parsed = parseLike(current, v, problem);
			if (!problem.isNull())
			{
				problems.append(QStringLiteral("[%1] %2 %3, not '%4'.").arg(section, key, problem, v));
				continue;
			}
			if (parsed == current || (current.isNull() && v.isEmpty()))
				continue;
			changed(section, key, show(&current), show(&parsed));
			current = parsed;
			any = true;
		}
		if (any)
			setCData(child(r, "APPredictionOptions"), options->write());
	}
	std::optional<Json> mapping = multi ? jsonOf(r, "MLModelMapping") : std::nullopt;
	if (mapping)
	{
		if (applyFeatures(*mapping, ini, ctx, get, used, problems, changes))
			setCData(child(r, "MLModelMapping"), mapping->write());
	}
	else
		for (const QString& k : ini.keys())
			if (k.contains(Bar))
			{
				problems.append(QStringLiteral("[%1]: outputs and drivers are only part of %2.").arg(k, Advanced));
				break;
			}
	for (const auto& [section, rows] : ini)
	{
		const bool feature = section.contains(Bar);
		if (!feature && !containsCi(steps, section))
		{
			problems.append(QStringLiteral("[%1] is not a section of an Auto Predict job (they are: %2, and the outputs and drivers).").arg(section, joinItems(steps)));
			continue;
		}
		if (feature && !mapping)
			continue;
		for (const auto& [k, v] : rows)
			if (!used.contains(section + QChar(1) + k))
				problems.append(QStringLiteral("[%1] unknown line '%2'.").arg(section, k));
	}
	refuse(fileName, problems);
	return { xmlOf(r), changes, {} };
}

// ---- calendars

namespace
{

struct Field { QString key, json; bool list; };
const QList<Field> fields {
	{ QStringLiteral("Cubes"), QStringLiteral("planType"), true },
	{ QStringLiteral("Members"), QStringLiteral("membersExpression"), false },
	{ QStringLiteral("Start"), QStringLiteral("startDate"), false },
	{ QStringLiteral("Current"), QStringLiteral("currentDate"), false },
	{ QStringLiteral("End"), QStringLiteral("endDate"), false },
	{ QStringLiteral("Historical periods"), QStringLiteral("historicalPeriods"), false },
	{ QStringLiteral("Future periods"), QStringLiteral("futurePeriods"), false },
	{ QStringLiteral("Date mapping frequency"), QStringLiteral("dateMappingFreq"), false },
	{ QStringLiteral("Date mapping start date"), QStringLiteral("dateMappingStartDate"), false },
	{ QStringLiteral("Dimensions"), QStringLiteral("dims"), true },
};
const QString idKey = QStringLiteral("id"), DescriptionKey = QStringLiteral("Description");

const Field* fieldOfJson(const QString& json)
{
	for (const Field& f : fields)
		if (f.json == json)
			return &f;
	return nullptr;
}

Json details(const El& calendar)
{
	const QString t = valueOf(child(calendar, "IPMCalendarDetails"));
	return blank(t) ? Json::object() : Json::parse(t);
}

QString showField(const Json* j, bool list)
{
	if (!list)
		return show(j);
	QStringList l;
	if (j)
		for (const Json& i : j->items)
			l.append(quote(i.text));
	return joinItems(l);
}

} // namespace

QList<Calendar> readCalendars(const QString& xml)
{
	QList<Calendar> out;
	for (const El& c : children(parseXml(xml), "IPMCalendar"))
	{
		const Json d = details(c);
		out.append({ attr(c, "name"), d.str("id"), d.strings("planType") });
	}
	return out;
}

QString calendarsToIni(const QString& xml, const QString& application)
{
	QStringList out {
		QStringLiteral("; Calendars — IPM · %1").arg(application),
		QStringLiteral("; One section per calendar, named like it. Start, Current, End: year->period (substitution"),
		QStringLiteral("; variables allowed, e.g. &Budget_Year->Jan). Cubes and Dimensions: lists separated by commas."),
		QStringLiteral("; Deploy (from this file) imports the calendars into Planning only. A new section adds a"),
		QStringLiteral("; calendar. Auto Predict jobs refer to a calendar by an ID kept out of sight: renaming a section"),
		QStringLiteral("; makes a new calendar, and a section removed here is kept as it is (remove calendars in EPM)."),
		QString(),
	};
	for (const El& c : children(parseXml(xml), "IPMCalendar"))
	{
		const Json d = details(c);
		out.append(QStringLiteral("[%1]").arg(attr(c, "name")));
		out.append(DescriptionKey + QStringLiteral(" = ") + attr(c, "description"));
		for (const Field& f : fields)
			if (const Json* j = d.find(f.json); j && !j->isNull())
				out.append(f.key + QStringLiteral(" = ") + showField(j, f.list));
		for (const QString& k : d.keys)
			if (k != idKey && !fieldOfJson(k))
				out.append(k + QStringLiteral(" = ") + show(d.find(k)));
		out.append(QString());
	}
	return trimEndOf(out.join(QLatin1Char('\n')), "\n") + QLatin1Char('\n');
}

Applied applyCalendars(const QString& xml, const QString& iniText, const QString& fileName, const QString& user)
{
	const CiMap<Kvs> ini = iniOf(iniText, fileName);
	const El root = parseXml(xml);
	if (root->name != QLatin1String("IPMCalendars"))
		throw EpmException(QStringLiteral("The pulled Calendar.xml has no <IPMCalendars>. Pull IPM again."));
	QStringList problems, changes, notes;
	const Els before = children(root, "IPMCalendar");
	Els after;
	reportRepeated(ini, problems);
	for (const auto& [section, rows] : ini)
	{
		const QString name = section.trimmed();
		El old;
		for (const El& c : before)
			if (!old && same(attr(c, "name"), name))
				old = c;
		El cal;
		if (old)
			cal = clone(old);
		else
		{
			cal = newElement(QStringLiteral("IPMCalendar"), { { QStringLiteral("name"), name }, { QStringLiteral("description"), QStringLiteral("") },
				{ QStringLiteral("modifiedBy"), QStringLiteral("") + user } });
			add(cal, newElement(QStringLiteral("IPMCalendarDetails")));
		}
		Json d = details(cal);
		const Json was = d;
		const QString beforeDescription = attr(cal, "description");
		if (!old)
			d[idKey] = Json(QUuid::createUuid().toString(QUuid::WithoutBraces));
		for (const auto& [key, value] : rows)
		{
			const QString v = value.trimmed();
			if (same(key, DescriptionKey))
			{
				setAttr(cal, "description", QStringLiteral("") + v);
				continue;
			}
			const Field* field = nullptr;
			for (const Field& f : fields)
				if (same(f.key, key))
					field = &f;
			QString json = field ? field->json : QString();
			if (!field)
				for (const QString& k : d.keys)
					if (k != idKey && same(k, key))
						json = k;
			if (json.isNull())
			{
				problems.append(QStringLiteral("[%1] unknown line '%2'.").arg(name, key));
				continue;
			}
			if (field && field->list)
			{
				QStringList l;
				for (const QString& i : split(v))
					l.append(unquote(i));
				d[json] = Json::array(l);
				continue;
			}
			const Json* there = d.find(json);
			const Json current = there ? *there : json == QLatin1String("historicalPeriods") || json == QLatin1String("futurePeriods") || json == QLatin1String("dateMappingFreq")
				? Json::number(QStringLiteral("0"), true) : Json(QStringLiteral(""));
			QString problem;
			const Json parsed = parseLike(current, v, problem);
			if (!problem.isNull())
				problems.append(QStringLiteral("[%1] %2 %3, not '%4'.").arg(name, key, problem, v));
			else if (!(current.isNull() && v.isEmpty()))
				d[json] = parsed;
		}
		if (!old)
			for (const Field& f : fields)
				if (f.json != QLatin1String("dateMappingStartDate") && !d.find(f.json))
					problems.append(QStringLiteral("[%1] is a new calendar: '%2' is needed.").arg(name, f.key));
		El holder = child(cal, "IPMCalendarDetails");
		if (!holder)
			add(cal, holder = newElement(QStringLiteral("IPMCalendarDetails")));
		setCData(holder, d.write());
		after.append(cal);
		if (!old)
		{
			changes.append(QStringLiteral("new calendar [%1]").arg(name));
			continue;
		}
		if (beforeDescription != attr(cal, "description"))
			changes.append(QStringLiteral("[%1] %2: %3 → %4").arg(name, DescriptionKey, beforeDescription, attr(cal, "description")));
		for (const QString& k : d.keys)
		{
			const Json *a = was.find(k), *b = d.find(k);
			if (a && *a == *b)
				continue;
			const Field* f = fieldOfJson(k);
			changes.append(QStringLiteral("[%1] %2: %3 → %4").arg(name, f ? f->key : k, showField(a, f && f->list), showField(b, f && f->list)));
		}
	}
	for (const El& gone : before)
		if (std::none_of(after.cbegin(), after.cend(), [&](const El& a) { return same(attr(a, "name"), attr(gone, "name")); }))
		{
			notes.append(QStringLiteral("[%1] isn't in %2: it is kept as it is (calendars are removed in EPM).").arg(attr(gone, "name"), fileName));
			after.append(gone);
		}
	refuse(fileName, problems);
	root->nodes.clear();
	for (const El& c : after)
		add(root, c);
	return { xmlOf(root), changes, notes };
}

// ---- pull

QString Plan::label() const
{
	return kind == Kind::AutoPredict ? QStringLiteral("Auto Predict '%1'").arg(artifact) : kind == Kind::Calendars ? QStringLiteral("the IPM calendars") : QStringLiteral("the IPM events");
}

static std::pair<QString, QStringList> findArtifacts(EpmClient& client, const QString& app, const Log& log)
{
	static const QStringList others { QStringLiteral("Calculation Manager"), QStringLiteral("Groups and Membership"), QStringLiteral("Document Repository"),
		QStringLiteral("Data Management"), QStringLiteral("Data Integration") };
	const QString core = QStringLiteral("Core");
	QStringList categories;
	try
	{
		for (const QJsonValue& i : client.get(QStringLiteral("/interop/rest/v2/migration/categories/list"), true).value(QLatin1String("items")).toArray())
		{
			const QString a = i[QLatin1String("categoryName")].toString(), n = a.isNull() ? i[QLatin1String("name")].toString() : a;
			if (!blank(n) && !containsCi(categories, n))
				categories.append(n);
		}
		say(log, QStringLiteral("Migration categories: ") + joinItems(categories));
	}
	catch (const EpmException& e) { say(log, QStringLiteral("Could not list the migration categories: ") + e.message()); }
	if (categories.isEmpty())
		categories.append(core);
	categories.removeIf([](const QString& c) { return containsCi(others, c); });
	const auto rank = [&](const QString& c) { return same(c, core) ? 0 : c.contains(QLatin1String("Planning"), Qt::CaseInsensitive) ? 1 : 2; };
	std::stable_sort(categories.begin(), categories.end(), [&](const QString& a, const QString& b) { return rank(a) < rank(b); });
	QStringList searched;
	for (const QString& category : categories)
	{
		searched.append(category);
		QJsonObject tree;
		try { tree = client.post(QStringLiteral("/interop/rest/v2/migration/categories/artifacts/list"), { { QStringLiteral("categoryName"), category } }, true); }
		catch (const EpmException& e)
		{
			say(log, QStringLiteral("'%1': could not list its artifacts — %2").arg(category, e.message()));
			continue;
		}
		if (tree.value(QLatin1String("status")).toInt() > 0)
		{
			say(log, QStringLiteral("'%1': %2").arg(category, tree.value(QLatin1String("details")).toString()));
			continue;
		}
		QList<Kv> found;
		const std::function<void(const QJsonArray&, const QString&)> walk = [&](const QJsonArray& nodes, const QString& parent) {
			for (const QJsonValue& n : nodes)
			{
				const QString a = n[QLatin1String("name")].toString(), name = a.isNull() ? n[QLatin1String("displayName")].toString() : a,
					full = trimEndOf(n[QLatin1String("path")].toString(), "/") + QLatin1Char('/') + name;
				if (same(parent, QStringLiteral("Global Artifacts")))
				{
					if (same(name, autoPredictFolder))
						found.append({ name, full + QLatin1Char('/') });
					else if (same(name, QStringLiteral("Calendar")) || same(name, QStringLiteral("Events")))
						found.append({ name, full });
				}
				walk(n[QLatin1String("children")].toArray(), name);
			}
		};
		walk(tree.value(QLatin1String("items")).toArray(), {});
		if (found.isEmpty())
		{
			say(log, QStringLiteral("'%1': no IPM artifacts.").arg(category));
			continue;
		}
		QList<Kv> mine; // of several applications, this connection's
		for (const Kv& f : found)
			if (f.second.contains(QLatin1Char('/') + app + QLatin1Char('/'), Qt::CaseInsensitive))
				mine.append(f);
		CiMap<QString> one;
		for (const auto& [what, path] : mine.isEmpty() ? found : mine)
			if (!one.contains(what))
				one[what] = path;
		QStringList list;
		for (const auto& [what, path] : one)
			list.append(path);
		say(log, QStringLiteral("'%1' holds the IPM artifacts: %2").arg(category, list.join(QStringLiteral(" · "))));
		return { category, list };
	}
	throw EpmException(QStringLiteral("EPM's migration lists don't show the IPM artifacts (Global Artifacts › Auto Predict, Calendar, Events) in any category searched (%1). "
		"Check in EPM (Tools › Migration) that the application has them and that this user is a Service Administrator.").arg(joinItems(searched)));
}

static void extract(const Connection& c, const QString& zip, const Log& log)
{
	const QString dir = packageDir(c.folder);
	readOnlyScripts::clearDirectory(dir);
	makeDir(dir);
	unzipTo(zip, dir);
	const QString hp = hpDir(c.folder);
	if (hp.isNull())
		throw EpmException(QStringLiteral("The IPM export holds no Planning (HP-…) package."));
	for (const QString& other : foldersIn(dir))
		if (other != hp)
		{
			say(log, QStringLiteral("Not part of IPM, removed: ") + nameOf(other));
			readOnlyScripts::deleteDirectory(other);
		}
	const QString resource = join(hp, QStringLiteral("resource")), global = join(resource, QStringLiteral("Global Artifacts"));
	for (const QString& f : filesUnder(resource))
	{
		if (f.startsWith(join(global, autoPredictFolder) + QLatin1Char('/')) || f == join(global, QStringLiteral("Calendar.xml")) || f == join(global, QStringLiteral("Events.xml")))
			continue;
		say(log, QStringLiteral("Not part of IPM, removed: ") + f.mid(resource.size() + 1));
		QFile::remove(f);
	}
	readOnlyScripts::deleteEmptyFolders(resource);
}

void writeEditFiles(const Connection& c, IpmPullResult& result, const Log& log)
{
	const QString edit = editDir(c);
	readOnlyScripts::clearFiles(edit);
	makeDir(edit);
	result.folder = edit;
	const Context ctx = Context::of(c);
	const QString jobs = join(globalDir(c.folder), autoPredictFolder);
	if (isDir(jobs))
	{
		const QString target = join(edit, autoPredictFolder);
		makeDir(target);
		for (const QString& f : sortedCi(filesUnder(jobs, false)))
		{
			if (!f.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
				continue;
			try
			{
				const QString xml = readTextOrThrow(f);
				writeText(join(target, paths::toFileName(jobName(xml)) + autoPredictSuffix), autoPredictToIni(xml, ctx));
				++result.jobs;
			}
			catch (const EpmException& e)
			{
				say(log, QStringLiteral("[WARN] %1: could not be written as an .ini — %2").arg(nameOf(f), e.message()));
				++result.skipped;
			}
		}
	}
	if (const QString f = pulledCalendar(c.folder); !f.isNull())
	{
		writeText(join(edit, calendarsIni), calendarsToIni(readTextOrThrow(f), c.application));
		result.calendars = int(ctx.calendars.size());
	}
	if (const QString f = pulledEvents(c.folder); !f.isNull())
	{
		copyFile(f, join(edit, eventsXml));
		setReadOnly(join(edit, eventsXml), false);
		result.events = true;
	}
	readOnlyScripts::deleteEmptyFolders(edit);
	if (c.readOnly)
		say(log, QStringLiteral("Read-only connection: %1 IPM files marked read-only.").arg(readOnlyScripts::apply(edit, true) + readOnlyScripts::apply(packageDir(c.folder), true)));
}

IpmPullResult pull(const Connection& c, const Log& outer)
{
	const Log log = [&](const QString& m) { say(outer, QStringLiteral("[IPM] ") + m); };
	IpmPullResult result;
	const QString snapshot = QStringLiteral("IPM_") + QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd_HHmmss"));
	const QTemporaryDir temp;
	const QString zip = temp.filePath(snapshot + QStringLiteral(".zip"));
	EpmClient client(c);
	const auto [category, list] = findArtifacts(client, c.application, log);
	log(QStringLiteral("Submitting the IPM export from '%1' (snapshot: %2): %3").arg(category, snapshot, list.join(QStringLiteral(" · "))));
	const Reply r = client.exportArtifacts(snapshot, category, list);
	if (r.json.isEmpty())
		throw EpmException(QStringLiteral("EPM Cloud returned an empty response to the IPM export request."));
	if (r.status > 0)
		throw EpmException(QStringLiteral("EPM rejected the IPM export (status %1): %2").arg(r.status).arg(r.details.isNull() ? QStringLiteral("(no details)") : r.details));
	bool cleaned = false;
	try
	{
		if (r.status != 0)
		{
			if (blank(r.jobStatusUrl()))
				throw EpmException(QStringLiteral("The IPM export response has no 'Job Status' link to wait on."));
			log(QStringLiteral("Export accepted; waiting for it…"));
			log(QStringLiteral("Export done. details='%1'").arg(client.poll(r.jobStatusUrl(), 30).details));
		}
		QString problem;
		for (int attempt = 1; attempt <= 2; ++attempt)
		{
			try
			{
				downloadSnapshot(client, snapshot, zip, outer);
				problem = QString();
				break;
			}
			catch (const EpmException& e)
			{
				problem = e.message();
				if (attempt == 1)
				{
					log(QStringLiteral("[WARN] Download failed: %1. Retrying once in 5 s…").arg(problem));
					sleepMs(std::min(5000, EpmClient::pollInterval() * 2));
				}
			}
		}
		result.cleanupError = removeSnapshot(client, snapshot, outer);
		cleaned = true;
		if (!problem.isNull())
			throw EpmException(QStringLiteral("The IPM download failed twice: ") + problem);
		extract(c, zip, log);
		writeEditFiles(c, result, log);
	}
	catch (const EpmException& e)
	{
		if (cleaned)
			throw;
		log(QStringLiteral("The IPM pull stopped (%1). Removing its export from EPM Cloud…").arg(e.message()));
		const QString cleanup = removeSnapshot(client, snapshot, outer);
		throw EpmException(e.message() + (cleanup.isNull() ? QString() : QStringLiteral(" (the export could not be removed from EPM Cloud: %1)").arg(cleanup)));
	}
	log(QStringLiteral("IPM ready in %1: %2 Auto Predict job(s), %3 calendar(s)%4").arg(result.folder).arg(result.jobs).arg(result.calendars)
		.arg(result.events ? QStringLiteral(", events.") : QStringLiteral(".")));
	return result;
}

// ---- local changes

static const char* const notPulled = "isn't in the last IPM pull";
static const char* const notPulledMany = "aren't in the last IPM pull";

QList<Change> scan(const Connection& c)
{
	QList<Change> out;
	const QString root = paths::scriptsRoot(c.folder, c.name);
	for (const QString& f : filesUnder(editDir(c)))
	{
		if (localChanges::isLocalCopy(f) || nameOf(f).startsWith(QLatin1Char('.')))
			continue;
		QString reason;
		const QString missing = QStringLiteral("not in the last pull"), changed = QStringLiteral("changed");
		try
		{
			const auto p = plan(c, f);
			reason = !p ? missing : p->changes.size() + p->notes.size() > 0 ? changed : QString();
		}
		catch (const EpmException& e) { reason = e.message().contains(QLatin1String(notPulled)) ? missing : changed; } // can't be read back: edited
		if (!reason.isNull())
			out.append({ f, f.mid(root.size() + 1), reason });
	}
	return localChanges::sorted(out);
}

QList<Change> copies(const Connection& c)
{
	QList<Change> out;
	const QString root = paths::scriptsRoot(c.folder, c.name);
	for (const QString& f : filesUnder(editDir(c)))
		if (localChanges::isLocalCopy(f))
			out.append({ f, f.mid(root.size() + 1), QStringLiteral("local copy") });
	return out;
}

// ---- deploy

std::optional<Plan> plan(const Connection& c, const QString& path)
{
	QString job;
	const Kind kind = kindOf(path, &job);
	if (kind == Kind::None)
		return {};
	const QString text = readTextOrThrow(path), file = nameOf(path);
	Plan p;
	p.kind = kind;
	if (kind == Kind::AutoPredict)
	{
		p.pulledPath = pulledAutoPredict(c.folder, job);
		if (p.pulledPath.isNull())
			throw EpmException(QStringLiteral("'%1' %2. Auto Predict jobs are created in EPM; pull IPM to get a new one (or one renamed there).").arg(job, QLatin1String(notPulled)));
		const QString xml = readTextOrThrow(p.pulledPath);
		const Applied a = applyAutoPredict(xml, text, Context::of(c), file);
		p.artifact = jobName(xml);
		p.parentPath = QStringLiteral("/Global Artifacts/Auto Predict");
		p.xml = a.xml;
		p.changes = a.changes;
		return p;
	}
	p.parentPath = QStringLiteral("/Global Artifacts");
	if (kind == Kind::Calendars)
	{
		p.pulledPath = pulledCalendar(c.folder);
		if (p.pulledPath.isNull())
			throw EpmException(QStringLiteral("The calendars %1. Pull IPM first.").arg(QLatin1String(notPulledMany)));
		const Applied a = applyCalendars(readTextOrThrow(p.pulledPath), text, file, c.username);
		p.artifact = QStringLiteral("Calendar");
		p.xml = a.xml;
		p.changes = a.changes;
		p.notes = a.notes;
		return p;
	}
	p.pulledPath = pulledEvents(c.folder);
	if (p.pulledPath.isNull())
		throw EpmException(QStringLiteral("The events %1. Pull IPM first.").arg(QLatin1String(notPulledMany)));
	try { parseXml(text); }
	catch (const EpmException& e) { throw EpmException(QStringLiteral("%1 is not valid XML: %2").arg(file, e.message())); }
	p.artifact = QStringLiteral("Events");
	p.xml = text;
	if (lf(text).trimmed() != lf(readTextOrThrow(p.pulledPath)).trimmed())
		p.changes.append(file);
	return p;
}

QByteArray buildPackage(const Connection& c, const Plan& plan)
{
	const QString pkg = packageDir(c.folder), hp = hpDir(c.folder);
	if (hp.isNull())
		throw EpmException(QStringLiteral("IPM was never pulled for this connection. Pull IPM first."));
	const QString hpFolder = nameOf(hp), resource = plan.pulledPath.mid(hp.size() + 1);
	const auto load = [](const QString& path) {
		if (!isFile(path))
			throw EpmException(QStringLiteral("%1 is missing. Pull IPM again.").arg(path));
		return loadXml(path);
	};
	const auto text = [](const El& root) { return (QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n") + toXmlIndented(root)).toUtf8(); };
	const auto manifest = [&](const QString& path) {
		const El root = load(path);
		for (const El& task : descendants(root, "Task", true))
		{
			for (const El& a : children(task, "Artifact"))
				removeNode(a);
			add(task, newElement(QStringLiteral("Artifact"), { { QStringLiteral("recursive"), QStringLiteral("false") }, { QStringLiteral("parentPath"), plan.parentPath },
				{ QStringLiteral("pattern"), plan.artifact } }));
		}
		return text(root);
	};
	const El listing = load(join(hp, QStringLiteral("info"), QStringLiteral("listing.xml")));
	for (const El& e : children(listing, "resource"))
		if (!same(attr(e, "name"), plan.artifact) || !same(attr(e, "path"), plan.parentPath))
			removeNode(e);
	for (const El& e : children(listing, "folder"))
		if (!(plan.parentPath + QLatin1Char('/')).startsWith(attr(e, "path") + QLatin1Char('/'), Qt::CaseInsensitive))
			removeNode(e);
	if (children(listing, "resource").isEmpty())
		addFirst(listing, newElement(QStringLiteral("resource"), { { QStringLiteral("name"), plan.artifact }, { QStringLiteral("id"), plan.artifact },
			{ QStringLiteral("type"), plan.kind == Kind::AutoPredict ? QStringLiteral("APJob") : plan.kind == Kind::Calendars ? QStringLiteral("IPM Calendar") : QStringLiteral("IPM Event") },
			{ QStringLiteral("path"), plan.parentPath }, { QStringLiteral("pathAlias"), plan.parentPath } }));
	QList<std::pair<QString, QByteArray>> zip;
	const QString exportXml = QStringLiteral("Export.xml"), importXml = QStringLiteral("Import.xml");
	if (isFile(join(pkg, exportXml)))
		zip.append({ exportXml, manifest(join(pkg, exportXml)) });
	zip.append({ importXml, manifest(join(pkg, importXml)) });
	zip.append({ hpFolder + QStringLiteral("/Import.xml"), manifest(join(hp, importXml)) });
	zip.append({ hpFolder + QStringLiteral("/info/listing.xml"), text(listing) });
	if (const QString info = readText(join(hp, QStringLiteral("info"), QStringLiteral("sourceInfo.xml"))); !info.isNull())
		zip.append({ hpFolder + QStringLiteral("/info/sourceInfo.xml"), info.toUtf8() });
	zip.append({ hpFolder + QLatin1Char('/') + resource, plan.xml.toUtf8() });
	return zipBytes(zip);
}

DeployResult deploy(const Connection& c, const Plan& plan, const Log& log, const DeploySteps& step)
{
	DeployResult result;
	const QString snapshot = snapshotName(c.username);
	say(log, QStringLiteral("Snapshot name: %1.zip").arg(snapshot));
	EpmClient client(c);
	if (step)
		step(DeployStep::BuildPackage);
	say(log, QStringLiteral("Building the deployment package for %1 (Planning only)…").arg(plan.label()));
	uploadAndImport(client, snapshot, buildPackage(c, plan), plan.label(), result, log, step);
	try
	{
		setReadOnly(plan.pulledPath, false);
		writeText(plan.pulledPath, plan.xml); // the base of the next deployment
	}
	catch (const EpmException& e) { say(log, QStringLiteral("  [WARN] Could not record the deployed version locally: ") + e.message()); }
	if (step)
		step(DeployStep::CleanUp);
	result.cleanupError = removeSnapshot(client, snapshot, log);
	return result;
}

// ---- run

ExecuteResult runAutoPredict(const Connection& c, const QString& job, bool forceRun, const QString& paginatedDimension, const Log& log, const ExecuteSteps& step)
{
	return executeJob(c, AutoPredict, job, { { QStringLiteral("forceRun"), forceRun }, { QStringLiteral("paginatedDim"), QStringLiteral("") + paginatedDimension } }, AutoPredict, log, step);
}

QStringList paginationDimensions(const Connection& c, const QString& job)
{
	const auto md = EpmMetadata::load(c.folder);
	if (!md->hasDimensions())
		return {};
	QStringList dims;
	try
	{
		if (const QString pulled = pulledAutoPredict(c.folder, job); !pulled.isNull())
		{
			const Context ctx = Context::of(c);
			if (const Calendar* cal = ctx.calendar(attr(parseXml(readText(pulled)), "calendarName")))
				for (const QString& cube : cal->cubes)
					dims += md->cubes.value(cube);
		}
	}
	catch (const EpmException&) {}
	return sortedCi(distinctCi(dims.isEmpty() ? md->byName.keys() : dims));
}

} // namespace calc::ipm
