// NotePadLX rewrite of HugeFiles 0.4.1 by Mark Johnston Olson (molsonkiko) (C#, Apache-2.0).
//
// A very large file viewed one chunk at a time, in a new document: chunks of about the same size (180,000 to 220,000
// bytes by default) that end at a delimiter (the line end, inferred from the file by default), or that are each a
// syntactically valid part of a JSON array or object (a .json file); the first, previous, next and last chunk from the
// menu or the chunk panel (each chunk's start and a preview); a search in the whole file (the matches by chunk, a click
// opens the chunk at the match) and a replacement written to another file or over the file; every chunk written to a
// file of its own in a folder.
//
// NPLX: a rewrite in Qt of upstream's Main, TextChunker, JsonChunker, Chunk, Settings and forms; the chunks read as
// bytes (upstream: decoded as UTF-8), the JSON parser on the file's bytes (upstream: on its text, counting the extra
// bytes of non-ASCII characters); replacements with "$1" as upstream (.NET) does; the current chunk shown in bold in
// the panel (upstream: an icon). Not taken over: "Run tests". The settings in <plugins config>/HugeFiles/HugeFiles.ini.

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSpinBox>
#include <QTemporaryFile>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

// ------------------------------------------------------------------------------------------------------ settings

struct Settings
{
	QString delimiter = QStringLiteral("\\r\\n");
	int minChunk = 180000;
	int maxChunk = 220000;
	int previewLength = 20;
	bool autoInfer = true;
	bool parseNonJsonAsJson = false;
	bool parseJsonAsJson = true;

	static bool boolOf(const std::string& v, bool def)
	{
		if (v.empty())
			return def;
		const QString s = QString::fromStdString(v).trimmed().toLower();
		return s == QLatin1String("true") || s == QLatin1String("1");
	}

	void load()
	{
		nplx::Settings ini("HugeFiles/HugeFiles");
		ini.load();
		const std::string d = ini.get("Chunker", "delimiter", "\\r\\n");
		delimiter = QString::fromStdString(d);
		minChunk = ini.getInt("Chunker", "minChunk", 180000);
		maxChunk = ini.getInt("Chunker", "maxChunk", 220000);
		previewLength = ini.getInt("Chunker", "previewLength", 20);
		autoInfer = boolOf(ini.get("Inference", "autoInferBestDelimiterAndTolerance"), true);
		parseNonJsonAsJson = boolOf(ini.get("JSON", "parseNonJsonAsJson"), false);
		parseJsonAsJson = boolOf(ini.get("JSON", "parseJsonAsJson"), true);
		if (minChunk > maxChunk)
			minChunk = maxChunk;
	}

	void save() const
	{
		nplx::Settings ini("HugeFiles/HugeFiles");
		ini.set("Chunker", "delimiter", delimiter.toStdString());
		ini.setInt("Chunker", "minChunk", minChunk);
		ini.setInt("Chunker", "maxChunk", maxChunk);
		ini.setInt("Chunker", "previewLength", previewLength);
		ini.set("Inference", "autoInferBestDelimiterAndTolerance", autoInfer ? "True" : "False");
		ini.set("JSON", "parseNonJsonAsJson", parseNonJsonAsJson ? "True" : "False");
		ini.set("JSON", "parseJsonAsJson", parseJsonAsJson ? "True" : "False");
		ini.save();
	}
} g_settings;

// ------------------------------------------------------------------------------------------------------ chunkers

struct Chunk
{
	qint64 start = 0, end = 0;
	QString preview;
};

QByteArray unescapeDelimiter(const QString& d)
{
	QString s = d;
	s.replace(QStringLiteral("\\t"), QStringLiteral("\t")).replace(QStringLiteral("\\r"), QStringLiteral("\r")).replace(QStringLiteral("\\n"), QStringLiteral("\n"));
	return s.toUtf8();
}

class Chunker
{
public:
	explicit Chunker(const QString& fname) : fname(fname), file(fname) { (void)file.open(QIODevice::ReadOnly); }
	virtual ~Chunker() = default;

	QString fname;
	QFile file;
	std::vector<Chunk> chunks;
	QString buffName; // the document the chunks are shown in
	int chunkSelected = -1;
	bool finished = false;

	virtual bool isJson() const = 0;
	virtual void addAllChunks() = 0;
	virtual void addChunk() { addAllChunks(); }
	virtual QByteArray readChunk(int i) = 0;
	virtual void reset()
	{
		chunks.clear();
		chunkSelected = -1;
		finished = false;
	}
	virtual void reset(const QString& delimiter, int minChunk, int maxChunk) = 0;

	QByteArray readRange(qint64 start, qint64 end)
	{
		file.seek(start);
		return file.read(end - start);
	}

	void addPreview(Chunk& chunk, int length)
	{
		if (length <= 0)
			return;
		QString p = QString::fromUtf8(readRange(chunk.start, std::min(chunk.start + length, file.size())));
		p.replace(QLatin1Char('\r'), QStringLiteral("\\r")).replace(QLatin1Char('\n'), QStringLiteral("\\n")).replace(QLatin1Char('\t'), QStringLiteral("\\t"));
		chunk.preview = p;
	}

