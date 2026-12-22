// JSON Tools for NotePadLX: JSON schemas, random JSON and the conversion of JSON to tables. See JtSchema.h.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.

#include "JtSchema.h"

#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace jt
{
namespace
{
QString q(const char* s) { return QString::fromUtf8(s); }
constexpr double kInf = std::numeric_limits<double>::infinity();
} // namespace

// ---------------------------------------------------------------------------------------------------------------
// JsonSchemaMaker

SchemaPtr Schema::property(const QString& key) const
{
	if (properties)
		for (const auto& [k, v] : *properties)
			if (k == key)
				return v;
	return nullptr;
}

QString schemaTypeName(int t)
{
	switch (t)
	{
	case T::STR: return q("string");
	case T::FLOAT: return q("number");
	case T::INT: return q("integer");
	case T::ARR: return q("array");
	case T::OBJ: return q("object");
	case T::BOOL: return q("boolean");
	case T::NUL: return q("null");
	default: return formatDtype(t);
	}
}

namespace
{
int typeByName(const QString& s)
{
	for (const int t : {T::STR, T::FLOAT, T::INT, T::ARR, T::OBJ, T::BOOL, T::NUL})
		if (schemaTypeName(t) == s)
			return t;
	throw RemesPathError(q("\"%1\" is not the name of a JSON type").arg(s));
}

int dtypeUnion(int a, int b)
{
	const int t = a | b;
	return (t & T::FLOAT_OR_INT) == T::FLOAT_OR_INT ? t ^ T::INT : t;
}
SchemaPtr schemaOfType(int t)
{
	auto s = std::make_shared<Schema>();
	s->type = t;
	return s;
}
SchemaPtr anyOfSchema(std::vector<SchemaPtr> v)
{
	auto s = std::make_shared<Schema>();
	s->anyOf = std::move(v);
	return s;
}

SchemaPtr mergeSchemas(const SchemaPtr& s1, const SchemaPtr& s2);

std::vector<SchemaPtr> compactAnyOf(const std::vector<SchemaPtr>& anyOf)
{
	SchemaPtr objects = std::make_shared<Schema>(), arrays = std::make_shared<Schema>();
	int scalars = 0;
	for (const SchemaPtr& s : anyOf)
	{
		if (!s->type)
			continue;
		if (*s->type & T::SCALAR)
			scalars = dtypeUnion(scalars, *s->type);
		else if (*s->type == T::ARR)
			arrays = mergeSchemas(arrays, s);
		else if (*s->type == T::OBJ)
			objects = mergeSchemas(objects, s);
	}
	std::vector<SchemaPtr> out;
	if (scalars)
		out.push_back(schemaOfType(scalars));
	if (!arrays->empty())
		out.push_back(arrays);
	if (!objects->empty())
		out.push_back(objects);
	return out;
}

SchemaPtr mergeSchemas(const SchemaPtr& s1, const SchemaPtr& s2)
{
	if (s1->empty())
		return s2;
	if (s2->empty())
		return s1;
	if (!s1->type || !s2->type)
	{
		std::vector<SchemaPtr> anyOf;
		int scalars = 0;
		auto take = [&](const SchemaPtr& s) {
			if (s->type && (*s->type & T::SCALAR))
				scalars = dtypeUnion(scalars, *s->type);
			else
				anyOf.push_back(s);
		};
		auto takeAll = [&](const SchemaPtr& s) {
			if (s->type)
				take(s);
			else if (s->anyOf)
				for (const SchemaPtr& v : *s->anyOf)
					take(v);
		};
		takeAll(s1->type ? s2 : s1);
		takeAll(s1->type ? s1 : s2);
		if (scalars)
			anyOf.push_back(schemaOfType(scalars));
		return anyOfSchema(compactAnyOf(anyOf));
	}
	const int t1 = *s1->type, t2 = *s2->type;
	const bool scalar1 = !(t1 & T::ARR_OR_OBJ), scalar2 = !(t2 & T::ARR_OR_OBJ);
	if (scalar1 && t1 == 0)
		return s2;
	if (scalar1 && scalar2)
		return schemaOfType(dtypeUnion(t1, t2));
	if (scalar1)
		return anyOfSchema({schemaOfType(t1), s2});
	if (scalar2)
		return t2 == 0 ? s1 : anyOfSchema({schemaOfType(t2), s1});
	if (t1 == T::ARR && t2 == T::ARR)
	{
		SchemaPtr r = schemaOfType(T::ARR);
		r->items = !s1->items ? s2->items : !s2->items ? s1->items : mergeSchemas(s1->items, s2->items);
		return r;
	}
	if (t1 == T::OBJ && t2 == T::OBJ)
	{
		SchemaPtr r = schemaOfType(T::OBJ);
		if (!s1->properties || !s2->properties)
		{
			if (!s1->properties && !s2->properties)
				return r;
			r->properties = s1->properties ? s1->properties : s2->properties;
			r->propertiesFirst = true;
			r->required = QStringList();
			r->requiredIsSet = false;
			return r;
		}
		QHash<QString, SchemaPtr> p1, p2;
		for (const auto& [k, v] : *s1->properties)
			p1.insert(k, v);
		for (const auto& [k, v] : *s2->properties)
			p2.insert(k, v);
		QStringList only1, only2, shared;
		for (const auto& kv : *s1->properties)
			(p2.contains(kv.first) ? shared : only1) << kv.first;
		for (const auto& kv : *s2->properties)
			if (!p1.contains(kv.first))
				only2 << kv.first;
		const QStringList req1 = s1->required && s1->requiredIsSet ? *s1->required : only1;
		const QStringList req2List = s2->required && s2->requiredIsSet ? *s2->required : only2;
		const QSet<QString> req2(req2List.begin(), req2List.end());
		QStringList required;
		for (const QString& k : req1)
			if (req2.contains(k))
				required << k;
		std::vector<std::pair<QString, SchemaPtr>> props;
		for (const QString& k : shared)
			props.emplace_back(k, mergeSchemas(p1.value(k), p2.value(k)));
		for (const QString& k : only1)
			props.emplace_back(k, p1.value(k));
		for (const QString& k : only2)
			props.emplace_back(k, p2.value(k));
		r->properties = std::move(props);
		r->required = required;
		r->propertiesFirst = true;
		return r;
	}
	return anyOfSchema({s1, s2});
}

int schemaRank(const JNodePtr& s) // objects after arrays after scalars; "anyOf" last, lists of types first
{
	const JNodePtr t = s->get(q("type"));
	return !t ? 4 : t->isArray() ? 0 : t->strValue == QLatin1String("array") ? 2 : t->strValue == QLatin1String("object") ? 3 : 1;
}

JNodePtr stringArray(QStringList l, bool sort)
{
	if (sort)
		std::stable_sort(l.begin(), l.end(), [](const QString& a, const QString& b) { return compareStrings(a, b) < 0; });
	JNodePtr a = JNode::array();
	for (const QString& s : l)
		a->arr.push_back(JNode::string(s));
	return a;
}
} // namespace

SchemaPtr buildSchema(const JNode& json)
{
	SchemaPtr s = schemaOfType(bits(json.type));
	if (json.isArray())
	{
		SchemaPtr items = std::make_shared<Schema>();
		int scalars = 0;
		for (const JNodePtr& v : json.arr)
		{
			if (typeOf(v) & T::SCALAR)
				scalars = dtypeUnion(scalars, typeOf(v));
			else
				items = mergeSchemas(items, buildSchema(*v));
		}
		if (scalars)
			items = mergeSchemas(schemaOfType(scalars), items);
		if (!items->empty())
			s->items = items;
	}
	else if (json.isObject() && !json.obj.empty())
	{
		std::vector<std::pair<QString, SchemaPtr>> props;
		QStringList required;
		for (const auto& [k, v] : json.obj)
		{
			props.emplace_back(k, buildSchema(*v));
			required << k;
		}
		s->properties = std::move(props);
		s->required = required;
	}
	return s;
}

JNodePtr schemaToJNode(const Schema& s)
{
	JNodePtr o = JNode::object();
	if (s.type)
	{
		const int t = *s.type;
		if (t && !(t & (t - 1)))
			o->set(q("type"), JNode::string(schemaTypeName(t)));
		else
		{
			QStringList l;
			for (const int one : {T::BOOL, T::INT, T::NUL, T::FLOAT, T::STR})
				if (t & one)
					l << schemaTypeName(one);
			o->set(q("type"), stringArray(l, false));
		}
	}
	if (s.anyOf)
	{
		JNodePtr a = JNode::array();
		for (const SchemaPtr& v : *s.anyOf)
			a->arr.push_back(schemaToJNode(*v));
		std::stable_sort(a->arr.begin(), a->arr.end(), [](const JNodePtr& x, const JNodePtr& y) {
			const int rx = schemaRank(x), ry = schemaRank(y);
			return rx != ry ? rx < ry : rx == 1 && compareStrings(x->toString(), y->toString()) < 0;
		});
		o->set(q("anyOf"), a);
	}
	if (s.items)
		o->set(q("items"), schemaToJNode(*s.items));
	auto required = [&]() {
		if (s.required)
			o->set(q("required"), stringArray(*s.required, true));
	};
	if (!s.propertiesFirst)
		required();
	if (s.properties)
	{
		JNodePtr p = JNode::object();
		for (const auto& [k, v] : *s.properties)
			p->obj.emplace_back(k, schemaToJNode(*v));
		o->set(q("properties"), p);
	}
	if (s.propertiesFirst)
		required();
	return o;
}

JNodePtr getSchema(const JNode& json)
{
	JNodePtr o = JNode::object();
	o->set(q("$schema"), JNode::string(q("https://json-schema.org/draft/2020-12/schema")));
	const JNodePtr schema = schemaToJNode(*buildSchema(json)); // a temporary in the range would not outlive the first step
	for (const auto& [k, v] : schema->obj)
		o->set(k, v);
	return o;
}

// ---------------------------------------------------------------------------------------------------------------
// JsonSchemaValidator

namespace
{
using Lints = std::vector<JsonLint>;
using Validator = std::function<void(const JNodePtr&, Lints&)>;

void addLint(Lints& lints, int position, const QString& msg)
{
	JsonLint l;
	l.lintType = JsonLintType::SCHEMA_TYPE_MISMATCH;
	l.pos = position;
	l.param1 = msg;
	lints.push_back(l);
}
QString recursionMessage() { return q("validation has a maximum depth of %1").arg(SCHEMA_RECURSION_LIMIT); }

int intKeyword(const JNode& s, const char* key, int def)
{
	const JNodePtr n = s.get(q(key));
	return n ? convertToInt32(*n) : def;
}
double doubleKeyword(const JNode& s, const char* key, double def)
{
	const JNodePtr n = s.get(q(key));
	return n ? convertToDouble(*n) : def;
}

struct Compiler : std::enable_shared_from_this<Compiler>
{
	Compiler(JNodePtr defs, size_t maxLints) : definitions(std::move(defs)), max(maxLints) {}
	JNodePtr definitions;
	size_t max; // the number of lints after which the validation stops

	static void mismatch(Lints& lints, const JNodePtr& json, int required)
	{
		addLint(lints, json->position, q("found type %1, expected type %2.").arg(schemaTypeName(typeOf(json)), schemaTypeName(required)));
	}

	Validator compile(const JNodePtr& schema, int depth, int refs = 0) const
	{
		if (depth == SCHEMA_RECURSION_LIMIT)
			return [](const JNodePtr&, Lints& lints) { addLint(lints, 0, recursionMessage()); };
		if (!schema->isObject())
		{
			if (schema->type != Dtype::BOOL)
				throw RemesPathError(q("JSON schema must be object or boolean, got type %1").arg(formatDtype(typeOf(schema))));
			if (schema->boolValue)
				return [](const JNodePtr&, Lints&) {};
			return [](const JNodePtr& x, Lints& lints) { addLint(lints, x->position, q("the schema is false, so nothing will validate.")); };
		}
		if (schema->obj.empty())
			return [](const JNodePtr&, Lints&) {};
		if (const JNodePtr ref = schema->get(q("$ref")))
		{
			const QString name = asString(ref).section(QLatin1Char('/'), -1);
			const JNodePtr def = definitions->get(name);
			if (!def)
				throw RemesPathError(
					q("\"$ref\" ") + ref->toString() + q(" does not point to a definition defined in the definitions:\r\n") + definitions->toString());
			if (refs > 100) // upstream: a stack overflow
				throw RemesPathError(q("\"$ref\" ") + ref->toString() + q(" refers to itself"));
			// NPLX: a definition is compiled when the schema is, for its errors, and then again only where the JSON gets to it.
			// Upstream compiles all the levels at once, which never ends for a definition that refers to itself twice.
			if (!checked.contains(name))
			{
				checked.insert(name);
				return compile(def, depth, refs + 1);
			}
			return [self = shared_from_this(), compiled = std::make_shared<Validator>(), def, depth, refs](const JNodePtr& json, Lints& lints) {
				if (!*compiled)
					*compiled = self->compile(def, depth, refs + 1);
				(*compiled)(json, lints);
			};
		}
		if (const JNodePtr e = schema->get(q("enum")); e && e->isArray())
			return [e](const JNodePtr& json, Lints& lints) {
				for (const JNodePtr& p : e->arr)
					if (p->type == json->type && equal(p, json))
						return;
				addLint(lints, json->position, q("found value ") + json->toString() + q(", but the only allowed values are ") + e->toString() + q("."));
			};
		if (const JNodePtr c = schema->get(q("const")))
			return [c](const JNodePtr& json, Lints& lints) {
				if (!equal(c, json))
					addLint(lints, json->position, q("found value ") + json->toString() + q(", but expected exactly ") + c->toString());
			};
		const JNodePtr type = schema->get(q("type"));
		if (!type)
			return compileAnyOf(schema, depth, refs);
		int types = 0;
		if (type->isArray())
			for (const JNodePtr& t : type->arr)
				types |= typeByName(asString(t));
		else
			types = typeByName(asString(type));
		if (types == T::ARR)
			return compileArray(schema, depth);
		if (types == T::OBJ)
			return compileObject(schema, depth);
		return compileScalar(schema, type, types);
	}

	static bool equal(const JNodePtr& a, const JNodePtr& b)
	{
		try
		{
			return a->equals(*b);
		}
		catch (const std::exception&)
		{
			return false;
		}
	}

	Validator compileAnyOf(const JNodePtr& schema, int depth, int refs) const
	{
		const JNodePtr anyOf = schema->get(q("anyOf"));
		if (!anyOf)
			throw RemesPathError(q("Each schema must have one of the '$ref', 'anyOf', 'type', 'const', or 'enum' keywords."));
		std::vector<Validator> subs;
		for (const JNodePtr& s : asArray(anyOf).arr)
			subs.push_back(compile(s, depth, refs));
		return [subs, anyOf](const JNodePtr& json, Lints& lints) {
			const size_t initial = lints.size();
			for (const Validator& v : subs)
			{
				const size_t before = lints.size();
				v(json, lints);
				if (lints.size() == before)
				{
					lints.resize(initial);
					return;
				}
			}
			addLint(lints, json->position, q("found type ") + schemaTypeName(typeOf(json)) + q(", expected one of the types ") + anyOf->toString() + q("."));
		};
	}

	Validator compileArray(const JNodePtr& schema, int depth) const
	{
		const int maxItems = intKeyword(*schema, "maxItems", INT_MAX), minItems = intKeyword(*schema, "minItems", 0);
		const JNodePtr items = schema->get(q("items")), contains = items ? schema->get(q("contains")) : nullptr;
		const Validator itemsValidator = items ? compile(items, depth + 1) : nullptr;
		const Validator containsValidator = contains ? compile(contains, depth + 1) : nullptr;
		const int minContains = intKeyword(*schema, "minContains", 1), maxContains = intKeyword(*schema, "maxContains", INT_MAX);
		return [=, limit = max](const JNodePtr& json, Lints& lints) {
			if (!json->isArray())
			{
				mismatch(lints, json, T::ARR);
				return;
			}
			const int len = json->length();
			if (len < minItems)
				addLint(lints, json->position, q("array required to have at least %1 items, but it has %2 items.").arg(minItems).arg(len));
			else if (len > maxItems)
				addLint(lints, json->position, q("array required to have no more than %1 items, but it has %2 items.").arg(maxItems).arg(len));
			if (!itemsValidator || lints.size() > limit)
				return;
			if (!containsValidator)
			{
				for (const JNodePtr& c : json->arr)
				{
					itemsValidator(c, lints);
					if (lints.size() > limit)
						return;
				}
				return;
			}
			int count = 0;
			for (const JNodePtr& c : json->arr)
			{
				const size_t before = lints.size();
				containsValidator(c, lints);
				const size_t after = lints.size();
				if (after == before)
				{
					count++;
					continue;
				}
				itemsValidator(c, lints);
				if (lints.size() == after)
					lints.resize(before);
				else if (lints.size() > limit)
					return;
			}
			if (count >= minContains && count <= maxContains)
				return;
			if (maxContains == INT_MAX)
				addLint(lints, json->position, q("Array must have at least %1 items that match \"contains\" schema ").arg(minContains) + contains->toString());
			else
				addLint(lints, json->position,
					q("Array must have between %1 and %2 items that match \"contains\" schema ").arg(minContains).arg(maxContains) + contains->toString());
		};
	}

	Validator compileObject(const JNodePtr& schema, int depth) const
	{
		QHash<QString, Validator> props;
		if (const JNodePtr p = schema->get(q("properties")))
			for (const auto& [k, v] : asObject(p).obj)
				props.insert(k, compile(v, depth + 1));
		QStringList required;
		if (const JNodePtr r = schema->get(q("required")))
			for (const JNodePtr& k : asArray(r).arr)
				required << asString(k);
		std::vector<std::pair<Regex, Validator>> patterns;
		if (const JNodePtr p = schema->get(q("patternProperties")); p && p->isObject())
			for (const auto& [k, v] : p->obj)
				patterns.emplace_back(makeRegex(QString(k).replace(q("\\\\"), q("\\"))), compile(v, depth + 1));
		const JNodePtr additional = schema->get(q("additionalProperties"));
		const Validator addl = additional ? compile(additional, depth + 1) : nullptr;
		return [=, limit = max](const JNodePtr& json, Lints& lints) {
			if (!json->isObject())
			{
				mismatch(lints, json, T::OBJ);
				return;
			}
			for (const QString& k : required)
				if (json->objIndex(k) < 0)
				{
					addLint(lints, json->position, q("object missing \"required\" key ") + k);
					if (lints.size() > limit)
						return;
				}
			for (const auto& [k, v] : json->obj)
			{
				bool matches = false;
				for (const auto& [re, validator] : patterns)
					if (regexIsMatch(re, k))
					{
						matches = true;
						validator(v, lints);
						if (lints.size() > limit)
							return;
					}
				const auto it = props.constFind(k);
				if (it != props.constEnd())
					(*it)(v, lints);
				else if (!matches && addl)
				{
					const size_t before = lints.size();
					addl(v, lints);
					if (lints.size() > before)
						addLint(lints, json->position, q("Key \"") + k + q("\" didn't match additionalProperties schema"));
				}
				if (lints.size() > limit) // NPLX: upstream goes on with the other keys
					return;
			}
		};
	}

	Validator compileScalar(const JNodePtr& schema, const JNodePtr& type, int types) const
	{
		Regex pattern;
		int minLength = 0, maxLength = INT_MAX;
		if (types & T::STR)
		{
			if (const JNodePtr p = schema->get(q("pattern")))
				pattern = makeRegex(asString(p));
			minLength = intKeyword(*schema, "minLength", 0);
			maxLength = intKeyword(*schema, "maxLength", INT_MAX);
		}
		double min = -kInf, max2 = kInf, exMin = -kInf, exMax = kInf;
		if (types & T::FLOAT_OR_INT)
		{
			min = doubleKeyword(*schema, "minimum", min);
			max2 = doubleKeyword(*schema, "maximum", max2);
			exMin = doubleKeyword(*schema, "exclusiveMinimum", exMin);
			exMax = doubleKeyword(*schema, "exclusiveMaximum", exMax);
		}
		const bool hasBounds = std::isfinite(min) || std::isfinite(max2) || std::isfinite(exMin) || std::isfinite(exMax);
		return [=](const JNodePtr& json, Lints& lints) {
			const int t = typeOf(json);
			if (!(t & types) && !(t == T::INT && (types & T::FLOAT)))
			{
				if (type->isArray())
					addLint(lints, json->position, q("found type ") + schemaTypeName(t) + q(", expected one of the types ") + type->toString() + q("."));
				else
					mismatch(lints, json, types);
				return;
			}
			if (t == T::STR)
			{
				const QString& s = json->strValue;
				if (pattern && !regexIsMatch(pattern, s))
					addLint(lints, json->position, q("string '") + s + q("' does not match regex '") + pattern->pattern() + q("'"));
				if (s.size() < minLength)
					addLint(lints, json->position, q("string ") + s + q(" had less than minLength ") + QString::number(minLength));
				else if (s.size() > maxLength)
					addLint(lints, json->position, q("string ") + s + q(" had greater than maxLength ") + QString::number(maxLength));
			}
			else if ((t & T::FLOAT_OR_INT) && hasBounds)
			{
				const double d = convertToDouble(*json);
				auto add = [&](const char* what, double bound) { addLint(lints, json->position, q("number ") + num(d) + q(what) + num(bound)); };
				if (d < min)
					add(" less than minimum ", min);
				else if (d > max2)
					add(" greater than maximum ", max2);
				if (d <= exMin)
					add(" less than or equal to exclusive minimum ", exMin);
				else if (d >= exMax)
					add(" greater than or equal to exclusive maximum ", exMax);
			}
		};
	}
	static QString num(double d) { return QString::number(d, 'g', 15); }

	mutable QSet<QString> checked;
};
} // namespace

ValidationFunc compileValidationFunc(const JNodePtr& schema, int maxLintCount)
{
	JNodePtr defs;
	if (schema->isObject())
	{
		defs = schema->get(q("definitions"));
		if (!defs)
			defs = schema->get(q("$defs"));
		if (defs)
			asObject(defs);
	}
	const auto c = std::make_shared<Compiler>(defs ? defs : JNode::object(), static_cast<size_t>(std::max(maxLintCount, 0)));
	return [v = c->compile(schema, 0)](const JNodePtr& x, std::vector<JsonLint>& lints) {
		lints.clear();
		v(x, lints);
		return lints.empty();
	};
}

// ---------------------------------------------------------------------------------------------------------------
// random JSON

namespace rnd
{
namespace
{
std::mt19937_64& engine()
{
	static std::mt19937_64 e(std::random_device{}());
	return e;
}
} // namespace
double nextDouble()
{
	return static_cast<double>(engine()() >> 11) * 0x1.0p-53;
}
int next(int min, int max)
{
	if (min > max)
		throw RemesPathError(q("'minValue' cannot be greater than maxValue."));
	return min == max ? min : std::uniform_int_distribution<int>(min, max - 1)(engine());
}
int next(int max)
{
	if (max < 0)
		throw RemesPathError(q("'maxValue' must be greater than zero."));
	return next(0, max);
}
template <class V> void shuffle(V& v) { std::shuffle(v.begin(), v.end(), engine()); }
} // namespace rnd

namespace
{
struct RandomJson
{
	int minArray, maxArray;
	bool extendedAscii, usePatterns;
	JNodePtr refs;

	static JNodePtr randomFloat() { return JNode::number(rnd::nextDouble() * 10 - 5); }
	static JNodePtr randomInt() { return JNode::integer(rnd::next(-1000000, 1000001)); }

	JNodePtr string(const JNode& s) const
	{
		int min = 0, max = 11;
		if (usePatterns)
			if (const JNodePtr p = s.get(q("pattern")); p && p->type == Dtype::STR)
			{
				try
				{
					return JNode::string(randomStringGenerator(p->strValue)());
				}
				catch (const std::exception&)
				{
				}
			}
		if (const JNodePtr n = s.get(q("minLength")); n && n->type == Dtype::INT)
			min = static_cast<int>(std::clamp<qint64>(n->intValue, 0, 1 << 24));
		if (const JNodePtr n = s.get(q("maxLength")); n && n->type == Dtype::INT)
			max = static_cast<int>(std::clamp<qint64>(n->intValue, 0, 1 << 24)) + 1;
		static const QString printable = q("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ \t\r\n");
		QString r(rnd::next(min, max), QChar());
		for (QChar& c : r)
			c = extendedAscii ? QChar(static_cast<char16_t>(rnd::next(1, 256))) : printable.at(rnd::next(static_cast<int>(printable.size())));
		return JNode::string(r);
	}

	JNodePtr array(const JNode& s, int depth) const
	{
		JNodePtr out = JNode::array();
		const JNodePtr items = s.get(q("items"));
		if (!items)
			return out;
		int length = rnd::next(intKeyword(s, "minItems", minArray), intKeyword(s, "maxItems", maxArray) + 1);
		const JNodePtr contains = s.get(q("contains"));
		if (contains)
		{
			const int n = rnd::next(intKeyword(s, "minContains", 1), intKeyword(s, "maxContains", length) + 1);
			length -= n;
			for (int i = 0; i < n; i++)
				out->arr.push_back(generate(contains, depth + 1));
		}
		for (int i = 0; i < length; i++)
			out->arr.push_back(generate(items, depth + 1));
		if (contains)
			rnd::shuffle(out->arr);
		return out;
	}

	JNodePtr object(const JNode& s, int depth) const
	{
		JNodePtr out = JNode::object();
		if (usePatterns)
			if (const JNodePtr p = s.get(q("patternProperties")); p && p->isObject())
				for (const auto& [pattern, sub] : p->obj)
				{
					try
					{
						const auto generator = randomStringGenerator(pattern);
						for (int i = rnd::next(0, 5); i > 0; i--)
						{
							const QString key = generator();
							out->set(key, generate(sub, depth + 1));
						}
					}
					catch (const std::exception&)
					{
					}
				}
		const JNodePtr props = s.get(q("properties"));
		if (!props)
			return out;
		QSet<QString> required;
		if (const JNodePtr r = s.get(q("required")); r && r->isArray())
			for (const JNodePtr& k : r->arr)
				required.insert(asString(k));
		std::vector<std::pair<QString, JNodePtr>> order = asObject(props).obj;
		rnd::shuffle(order);
		const int total = static_cast<int>(order.size());
		// upstream stops when it has met every required key, so an object without them is always empty
		const int requiredCount = static_cast<int>(required.size());
		const int optionalIncluded = rnd::next(std::max(0, total - requiredCount) + 1);
		int optional = 0, met = 0;
		for (int i = 0; i < total && met < requiredCount; i++)
		{
			const auto& [k, sub] = order[static_cast<size_t>(i)];
			if (required.contains(k))
				met++;
			else if (optional++ >= optionalIncluded)
				continue;
			out->set(k, generate(sub, depth + 1));
		}
		return out;
	}

	JNodePtr anything(int depth) const
	{
		const JNode empty = *JNode::object();
		switch (rnd::next(7))
		{
		case 0: return ofType(q("boolean"), empty, depth);
		case 1: return randomFloat();
		case 2: return randomInt();
		case 3: return JNode::null();
		case 4: return string(empty);
		case 5: return JNode::array();
		default: return JNode::object();
		}
	}

	JNodePtr ofType(const QString& t, const JNode& s, int depth) const
	{
		switch (typeByName(t))
		{
		case T::ARR: return array(s, depth);
		case T::BOOL: return JNode::boolean(rnd::next(2) == 1);
		case T::INT: return randomInt();
		case T::NUL: return JNode::null();
		case T::FLOAT: return rnd::nextDouble() < 0.5 ? randomInt() : randomFloat();
		case T::OBJ: return object(s, depth);
		default: return string(s);
		}
	}

	JNodePtr generate(const JNodePtr& schema, int depth) const
	{
		if (depth >= SCHEMA_RECURSION_LIMIT)
			throw RemesPathError(recursionMessage());
		if (!schema->isObject())
		{
			if (schema->type != Dtype::BOOL)
				throw RemesPathError(q("A JSON schema must be an object or a boolean"));
			return schema->boolValue ? anything(depth) : JNode::null();
		}
		if (schema->obj.empty())
			return anything(depth);
		if (const JNodePtr e = schema->get(q("enum")))
		{
			const int n = asArray(e).length();
			if (!n)
				throw RemesPathError(q("The \"enum\" of a schema must have at least one member"));
			return e->arr[static_cast<size_t>(rnd::next(n))]->copy();
		}
		const JNodePtr type = schema->get(q("type"));
		if (!type)
		{
			if (const JNodePtr anyOf = schema->get(q("anyOf")))
			{
				const int n = asArray(anyOf).length();
				if (!n)
					throw RemesPathError(q("The \"anyOf\" of a schema must have at least one member"));
				return generate(anyOf->arr[static_cast<size_t>(rnd::next(n))], depth + 1);
			}
			const JNodePtr ref = schema->get(q("$ref"));
			if (!ref)
				throw RemesPathError(q("A schema must have at least one of the \"type\", \"enum\", \"anyOf\" keywords."));
			const QString name = asString(ref).section(QLatin1Char('/'), -1);
			const JNodePtr def = refs->get(name);
			if (!def)
				throw RemesPathError(q("Reference ") + name + q(" to an undefined schema"));
			return generate(def, depth + 1);
		}
		if (type->isArray())
		{
			if (type->arr.empty())
				throw RemesPathError(q("The \"type\" of a schema must have at least one member"));
			return ofType(asString(type->arr[static_cast<size_t>(rnd::next(type->length()))]), *schema, depth);
		}
		const QString t = asString(type);
		if (t == QLatin1String("integer") || t == QLatin1String("number"))
		{
			double min = doubleKeyword(*schema, "minimum", -kInf), max = doubleKeyword(*schema, "maximum", kInf);
			if (!std::isinf(min) || !std::isinf(max))
			{
				if (min == -kInf)
					min = -1e6;
				if (max == kInf)
					max = 1e6;
				if (min > max)
					min = max - 1e6;
				const JNodePtr n = JNode::number(rnd::nextDouble() * (max - min) + min);
				return t == QLatin1String("number") && rnd::nextDouble() < 0.5 ? n : JNode::integer(convertToInt64(*n));
			}
		}
		return ofType(t, *schema, depth);
	}
};
} // namespace

JNodePtr randomJson(const JNodePtr& schema, int minArrayLength, int maxArrayLength, bool extendedAsciiStrings, bool usePatterns)
{
	JNodePtr refs = asObject(schema).get(q("$defs"));
	if (!refs)
		refs = schema->get(q("definitions"));
	if (!refs)
		refs = JNode::object();
	asObject(refs);
	return RandomJson{minArrayLength, maxArrayLength, extendedAsciiStrings, usePatterns, refs}.generate(schema, 0);
}

// ---------------------------------------------------------------------------------------------------------------
// RandomStringFromRegex

namespace
{
constexpr int kMaxReps = 20;

class RegexGenerator
{
public:
	explicit RegexGenerator(const QString& regex) : _rex(regex) { tokenize(); }
	QString generate() const
	{
		QString sb;
		std::vector<std::optional<QString>> captures(static_cast<size_t>(_maxCapture));
		fillAlternation(0, sb, captures);
		return sb;
	}

private:
	enum class Kind
	{
		Char,
		Set, // one of the characters of the string; nothing when it is empty
		Alternation,
		Quantifier,
		BackReference,
		Anchor
	};
	struct Token
	{
		Kind kind;
		QString chars;
		int a = 0, b = 0; // Quantifier: from, to; BackReference: group; Anchor: 1 is ^
		bool ignoreCase = false;
		int pos = 0;
		std::vector<std::pair<int, int>> options{}; // Alternation: from, to
		int capture = -1;
		int end() const { return options.back().second; }
	};
	using Captures = std::vector<std::optional<QString>>;

	[[noreturn]] void fail(int pos, const char* what) const { throw RemesPathError(markLocationOfSyntaxError(_rex, pos, q(what))); }
	static constexpr const char* const kUnclosedParen = "Unclosed ) character";
	static constexpr const char* const kNul = "The NUL character \\x00 is not allowed in JsonTools RandomStringFromRegex";
	static constexpr const char* const kMisplaced = "Regex special character in an inappropriate location";
	static constexpr const char* const kFlag = "In JsonTools RandomStringFromRegex, only the s (DotAll) and i (IgnoreCase) flags are used";
	static constexpr const char* const kCurly = "Error parsing a {x,y} quantifier";
	static constexpr const char* const kEscape = "Invalid character following \\";
	static constexpr const char* const kRange = "[x-y] character range where y had a greater ASCII code than x";

	static bool isLetter(QChar c) { return (c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('A') && c <= QLatin1Char('Z')); }
	static QChar otherCase(QChar c) { return QChar(static_cast<char16_t>(c.unicode() ^ 32)); }
	static const QString& ascii()
	{
		static const QString s = [] {
			QString r;
			for (char16_t c = 1; c < 128; c++)
				r += QChar(c);
			return r;
		}();
		return s;
	}
	int size() const { return static_cast<int>(_tokens.size()); }
	void addChar(QChar c)
	{
		Token t{Kind::Char, QString(c)};
		if (_ignoreCase && isLetter(c))
		{
			t.kind = Kind::Set;
			t.chars += otherCase(c);
		}
		_tokens.push_back(t);
	}
	void addSet(const QString& s) { _tokens.push_back(Token{Kind::Set, s}); }
	void addQuantifier(int from, int to, int pos)
	{
		if (_tokens[static_cast<size_t>(_alternations.back())].options.back().first == size())
			fail(pos, "{x,y}, *, or + quantifier not preceded by a pattern");
		if (_tokens.back().kind == Kind::Quantifier && (_lastClosed < 0 || _tokens[static_cast<size_t>(_lastClosed)].end() < size()))
			fail(pos, "Two consecutive quantifiers (for example, \"x+*\" or \"y{1,2}+\")");
		Token t{Kind::Quantifier, QString()};
		t.a = from;
		t.b = to;
		_tokens.push_back(t);
	}
	void openAlternation(bool capturing)
	{
		Token t{Kind::Alternation, QString()};
		t.capture = capturing ? ++_maxCapture : -1;
		t.options = {{size() + 1, -1}};
		_alternations.push_back(size());
		_tokens.push_back(t);
	}
	void endOption()
	{
		const size_t top = static_cast<size_t>(_alternations.back());
		if (_tokens[top].options.back().first == size())
			addSet(QString());
		_tokens[top].options.back().second = size();
	}
	int closeAlternation()
	{
		endOption();
		_lastClosed = _alternations.back();
		_alternations.pop_back();
		return _tokens[static_cast<size_t>(_lastClosed)].capture;
	}

	// after a backslash, pos is that of the character; returns the characters (one, or a class) and moves pos to the last one read
	QString escape(int& pos, bool inCharset)
	{
		const int len = static_cast<int>(_rex.size());
		if (pos >= len)
			fail(pos, kEscape);
		const QChar c = _rex.at(pos);
		if (c == QLatin1Char('x') || c == QLatin1Char('u'))
		{
			const int digits = c == QLatin1Char('x') ? 2 : 4;
			for (int i = 1; i <= digits; i++)
				if (pos + i >= len || !QStringLiteral("0123456789abcdefABCDEF").contains(_rex.at(pos + i)))
					fail(pos + i, "Expected hexadecimal character (0-9, a-f, or A-F)");
			const int v = _rex.mid(pos + 1, digits).toInt(nullptr, 16);
			pos += digits;
			if (v == 0)
				fail(pos, kNul);
			if (v >= 128)
				fail(pos, "Only ASCII characters are allowed in JsonTools RandomStringFromRegex");
			return QString(QChar(static_cast<char16_t>(v)));
		}
		if (inCharset && c >= QLatin1Char('0') && c <= QLatin1Char('7')) // octal
		{
			if (pos >= len - 1)
				fail(pos, kRange);
			int v = c.digitValue();
			if (const QChar n = _rex.at(pos + 1); n >= QLatin1Char('0') && n <= QLatin1Char('7'))
			{
				v = v * 8 + n.digitValue();
				pos++;
			}
			if (v == 0)
				fail(pos, kNul);
			return QString(QChar(static_cast<char16_t>(v)));
		}
		switch (c.unicode())
		{
		case 'd': return q("0123456789");
		case 'h': return q("\t ");
		case 's': return q("\t \n\v\f\r");
		case 'v': return q("\n\v\f\r");
		case 'w': return q("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_abcdefghijklmnopqrstuvwxyz");
		case 't': return q("\t");
		case 'n': return q("\n");
		case 'r': return q("\r");
		case 'f': return q("\f");
		default:
			if (!QStringLiteral("()[]{}?*+-|^$\\.&~# ").contains(c))
				fail(pos, kEscape);
			return QString(c);
		}
	}

	void charset(int& pos) // pos: the '['; it is left at the ']'
	{
		const int len = static_cast<int>(_rex.size());
		const bool negated = pos < len - 1 && _rex.at(pos + 1) == QLatin1Char('^');
		if (negated)
			pos++;
		std::vector<QString> items;
		for (pos++;; pos++)
		{
			if (pos >= len)
				fail(pos, "Unknown error (likely due to a programming mistake)");
			const QChar c = _rex.at(pos);
			if (c.isNull())
				fail(pos, kNul);
			if (c == QLatin1Char('['))
				fail(pos, kMisplaced);
			if (c == QLatin1Char(']'))
				break;
			if (c == QLatin1Char('\\'))
				items.push_back(escape(++pos, true));
			else
				items.push_back(QString(c));
		}
		QString chars;
		auto add = [&chars](QChar c) {
			if (!chars.contains(c))
				chars += c;
		};
		bool range = false, afterRange = false;
		for (size_t i = 0; i < items.size(); i++)
		{
			const QString& s = items[i];
			if (s.size() == 1)
			{
				const QChar d = s.at(0);
				if (range)
				{
					const QChar from = items[i - 2].at(0);
					if (from > d)
						fail(pos, kRange);
					for (char16_t k = static_cast<char16_t>(from.unicode() + 1); k <= d.unicode(); k++)
						add(QChar(k));
					range = false;
					afterRange = true;
				}
				else if (d == QLatin1Char('-') && i > 0 && i + 1 < items.size() && !afterRange)
					range = true;
				else
				{
					afterRange = false;
					add(d);
				}
				continue;
			}
			if (range)
				add(QLatin1Char('-'));
			range = false;
			afterRange = true;
			for (const QChar c : s)
				add(c);
		}
		if (_ignoreCase)
			for (const QChar c : QString(chars))
				if (isLetter(c))
					add(otherCase(c));
		if (negated)
		{
			QString rest;
			for (const QChar c : ascii())
				if (!chars.contains(c))
					rest += c;
			chars = rest;
		}
		if (chars.isEmpty())
			fail(pos, "[] character set with no characters inside");
		addSet(chars);
	}

	void tokenize()
	{
		const int len = static_cast<int>(_rex.size());
		Token root{Kind::Alternation, QString()};
		root.options = {{1, -1}};
		_tokens.push_back(root);
		_alternations.push_back(0);
		int maxClosedCapture = 0, dollarAt = -1;
		std::vector<std::pair<bool, bool>> flags; // of the open groups
		for (int pos = 0; pos < len; pos++)
		{
			const QChar c = _rex.at(pos);
			switch (c.unicode())
			{
			case 0: fail(pos, kNul);
			case '\\':
			{
				pos++;
				if (pos < len && _rex.at(pos).unicode() >= '0' && _rex.at(pos).unicode() <= '9')
				{
					const int group = _rex.at(pos).digitValue();
					if (group > maxClosedCapture || group == 0)
						fail(pos, "Backreference to capture group with too high a group number");
					Token t{Kind::BackReference, QString()};
					t.a = group;
					t.ignoreCase = _ignoreCase;
					t.pos = pos;
					_tokens.push_back(t);
					break;
				}
				const QString s = escape(pos, false);
				if (s.size() == 1)
					addChar(s.at(0));
				else
					addSet(s);
				break;
			}
			case '.':
			{
				QString all = ascii();
				if (!_dotAll)
					all.remove(QLatin1Char('\n'));
				addSet(all);
				break;
			}
			case '+': addQuantifier(1, kMaxReps, pos); break;
			case '*': addQuantifier(0, kMaxReps, pos); break;
			case '?': addQuantifier(0, 1, pos); break;
			case '{':
			{
				static const QRegularExpression re(QStringLiteral("\\G\\{([0-9]*)(,([0-9]*))?\\}"));
				const QRegularExpressionMatch m = re.match(_rex, pos);
				if (!m.hasMatch() || (m.capturedLength(1) == 0 && m.capturedStart(2) < 0))
					fail(pos, kCurly);
				bool ok1 = true, ok2 = true;
				const int from = m.capturedLength(1) ? m.captured(1).toInt(&ok1) : 0;
				const int to = m.capturedStart(2) < 0 ? from : m.capturedLength(3) ? m.captured(3).toInt(&ok2) : kMaxReps;
				pos = static_cast<int>(m.capturedEnd()) - 1;
				if (!ok1 || !ok2)
					fail(pos, kCurly);
				if (to < from && from <= kMaxReps)
					fail(pos, kCurly);
				if (to > kMaxReps || from > kMaxReps)
					fail(pos, "20 is the maximum number of repetitions for any quantifier in JsonTools RandomStringFromRegex");
				if (from != 1 || to != 1)
					addQuantifier(from, to, pos);
				break;
			}
			case '(':
			{
				if (pos >= len - 1)
					fail(pos, kUnclosedParen);
				const std::pair<bool, bool> old(_ignoreCase, _dotAll);
				if (_rex.at(pos + 1) != QLatin1Char('?'))
				{
					flags.push_back(old);
					openAlternation(true);
					break;
				}
				pos++;
				if (pos >= len - 2 || _rex.at(pos + 1) == QLatin1Char(')'))
					fail(pos, kUnclosedParen);
				bool negating = false, done = false;
				while (!done)
				{
					if (++pos >= len)
						fail(pos, kUnclosedParen);
					switch (_rex.at(pos).unicode())
					{
					case '-':
						if (negating)
							fail(pos, kFlag);
						negating = true;
						break;
					case 's': _dotAll = !negating; break;
					case 'i': _ignoreCase = !negating; break;
					case ')': done = true; break; // the flags hold until the end of the group that this is in
					case ':':
						flags.push_back(old);
						openAlternation(false);
						done = true;
						break;
					default: fail(pos, kFlag);
					}
				}
				break;
			}
			case ')':
				if (flags.empty())
					fail(pos, kMisplaced);
				maxClosedCapture = std::max(maxClosedCapture, closeAlternation());
				std::tie(_ignoreCase, _dotAll) = flags.back();
				flags.pop_back();
				break;
			case '[': charset(pos); break;
			case ']': fail(pos, kMisplaced);
			case '|':
				endOption();
				_tokens[static_cast<size_t>(_alternations.back())].options.emplace_back(size(), -1);
				break;
			case '^':
			case '$':
			{
				Token t{Kind::Anchor, QString()};
				t.a = c == QLatin1Char('^');
				t.pos = pos;
				if (!t.a)
					dollarAt = size();
				_tokens.push_back(t);
				break;
			}
			default: addChar(c);
			}
		}
		if (!flags.empty())
			fail(len, kUnclosedParen);
		closeAlternation();
		if (dollarAt >= 0 && dollarAt < size() - 1)
			fail(len, "DollarBeforeEndOfString");
	}

	void fillAlternation(int index, QString& sb, Captures& captures) const
	{
		const Token& alt = _tokens[static_cast<size_t>(index)];
		const auto& [from, to] = alt.options[static_cast<size_t>(rnd::next(static_cast<int>(alt.options.size())))];
		const qsizetype before = sb.size();
		for (int i = from; i < to;)
		{
			const int at = i;
			const Token& t = _tokens[static_cast<size_t>(at)];
			i = t.kind == Kind::Alternation ? t.end() : at + 1;
			int reps = 1;
			if (i < to && _tokens[static_cast<size_t>(i)].kind == Kind::Quantifier)
			{
				reps = rnd::next(_tokens[static_cast<size_t>(i)].a, _tokens[static_cast<size_t>(i)].b + 1);
				i++;
			}
			for (int r = 0; r < reps; r++)
				fillToken(at, sb, captures);
			if (sb.size() > 10'000'000)
				throw RemesPathError(q("The random string is too long"));
		}
		if (alt.capture > 0)
			captures[static_cast<size_t>(alt.capture - 1)] = sb.mid(before);
	}
	void fillToken(int index, QString& sb, Captures& captures) const
	{
		const Token& t = _tokens[static_cast<size_t>(index)];
		switch (t.kind)
		{
		case Kind::Char: sb += t.chars; break;
		case Kind::Set:
			if (!t.chars.isEmpty())
				sb += t.chars.at(rnd::next(static_cast<int>(t.chars.size())));
			break;
		case Kind::Alternation: fillAlternation(index, sb, captures); break;
		case Kind::BackReference:
		{
			const auto& c = captures[static_cast<size_t>(t.a - 1)];
			if (!c)
				fail(t.pos, "Backreference to uncaptured capture group");
			for (const QChar ch : *c)
				sb += t.ignoreCase && isLetter(ch) && rnd::next(2) ? otherCase(ch) : ch;
			break;
		}
		case Kind::Anchor:
			if (t.a && !sb.isEmpty())
				fail(t.pos, "CaretAfterStartOfString");
			break;
		case Kind::Quantifier: break;
		}
	}

	QString _rex;
	std::vector<Token> _tokens;
	std::vector<int> _alternations; // the open ones, as indices of _tokens
	int _maxCapture = 0, _lastClosed = -1;
	bool _ignoreCase = false, _dotAll = false;
};
} // namespace

std::function<QString()> randomStringGenerator(const QString& regex, bool ignoreCase, bool dotAll)
{
	const QString flags = ignoreCase || dotAll ? q("(?") + (dotAll ? q("s") : QString()) + (ignoreCase ? q("i") : QString()) + q(")") : QString();
	auto g = std::make_shared<const RegexGenerator>(flags + regex);
	return [g]() { return g->generate(); };
}

std::vector<std::pair<QString, QString>> incompatiblePatterns(const JNodePtr& schema)
{
	std::vector<std::pair<QString, QString>> out;
	auto check = [&out](const QString& pattern) {
		try
		{
			const auto g = randomStringGenerator(pattern);
			for (int i = 0; i < 4; i++)
				g();
		}
		catch (const std::exception& e)
		{
			out.emplace_back(pattern, prettifyException(e));
		}
	};
	std::function<void(const JNodePtr&)> visit = [&](const JNodePtr& n) {
		if (const JNodePtr type = n->get(q("type")); type && type->type == Dtype::STR)
		{
			if (const JNodePtr p = n->get(q("pattern")); p && p->type == Dtype::STR && type->strValue == QLatin1String("string"))
				check(p->strValue);
			if (const JNodePtr p = n->get(q("patternProperties")); p && p->isObject() && type->strValue == QLatin1String("object"))
				for (const auto& kv : p->obj)
					check(kv.first);
		}
		for (const auto& kv : n->obj)
			visit(kv.second);
		for (const JNodePtr& c : n->arr)
			visit(c);
	};
	if (schema->isObject())
		visit(schema);
	return out;
}

// ---------------------------------------------------------------------------------------------------------------
// JsonTabularizer

namespace
{
int typeOrThrow(const Schema& s)
{
	if (!s.type)
		throw RemesPathError(q("This JSON has values of different types where a table was expected, and BuildTable doesn't know how to proceed."));
	return *s.type;
}
} // namespace

int classifySchema(const Schema& s)
{
	using namespace JsonFormat;
	const int t = typeOrThrow(s);
	if (t & T::SCALAR)
		return SCAL;
	if (t == T::ARR)
	{
		if (!s.items)
			return ROW;
		const Schema& items = *s.items;
		if (!items.type)
			return BAD;
		if (*items.type & T::SCALAR)
			return ROW;
		if (*items.type == T::ARR)
			return items.items && items.items->type && !(*items.items->type & T::ITERABLE) ? SQR : BAD;
		if (!items.properties)
			throw RemesPathError(q("The objects of this JSON have no keys, and BuildTable doesn't know how to proceed."));
		for (const auto& kv : *items.properties)
			if (!kv.second->type || (*kv.second->type & T::ITERABLE))
				return BAD;
		return REC;
	}
	if (!s.properties)
		return BAD;
	int cls = ROW;
	for (const auto& kv : *s.properties)
	{
		const Schema& p = *kv.second;
		const int pt = typeOrThrow(p);
		if (pt == T::OBJ && p.properties)
			for (const auto& sub : *p.properties)
				if (!sub.second->type || (*sub.second->type & T::ARR_OR_OBJ))
					return BAD;
		if (pt != T::ARR || !p.items)
			continue;
		if (!p.items->type || (*p.items->type & T::ARR_OR_OBJ))
			return BAD;
		cls = TAB;
	}
	return cls;
}

namespace
{
using PathItem = std::optional<QString>; // nothing: any item of an array
using Path = std::vector<PathItem>;
struct TabPath
{
	QString json;
	Path path;
	int cls;
};

void findTabs(const Schema& s, const Path& path, std::vector<TabPath>& out)
{
	const int cls = classifySchema(s);
	if (cls == JsonFormat::SCAL || cls == JsonFormat::ROW)
		return;
	if (cls & JsonFormat::ANY_TABLE)
	{
		JNodePtr a = JNode::array();
		for (const PathItem& p : path)
			a->arr.push_back(p ? JNode::string(*p) : JNode::integer(0));
		const QString json = a->toString();
		for (TabPath& t : out)
			if (t.json == json)
			{
				t.cls = cls;
				return;
			}
		out.push_back({json, path, cls});
		return;
	}
	Path next = path;
	if (typeOrThrow(s) == T::ARR)
	{
		if (!s.items)
			return;
		next.emplace_back(std::nullopt);
		if (s.items->anyOf)
			for (const SchemaPtr& sub : *s.items->anyOf)
				findTabs(*sub, next, out);
		else
			findTabs(*s.items, next, out);
		return;
	}
	if (s.properties)
		for (const auto& [k, v] : *s.properties)
		{
			next.emplace_back(k);
			findTabs(*v, next, out);
			next.pop_back();
		}
}

struct TableBuilder
{
	QString sep;
	JNodePtr result = JNode::array();
	QStringList superKeys;

	QString format(const QString& key) const { return superKeys.isEmpty() ? key : superKeys.join(sep) + sep + key; }
	static ObjectBuilder from(const JNodePtr& row)
	{
		ObjectBuilder b;
		for (const auto& [k, v] : row->obj)
			b.set(k, v);
		return b;
	}
	static void extend(ObjectBuilder& b, const JNodePtr& row)
	{
		for (const auto& [k, v] : row->obj)
			b.set(k, v);
	}
	static QString col(size_t i) { return q("col%1").arg(i + 1); }

	JNodePtr resolveHang(const JNodePtr& row) const
	{
		ObjectBuilder b;
		for (const auto& [k, v] : row->obj)
		{
			if (!v->isObject())
			{
				b.set(k, v);
				continue;
			}
			for (const auto& [sub, sv] : v->obj)
			{
				const QString key = k + sep + sub;
				if (b.get(key))
					throw RemesPathError(q("Attempted to create hanging row with synthetic key ") + key + q(", but ") + key + q(" was already a key in ") + row->toString());
				b.set(key, sv);
			}
		}
		return b.node;
	}

	void anyTableToRecord(const JNodePtr& json, int cls, const JNodePtr& rest)
	{
		if (cls == JsonFormat::REC)
			for (const JNodePtr& rec : asArray(json).arr)
			{
				ObjectBuilder b = from(rest);
				for (const auto& [k, v] : asObject(rec).obj)
					b.set(format(k), v);
				result->arr.push_back(b.node);
			}
		else if (cls == JsonFormat::SQR)
			for (const JNodePtr& row : asArray(json).arr)
			{
				ObjectBuilder b = from(rest);
				for (size_t i = 0; i < asArray(row).arr.size(); i++)
					b.set(format(col(i)), row->arr[i]);
				result->arr.push_back(b.node);
			}
		else if (cls == JsonFormat::TAB)
		{
			std::vector<std::pair<QString, JNodePtr>> arrays;
			ObjectBuilder others;
			size_t len = 0;
			for (const auto& [k, v] : asObject(json).obj)
			{
				if (v->isArray())
				{
					arrays.emplace_back(k, v);
					len = std::max(len, v->arr.size());
				}
				else
					others.set(format(k), v);
			}
			const JNodePtr hang = resolveHang(others.node);
			if (!len)
			{
				ObjectBuilder b = from(hang);
				for (const auto& kv : arrays)
					b.set(kv.first, JNode::string(QString()));
				result->arr.push_back(b.node);
				return;
			}
			for (size_t i = 0; i < len; i++)
			{
				ObjectBuilder b = from(rest);
				for (const auto& [k, v] : arrays)
					b.set(format(k), i < v->arr.size() ? v->arr[i] : JNode::string(QString()));
				extend(b, hang);
				result->arr.push_back(b.node);
			}
		}
	}

	void defaultStrategy(const JNodePtr& json, int cls, size_t depth, const Path& path, const JNodePtr& rest)
	{
		if (depth == path.size())
		{
			anyTableToRecord(json, cls, rest);
			return;
		}
		if (json->isArray())
		{
			for (const JNodePtr& v : json->arr)
				defaultStrategy(v, cls, depth + 1, path, rest);
			return;
		}
		asObject(json);
		if (!path[depth])
			throw RemesPathError(q("When a JSON array was expected, instead got a JSON object."));
		const QString newKey = *path[depth];
		ObjectBuilder b = from(rest);
		for (const auto& [k, v] : json->obj)
		{
			if (k == newKey)
				continue;
			const QString key = format(k);
			if (v->isObject())
			{
				for (const auto& [sub, sv] : v->obj)
					if (!sv->isIterable())
						b.set(key + sep + sub, sv);
			}
			else if (!v->isArray())
				b.set(key, v);
		}
		const JNodePtr child = json->get(newKey);
		if (!child)
			throw RemesPathError(q("The key %1 was not present in the object.").arg(strToString(newKey, true)));
		superKeys << newKey;
		defaultStrategy(child, cls, depth + 1, path, b.node);
		superKeys.removeLast();
	}

	void flatten(const JNodePtr& row, ObjectBuilder& b)
	{
		auto one = [&](const QString& k, const JNodePtr& v) {
			if (!v->isIterable())
			{
				b.set(format(k), v);
				return;
			}
			superKeys << k;
			flatten(v, b);
			superKeys.removeLast();
		};
		if (row->isArray())
			for (size_t i = 0; i < row->arr.size(); i++)
				one(col(i), row->arr[i]);
		else if (row->isObject())
			for (const auto& [k, v] : row->obj)
				one(k, v);
		else
			b.set(superKeys.join(sep), row);
	}

	static JNodePtr stringified(const JNodePtr& n) { return n->isIterable() ? JNode::string(n->toString()) : n; }
	void stringifyIterables(const JNodePtr& json)
	{
		if (json->isArray())
		{
			for (const JNodePtr& row : json->arr)
			{
				ObjectBuilder b;
				for (size_t i = 0; i < row->arr.size(); i++)
					b.set(col(i), stringified(row->arr[i]));
				for (const auto& [k, v] : row->obj)
					b.set(k, stringified(v));
				result->arr.push_back(b.node);
			}
			return;
		}
		std::vector<std::pair<QString, JNodePtr>> arrays;
		ObjectBuilder others;
		size_t len = 0;
		for (const auto& [k, v] : asObject(json).obj)
		{
			if (v->isArray())
			{
				arrays.emplace_back(k, v);
				len = std::max(len, v->arr.size());
			}
			else
				others.set(k, v);
		}
		const JNodePtr hang = resolveHang(others.node);
		for (size_t i = 0; i < len; i++)
		{
			ObjectBuilder b;
			for (const auto& [k, v] : arrays)
				b.set(k, i < v->arr.size() ? stringified(v->arr[i]) : JNode::string(QString()));
			extend(b, hang);
			result->arr.push_back(b.node);
		}
	}
};
} // namespace

std::vector<std::pair<QString, int>> findTabsInSchema(const Schema& s)
{
	std::vector<TabPath> tabs;
	findTabs(s, {}, tabs);
	std::vector<std::pair<QString, int>> out;
	for (const TabPath& t : tabs)
		out.emplace_back(t.json, t.cls);
	return out;
}

JNodePtr buildTable(const JNodePtr& json, const Schema& s, TabularizerStrategy strategy, const QString& keySep)
{
	TableBuilder b;
	b.sep = keySep;
	switch (strategy)
	{
	case TabularizerStrategy::NO_RECURSION:
	{
		const int cls = classifySchema(s);
		if (!(cls & JsonFormat::ANY_TABLE))
			throw RemesPathError(q("This JSON does not have a tabular format, and BuildTable doesn't know how to proceed."));
		b.defaultStrategy(json, cls, 0, {}, JNode::object());
		break;
	}
	case TabularizerStrategy::FULL_RECURSIVE:
		if (!json->isArray())
			throw RemesPathError(q("Full recursive strategy does not work on non-array JSON."));
		for (const JNodePtr& row : json->arr)
		{
			ObjectBuilder r;
			b.flatten(row, r);
			b.result->arr.push_back(r.node);
		}
		break;
	case TabularizerStrategy::STRINGIFY_ITERABLES:
		b.sep = q("."); // upstream does not pass the separator on
		b.stringifyIterables(json);
		break;
	case TabularizerStrategy::DEFAULT:
	{
		std::vector<TabPath> tabs;
		findTabs(s, {}, tabs);
		if (tabs.size() > 1)
			throw RemesPathError(q("This JSON contains %1 possible tables, and BuildTable doesn't know how to proceed.").arg(tabs.size()));
		if (tabs.size() == 1)
			b.defaultStrategy(json, tabs[0].cls, 0, tabs[0].path, JNode::object());
		break;
	}
	}
	return b.result;
}

void applyQuotesIfNeeded(QString& sb, const QString& s, QChar delim, QChar quote)
{
	const bool needed = std::any_of(s.begin(), s.end(), [&](QChar c) { return c == delim || c == quote || c == QLatin1Char('\r') || c == QLatin1Char('\n'); });
	if (!needed)
	{
		sb += s;
		return;
	}
	sb += quote;
	sb += QString(s).replace(QString(quote), QString(2, quote));
	sb += quote;
}

void csvStringToSb(QString& sb, const JNode& n, QChar delim, QChar quote, bool boolsAsInts)
{
	switch (n.type)
	{
	case Dtype::STR: applyQuotesIfNeeded(sb, n.strValue, delim, quote); break;
	case Dtype::NULL_: break;
	case Dtype::BOOL: sb += boolsAsInts ? (n.boolValue ? q("1") : q("0")) : (n.boolValue ? q("true") : q("false")); break;
	default: applyQuotesIfNeeded(sb, n.toString(), delim, quote);
	}
}

QString tableToCsv(const JNode& table, QChar delim, QChar quote, const QString& newline, QStringList header, bool boolsAsInts, bool useFirstRowKeysAsHeader)
{
	if (header.isEmpty())
	{
		QSet<QString> seen;
		if (useFirstRowKeysAsHeader && !table.arr.empty())
			for (const auto& kv : asObject(table.arr[0]).obj)
			{
				header << kv.first;
				seen.insert(kv.first);
			}
		const qsizetype sorted = header.size();
		for (const JNodePtr& row : table.arr)
			for (const auto& kv : asObject(row).obj)
				if (!seen.contains(kv.first))
				{
					header << kv.first;
					seen.insert(kv.first);
				}
		std::stable_sort(header.begin() + sorted, header.end(), [](const QString& a, const QString& b) { return compareStrings(a, b) < 0; });
	}
	QString sb;
	for (qsizetype i = 0; i < header.size(); i++)
	{
		if (i)
			sb += delim;
		applyQuotesIfNeeded(sb, header.at(i), delim, quote);
	}
	sb += newline;
	for (const JNodePtr& row : table.arr)
	{
		QHash<QString, const JNode*> cells;
		for (const auto& [k, v] : asObject(row).obj)
			cells.insert(k, v.get());
		for (qsizetype i = 0; i < header.size(); i++)
		{
			if (i)
				sb += delim;
			if (const JNode* c = cells.value(header.at(i)))
				csvStringToSb(sb, *c, delim, quote, boolsAsInts);
		}
		sb += newline;
	}
	return sb;
}
} // namespace jt
