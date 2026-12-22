// JSON Tools for NotePadLX: JSONTools/JsonGrepper.cs, JSONTools/CsvSniffer.cs, the part of Utils/Glob.cs that JsonTools
// uses (ParseLinesSimple) and the runner of upstream's test cases (Tests/TestRunner.cs).
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
#pragma once

#include "JtSchema.h"

#include <QObject>
#include <QPointer>

#include <atomic>
#include <memory>

class QNetworkAccessManager;
class QThread;
class QTimer;

namespace jt
{
// NPLX: '/' and '\' in a pattern both mean the '/' of Linux paths
QRegularExpression parseLinesSimple(const QString& patterns);

constexpr int CSV_MAX_CHARS_TO_SNIFF = 1600;
QString csvCleanChar(QChar c);
// the number of columns, or -1 when the text does not look like CSV with this delimiter
int sniffCsv(const QString& text, const QString& newline, QChar delimiter, QChar quote, int maxLines = 16, int maxChars = CSV_MAX_CHARS_TO_SNIFF,
	int minLinesToDecide = 6);

QString runTests(const QString& casesFile);

class JsonGrepper : public QObject
{
public:
	struct Progress
	{
		bool parsing = false; // otherwise reading files
		int files = 0;        // to read, or read and now being parsed
		qint64 bytes = 0;     // the combined length
		qint64 done = 0;      // files read, or characters parsed
		qint64 total = 0;
	};

	JsonGrepper(const JsonParser& parser, const QByteArray& userAgent, QObject* parent = nullptr);
	~JsonGrepper() override;

	JNodePtr fnameJsons = JNode::object();
	JNodePtr exceptions = JNode::object();

	bool isBusy() const { return _busy; }
	// both return at once; finished is called when all has been parsed
	void grep(const QString& rootDir, bool recursive, const QStringList& searchPatterns);
	void getJsonFromApis(const QStringList& urls);
	void cancel();
	void reset();

	std::function<void(const Progress&)> progress; // only for much text, as upstream
	std::function<void()> finished;
	std::function<void(qint64 length, qint64 max)> tooMuchText;

private:
	struct Work;
	void start(std::shared_ptr<Work> work);
	void poll();
	void requestDone();

	JsonParser _parser;
	QByteArray _userAgent;
	bool _busy = false;
	int _pending = 0;
	std::shared_ptr<Work> _work;
	QThread* _thread = nullptr;
	QTimer* _timer = nullptr;
	QNetworkAccessManager* _net = nullptr;
};
} // namespace jt