	// upstream WarnTooManyChunks: true to stop
	bool warnTooManyChunks(qint64 chunkSize)
	{
		const qint64 n = chunkSize > 0 ? file.size() / chunkSize : 0;
		return n > 5000
			&& !nplx::askYesNo("Warning: chunk size too small!", ("Adding all chunks of this file will result in the creation of at least " + std::to_string(n)
															  + " chunks. This could be very slow and memory-intensive. Do you want to proceed?"));
	}
};

// upstream TextChunker
class TextChunker : public Chunker
{
public:
	TextChunker(const QString& fname, const QString& delimiter, int minChunk, int maxChunk) : Chunker(fname) { reset(delimiter, minChunk, maxChunk); }

	QByteArray delimiter;
	int minChunk = 0, maxChunk = 0;
	qint64 position = 0;

	bool isJson() const override { return false; }

	void reset() override
	{
		Chunker::reset();
		position = 0;
	}

	void reset(const QString& d, int mn, int mx) override
	{
		delimiter = unescapeDelimiter(d);
		minChunk = mn;
		maxChunk = mx;
		reset();
	}

	void inferDelimiterAndTolerance()
	{
		const QByteArray head = readRange(0, std::min<qint64>(file.size(), 8192));
		int crlf = 0, cr = 0, lf = 0, maxLine = 0, line = 0, lines = 0;
		for (int i = 0; i < head.size(); ++i)
		{
			const char c = head[i];
			if (c == '\r' || c == '\n')
			{
				if (c == '\r' && i + 1 < head.size() && head[i + 1] == '\n')
				{
					++crlf;
					++i;
				}
				else if (c == '\r')
					++cr;
				else
					++lf;
				maxLine = std::max(maxLine, line);
				line = 0;
				++lines;
			}
			else
				++line;
		}
		if (lines < 3)
			return;
		const int avg = (minChunk + maxChunk) / 2;
		if (32 * maxLine < maxChunk - minChunk)
		{
			minChunk = avg - 16 * maxLine;
			maxChunk = avg + 16 * maxLine;
		}
		delimiter = crlf >= cr && crlf >= lf && crlf > 0 ? QByteArray("\r\n") : cr > lf ? QByteArray("\r") : QByteArray("\n");
	}

	void addChunk() override
	{
		if (finished)
			return;
		if (position == 0 && g_settings.autoInfer && !(delimiter.isEmpty() || maxChunk - minChunk == 0))
			inferDelimiterAndTolerance();
		const qint64 flen = file.size();
		const qint64 begin = position + minChunk;
		qint64 end = position + maxChunk;
		const qint64 desired = (end + begin) / 2;
		qint64 closest = end;
		qint64 shortest = end - desired;
		chunks.push_back(Chunk{ position, end, QString() });
		Chunk& chunk = chunks.back();
		addPreview(chunk, g_settings.previewLength);
		if (desired >= flen)
		{
			chunk.end = flen;
			position = flen;
			finished = true;
			return;
		}
		if (minChunk == maxChunk || delimiter.isEmpty())
		{
			chunk.end = desired;
			position = desired;
			return;
		}
		if (end > flen)
		{
			end = flen;
			closest = flen;
		}
		// the delimiter's end closest to the desired size, between the minimum and the maximum
		const QByteArray window = readRange(begin, end);
		for (qsizetype from = 0;;)
		{
			const qsizetype p = window.indexOf(delimiter, from);
			if (p < 0)
				break;
			const qint64 after = begin + p + delimiter.size();
			const qint64 distance = std::abs(after - desired);
			if (distance < shortest)
			{
				shortest = distance;
				closest = after;
			}
			else if (after > desired)
				break;
			from = p + delimiter.size();
		}
		position = closest;
		chunk.end = closest;
		if (position >= flen)
			finished = true;
	}

	void addAllChunks() override
	{
		if (warnTooManyChunks(maxChunk))
			return;
		while (!finished)
			addChunk();
	}

	QByteArray readChunk(int i) override
	{
		chunkSelected = i;
		while (static_cast<int>(chunks.size()) - 1 < i && !finished)
			addChunk();
		if (i >= static_cast<int>(chunks.size()))
			return QByteArray();
		return readRange(chunks[static_cast<size_t>(i)].start, chunks[static_cast<size_t>(i)].end);
	}
};

// upstream JsonChunker: the top-level array's elements (or object's key-value pairs) grouped into chunks of about the
// chunk size, each chunk given its brackets when it is read
class JsonChunker : public Chunker
{
public:
	JsonChunker(const QString& fname, int minChunk, int maxChunk) : Chunker(fname), chunkSize((minChunk + maxChunk) / 2) {}

	qint64 chunkSize;
	bool isObject = false, isArray = false;

