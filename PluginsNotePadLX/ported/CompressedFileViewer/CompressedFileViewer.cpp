// NotePadLX rewrite of CompressedFileViewer 5.1.1 by Pascal Krenckel (C#, Apache-2.0).
//
// Compressed files opened and saved as text: a file with a known suffix (.gz/.gzip, .bz2/.bzip2, .zst, .xz, .br)
// decompressed when it is opened, and compressed again when it is saved; optionally any file tried with every active
// algorithm; "Toggle Compression" (or an algorithm's own item) to compress a file on its next saves or to stop; Compress
// and Decompress to turn the document's own content into compressed bytes and back; the algorithm and the encoding in
// the status bar; the algorithms' order, suffixes and levels in the settings.
//
// NPLX: a rewrite in Qt of upstream's Plugin, FileHelper, CompressionHelper, FileTracker, Preferences and windows.
// The algorithms through zlib, and libbz2, liblzma, libzstd and libbrotli loaded at run time (an algorithm without its
// library is unsupported, as upstream's IsSupported). Saving: NotePadLX saves the document, then the plugin writes the
// file again compressed and puts its modification time back, so that NotePadLX does not see a change from outside
// (upstream: the document replaced by the compressed bytes before the save, and the change undone after it). A file
// decompressed when opened is compressed from the document's text in the encoding found inside it (by its BOM);
// another file (compression turned on) from the bytes NotePadLX wrote. NotePadLX opens binary data as Windows-1252
// and cannot change a file's encoding without reloading it, so its Encoding menu is not changed (upstream: set to
// the encoding found inside); the status bar shows the algorithm and the encoding found inside. All the algorithms enabled by
// default (upstream: none, enabled in the settings). XZ: CRC64 by default (upstream: no check), no multithreading.
// The settings in upstream's CompressedFileViewer.config (JSON).

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QStringDecoder>
#include <QTableWidget>
#include <QTime>
#include <QVBoxLayout>

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <brotli/decode.h>
#include <brotli/encode.h>
#include <bzlib.h>
#include <lzma.h>
#include <zlib.h>
#include <zstd.h>

#include <memory>
#include <string>

#include "NplxPluginKit.h"

using nplx::host;

