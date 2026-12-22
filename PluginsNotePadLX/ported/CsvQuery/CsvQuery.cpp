// CSV Query for NotePadLX
// Copyright (C) jokedst. GNU General Public License v3, see LICENSE.
// https://github.com/jokedst/CsvQuery
//
// CsvQuery 1.2.1 (C#) rewritten in C++ on the plugin kit and Qt, following upstream's sources:
//  - Main.cs: the same 6 menu items ("Toggle CSV Query window" Ctrl+Alt+C, checked while the window shows), the
//    "CSV Query" docking window at the bottom, opened with an analysis of the current file, manual parse settings
//    (the separator of the last manual parse of the same file, or the detected one), "List parsed files"
//    (SELECT * FROM sqlite_master), the settings saved at shutdown.
//  - Csv/CsvAnalyzer.cs, CsvSettings.cs, CsvColumnTypes.cs, CsvColumnAnalyzer.cs, W3CSettings.cs, XmlSettings.cs: the
//    detection of the separator (variance of the character counts per line, with and without quoted text), of
//    fixed-width columns, of W3C logs and (setting ParseXmlFiles) XML records; the parser (quotes, comment lines,
//    multi-line values) and the column types (integer, decimal with dot, comma or local separators, string), the
//    header detection ("significantly different" first line) and the safe column names.
//  - Database/SQLiteDataStorage.cs: one table T<n> per file in the SQLite database (":memory:" or the file of the
//    Database setting) with the same pragmas, the columns CHAR (or typed with DetectDbColumnTypes), the rows in
//    chunks of 10000, the view THIS on the table of the current file.
//  - Forms/QueryWindow.cs, ParseSettings.cs: the query box with the query history (<plugins config>/CsvQuery/
//    querycache.txt, kept to 900 of 1000 lines), Execute and Read File, the result grid with its context menu (Copy,
//    Copy with headers, Select All, Create new CSV..., Show row numbers), the Notepad++ theme colors (UseNppStyling).
//  - Settings.cs, PluginInfrastructure/SettingsBase.cs: "CsvQuery.ini" in the plugins config folder, the same
//    sections, keys, defaults, comments and values; the settings dialog with the same properties.
// NPLX: the database is the system SQLite (Qt Sql) instead of upstream's C# port of SQLite 3.7.7.1, so newer SQL
//       (window functions etc.) works; REAL values are shown as SQLite prints them (%.15g).
// NPLX: StorageProvider MSSQL (a local SQL Server with Windows integrated security) is not available: choosing it
//       reports the error and keeps SQLite, as upstream does when SQL Server cannot be reached.
// NPLX: reading a file and running a query happen on the GUI thread (upstream: a background task).
// NPLX: "Local" decimals use the system locale's decimal and group separators and currency symbol.
// NPLX: the generated CSV ("Create new CSV...") uses the new document's end of line and no UTF-8 BOM (upstream
//       wrote CR LF and its StreamWriter's BOM into the text); copied cells are separated by tabs, rows by LF.
// NPLX: no toolbar or tab icons (upstream's bitmaps are its own artwork); the About box is NotePadLX's, without the
//       debug-mode Test and Settings buttons.

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCompleter>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSpinBox>
#include <QComboBox>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QStringListModel>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "menuCmdID.h"
#include "nplx_port_info.h"

using nplx::host;

namespace
{
// ---------------------------------------------------------------------------------------------------------------
// Settings.cs + SettingsBase (CsvQuery.ini)

struct Settings
{
	bool DebugMode = false;
	QString Separators = QStringLiteral(",;|\\t");
	bool SaveQueryCache = true;
	QString DefaultSeparator = QStringLiteral(",");
	QChar DefaultQuoteChar = QLatin1Char('"');
	QString StorageProvider = QStringLiteral("SQLite"); // SQLite or MSSQL
	QString Database = QStringLiteral(":memory:");
	bool DetectDbColumnTypes = false;
	bool ConvertInitialZerosToNumber = false;
	int MaxIntegerStringLength = 10;
	bool UseNppStyling = false;
	bool UseOriginalColumnHeadersOnGeneratedCsv = true;
	bool ParseXmlFiles = false;

	enum class Type { Bool, String, Char, Enum, Int };
	struct Property
	{
		const char* name;
		const char* category;
		const char* description;
		Type type;
	};
	// in upstream's declaration order (the order of the ini sections)
	static const std::vector<Property>& properties()
	{
		static const std::vector<Property> props = {
			{"DebugMode", "General", "In debugmode extra diagnostics are output", Type::Bool},
			{"Separators", "General", "Separators that are detected automatically", Type::String},
			{"SaveQueryCache", "General", "Saves the query cache to disk between boots", Type::Bool},
			{"DefaultSeparator", "Generation", "Default separators when generating CSV", Type::String},
			{"DefaultQuoteChar", "Generation", "Default quote escape character when quotes exists inside text", Type::Char},
			{"StorageProvider", "SQL", "SQL provider for data storage", Type::Enum},
			{"Database", "SQL", "For SQLite a file path or ':memory:' for in-memory database. \r\nFor MSSQL name of database in local default instance (trusted connection)", Type::String},
			{"DetectDbColumnTypes", "SQL", "If true guesses the column types when creating database table", Type::Bool},
			{"ConvertInitialZerosToNumber", "General", "If true converts strings starting with zeroes (e.g. 0014) to numbers", Type::Bool},
			{"MaxIntegerStringLength", "General", "Maximum length of a numeric string before it's considered a string instead", Type::Int},
			{"UseNppStyling", "General", "Use colors from Notepad++ theme", Type::Bool},
			{"UseOriginalColumnHeadersOnGeneratedCsv", "Generation", "Use original headers when generating a new CSV (only works on THIS-queries)", Type::Bool},
			{"ParseXmlFiles", "General", "(Experimental) Read XML files and try to find line-similar entries", Type::Bool},
		};
		return props;
	}

	QString get(const QString& name) const
	{
		auto b = [](bool v) { return v ? QStringLiteral("True") : QStringLiteral("False"); };
		if (name == QLatin1String("DebugMode"))
			return b(DebugMode);
		if (name == QLatin1String("Separators"))
			return Separators;
		if (name == QLatin1String("SaveQueryCache"))
			return b(SaveQueryCache);
		if (name == QLatin1String("DefaultSeparator"))
			return DefaultSeparator;
		if (name == QLatin1String("DefaultQuoteChar"))
			return DefaultQuoteChar == QChar(0) ? QString() : QString(DefaultQuoteChar);
		if (name == QLatin1String("StorageProvider"))
			return StorageProvider;
		if (name == QLatin1String("Database"))
			return Database;
		if (name == QLatin1String("DetectDbColumnTypes"))
			return b(DetectDbColumnTypes);
		if (name == QLatin1String("ConvertInitialZerosToNumber"))
			return b(ConvertInitialZerosToNumber);
		if (name == QLatin1String("MaxIntegerStringLength"))
			return QString::number(MaxIntegerStringLength);
		if (name == QLatin1String("UseNppStyling"))
			return b(UseNppStyling);
		if (name == QLatin1String("UseOriginalColumnHeadersOnGeneratedCsv"))
			return b(UseOriginalColumnHeadersOnGeneratedCsv);
		if (name == QLatin1String("ParseXmlFiles"))
			return b(ParseXmlFiles);
		return {};
	}