	bool isJson() const override { return true; }

	void reset(const QString&, int mn, int mx) override
	{
		chunkSize = (mn + mx) / 2;
		reset();
	}
	using Chunker::reset;

	struct Error
	{
		QString message;
		qint64 pos;
	};

	const char* d = nullptr;
	qint64 n = 0;
	qint64 lastBoundary = 0;
	bool chunkJustEnded = false;

	qint64 ws(qint64 i) const
	{
		while (i < n && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n'))
			++i;
		return i;
	}

	[[noreturn]] static void fail(const char* m, qint64 pos) { throw Error{ QString::fromLatin1(m), pos }; }

	qint64 parseString(qint64 i) const
	{
		const qint64 start = i++;
		for (;;)
		{
			if (i >= n || d[i] == '\n')
				fail("Unterminated string literal", start);
			const char c = d[i];
			if (c == '"')
				return i + 1;
			if (c == '\\')
			{
				if (i + 1 >= n)
					fail("Unterminated string literal", start);
				const char e = d[i + 1];
				if (e == 'u')
				{
					for (int k = 2; k < 6; ++k)
						if (i + k >= n || !isxdigit(static_cast<unsigned char>(d[i + k])))
							fail("Could not find valid hexadecimal of length 4", i + k);
					i += 6;
					continue;
				}
				if (!strchr("\"\\/bfnrt", e))
					fail("Invalidly escaped char", i + 1);
				i += 2;
				continue;
			}
			++i;
		}
	}

	qint64 parseSomething(qint64 i, int depth)
	{
		if (i >= n)
			fail("Unexpected end of JSON", n - 1);
		const char c = d[i];
		if (c == '"')
			return parseString(i);
		if (c == '-' || (c >= '0' && c <= '9'))
		{
			++i;
			while (i < n && (isdigit(static_cast<unsigned char>(d[i])) || strchr(".eE+-/", d[i])))
				++i;
			return i;
		}
		if (c == '[' || c == '{')
		{
			const bool obj = c == '{';
			const char close = obj ? '}' : ']';
			if (++depth >= 512)
				fail("Maximum recursion depth (512) reached", i);
			const bool top = depth == 1;
			bool comma = false;
			int count = 0;
			++i;
			for (;;)
			{
				i = ws(i);
				if (i >= n)
					fail(obj ? "Unterminated object" : "Unterminated array", n - 1);
				if (d[i] == ',')
				{
					if (comma || count == 0)
						fail("Misplaced comma", i);
					comma = true;
					++i;
					continue;
				}
				if (d[i] == close)
				{
					if (comma)
						fail("Comma after the last element", i);
					return i + 1;
				}
				if (count > 0 && !comma)
					fail("No comma between members", i);
				if (top && chunkJustEnded)
				{
					lastBoundary = i;
					chunkJustEnded = false;
				}
				if (obj)
				{
					if (d[i] != '"')
						fail("Object keys must be strings", i);
					i = ws(parseString(i));
					if (i >= n || d[i] != ':')
						fail("No ':' between key and value", i);
					i = ws(i + 1);
				}
				i = parseSomething(i, depth);
				++count;
				comma = false;
				if (top && i >= lastBoundary + chunkSize)
				{
					chunkJustEnded = true;
					(obj ? isObject : isArray) = true;
					chunks.push_back(Chunk{ lastBoundary, i, QString() });
				}
			}
		}
		if (n - i >= 4 && (!qstrncmp(d + i, "null", 4) || !qstrncmp(d + i, "true", 4)))
			return i + 4;
		if (n - i >= 5 && !qstrncmp(d + i, "false", 5))
			return i + 5;
		fail("Badly located character", i);
	}

	void parse()
	{
		isObject = isArray = chunkJustEnded = false;
		lastBoundary = 0;
		n = file.size();
		uchar* map = n > 0 ? file.map(0, n) : nullptr;
		QByteArray copy;
		if (!map && n > 0)
		{
			copy = readRange(0, n);
			d = copy.constData();
		}
		else
			d = reinterpret_cast<const char*>(map);
		struct Unmap
		{
			QFile& f;
			uchar* m;
			~Unmap()
			{
				if (m)
					f.unmap(m);
			}
		} unmap{ file, map };
		if (n == 0)
			fail("no input", 0);
		qint64 i = ws(0);
		if (i >= n)
			fail("Json string is only whitespace", 0);
		i = ws(parseSomething(i, 0));
		if (i < n)
			fail("At end of valid JSON document, got something else instead of EOF", i);
		qint64 lastStart = 0;
		if (!chunks.empty())
		{
			lastStart = chunks.back().end;
			for (qint64 s = lastStart; s < n; ++s)
				if (strchr("[{\"tfn-0123456789", d[s]))
				{
					lastStart = s;
					break;
				}
		}
		chunks.push_back(Chunk{ lastStart, n, QString() });
		finished = true;
	}

	void addAllChunks() override
	{
		if (finished)
			return;
		if (warnTooManyChunks(chunkSize))
			return;
		try
		{
			parse();
		}
		catch (const Error& e)
		{
			nplx::messageBox("Error while parsing JSON",
				("Error while parsing JSON. Defaulting to same-size chunks.\nError message:\n" + e.message + " at position " + QString::number(e.pos)).toStdString(), true);
			chunks.clear();
			isObject = isArray = false;
			for (qint64 b = 0; b < file.size(); b += std::max<qint64>(chunkSize, 1))
				chunks.push_back(Chunk{ b, std::min(b + chunkSize, file.size()), QString() });
			finished = true;
		}
		for (Chunk& c : chunks)
			addPreview(c, g_settings.previewLength);
	}

	QByteArray readChunk(int i) override
	{
		chunkSelected = i;
		if (i >= static_cast<int>(chunks.size()))
			return QByteArray();
		const Chunk& c = chunks[static_cast<size_t>(i)];
		QByteArray out;
		const bool first = i == 0, last = i == static_cast<int>(chunks.size()) - 1;
		if (isObject && !first)
			out += '{';
		else if (isArray && !first)
			out += '[';
		out += readRange(c.start, c.end);
		if (isObject && !last)
			out += '}';
		else if (isArray && !last)
			out += ']';
		return out;
	}
};

std::unique_ptr<Chunker> g_chunker;

// ---------------------------------------------------------------------------------------------- the chunk panel

class ChunkPanel;
QPointer<ChunkPanel> g_panel;
FuncItem g_funcs[13];
constexpr int kChunkFormItem = 9;

class ChunkPanel : public QWidget
{
public:
	QTreeWidget* tree;