namespace
{
QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

QStringList g_log;
void log(const QString& text)
{
	g_log << QTime::currentTime().toString(QStringLiteral("HH:mm:ss ")) + text;
	if (g_log.size() > 2000)
		g_log.removeFirst();
}

void* openLib(std::initializer_list<const char*> names)
{
	for (const char* n : names)
		if (void* h = dlopen(n, RTLD_NOW | RTLD_LOCAL))
			return h;
	return nullptr;
}

#define NPLX_SYM(lib, name) decltype(&::name) name = lib ? reinterpret_cast<decltype(&::name)>(dlsym(lib, #name)) : nullptr

// ---------------------------------------------------------------------------------------------------- the algorithms

constexpr int kChunk = 256 * 1024;

struct Settings
{
	QString name;
	QStringList extensions;
	bool enabled = true; // NPLX: upstream false
	bool active = true;
	int sortOrder = INT_MAX;
	int level = 9;
	int bufferSize = 0;
	// xz
	QString check = QStringLiteral("crc64");
	bool extreme = false;
	// brotli
	QString brotliLevel = QStringLiteral("optimal");
};

bool gzipDecompress(const QByteArray& in, QByteArray& out)
{
	z_stream z{};
	if (inflateInit2(&z, 15 + 16) != Z_OK)
		return false;
	z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
	z.avail_in = static_cast<uInt>(in.size());
	std::unique_ptr<char[]> buf(new char[kChunk]);
	bool ok = false;
	for (;;)
	{
		z.next_out = reinterpret_cast<Bytef*>(buf.get());
		z.avail_out = kChunk;
		const int r = inflate(&z, Z_NO_FLUSH);
		out.append(buf.get(), kChunk - static_cast<int>(z.avail_out));
		if (r == Z_STREAM_END)
		{
			ok = true;
			if (z.avail_in == 0)
				break;
			inflateReset(&z); // the next member of a multi-member file
			ok = false;
			continue;
		}
		if (r != Z_OK || (z.avail_in == 0 && z.avail_out != 0))
			break;
	}
	inflateEnd(&z);
	return ok;
}

bool gzipCompress(const QByteArray& in, QByteArray& out, const Settings& s)
{
	z_stream z{};
	if (deflateInit2(&z, std::clamp(s.level, 0, 9), Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
		return false;
	out.resize(static_cast<qsizetype>(deflateBound(&z, static_cast<uLong>(in.size()))));
	z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
	z.avail_in = static_cast<uInt>(in.size());
	z.next_out = reinterpret_cast<Bytef*>(out.data());
	z.avail_out = static_cast<uInt>(out.size());
	const int r = deflate(&z, Z_FINISH);
	out.resize(static_cast<qsizetype>(z.total_out));
	deflateEnd(&z);
	return r == Z_STREAM_END;
}

struct Bz2
{
	void* lib = openLib({ "libbz2.so.1", "libbz2.so.1.0", "libbz2.so" });
	NPLX_SYM(lib, BZ2_bzCompressInit);
	NPLX_SYM(lib, BZ2_bzCompress);
	NPLX_SYM(lib, BZ2_bzCompressEnd);
	NPLX_SYM(lib, BZ2_bzDecompressInit);
	NPLX_SYM(lib, BZ2_bzDecompress);
	NPLX_SYM(lib, BZ2_bzDecompressEnd);
	bool ok() const { return BZ2_bzCompressInit && BZ2_bzDecompressEnd; }

	bool decompress(const QByteArray& in, QByteArray& out) const
	{
		qsizetype pos = 0;
		std::unique_ptr<char[]> buf(new char[kChunk]);
		while (pos < in.size())
		{
			bz_stream s{};
			if (BZ2_bzDecompressInit(&s, 0, 0) != BZ_OK)
				return false;
			s.next_in = const_cast<char*>(in.constData()) + pos;
			s.avail_in = static_cast<unsigned>(in.size() - pos);
			bool end = false;
			for (;;)
			{
				s.next_out = buf.get();
				s.avail_out = kChunk;
				const int r = BZ2_bzDecompress(&s);
				out.append(buf.get(), kChunk - static_cast<int>(s.avail_out));
				if (r == BZ_STREAM_END)
				{
					end = true;
					break;
				}
				if (r != BZ_OK || (s.avail_in == 0 && s.avail_out != 0))
					break;
			}
			pos = in.size() - s.avail_in;
			BZ2_bzDecompressEnd(&s);
			if (!end)
				return false;
		}
		return true;
	}

	bool compress(const QByteArray& in, QByteArray& out, const Settings& st) const
	{
		bz_stream s{};
		if (BZ2_bzCompressInit(&s, std::clamp(st.level, 1, 9), 0, 0) != BZ_OK)
			return false;
		s.next_in = const_cast<char*>(in.constData());
		s.avail_in = static_cast<unsigned>(in.size());
		std::unique_ptr<char[]> buf(new char[kChunk]);
		int r;
		do
		{
			s.next_out = buf.get();
			s.avail_out = kChunk;
			r = BZ2_bzCompress(&s, BZ_FINISH);
			out.append(buf.get(), kChunk - static_cast<int>(s.avail_out));
		} while (r == BZ_FINISH_OK);
		BZ2_bzCompressEnd(&s);
		return r == BZ_STREAM_END;
	}
};

struct Xz
{
	void* lib = openLib({ "liblzma.so.5", "liblzma.so" });
	NPLX_SYM(lib, lzma_stream_decoder);
	NPLX_SYM(lib, lzma_easy_encoder);
	NPLX_SYM(lib, lzma_code);
	NPLX_SYM(lib, lzma_end);
	bool ok() const { return lzma_stream_decoder && lzma_easy_encoder && lzma_code && lzma_end; }

	bool run(lzma_stream& s, const QByteArray& in, QByteArray& out) const
	{
		s.next_in = reinterpret_cast<const uint8_t*>(in.constData());
		s.avail_in = static_cast<size_t>(in.size());
		std::unique_ptr<uint8_t[]> buf(new uint8_t[kChunk]);
		lzma_ret r;
		do
		{
			s.next_out = buf.get();
			s.avail_out = kChunk;
			r = lzma_code(&s, LZMA_FINISH);
			out.append(reinterpret_cast<const char*>(buf.get()), kChunk - static_cast<qsizetype>(s.avail_out));
		} while (r == LZMA_OK);
		lzma_end(&s);
		return r == LZMA_STREAM_END;
	}

	bool decompress(const QByteArray& in, QByteArray& out) const
	{
		lzma_stream s = LZMA_STREAM_INIT;
		return lzma_stream_decoder(&s, UINT64_MAX, LZMA_CONCATENATED) == LZMA_OK && run(s, in, out);
	}

	bool compress(const QByteArray& in, QByteArray& out, const Settings& st) const
	{
		lzma_stream s = LZMA_STREAM_INIT;
		const lzma_check check = st.check == QLatin1String("none") ? LZMA_CHECK_NONE
			: st.check == QLatin1String("crc32")				  ? LZMA_CHECK_CRC32
			: st.check == QLatin1String("sha256")				  ? LZMA_CHECK_SHA256
																  : LZMA_CHECK_CRC64;
		const uint32_t preset = static_cast<uint32_t>(std::clamp(st.level, 0, 9)) | (st.extreme ? LZMA_PRESET_EXTREME : 0);
		return lzma_easy_encoder(&s, preset, check) == LZMA_OK && run(s, in, out);
	}
};

struct Zstd
{
	void* lib = openLib({ "libzstd.so.1", "libzstd.so" });
	NPLX_SYM(lib, ZSTD_createDStream);
	NPLX_SYM(lib, ZSTD_freeDStream);
	NPLX_SYM(lib, ZSTD_initDStream);
	NPLX_SYM(lib, ZSTD_decompressStream);
	NPLX_SYM(lib, ZSTD_isError);
	NPLX_SYM(lib, ZSTD_compressBound);
	NPLX_SYM(lib, ZSTD_compress);
	bool ok() const { return ZSTD_createDStream && ZSTD_decompressStream && ZSTD_compress && ZSTD_isError && ZSTD_compressBound; }

	bool decompress(const QByteArray& in, QByteArray& out) const
	{
		ZSTD_DStream* ds = ZSTD_createDStream();
		ZSTD_initDStream(ds);
		ZSTD_inBuffer ib{ in.constData(), static_cast<size_t>(in.size()), 0 };
		std::unique_ptr<char[]> buf(new char[kChunk]);
		size_t r = 1;
		bool ok = true;
		for (;;)
		{
			ZSTD_outBuffer ob{ buf.get(), kChunk, 0 };
			r = ZSTD_decompressStream(ds, &ob, &ib);
			if (ZSTD_isError(r))
			{
				ok = false;
				break;
			}
			out.append(buf.get(), static_cast<qsizetype>(ob.pos));
			if (ib.pos >= ib.size && ob.pos < ob.size)
				break;
		}
		ZSTD_freeDStream(ds);
		return ok && r == 0;
	}

	bool compress(const QByteArray& in, QByteArray& out, const Settings& st) const
	{
		out.resize(static_cast<qsizetype>(ZSTD_compressBound(static_cast<size_t>(in.size()))));
		const size_t n = ZSTD_compress(out.data(), static_cast<size_t>(out.size()), in.constData(), static_cast<size_t>(in.size()), std::clamp(st.level, 1, 22));
		if (ZSTD_isError(n))
			return false;
		out.resize(static_cast<qsizetype>(n));
		return true;
	}
};

struct Brotli
{
	void* dec = openLib({ "libbrotlidec.so.1", "libbrotlidec.so" });
	void* enc = openLib({ "libbrotlienc.so.1", "libbrotlienc.so" });
	NPLX_SYM(dec, BrotliDecoderCreateInstance);
	NPLX_SYM(dec, BrotliDecoderDecompressStream);
	NPLX_SYM(dec, BrotliDecoderDestroyInstance);
	NPLX_SYM(enc, BrotliEncoderMaxCompressedSize);
	NPLX_SYM(enc, BrotliEncoderCompress);
	bool ok() const { return BrotliDecoderCreateInstance && BrotliDecoderDecompressStream && BrotliDecoderDestroyInstance && BrotliEncoderCompress && BrotliEncoderMaxCompressedSize; }

	bool decompress(const QByteArray& in, QByteArray& out) const
	{
		BrotliDecoderState* st = BrotliDecoderCreateInstance(nullptr, nullptr, nullptr);
		size_t availIn = static_cast<size_t>(in.size());
		const uint8_t* nextIn = reinterpret_cast<const uint8_t*>(in.constData());
		std::unique_ptr<uint8_t[]> buf(new uint8_t[kChunk]);
		BrotliDecoderResult r;
		do
		{
			size_t availOut = kChunk;
			uint8_t* nextOut = buf.get();
			r = BrotliDecoderDecompressStream(st, &availIn, &nextIn, &availOut, &nextOut, nullptr);
			out.append(reinterpret_cast<const char*>(buf.get()), kChunk - static_cast<qsizetype>(availOut));
		} while (r == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT);
		BrotliDecoderDestroyInstance(st);
		return r == BROTLI_DECODER_RESULT_SUCCESS && availIn == 0;
	}

	bool compress(const QByteArray& in, QByteArray& out, const Settings& s) const
	{
		// upstream: .NET's CompressionLevel
		const int quality = s.brotliLevel == QLatin1String("fastest") ? 1 : s.brotliLevel == QLatin1String("noCompression") ? 0
			: s.brotliLevel == QLatin1String("smallestSize")																   ? 11
																															   : 4;
		size_t n = BrotliEncoderMaxCompressedSize(static_cast<size_t>(in.size()));
		if (n == 0)
			n = static_cast<size_t>(in.size()) + 1024;
		out.resize(static_cast<qsizetype>(n));
		if (!BrotliEncoderCompress(quality, BROTLI_DEFAULT_WINDOW, BROTLI_MODE_GENERIC, static_cast<size_t>(in.size()), reinterpret_cast<const uint8_t*>(in.constData()), &n,
				reinterpret_cast<uint8_t*>(out.data())))
			return false;
		out.resize(static_cast<qsizetype>(n));
		return true;
	}
};

Bz2& bz2() { static Bz2 b; return b; }
Xz& xz() { static Xz x; return x; }
Zstd& zstd() { static Zstd z; return z; }
Brotli& brotli() { static Brotli b; return b; }

bool supported(const QString& name)
{
	if (name == QLatin1String("bzip2")) return bz2().ok();
	if (name == QLatin1String("xz")) return xz().ok();
	if (name == QLatin1String("zstd")) return zstd().ok();
	if (name == QLatin1String("brotli")) return brotli().ok();
	return true;
}

bool decompress(const Settings& s, const QByteArray& in, QByteArray& out)
{
	out.clear();
	if (!supported(s.name))
		return false;
	if (s.name == QLatin1String("gzip")) return gzipDecompress(in, out);
	if (s.name == QLatin1String("bzip2")) return bz2().decompress(in, out);
	if (s.name == QLatin1String("xz")) return xz().decompress(in, out);
	if (s.name == QLatin1String("zstd")) return zstd().decompress(in, out);
	return brotli().decompress(in, out);
}

bool compress(const Settings& s, const QByteArray& in, QByteArray& out)
{
	out.clear();
	if (!supported(s.name))
		return false;
	if (s.name == QLatin1String("gzip")) return gzipCompress(in, out, s);
	if (s.name == QLatin1String("bzip2")) return bz2().compress(in, out, s);
	if (s.name == QLatin1String("xz")) return xz().compress(in, out, s);
	if (s.name == QLatin1String("zstd")) return zstd().compress(in, out, s);
	return brotli().compress(in, out, s);
}

// ------------------------------------------------------------------------------------------------------ preferences

// upstream's property order (the order of algorithms with the same SortOrder)
const char* const kNames[] = { "bzip2", "gzip", "zstd", "xz", "brotli" };
const char* const kJsonKeys[] = { "bZip2Settings", "gZipSettings", "zstdSettings", "xzSettings", "brotliSettings" };

struct Preferences
{
	bool decompressAll = false;
	bool updateStatusBar = true;
	QList<Settings> algorithms; // in kNames order

	static Preferences defaults()
	{
		Preferences p;
		const QStringList exts[] = { { QStringLiteral(".bz2"), QStringLiteral(".bzip2") }, { QStringLiteral(".gz"), QStringLiteral(".gzip") }, { QStringLiteral(".zst") },
			{ QStringLiteral(".xz") }, { QStringLiteral(".br") } };
		const int levels[] = { 9, 9, 11, 6, 0 };
		for (int i = 0; i < 5; ++i)
		{
			Settings s;
			s.name = QLatin1String(kNames[i]);
			s.extensions = exts[i];
			s.level = levels[i];
			s.bufferSize = i == 1 ? 1024 : 1024 * 1024;
			p.algorithms << s;
		}
		return p;
	}

	QList<const Settings*> ordered(bool enabledOnly, bool activeOnly = false) const
	{
		QList<const Settings*> out;
		for (const Settings& s : algorithms)
			if ((!enabledOnly || s.enabled) && (!activeOnly || (s.active && supported(s.name))))
				out << &s;
		std::stable_sort(out.begin(), out.end(), [](const Settings* a, const Settings* b) { return a->sortOrder < b->sortOrder; });
		return out;
	}

	const Settings* byName(const QString& n) const
	{
		for (const Settings& s : algorithms)
			if (s.name == n)
				return &s;
		return nullptr;
	}

	const Settings* bySuffix(const QString& path) const
	{
		for (const Settings* s : ordered(true))
			for (const QString& e : s->extensions)
				if (!e.isEmpty() && path.endsWith(e, Qt::CaseInsensitive))
					return s;
		return nullptr;
	}

	// upstream GetNextCompressor
	const Settings* next(const Settings* current, const Settings* bySuffix) const
	{
		const QList<const Settings*> active = ordered(true, true);
		if (!current)
			return bySuffix ? bySuffix : active.value(0, nullptr);
		QList<const Settings*> rest = active;
		if (current != bySuffix)
		{
			const qsizetype i = active.indexOf(current);
			rest = i < 0 ? QList<const Settings*>() : active.mid(i + 1);
		}
		for (const Settings* s : rest)
			if (s != bySuffix)
				return s;
		return nullptr;
	}
};

Preferences g_prefs = Preferences::defaults();

QString configPath() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/CompressedFileViewer.config"); }

void loadPrefs()
{
	g_prefs = Preferences::defaults();
	QFile f(configPath());
	if (!f.open(QIODevice::ReadOnly))
		return;
	const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
	if (o.isEmpty())
		return;
	g_prefs.decompressAll = o.value(QStringLiteral("decompressAll")).toBool(false);
	g_prefs.updateStatusBar = o.value(QStringLiteral("updateStatusBar")).toBool(true);
	for (int i = 0; i < 5; ++i)
	{
		const QJsonObject a = o.value(QLatin1String(kJsonKeys[i])).toObject();
		if (a.isEmpty())
			continue;
		Settings& s = g_prefs.algorithms[i];
		if (a.contains(QStringLiteral("extensions")))
		{
			s.extensions.clear();
			for (const QJsonValue v : a.value(QStringLiteral("extensions")).toArray())
				s.extensions << v.toString();
		}
		s.enabled = a.value(QStringLiteral("isEnabled")).toBool(s.enabled);
		s.active = a.value(QStringLiteral("isActive")).toBool(s.active);
		s.sortOrder = a.value(QStringLiteral("sortOrder")).toInt(s.sortOrder);
		if (s.name == QLatin1String("brotli"))
			s.brotliLevel = a.value(QStringLiteral("compressionLevel")).toString(s.brotliLevel);
		else if (s.name == QLatin1String("xz"))
		{
			const QString lvl = a.value(QStringLiteral("compressionLevel")).toString();
			s.level = lvl.startsWith(QLatin1String("level")) ? lvl.mid(5).toInt() : 6;
			s.check = a.value(QStringLiteral("checksumType")).toString(s.check).toLower();
			s.extreme = a.value(QStringLiteral("extremeFlag")).toBool(false);
		}
		else
			s.level = a.value(QStringLiteral("compressionLevel")).toInt(s.level);
		s.bufferSize = a.value(QStringLiteral("bufferSize")).toInt(s.bufferSize);
	}
}

void savePrefs()
{
	QJsonObject o{ { QStringLiteral("version"), 5 }, { QStringLiteral("decompressAll"), g_prefs.decompressAll }, { QStringLiteral("updateStatusBar"), g_prefs.updateStatusBar } };
	for (int i = 0; i < 5; ++i)
	{
		const Settings& s = g_prefs.algorithms[i];
		QJsonObject a{ { QStringLiteral("extensions"), QJsonArray::fromStringList(s.extensions) }, { QStringLiteral("isEnabled"), s.enabled },
			{ QStringLiteral("isActive"), s.active }, { QStringLiteral("sortOrder"), s.sortOrder } };
		if (s.name == QLatin1String("brotli"))
			a.insert(QStringLiteral("compressionLevel"), s.brotliLevel);
		else if (s.name == QLatin1String("xz"))
		{
			a.insert(QStringLiteral("compressionLevel"), QStringLiteral("level%1").arg(s.level));
			a.insert(QStringLiteral("checksumType"), s.check);
			a.insert(QStringLiteral("extremeFlag"), s.extreme);
			a.insert(QStringLiteral("bufferSize"), s.bufferSize);
			a.insert(QStringLiteral("multiThreading"), false);
		}
		else
		{
			a.insert(QStringLiteral("compressionLevel"), s.level);
			if (s.name != QLatin1String("bzip2"))
				a.insert(QStringLiteral("bufferSize"), s.bufferSize);
		}
		o.insert(QLatin1String(kJsonKeys[i]), a);
	}
	QDir().mkpath(QFileInfo(configPath()).absolutePath());
	QSaveFile f(configPath());
	if (f.open(QIODevice::WriteOnly))
	{
		f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
		f.commit();
	}
}

// ----------------------------------------------------------------------------------------------------- file tracker

struct Tracked
{
	QString path;
	QString compressor; // empty: excluded
	QString encoding;	// shown in the status bar
};
QHash<UINT_PTR, Tracked> g_files;
QHash<UINT_PTR, QString> g_compressionBeforeSave;

bool isIncluded(UINT_PTR id) { return g_files.contains(id) && !g_files[id].compressor.isEmpty(); }
bool isExcluded(UINT_PTR id) { return g_files.contains(id) && g_files[id].compressor.isEmpty(); }
const Settings* compressorOf(UINT_PTR id) { return isIncluded(id) ? g_prefs.byName(g_files[id].compressor) : nullptr; }

UINT_PTR currentBuffer() { return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)); }
QString pathOf(UINT_PTR id) { return QString::fromStdString(host().pathOfBuffer(id)); }

QString encodingName(LRESULT mode)
{
	switch (mode)
	{
		case 1: return QStringLiteral("UTF-8 BOM");
		case 2: return QStringLiteral("UTF-16BE BOM");
		case 3: return QStringLiteral("UTF-16LE BOM");
		case 0: return QStringLiteral("ANSI");
		default: return QStringLiteral("UTF-8");
	}
}

FuncItem g_funcs[15];
constexpr int kAlgItem = 10;

void updateChecks(UINT_PTR id)
{
	host().setMenuCheck(g_funcs[0], isIncluded(id));
	const Settings* c = compressorOf(id);
	for (int i = 0; i < 5; ++i)
		host().setMenuCheck(g_funcs[kAlgItem + i], c && c->name == QLatin1String(kNames[i]));
}

void updateStatus(UINT_PTR id, bool reset = false)
{
	if (!g_prefs.updateStatusBar)
		return;
	const LRESULT mode = host().npp(NPPM_GETBUFFERENCODING, id);
	QString text;
	if (isIncluded(id))
		text = g_files[id].compressor + QLatin1Char('/') + (g_files[id].encoding.isEmpty() ? encodingName(mode) : g_files[id].encoding);
	else if (reset)
		text = encodingName(mode);
	else
		return;
	const std::string s = text.toStdString();
	host().npp(NPPM_SETSTATUSBAR_UTF8, STATUSBAR_UNICODE_TYPE, reinterpret_cast<LPARAM>(s.c_str()));
}

// --------------------------------------------------------------------------------------------- decoded text <-> doc

// upstream SetDecodedText: the encoding by the BOM (returned), the text put in the document as UTF-8
QString setDecodedText(const QByteArray& decoded)
{
	QString encoding = QStringLiteral("UTF-8");
	QByteArray utf8;
	if (decoded.startsWith("\xEF\xBB\xBF"))
	{
		encoding = QStringLiteral("UTF-8 BOM");
		utf8 = decoded.mid(3);
	}
	else if (decoded.startsWith("\xFF\xFE"))
	{
		encoding = QStringLiteral("UTF-16LE BOM");
		utf8 = QStringDecoder(QStringDecoder::Utf16LE)(decoded.mid(2)).operator QString().toUtf8();
	}
	else if (decoded.startsWith("\xFE\xFF"))
	{
		encoding = QStringLiteral("UTF-16BE BOM");
		utf8 = QStringDecoder(QStringDecoder::Utf16BE)(decoded.mid(2)).operator QString().toUtf8();
	}
	else
		utf8 = decoded;
	host().sci(SCI_CLEARALL);
	host().sci(SCI_ADDTEXT, static_cast<WPARAM>(utf8.size()), reinterpret_cast<LPARAM>(utf8.constData()));
	return encoding;
}

// the current document's text in an encoding
QByteArray encodedText(const QString& encoding)
{
	const std::string t = host().text();
	const QByteArray utf8(t.data(), static_cast<qsizetype>(t.size()));
	const int kind = encoding == QLatin1String("UTF-8 BOM") ? 1 : encoding == QLatin1String("UTF-16BE BOM") ? 2 : encoding == QLatin1String("UTF-16LE BOM") ? 3 : 4;
	switch (kind)
	{
		case 1: return QByteArray("\xEF\xBB\xBF") + utf8;
		case 2:
		{
			const QString s = QString::fromUtf8(utf8);
			QByteArray out("\xFE\xFF");
			for (const QChar c : s)
			{
				out.append(static_cast<char>(c.unicode() >> 8));
				out.append(static_cast<char>(c.unicode() & 0xFF));
			}
			return out;
		}
		case 3:
		{
			const QString s = QString::fromUtf8(utf8);
			QByteArray out("\xFF\xFE");
			for (const QChar c : s)
			{
				out.append(static_cast<char>(c.unicode() & 0xFF));
				out.append(static_cast<char>(c.unicode() >> 8));
			}
			return out;
		}
		default: return utf8;
	}
}

// ---------------------------------------------------------------------------------------------- open / save (FileHelper)

void include(UINT_PTR id, const QString& path, const Settings* s, const QString& encoding = QString())
{
	const QString keep = encoding.isEmpty() && g_files.contains(id) ? g_files[id].encoding : encoding;
	g_files[id] = Tracked{ path, s->name, keep };
}

void exclude(UINT_PTR id, const QString& path) { g_files[id] = Tracked{ path, QString(), QString() }; }

// the encoding found inside, empty when the content could not be decompressed
QString tryDecompress(const QByteArray& content, const Settings* s, bool allowEmpty)
{
	QByteArray out;
	if (!decompress(*s, content, out) || (!allowEmpty && out.isEmpty()))
		return QString();
	const QString encoding = setDecodedText(out);
	host().sci(SCI_GOTOPOS, 0);
	host().sci(SCI_EMPTYUNDOBUFFER);
	host().sci(SCI_SETSAVEPOINT);
	return encoding;
}

void fileOpened(UINT_PTR id)
{
	const QString path = pathOf(id);
	const Settings* bySuffix = g_prefs.bySuffix(path);
	if (!bySuffix && !g_prefs.decompressAll)
		return;
	if (currentBuffer() != id)
		return;
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return;
	const QByteArray content = f.readAll();
	QString entry = QStringLiteral("File opened: ") + path;
	if (bySuffix)
	{
		if (content.isEmpty())
		{
			log(entry + QStringLiteral(" (") + bySuffix->name + QStringLiteral(", empty)"));
			include(id, path, bySuffix, QStringLiteral("UTF-8"));
			return;
		}
		const QString encoding = tryDecompress(content, bySuffix, true);
		if (!encoding.isEmpty())
		{
			log(entry + QStringLiteral(" (") + bySuffix->name + QStringLiteral(", ") + encoding + QLatin1Char(')'));
			include(id, path, bySuffix, encoding);
			return;
		}
		entry += QStringLiteral(" (") + bySuffix->name + QStringLiteral(": failed to decompress)");
	}
	if (g_prefs.decompressAll && !content.isEmpty())
	{
		for (const Settings* s : g_prefs.ordered(true, true))
		{
			const QString encoding = tryDecompress(content, s, false);
			if (!encoding.isEmpty())
			{
				log(entry + QStringLiteral(" (compression found: ") + s->name + QStringLiteral(", ") + encoding + QLatin1Char(')'));
				include(id, path, s, encoding);
				return;
			}
		}
		entry += QStringLiteral(" (no compression found)");
	}
	log(entry);
	if (bySuffix)
		exclude(id, path); // a file with the suffix that could not be decompressed: excluded
}

// upstream GetFileCompression
const Settings* fileCompression(UINT_PTR id)
{
	if (isExcluded(id))
		return nullptr;
	const QString path = pathOf(id);
	if (!g_prefs.bySuffix(path) && !isIncluded(id))
		return nullptr;
	const Settings* c = compressorOf(id);
	return c ? c : g_prefs.bySuffix(path);
}

// upstream ShouldBeCompressed
const Settings* shouldBeCompressed(UINT_PTR id)
{
	const QString newPath = pathOf(id);
	const QString oldPath = g_files.value(id).path;
	if (newPath == oldPath || oldPath.isEmpty())
	{
		if (isIncluded(id))
			return compressorOf(id);
		if (isExcluded(id))
			return nullptr;
		return g_prefs.bySuffix(newPath);
	}
	if (g_prefs.bySuffix(oldPath) != g_prefs.bySuffix(newPath))
		return g_prefs.bySuffix(newPath);
	if (isIncluded(id))
		return compressorOf(id);
	if (isExcluded(id))
		return nullptr;
	return g_prefs.bySuffix(newPath);
}

// the file NotePadLX wrote, written again compressed (the given content, or the bytes it wrote), its modification
// time kept
bool compressSavedFile(const QString& path, const Settings* s, const QByteArray* content)
{
	const QByteArray p = QFile::encodeName(path);
	struct stat st{};
	if (::stat(p.constData(), &st) != 0)
		return false;
	QFile f(path);
	QByteArray plain;
	if (content)
		plain = *content;
	else
	{
		if (!f.open(QIODevice::ReadOnly))
			return false;
		plain = f.readAll();
		f.close();
	}
	QByteArray packed;
	if (!compress(*s, plain, packed))
	{
		log(QStringLiteral("Failed to compress ") + path + QStringLiteral(" with ") + s->name);
		return false;
	}
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(packed) != packed.size())
		return false;
	f.close();
	const struct timespec times[2] = { st.st_atim, st.st_mtim };
	::utimensat(AT_FDCWD, p.constData(), times, 0);
	log(QStringLiteral("File saved: %1 (%2, %3 -> %4 bytes)").arg(path, s->name).arg(plain.size()).arg(packed.size()));
	return true;
}