	// TypeConverter.IsValid + ConvertFromString: an invalid value is ignored
	bool set(const QString& name, const QString& value)
	{
		const Property* p = nullptr;
		for (const Property& q : properties())
			if (name == QLatin1String(q.name))
				p = &q;
		if (!p)
			return false;
		bool* boolField = nullptr;
		if (name == QLatin1String("DebugMode"))
			boolField = &DebugMode;
		else if (name == QLatin1String("SaveQueryCache"))
			boolField = &SaveQueryCache;
		else if (name == QLatin1String("DetectDbColumnTypes"))
			boolField = &DetectDbColumnTypes;
		else if (name == QLatin1String("ConvertInitialZerosToNumber"))
			boolField = &ConvertInitialZerosToNumber;
		else if (name == QLatin1String("UseNppStyling"))
			boolField = &UseNppStyling;
		else if (name == QLatin1String("UseOriginalColumnHeadersOnGeneratedCsv"))
			boolField = &UseOriginalColumnHeadersOnGeneratedCsv;
		else if (name == QLatin1String("ParseXmlFiles"))
			boolField = &ParseXmlFiles;
		if (boolField)
		{
			const QString v = value.trimmed();
			if (v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
				*boolField = true;
			else if (v.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0)
				*boolField = false;
			else
				return false;
			return true;
		}
		if (name == QLatin1String("Separators"))
			Separators = value;
		else if (name == QLatin1String("DefaultSeparator"))
			DefaultSeparator = value;
		else if (name == QLatin1String("Database"))
			Database = value;
		else if (name == QLatin1String("DefaultQuoteChar"))
		{
			if (value.size() != 1)
				return false;
			DefaultQuoteChar = value.at(0);
		}
		else if (name == QLatin1String("StorageProvider"))
		{
			const QString v = value.trimmed();
			if (v.compare(QLatin1String("SQLite"), Qt::CaseInsensitive) == 0)
				StorageProvider = QStringLiteral("SQLite");
			else if (v.compare(QLatin1String("MSSQL"), Qt::CaseInsensitive) == 0)
				StorageProvider = QStringLiteral("MSSQL");
			else
				return false;
		}
		else if (name == QLatin1String("MaxIntegerStringLength"))
		{
			bool ok = false;
			const int v = value.trimmed().toInt(&ok);
			if (!ok)
				return false;
			MaxIntegerStringLength = v;
		}
		return true;
	}

	static QString iniPath() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/CsvQuery.ini"); }

	void readFromIniFile()
	{
		QFile f(iniPath());
		if (!f.open(QIODevice::ReadOnly))
			return;
		std::map<QString, std::map<QString, QString>> sections;
		QString section;
		for (QString line : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
		{
			if (line.endsWith(QLatin1Char('\r')))
				line.chop(1);
			const QString t = line.trimmed();
			if (t.startsWith(QLatin1Char('[')) && t.endsWith(QLatin1Char(']')))
			{
				section = t.mid(1, t.size() - 2).trimmed();
				continue;
			}
			if (t.isEmpty() || t.startsWith(QLatin1Char(';')))
				continue;
			const qsizetype eq = line.indexOf(QLatin1Char('='));
			if (eq <= 0)
				continue;
			// GetPrivateProfileSection: the key=value text as it is
			sections[section.toLower()].emplace(line.left(eq), line.mid(eq + 1));
		}
		for (const Property& p : properties())
		{
			const auto s = sections.find(QString::fromLatin1(p.category).toLower());
			if (s == sections.end())
				continue;
			const auto v = s->second.find(QString::fromLatin1(p.name));
			if (v != s->second.end() && !v->second.isEmpty())
				set(QString::fromLatin1(p.name), v->second);
		}
	}

	bool saveToIniFile() const
	{
		QDir().mkpath(QFileInfo(iniPath()).absolutePath());
		QFile f(iniPath());
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		QString out = QStringLiteral("; CsvQuery settings file\n");
		QStringList cats;
		for (const Property& p : properties())
			if (!cats.contains(QString::fromLatin1(p.category)))
				cats << QString::fromLatin1(p.category);
		for (const QString& cat : cats)
		{
			out += QStringLiteral("\n[%1]\n").arg(cat);
			std::vector<const Property*> props;
			for (const Property& p : properties())
				if (cat == QLatin1String(p.category))
					props.push_back(&p);
			std::sort(props.begin(), props.end(), [](const Property* a, const Property* b) {
				return QString::fromLatin1(a->name).compare(QString::fromLatin1(b->name), Qt::CaseInsensitive) < 0;
			});
			for (const Property* p : props)
			{
				out += QStringLiteral("; ") + QString::fromUtf8(p->description).replace(QStringLiteral("\r\n"), QStringLiteral("\n; ")) + QLatin1Char('\n');
				out += QString::fromLatin1(p->name) + QLatin1Char('=') + get(QString::fromLatin1(p->name)) + QLatin1Char('\n');
			}
		}
		f.write(out.toUtf8());
		return true;
	}

	bool operator==(const Settings& o) const
	{
		for (const Property& p : properties())
			if (get(QString::fromLatin1(p.name)) != o.get(QString::fromLatin1(p.name)))
				return false;
		return true;
	}
};

Settings& settings()
{
	static Settings s;
	return s;
}

QWidget* mainWindow()
{
	return static_cast<QWidget*>(host().data()._nppHandle);
}

void message(const QString& text, const QString& title = QStringLiteral("CSV Query"))
{
	nplx::messageBox(title.toStdString(), text.toStdString(), title != QLatin1String("CSV Query"));
}

const QString kErrorTitle = QStringLiteral("CSV Query Error");

// Extensions.Unescape
QChar unescape(const QString& escaped)
{
	if (escaped == QLatin1String("\\t"))
		return QLatin1Char('\t');
	return escaped.isEmpty() ? QChar(0) : escaped.at(0);
}

QString commonPrefix(const QString& a, const QString& b)
{
	const qsizetype min = std::min(a.size(), b.size());
	qsizetype common = 0;
	while (common < min && a.at(common) == b.at(common))
		common++;
	return a.left(common);
}

QString commonSuffix(const QString& a, const QString& b)
{
	qsizetype apos = a.size() - 1;
	const qsizetype diff = b.size() - a.size();
	while (apos >= 0 && apos + diff >= 0 && a.at(apos) == b.at(apos + diff))
		apos--;
	apos++;
	return a.mid(apos);
}

// a Dictionary<K, V> that iterates in insertion order (as .NET's does while nothing is removed)
template<typename K, typename V>
class OrderedMap
{
public:
	V& operator[](const K& k)
	{
		auto it = _index.find(k);
		if (it != _index.end())
			return _items[it->second].second;
		_index.emplace(k, _items.size());
		_items.emplace_back(k, V());
		return _items.back().second;
	}
	const V* find(const K& k) const
	{
		auto it = _index.find(k);
		return it == _index.end() ? nullptr : &_items[it->second].second;
	}
	bool contains(const K& k) const { return _index.count(k) > 0; }
	const std::vector<std::pair<K, V>>& items() const { return _items; }
	size_t size() const { return _items.size(); }

private:
	std::map<K, size_t> _index;
	std::vector<std::pair<K, V>> _items;
};

struct CharKey
{
	char16_t c;
	bool operator<(const CharKey& o) const { return c < o.c; }
};

// ---------------------------------------------------------------------------------------------------------------
// Csv/CsvSettings.cs (+ W3CSettings, XmlSettings)

using Row = QStringList;

struct CsvSettings
{
	QChar Separator;
	QChar CommentCharacter;
	std::optional<std::vector<int>> FieldWidths;
	std::optional<bool> HasHeader;
	QStringList FieldNames;
	bool hasFieldNames = false;
	bool UseQuotes = true;
	QString xmlLineElement; // XmlSettings: the element of one line

	CsvSettings() = default;
	CsvSettings(QChar separator, bool useQuotes, QChar commentChar, std::optional<bool> hasHeader, std::optional<std::vector<int>> fieldWidths = std::nullopt)
		: Separator(separator), CommentCharacter(commentChar), FieldWidths(std::move(fieldWidths)), HasHeader(hasHeader), UseQuotes(useQuotes)
	{
	}

	std::vector<Row> parse(const QString& text) const
	{
		if (!xmlLineElement.isEmpty())
			return parseXml(text);
		if (!FieldWidths)
			return parseCustom(text);
		return parseFixed(text);
	}

	// ParseCustom: char by char, quoted values over several lines
	std::vector<Row> parseCustom(const QString& text) const
	{
		std::vector<Row> rows;
		bool inQuotes = false;
		qsizetype quoteEnd = 0;
		Row cols;
		QString sb;
		const QChar qualifier = UseQuotes ? QLatin1Char('"') : QChar(0);
		auto trimEnd = [&](QString& s, qsizetype stopAt) {
			qsizetype i = s.size() - 1;
			for (; i >= stopAt; i--)
				if (!s.at(i).isSpace())
					break;
			if (i < s.size() - 1)
				s.truncate(i + 1);
		};
		auto addCol = [&] {
			trimEnd(sb, quoteEnd);
			cols << sb;
			sb.clear();
			quoteEnd = 0;
		};
		const qsizetype n = text.size();
		for (qsizetype p = 0; p < n; ++p)
		{
			const QChar c = text.at(p);
			const QChar peek = p + 1 < n ? text.at(p + 1) : QChar(0xFFFF);
			if (c == QLatin1Char('\n') || c == QLatin1Char('\r'))
			{
				if (c == QLatin1Char('\r') && peek == QLatin1Char('\n'))
					++p;
				if (inQuotes)
				{
					if (c == QLatin1Char('\r'))
						sb += QLatin1Char('\r');
					sb += QLatin1Char('\n');
				}
				else
				{
					if (!cols.isEmpty() || !sb.isEmpty())
						addCol();
					if (!cols.isEmpty())
						rows.push_back(cols);
					cols.clear();
				}
			}
			else if (sb.isEmpty() && !inQuotes)
			{
				if (c == qualifier)
					inQuotes = true;
				else if (c == Separator)
					addCol();
				else if (c.isSpace())
				{
					// leading whitespace is ignored
				}
				else if (c == CommentCharacter)
				{
					// to the end of the line
					do
						++p;
					while (p < n && text.at(p) != QLatin1Char('\n'));
				}
				else
					sb += c;
			}
			else if (c == Separator)
			{
				if (inQuotes)
					sb += Separator;
				else
					addCol();
			}
			else if (c == qualifier)
			{
				if (inQuotes)
				{
					if (peek == qualifier)
					{
						++p;
						sb += qualifier;
					}
					else
					{
						inQuotes = false;
						quoteEnd = sb.size();
					}
				}
				else
					sb += c;
			}
			else
				sb += c;
		}
		if (!cols.isEmpty() || !sb.isEmpty())
			addCol();
		if (!cols.isEmpty())
			rows.push_back(cols);
		return rows;
	}

	// ParseVB with fixed widths (TextFieldParser: blank and comment lines skipped, values trimmed; a width <= 0 is
	// the rest of the line)
	std::vector<Row> parseFixed(const QString& text) const
	{
		if (FieldWidths->empty())
			throw std::runtime_error("No field widths were given for the fixed-width file");
		std::vector<Row> rows;
		for (QString line : text.split(QLatin1Char('\n')))
		{
			if (line.endsWith(QLatin1Char('\r')))
				line.chop(1);
			if (line.trimmed().isEmpty())
				continue;
			if (CommentCharacter != QChar(0) && line.trimmed().startsWith(CommentCharacter))
				continue;
			Row row;
			qsizetype pos = 0;
			for (const int w : *FieldWidths)
			{
				if (w <= 0)
				{
					row << line.mid(pos).trimmed();
					pos = line.size();
					break;
				}
				row << line.mid(pos, w).trimmed();
				pos += w;
			}
			rows.push_back(row);
		}
		return rows;
	}

	std::vector<Row> parseXml(const QString& text) const
	{
		std::vector<Row> rows;
		QXmlStreamReader reader(text);
		std::optional<Row> values;
		int inColumn = -1;
		int lineDepth = -1;
		int depth = -1;
		while (!reader.atEnd())
		{
			reader.readNext();
			if (reader.isStartElement())
			{
				depth++;
				const QString name = reader.name().toString();
				if (name == xmlLineElement && !values)
				{
					values = Row();
					for (qsizetype i = 0; i < FieldNames.size(); ++i)
						*values << QString();
					lineDepth = depth;
				}
				else if (values && inColumn == -1)
				{
					inColumn = -1;
					for (qsizetype i = 0; i < FieldNames.size(); ++i)
						if (FieldNames.at(i).compare(name, Qt::CaseInsensitive) == 0)
						{
							inColumn = static_cast<int>(i);
							break;
						}
				}
			}
			else if (reader.isCharacters() && !reader.isWhitespace())
			{
				if (inColumn != -1 && values)
					(*values)[inColumn] += reader.text().toString();
			}
			else if (reader.isEndElement())
			{
				if (reader.name().toString() == xmlLineElement && depth == lineDepth && values)
				{
					rows.push_back(*values);
					values.reset();
				}
				else if (depth == lineDepth + 1)
					inColumn = -1;
				depth--;
			}
		}
		return rows;
	}

	// Escape: quoted when it has the separator, a line break or a quote, or leading / trailing white space
	QString escape(const QString& text) const
	{
		if (text.isEmpty())
			return text;
		if (!text.contains(Separator) && !text.contains(QLatin1Char('\r')) && !text.contains(QLatin1Char('\n')) && !text.contains(QLatin1Char('"'))
			&& !text.at(0).isSpace() && !text.at(text.size() - 1).isSpace())
			return text;
		return QLatin1Char('"') + QString(text).replace(QStringLiteral("\""), QStringLiteral("\"\"")) + QLatin1Char('"');
	}
};

// XmlSettings.TryAnalyze
bool tryAnalyzeXml(const QString& text, CsvSettings& result)
{
	struct ElementFacts
	{
		QString Name;
		int Count = 0;
		QStringList SubElements;
	};
	OrderedMap<QString, ElementFacts> elems; // keys lower case (OrdinalIgnoreCase)
	QXmlStreamReader reader(text);
	QStringList parents;
	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.hasError())
			break;
		if (reader.isStartElement())
		{
			const QString name = reader.name().toString();
			if (!parents.isEmpty())
			{
				QStringList& siblings = elems[parents.last().toLower()].SubElements;
				if (!siblings.contains(name))
					siblings << name;
			}
			ElementFacts& elem = elems[name.toLower()];
			if (elem.Name.isEmpty())
				elem.Name = name;
			elem.Count++;
			parents << name;
		}
		else if (reader.isEndElement() && !parents.isEmpty())
			parents.removeLast();
	}
	const ElementFacts* best = nullptr;
	for (const auto& [key, e] : elems.items())
		if (e.Count > 1 && e.SubElements.size() > 1 && (!best || e.Count > best->Count))
			best = &e;
	if (!best)
		return false;
	result = CsvSettings();
	result.xmlLineElement = best->Name;
	result.FieldNames = best->SubElements;
	result.hasFieldNames = true;
	result.Separator = QLatin1Char('<');
	result.HasHeader = false;
	return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Csv/CsvAnalyzer.cs

std::optional<CsvSettings> detectW3C(const QString& csvString)
{
	if (!csvString.startsWith(QLatin1Char('#')))
		return std::nullopt;
	static const QRegularExpression header(QStringLiteral("^#([^:]*):\\s*(.*)$"));
	std::map<QString, QString> headers; // InvariantCultureIgnoreCase: keys lower case
	const QStringList lines = csvString.split(QLatin1Char('\n'));
	QString line;
	bool haveLine = false;
	for (QString l : lines)
	{
		if (l.endsWith(QLatin1Char('\r')))
			l.chop(1);
		const auto m = header.match(l);
		if (!m.hasMatch())
		{
			line = l;
			haveLine = true;
			break;
		}
		const QString key = m.captured(1).toLower();
		if (headers.count(key))
			throw std::runtime_error("An item with the same key has already been added");
		headers[key] = m.captured(2);
	}
	if (!headers.count(QStringLiteral("version")) || !headers.count(QStringLiteral("fields")) || !haveLine)
		return std::nullopt;
	CsvSettings result;
	result.CommentCharacter = QLatin1Char('#');
	result.HasHeader = false;
	static const QRegularExpression ws(QStringLiteral("\\s"));
	result.FieldNames = headers[QStringLiteral("fields")].split(ws);
	result.hasFieldNames = true;
	int spaces = 0, tabs = 0;
	for (const QChar t : line)
	{
		if (t == QLatin1Char(' '))
			spaces++;
		if (t == QLatin1Char('\t'))
			tabs++;
	}
	const int fields = static_cast<int>(result.FieldNames.size());
	if (tabs == fields - 1)
		result.Separator = QLatin1Char('\t');
	else if (spaces == fields - 1)
		result.Separator = QLatin1Char(' ');
	else if (tabs > spaces && tabs < fields)
		result.Separator = QLatin1Char('\t');
	else if (spaces < fields && spaces > 1)
		result.Separator = QLatin1Char(' ');
	else
		return std::nullopt;
	return result;
}

QChar getSeparatorFromVariance(const OrderedMap<CharKey, float>& variances, const OrderedMap<CharKey, int>& occurrences, int lineCount, int& uncertancy)
{
	const QString preferred = QString(settings().Separators).replace(QStringLiteral("\\t"), QStringLiteral("\t"));
	uncertancy = 0;
	auto occ = [&](CharKey k) { return *occurrences.find(k); };
	auto isPreferred = [&](CharKey k) { return preferred.contains(QChar(k.c)); };

	// the preferred separators with no variance, the most frequent one
	std::optional<CharKey> separator;
	int bestOcc = -1;
	for (const auto& [k, v] : variances.items())
		if (v == 0.0f && isPreferred(k) && occ(k) > bestOcc)
		{
			separator = k;
			bestOcc = occ(k);
		}
	if (separator)
		return QChar(separator->c);
	uncertancy++;

	std::vector<std::pair<CharKey, float>> sorted = variances.items();
	std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
	std::vector<std::pair<CharKey, float>> onAllLines;
	for (const auto& kv : sorted)
		if (occ(kv.first) >= lineCount)
			onAllLines.push_back(kv);
	// the best char that is on all lines, if it is a preferred separator
	if (!onAllLines.empty() && isPreferred(onAllLines[0].first))
		return QChar(onAllLines[0].first.c);
	uncertancy++;
	// the second best
	if (onAllLines.size() > 1 && isPreferred(onAllLines[1].first))
		return QChar(onAllLines[1].first.c);
	uncertancy++;
	// any char with no variance, at least 2 per line
	separator.reset();
	bestOcc = -1;
	for (const auto& [k, v] : variances.items())
		if (v == 0.0f && occ(k) >= lineCount * 2 && occ(k) > bestOcc)
		{
			separator = k;
			bestOcc = occ(k);
		}
	if (separator)
		return QChar(separator->c);
	uncertancy++;
	return QChar(0);
}

CsvSettings analyze(const QString& csvString)
{
	if (auto w3c = detectW3C(csvString))
		return *w3c;
	CsvSettings xml;
	if (settings().ParseXmlFiles && tryAnalyzeXml(csvString, xml))
		return xml;

	int lineCount = 0, linesQuoted = 0;
	std::vector<OrderedMap<CharKey, int>> frequencies;
	OrderedMap<CharKey, int> occurrences;
	std::vector<OrderedMap<CharKey, int>> frequenciesQuoted;
	OrderedMap<CharKey, int> occurrencesQuoted;
	OrderedMap<int, int> bigSpaces;
	bool inQuotes = false;
	OrderedMap<CharKey, int> letterFrequencyQuoted;

	// StringReader.ReadLine: CR, LF or CR LF
	QStringList lines;
	{
		qsizetype start = 0;
		const qsizetype n = csvString.size();
		for (qsizetype i = 0; i < n; ++i)
		{
			const QChar c = csvString.at(i);
			if (c == QLatin1Char('\r') || c == QLatin1Char('\n'))
			{
				lines << csvString.mid(start, i - start);
				if (c == QLatin1Char('\r') && i + 1 < n && csvString.at(i + 1) == QLatin1Char('\n'))
					++i;
				start = i + 1;
			}
		}
		if (start < n)
			lines << csvString.mid(start);
	}
	for (const QString& line : lines)
	{
		if (line.isEmpty())
			continue;
		OrderedMap<CharKey, int> letterFrequency;
		int spaces = 0, i = 0;
		for (const QChar c : line)
		{
			const CharKey k{c.unicode()};
			letterFrequency[k]++;
			occurrences[k]++;
			if (c == QLatin1Char('"'))
				inQuotes = !inQuotes;
			else if (!inQuotes)
			{
				letterFrequencyQuoted[k]++;
				occurrencesQuoted[k]++;
			}
			if (c == QLatin1Char(' '))
			{
				if (++spaces >= 2)
					bigSpaces[i]++;
			}
			else
				spaces = 0;
			i++;
		}
		frequencies.push_back(letterFrequency);
		if (!inQuotes)
		{
			frequenciesQuoted.push_back(letterFrequencyQuoted);
			letterFrequencyQuoted = OrderedMap<CharKey, int>();
			linesQuoted++;
		}
		if (lineCount++ > 20)
			break;
	}

	auto variancesOf = [&](const OrderedMap<CharKey, int>& occ, const std::vector<OrderedMap<CharKey, int>>& freqs, int count) {
		OrderedMap<CharKey, float> variances;
		for (const auto& [c, total] : occ.items())
		{
			const float mean = static_cast<float>(total) / static_cast<float>(count);
			float variance = 0;
			for (const auto& frequency : freqs)
			{
				const int* f = frequency.find(c);
				const float d = static_cast<float>(f ? *f : 0) - mean;
				variance += d * d;
			}
			variance /= static_cast<float>(lineCount);
			variances[c] = variance;
		}
		return variances;
	};
	const OrderedMap<CharKey, float> variances = variancesOf(occurrences, frequencies, lineCount);
	const OrderedMap<CharKey, float> variancesQuoted = variancesOf(occurrencesQuoted, frequenciesQuoted, linesQuoted);

	CsvSettings result;
	int uncertancy = 0, uncertancyQuoted = 0;
	result.Separator = getSeparatorFromVariance(variances, occurrences, lineCount, uncertancy);
	const QChar separatorQuoted = getSeparatorFromVariance(variancesQuoted, occurrencesQuoted, linesQuoted, uncertancyQuoted);
	if (uncertancyQuoted < uncertancy)
		result.Separator = separatorQuoted;
	else if (uncertancy < uncertancyQuoted || (uncertancy == uncertancyQuoted && lineCount > linesQuoted))
		result.UseQuotes = false;
	if (result.Separator != QChar(0))
		return result;

	// a fixed-width file? the positions with two spaces on all lines
	std::vector<int> commonSpace;
	for (const auto& [pos, count] : bigSpaces.items())
		if (count == lineCount)
			commonSpace.push_back(pos);
	std::stable_sort(commonSpace.begin(), commonSpace.end());
	int lastvalue = 0, lastStart = 0;
	std::vector<int> widths;
	for (const int space : commonSpace)
	{
		if (space != lastvalue + 1)
		{
			widths.push_back(space - lastStart);
			lastStart = space;
		}
		lastvalue = space;
	}
	if (widths.size() < 3)
		return result;
	widths.push_back(-1);
	result.FieldWidths = widths;
	return result;
}

// ---------------------------------------------------------------------------------------------------------------
// Csv/CsvColumnAnalyzer.cs, CsvColumnTypes.cs

enum class ColumnType { Empty = 0, Integer = 1, Decimal = 2, String = 4 };
enum DecimalTypes : unsigned char { DecNone = 0, DecInvariant = 1, DecComma = 2, DecLocal = 4, DecAny = 7 };

// long.TryParse (NumberStyles.Integer: white space around, a leading sign)
bool tryParseLong(const QString& s, qint64& out)
{
	const QString t = s.trimmed();
	if (t.isEmpty())
		return false;
	qsizetype i = 0;
	if (t.at(0) == QLatin1Char('+') || t.at(0) == QLatin1Char('-'))
		i = 1;
	if (i >= t.size())
		return false;
	for (qsizetype j = i; j < t.size(); ++j)
		if (t.at(j) < QLatin1Char('0') || t.at(j) > QLatin1Char('9'))
			return false;
	bool ok = false;
	out = t.toLongLong(&ok);
	return ok;
}

// decimal.TryParse with NumberStyles.Number: white space around, a leading or trailing sign, a decimal point,
// group separators after the first digit
bool tryParseDecimal(QString s, const QString& decimalSep, const QString& groupSep, const QString& currency = QString())
{
	s = s.trimmed();
	if (!currency.isEmpty())
	{
		if (s.startsWith(currency))
			s = s.mid(currency.size()).trimmed();
		else if (s.endsWith(currency))
			s = s.left(s.size() - currency.size()).trimmed();
	}
	if (s.isEmpty())
		return false;
	bool sign = false;
	if (s.startsWith(QLatin1Char('-')) || s.startsWith(QLatin1Char('+')))
	{
		s = s.mid(1);
		sign = true;
	}
	if (!sign && (s.endsWith(QLatin1Char('-')) || s.endsWith(QLatin1Char('+'))))
		s.chop(1);
	bool digits = false, decimal = false;
	qsizetype i = 0;
	while (i < s.size())
	{
		const QChar c = s.at(i);
		if (c.isDigit() && c.unicode() < 128)
		{
			digits = true;
			++i;
		}
		else if (!decimal && s.mid(i).startsWith(decimalSep))
		{
			decimal = true;
			i += decimalSep.size();
		}
		else if (!decimal && digits && !groupSep.isEmpty() && s.mid(i).startsWith(groupSep))
			i += groupSep.size();
		else
			return false;
	}
	return digits;
}

struct CsvColumnAnalyzer
{
	ColumnType DataType = ColumnType::Empty;
	unsigned char DecimalType = DecAny;
	int MinSize = 0;
	int MaxSize = 0;
	bool Nullable = false;
	QString Prefix, Suffix;
	int ValuesAnalyzed = 1;
	qint64 MinInteger = 0, MaxInteger = 0;
	QString Name;
	QString commonStrings[10];
	bool commonSet[10] = {};
	bool tooManyStrings = false;

