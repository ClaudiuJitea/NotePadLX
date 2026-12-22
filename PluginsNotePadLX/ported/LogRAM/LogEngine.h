// LogRAM for NotePadLX: a log in memory with its line index, and the search in it. MIT license, like the original.
#pragma once

#include <QByteArray>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace logram
{
enum class Encoding { Utf8, Gbk };
inline QString encodingName(Encoding e) { return e == Encoding::Gbk ? QStringLiteral("Gbk") : QStringLiteral("Utf8"); }

// bytes of a line -> text, without the end of line (and without the BOM on the first line)
QString decodeLine(const char* s, size_t n, Encoding e, bool firstLine);

struct Query
{
	QString pattern;
	QStringList includes; // any of them
	QStringList excludes; // none of them
	bool regex = false;
	bool caseSensitive = false;
	bool advanced() const { return !includes.isEmpty() || !excludes.isEmpty(); }
};

// the search box: "in(a,b);notin(c)" with \ before , ; ( ) and \ in a term
bool parseAdvanced(const QString& text, QStringList& includes, QStringList& excludes);
QString formatAdvanced(const QStringList& includes, const QStringList& excludes);
Query makeQuery(const QString& text, bool regex, bool caseSensitive);

using Progress = std::function<void(quint64 done, quint64 total)>;
struct Cancelled {};

class LocalLog
{
public:
	LocalLog(QString path, Encoding e) : _path(std::move(path)), _encoding(e) {}
	~LocalLog();
	LocalLog(const LocalLog&) = delete;
	LocalLog& operator=(const LocalLog&) = delete;

	// on a worker thread; throws QString (a message) or Cancelled
	void open(const std::atomic_bool& cancel, const Progress& progress);

	// What was appended to the file since: read on a worker thread, added on the thread that shows the log.
	struct Append
	{
		bool truncated = false;
		quint64 oldLineCount = 0;
		quint64 from = 0;
		std::vector<char> bytes;
	};
	Append readAppended(const std::atomic_bool& cancel) const;
	void commit(const Append& a);

	const QString& path() const { return _path; }
	Encoding encoding() const { return _encoding; }
	quint64 size() const { return _size; }
	quint64 lineCount() const { return _starts.size(); }
	quint64 memory() const { return _capacity + _starts.capacity() * sizeof(quint64); }

	// index from 0; maxBytes > 0 cuts a very long line
	QString line(quint64 index, size_t maxBytes = 0) const;

	using Batch = std::function<void(std::vector<quint64>&&)>; // indexes from 0, in order, never at the same time
	// several threads; throws Cancelled, or QString for a wrong regular expression
	void search(const Query& q, quint64 firstLine, const std::atomic_bool& cancel, const Batch& onBatch, const Progress& progress) const;

	// which of these lines have the text (the find in the results)
	std::vector<int> findIn(const std::vector<quint64>& lines, const QString& text, bool caseSensitive) const;

private:
	friend struct Matcher;
	void reserve(quint64 bytes);
	void index(quint64 from, quint64 to);

	QString _path;
	Encoding _encoding;
	char* _data = nullptr;
	quint64 _size = 0;
	quint64 _capacity = 0;
	std::vector<quint64> _starts;
};

quint64 availableMemory(); // MemAvailable
}