void beforeSave(UINT_PTR id)
{
	const Settings* c = fileCompression(id);
	g_compressionBeforeSave[id] = c ? c->name : QString();
}

void fileSaved(UINT_PTR id)
{
	const QString path = pathOf(id);
	const Settings* target = shouldBeCompressed(id);
	if (target)
	{
		const QString encoding = g_files.value(id).encoding;
		bool ok;
		if (encoding.isEmpty())
			ok = compressSavedFile(path, target, nullptr);
		else
		{
			// the document's text: the saved document made current for a moment (as upstream)
			const UINT_PTR current = currentBuffer();
			const QString currentPath = pathOf(current);
			const auto switchTo = [](const QString& p) {
				const std::wstring w = nplx::widen(p.toStdString());
				host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str()));
			};
			if (current != id)
				switchTo(path);
			const bool reached = currentBuffer() == id;
			const QByteArray content = reached ? encodedText(encoding) : QByteArray();
			if (current != id)
				switchTo(currentPath);
			ok = reached && compressSavedFile(path, target, &content);
		}
		if (ok)
			include(id, path, target);
	}
	else if (!g_compressionBeforeSave.value(id).isEmpty() || isExcluded(id))
		exclude(id, path);
	else if (g_files.contains(id))
		g_files[id].path = path;
	g_compressionBeforeSave.remove(id);
	if (id == currentBuffer())
	{
		updateChecks(id);
		updateStatus(id, true);
	}
}