	QString creationString() const { return commonStrings[0]; }

	explicit CsvColumnAnalyzer(const QString& csvText)
	{
		commonStrings[0] = Prefix = Suffix = csvText;
		commonSet[0] = true;
		if (csvText.trimmed().isEmpty())
		{
			DataType = ColumnType::Empty;
			Nullable = true;
			return;
		}
		MinSize = MaxSize = static_cast<int>(csvText.size());
		qint64 iout = 0;
		if (tryParseLong(csvText, iout))
		{
			if ((!settings().ConvertInitialZerosToNumber && csvText.startsWith(QLatin1Char('0')) && csvText.size() > 1)
				|| settings().MaxIntegerStringLength < csvText.size())
				DataType = ColumnType::String;
			else
			{
				DataType = ColumnType::Integer;
				MinInteger = MaxInteger = iout;
			}
		}
		else if (isDecimal(csvText, DecAny))
			DataType = ColumnType::Decimal;
		else
			DataType = ColumnType::String;
	}

	bool isSingleValue() const { return !commonSet[1]; }
	bool isNumeric() const { return DataType == ColumnType::Integer || DataType == ColumnType::Decimal; }

	bool isDecimal(const QString& text, unsigned char updated)
	{
		if ((updated & DecInvariant) && tryParseDecimal(text, QStringLiteral("."), QStringLiteral(" ")))
		{
			DecimalType = DecInvariant;
			return true;
		}
		if ((updated & DecComma) && tryParseDecimal(text, QStringLiteral(","), QStringLiteral(" ")))
		{
			DecimalType = DecComma;
			return true;
		}
		const QLocale loc = QLocale::system();
		if ((updated & DecLocal) && tryParseDecimal(text, loc.decimalPoint(), loc.groupSeparator(), loc.currencySymbol()))
		{
			DecimalType = DecLocal;
			return true;
		}
		return false;
	}