	ChunkPanel()
	{
		setObjectName(QStringLiteral("HugeFilesChunks"));
		auto* layout = new QVBoxLayout(this);
		auto* buttons = new QHBoxLayout;
		const char* names[] = { "Choose file", "First", "Previous", "Next", "Last" };
		const char* ids[] = { "chooseFile", "first", "previous", "next", "last" };
		for (int i = 0; i < 5; ++i)
		{
			auto* b = new QPushButton(QString::fromLatin1(names[i]), this);
			b->setObjectName(QString::fromLatin1(ids[i]));
			buttons->addWidget(b);
			connect(b, &QPushButton::clicked, this, [i] { g_funcs[i == 0 ? 0 : 3 + i]._pFunc(); });
		}
		layout->addLayout(buttons);
		tree = new QTreeWidget(this);
		tree->setObjectName(QStringLiteral("chunkTree"));
		tree->setHeaderHidden(true);
		layout->addWidget(tree, 1);
		connect(tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
			if (item->parent())
				openChunk(item->parent()->indexOfChild(item));
		});
	}

	void populate();
	void openChunk(int i);
};

// upstream ChunkForm.OpenChunk: the chunk in the document made for it (a new one the first time)
void openChunk(int i)
{
	Chunker* c = g_chunker.get();
	if (!c)
		return;
	if (c->buffName.isEmpty())
	{
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		c->buffName = QString::fromStdString(host().currentPath());
	}
	if (c->buffName != QString::fromStdString(host().currentPath()))
		return;
	const QByteArray text = c->readChunk(i);
	host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.constData()));
	if (g_panel)
		g_panel->populate();
}

void ChunkPanel::openChunk(int i) { ::openChunk(i); }

void ChunkPanel::populate()
{
	tree->clear();
	if (!g_chunker)
		return;
	auto* root = new QTreeWidgetItem(tree, { g_chunker->fname });
	for (size_t i = 0; i < g_chunker->chunks.size(); ++i)
	{
		const Chunk& c = g_chunker->chunks[i];
		auto* item = new QTreeWidgetItem(root, { g_settings.previewLength > 0 ? QStringLiteral("%1: %2...").arg(c.start).arg(c.preview) : QString::number(c.start) });
		if (static_cast<int>(i) == g_chunker->chunkSelected)
		{
			QFont f = item->font(0);
			f.setBold(true);
			item->setFont(0, f);
			tree->scrollToItem(item);
		}
	}
	root->setExpanded(true);
}

bool whineIfNoChunker()
{
	if (g_chunker)
		return false;
	nplx::messageBox("No file selected for HugeFiles", "No open file to chunk!", true);
	return true;
}

void openFile(const QString& fname)
{
	const bool isJson = (g_settings.parseJsonAsJson && fname.endsWith(QLatin1String(".json"))) || g_settings.parseNonJsonAsJson;
	if (!QFileInfo::exists(fname))
		return;
	QString buff = g_chunker ? g_chunker->buffName : QString();
	if (isJson)
		g_chunker = std::make_unique<JsonChunker>(fname, g_settings.minChunk, g_settings.maxChunk);
	else
		g_chunker = std::make_unique<TextChunker>(fname, g_settings.delimiter, g_settings.minChunk, g_settings.maxChunk);
	g_chunker->buffName = buff;
	if (g_panel)
		g_panel->populate();
}