// ----------------------------------------------------------------------------------------------------- commands

void setCompression(UINT_PTR id, const Settings* s)
{
	if (!s)
		exclude(id, pathOf(id));
	else
		include(id, pathOf(id), s);
	host().npp(NPPM_MAKECURRENTBUFFERDIRTY);
	updateChecks(id);
	updateStatus(id, true);
}

void toggleCompression()
{
	const UINT_PTR id = currentBuffer();
	setCompression(id, g_prefs.next(compressorOf(id), g_prefs.bySuffix(pathOf(id))));
}

void algorithmItem(int i)
{
	const Settings* s = g_prefs.byName(QLatin1String(kNames[i]));
	if (!s->enabled || !supported(s->name))
	{
		nplx::messageBox("CompressedFileViewer", (s->name + (supported(s->name) ? QStringLiteral(" is disabled: enable it in Plugins > CompressedFileViewer > Settings.")
																			  : QStringLiteral(" is not supported: its library could not be loaded."))).toStdString(), true);
		return;
	}
	const UINT_PTR id = currentBuffer();
	setCompression(id, compressorOf(id) == s ? nullptr : s); // the same compressor again: compression off
}
template<int I> void algorithm() { algorithmItem(I); }

const Settings* chooseAlgorithm(const QString& title)
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("CompressedFileViewerChoose"));
	dlg.setWindowTitle(title);
	auto* layout = new QVBoxLayout(&dlg);
	auto* list = new QListWidget(&dlg);
	list->setObjectName(QStringLiteral("algorithms"));
	for (const Settings* s : g_prefs.ordered(true))
		if (supported(s->name))
			list->addItem(s->name);
	list->setCurrentRow(0);
	layout->addWidget(list);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(list, &QListWidget::itemDoubleClicked, &dlg, &QDialog::accept);
	if (dlg.exec() != QDialog::Accepted || !list->currentItem())
		return nullptr;
	return g_prefs.byName(list->currentItem()->text());
}