	void update(const QString& csvText)
	{
		const bool nullable = csvText.isEmpty();
		if (!nullable)
		{
			qint64 iout = 0;
			if (DataType <= ColumnType::Integer && tryParseLong(csvText, iout))
			{
				if ((!settings().ConvertInitialZerosToNumber && csvText.startsWith(QLatin1Char('0')) && csvText.size() > 1)
					|| settings().MaxIntegerStringLength < csvText.size())
					DataType = ColumnType::String;
				else if (DataType == ColumnType::Integer)
				{
					MinInteger = std::min(MinInteger, iout);
					MaxInteger = std::max(MaxInteger, iout);
				}
				else
				{
					MinInteger = MaxInteger = iout;
					DataType = ColumnType::Integer;
				}
			}
			else if (DataType <= ColumnType::Decimal && isDecimal(csvText, DecimalType))
				DataType = ColumnType::Decimal;
			else
				DataType = ColumnType::String;
		}
		MaxSize = std::max(MaxSize, static_cast<int>(csvText.size()));
		MinSize = std::min(MinSize, static_cast<int>(csvText.size()));
		Nullable = Nullable || nullable;
		Prefix = commonPrefix(Prefix, csvText);
		Suffix = commonSuffix(Suffix, csvText);
		addValue(csvText);
		ValuesAnalyzed++;
	}

	// the _commonStrings loop: the first 10 distinct values
	void addValue(const QString& s)
	{
		if (tooManyStrings)
			return;
		int i = 0;
		for (; i < 10 && !(commonSet[i] && commonStrings[i] == s); i++)
			if (!commonSet[i])
			{
				commonStrings[i] = s;
				commonSet[i] = true;
				break;
			}
		if (i == 10)
			tooManyStrings = true;
	}

	void update(const CsvColumnAnalyzer& other)
	{
		DataType = other.DataType > DataType ? other.DataType : DataType;
		MaxSize = std::max(MaxSize, other.MaxSize);
		MinSize = std::min(MinSize, other.MinSize);
		Nullable = Nullable || other.Nullable;
		Prefix = commonPrefix(Prefix, other.Prefix);
		Suffix = commonSuffix(Suffix, other.Suffix);
		DecimalType &= other.DecimalType;
		if (DataType == ColumnType::Decimal && DecimalType == DecNone)
			DataType = ColumnType::String;
		if (DataType == ColumnType::Integer && other.DataType == ColumnType::Integer)
		{
			if (other.MaxInteger > MaxInteger)
				MaxInteger = other.MaxInteger;
			if (other.MinInteger < MinInteger)
				MinInteger = other.MinInteger;
		}
		if (other.commonSet[0])
			addValue(other.commonStrings[0]);
		ValuesAnalyzed++;
	}

	bool isSignificantlyDifferent(const CsvColumnAnalyzer& head) const
	{
		if (head.DataType == ColumnType::String && DataType != ColumnType::String)
			return true;
		if (head.DataType == ColumnType::Empty && Nullable)
			return false;
		if (head.isNumeric() && isNumeric())
			return false;
		if (isSingleValue())
			return head.creationString() != creationString();
		if (!Prefix.isEmpty())
			return !head.creationString().startsWith(Prefix);
		if (!Suffix.isEmpty())
			return !head.creationString().endsWith(Suffix);
		if (!tooManyStrings && ValuesAnalyzed > 30)
		{
			bool found = false;
			for (int i = 0; i < 10; ++i)
				if (commonSet[i] && commonStrings[i] == head.commonStrings[0])
					found = true;
			if (!found)
				return true;
		}
		if (MaxSize < 10 && head.MaxSize > 20)
			return true;
		if (MinSize > 20 && head.MaxSize < 10)
			return true;
		return false;
	}
};

struct CsvColumnTypes
{
	bool HasHeader = false;
	std::vector<CsvColumnAnalyzer> Columns;
	QList<QPair<QString, QString>> ColumnUnsafeNames; // safe -> original

	CsvColumnTypes(const std::vector<Row>& data, const CsvSettings& csvSettings)
	{
		if (data.empty())
			throw std::runtime_error("No data to analyze");
		std::vector<CsvColumnAnalyzer> headerTypes;
		for (const QString& column : data[0])
			headerTypes.emplace_back(column);
		size_t first = 0;
		if (csvSettings.HasHeader == std::optional<bool>(false))
			Columns = headerTypes;
		else
			first = 1;
		for (size_t r = first; r < data.size(); ++r)
		{
			const Row& cols = data[r];
			for (qsizetype i = 0; i < cols.size(); i++)
			{
				if (static_cast<qsizetype>(Columns.size()) <= i)
					Columns.emplace_back(cols.at(i));
				else
					Columns[static_cast<size_t>(i)].update(cols.at(i));
			}
		}
		// columns with fewer values get an empty one for the other lines
		if (!Columns.empty())
		{
			const int valuesAnalyzed = Columns[0].ValuesAnalyzed;
			for (size_t c = 1; c < Columns.size(); ++c)
				if (Columns[c].ValuesAnalyzed < valuesAnalyzed)
					Columns[c].update(QString());
		}
		while (headerTypes.size() > Columns.size())
			Columns.emplace_back(QString());
		while (headerTypes.size() < Columns.size())
			headerTypes.emplace_back(QString());

		if (csvSettings.HasHeader)
			HasHeader = *csvSettings.HasHeader;
		else
		{
			HasHeader = false;
			for (size_t c = 0; c < Columns.size() && c < headerTypes.size(); ++c)
				if (Columns[c].isSignificantlyDifferent(headerTypes[c]))
					HasHeader = true;
		}
		if (!csvSettings.HasHeader && !HasHeader)
		{
			// no header detected: the first line is data
			for (size_t c = 0; c < headerTypes.size(); c++)
			{
				if (Columns.size() <= c)
					Columns.push_back(headerTypes[c]);
				else
					Columns[c].update(headerTypes[c]);
			}
		}

		// the column names
		static const QRegularExpression unsafe(QStringLiteral("[^\\w_]"), QRegularExpression::UseUnicodePropertiesOption);
		QStringList usedNames;
		const qsizetype namedColumns = csvSettings.hasFieldNames ? csvSettings.FieldNames.size() : 0;
		for (size_t z = 0; z < headerTypes.size(); z++)
		{
			QString unsafeName = namedColumns > static_cast<qsizetype>(z) ? csvSettings.FieldNames.at(static_cast<qsizetype>(z))
				: HasHeader                                                ? headerTypes[z].creationString()
				                                                           : QString();
			QString safeName = unsafeName;
			if (!safeName.trimmed().isEmpty())
				safeName.remove(unsafe);
			if (safeName.trimmed().isEmpty())
				safeName = QStringLiteral("Col%1").arg(z + 1);
			if (usedNames.contains(safeName))
			{
				int c = 2;
				QString fixedName = safeName + QString::number(c);
				while (usedNames.contains(fixedName))
					fixedName = safeName + QString::number(++c);
				safeName = fixedName;
			}
			usedNames << safeName;
			Columns[z].Name = safeName;
			if (!unsafeName.trimmed().isEmpty() && unsafeName != safeName)
				ColumnUnsafeNames.append({safeName, unsafeName});
		}
	}
};

// ---------------------------------------------------------------------------------------------------------------
// Database/SQLiteDataStorage.cs (+ DataStorageBase)

struct QueryError : std::runtime_error
{
	using std::runtime_error::runtime_error;
};

class SQLiteDataStorage
{
public:
	explicit SQLiteDataStorage(const QString& database = QStringLiteral(":memory:"))
	{
		static int counter = 0;
		_connection = QStringLiteral("CsvQuery-%1").arg(++counter);
		QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), _connection);
		db.setDatabaseName(database);
		if (!db.open())
		{
			const QString err = db.lastError().text();
			db = QSqlDatabase();
			QSqlDatabase::removeDatabase(_connection);
			throw std::runtime_error(err.toStdString());
		}
		for (const char* command : {"PRAGMA synchronous =  OFF", "PRAGMA temp_store =  MEMORY", "PRAGMA journal_mode = OFF", "PRAGMA locking_mode = EXCLUSIVE",
				 "PRAGMA main.page_size = 4096", "PRAGMA main.cache_size = 10000"})
			executeNonQuery(QString::fromLatin1(command));
	}

