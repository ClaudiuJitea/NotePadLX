// Variables, cubes, dimensions and members. GPL v3, see CalcStudioEPM.cpp.

#include "Epm.h"

#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <thread>

namespace calc
{

QString MemberNode::id() const
{
	for (const char* k : { "id", "memberId" })
		for (const auto& [n, v] : fields)
			if (n == QLatin1String(k))
				return v;
	return {};
}

static QMutex g_mutex; // the lazy indexes and the cache

void DimensionInfo::index() const
{
	const QMutexLocker lock(&g_mutex);
	if (_indexed)
		return;
	for (int i = 0; i < nodes.size(); ++i)
	{
		_children[(nodes[i].parent.isNull() ? name : nodes[i].parent).toLower()].append(i);
		if (!nodes[i].name.isEmpty())
			_positions[nodes[i].name.toLower()].append(i);
	}
	_indexed = true;
}

QList<const MemberNode*> DimensionInfo::childrenOf(const QString& parent) const
{
	index();
	QList<const MemberNode*> out;
	for (const int i : _children.value((parent.isNull() ? name : parent).toLower()))
		out.append(&nodes[i]);
	return out;
}

QList<const MemberNode*> DimensionInfo::positionsOf(const QString& member) const
{
	index();
	QList<const MemberNode*> out;
	for (const int i : _positions.value(member.toLower()))
		out.append(&nodes[i]);
	return out;
}

QStringList DimensionInfo::pathOf(const MemberNode& node) const
{
	QStringList path { node.name };
	CiSet seen(path);
	QString p = node.parent;
	while (!p.isEmpty() && !same(p, name) && seen.add(p))
	{
		path.prepend(p);
		const auto positions = positionsOf(p);
		p = positions.isEmpty() ? QString() : positions.first()->parent;
	}
	path.prepend(name);
	return path;
}

Dimension EpmMetadata::get(const QString& cube, const QString& dimension) const
{
	if (const CiMap<Dimension>* dims = cube.isEmpty() ? nullptr : byCube.find(cube))
		if (const Dimension* d = dims->find(dimension))
			return *d;
	return byName.value(dimension);
}

void EpmMetadata::buildUnion()
{
	byName.clear();
	CiMap<std::shared_ptr<DimensionInfo>> all;
	CiMap<QSet<QString>> seen;
	for (const auto& [cube, dims] : byCube)
		for (const auto& [n, d] : dims)
		{
			std::shared_ptr<DimensionInfo>& u = all[d->name];
			if (!u)
			{
				u = std::make_shared<DimensionInfo>();
				u->name = d->name;
				u->dimType = d->dimType;
				u->fields = d->fields;
			}
			QSet<QString>& known = seen[d->name];
			for (const MemberNode& m : d->nodes)
			{
				const QString key = (m.name + QChar(1) + m.parent).toLower();
				if (!known.contains(key))
				{
					known.insert(key);
					u->nodes.append(m);
				}
			}
			u->members += d->members;
			u->aliases += d->aliases;
		}
	for (const auto& [n, u] : all)
	{
		u->members = distinctCi(u->members);
		u->aliases = distinctCi(u->aliases);
		byName[n] = u;
	}
}

QStringList EpmMetadata::dimensionsOfMember(const QString& name, const QString& cube) const
{
	if (!hasDimensions() || name.isEmpty())
		return {};
	const QMutexLocker lock(&g_mutex);
	const QString key = byCube.contains(cube) ? cube.toLower() : QStringLiteral("");
	auto it = _index.find(key);
	if (it == _index.end())
	{
		QHash<QString, QStringList> index;
		for (const auto& [n, d] : key.isEmpty() ? byName : *byCube.find(cube))
		{
			const auto put = [&](const QString& m) {
				if (m.isEmpty())
					return;
				QStringList& l = index[m.toLower()];
				if (!l.contains(d->name))
					l.append(d->name);
			};
			put(d->name);
			for (const QString& m : d->members)
				put(m);
			for (const QString& a : d->aliases)
				put(a);
		}
		it = _index.insert(key, index);
	}
	return it->value(name.toLower());
}

EpmMetadata::Hit EpmMetadata::memberById(const QString& id) const
{
	if (id.isEmpty())
		return {};
	const QMutexLocker lock(&g_mutex);
	if (!_idsReady)
	{
		for (const auto& [n, d] : byName)
			for (const MemberNode& m : d->nodes)
				if (const QString i = m.id().toLower(); !i.isEmpty() && !_ids.contains(i))
					_ids.insert(i, { d, &m });
		_idsReady = true;
	}
	return _ids.value(id.trimmed().toLower());
}

QList<SubstitutionVariable> EpmMetadata::substitutionNamed(const QString& name) const
{
	QList<SubstitutionVariable> out;
	for (const SubstitutionVariable& v : substitution)
		if (same(v.name, name))
			out.append(v);
	return out;
}

const UserVariable* EpmMetadata::userNamed(const QString& name) const
{
	for (const UserVariable& v : user)
		if (same(v.name, name))
			return &v;
	return nullptr;
}

// ---- files

QString EpmMetadata::folder(const QString& localFolder) { return join(localFolder, paths::epmDir); }
static QString variablesFile(const QString& f) { return join(EpmMetadata::folder(f), QStringLiteral("variables_epm.json")); }
static QString dimensionsFile(const QString& f) { return join(EpmMetadata::folder(f), QStringLiteral("dimensions.json")); }

static QHash<QString, std::pair<QDateTime, std::shared_ptr<const EpmMetadata>>> g_cache;

static void write(const QString& path, const QJsonObject& o)
{
	writeJson(path + QStringLiteral(".tmp"), QJsonDocument(o), true);
	QFile::remove(path);
	if (!QFile::rename(path + QStringLiteral(".tmp"), path))
		throw EpmException(QStringLiteral("Could not write the file '%1'.").arg(path));
	const QMutexLocker lock(&g_mutex);
	g_cache.remove(dirOf(path));
}

static QString str(const QJsonObject& o, const char* key) { return o.value(QLatin1String(key)).toString(); }
static QStringList strs(const QJsonObject& o, const char* key)
{
	QStringList out;
	for (const QJsonValue& v : o.value(QLatin1String(key)).toArray())
		out.append(v.toString());
	return out;
}
static QJsonObject fieldsJson(const Kvs& f)
{
	QJsonObject o;
	for (const auto& [k, v] : f)
		o.insert(k, v);
	return o;
}
static Kvs fieldsFrom(const QJsonObject& o)
{
	Kvs f;
	for (auto it = o.begin(); it != o.end(); ++it)
		f.append({ it.key(), it->toString() });
	return f;
}

void EpmMetadata::saveVariables(const QString& localFolder) const
{
	QJsonArray s, u;
	for (const SubstitutionVariable& v : substitution)
		s.append(QJsonObject { { QStringLiteral("Name"), v.name }, { QStringLiteral("Value"), v.value }, { QStringLiteral("PlanType"), v.planType } });
	for (const UserVariable& v : user)
		u.append(QJsonObject { { QStringLiteral("Name"), v.name }, { QStringLiteral("Dimension"), v.dimension }, { QStringLiteral("Definition"), v.definition } });
	write(variablesFile(localFolder), { { QStringLiteral("PulledAt"), variablesPulled.toString(Qt::ISODate) }, { QStringLiteral("SubstitutionVariables"), s }, { QStringLiteral("UserVariables"), u } });
}

void EpmMetadata::saveDimensions(const QString& localFolder) const
{
	QJsonObject c, b;
	for (const auto& [cube, dims] : cubes)
		c.insert(cube, QJsonArray::fromStringList(dims));
	for (const auto& [cube, dims] : byCube)
	{
		QJsonObject one;
		for (const auto& [n, d] : dims)
		{
			QJsonArray nodes;
			for (const MemberNode& m : d->nodes)
			{
				QJsonObject o { { QStringLiteral("n"), m.name }, { QStringLiteral("p"), m.parent } };
				if (!m.alias.isNull())
					o.insert(QStringLiteral("a"), m.alias);
				if (!m.fields.isEmpty())
					o.insert(QStringLiteral("f"), fieldsJson(m.fields));
				nodes.append(o);
			}
			QJsonObject o { { QStringLiteral("Name"), d->name }, { QStringLiteral("DimType"), d->dimType }, { QStringLiteral("Members"), QJsonArray::fromStringList(d->members) },
				{ QStringLiteral("Aliases"), QJsonArray::fromStringList(d->aliases) }, { QStringLiteral("Nodes"), nodes } };
			if (!d->density.isNull())
				o.insert(QStringLiteral("Density"), d->density);
			if (!d->fields.isEmpty())
				o.insert(QStringLiteral("Fields"), fieldsJson(d->fields));
			one.insert(n, o);
		}
		b.insert(cube, one);
	}
	write(dimensionsFile(localFolder), { { QStringLiteral("PulledAt"), dimensionsPulled.toString(Qt::ISODate) }, { QStringLiteral("Cubes"), c }, { QStringLiteral("ByCube"), b } });
}

QDateTime EpmMetadata::dimensionsPulledAt(const QString& localFolder) { return QFileInfo(dimensionsFile(localFolder)).lastModified(); }

static Dimension dimensionFrom(const QJsonObject& o)
{
	auto d = std::make_shared<DimensionInfo>();
	d->name = str(o, "Name");
	d->dimType = str(o, "DimType");
	d->density = str(o, "Density");
	d->members = strs(o, "Members");
	d->aliases = strs(o, "Aliases");
	d->fields = fieldsFrom(o.value(QLatin1String("Fields")).toObject());
	for (const QJsonValue& v : o.value(QLatin1String("Nodes")).toArray())
	{
		const QJsonObject n = v.toObject();
		d->nodes.append({ str(n, "n"), str(n, "a"), str(n, "p"), fieldsFrom(n.value(QLatin1String("f")).toObject()) });
	}
	return d;
}

std::shared_ptr<const EpmMetadata> EpmMetadata::load(const QString& localFolder)
{
	auto m = std::make_shared<EpmMetadata>();
	if (blank(localFolder))
		return m;
	const QString key = folder(localFolder);
	const QFileInfo vf(variablesFile(localFolder)), df(dimensionsFile(localFolder));
	const QDateTime a = vf.lastModified(), b = df.lastModified(), stamp = !a.isValid() ? b : !b.isValid() ? a : std::max(a, b);
	{
		const QMutexLocker lock(&g_mutex);
		if (const auto it = g_cache.constFind(key); it != g_cache.cend() && it->first == stamp)
			return it->second;
	}
	const QJsonObject v = readJson(vf.filePath()).object();
	if (!v.isEmpty())
	{
		m->hasVariables = true;
		m->variablesPulled = QDateTime::fromString(str(v, "PulledAt"), Qt::ISODate);
		for (const QJsonValue& s : v.value(QLatin1String("SubstitutionVariables")).toArray())
			m->substitution.append({ str(s.toObject(), "Name"), str(s.toObject(), "Value"), str(s.toObject(), "PlanType") });
		for (const QJsonValue& s : v.value(QLatin1String("UserVariables")).toArray())
			m->user.append({ str(s.toObject(), "Name"), str(s.toObject(), "Dimension"), str(s.toObject(), "Definition") });
	}
	const QJsonObject d = readJson(df.filePath()).object();
	if (!d.isEmpty())
	{
		m->dimensionsPulled = QDateTime::fromString(str(d, "PulledAt"), Qt::ISODate);
		const QJsonObject cubes = d.value(QLatin1String("Cubes")).toObject(), byCube = d.value(QLatin1String("ByCube")).toObject(), byName = d.value(QLatin1String("ByName")).toObject();
		for (auto it = cubes.begin(); it != cubes.end(); ++it)
			m->cubes[it.key()] = strs(cubes, it.key().toUtf8().constData());
		for (auto it = byCube.begin(); it != byCube.end(); ++it)
		{
			CiMap<Dimension>& slot = m->byCube[it.key()];
			const QJsonObject dims = it->toObject();
			for (auto x = dims.begin(); x != dims.end(); ++x)
				slot[x.key()] = dimensionFrom(x->toObject());
		}
		if (m->byCube.isEmpty()) // the files of the first versions
			for (auto it = byName.begin(); it != byName.end(); ++it)
				m->byName[it.key()] = dimensionFrom(it->toObject());
		else
			m->buildUnion();
	}
	const QMutexLocker lock(&g_mutex);
	g_cache.insert(key, { stamp, m });
	return m;
}

// ---- dense and sparse dimensions

namespace density
{

static QString file(const QString& localFolder) { return join(EpmMetadata::folder(localFolder), QStringLiteral("density.json")); }

static CiMap<QStringList> loadAll(const QString& localFolder)
{
	CiMap<QStringList> out;
	const QJsonObject o = readJson(file(localFolder)).object();
	for (auto it = o.begin(); it != o.end(); ++it)
	{
		QStringList& l = out[it.key()];
		for (const QJsonValue& v : it->toArray())
			l.append(v.toString());
	}
	return out;
}

static bool defaultDense(const Dimension& d) { return d && (same(d->dimType, QStringLiteral("Account")) || same(d->dimType, QStringLiteral("Period"))); }
bool isAttribute(const Dimension& d) { return d && d->dimType.contains(QLatin1String("Attribute"), Qt::CaseInsensitive); }
bool isChosen(const QString& localFolder, const QString& cube) { return loadAll(localFolder).contains(cube); }
bool fromEpm(const EpmMetadata& md, const QString& cube, const QString& dimension)
{
	const Dimension d = md.get(cube, dimension);
	return d && !d->density.isEmpty();
}

bool isDense(const QString& localFolder, const EpmMetadata& md, const QString& cube, const QString& dimension)
{
	const Dimension d = md.get(cube, dimension);
	if (d && !d->density.isEmpty())
		return same(d->density, QStringLiteral("Dense"));
	const CiMap<QStringList> chosen = loadAll(localFolder);
	if (const QStringList* l = chosen.find(cube))
		return containsCi(*l, dimension);
	return defaultDense(d);
}

void setDense(const QString& localFolder, const EpmMetadata& md, const QString& cube, const QString& dimension, bool dense)
{
	CiMap<QStringList> chosen = loadAll(localFolder);
	if (!chosen.contains(cube))
	{
		QStringList start;
		for (const QString& d : md.cubes.value(cube))
			if (defaultDense(md.get(cube, d)))
				start.append(d);
		chosen[cube] = start;
	}
	QStringList& l = chosen[cube];
	l.removeIf([&](const QString& d) { return same(d, dimension); });
	if (dense)
		l.append(dimension);
	QJsonObject o;
	for (const auto& [c, dims] : chosen)
		o.insert(c, QJsonArray::fromStringList(dims));
	writeJson(file(localFolder), QJsonDocument(o));
}

QList<std::pair<QString, bool>> fixDimensions(const QString& localFolder, const EpmMetadata& md, const QString& cube)
{
	QList<std::pair<QString, bool>> sparse, dense;
	for (const QString& d : md.cubes.value(cube))
		if (!isAttribute(md.get(cube, d)))
		{
			const bool is = isDense(localFolder, md, cube, d);
			(is ? dense : sparse).append({ d, is });
		}
	return sparse + dense;
}

} // namespace density

// ---- download

static Kvs memberFields(const QJsonObject& o)
{
	Kvs f;
	for (auto it = o.begin(); it != o.end(); ++it)
	{
		if (it.key() == QLatin1String("name") || it.key() == QLatin1String("alias") || it.key() == QLatin1String("children"))
			continue;
		QString t;
		if (it->isBool())
			t = it->toBool() ? QStringLiteral("true") : QStringLiteral("false");
		else if (it->isObject())
			t = QString::fromUtf8(QJsonDocument(it->toObject()).toJson(QJsonDocument::Compact));
		else if (it->isArray())
			t = QString::fromUtf8(QJsonDocument(it->toArray()).toJson(QJsonDocument::Compact));
		else
			t = it->toVariant().toString();
		if (!t.isEmpty() && t != QLatin1String("[]") && t != QLatin1String("{}"))
			f.append({ it.key(), t });
	}
	return f;
}

static void flatten(const QJsonObject& node, DimensionInfo& info, bool root, const QString& parent)
{
	const QString name = root ? info.name : str(node, "name");
	if (root)
		info.fields = memberFields(node);
	else if (!name.isEmpty())
	{
		info.members.append(name);
		QString alias = str(node, "alias");
		if (alias.isEmpty() || alias == name)
			alias = QString();
		else
			info.aliases.append(alias);
		info.nodes.append({ name, alias, parent, memberFields(node) });
	}
	for (const QJsonValue& c : node.value(QLatin1String("children")).toArray())
		flatten(c.toObject(), info, false, name);
}

MetadataResult pullMetadata(const Connection& c, bool dimensions, const Log& log, const Log& status)
{
	MetadataResult result;
	result.dimensionsRequested = dimensions;
	const auto tell = [&](const QString& m) { say(log, QStringLiteral("[metadata] ") + m); };
	QString variablesText = QStringLiteral("variables…"), dimensionsText = dimensions ? QStringLiteral("dimensions waiting") : QString();
	const auto show = [&] { say(status, dimensionsText.isNull() ? variablesText : variablesText + QStringLiteral("; ") + dimensionsText); };
	show();
	EpmClient client(c);
	try
	{
		EpmMetadata m;
		m.variablesPulled = QDateTime::currentDateTime();
		for (const QJsonValue& v : client.get(QStringLiteral("substitutionvariables"), true).value(QLatin1String("items")).toArray())
			m.substitution.append({ str(v.toObject(), "name"), str(v.toObject(), "value"), str(v.toObject(), "planType") });
		for (const QJsonValue& v : client.get(QStringLiteral("uservariables?offset=0&limit=-1"), true).value(QLatin1String("items")).toArray())
			m.user.append({ str(v.toObject(), "name"), str(v.toObject(), "dimension"), str(v.toObject(), "definition") });
		m.saveVariables(c.folder);
		result.substitution = int(m.substitution.size());
		result.user = int(m.user.size());
		tell(QStringLiteral("%1 substitution variables, %2 user variables saved.").arg(result.substitution).arg(result.user));
		variablesText = QStringLiteral("%1 substitution, %2 user variables").arg(result.substitution).arg(result.user);
	}
	catch (const EpmException& e)
	{
		result.variablesError = e.message();
		tell(QStringLiteral("Could not download substitution / user variables: ") + e.message());
		variablesText = QStringLiteral("variables failed");
	}
	if (dimensions)
		dimensionsText = QStringLiteral("cubes…");
	show();
	if (!dimensions)
		return result;
	try
	{
		const auto previous = EpmMetadata::load(c.folder);
		EpmMetadata m;
		m.dimensionsPulled = QDateTime::currentDateTime();
		QStringList cubes;
		for (const QJsonValue& v : client.get(QStringLiteral("plantypes"), true).value(QLatin1String("items")).toArray())
		{
			const QString n = str(v.toObject(), "cubeName"), cube = n.isNull() ? str(v.toObject(), "planTypeName") : n;
			if (!blank(cube) && !containsCi(cubes, cube))
				cubes.append(cube);
		}
		tell(QStringLiteral("%1 cubes: %2").arg(cubes.size()).arg(cubes.join(QStringLiteral(", "))));
		dimensionsText = QStringLiteral("dimensions of %1 cubes…").arg(cubes.size());
		show();
		struct Pair { QString cube, dimension, type, density; };
		QList<Pair> pairs; // every cube and dimension: EPM returns only the members valid in that cube
		const auto enc = [](const QString& s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); };
		for (const QString& cube : cubes)
		{
			QStringList names;
			for (const QJsonValue& v : client.get(QStringLiteral("plantypes/%1/dimensions?limit=-1").arg(enc(cube)), true).value(QLatin1String("items")).toArray())
			{
				const QJsonObject o = v.toObject();
				const QString n = str(o, "name");
				if (blank(n))
					continue;
				names.append(n);
				pairs.append({ cube, n, str(o, "dimType"), str(o, "density") });
			}
			m.cubes[cube] = names;
			tell(QStringLiteral("%1: %2 dimensions").arg(cube).arg(names.size()));
		}
		dimensionsText = QStringLiteral("dimensions 0 of %1").arg(pairs.size());
		show();
		QMutex mutex;
		QStringList failed;
		std::atomic<int> next { 0 };
		int finished = 0;
		QList<Dimension> found(pairs.size());
		const auto work = [&] {
			std::unique_ptr<EpmClient> own;
			for (int i; (i = next++) < pairs.size();)
			{
				const Pair p = pairs[i];
				Dimension d;
				QString problem;
				try
				{
					if (!own)
						own = std::make_unique<EpmClient>(c);
					auto info = std::make_shared<DimensionInfo>();
					info->name = p.dimension;
					info->dimType = p.type;
					info->density = p.density;
					flatten(own->get(QStringLiteral("plantypes/%1/dimensions/%2").arg(enc(p.cube), enc(p.dimension)), true), *info, true, p.dimension);
					info->members = distinctCi(info->members); // shared members
					info->aliases = distinctCi(info->aliases);
					d = info;
				}
				catch (const EpmException& e) { problem = e.message(); }
				const QMutexLocker lock(&mutex);
				if (d)
					tell(QStringLiteral("%1 / %2: %3 members").arg(p.cube, p.dimension).arg(d->members.size()));
				else
				{
					failed.append(p.cube + QLatin1Char('/') + p.dimension);
					tell(QStringLiteral("%1 / %2: could not download its members — %3").arg(p.cube, p.dimension, problem));
					d = previous->get(p.cube, p.dimension); // what there was
				}
				found[i] = d;
				dimensionsText = QStringLiteral("dimensions %1 of %2").arg(++finished).arg(pairs.size()) + (failed.isEmpty() ? QString() : QStringLiteral(" (%1 failed)").arg(failed.size()));
				show();
			}
		};
		std::vector<std::thread> threads;
		for (int i = 0; i < 4 && i < pairs.size(); ++i)
			threads.emplace_back(work);
		for (std::thread& t : threads)
			t.join();
		for (qsizetype i = 0; i < pairs.size(); ++i)
			if (found[i])
				m.byCube[pairs[i].cube][pairs[i].dimension] = found[i];
		m.saveDimensions(c.folder);
		m.buildUnion();
		result.cubes = int(m.cubes.size());
		result.dimensions = int(m.byName.size());
		for (const auto& [n, d] : m.byName)
			result.members += int(d->members.size());
		if (!failed.isEmpty())
			result.dimensionsError = QStringLiteral("%1 dimension(s) failed: %2 (kept their previous members)").arg(failed.size()).arg(failed.join(QStringLiteral(", ")));
		tell(QStringLiteral("Dimensions saved: %1 dimensions, %2 members.").arg(result.dimensions).arg(result.members));
	}
	catch (const EpmException& e)
	{
		result.dimensionsError = e.message();
		tell(QStringLiteral("Could not download dimensions: %1 (the previous dimensions are kept)").arg(e.message()));
	}
	return result;
}

} // namespace calc