// upstream Compress: the document's content replaced by its compressed bytes
void compressCommand()
{
	const Settings* s = chooseAlgorithm(QStringLiteral("Compress"));
	if (!s)
		return;
	const UINT_PTR id = currentBuffer();
	QByteArray packed;
	if (!compress(*s, encodedText(encodingName(host().npp(NPPM_GETBUFFERENCODING, id))), packed))
		return nplx::messageBox("CompressedFileViewer", "The content could not be compressed.", true);
	host().sci(SCI_CLEARALL);
	host().sci(SCI_ADDTEXT, static_cast<WPARAM>(packed.size()), reinterpret_cast<LPARAM>(packed.constData()));
}

// upstream Decompress: the document's bytes decompressed
void decompressCommand()
{
	const Settings* s = chooseAlgorithm(QStringLiteral("Decompress"));
	if (!s)
		return;
	const std::string t = host().text();
	QByteArray out;
	if (!decompress(*s, QByteArray(t.data(), static_cast<qsizetype>(t.size())), out))
		return nplx::messageBox("CompressedFileViewer", ("The content could not be decompressed with " + s->name + ".").toStdString(), true);
	setDecodedText(out);
}

void showLog()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("CompressedFileViewerLog"));
	dlg.setWindowTitle(QStringLiteral("CompressedFileViewer - Log"));
	dlg.resize(700, 400);
	auto* layout = new QVBoxLayout(&dlg);
	auto* text = new QPlainTextEdit(g_log.join(QLatin1Char('\n')), &dlg);
	text->setObjectName(QStringLiteral("log"));
	text->setReadOnly(true);
	layout->addWidget(text);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
	auto* clear = buttons->addButton(QStringLiteral("Clear"), QDialogButtonBox::ResetRole);
	QObject::connect(clear, &QPushButton::clicked, &dlg, [text] {
		g_log.clear();
		text->clear();
	});
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	layout->addWidget(buttons);
	dlg.exec();
}

