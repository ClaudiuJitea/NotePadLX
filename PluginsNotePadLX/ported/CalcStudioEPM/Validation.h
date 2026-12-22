// The local syntax validation and what is known of EPM's Groovy API. GPL v3, see CalcStudioEPM.cpp.

#pragma once

#include "Epm.h"

namespace calc
{

struct Issue
{
	QString rule;
	qsizetype pos = 0;
	QString message, severity;                   // null severity: the rule's
	int line = 0, column = 0;                    // from 1
	bool isError() const { return severity == QLatin1String("error"); }
};

struct ValidationContext
{
	QString folder, cube;
	std::shared_ptr<const EpmMetadata> metadata;
	static ValidationContext of(const QString& folder, const QString& cube) { return { folder, cube, EpmMetadata::load(folder) }; }
};

QList<Issue> validateCalcScript(const QString& script, const CalcCatalog& catalog, const VariableDictionary* dictionary = nullptr, bool isTemplate = false,
	const ValidationContext& context = {});
QList<Issue> validateGroovy(const QString& script, const GroovyRules& rules, const VariableDictionary* dictionary = nullptr, const ValidationContext& context = {});

const CiSet& memberFunctions();                  // whose arguments are members
const CiSet& nonMemberStatements();              // whose strings are file names, delimiters or options

// ---- EPM's Groovy API

class GroovyApi
{
public:
	struct Method
	{
		QString name, params, returns;
		bool isStatic = false, deprecated = false;
		QString show() const { return returns + QLatin1Char(' ') + name + params; }
	};
	struct Type
	{
		QString name;
		QStringList parents, constants;
		QList<Method> methods;
	};
	QHash<QString, QString> bindings;
	QList<Type> types;

	static const GroovyApi& instance();
	const Type* find(const QString& name) const;
	QList<const Method*> allMethods(const Type* t) const;
	QString memberType(const Type* receiver, const QString& member, bool call) const; // null when unknown
	QStringList allMethodNames() const;
	static QString baseName(const QString& type);
	static QString elementType(const QString& type);
	static QString propertyOf(const Method& m);  // getName() -> name, null if it isn't one

private:
	QHash<QString, int> _index;
};

namespace groovyTypes
{
struct Segment { QString name; bool call = false; };
QList<Segment> parseChain(const QString& text);  // the a.b(...).c at the end
QString resolve(const QList<Segment>& chain, const QString& context, int depth = 0);
bool isLocalName(const QString& name, const QString& context);
} // namespace groovyTypes

} // namespace calc