void chooseFile()
{
	const QString fname = QFileDialog::getOpenFileName(mainWindow(), QStringLiteral("Open file for chunking with HugeFiles"), QString(),
		QStringLiteral("All files (*);;Text files (*.txt);;CSV files (*.csv);;JSON files (*.json)"));
	if (!fname.isEmpty())
		openFile(fname);
}

void firstChunk()
{
	if (whineIfNoChunker())
		return;
	if (g_chunker->chunks.empty())
		g_chunker->addChunk();
	if (g_chunker->chunkSelected != 0 && !g_chunker->chunks.empty())
		openChunk(0);
}

void previousChunk()
{
	if (whineIfNoChunker() || g_chunker->chunkSelected <= 0)
		return;
	openChunk(g_chunker->chunkSelected - 1);
}

void nextChunk()
{
	if (whineIfNoChunker())
		return;
	Chunker* c = g_chunker.get();
	if (c->chunkSelected == static_cast<int>(c->chunks.size()) - 1)
	{
		if (c->finished)
			return;
		c->addChunk();
	}
	if (c->chunkSelected + 1 < static_cast<int>(c->chunks.size()))
		openChunk(c->chunkSelected + 1);
}

void lastChunk()
{
	if (whineIfNoChunker())
		return;
	g_chunker->addAllChunks();
	if (!g_chunker->chunks.empty())
		openChunk(static_cast<int>(g_chunker->chunks.size()) - 1);
}

void openChunkForm()
{
	if (whineIfNoChunker())
		return;
	if (!g_panel)
	{
		g_panel = new ChunkPanel;
		static DockedWidgetData dock;
		dock.hClient = g_panel;
		dock.pszName = "Open chunk";
		dock.dlgID = kChunkFormItem;
		dock.uMask = DWS_DF_CONT_RIGHT;
		dock.pszModuleName = "HugeFiles.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		host().setMenuCheck(g_funcs[kChunkFormItem], true);
	}
	else if (!g_panel->isVisible())
	{
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		host().setMenuCheck(g_funcs[kChunkFormItem], true);
	}
	else
	{
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		host().setMenuCheck(g_funcs[kChunkFormItem], false);
	}
	g_panel->populate();
}

// ---------------------------------------------------------------------------------------- search and replace form

// .NET replacement ("$1", "${1}", "$$", "$0") -> Qt's
QString qtReplacement(const QString& r)
{
	QString out;
	for (int i = 0; i < r.size(); ++i)
	{
		if (r[i] == QLatin1Char('$') && i + 1 < r.size())
		{
			if (r[i + 1] == QLatin1Char('$'))
			{
				out += QLatin1Char('$');
				++i;
				continue;
			}
			static const QRegularExpression num(QStringLiteral("^(\\d+|\\{\\d+\\})"));
			const auto m = num.match(r.mid(i + 1));
			if (m.hasMatch())
			{
				QString g = m.captured(1);
				g.remove(QLatin1Char('{')).remove(QLatin1Char('}'));
				out += QLatin1Char('\\') + g;
				i += static_cast<int>(m.capturedLength());
				continue;
			}
		}
		if (r[i] == QLatin1Char('\\'))
			out += QStringLiteral("\\\\");
		else
			out += r[i];
	}
	return out;
}

class FindReplaceForm : public QDialog
{
public:
	QLineEdit *pattern, *replacement, *target;
	QCheckBox *regex, *ignoreCase, *overwrite;
	QTreeWidget* results;
	QLabel* count;