	~SQLiteDataStorage()
	{
		{
			QSqlDatabase db = QSqlDatabase::database(_connection, false);
			db.close();
		}
		QSqlDatabase::removeDatabase(_connection);
	}

	void testConnection() { executeNonQuery(QStringLiteral("SELECT 2*3")); }

	void setActiveTab(UINT_PTR bufferId)
	{
		auto it = _createdTables.find(bufferId);
		if (it == _createdTables.end())
			return;
		executeNonQuery(QStringLiteral("DROP VIEW IF EXISTS [this]"));
		executeNonQuery(QStringLiteral("CREATE VIEW this AS SELECT * FROM [%1]").arg(it->second));
	}

	QString saveData(UINT_PTR bufferId, const std::vector<Row>& data, const CsvColumnTypes& columnTypes)
	{
		const QString tableName = getOrAllocateTableName(bufferId);
		QString createQuery = QStringLiteral("CREATE TABLE [") + tableName + QStringLiteral("] (");
		bool first = true;
		for (const CsvColumnAnalyzer& column : columnTypes.Columns)
		{
			if (first)
				first = false;
			else
				createQuery += QStringLiteral(", ");
			if (settings().DetectDbColumnTypes)
			{
				createQuery += QLatin1Char('[') + column.Name + QStringLiteral("] ");
				switch (column.DataType)
				{
				case ColumnType::Integer:
					createQuery += QStringLiteral(" INT");
					break;
				case ColumnType::Decimal:
					createQuery += QStringLiteral(" FLOAT");
					break;
				default:
					createQuery += QStringLiteral(" CHAR");
					break;
				}
				createQuery += column.Nullable ? QStringLiteral(" NULL") : QStringLiteral(" NOT NULL");
			}
			else
				createQuery += QStringLiteral("[%1] CHAR").arg(column.Name);
		}
		createQuery += QLatin1Char(')');
		executeNonQuery(QStringLiteral("BEGIN EXCLUSIVE"));
		executeNonQuery(createQuery);
		executeNonQuery(QStringLiteral("END"));

		const int columns = static_cast<int>(columnTypes.Columns.size());
		QString insertQuery = QStringLiteral("INSERT INTO ") + tableName + QStringLiteral(" VALUES (?");
		for (int i = 1; i < columns; i++)
			insertQuery += QStringLiteral(",?");
		insertQuery += QLatin1Char(')');
		insert(insertQuery, columns, data, columnTypes.HasHeader ? 1 : 0);
		_unsafeColumnNames[bufferId] = columnTypes.ColumnUnsafeNames;
		_lastWrite[bufferId] = {insertQuery, columns};
		return tableName;
	}

	void saveMore(UINT_PTR bufferId, const std::vector<Row>& data, size_t from, size_t to)
	{
		auto it = _lastWrite.find(bufferId);
		if (it == _lastWrite.end())
			throw std::runtime_error("Can not save more data - no settings for this file saved");
		insert(it->second.first, it->second.second, data, from, to);
	}

	void saveDone(UINT_PTR bufferId) { _lastWrite.erase(bufferId); }

	QList<QPair<QString, QString>> unsafeColumnMaps(UINT_PTR bufferId) const
	{
		auto it = _unsafeColumnNames.find(bufferId);
		return it == _unsafeColumnNames.end() ? QList<QPair<QString, QString>>() : it->second;
	}

	// the first row: the column names (only when the query returned rows, as upstream)
	std::vector<Row> executeQuery(const QString& query, bool includeColumnNames)
	{
		std::vector<Row> result;
		QSqlQuery q(QSqlDatabase::database(_connection));
		q.setForwardOnly(true);
		if (!q.exec(query))
			throw QueryError(errorText(q.lastError()).toStdString());
		int columns = 0;
		QStringList names;
		while (q.next())
		{
			const QSqlRecord rec = q.record();
			columns = rec.count();
			if (names.isEmpty())
				for (int i = 0; i < columns; i++)
					names << rec.fieldName(i);
			Row data;
			for (int i = 0; i < columns; i++)
				data << textOf(q.value(i));
			result.push_back(data);
		}
		if (q.lastError().isValid())
			throw QueryError(errorText(q.lastError()).toStdString());
		if (includeColumnNames)
			result.insert(result.begin(), names);
		return result;
	}

	void executeNonQuery(const QString& query)
	{
		QSqlQuery q(QSqlDatabase::database(_connection));
		if (!q.exec(query))
			throw QueryError(errorText(q.lastError()).toStdString());
	}

	QString createLimitedSelect(int lines) const { return QStringLiteral("SELECT * FROM THIS LIMIT %1").arg(lines); }

private:
	static QString errorText(const QSqlError& e) { return e.databaseText().isEmpty() ? e.text() : e.databaseText(); }

	// sqlite3_column_text: a REAL as "%!.15g"
	static QString textOf(const QVariant& v)
	{
		if (v.isNull())
			return QString();
		if (v.typeId() == QMetaType::Double)
		{
			const double d = v.toDouble();
			if (std::isnan(d))
				return QString();
			if (std::isinf(d))
				return d > 0 ? QStringLiteral("Inf") : QStringLiteral("-Inf");
			QString s = QString::number(d, 'g', 15);
			if (!s.contains(QLatin1Char('.')))
			{
				const qsizetype e = s.indexOf(QLatin1Char('e'));
				if (e < 0)
					s += QStringLiteral(".0");
				else
					s.insert(e, QStringLiteral(".0"));
			}
			return s;
		}
		return v.toString();
	}

	QString getOrAllocateTableName(UINT_PTR bufferId)
	{
		QString tableName;
		auto it = _createdTables.find(bufferId);
		if (it != _createdTables.end())
			tableName = it->second;
		else
		{
			tableName = QStringLiteral("T%1").arg(++_lastCreatedTableName);
			_createdTables[bufferId] = tableName;
		}
		executeNonQuery(QStringLiteral("DROP TABLE IF EXISTS [%1]").arg(tableName));
		return tableName;
	}

	void insert(const QString& insertQuery, int columns, const std::vector<Row>& data, size_t from, size_t to = static_cast<size_t>(-1))
	{
		QSqlDatabase db = QSqlDatabase::database(_connection);
		executeNonQuery(QStringLiteral("BEGIN EXCLUSIVE"));
		QSqlQuery stmt(db);
		if (!stmt.prepare(insertQuery))
		{
			executeNonQuery(QStringLiteral("END"));
			throw QueryError(errorText(stmt.lastError()).toStdString());
		}
		to = std::min(to, data.size());
		for (size_t r = from; r < to; ++r)
		{
			const Row& row = data[r];
			for (int i = 0; i < columns; ++i)
				stmt.bindValue(i, i < row.size() ? QVariant(row.at(i)) : QVariant(QMetaType::fromType<QString>()));
			stmt.exec();
		}
		stmt.finish();
		executeNonQuery(QStringLiteral("END"));
	}

	QString _connection;
	std::map<UINT_PTR, QString> _createdTables;
	std::map<UINT_PTR, QList<QPair<QString, QString>>> _unsafeColumnNames;
	std::map<UINT_PTR, std::pair<QString, int>> _lastWrite;
	int _lastCreatedTableName = 0;
};

std::unique_ptr<SQLiteDataStorage> g_storage;

std::unique_ptr<SQLiteDataStorage> makeStorage(const Settings& s)
{
	if (s.StorageProvider == QLatin1String("MSSQL"))
		throw std::runtime_error("MSSQL (SQL Server with Windows integrated security) is not available in NotePadLX");
	return std::make_unique<SQLiteDataStorage>(s.Database);
}

// Main.CreateDataStorage
void createDataStorage(const Settings& s)
{
	g_storage.reset();
	try
	{
		g_storage = makeStorage(s);
	}
	catch (const std::exception& e)
	{
		message(QStringLiteral("Error configuring the %1 database '%2': %3\nFalling back to in-memory SQLite").arg(s.StorageProvider, s.Database, QString::fromStdString(e.what())),
			kErrorTitle);
		g_storage = std::make_unique<SQLiteDataStorage>();
	}
}

SQLiteDataStorage& storage()
{
	if (!g_storage)
		createDataStorage(settings());
	return *g_storage;
}

// ---------------------------------------------------------------------------------------------------------------
// DiagnosticTimer

