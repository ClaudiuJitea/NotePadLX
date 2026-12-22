// Small helpers of the CalcStudio port. GPL v3, see CalcStudioEPM.cpp.

#include "Base.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>

#include <algorithm>
#include <array>

#include <zlib.h>

namespace calc
{

QString lf(QString s) { return s.replace(QLatin1String("\r\n"), QLatin1String("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n')); }
QString oneLine(const QString& s) { return lf(s).replace(QLatin1Char('\n'), QLatin1Char(' ')); }

QString trimEnd(QString s)
{
	qsizetype n = s.size();
	while (n > 0 && s.at(n - 1).isSpace())
		--n;
	s.truncate(n);
	return s;
}

QString trimEndOf(QString s, const char* chars)
{
	const QLatin1String set(chars);
	qsizetype n = s.size();
	while (n > 0 && set.contains(s.at(n - 1)))
		--n;
	s.truncate(n);
	return s;
}

bool containsCi(const QStringList& list, const QString& s) { return list.contains(s, Qt::CaseInsensitive); }
QStringList distinctCi(const QStringList& list) { return CiSet(list).items(); }

QStringList sortedCi(QStringList list)
{
	std::stable_sort(list.begin(), list.end(), [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
	return list;
}

QString bullets(const QStringList& items, int max, const char* more)
{
	QString out = QStringLiteral("  • ") + items.mid(0, max).join(QStringLiteral("\n  • "));
	if (items.size() > max)
		out += more ? qs(more) : QStringLiteral("\n  … and %1 more").arg(items.size() - max);
	return out;
}

QRegularExpression rx(const QString& pattern, QRegularExpression::PatternOptions options)
{
	return QRegularExpression(pattern, options | QRegularExpression::UseUnicodePropertiesOption);
}

// ---- files

QString readText(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return {};
	QByteArray b = f.readAll();
	if (b.startsWith("\xEF\xBB\xBF"))
		b.remove(0, 3);
	return b.isEmpty() ? QStringLiteral("") : QString::fromUtf8(b);
}

QString readTextOrThrow(const QString& path)
{
	const QString t = readText(path);
	if (t.isNull())
		throw EpmException(QStringLiteral("Could not read the file '%1'.").arg(path));
	return t;
}

void writeText(const QString& path, const QString& text) { writeBytes(path, text.toUtf8()); }

void writeBytes(const QString& path, const QByteArray& bytes)
{
	setReadOnly(path, false);
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(bytes) != bytes.size() || !f.flush())
		throw EpmException(QStringLiteral("Could not write the file '%1': %2").arg(path, f.errorString()));
}

void makeDir(const QString& path)
{
	if (!QDir().mkpath(path))
		throw EpmException(QStringLiteral("Could not create the folder '%1'.").arg(path));
}

void copyFile(const QString& from, const QString& to)
{
	if (QFileInfo::exists(to) && !QFile::remove(to))
		throw EpmException(QStringLiteral("Could not replace the file '%1'.").arg(to));
	QFile f(from);
	if (!f.copy(to))
		throw EpmException(QStringLiteral("Could not copy '%1' to '%2': %3").arg(from, to, f.errorString()));
}

QJsonDocument readJson(const QString& path)
{
	const QString t = readText(path);
	return t.isEmpty() ? QJsonDocument() : QJsonDocument::fromJson(t.toUtf8());
}

void writeJson(const QString& path, const QJsonDocument& json, bool compact)
{
	makeDir(dirOf(path));
	writeBytes(path, json.toJson(compact ? QJsonDocument::Compact : QJsonDocument::Indented));
}

QString join(const QString& a, const QString& b)
{
	if (a.isEmpty())
		return b;
	return a.endsWith(QLatin1Char('/')) ? a + b : a + QLatin1Char('/') + b;
}

QString dirOf(const QString& path)
{
	const qsizetype i = path.lastIndexOf(QLatin1Char('/'));
	return i < 0 ? QString() : i == 0 ? QStringLiteral("/") : path.left(i);
}
QString nameOf(const QString& path) { return path.mid(path.lastIndexOf(QLatin1Char('/')) + 1); }
QString stemOf(const QString& path)
{
	const QString n = nameOf(path);
	const qsizetype dot = n.lastIndexOf(QLatin1Char('.'));
	return dot < 0 ? n : n.left(dot);
}
QString extOf(const QString& path)
{
	const QString n = nameOf(path);
	const qsizetype dot = n.lastIndexOf(QLatin1Char('.'));
	return dot < 0 ? QStringLiteral("") : n.mid(dot);
}

QStringList filesUnder(const QString& dir, bool recursive, const QString& name)
{
	QStringList out;
	QDirIterator it(dir, name.isEmpty() ? QStringList() : QStringList { name }, QDir::Files | QDir::Hidden | QDir::System,
		recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
	while (it.hasNext())
		out.append(it.next());
	out.sort();
	return out;
}

QStringList foldersIn(const QString& dir)
{
	QStringList out;
	for (const QString& n : QDir(dir).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name))
		out.append(join(dir, n));
	return out;
}

bool isFile(const QString& path) { return !path.isEmpty() && QFileInfo(path).isFile(); }
bool isDir(const QString& path) { return !path.isEmpty() && QFileInfo(path).isDir(); }

static constexpr QFileDevice::Permissions writeBits = QFileDevice::WriteOwner | QFileDevice::WriteUser | QFileDevice::WriteGroup | QFileDevice::WriteOther;

bool isReadOnly(const QString& path)
{
	return QFileInfo::exists(path) && !(QFile::permissions(path) & QFileDevice::WriteOwner);
}

bool setReadOnly(const QString& path, bool readOnly)
{
	if (!QFileInfo::exists(path) || isReadOnly(path) == readOnly)
		return false;
	const QFileDevice::Permissions p = QFile::permissions(path);
	return QFile::setPermissions(path, readOnly ? p & ~writeBits : p | QFileDevice::WriteOwner | QFileDevice::WriteUser);
}

// ---- crypto

QByteArray randomBytes(int n)
{
	QByteArray b(n, Qt::Uninitialized);
	for (char& c : b)
		c = char(QRandomGenerator::system()->bounded(256));
	return b;
}

QByteArray hmacSha256(const QByteArray& key, const QByteArray& data)
{
	return QMessageAuthenticationCode::hash(data, key, QCryptographicHash::Sha256);
}

bool fixedEquals(const QByteArray& a, const QByteArray& b)
{
	if (a.size() != b.size())
		return false;
	int diff = 0;
	for (qsizetype i = 0; i < a.size(); ++i)
		diff |= a[i] ^ b[i];
	return diff == 0;
}

namespace
{

using Block = std::array<quint8, 16>;

quint8 mul(quint8 a, quint8 b)
{
	quint8 r = 0;
	for (; b; b >>= 1)
	{
		if (b & 1)
			r ^= a;
		a = quint8((a << 1) ^ ((a & 0x80) ? 0x1b : 0));
	}
	return r;
}

struct Boxes
{
	quint8 s[256], inv[256];
	Boxes()
	{
		quint8 p = 1, q = 1;
		do // the s-box from the inverses in GF(2^8)
		{
			p = quint8(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));
			q ^= quint8(q << 1);
			q ^= quint8(q << 2);
			q ^= quint8(q << 4);
			if (q & 0x80)
				q ^= 0x09;
			const auto rot = [q](int n) { return quint8((q << n) | (q >> (8 - n))); };
			s[p] = quint8(q ^ rot(1) ^ rot(2) ^ rot(3) ^ rot(4) ^ 0x63);
		} while (p != 1);
		s[0] = 0x63;
		for (int i = 0; i < 256; ++i)
			inv[s[i]] = quint8(i);
	}
};

const Boxes& boxes()
{
	static const Boxes b;
	return b;
}

struct Aes256
{
	std::array<Block, 15> round;

	explicit Aes256(const QByteArray& key)
	{
		quint8 w[240];
		std::copy_n(reinterpret_cast<const quint8*>(key.constData()), 32, w);
		quint8 rcon = 1;
		for (int i = 32; i < 240; i += 4)
		{
			quint8 t[4] = { w[i - 4], w[i - 3], w[i - 2], w[i - 1] };
			if (i % 32 == 0)
			{
				const quint8 first = t[0];
				t[0] = boxes().s[t[1]] ^ rcon;
				t[1] = boxes().s[t[2]];
				t[2] = boxes().s[t[3]];
				t[3] = boxes().s[first];
				rcon = mul(rcon, 2);
			}
			else if (i % 32 == 16)
				for (quint8& b : t)
					b = boxes().s[b];
			for (int k = 0; k < 4; ++k)
				w[i + k] = w[i + k - 32] ^ t[k];
		}
		for (int r = 0; r < 15; ++r)
			std::copy_n(w + r * 16, 16, round[r].begin());
	}
	void addKey(Block& b, int r) const
	{
		for (int i = 0; i < 16; ++i)
			b[i] ^= round[r][i];
	}
	void encrypt(Block& b) const
	{
		addKey(b, 0);
		for (int r = 1; r < 15; ++r)
		{
			Block t;
			for (int c = 0; c < 4; ++c)
				for (int row = 0; row < 4; ++row)
					t[c * 4 + row] = boxes().s[b[((c + row) % 4) * 4 + row]];
			if (r < 14)
				for (int c = 0; c < 4; ++c)
				{
					const quint8 a0 = t[c * 4], a1 = t[c * 4 + 1], a2 = t[c * 4 + 2], a3 = t[c * 4 + 3];
					t[c * 4] = mul(a0, 2) ^ mul(a1, 3) ^ a2 ^ a3;
					t[c * 4 + 1] = a0 ^ mul(a1, 2) ^ mul(a2, 3) ^ a3;
					t[c * 4 + 2] = a0 ^ a1 ^ mul(a2, 2) ^ mul(a3, 3);
					t[c * 4 + 3] = mul(a0, 3) ^ a1 ^ a2 ^ mul(a3, 2);
				}
			b = t;
			addKey(b, r);
		}
	}
	void decrypt(Block& b) const
	{
		for (int r = 14; r > 0; --r)
		{
			addKey(b, r);
			if (r < 14)
				for (int c = 0; c < 4; ++c)
				{
					const quint8 a0 = b[c * 4], a1 = b[c * 4 + 1], a2 = b[c * 4 + 2], a3 = b[c * 4 + 3];
					b[c * 4] = mul(a0, 14) ^ mul(a1, 11) ^ mul(a2, 13) ^ mul(a3, 9);
					b[c * 4 + 1] = mul(a0, 9) ^ mul(a1, 14) ^ mul(a2, 11) ^ mul(a3, 13);
					b[c * 4 + 2] = mul(a0, 13) ^ mul(a1, 9) ^ mul(a2, 14) ^ mul(a3, 11);
					b[c * 4 + 3] = mul(a0, 11) ^ mul(a1, 13) ^ mul(a2, 9) ^ mul(a3, 14);
				}
			Block t;
			for (int c = 0; c < 4; ++c)
				for (int row = 0; row < 4; ++row)
					t[((c + row) % 4) * 4 + row] = boxes().inv[b[c * 4 + row]];
			b = t;
		}
		addKey(b, 0);
	}
};

} // namespace

QByteArray aesCbc(const QByteArray& key, const QByteArray& iv, const QByteArray& data, bool encrypt)
{
	if (key.size() != 32 || iv.size() != 16 || (!encrypt && (data.isEmpty() || data.size() % 16)))
		return {};
	const Aes256 aes(key);
	QByteArray in = data;
	if (encrypt)
	{
		const int pad = 16 - int(in.size() % 16);
		in.append(QByteArray(pad, char(pad)));
	}
	QByteArray out(in.size(), Qt::Uninitialized);
	Block previous;
	std::copy_n(reinterpret_cast<const quint8*>(iv.constData()), 16, previous.begin());
	for (qsizetype i = 0; i < in.size(); i += 16)
	{
		Block b;
		std::copy_n(reinterpret_cast<const quint8*>(in.constData()) + i, 16, b.begin());
		const Block cipher = b;
		if (encrypt)
		{
			for (int k = 0; k < 16; ++k)
				b[k] ^= previous[k];
			aes.encrypt(b);
			previous = b;
		}
		else
		{
			aes.decrypt(b);
			for (int k = 0; k < 16; ++k)
				b[k] ^= previous[k];
			previous = cipher;
		}
		std::copy_n(b.begin(), 16, reinterpret_cast<quint8*>(out.data()) + i);
	}
	if (!encrypt)
	{
		const int pad = quint8(out.back());
		if (pad < 1 || pad > 16 || !out.endsWith(QByteArray(pad, char(pad))))
			return {};
		out.chop(pad);
		if (out.isNull())
			out = QByteArray("");
	}
	return out;
}

// ---- zip

namespace
{

void put16(QByteArray& b, quint32 v) { b.append(char(v)).append(char(v >> 8)); }
void put32(QByteArray& b, quint32 v) { put16(b, v & 0xffff); put16(b, v >> 16); }
quint32 get16(const QByteArray& b, qsizetype at) { return quint8(b[at]) | quint32(quint8(b[at + 1])) << 8; }
quint32 get32(const QByteArray& b, qsizetype at) { return get16(b, at) | get16(b, at + 2) << 16; }

QByteArray deflated(const QByteArray& in)
{
	z_stream z {};
	if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
		throw EpmException(QStringLiteral("Could not compress the package."));
	QByteArray out(qsizetype(deflateBound(&z, uLong(in.size()))), Qt::Uninitialized);
	z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
	z.avail_in = uInt(in.size());
	z.next_out = reinterpret_cast<Bytef*>(out.data());
	z.avail_out = uInt(out.size());
	const int r = deflate(&z, Z_FINISH);
	out.truncate(qsizetype(z.total_out));
	deflateEnd(&z);
	if (r != Z_STREAM_END)
		throw EpmException(QStringLiteral("Could not compress the package."));
	return out;
}

QByteArray inflated(const QByteArray& zip, qsizetype at, qsizetype packed, qsizetype size)
{
	z_stream z {};
	if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
		throw EpmException(QStringLiteral("Could not read the zip file."));
	QByteArray out(size + 1, Qt::Uninitialized);
	z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(zip.constData() + at));
	z.avail_in = uInt(packed);
	z.next_out = reinterpret_cast<Bytef*>(out.data());
	z.avail_out = uInt(out.size());
	const int r = inflate(&z, Z_FINISH);
	const bool ok = r == Z_STREAM_END && qsizetype(z.total_out) == size;
	inflateEnd(&z);
	if (!ok)
		throw EpmException(QStringLiteral("The zip file is damaged."));
	out.truncate(size);
	return out;
}

} // namespace

QByteArray zipBytes(const QList<std::pair<QString, QByteArray>>& entries)
{
	const QDateTime now = QDateTime::currentDateTime();
	const quint32 time = quint32(now.time().hour() << 11 | now.time().minute() << 5 | now.time().second() / 2);
	const quint32 date = quint32((now.date().year() - 1980) << 9 | now.date().month() << 5 | now.date().day());
	QByteArray out, directory;
	for (const auto& [name, data] : entries)
	{
		const QByteArray n = name.toUtf8(), packed = deflated(data);
		QByteArray common;
		put16(common, 20);
		put16(common, 0x0800); // UTF-8 names
		put16(common, 8);
		put16(common, time);
		put16(common, date);
		put32(common, quint32(crc32(0, reinterpret_cast<const Bytef*>(data.constData()), uInt(data.size()))));
		put32(common, quint32(packed.size()));
		put32(common, quint32(data.size()));
		put16(common, quint32(n.size()));
		put16(common, 0);
		put32(directory, 0x02014b50);
		put16(directory, 20);
		directory += common;
		put16(directory, 0);
		put16(directory, 0);
		put16(directory, 0);
		put32(directory, 0);
		put32(directory, quint32(out.size()));
		directory += n;
		put32(out, 0x04034b50);
		out += common + n + packed;
	}
	const quint32 at = quint32(out.size());
	out += directory;
	put32(out, 0x06054b50);
	put32(out, 0);
	put16(out, quint32(entries.size()));
	put16(out, quint32(entries.size()));
	put32(out, quint32(directory.size()));
	put32(out, at);
	put16(out, 0);
	return out;
}

QList<std::pair<QString, QByteArray>> unzip(const QByteArray& zip)
{
	const auto damaged = [] { return EpmException(QStringLiteral("The zip file is damaged.")); };
	qsizetype end = zip.lastIndexOf(QByteArray("PK\x05\x06", 4));
	if (end < 0 || end + 22 > zip.size())
		throw damaged();
	const int count = int(get16(zip, end + 10));
	qsizetype at = get32(zip, end + 16);
	QList<std::pair<QString, QByteArray>> out;
	for (int i = 0; i < count; ++i)
	{
		if (at + 46 > zip.size() || get32(zip, at) != 0x02014b50)
			throw damaged();
		const quint32 flags = get16(zip, at + 8), method = get16(zip, at + 10), crc = get32(zip, at + 16), packed = get32(zip, at + 20), size = get32(zip, at + 24);
		const quint32 nameLen = get16(zip, at + 28), extra = get16(zip, at + 30), comment = get16(zip, at + 32);
		const qsizetype local = get32(zip, at + 42);
		if (at + 46 + nameLen > zip.size() || local + 30 > zip.size())
			throw damaged();
		const QString name = QString::fromUtf8(zip.mid(at + 46, nameLen));
		const qsizetype data = local + 30 + get16(zip, local + 26) + get16(zip, local + 28);
		if (flags & 1)
			throw EpmException(QStringLiteral("The zip file is encrypted."));
		if (data + qsizetype(packed) > zip.size() || size > 1u << 30 || (method != 0 && method != 8) || (method == 0 && packed != size))
			throw damaged();
		const QByteArray content = method == 0 ? zip.mid(data, size) : inflated(zip, data, packed, size);
		if (quint32(crc32(0, reinterpret_cast<const Bytef*>(content.constData()), uInt(content.size()))) != crc)
			throw damaged();
		out.append({ name, content });
		at += 46 + nameLen + extra + comment;
	}
	return out;
}

void unzipTo(const QString& zipFile, const QString& dir)
{
	QFile f(zipFile);
	if (!f.open(QIODevice::ReadOnly))
		throw EpmException(QStringLiteral("Could not open '%1': %2").arg(zipFile, f.errorString()));
	const QString root = QDir::cleanPath(QDir(dir).absolutePath());
	for (const auto& [entry, data] : unzip(f.readAll()))
	{
		QString name = entry;
		name.replace(QLatin1Char('\\'), QLatin1Char('/'));
		const QString target = QDir::cleanPath(join(root, name));
		if (name.startsWith(QLatin1Char('/')) || !(target + QLatin1Char('/')).startsWith(root + QLatin1Char('/')))
			throw EpmException(QStringLiteral("The zip file has an entry outside its folder ('%1').").arg(entry));
		if (name.endsWith(QLatin1Char('/')))
		{
			makeDir(target);
			continue;
		}
		makeDir(dirOf(target));
		writeBytes(target, data);
	}
}

} // namespace calc
