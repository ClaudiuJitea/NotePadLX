// Auto Predict jobs, calendars and events of IPM. GPL v3, see CalcStudioEPM.cpp.

#pragma once

#include "Epm.h"

namespace calc::ipm
{

inline const QString autoPredictFolder = QStringLiteral("Auto Predict");
inline const QString autoPredictSuffix = QStringLiteral(".autopredict.ini");
inline const QString calendarsIni = QStringLiteral("Calendars.ini");
inline const QString eventsXml = QStringLiteral("Events.xml");

enum class Kind { None, AutoPredict, Calendars, Events };
Kind kindOf(const QString& path, QString* job = nullptr);
bool isInEditDir(const QString& scriptsRoot, const QString& file);
QString editDir(const Connection& c);
QString packageDir(const QString& localFolder);
QString pulledAutoPredict(const QString& localFolder, const QString& job);

struct Calendar { QString name, id; QStringList cubes; };

// lists, values and quoting in the .ini files
QStringList split(const QString& s);
QString joinItems(const QStringList& items);
QString quote(const QString& name);
QString unquote(const QString& item);
QString show(const QJsonValue& v);

struct Context
{
	QString application;
	std::shared_ptr<const EpmMetadata> metadata;
	QList<Calendar> calendars;
	static Context of(const Connection& c);
	const Calendar* calendar(const QString& name) const;
	QString showMember(const QString& id) const;
	QString memberId(const QString& dimension, const QString& item, QString& problem) const; // null with a problem
};

struct Applied { QString xml; QStringList changes, notes; };
QString jobName(const QString& xml);
QString autoPredictToIni(const QString& xml, const Context& ctx);
Applied applyAutoPredict(const QString& xml, const QString& ini, const Context& ctx, const QString& fileName);
bool isMemberLine(const QString& section, const QString& key, QString& dimension); // for the completion
QList<Calendar> readCalendars(const QString& xml);
QString calendarsToIni(const QString& xml, const QString& application);
Applied applyCalendars(const QString& xml, const QString& ini, const QString& fileName, const QString& user);

struct Plan
{
	Kind kind = Kind::None;
	QString artifact, parentPath, pulledPath, xml;
	QStringList changes, notes;
	QString label() const;
};
IpmPullResult pull(const Connection& c, const Log& log);
void writeEditFiles(const Connection& c, IpmPullResult& result, const Log& log);
QList<Change> scan(const Connection& c);
QList<Change> copies(const Connection& c);
std::optional<Plan> plan(const Connection& c, const QString& path);
QByteArray buildPackage(const Connection& c, const Plan& plan);
DeployResult deploy(const Connection& c, const Plan& plan, const Log& log, const DeploySteps& step);
ExecuteResult runAutoPredict(const Connection& c, const QString& job, bool forceRun, const QString& paginatedDimension, const Log& log, const ExecuteSteps& step);
QStringList paginationDimensions(const Connection& c, const QString& job);

} // namespace calc::ipm