// upstream SettingsDialog with the algorithms' own dialogs in its table
void settingsCommand()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("CompressedFileViewerSettings"));
	dlg.setWindowTitle(QStringLiteral("CompressedFileViewer - Settings"));
	dlg.resize(640, 360);
	auto* layout = new QVBoxLayout(&dlg);
	auto* decompressAll = new QCheckBox(QStringLiteral("Try to decompress all files"), &dlg);
	decompressAll->setObjectName(QStringLiteral("decompressAll"));
	auto* statusBar = new QCheckBox(QStringLiteral("Show the compression in the status bar"), &dlg);
	statusBar->setObjectName(QStringLiteral("updateStatusBar"));
	layout->addWidget(decompressAll);
	layout->addWidget(statusBar);
	auto* table = new QTableWidget(0, 5, &dlg);
	table->setObjectName(QStringLiteral("algorithms"));
	table->setHorizontalHeaderLabels({ QStringLiteral("Algorithm"), QStringLiteral("Enabled"), QStringLiteral("Active"), QStringLiteral("Extensions"), QStringLiteral("Level") });
	table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
	table->verticalHeader()->hide();
	table->setSelectionBehavior(QAbstractItemView::SelectRows);
	table->setSelectionMode(QAbstractItemView::SingleSelection);
	auto* row = new QHBoxLayout;
	auto* up = new QPushButton(QStringLiteral("Up"), &dlg);
	auto* down = new QPushButton(QStringLiteral("Down"), &dlg);
	auto* defaults = new QPushButton(QStringLiteral("Defaults"), &dlg);
	row->addWidget(table, 1);
	auto* side = new QVBoxLayout;
	side->addWidget(up);
	side->addWidget(down);
	side->addStretch(1);
	side->addWidget(defaults);
	row->addLayout(side);
	layout->addLayout(row, 1);
	auto* xzRow = new QHBoxLayout;
	xzRow->addWidget(new QLabel(QStringLiteral("XZ check:"), &dlg));
	auto* xzCheck = new QComboBox(&dlg);
	xzCheck->setObjectName(QStringLiteral("xzCheck"));
	xzCheck->addItems({ QStringLiteral("none"), QStringLiteral("crc32"), QStringLiteral("crc64"), QStringLiteral("sha256") });
	auto* xzExtreme = new QCheckBox(QStringLiteral("XZ extreme"), &dlg);
	xzExtreme->setObjectName(QStringLiteral("xzExtreme"));
	xzRow->addWidget(xzCheck);
	xzRow->addWidget(xzExtreme);
	xzRow->addWidget(new QLabel(QStringLiteral("Brotli:"), &dlg));
	auto* brotliLevel = new QComboBox(&dlg);
	brotliLevel->setObjectName(QStringLiteral("brotliLevel"));
	brotliLevel->addItems({ QStringLiteral("optimal"), QStringLiteral("fastest"), QStringLiteral("smallestSize"), QStringLiteral("noCompression") });
	xzRow->addWidget(brotliLevel);
	xzRow->addStretch(1);
	layout->addLayout(xzRow);
	layout->addWidget(new QLabel(QStringLiteral("Levels: gzip 0-9, bzip2 1-9, zstd 1-22, xz 0-9. The menu's algorithm items work for the enabled ones."), &dlg));
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);

	auto fill = [&](const Preferences& p) {
		decompressAll->setChecked(p.decompressAll);
		statusBar->setChecked(p.updateStatusBar);
		table->setRowCount(0);
		for (const Settings* s : p.ordered(false))
		{
			const int r = table->rowCount();
			table->insertRow(r);
			auto* name = new QTableWidgetItem(s->name + (supported(s->name) ? QString() : QStringLiteral(" (unsupported)")));
			name->setData(Qt::UserRole, s->name);
			name->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
			table->setItem(r, 0, name);
			for (int c : { 1, 2 })
			{
				auto* check = new QTableWidgetItem;
				check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
				check->setCheckState((c == 1 ? s->enabled : s->active) ? Qt::Checked : Qt::Unchecked);
				table->setItem(r, c, check);
			}
			table->setItem(r, 3, new QTableWidgetItem(s->extensions.join(QLatin1Char(';'))));
			auto* level = new QTableWidgetItem(s->name == QLatin1String("brotli") ? QString() : QString::number(s->level));
			if (s->name == QLatin1String("brotli"))
				level->setFlags(Qt::ItemIsEnabled);
			table->setItem(r, 4, level);
		}
		const Settings* x = p.byName(QStringLiteral("xz"));
		xzCheck->setCurrentText(x->check);
		xzExtreme->setChecked(x->extreme);
		brotliLevel->setCurrentText(p.byName(QStringLiteral("brotli"))->brotliLevel);
	};
	auto swapRows = [table](int a, int b) {
		if (a < 0 || b < 0 || a >= table->rowCount() || b >= table->rowCount())
			return;
		for (int c = 0; c < table->columnCount(); ++c)
		{
			QTableWidgetItem* ia = table->takeItem(a, c);
			QTableWidgetItem* ib = table->takeItem(b, c);
			table->setItem(a, c, ib);
			table->setItem(b, c, ia);
		}
		table->selectRow(b);
	};
	QObject::connect(up, &QPushButton::clicked, &dlg, [=] { swapRows(table->currentRow(), table->currentRow() - 1); });
	QObject::connect(down, &QPushButton::clicked, &dlg, [=] { swapRows(table->currentRow(), table->currentRow() + 1); });
	QObject::connect(defaults, &QPushButton::clicked, &dlg, [&] { fill(Preferences::defaults()); });
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	fill(g_prefs);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_prefs.decompressAll = decompressAll->isChecked();
	g_prefs.updateStatusBar = statusBar->isChecked();
	for (int r = 0; r < table->rowCount(); ++r)
	{
		Settings& s = const_cast<Settings&>(*g_prefs.byName(table->item(r, 0)->data(Qt::UserRole).toString()));
		s.enabled = table->item(r, 1)->checkState() == Qt::Checked;
		s.active = table->item(r, 2)->checkState() == Qt::Checked;
		s.sortOrder = r;
		s.extensions = table->item(r, 3)->text().split(QLatin1Char(';'), Qt::SkipEmptyParts);
		for (QString& e : s.extensions)
		{
			e = e.trimmed();
			if (!e.startsWith(QLatin1Char('.')))
				e.prepend(QLatin1Char('.'));
		}
		bool ok = false;
		const int level = table->item(r, 4)->text().toInt(&ok);
		if (ok)
			s.level = level;
	}
	Settings& x = const_cast<Settings&>(*g_prefs.byName(QStringLiteral("xz")));
	x.check = xzCheck->currentText();
	x.extreme = xzExtreme->isChecked();
	const_cast<Settings&>(*g_prefs.byName(QStringLiteral("brotli"))).brotliLevel = brotliLevel->currentText();
	savePrefs();
}