class DiagnosticTimer
{
public:
	DiagnosticTimer() { _timer.start(); }
	void checkpoint(const QString& name) { _checkpoints.emplace_back(name, _timer.elapsed()); }
	QString lastCheckpoint(const QString& name)
	{
		checkpoint(name);
		qint64 last = 0;
		QString sb;
		for (const auto& [n, t] : _checkpoints)
		{
			sb += QStringLiteral("%1: %2ms\n").arg(n).arg(t - last);
			last = t;
		}
		sb += QStringLiteral("Total time: %1ms").arg(_timer.elapsed());
		return sb;
	}

private:
	QElapsedTimer _timer;
	std::vector<std::pair<QString, qint64>> _checkpoints;
};

UINT_PTR currentBufferId()
{
	return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
}

QString documentText(qsizetype maxLength = -1)
{
	std::string bytes = maxLength < 0 ? host().text() : host().textRange(0, std::min<Sci_Position>(maxLength, host().sci(SCI_GETLENGTH)));
	if (host().sci(SCI_GETCODEPAGE) == SC_CP_UTF8)
		return QString::fromUtf8(bytes.data(), static_cast<qsizetype>(bytes.size()));
	return QString::fromLocal8Bit(bytes.data(), static_cast<qsizetype>(bytes.size()));
}