	FindReplaceForm() : QDialog(mainWindow())
	{
		setObjectName(QStringLiteral("HugeFilesFindReplace"));
		setWindowTitle(QStringLiteral("Find text in ") + g_chunker->fname);
		setModal(false);
		resize(520, 480);
		auto* layout = new QVBoxLayout(this);
		auto* form = new QFormLayout;
		pattern = new QLineEdit(this);
		pattern->setObjectName(QStringLiteral("pattern"));
		form->addRow(QStringLiteral("Find:"), pattern);
		regex = new QCheckBox(QStringLiteral("Regular expression"), this);
		regex->setObjectName(QStringLiteral("regex"));
		ignoreCase = new QCheckBox(QStringLiteral("Ignore case"), this);
		ignoreCase->setObjectName(QStringLiteral("ignoreCase"));
		auto* opts = new QHBoxLayout;
		opts->addWidget(regex);
		opts->addWidget(ignoreCase);
		form->addRow(opts);
		replacement = new QLineEdit(this);
		replacement->setObjectName(QStringLiteral("replacement"));
		form->addRow(QStringLiteral("Replace with:"), replacement);
		overwrite = new QCheckBox(QStringLiteral("Overwrite the original file"), this);
		overwrite->setObjectName(QStringLiteral("overwrite"));
		form->addRow(overwrite);
		target = new QLineEdit(this);
		target->setObjectName(QStringLiteral("target"));
		form->addRow(QStringLiteral("Write to file:"), target);
		layout->addLayout(form);
		auto* buttons = new QHBoxLayout;
		auto* search = new QPushButton(QStringLiteral("Search"), this);
		search->setObjectName(QStringLiteral("search"));
		search->setDefault(true);
		auto* replace = new QPushButton(QStringLiteral("Replace"), this);
		replace->setObjectName(QStringLiteral("replace"));
		buttons->addWidget(search);
		buttons->addWidget(replace);
		buttons->addStretch(1);
		layout->addLayout(buttons);
		count = new QLabel(this);
		count->setObjectName(QStringLiteral("count"));
		layout->addWidget(count);
		results = new QTreeWidget(this);
		results->setObjectName(QStringLiteral("results"));
		results->setHeaderHidden(true);
		layout->addWidget(results, 1);
		connect(search, &QPushButton::clicked, this, [this] { doSearch(); });
		connect(replace, &QPushButton::clicked, this, [this] { doReplace(); });
		connect(overwrite, &QCheckBox::toggled, target, &QWidget::setDisabled);
		connect(results, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) { go(item); });
	}

	QRegularExpression makeRegex() const
	{
		QString p = pattern->text();
		p.replace(QStringLiteral("\\r"), QStringLiteral("\r")).replace(QStringLiteral("\\n"), QStringLiteral("\n")).replace(QStringLiteral("\\t"), QStringLiteral("\t"));
		if (!regex->isChecked())
			p = QRegularExpression::escape(p);
		return QRegularExpression(p, ignoreCase->isChecked() ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption);
	}

	void doSearch()
	{
		const QRegularExpression re = makeRegex();
		if (!re.isValid() || pattern->text().isEmpty())
		{
			nplx::messageBox("Error during find/replace in chunk", ("The pattern is not valid: " + re.errorString()).toStdString(), true);
			return;
		}
		g_chunker->addAllChunks();
		if (g_panel)
			g_panel->populate();
		results->clear();
		int total = 0, shown = 0;
		for (size_t i = 0; i < g_chunker->chunks.size(); ++i)
		{
			const Chunk& c = g_chunker->chunks[i];
			const QByteArray bytes = g_chunker->readRange(c.start, c.end);
			const QString text = QString::fromUtf8(bytes);
			int chunkCount = 0;
			QList<std::pair<qint64, QString>> found;
			for (auto it = re.globalMatch(text); it.hasNext();)
			{
				const auto m = it.next();
				if (m.capturedLength() == 0)
					continue;
				if (chunkCount++ < 100)
					found << std::make_pair(static_cast<qint64>(text.left(m.capturedStart()).toUtf8().size()), m.captured());
			}
			if (found.isEmpty())
				continue;
			auto* node = new QTreeWidgetItem(results, { found.size() == chunkCount ? QStringLiteral("%1: %2 results").arg(c.start).arg(found.size())
																				 : QStringLiteral("%1: showing %2 of %3 results").arg(c.start).arg(found.size()).arg(chunkCount) });
			node->setData(0, Qt::UserRole, static_cast<int>(i));
			node->setData(0, Qt::UserRole + 1, qint64(0));
			for (const auto& [pos, value] : found)
			{
				auto* child = new QTreeWidgetItem(node, { QStringLiteral("%1: %2").arg(pos).arg(value) });
				child->setData(0, Qt::UserRole, static_cast<int>(i));
				child->setData(0, Qt::UserRole + 1, pos);
			}
			total += chunkCount;
			shown += static_cast<int>(found.size());
		}
		count->setText(shown < total ? QStringLiteral("Showing %1 of %2 results").arg(shown).arg(total) : QStringLiteral("Found %1 results").arg(total));
	}

	void go(QTreeWidgetItem* item)
	{
		const int idx = item->data(0, Qt::UserRole).toInt();
		qint64 pos = item->data(0, Qt::UserRole + 1).toLongLong();
		if (!g_chunker)
			return;
		if (!g_chunker->buffName.isEmpty() && g_chunker->buffName != QString::fromStdString(host().currentPath()))
		{
			const std::wstring w = nplx::widen(g_chunker->buffName.toStdString());
			host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str()));
		}
		if (g_chunker->chunkSelected != idx)
			openChunk(idx);
		// a JSON chunk after the first starts with its added bracket
		if (g_chunker->isJson() && idx > 0 && (static_cast<JsonChunker*>(g_chunker.get())->isArray || static_cast<JsonChunker*>(g_chunker.get())->isObject))
			++pos;
		host().sci(SCI_GOTOPOS, static_cast<WPARAM>(pos));
	}

	// upstream ReplaceButton_Click: every chunk replaced, written to another file or over the file
	void doReplace()
	{
		const QRegularExpression re = makeRegex();
		if (!re.isValid() || pattern->text().isEmpty())
			return;
		const QString original = g_chunker->fname;
		QString targetName;
		std::unique_ptr<QTemporaryFile> temp;
		if (overwrite->isChecked())
		{
			temp = std::make_unique<QTemporaryFile>(QFileInfo(original).absolutePath() + QStringLiteral("/hugefiles_XXXXXX"));
			if (!temp->open())
				return;
			targetName = temp->fileName();
			temp->close();
		}
		else
		{
			targetName = target->text();
			if (targetName.isEmpty())
				return nplx::messageBox("Invalid filename to replace to", "Either the original file must be overwritten or you must enter a valid file name to write to", true);
			if (QFileInfo::exists(targetName))
				return nplx::messageBox("Can't replace to existing filename", ("Can't replace to filename " + targetName + ", because a file with that name already exists.").toStdString(), true);
		}
		g_chunker->addAllChunks();
		QFile out(targetName);
		if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return nplx::messageBox("Error during find/replace in chunk", ("Could not write " + targetName).toStdString(), true);
		const QString after = qtReplacement(replacement->text());
		const bool json = g_chunker->isJson();
		const size_t count = g_chunker->chunks.size();
		for (size_t i = 0; i < count; ++i)
		{
			const Chunk& c = g_chunker->chunks[i];
			QString text = QString::fromUtf8(g_chunker->readRange(c.start, c.end));
			text.replace(re, after);
			out.write(text.toUtf8());
			if (json && i + 1 < count)
				out.write(",");
		}
		out.close();
		if (overwrite->isChecked())
		{
			g_chunker->file.close();
			QFile::remove(original);
			if (!QFile::rename(targetName, original))
				return nplx::messageBox("Could not overwrite original file", "Could not overwrite the original file. Make sure it's not being used by another process.", true);
			temp->setAutoRemove(false);
			const QString buff = g_chunker->buffName;
			openFile(original);
			g_chunker->buffName = buff;
		}
		nplx::messageBox("Find/replace successful!", ("Succeeded in performing find/replace and writing results to " + (overwrite->isChecked() ? original : targetName)).toStdString());
	}
};