void about()
{
	QString libs;
	for (const char* n : kNames)
		libs += QStringLiteral("\n  %1: %2").arg(QLatin1String(n), supported(QLatin1String(n)) ? QStringLiteral("supported") : QStringLiteral("library not found"));
	nplx::showAbout(NPLX_PORT_INFO, ("Opens and saves compressed files (gzip, bzip2, zstd, xz, brotli). Apache License 2.0.\nAlgorithms:" + libs + "\nCredits: zlib, libbz2, liblzma (XZ Utils), libzstd, brotli.").toStdString());
}

FuncItem* menuItems()
{
	nplx::setItemName(g_funcs[0], "Toggle Compression");
	g_funcs[0]._pFunc = toggleCompression;
	nplx::setItemName(g_funcs[2], "Compress...");
	g_funcs[2]._pFunc = compressCommand;
	nplx::setItemName(g_funcs[3], "Decompress...");
	g_funcs[3]._pFunc = decompressCommand;
	nplx::setItemName(g_funcs[5], "Show Log");
	g_funcs[5]._pFunc = showLog;
	nplx::setItemName(g_funcs[7], "Settings");
	g_funcs[7]._pFunc = settingsCommand;
	nplx::setItemName(g_funcs[8], "About");
	g_funcs[8]._pFunc = about;
	void (*const algs[])() = { algorithm<0>, algorithm<1>, algorithm<2>, algorithm<3>, algorithm<4> };
	for (int i = 0; i < 5; ++i)
	{
		nplx::setItemName(g_funcs[kAlgItem + i], kNames[i]);
		g_funcs[kAlgItem + i]._pFunc = algs[i];
	}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
		return;
	const auto id = static_cast<UINT_PTR>(n->nmhdr.idFrom);
	switch (n->nmhdr.code)
	{
		case NPPN_READY: loadPrefs(); break;
		case NPPN_FILEOPENED: fileOpened(id); break;
		case NPPN_FILEBEFORESAVE: beforeSave(id); break;
		case NPPN_FILESAVED: fileSaved(id); break;
		case NPPN_FILECLOSED:
			g_files.remove(id);
			g_compressionBeforeSave.remove(id);
			break;
		case NPPN_BUFFERACTIVATED:
			updateStatus(id);
			updateChecks(id);
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests: the settings read again, an algorithm's round trip
NPLX_PLUGIN_EXPORT void nplxCompressedReload() { loadPrefs(); }
NPLX_PLUGIN_EXPORT int nplxCompressedRoundTrip(const char* name, const char* text)
{
	const Settings* s = g_prefs.byName(QString::fromLatin1(name));
	QByteArray packed, back;
	if (!s || !compress(*s, QByteArray(text), packed) || !decompress(*s, packed, back))
		return -1;
	return back == QByteArray(text) ? static_cast<int>(packed.size()) : -2;
}

NPLX_PLUGIN_ENTRY_POINTS("CompressedFileViewer", menuItems(), 15, onNotify, onMessage)