QString queryCachePath()
{
	const QString dir = QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/CsvQuery");
	QDir().mkpath(dir);
	return dir + QStringLiteral("/querycache.txt");
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/ParseSettings.cs

class ParseSettingsDialog : public QDialog
{
public:
	QLabel* MainLabel;
	QLineEdit* txbSep;
	QLineEdit* txbCommentChar;
	QLabel* CommentCharLabel;
	QCheckBox* useQuotesCheckBox;
	QCheckBox* hasHeaderCheckbox;
	QCheckBox* FixedWidthCheckbox;
	QPushButton* btnReparse;
	QPushButton* btnCancel;

	explicit ParseSettingsDialog(QWidget* parent) : QDialog(parent)
	{
		setObjectName(QStringLiteral("CsvQueryParseSettings"));
		setWindowTitle(QStringLiteral("Parse Settings"));
		auto* layout = new QVBoxLayout(this);
		MainLabel = new QLabel(QStringLiteral("CSV settings could not be determined automatically.\n\nPlease enter settings and try again"), this);
		MainLabel->setObjectName(QStringLiteral("MainLabel"));
		MainLabel->setWordWrap(true);
		layout->addWidget(MainLabel);
		auto* form = new QFormLayout();
		txbSep = new QLineEdit(this);
		txbSep->setObjectName(QStringLiteral("txbSep"));
		form->addRow(QStringLiteral("Separator"), txbSep);
		txbCommentChar = new QLineEdit(this);
		txbCommentChar->setObjectName(QStringLiteral("txbCommentChar"));
		CommentCharLabel = new QLabel(QStringLiteral("Comment lines start with"), this);
		form->addRow(CommentCharLabel, txbCommentChar);
		layout->addLayout(form);
		useQuotesCheckBox = new QCheckBox(QStringLiteral("Text might be surrounded by quotes"), this);
		useQuotesCheckBox->setObjectName(QStringLiteral("useQuotesCheckBox"));
		useQuotesCheckBox->setChecked(true);
		hasHeaderCheckbox = new QCheckBox(QStringLiteral("First row is headers (yes/no/unknown)"), this);
		hasHeaderCheckbox->setObjectName(QStringLiteral("hasHeaderCheckbox"));
		hasHeaderCheckbox->setTristate(true);
		hasHeaderCheckbox->setCheckState(Qt::PartiallyChecked);
		FixedWidthCheckbox = new QCheckBox(QStringLiteral("Is fixed-width file"), this);
		FixedWidthCheckbox->setObjectName(QStringLiteral("FixedWidthCheckbox"));
		layout->addWidget(useQuotesCheckBox);
		layout->addWidget(hasHeaderCheckbox);
		layout->addWidget(FixedWidthCheckbox);
		auto* buttons = new QHBoxLayout();
		buttons->addStretch(1);
		btnReparse = new QPushButton(QStringLiteral("&Try again"), this);
		btnReparse->setObjectName(QStringLiteral("btnReparse"));
		btnReparse->setDefault(true);
		btnCancel = new QPushButton(QStringLiteral("&Cancel"), this);
		btnCancel->setObjectName(QStringLiteral("btnCancel"));
		buttons->addWidget(btnReparse);
		buttons->addWidget(btnCancel);
		layout->addLayout(buttons);
		connect(btnReparse, &QPushButton::clicked, this, &QDialog::accept);
		connect(btnCancel, &QPushButton::clicked, this, &QDialog::reject);
	}

	ParseSettingsDialog(QWidget* parent, const CsvSettings& s) : ParseSettingsDialog(parent)
	{
		txbSep->setText(s.Separator == QChar(0) ? QString() : QString(s.Separator));
		useQuotesCheckBox->setChecked(s.UseQuotes);
		txbCommentChar->setText(s.CommentCharacter == QChar(0) ? QString() : QString(s.CommentCharacter));
		hasHeaderCheckbox->setCheckState(!s.HasHeader ? Qt::PartiallyChecked : (*s.HasHeader ? Qt::Checked : Qt::Unchecked));
		FixedWidthCheckbox->setChecked(s.FieldWidths.has_value());
	}

	CsvSettings result() const
	{
		std::optional<bool> header;
		if (hasHeaderCheckbox->checkState() == Qt::Checked)
			header = true;
		else if (hasHeaderCheckbox->checkState() == Qt::Unchecked)
			header = false;
		const QString comment = txbCommentChar->text();
		return CsvSettings(unescape(txbSep->text()), useQuotesCheckBox->isChecked(), comment.isEmpty() ? QChar(0) : comment.at(0), header,
			FixedWidthCheckbox->isChecked() ? std::optional<std::vector<int>>(std::vector<int>()) : std::nullopt);
	}
};

// ---------------------------------------------------------------------------------------------------------------
// Forms/QueryWindow.cs

class QueryWindow : public QWidget
{
public:
	QueryWindow()
	{
		setObjectName(QStringLiteral("CsvQueryWindow"));
		setWindowTitle(QStringLiteral("CSV Query"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		auto* top = new QHBoxLayout();
		txbQuery = new QLineEdit(this);
		txbQuery->setObjectName(QStringLiteral("txbQuery"));
		_history = new QStringListModel(this);
		auto* completer = new QCompleter(_history, this);
		completer->setCaseSensitivity(Qt::CaseInsensitive);
		completer->setCompletionMode(QCompleter::InlineCompletion);
		txbQuery->setCompleter(completer);
		btnExec = new QPushButton(QStringLiteral("&Execute"), this);
		btnExec->setObjectName(QStringLiteral("btnExec"));
		btnAnalyze = new QPushButton(QStringLiteral("&Read File"), this);
		btnAnalyze->setObjectName(QStringLiteral("btnAnalyze"));
		top->addWidget(txbQuery, 1);
		top->addWidget(btnExec);
		top->addWidget(btnAnalyze);
		layout->addLayout(top);
		dataGrid = new QTableWidget(this);
		dataGrid->setObjectName(QStringLiteral("dataGrid"));
		dataGrid->setEditTriggers(QAbstractItemView::NoEditTriggers);
		dataGrid->verticalHeader()->setVisible(false);
		dataGrid->setContextMenuPolicy(Qt::CustomContextMenu);
		layout->addWidget(dataGrid, 1);

		contextMenu = new QMenu(this);
		contextMenu->setObjectName(QStringLiteral("contextMenuStrip"));
		contextMenu->addAction(QStringLiteral("&Copy"), this, [this] { copyDataToClipboard(false); });
		contextMenu->addAction(QStringLiteral("Copy with &headers"), this, [this] { copyDataToClipboard(true); });
		contextMenu->addAction(QStringLiteral("Select &All"), dataGrid, &QTableWidget::selectAll);
		contextMenu->addSeparator();
		contextMenu->addAction(QStringLiteral("Create &new CSV..."), this, [this] { createNewCsv(); });
		showRowNumbers = contextMenu->addAction(QStringLiteral("Show row numbers"));
		showRowNumbers->setCheckable(true);
		connect(showRowNumbers, &QAction::toggled, this, [this](bool on) {
			dataGrid->verticalHeader()->setVisible(on);
			formatDataGrid();
		});
		connect(dataGrid, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) { contextMenu->popup(dataGrid->viewport()->mapToGlobal(p)); });

		connect(btnExec, &QPushButton::clicked, this, [this] { onExec(); });
		connect(btnAnalyze, &QPushButton::clicked, this, [this] { startAnalysis(false); });
		connect(txbQuery, &QLineEdit::returnPressed, btnExec, &QPushButton::click);

		// the query cache, at most 1000 lines (cut to the last 900)
		if (settings().SaveQueryCache)
		{
			QFile f(queryCachePath());
			if (f.open(QIODevice::ReadOnly))
			{
				QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
				f.close();
				for (QString& l : lines)
					if (l.endsWith(QLatin1Char('\r')))
						l.chop(1);
				if (!lines.isEmpty() && lines.last().isEmpty())
					lines.removeLast();
				if (lines.size() > 1000)
				{
					lines = lines.mid(lines.size() - 900);
					QFile w(queryCachePath());
					if (w.open(QIODevice::WriteOnly | QIODevice::Truncate))
						w.write((lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
				}
				_history->setStringList(lines);
			}
		}
		if (settings().UseNppStyling)
			applyStyling(true);
	}

	void applyStyling(bool active)
	{
		if (active)
		{
			auto color = [](LRESULT bgr) { return QColor(static_cast<int>(bgr & 0xFF), static_cast<int>((bgr >> 8) & 0xFF), static_cast<int>((bgr >> 16) & 0xFF)); };
			const QColor back = color(host().sci(SCI_STYLEGETBACK, STYLE_DEFAULT));
			const QColor fore = color(host().sci(SCI_STYLEGETFORE, STYLE_DEFAULT));
			const QColor between((fore.red() + back.red() * 3) / 4, (fore.green() + back.green() * 3) / 4, (fore.blue() + back.blue() * 3) / 4);
			QPalette pal = palette();
			pal.setColor(QPalette::Window, back);
			pal.setColor(QPalette::Base, back);
			pal.setColor(QPalette::AlternateBase, between);
			pal.setColor(QPalette::Text, fore);
			pal.setColor(QPalette::WindowText, fore);
			pal.setColor(QPalette::Button, back);
			pal.setColor(QPalette::ButtonText, fore);
			setPalette(pal);
			setAutoFillBackground(true);
		}
		else
		{
			setPalette(QPalette());
			setAutoFillBackground(false);
		}
	}

	void executeQuery(const QString& query)
	{
		txbQuery->setText(query);
		btnExec->click();
	}

	void startAnalysis(bool silent)
	{
		runSafely([&] { analyzeCurrent(silent); });
	}

	void startParse(const CsvSettings& s)
	{
		runSafely([&] {
			DiagnosticTimer watch;
			parse(s, watch, documentText(), currentBufferId());
		});
	}

	QLineEdit* txbQuery;
	QPushButton* btnExec;
	QPushButton* btnAnalyze;
	QTableWidget* dataGrid;
	QMenu* contextMenu;
	QAction* showRowNumbers;

private:
	struct ResultTable
	{
		QString query;
		UINT_PTR bufferId = 0;
		bool valid = false;
		QStringList columns;
		std::vector<Row> rows;
	};

	void runSafely(const std::function<void()>& action)
	{
		uiEnabled(false);
		try
		{
			action();
		}
		catch (const std::exception& e)
		{
			message(QStringLiteral("Error when executing an action: ") + QString::fromStdString(e.what()), kErrorTitle);
		}
		uiEnabled(true);
	}

	void uiEnabled(bool enabled)
	{
		txbQuery->setEnabled(enabled);
		btnAnalyze->setEnabled(enabled);
		btnExec->setEnabled(enabled);
	}

	void analyzeCurrent(bool silent)
	{
		DiagnosticTimer watch;
		const UINT_PTR bufferId = currentBufferId();
		const QString text = documentText(100000);
		watch.checkpoint(QStringLiteral("GetText"));
		CsvSettings csvSettings = analyze(text);
		if (csvSettings.Separator == QChar(0) && !csvSettings.FieldWidths)
		{
			if (silent)
				return;
			ParseSettingsDialog ask(mainWindow(), csvSettings);
			if (ask.exec() != QDialog::Accepted)
				return;
			csvSettings = ask.result();
		}
		watch.checkpoint(QStringLiteral("Analyze"));
		parse(csvSettings, watch, documentText(), bufferId);
	}

	void parse(const CsvSettings& csvSettings, DiagnosticTimer& watch, const QString& text, UINT_PTR bufferId)
	{
		std::vector<Row> data;
		try
		{
			data = csvSettings.parse(text);
		}
		catch (const std::exception& e)
		{
			message(QStringLiteral("Error when parsing text:\n") + QString::fromStdString(e.what()), kErrorTitle);
			return;
		}
		watch.checkpoint(QStringLiteral("Parse"));

		int count = 0;
		const size_t chunk = 10000;
		try
		{
			const size_t firstEnd = std::min(chunk, data.size());
			std::vector<Row> first(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(firstEnd));
			const CsvColumnTypes columnTypes(first, csvSettings);
			storage().saveData(bufferId, first, columnTypes);
			watch.checkpoint(QStringLiteral("Saved first chunk to DB"));
			for (size_t from = firstEnd; from < data.size(); from += chunk)
			{
				count += static_cast<int>(chunk);
				txbQuery->setText(QStringLiteral("Read lines: %1").arg(count));
				storage().saveMore(bufferId, data, from, from + chunk);
			}
		}
		catch (const std::exception& e)
		{
			message(QStringLiteral("Error when saving data to database:\n") + QString::fromStdString(e.what()), kErrorTitle);
			return;
		}
		watch.checkpoint(QStringLiteral("Saved to DB"));
		// re-reading the file of the last query keeps that query
		if (!_table.valid || _table.bufferId != bufferId || txbQuery->text().trimmed().isEmpty() || _lastRunQuery.isNull() || _lastRunBuffer != _table.bufferId)
		{
			QString selectQuery = QStringLiteral("SELECT * FROM THIS");
			if (count > 10000)
				selectQuery = storage().createLimitedSelect(10000);
			txbQuery->setText(selectQuery);
		}
		else
			txbQuery->setText(_lastRunQuery);
		execute(bufferId, watch);
		const QString diagnostic = watch.lastCheckpoint(QStringLiteral("Resize"));
		if (settings().DebugMode)
			message(diagnostic);
	}

	void onExec()
	{
		runSafely([this] {
			DiagnosticTimer watch;
			execute(currentBufferId(), watch);
			const QString diagnostic = watch.lastCheckpoint(QStringLiteral("Save query in history"));
			if (settings().DebugMode)
				message(diagnostic);
		});
	}

	void execute(UINT_PTR bufferId, DiagnosticTimer& watch)
	{
		storage().setActiveTab(bufferId);
		watch.checkpoint(QStringLiteral("Switch buffer"));
		const QString query = txbQuery->text();
		std::vector<Row> toshow;
		try
		{
			toshow = storage().executeQuery(query, true);
		}
		catch (const QueryError& e)
		{
			message(QStringLiteral("Could not execute query:\n") + QString::fromStdString(e.what()), kErrorTitle);
			return;
		}
		watch.checkpoint(QStringLiteral("Execute query"));
		if (toshow.empty())
		{
			message(QStringLiteral("Query returned no data"), kErrorTitle);
			return;
		}
		ResultTable table;
		table.query = query;
		table.bufferId = bufferId;
		table.valid = true;
		// unique column names without commas, as the DataTable needs them
		for (const QString& s : toshow[0])
		{
			QString safe = QString(s).remove(QLatin1Char(','));
			if (table.columns.contains(safe, Qt::CaseInsensitive))
			{
				QString prefix = safe;
				if (!prefix.isEmpty() && prefix.back().isDigit() && prefix.back().unicode() < 128)
					prefix += QLatin1Char('_');
				int c = 2;
				do
					safe = prefix + QString::number(c++);
				while (table.columns.contains(safe, Qt::CaseInsensitive));
			}
			table.columns << safe;
		}
		table.rows.assign(toshow.begin() + 1, toshow.end());
		watch.checkpoint(QStringLiteral("Create DataTable"));
		showTable(table);
		watch.checkpoint(QStringLiteral("Display"));

		_lastRunQuery = query;
		_lastRunBuffer = bufferId;
		QStringList history = _history->stringList();
		if (!history.contains(query))
		{
			history << query;
			_history->setStringList(history);
			if (settings().SaveQueryCache)
			{
				QFile f(queryCachePath());
				if (f.open(QIODevice::Append))
					f.write((query + QLatin1Char('\n')).toUtf8());
			}
		}
	}

	void showTable(const ResultTable& table)
	{
		_table = table;
		dataGrid->clear();
		dataGrid->setColumnCount(static_cast<int>(table.columns.size()));
		dataGrid->setRowCount(static_cast<int>(table.rows.size()));
		dataGrid->setHorizontalHeaderLabels(table.columns);
		for (int r = 0; r < static_cast<int>(table.rows.size()); ++r)
		{
			const Row& row = table.rows[static_cast<size_t>(r)];
			for (int c = 0; c < static_cast<int>(table.columns.size()); ++c)
				dataGrid->setItem(r, c, new QTableWidgetItem(c < row.size() ? row.at(c) : QString()));
		}
		formatDataGrid();
	}

	void formatDataGrid()
	{
		if (dataGrid->verticalHeader()->isVisible())
		{
			QStringList labels;
			for (int i = 0; i < dataGrid->rowCount(); i++)
				labels << QString::number(i + 1);
			dataGrid->setVerticalHeaderLabels(labels);
		}
		dataGrid->resizeColumnsToContents();
	}

	// DataGridView.GetClipboardContent: the bounding box of the selected cells, tab separated
	void copyDataToClipboard(bool withHeaders)
	{
		const QModelIndexList sel = dataGrid->selectionModel()->selectedIndexes();
		if (sel.isEmpty())
			return;
		int r0 = INT_MAX, r1 = -1, c0 = INT_MAX, c1 = -1;
		for (const QModelIndex& i : sel)
		{
			r0 = std::min(r0, i.row());
			r1 = std::max(r1, i.row());
			c0 = std::min(c0, i.column());
			c1 = std::max(c1, i.column());
		}
		QStringList lines;
		if (withHeaders)
		{
			QStringList h;
			for (int c = c0; c <= c1; ++c)
				h << dataGrid->horizontalHeaderItem(c)->text();
			lines << h.join(QLatin1Char('\t'));
		}
		for (int r = r0; r <= r1; ++r)
		{
			QStringList cells;
			for (int c = c0; c <= c1; ++c)
			{
				QTableWidgetItem* item = dataGrid->item(r, c);
				cells << (item && item->isSelected() ? item->text() : QString());
			}
			lines << cells.join(QLatin1Char('\t'));
		}
		QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
	}

	void createNewCsv()
	{
		if (!_table.valid)
		{
			message(QStringLiteral("No results available to convert"));
			return;
		}
		CsvSettings initial = _lastGenerateSettings ? *_lastGenerateSettings : CsvSettings(unescape(settings().DefaultSeparator), true, QChar(0), true);
		ParseSettingsDialog dlg(mainWindow(), initial);
		dlg.setObjectName(QStringLiteral("CsvQueryGenerateSettings"));
		dlg.btnReparse->setText(QStringLiteral("&Ok"));
		dlg.MainLabel->setText(QStringLiteral("How should the CSV be generated?"));
		dlg.hasHeaderCheckbox->setTristate(false);
		if (dlg.hasHeaderCheckbox->checkState() == Qt::PartiallyChecked)
			dlg.hasHeaderCheckbox->setCheckState(Qt::Checked);
		dlg.hasHeaderCheckbox->setText(QStringLiteral("Create header row"));
		dlg.txbCommentChar->setVisible(false);
		dlg.CommentCharLabel->setVisible(false);
		if (dlg.exec() != QDialog::Accepted)
			return;
		const CsvSettings s = dlg.result();

		host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		QString eol = QStringLiteral("\r\n");
		switch (host().sci(SCI_GETEOLMODE))
		{
		case SC_EOL_CR:
			eol = QStringLiteral("\r");
			break;
		case SC_EOL_LF:
			eol = QStringLiteral("\n");
			break;
		default:
			break;
		}
		QList<QPair<QString, QString>> headerLookup;
		if (settings().UseOriginalColumnHeadersOnGeneratedCsv)
			headerLookup = storage().unsafeColumnMaps(_table.bufferId);
		QString out;
		if (s.HasHeader.value_or(true))
		{
			QStringList h;
			for (const QString& column : _table.columns)
			{
				QString name = column;
				for (const auto& [safe, orig] : headerLookup)
					if (safe == column)
						name = orig;
				h << s.escape(name);
			}
			out += h.join(s.Separator) + eol;
		}
		for (const Row& row : _table.rows)
		{
			QStringList cells;
			for (qsizetype c = 0; c < _table.columns.size(); ++c)
				cells << s.escape(c < row.size() ? row.at(c) : QString());
			out += cells.join(s.Separator) + eol;
		}
		const QByteArray bytes = host().sci(SCI_GETCODEPAGE) == SC_CP_UTF8 ? out.toUtf8() : out.toLocal8Bit();
		host().sci(SCI_ADDTEXT, static_cast<WPARAM>(bytes.size()), reinterpret_cast<LPARAM>(bytes.constData()));
		_lastGenerateSettings = s;
	}

	QStringListModel* _history;
	ResultTable _table;
	QString _lastRunQuery;
	UINT_PTR _lastRunBuffer = 0;
	std::optional<CsvSettings> _lastGenerateSettings;
};

QPointer<QueryWindow> g_window;
DockedWidgetData g_dock;

// ---------------------------------------------------------------------------------------------------------------
// the settings dialog (SettingsBase.ShowDialog: the properties of a copy, applied after Ok)

void showSettingsDialog()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("CsvQuerySettings"));
	dlg.setWindowTitle(QStringLiteral("Settings"));
	dlg.resize(460, 520);
	auto* outer = new QVBoxLayout(&dlg);
	auto* scroll = new QScrollArea(&dlg);
	scroll->setWidgetResizable(true);
	auto* page = new QWidget(scroll);
	auto* pageLayout = new QVBoxLayout(page);
	std::map<QString, QFormLayout*> forms;
	std::vector<std::pair<QString, std::function<QString()>>> editors;
	const Settings& s = settings();
	QStringList cats;
	for (const Settings::Property& p : Settings::properties())
		if (!cats.contains(QString::fromLatin1(p.category)))
			cats << QString::fromLatin1(p.category);
	std::sort(cats.begin(), cats.end()); // the property grid sorts the categories
	for (const QString& cat : cats)
	{
		auto* box = new QGroupBox(cat, page);
		box->setObjectName(cat);
		forms[cat] = new QFormLayout(box);
		pageLayout->addWidget(box);
	}
	std::vector<const Settings::Property*> sorted;
	for (const Settings::Property& p : Settings::properties())
		sorted.push_back(&p);
	std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) { return QString::fromLatin1(a->name).compare(QString::fromLatin1(b->name), Qt::CaseInsensitive) < 0; });
	for (const Settings::Property* p : sorted)
	{
		const QString name = QString::fromLatin1(p->name);
		QWidget* w = nullptr;
		if (p->type == Settings::Type::Bool)
		{
			auto* c = new QCheckBox(page);
			c->setChecked(s.get(name) == QLatin1String("True"));
			editors.emplace_back(name, [c] { return c->isChecked() ? QStringLiteral("True") : QStringLiteral("False"); });
			w = c;
		}
		else if (p->type == Settings::Type::Enum)
		{
			auto* c = new QComboBox(page);
			c->addItems({QStringLiteral("SQLite"), QStringLiteral("MSSQL")});
			c->setCurrentText(s.get(name));
			editors.emplace_back(name, [c] { return c->currentText(); });
			w = c;
		}
		else if (p->type == Settings::Type::Int)
		{
			auto* sp = new QSpinBox(page);
			sp->setRange(INT_MIN, INT_MAX);
			sp->setValue(s.get(name).toInt());
			editors.emplace_back(name, [sp] { return QString::number(sp->value()); });
			w = sp;
		}
		else
		{
			auto* e = new QLineEdit(s.get(name), page);
			if (p->type == Settings::Type::Char)
				e->setMaxLength(1);
			editors.emplace_back(name, [e] { return e->text(); });
			w = e;
		}
		w->setObjectName(name);
		const QString desc = QString::fromUtf8(p->description).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
		w->setToolTip(desc);
		auto* label = new QLabel(name, page);
		label->setToolTip(desc);
		forms[QString::fromLatin1(p->category)]->addRow(label, w);
	}
	pageLayout->addStretch(1);
	scroll->setWidget(page);
	outer->addWidget(scroll, 1);
	auto* buttons = new QHBoxLayout();
	buttons->addStretch(1);
	auto* ok = new QPushButton(QStringLiteral("&Ok"), &dlg);
	ok->setObjectName(QStringLiteral("Ok"));
	ok->setDefault(true);
	auto* cancel = new QPushButton(QStringLiteral("&Cancel"), &dlg);
	cancel->setObjectName(QStringLiteral("Cancel"));
	buttons->addWidget(ok);
	buttons->addWidget(cancel);
	outer->addLayout(buttons);
	QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
	QObject::connect(ok, &QPushButton::clicked, &dlg, [&] {
		Settings copy = settings();
		for (const auto& [name, value] : editors)
			copy.set(name, value());
		if (copy == settings())
		{
			dlg.accept();
			return;
		}
		// Main.OnValidateChanges: a new database must connect
		const bool dbChanged = copy.StorageProvider != settings().StorageProvider || copy.Database != settings().Database;
		if (dbChanged)
		{
			try
			{
				makeStorage(copy)->testConnection();
			}
			catch (const std::exception& e)
			{
				message(QStringLiteral("Error validating the %1 database '%2': %3").arg(copy.StorageProvider, copy.Database, QString::fromStdString(e.what())),
					kErrorTitle);
				dlg.reject();
				return;
			}
		}
		copy.saveToIniFile();
		const bool stylingChanged = copy.UseNppStyling != settings().UseNppStyling;
		settings() = copy;
		if (dbChanged)
			createDataStorage(copy);
		if (stylingChanged && g_window)
			g_window->applyStyling(copy.UseNppStyling);
		dlg.accept();
	});
	dlg.exec();
}

