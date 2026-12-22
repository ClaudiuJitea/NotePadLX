// JSON Tools for NotePadLX: "Run tests" (Tests/TestRunner.cs) with the cases of upstream's Tests/*.cs, in tests/cases.json.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// NPLX: the tests of the engine only; the tests of the user interface, the benchmarks, the fuzz tests and the tests that
//       send requests to APIs are not part of it. tests/cases.json was made from upstream's test sources.

#include "JtGrepper.h"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <climits>

namespace jt
{
namespace
{
QString q(const char* s) { return QString::fromUtf8(s); }
JNodePtr parse(const QString& s) { return JsonParser(LoggerLevel::JSON5, false, false).parse(s); }
bool same(const JNodePtr& a, const QString& wanted)
{
	try
	{
		return a && a->equals(*parse(wanted));
	}
	catch (const std::exception&)
	{
		return false;
	}
}
QChar firstChar(const QJsonObject& o, const char* key) { return o[QLatin1String(key)].toString().at(0); }

// what went wrong, empty when nothing did
QString runCase(const QJsonObject& o, RemesParser& remesParser)
{
	const QString kind = o[q("kind")].toString(), in = o[q("input")].toString(), want = o[q("want")].toString(), query = o[q("q")].toString();
	const QString expected = q("Expected %1\nInstead got %2\n");
	if (kind == q("query"))
	{
		const JNodePtr r = remesParser.search(query, parse(in));
		return same(r, want) ? QString() : expected.arg(want, describeNode(*r));
	}
	if (kind == q("fail"))
	{
		QString got;
		try
		{
			got = describeNode(*remesParser.search(query, parse(in)));
		}
		catch (const std::exception&)
		{
			return {};
		}
		return expected.arg(q("an exception"), got);
	}
	if (kind == q("mutate"))
	{
		const JNodePtr json = parse(in);
		const JNodePtr r = remesParser.search(query, json);
		return same(r, want) && same(json, want) ? QString() : expected.arg(want, describeNode(*r));
	}
	if (kind == q("table"))
	{
		const JNodePtr json = parse(in);
		const QString s = o[q("strategy")].toString();
		const TabularizerStrategy strategy = s == q("n") ? TabularizerStrategy::NO_RECURSION
			: s == q("r")                                ? TabularizerStrategy::FULL_RECURSIVE
			: s == q("s")                                ? TabularizerStrategy::STRINGIFY_ITERABLES
														 : TabularizerStrategy::DEFAULT;
		const JNodePtr r = buildTable(json, *buildSchema(*json), strategy, o[q("sep")].toString());
		return same(r, want) ? QString() : expected.arg(want, r->toString());
	}
	if (kind == q("csv") || kind == q("first"))
	{
		QString r;
		if (kind == q("first"))
			r = tableToCsv(*parse(in), QLatin1Char(','), QLatin1Char('"'), q("\n"), {}, false, true);
		else
		{
			QStringList header;
			for (const QJsonValue v : o[q("header")].toArray())
				header << v.toString();
			r = tableToCsv(*parse(in), firstChar(o, "delim"), firstChar(o, "quote"), o[q("eol")].toString(), header, o[q("bools")].toBool());
		}
		return r == want ? QString() : expected.arg(want, r);
	}
	if (kind == q("schema"))
	{
		const JNodePtr w = parse(want), r = getSchema(*parse(in));
		w->set(q("$schema"), JNode::string(q("https://json-schema.org/draft/2020-12/schema")));
		return same(r, w->toString()) ? QString() : expected.arg(w->toString(), r->toString());
	}
	if (kind == q("validate"))
	{
		std::vector<JsonLint> lints;
		const bool valid = compileValidationFunc(parse(o[q("schema")].toString()), INT_MAX)(parse(in), lints);
		if (valid == o[q("want")].toBool())
			return {};
		return expected.arg(valid ? q("a validation problem") : q("no validation problem"), lints.empty() ? q("none") : lints[0].message());
	}
	if (kind == q("rsfr"))
	{
		const auto generate = randomStringGenerator(query);
		QSet<QString> possible, got;
		for (const QJsonValue v : o[q("want")].toArray())
			possible << v.toString();
		for (int i = 0; i < 3000; i++)
			got << generate();
		for (const QString& s : got)
			if (!possible.contains(s))
				return expected.arg(q("a string that the regex matches"), strToString(s, true));
		const qsizetype least = std::min<qsizetype>(possible.size(), 7);
		return got.size() >= least ? QString() : expected.arg(q("%1 different strings").arg(least)).arg(got.size());
	}
	if (kind == q("rsfrfail"))
	{
		QString got;
		try
		{
			got = randomStringGenerator(query)();
		}
		catch (const std::exception&)
		{
			return {};
		}
		return expected.arg(want, got);
	}
	if (kind == q("sniff"))
	{
		const int r = sniffCsv(in, o[q("eol")].toString(), firstChar(o, "delim"), firstChar(o, "quote"), o[q("maxLines")].toInt(), o[q("maxChars")].toInt(),
			o[q("minLines")].toInt());
		return r == o[q("want")].toInt() ? QString() : expected.arg(o[q("want")].toInt()).arg(r);
	}
	if (kind == q("glob"))
	{
		const bool r = parseLinesSimple(query).match(in).hasMatch();
		return r == o[q("want")].toBool() ? QString() : expected.arg(r ? q("no match") : q("a match"), r ? q("one") : q("none"));
	}
	return q("Unknown kind of test: %1\n").arg(kind);
}
} // namespace

QString runTests(const QString& casesFile)
{
	const std::pair<QStringList, QString> groups[] = {
		{{q("query")}, q("RemesPath parser and compiler")},
		{{q("fail")}, q("RemesPath throws errors on bad inputs")},
		{{q("mutate")}, q("RemesPath assignment operations")},
		{{q("schema")}, q("JsonSchema generator")},
		{{q("validate")}, q("JsonSchema validator")},
		{{q("table"), q("csv"), q("first")}, q("JSON tabularizer")},
		{{q("sniff")}, q("CSV sniffer")},
		{{q("glob")}, q("Glob syntax parser")},
		{{q("rsfr"), q("rsfrfail")}, q("Random string from regex")},
	};
	QFile file(casesFile);
	if (!file.open(QIODevice::ReadOnly))
		return q("Could not read %1: %2\n").arg(casesFile, file.errorString());
	const QJsonArray cases = QJsonDocument::fromJson(file.readAll()).array();
	const QString previousNewLine = newLine();
	setNewLine(q("\r\n")); // what upstream's cases expect
	QElapsedTimer clock;
	clock.start();
	QString out;
	QStringList failedGroups;
	RemesParser remesParser;
	int all = 0;
	for (const auto& [kinds, name] : groups)
	{
		out += q("=========================\nTesting %1\n=========================\n").arg(name);
		int count = 0, failed = 0;
		for (const QJsonValue v : cases)
		{
			const QJsonObject o = v.toObject();
			if (!kinds.contains(o[q("kind")].toString()))
				continue;
			count++;
			QString problem;
			try
			{
				problem = runCase(o, remesParser);
			}
			catch (const std::exception& ex)
			{
				problem = q("got the exception %1\n").arg(prettifyException(ex));
			}
			if (problem.isEmpty())
				continue;
			failed++;
			out += q("While testing %1 on %2\n%3").arg(strToString(o[q("q")].toString(), true), strToString(o[q("input")].toString(), true), problem);
		}
		all += count;
		out += q("Failed %1 tests.\nPassed %2 tests.\n").arg(failed).arg(count - failed);
		if (failed || !count)
			failedGroups << name;
	}
	setNewLine(previousNewLine);
	out += q("=========================\nPerformed %1 tests in %2 seconds\n").arg(all).arg(clock.elapsed() / 1000.0, 0, 'f', 3);
	return out + (failedGroups.isEmpty() ? q("No tests failed\n") : q("Tests failed: %1\n").arg(failedGroups.join(q(", "))));
}
} // namespace jt
