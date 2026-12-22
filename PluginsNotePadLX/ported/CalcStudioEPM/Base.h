// Small helpers of the CalcStudio port. GPL v3, see CalcStudioEPM.cpp.

#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <utility>

#include "CsXml.h"

namespace calc
{

using Log = std::function<void(const QString&)>;
using Kv = std::pair<QString, QString>;
using Kvs = QList<Kv>;

inline QString qs(const char* utf8) { return QString::fromUtf8(utf8); }
inline bool same(const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) == 0; }
inline bool blank(const QString& s) { return s.trimmed().isEmpty(); }
inline void say(const Log& log, const QString& m) { if (log) log(m); }
QString lf(QString s);                          // every end of line as \n
QString oneLine(const QString& s);
QString trimEnd(QString s);
QString trimEndOf(QString s, const char* chars);
bool containsCi(const QStringList& list, const QString& s);
QStringList distinctCi(const QStringList& list);
QStringList sortedCi(QStringList list);
QString bullets(const QStringList& items, int max, const char* more = nullptr); // "  • a\n  • b"

// .NET's \w and \b know Unicode letters
QRegularExpression rx(const QString& pattern, QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption);
inline QRegularExpression rx(const char* pattern, QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption)
{
	return rx(QString::fromUtf8(pattern), options);
}

// a dictionary with StringComparer.OrdinalIgnoreCase that keeps the order of insertion
template <class V> class CiMap
{
public:
	using Item = std::pair<QString, V>;
	bool contains(const QString& key) const { return _index.contains(key.toLower()); }
	V* find(const QString& key)
	{
		const auto it = _index.constFind(key.toLower());
		return it == _index.cend() ? nullptr : &_items[*it].second;
	}
	const V* find(const QString& key) const { return const_cast<CiMap*>(this)->find(key); }
	V value(const QString& key, const V& def = V()) const
	{
		const V* v = find(key);
		return v ? *v : def;
	}
	V& operator[](const QString& key)
	{
		if (V* v = find(key))
			return *v;
		_index.insert(key.toLower(), _items.size());
		_items.append({ key, V() });
		return _items.last().second;
	}
	bool remove(const QString& key)
	{
		const auto it = _index.constFind(key.toLower());
		if (it == _index.cend())
			return false;
		_items.removeAt(*it);
		_index.clear();
		for (qsizetype i = 0; i < _items.size(); ++i)
			_index.insert(_items[i].first.toLower(), i);
		return true;
	}
	QStringList keys() const
	{
		QStringList k;
		for (const Item& i : _items)
			k.append(i.first);
		return k;
	}
	qsizetype size() const { return _items.size(); }
	bool isEmpty() const { return _items.isEmpty(); }
	void clear() { _items.clear(); _index.clear(); }
	auto begin() const { return _items.cbegin(); }
	auto end() const { return _items.cend(); }
	QList<Item>& items() { return _items; }

private:
	QList<Item> _items;
	QHash<QString, qsizetype> _index;
};

class CiSet
{
public:
	CiSet() = default;
	explicit CiSet(const QStringList& list) { for (const QString& s : list) add(s); }
	bool add(const QString& s) // true when it wasn't there
	{
		const QString k = s.toLower();
		if (_keys.contains(k))
			return false;
		_keys.insert(k);
		_items.append(s);
		return true;
	}
	bool contains(const QString& s) const { return _keys.contains(s.toLower()); }
	bool remove(const QString& s)
	{
		if (!_keys.remove(s.toLower()))
			return false;
		_items.removeIf([&](const QString& i) { return same(i, s); });
		return true;
	}
	const QStringList& items() const { return _items; }
	qsizetype size() const { return _items.size(); }
	bool isEmpty() const { return _items.isEmpty(); }

private:
	QSet<QString> _keys;
	QStringList _items;
};

// files; the write functions throw EpmException, a read of a missing file gives null
QString readText(const QString& path);          // UTF-8, without a byte order mark
QString readTextOrThrow(const QString& path);
void writeText(const QString& path, const QString& text);
void writeBytes(const QString& path, const QByteArray& bytes);
void makeDir(const QString& path);
void copyFile(const QString& from, const QString& to); // over an existing one
QJsonDocument readJson(const QString& path);
void writeJson(const QString& path, const QJsonDocument& json, bool compact = false);
QString join(const QString& a, const QString& b);
inline QString join(const QString& a, const QString& b, const QString& c) { return join(join(a, b), c); }
QString dirOf(const QString& path);
QString nameOf(const QString& path);
QString stemOf(const QString& path);            // without the last extension
QString extOf(const QString& path);             // with its dot
QStringList filesUnder(const QString& dir, bool recursive = true, const QString& name = {}); // hidden ones included
QStringList foldersIn(const QString& dir);
bool isFile(const QString& path);
bool isDir(const QString& path);
bool isReadOnly(const QString& path);
bool setReadOnly(const QString& path, bool readOnly); // true when it changed

// crypto for saved passwords and exported connections
QByteArray randomBytes(int n);
QByteArray hmacSha256(const QByteArray& key, const QByteArray& data);
QByteArray aesCbc(const QByteArray& key, const QByteArray& iv, const QByteArray& data, bool encrypt); // AES-256, PKCS#7; null on bad padding
bool fixedEquals(const QByteArray& a, const QByteArray& b);

// zip files
QByteArray zipBytes(const QList<std::pair<QString, QByteArray>>& entries);
QList<std::pair<QString, QByteArray>> unzip(const QByteArray& zip); // throws EpmException; folders have a name ending with '/'
void unzipTo(const QString& zipFile, const QString& dir);           // refuses entries that lead outside dir

} // namespace calc