QPointer<FindReplaceForm> g_findForm;

void openFindReplaceForm()
{
	if (whineIfNoChunker())
		return;
	if (g_findForm)
		g_findForm->deleteLater();
	g_findForm = new FindReplaceForm;
	g_findForm->setAttribute(Qt::WA_DeleteOnClose);
	g_findForm->show();
	g_findForm->pattern->setFocus();
}

void chunksToFolder()
{
	if (whineIfNoChunker())
		return;
	g_chunker->addAllChunks();
	const QString dir = QFileDialog::getExistingDirectory(mainWindow(), QStringLiteral("Folder for the chunks"), QFileInfo(g_chunker->fname).absolutePath());
	if (dir.isEmpty())
		return;
	const QString ext = QFileInfo(g_chunker->fname).suffix().isEmpty() ? QString() : QLatin1Char('.') + QFileInfo(g_chunker->fname).suffix();
	for (size_t i = 0; i < g_chunker->chunks.size(); ++i)
	{
		const qint64 start = g_chunker->chunks[i].start;
		QFile f(QStringLiteral("%1/chunk_%2%3").arg(dir).arg(start).arg(ext));
		if (f.exists() || !f.open(QIODevice::WriteOnly))
			return nplx::messageBox("Failed to write chunk to file",
				("Failed to create a file for chunk starting at position " + std::to_string(start) + ". No more chunks will be written to file.").c_str(), true);
		f.write(g_chunker->readChunk(static_cast<int>(i)));
	}
	nplx::messageBox("New folder created!", ("Succeeded in writing chunks to files in folder " + dir).toStdString());
}

void exitFile()
{
	if (g_panel)
	{
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		host().setMenuCheck(g_funcs[kChunkFormItem], false);
		g_panel->tree->clear();
	}
	g_chunker.reset();
	if (g_findForm)
		g_findForm->close();
}