// ---------------------------------------------------------------------------------------------------------------
// the menu (Main.CommandMenuInit)

enum MenuId
{
	CmdToggle = 0,
	CmdManual,
	CmdList,
	CmdSep,
	CmdSettings,
	CmdAbout,
	CmdCount
};
FuncItem g_funcs[CmdCount];
ShortcutKey g_toggleKey{true, true, false, 'C'};

void queryWindowVisible(std::optional<bool> show = std::nullopt, bool suppressAnalysis = false)
{
	if (!g_window)
	{
		g_window = new QueryWindow();
		g_dock = DockedWidgetData();
		g_dock.hClient = g_window.data();
		g_dock.pszName = "CSV Query";
		g_dock.dlgID = CmdToggle;
		g_dock.uMask = DWS_DF_CONT_BOTTOM;
		g_dock.pszModuleName = "CsvQuery.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_dock));
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_window.data()));
		host().setMenuCheck(g_funcs[CmdToggle], true);
		if (!suppressAnalysis)
			g_window->startAnalysis(true);
		return;
	}
	if (show.value_or(!g_window->isVisible()))
	{
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_window.data()));
		host().setMenuCheck(g_funcs[CmdToggle], true);
	}
	else
	{
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_window.data()));
		host().setMenuCheck(g_funcs[CmdToggle], false);
	}
}

UINT_PTR g_lastSeparatorBuffer = 0;
QString g_lastSeparator;

void parseWithManualSettings()
{
	QString separator = settings().DefaultSeparator;
	const UINT_PTR bufferId = currentBufferId();
	if (g_lastSeparatorBuffer == bufferId && !g_lastSeparator.isNull())
		separator = g_lastSeparator;
	else
	{
		const CsvSettings guessed = analyze(documentText(10000));
		if (guessed.Separator != QChar(0))
			separator = QString(guessed.Separator);
	}
	ParseSettingsDialog ask(mainWindow());
	ask.MainLabel->setText(QStringLiteral("Manually enter values for parsing CSV\n\nUse this if detection fails"));
	ask.useQuotesCheckBox->setChecked(true);
	ask.txbSep->setText(separator);
	if (ask.exec() != QDialog::Accepted)
		return;
	const CsvSettings s = ask.result();
	g_lastSeparatorBuffer = bufferId;
	g_lastSeparator = s.Separator == QChar(0) ? QString() : QString(s.Separator);
	queryWindowVisible(true, true);
	g_window->startParse(s);
}

void listSqliteTables()
{
	queryWindowVisible(true);
	g_window->executeQuery(QStringLiteral("SELECT * FROM sqlite_master"));
}

void doSettings()
{
	showSettingsDialog();
}

void doAbout()
{
	nplx::showAbout(NPLX_PORT_INFO,
		"Allows SQL queries against CSV files.\n\nThe SQL syntax is the same as SQLite.\nThe table \"THIS\" represents the current file.",
		mainWindow());
}

void toggleQueryWindow()
{
	queryWindowVisible();
}

void setCommand(int i, const char* name, PFUNCPLUGINCMD fn)
{
	nplx::setItemName(g_funcs[i], name);
	g_funcs[i]._pFunc = fn;
}

void commandMenuInit()
{
	setCommand(CmdToggle, "Toggle CSV Query window", toggleQueryWindow);
	g_funcs[CmdToggle]._pShKey = &g_toggleKey;
	setCommand(CmdManual, "Manual parse settings", parseWithManualSettings);
	setCommand(CmdList, "List parsed files", listSqliteTables);
	setCommand(CmdSep, "---", nullptr);
	setCommand(CmdSettings, "&Settings", doSettings);
	setCommand(CmdAbout, "&About", doAbout);
}
} // namespace

// ---- the plugin exports
extern "C" NPLX_PLUGIN_EXPORT int getAbiVersion()
{
	return NPLX_PLUGIN_ABI_VERSION;
}

extern "C" NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	host().setInfo(data);
	settings().readFromIniFile();
	commandMenuInit();
}

extern "C" NPLX_PLUGIN_EXPORT const char* getName()
{
	return "CsvQuery";
}

extern "C" NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = CmdCount;
	return g_funcs;
}

extern "C" NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
	case NPPN_WORDSTYLESUPDATED:
		if (g_window && settings().UseNppStyling)
			g_window->applyStyling(true);
		break;
	case NPPN_SHUTDOWN:
		settings().saveToIniFile();
		delete g_window.data();
		g_storage.reset();
		break;
	default:
		break;
	}
}

extern "C" NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM)
{
	return TRUE;
}
