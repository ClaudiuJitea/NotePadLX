// JSON Tools for NotePadLX: see JtGrepper.h.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// NPLX: a file that cannot be read is listed with the errors (upstream: it ends the search).
// NPLX: the files are listed on the worker thread too, so a large folder does not block the window.

#include "JtGrepper.h"

#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSet>
#include <QStringDecoder>
#include <QThread>
#include <QTimer>

#include <mutex>

namespace jt
{
namespace
{
QString q(const char* s) { return QString::fromUtf8(s); }

constexpr qint64 MAX_COMBINED_LENGTH_TEXT_TO_PARSE = 400000000;
constexpr qint64 MAX_LENGTH_SINGLE_API_RESPONSE = MAX_COMBINED_LENGTH_TEXT_TO_PARSE / 5;
constexpr int API_RESPONSE_TIMEOUT_MS = 30000;
constexpr int PROGRESS_REPORT_FILE_READING_MIN_COUNT = 64;
constexpr int PROGRESS_REPORT_FILE_MIN_COUNT = 16;
constexpr qint64 PROGRESS_REPORT_TEXT_MIN_TOT_LENGTH = 8000000;
constexpr qint64 PROGRESS_REPORT_TEXT_MIN_TOT_LENGTH_IF_LT_MINCOUNT_FILES = 50000000;

bool worthReporting(qint64 length, qsizetype files, int minFiles)
{
	return length >= PROGRESS_REPORT_TEXT_MIN_TOT_LENGTH_IF_LT_MINCOUNT_FILES || (length >= PROGRESS_REPORT_TEXT_MIN_TOT_LENGTH && files >= minFiles);
}

QString decode(const QByteArray& bytes) // StreamReader: a byte order mark, else UTF-8
{
	const auto encoding = QStringConverter::encodingForData(bytes);
	QStringDecoder decoder(encoding.value_or(QStringConverter::Utf8));
	return decoder(bytes);
}

void merge(JNode& into, const std::map<QString, JNodePtr>& from)
{
	QHash<QString, size_t> index;
	for (size_t i = 0; i < into.obj.size(); i++)
		index.insert(into.obj[i].first, i);
	for (const auto& [k, v] : from)
	{
		const auto it = index.constFind(k);
		if (it != index.constEnd())
			into.obj[*it].second = v;
		else
			into.obj.emplace_back(k, v);
	}
}
} // namespace

QRegularExpression parseLinesSimple(const QString& patterns)
{
	QString s = q("(?:");
	for (qsizetype i = 0; i < patterns.size(); i++)
	{
		const QChar c = patterns.at(i);
		const QChar next = i + 1 < patterns.size() ? patterns.at(i + 1) : QChar();
		if (c == QLatin1Char('\r') || c == QLatin1Char('\n'))
		{
			if (c == QLatin1Char('\r') && next == QLatin1Char('\n'))
				i++;
			s += QLatin1Char('|');
		}
		else if (c == QLatin1Char('*') && next == QLatin1Char('*'))
		{
			i++;
			s += q(".*");
		}
		else if (c == QLatin1Char('*'))
			s += q("[^/]*");
		else if (c == QLatin1Char('\\') || c == QLatin1Char('/'))
			s += QLatin1Char('/');
		else if (c == QLatin1Char('?'))
			s += q("[^/]");
		else
			s += regexEscape(QString(c));
	}
	return QRegularExpression(s + q(")\\z"), QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
}

QString csvCleanChar(QChar c) { return c == QLatin1Char('\t') ? q("\\t") : regexEscape(QString(c)); }

int sniffCsv(const QString& text, const QString& newline, QChar delimiter, QChar quote, int maxLines, int maxChars, int minLinesToDecide)
{
	maxChars = std::min(maxChars, static_cast<int>(text.size()));
	int nColumns = -1, nColumnsThisLine = 0, matchStart = 0, linesConsumed = 0;
	QString nl = newline;
	nl.replace(QLatin1Char('\r'), q("\\r")).replace(QLatin1Char('\n'), q("\\n"));
	const QString d = csvCleanChar(delimiter), qt = csvCleanChar(quote);
	const QRegularExpression re(q("(?:[^%1\\r\\n%2]*|%2[^%2]*+(?:%2{2}[^%2]*+)*%2)(?:%1|%3|\\z)").arg(d, qt, nl));
	while (matchStart < maxChars)
	{
		const QRegularExpressionMatch m = re.match(text, matchStart);
		if (!m.hasMatch())
			return -1;
		nColumnsThisLine++;
		int matchEnd = matchStart + static_cast<int>(m.capturedLength());
		if (matchEnd == matchStart)
			matchEnd++;
		if (matchEnd >= text.size() || m.capturedView().endsWith(newline))
		{
			if (nColumns == -1) // first line
				nColumns = nColumnsThisLine;
			else if (nColumns == 1 || nColumnsThisLine != nColumns)
				return -1;
			nColumnsThisLine = 0;
			if (++linesConsumed == maxLines)
				return nColumns;
		}
		matchStart = matchEnd;
	}
	if (linesConsumed < 2 || (matchStart < text.size() && linesConsumed < minLinesToDecide))
		return -1;
	return nColumns;
}

// what one search shares with its worker thread
struct JsonGrepper::Work
{
	explicit Work(const JsonParser& p) : parser(p) {}
	JsonParser parser;
	QString rootDir; // empty: only parse
	bool recursive = false;
	QStringList patterns;
	std::map<QString, QString> strings;
	std::map<QString, JNodePtr> jsons, errors;
	std::atomic<bool> cancelled{false}, tooMuch{false};
	qint64 length = 0;
	std::mutex lock;
	Progress state;
	bool report = false;

	void setState(const Progress& p, bool r)
	{
		const std::lock_guard<std::mutex> guard(lock);
		state = p;
		report = r;
	}
	void setDone(qint64 done)
	{
		const std::lock_guard<std::mutex> guard(lock);
		state.done = done;
	}

	void read()
	{
		QStringList files;
		qint64 total = 0;
		QDirIterator it(rootDir, QDir::Files | QDir::Hidden, recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
		while (it.hasNext() && !cancelled)
		{
			files << it.next();
			total += it.fileInfo().size();
		}
		Progress p;
		p.files = static_cast<int>(files.size());
		p.bytes = total;
		p.total = files.size();
		setState(p, worthReporting(total, files.size(), PROGRESS_REPORT_FILE_READING_MIN_COUNT));
		const QRegularExpression glob = parseLinesSimple(patterns.join(QLatin1Char('\n')));
		qint64 n = 0;
		for (const QString& f : files)
		{
			if (cancelled)
				return;
			setDone(n++);
			if (!glob.match(f).hasMatch())
				continue;
			QFile file(f);
			if (!QFileInfo(f).isFile())
				continue; // a pipe or a device
			if (!file.open(QIODevice::ReadOnly))
			{
				errors[f] = JNode::string(file.errorString());
				continue;
			}
			if (length + file.size() > MAX_COMBINED_LENGTH_TEXT_TO_PARSE * 4)
				length += file.size(); // too much however it is encoded
			else
			{
				QString text = decode(file.readAll());
				length += text.size();
				strings[f] = std::move(text);
			}
			if (length > MAX_COMBINED_LENGTH_TEXT_TO_PARSE)
			{
				tooMuch = true;
				return;
			}
		}
	}

	void parse()
	{
		length = 0;
		for (const auto& kv : strings)
			length += kv.second.size();
		Progress p;
		p.parsing = true;
		p.files = static_cast<int>(strings.size());
		p.bytes = p.total = length;
		setState(p, worthReporting(length, static_cast<qsizetype>(strings.size()), PROGRESS_REPORT_FILE_MIN_COUNT));
		qint64 done = 0;
		for (const auto& [name, text] : strings)
		{
			if (cancelled)
			{
				jsons.clear(); // as upstream: a cancelled search adds nothing
				return;
			}
			try
			{
				JsonParser one(parser.loggerLevel, true, true, false);
				jsons[name] = one.parse(text);
			}
			catch (const std::exception& ex)
			{
				errors[name] = JNode::string(QString::fromUtf8(ex.what()));
			}
			setDone(done += text.size());
		}
		strings.clear();
	}

	void run()
	{
		if (!rootDir.isEmpty())
			read();
		if (!cancelled && !tooMuch)
			parse();
	}
};

JsonGrepper::JsonGrepper(const JsonParser& parser, const QByteArray& userAgent, QObject* parent) : QObject(parent), _parser(parser), _userAgent(userAgent)
{
	_timer = new QTimer(this);
	_timer->setInterval(50);
	connect(_timer, &QTimer::timeout, this, [this] { poll(); });
}

JsonGrepper::~JsonGrepper()
{
	cancel();
	if (_thread)
	{
		_thread->wait();
		delete _thread;
	}
}

void JsonGrepper::start(std::shared_ptr<Work> work)
{
	_work = std::move(work);
	_thread = QThread::create([w = _work] { w->run(); });
	_thread->start();
	_timer->start();
}

void JsonGrepper::poll()
{
	if (!_thread)
		return;
	if (!_thread->isFinished())
	{
		Progress p;
		bool report;
		{
			const std::lock_guard<std::mutex> guard(_work->lock);
			p = _work->state;
			report = _work->report;
		}
		if (report && progress)
			progress(p);
		return;
	}
	_timer->stop();
	_thread->wait();
	delete _thread;
	_thread = nullptr;
	const std::shared_ptr<Work> w = std::move(_work);
	merge(*fnameJsons, w->jsons);
	merge(*exceptions, w->errors);
	_busy = false;
	if (finished)
		finished();
	if (w->tooMuch && tooMuchText)
		tooMuchText(w->length, MAX_COMBINED_LENGTH_TEXT_TO_PARSE);
}

void JsonGrepper::grep(const QString& rootDir, bool recursive, const QStringList& searchPatterns)
{
	if (_busy)
		return;
	_busy = true;
	auto w = std::make_shared<Work>(_parser);
	w->rootDir = rootDir;
	w->recursive = recursive;
	w->patterns = searchPatterns;
	start(w);
}

void JsonGrepper::getJsonFromApis(const QStringList& urls)
{
	if (_busy)
		return;
	_busy = true;
	if (!_net)
		_net = new QNetworkAccessManager(this);
	_work = std::make_shared<Work>(_parser);
	_pending = 1; // so that requests that fail at once do not end it early
	for (const QString& url : urls)
	{
		const QString name = url.trimmed();
		if (name.isEmpty())
			continue;
		const QUrl u(name, QUrl::StrictMode);
		// HttpClient does http and https only; QNetworkAccessManager would read local files too
		if (!u.isValid() || u.host().isEmpty() || (u.scheme() != QLatin1String("http") && u.scheme() != QLatin1String("https")))
		{
			_work->errors[name] = JNode::string(q("An invalid request URI was provided. The request URI must be an absolute http or https URI."));
			continue;
		}
		QNetworkRequest request(u);
		request.setRawHeader("Accept", "application/json");
		request.setHeader(QNetworkRequest::UserAgentHeader, _userAgent);
		request.setTransferTimeout(API_RESPONSE_TIMEOUT_MS);
		QNetworkReply* reply = _net->get(request);
		_pending++;
		connect(reply, &QNetworkReply::downloadProgress, this, [reply](qint64 got, qint64 total) {
			if (std::max(got, total) > MAX_LENGTH_SINGLE_API_RESPONSE)
			{
				reply->setProperty("tooLarge", std::max(got, total));
				reply->abort();
			}
		});
		connect(reply, &QNetworkReply::finished, this, [this, reply, name] {
			reply->deleteLater();
			if (reply->property("tooLarge").isValid())
				_work->errors[name] = JNode::string(q("Response too large: %1 bytes, the most is %2").arg(reply->property("tooLarge").toLongLong()).arg(MAX_LENGTH_SINGLE_API_RESPONSE));
			else if (reply->error() != QNetworkReply::NoError)
				_work->errors[name] = JNode::string(reply->errorString());
			else
				_work->strings[name] = decode(reply->readAll());
			requestDone();
		});
	}
	requestDone();
}

void JsonGrepper::requestDone()
{
	if (--_pending == 0)
		start(_work);
}

void JsonGrepper::cancel()
{
	if (_work)
		_work->cancelled = true;
	if (_net)
	{
		const auto replies = _net->findChildren<QNetworkReply*>();
		for (QNetworkReply* r : replies)
			if (r->isRunning())
				r->abort();
	}
}

void JsonGrepper::reset()
{
	fnameJsons->obj.clear();
	exceptions->obj.clear();
}
} // namespace jt