void openSettings()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("HugeFilesSettings"));
	dlg.setWindowTitle(QStringLiteral("HugeFiles settings"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* form = new QFormLayout;
	auto* delimiter = new QLineEdit(g_settings.delimiter, &dlg);
	delimiter->setObjectName(QStringLiteral("delimiter"));
	delimiter->setToolTip(QStringLiteral("Delimiter for chunks. Leave blank to make all chunks the same length."));
	auto spin = [&](int v, const char* name) {
		auto* s = new QSpinBox(&dlg);
		s->setObjectName(QString::fromLatin1(name));
		s->setRange(0, 1 << 30);
		s->setValue(v);
		return s;
	};
	auto* minChunk = spin(g_settings.minChunk, "minChunk");
	auto* maxChunk = spin(g_settings.maxChunk, "maxChunk");
	auto* preview = spin(g_settings.previewLength, "previewLength");
	auto* infer = new QCheckBox(QStringLiteral("Infer the best delimiter and tolerance from the file"), &dlg);
	infer->setObjectName(QStringLiteral("autoInferBestDelimiterAndTolerance"));
	infer->setChecked(g_settings.autoInfer);
	auto* nonJson = new QCheckBox(QStringLiteral("Parse a file as JSON even if it doesn't have a .json extension"), &dlg);
	nonJson->setObjectName(QStringLiteral("parseNonJsonAsJson"));
	nonJson->setChecked(g_settings.parseNonJsonAsJson);
	auto* json = new QCheckBox(QStringLiteral("Parse .json files as JSON (valid JSON chunks)"), &dlg);
	json->setObjectName(QStringLiteral("parseJsonAsJson"));
	json->setChecked(g_settings.parseJsonAsJson);
	form->addRow(QStringLiteral("Delimiter:"), delimiter);
	form->addRow(QStringLiteral("Minimum chunk size:"), minChunk);
	form->addRow(QStringLiteral("Maximum chunk size:"), maxChunk);
	form->addRow(QStringLiteral("Preview length:"), preview);
	form->addRow(infer);
	form->addRow(nonJson);
	form->addRow(json);
	layout->addLayout(form);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_settings.delimiter = delimiter->text();
	g_settings.minChunk = minChunk->value();
	g_settings.maxChunk = maxChunk->value();
	g_settings.previewLength = preview->value();
	g_settings.autoInfer = infer->isChecked();
	g_settings.parseNonJsonAsJson = nonJson->isChecked();
	g_settings.parseJsonAsJson = json->isChecked();
	if (g_settings.minChunk > g_settings.maxChunk)
	{
		nplx::messageBox("Settings validation error", "minChunk can't be greater than maxChunk. Setting minChunk equal to maxChunk.", true);
		g_settings.minChunk = g_settings.maxChunk;
	}
	g_settings.save();
	if (g_chunker)
	{
		if (g_chunker->isJson())
		{
			const QString fname = g_chunker->fname, buff = g_chunker->buffName;
			g_chunker = std::make_unique<JsonChunker>(fname, g_settings.minChunk, g_settings.maxChunk);
			g_chunker->buffName = buff;
		}
		else
		{
			g_chunker->reset(g_settings.delimiter, g_settings.minChunk, g_settings.maxChunk);
			g_chunker->buffName.clear();
		}
		if (g_panel)
			g_panel->populate();
	}
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "By Mark Johnston Olson. Apache License 2.0.\nEasily view very large files, one chunk at a time.");
}

ShortcutKey g_kChoose{ false, true, true, 'F' };
ShortcutKey g_kSettings{ false, true, true, 'T' };
ShortcutKey g_kFirst{ false, true, false, VK_UP };
ShortcutKey g_kPrev{ false, true, false, VK_LEFT };
ShortcutKey g_kNext{ false, true, false, VK_RIGHT };
ShortcutKey g_kLast{ false, true, false, VK_DOWN };
ShortcutKey g_kForm{ false, true, true, 'H' };

FuncItem* menuItems()
{
	g_settings.load();
	struct Item
	{
		const char* name;
		PFUNCPLUGINCMD f;
		ShortcutKey* k;
	};
	const Item items[] = { { "&Choose file", chooseFile, &g_kChoose }, { "&Settings", openSettings, &g_kSettings }, { "E&xit file", exitFile, nullptr },
		{ nullptr, nullptr, nullptr }, { "&First chunk", firstChunk, &g_kFirst }, { "&Previous chunk", previousChunk, &g_kPrev },
		{ "&Next chunk", nextChunk, &g_kNext }, { "&Last chunk", lastChunk, &g_kLast }, { nullptr, nullptr, nullptr },
		{ "&Open chunk form", openChunkForm, &g_kForm }, { "Searc&h for text in file", openFindReplaceForm, nullptr },
		{ "Chunks to folde&r", chunksToFolder, nullptr }, { "A&bout", about, nullptr } };
	for (int i = 0; i < 13; ++i)
	{
		if (!items[i].name)
			continue;
		nplx::setItemName(g_funcs[i], items[i].name);
		g_funcs[i]._pFunc = items[i].f;
		g_funcs[i]._pShKey = items[i].k;
	}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
		return;
	if (n->nmhdr.code == NPPN_FILEBEFORECLOSE && g_chunker
		&& QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom))) == g_chunker->buffName)
		g_chunker->buffName.clear();
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests: a file chosen without the file dialog; the chunks' bounds
NPLX_PLUGIN_EXPORT void nplxHugeFilesOpen(const char* path) { openFile(QString::fromUtf8(path)); }
NPLX_PLUGIN_EXPORT int nplxHugeFilesChunks(long long* starts, long long* ends, int max)
{
	if (!g_chunker)
		return -1;
	const int n = static_cast<int>(g_chunker->chunks.size());
	for (int i = 0; i < n && i < max; ++i)
	{
		starts[i] = g_chunker->chunks[static_cast<size_t>(i)].start;
		ends[i] = g_chunker->chunks[static_cast<size_t>(i)].end;
	}
	return n;
}

NPLX_PLUGIN_ENTRY_POINTS("HugeFiles", menuItems(), 13, onNotify, onMessage)
