// CSV Lint for NotePadLX: Tools/Settings.cs, CsvLint/CsvDefinition.cs, CsvSchemaIni.cs and the .NET DateTime formats.
// Copyright (C) Bas de Reuver. GNU General Public License v3, see LICENSE.

#include "CsvLint.h"

#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringConverter>

#include <algorithm>
#include <functional>

#include "NplxPluginKit.h"

using nplx::host;

namespace csvlint
{

// ---------------------------------------------------------------------------------------------------------------
// helpers

QString trimChar(const QString& s, QChar c)
{
	qsizetype a = 0, b = s.size();
	while (a < b && s.at(a) == c)
		++a;
	while (b > a && s.at(b - 1) == c)
		--b;
	return s.mid(a, b - a);
}

QString dotnetTrim(const QString& s)
{
	return s.trimmed();
}

bool tryParseInt(const QString& s, int& out)
{
	bool ok = false;
	const QString t = s.trimmed();
	if (t.startsWith(QLatin1Char('+')))
	{
		const int v = t.mid(1).toInt(&ok);
		if (ok && !t.mid(1).startsWith(QLatin1Char('-')) && !t.mid(1).startsWith(QLatin1Char('+')))
		{
			out = v;
			return true;
		}
		out = 0;
		return false;
	}
	const int v = t.toInt(&ok);
	out = ok ? v : 0;
	return ok;
}

QString fileNameOf(const QString& path)
{
	return QFileInfo(path).fileName();
}

QString elapsed(qint64 ms)
{
	return QStringLiteral("%1:%2:%3.%4")
		.arg(ms / 3600000, 2, 10, QLatin1Char('0'))
		.arg((ms / 60000) % 60, 2, 10, QLatin1Char('0'))
		.arg((ms / 1000) % 60, 2, 10, QLatin1Char('0'))
		.arg(ms % 1000, 3, 10, QLatin1Char('0'));
}

int strCmpLogical(const QString& a, const QString& b)
{
	qsizetype i = 0, j = 0;
	while (i < a.size() && j < b.size())
	{
		const QChar ca = a.at(i), cb = b.at(j);
		if (ca.isDigit() && cb.isDigit())
		{
			qsizetype ei = i, ej = j;
			while (ei < a.size() && a.at(ei).isDigit())
				++ei;
			while (ej < b.size() && b.at(ej).isDigit())
				++ej;
			QString na = a.mid(i, ei - i), nb = b.mid(j, ej - j);
			while (na.size() > 1 && na.at(0) == QLatin1Char('0'))
				na.remove(0, 1);
			while (nb.size() > 1 && nb.at(0) == QLatin1Char('0'))
				nb.remove(0, 1);
			if (na.size() != nb.size())
				return na.size() < nb.size() ? -1 : 1;
			if (const int c = na.compare(nb); c != 0)
				return c < 0 ? -1 : 1;
			i = ei;
			j = ej;
			continue;
		}
		const int c = QString::compare(QString(ca), QString(cb), Qt::CaseInsensitive);
		if (c != 0)
			return c < 0 ? -1 : 1;
		++i;
		++j;
	}
	if (i < a.size())
		return 1;
	if (j < b.size())
		return -1;
	return 0;
}

int cultureCompare(const QString& a, const QString& b)
{
	const int c = QString::compare(a, b, Qt::CaseInsensitive);
	if (c != 0)
		return c;
	// on a tie lower case sorts first, as with .NET's culture comparison
	for (qsizetype i = 0; i < a.size() && i < b.size(); ++i)
		if (a.at(i) != b.at(i))
			return a.at(i).isLower() ? -1 : 1;
	return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Tools/Settings.cs

Settings& settings()
{
	static Settings s;
	return s;
}

void Settings::setErrorTolerance(int v)
{
	ErrorTolerance = v;
	ErrorTolerancePerc = 0.01f * static_cast<float>(v);
}

void Settings::setTwoDigitYearMax(const QString& v)
{
	// CheckYearString and GetYearFromString
	QString ret = v.trimmed();
	int test = 0;
	tryParseInt(ret, test);
	if (test <= 0 || test >= 9999)
		ret = QStringLiteral("CurrentYear");
	TwoDigitYearMax = ret;
	int yr = 0;
	tryParseInt(v, yr);
	if (yr <= 0 || yr >= 9999)
		yr = QDate::currentDate().year();
	intTwoDigitYearMax = yr;
}

void Settings::setSeparators(const QString& vin)
{
	QString value = vin;
	Separators.clear();
	if (value.trimmed().isEmpty())
		value = QStringLiteral(",;\\t|");
	for (const QChar ch : value)
	{
		if (ch.unicode() < 32)
			Separators += QStringLiteral("\\x%1").arg(static_cast<int>(ch.unicode()), 2, 16, QLatin1Char('0'));
		else
			Separators += ch;
	}
	charSeparators.clear();
	static const QRegularExpression item(QStringLiteral(R"((\\u[0-9a-fA-F]{4}|\\x[0-9a-fA-F]{2}|\\[trnae]|.))"));
	for (auto it = item.globalMatch(Separators); it.hasNext();)
	{
		const QString m = it.next().captured(0);
		QChar c(0);
		if (m.size() > 1)
		{
			const QChar ltr = m.at(1);
			if (ltr == QLatin1Char('t'))
				c = QLatin1Char('\t');
			if (ltr == QLatin1Char('r'))
				c = QLatin1Char('\r');
			if (ltr == QLatin1Char('n'))
				c = QLatin1Char('\n');
			if (ltr == QLatin1Char('a'))
				c = QChar(7);
			if (ltr == QLatin1Char('e'))
				c = QChar(0x27);
			if (ltr == QLatin1Char('u') || ltr == QLatin1Char('x'))
				c = QChar(static_cast<char16_t>(m.mid(2).toInt(nullptr, 16)));
		}
		else
			c = m.at(0);
		if (c != QChar(0))
			charSeparators += c;
	}
}

void Settings::setDataConvertBatch(int v)
{
	DataConvertBatch = std::max(v, 1);
}

QFont Settings::dockFont() const
{
	// FontConverter: "Courier New, 11.25pt[, style=Bold, Italic]"
	QFont f;
	const QStringList parts = DockFont.split(QLatin1Char(','));
	if (!parts.isEmpty() && !parts.at(0).trimmed().isEmpty())
		f.setFamily(parts.at(0).trimmed());
	if (parts.size() > 1)
	{
		QString size = parts.at(1).trimmed();
		size.remove(QStringLiteral("pt"));
		bool ok = false;
		const double pt = size.toDouble(&ok);
		if (ok && pt > 0)
			f.setPointSizeF(pt);
	}
	for (int i = 2; i < parts.size(); ++i)
	{
		const QString st = parts.at(i).trimmed().toLower();
		if (st.contains(QLatin1String("bold")))
			f.setBold(true);
		if (st.contains(QLatin1String("italic")))
			f.setItalic(true);
	}
	f.setStyleHint(QFont::Monospace);
	return f;
}

const std::vector<Settings::Property>& Settings::properties()
{
	static const std::vector<Property> props = {
		{"CommentCharacter", "Analyze", "Comment character, when the first lines start with this character they will be skipped as comment lines", true},
		{"UniqueValuesMax", "Analyze", "Maximum unique values when detecting or reporting enumeration values, if a column has more unique values then it's interpreted as datatype text instead of coded values.", true},
		{"IntegerDigitsMax", "Analyze", "Maximum amount of digits for integer values, if a value has more then it's considered a text value. Applies to both autodetecting datatypes and validating data. Useful to distinguish (bar)codes and actual numeric values.", true},
		{"DecimalDigitsMax", "Analyze", "Maximum amount of decimals for decimal values, if a value has more then it's considered a text value. Applies to both autodetecting datatypes and validating data.", true},
		{"DecimalLeadingZero", "Analyze", "Decimal values must have leading zero, set to false to accept values like .5 or .01", true},
		{"ErrorTolerance", "Analyze", "Error tolerance percentage, when analyzing allow X % errors. For example when a column with a 1000 values contains all integers except for 9 or fewer non-integer values, then it's still interpreted as an integer column.", true},
		{"YearMinimum", "Analyze", "When detecting or validating date or datetime values, years smaller than this value will be considered as out-of-range.", true},
		{"YearMaximum", "Analyze", "When detecting or validating date or datetime values, years larger than this value will be considered as out-of-range.", true},
		{"TwoDigitYearMax", "Edit", "Maximum year for two digit year date values. For example, when set to 2030 the year values 30 and 31 will be interpreted as 2030 and 1931. Set as CurrentYear for current year.", true},
		{"TrimValues", "Edit", "Trim values when editing, sorting or analyzing data. Recommeneded, because when disabled the column datatypes will not always be detected correctly.", true},
		{"ReformatQuotes", "Edit", "Reformat dataset, apply quotes option. 0 = None minimal, 1..3, 4 = Always.", true},
		{"AutoSyntaxLimit", "General", "Convert data, automatically apply syntax highlighting to resulting file, only when it's smaller than this size. Prevent Notepad++ from freezing on large files.", true},
		{"DefaultQuoteChar", "General", "Default quote character, typically double quote \" or single quote '", true},
		{"DockAutoOpen", "General", "Automatically open the CSV Lint docked window when opening or switching to csv files", true},
		{"DockFont", "General", "Default font for text boxes in CSV Lint docking window. Changing the font requires closing and opening the CSV docked window.", true},
		{"NullKeyword", "General", "A case-sensitive keyword that will be treated as an empty value, typically NULL, NaN, NA or None depending on your data.", true},
		{"SeparatorColor", "General", "Include separator in syntax highlighting colors. Set to false and the separator characters are not colored.", true},
		{"Separators", "General", "Preferred characters when automatically detecting the separator character. For special characters like tab, use \\t or hexadecimal escape sequence \\u0009 or \\x09.", true},
		{"TransparentCursor", "General", "Transparent cursor line, changing this setting will require a restart of Notepad++. Note: enabling this can make the caret line and text selections hard to see or invisible, especially with dark themes, see issues #68 and #77.", true},
		{"AutoDetectColumns", "UserDialogs", "various dialogs, save last used settings", false},
		{"DataConvertBatch", "UserDialogs", "Convert data dialog", false},
		{"DataConvertStyle", "UserDialogs", nullptr, false},
		{"DataConvertName", "UserDialogs", nullptr, false},
		{"DataConvertSQL", "UserDialogs", nullptr, false},
		{"DataConvertType", "UserDialogs", nullptr, false},
		{"DetectColumnHeader", "UserDialogs", "Detect columns manually", false},
		{"DetectColumnSep", "UserDialogs", nullptr, false},
		{"DetectColumnWidths", "UserDialogs", nullptr, false},
		{"DetectCommentChar", "UserDialogs", nullptr, false},
		{"DetectSkipLines", "UserDialogs", nullptr, false},
		{"DetectSkipLinesCount", "UserDialogs", nullptr, false},
		{"EditColPad", "UserDialogs", "Add new columns (1)", false},
		{"EditColPadLength", "UserDialogs", nullptr, false},
		{"EditColReplace", "UserDialogs", nullptr, false},
		{"EditColSearch", "UserDialogs", nullptr, false},
		{"MetadataType", "UserDialogs", "Generate metadata or script", false},
		{"ReformatColSep", "UserDialogs", "Reformat data", false},
		{"ReformatDateFormat", "UserDialogs", nullptr, false},
		{"ReformatDecSep", "UserDialogs", nullptr, false},
		{"ReformatOptions", "UserDialogs", nullptr, false},
		{"ReformatReplaceCrLf", "UserDialogs", nullptr, false},
		{"SortAscending", "UserDialogs", "Sort data", false},
		{"SortColName", "UserDialogs", nullptr, false},
		{"SortValue", "UserDialogs", nullptr, false},
		{"SplitChar", "UserDialogs", "Add new columns (2)", false},
		{"SplitCharNth", "UserDialogs", nullptr, false},
		{"SplitColName", "UserDialogs", nullptr, false},
		{"SplitOption", "UserDialogs", nullptr, false},
		{"SplitPos", "UserDialogs", nullptr, false},
		{"SplitRemoveOrg", "UserDialogs", nullptr, false},
		{"SelectCols", "UserDialogs", "Select columns", false},
		{"SelectColsNewfile", "UserDialogs", nullptr, false},
		{"SelectColsDistinct", "UserDialogs", nullptr, false},
		{"SelectColsCountDistinct", "UserDialogs", nullptr, false},
		{"SelectColsSort", "UserDialogs", nullptr, false},
	};
	return props;
}

namespace
{
struct Accessor
{
	std::function<QString(const Settings&)> get;
	std::function<bool(Settings&, const QString&)> set;
};

QString boolText(bool b) { return b ? QStringLiteral("True") : QStringLiteral("False"); }
QString charText(QChar c) { return c == QChar(0) ? QString() : QString(c); }

bool parseBool(const QString& s, bool& out)
{
	const QString t = s.trimmed();
	if (t.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
		out = true;
	else if (t.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0)
		out = false;
	else
		return false;
	return true;
}

bool parseChar(const QString& s, QChar& out)
{
	// CharConverter: one character (a longer string is trimmed first)
	if (s.size() == 1)
	{
		out = s.at(0);
		return true;
	}
	const QString t = s.trimmed();
	if (t.size() != 1)
		return false;
	out = t.at(0);
	return true;
}

bool parseInt(const QString& s, int& out)
{
	int v = 0;
	if (!tryParseInt(s, v))
		return false;
	out = v;
	return true;
}

#define CSV_BOOL(F) {#F, {[](const Settings& s) { return boolText(s.F); }, [](Settings& s, const QString& v) { return parseBool(v, s.F); }}}
#define CSV_INT(F) {#F, {[](const Settings& s) { return QString::number(s.F); }, [](Settings& s, const QString& v) { return parseInt(v, s.F); }}}
#define CSV_STR(F) {#F, {[](const Settings& s) { return s.F; }, [](Settings& s, const QString& v) { s.F = v; return true; }}}
#define CSV_CHAR(F) {#F, {[](const Settings& s) { return charText(s.F); }, [](Settings& s, const QString& v) { return parseChar(v, s.F); }}}

const std::map<QString, Accessor>& accessors()
{
	static const std::map<QString, Accessor> a = {
		CSV_CHAR(CommentCharacter), CSV_INT(UniqueValuesMax), CSV_INT(IntegerDigitsMax), CSV_INT(DecimalDigitsMax),
		CSV_BOOL(DecimalLeadingZero),
		{QStringLiteral("ErrorTolerance"), {[](const Settings& s) { return QString::number(s.ErrorTolerance); },
			[](Settings& s, const QString& v) { int i = 0; if (!parseInt(v, i)) return false; s.setErrorTolerance(i); return true; }}},
		CSV_INT(YearMinimum), CSV_INT(YearMaximum),
		{QStringLiteral("TwoDigitYearMax"), {[](const Settings& s) { return s.TwoDigitYearMax; },
			[](Settings& s, const QString& v) { s.setTwoDigitYearMax(v); return true; }}},
		CSV_BOOL(TrimValues), CSV_INT(ReformatQuotes), CSV_INT(AutoSyntaxLimit), CSV_CHAR(DefaultQuoteChar), CSV_BOOL(DockAutoOpen),
		CSV_STR(DockFont), CSV_STR(NullKeyword), CSV_BOOL(SeparatorColor),
		{QStringLiteral("Separators"), {[](const Settings& s) { return s.Separators; },
			[](Settings& s, const QString& v) { s.setSeparators(v); return true; }}},
		CSV_BOOL(TransparentCursor), CSV_BOOL(AutoDetectColumns),
		{QStringLiteral("DataConvertBatch"), {[](const Settings& s) { return QString::number(s.DataConvertBatch); },
			[](Settings& s, const QString& v) { int i = 0; if (!parseInt(v, i)) return false; s.setDataConvertBatch(i); return true; }}},
		CSV_INT(DataConvertStyle), CSV_STR(DataConvertName), CSV_INT(DataConvertSQL), CSV_INT(DataConvertType),
		CSV_BOOL(DetectColumnHeader), CSV_STR(DetectColumnSep), CSV_STR(DetectColumnWidths), CSV_BOOL(DetectCommentChar),
		CSV_BOOL(DetectSkipLines), CSV_INT(DetectSkipLinesCount), CSV_STR(EditColPad), CSV_INT(EditColPadLength),
		CSV_STR(EditColReplace), CSV_STR(EditColSearch), CSV_INT(MetadataType), CSV_STR(ReformatColSep),
		CSV_STR(ReformatDateFormat), CSV_STR(ReformatDecSep), CSV_STR(ReformatOptions), CSV_STR(ReformatReplaceCrLf),
		CSV_BOOL(SortAscending), CSV_STR(SortColName), CSV_BOOL(SortValue), CSV_STR(SplitChar), CSV_INT(SplitCharNth),
		CSV_STR(SplitColName), CSV_INT(SplitOption), CSV_INT(SplitPos), CSV_BOOL(SplitRemoveOrg), CSV_STR(SelectCols),
		CSV_BOOL(SelectColsNewfile), CSV_BOOL(SelectColsDistinct), CSV_BOOL(SelectColsCountDistinct), CSV_INT(SelectColsSort),
	};
	return a;
}
#undef CSV_BOOL
#undef CSV_INT
#undef CSV_STR
#undef CSV_CHAR
} // namespace

QString Settings::get(const QString& name) const
{
	const auto& a = accessors();
	const auto it = a.find(name);
	return it == a.end() ? QString() : it->second.get(*this);
}

bool Settings::set(const QString& name, const QString& value)
{
	const auto& a = accessors();
	const auto it = a.find(name);
	return it != a.end() && it->second.set(*this, value);
}

QString Settings::iniPath() const
{
	// SettingsBase: <plugins config>/<PluginName>.ini
	return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/CSV Lint.ini");
}

void Settings::readFromIniFile()
{
	QFile f(iniPath());
	if (!f.open(QIODevice::ReadOnly))
		return;
	std::map<QString, QString> values; // "section/key" (GetPrivateProfileSection: the raw value after the first '=')
	QString section;
	for (QString line : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
	{
		if (line.endsWith(QLatin1Char('\r')))
			line.chop(1);
		const QString t = line.trimmed();
		if (t.isEmpty() || t.startsWith(QLatin1Char(';')))
			continue;
		if (t.startsWith(QLatin1Char('[')) && t.endsWith(QLatin1Char(']')))
		{
			section = t.mid(1, t.size() - 2).trimmed();
			continue;
		}
		const qsizetype eq = line.indexOf(QLatin1Char('='));
		if (eq > 0)
		{
			const QString key = section + QLatin1Char('/') + line.left(eq).trimmed();
			if (values.find(key) == values.end())
				values[key] = line.mid(eq + 1);
		}
	}
	for (const Property& p : properties())
	{
		const auto it = values.find(QString::fromLatin1(p.category) + QLatin1Char('/') + QString::fromLatin1(p.name));
		if (it != values.end() && !it->second.isEmpty())
			set(QString::fromLatin1(p.name), it->second);
	}
}

void Settings::saveToIniFile() const
{
	QDir().mkpath(QFileInfo(iniPath()).absolutePath());
	QSaveFile f(iniPath());
	if (!f.open(QIODevice::WriteOnly))
		return;
	QString out = QStringLiteral("; CSV Lint for NotePadLX\n");
	QStringList categories;
	for (const Property& p : properties())
		if (!categories.contains(QString::fromLatin1(p.category)))
			categories << QString::fromLatin1(p.category);
	for (const QString& cat : categories)
	{
		out += QStringLiteral("\n[%1]\n").arg(cat);
		std::vector<const Property*> props;
		for (const Property& p : properties())
			if (cat == QLatin1String(p.category))
				props.push_back(&p);
		std::stable_sort(props.begin(), props.end(), [](const Property* a, const Property* b) {
			return cultureCompare(QString::fromLatin1(a->name), QString::fromLatin1(b->name)) < 0;
		});
		for (const Property* p : props)
		{
			if (p->description)
				out += QStringLiteral("; ") + QString::fromUtf8(p->description) + QLatin1Char('\n');
			out += QString::fromLatin1(p->name) + QLatin1Char('=') + get(QString::fromLatin1(p->name)) + QLatin1Char('\n');
		}
	}
	f.write(out.toUtf8());
	f.commit();
}

// ---------------------------------------------------------------------------------------------------------------
// CsvColumn

CsvColumn::CsvColumn(int idx) : Index(idx), Name(QStringLiteral("F%1").arg(idx))
{
	Initialize();
}

CsvColumn::CsvColumn(int idx, const QString& name, int maxwidth, ColumnType datatype, const QString& mask)
	: Index(idx), Name(name), MaxWidth(maxwidth), DataType(datatype), Mask(mask)
{
	Initialize();
}

void CsvColumn::Initialize()
{
	sTag.clear();
	iTag = -1;
	if (DataType == ColumnType::Decimal)
	{
		const qsizetype pos1 = Mask.lastIndexOf(QLatin1Char('.'));
		const qsizetype pos2 = Mask.lastIndexOf(QLatin1Char(','));
		const qsizetype p = pos1 > pos2 ? pos1 : pos2;
		DecimalSymbol = pos1 > pos2 ? QLatin1Char('.') : QLatin1Char(',');
		sTag = pos1 > pos2 ? QStringLiteral(",.") : QStringLiteral(".,");
		iTag = static_cast<int>(Mask.size() - p - 1);
		Decimals = static_cast<int>(Mask.size() - p - 1);
	}
}

void CsvColumn::UpdateDateTimeMask(const QString& newmask)
{
	Mask = newmask;
	MaxWidth = static_cast<int>(newmask.size());
	for (const char* s : {"dd", "mm", "hh", "DD", "MM", "HH"})
		if (!newmask.contains(QLatin1String(s)) && newmask.contains(QLatin1Char(s[0])))
			MaxWidth++;
}

void CsvColumn::AddCodedValues(const std::map<QString, int>& slcodes)
{
	bool containsCrLf = false;
	int total = 0;
	for (const auto& [key, count] : slcodes)
	{
		if (key.contains(QLatin1Char('\r')) || key.contains(QLatin1Char('\n')))
			containsCrLf = true;
		total += count;
	}
	if (!containsCrLf && !slcodes.empty() && static_cast<int>(slcodes.size()) <= settings().UniqueValuesMax)
	{
		const double ratio = 1.0 * total / static_cast<double>(slcodes.size());
		if (ratio >= 2.0)
		{
			isCodedValue = true;
			CodedList.clear();
			for (const auto& kv : slcodes)
				CodedList << kv.first;
			std::stable_sort(CodedList.begin(), CodedList.end(), [](const QString& a, const QString& b) { return strCmpLogical(a, b) < 0; });
		}
	}
}

// ---------------------------------------------------------------------------------------------------------------
// TextReader

bool TextReader::ReadLine(QString& line)
{
	if (EndOfStream())
		return false;
	const qsizetype start = _pos;
	while (_pos < _text.size())
	{
		const QChar c = _text.at(_pos);
		if (c == QLatin1Char('\r') || c == QLatin1Char('\n'))
		{
			line = _text.mid(start, _pos - start);
			++_pos;
			if (c == QLatin1Char('\r') && _pos < _text.size() && _text.at(_pos) == QLatin1Char('\n'))
				++_pos;
			return true;
		}
		++_pos;
	}
	line = _text.mid(start);
	return true;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvDefinition

void CsvDefinition::AddColumn(const QString& name, int maxwidth, ColumnType datatype, const QString& mask)
{
	AddColumn(static_cast<int>(Fields.size()) + 1, name, maxwidth, datatype, mask);
}

void CsvDefinition::AddColumn(int idx, const QString& name, int maxwidth, ColumnType datatype, QString mask)
{
	if (datatype == ColumnType::DateTime)
	{
		if (mask.isEmpty())
			mask = DateTimeFormat.isEmpty() ? QStringLiteral("yyyy-MM-dd") : DateTimeFormat;
		if (DateTimeFormat.isEmpty())
			DateTimeFormat = mask;
	}
	if (datatype == ColumnType::Decimal)
	{
		const qsizetype pos1 = mask.lastIndexOf(QLatin1Char('.'));
		const qsizetype pos2 = mask.lastIndexOf(QLatin1Char(','));
		if (pos1 >= 0 || pos2 >= 0)
		{
			DecimalSymbol = pos1 > pos2 ? QLatin1Char('.') : QLatin1Char(',');
			NumberDigits = static_cast<int>(mask.size() - (pos1 > pos2 ? pos1 : pos2) - 1);
		}
	}
	Fields.emplace_back(idx, name, maxwidth, datatype, mask);
}

QString CsvDefinition::SplitColumnNamePostfix(const QString& namein, int& postfix) const
{
	QString res = namein;
	postfix = -1;
	const qsizetype pos1 = namein.lastIndexOf(QLatin1Char('('));
	const qsizetype pos2 = namein.lastIndexOf(QLatin1Char(')'));
	if (pos1 < pos2 && pos2 == namein.size() - 1)
	{
		int inr = 0;
		if (tryParseInt(namein.mid(pos1 + 1, pos2 - pos1 - 1), inr))
		{
			res = namein.left(pos1).trimmed();
			postfix = inr;
		}
	}
	return res;
}

QString CsvDefinition::GetUniqueColumnName(const QString& fieldname, int& postfix) const
{
	const QString namepart = SplitColumnNamePostfix(fieldname, postfix);
	for (const CsvColumn& col : Fields)
	{
		if (namepart == col.Name && postfix == -1)
			postfix = 2;
		int inr = 0;
		const QString colname2 = SplitColumnNamePostfix(col.Name, inr);
		if (namepart == colname2 && inr >= postfix)
			postfix = inr + 1;
	}
	return namepart;
}

CsvDefinition CsvDefinition::fromIniText(const QString& inilines, bool* ok)
{
	// CsvDefinition(string inilines)
	QList<QPair<QString, QString>> result;
	QStringList dup;
	for (const QString& line : inilines.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
	{
		const QString nextline = line.trimmed();
		if (!nextline.isEmpty() && nextline.indexOf(QLatin1Char('=')) > 0)
		{
			const qsizetype eq = nextline.indexOf(QLatin1Char('='));
			const QString key = nextline.left(eq);
			bool exists = false;
			for (const auto& kv : result)
				if (kv.first == key)
					exists = true;
			if (exists)
				dup << key;
			else
				result.append({key, nextline.mid(eq + 1)});
		}
	}
	CsvDefinition def;
	if (!dup.isEmpty())
	{
		showMessage(QStringLiteral("Error in schema.ini"), QStringLiteral("Duplicate key(s) found (%1)").arg(dup.join(QLatin1Char(','))), true);
		if (ok)
			*ok = false;
		return def;
	}
	def.initFromKeys(result);
	if (ok)
		*ok = true;
	return def;
}

CsvDefinition CsvDefinition::fromIniKeys(const QList<QPair<QString, QString>>& inikeys)
{
	CsvDefinition def;
	def.initFromKeys(inikeys);
	return def;
}

void CsvDefinition::initFromKeys(const QList<QPair<QString, QString>>& inikeys)
{
	// CsvDefInitFromKeys
	FieldWidths.clear();
	hasFieldWidths = true;
	for (const auto& line : inikeys)
	{
		const QString k = line.first.toLower();
		QString val = line.second.trimmed();
		QString vallow = val.toLower();
		int vint = 0;
		tryParseInt(val, vint);

		if (k == QLatin1String("format"))
		{
			if (vallow == QLatin1String("tabdelimited"))
				Separator = QLatin1Char('\t');
			if (vallow == QLatin1String("csvdelimited"))
				Separator = QLatin1Char(',');
			if (vallow == QLatin1String("fixedlength"))
				Separator = QChar(0);
			// NPLX: a value shorter than "delimited(x)" is ignored (upstream's Substring threw)
			if (vallow.startsWith(QLatin1String("delimited(")) && vallow.endsWith(QLatin1Char(')')) && val.size() > 10)
				Separator = val.at(10);
		}
		if (k == QLatin1String("datetimeformat"))
		{
			QString tmp = val;
			tmp.replace(QLatin1Char('m'), QLatin1Char('M'));
			tmp.replace(QLatin1Char('n'), QLatin1Char('m'));
			tmp.replace(QLatin1Char('h'), QLatin1Char('H'));
			DateTimeFormat = tmp;
		}
		if (k == QLatin1String("decimalsymbol") && !val.isEmpty())
			DecimalSymbol = val.at(0);
		if (k == QLatin1String("numberdigits"))
			NumberDigits = vint;
		if (k == QLatin1String("numberleadingzeros"))
			NumberLeadingZeros = vallow.size() > 1 && vallow.at(1) == QLatin1Char('t');
		if (k == QLatin1String("currencysymbol"))
			CurrencySymbol = val;
		if (k == QLatin1String("currencyposformat"))
			CurrencyPosFormat = val;
		if (k == QLatin1String("currencydigits"))
			CurrencyDigits = 2;
		if (k == QLatin1String("currencynegformat"))
			CurrencyNegFormat = val;
		if (k == QLatin1String("currencythousandsymbol") && !val.isEmpty())
			CurrencyThousandSymbol = val.at(0);
		if (k == QLatin1String("currencydecimalsymbol") && !val.isEmpty())
			CurrencyDecimalSymbol = val.at(0);
		if (k == QLatin1String(";skiplines"))
			SkipLines = vint;
		if (k == QLatin1String(";commentchar") && !val.isEmpty())
			CommentChar = val.at(0);

		if (k == QLatin1String("colnameheader"))
		{
			ColNameHeader = !vallow.isEmpty() && vallow.at(0) == QLatin1Char('t');
		}
		else if (k.startsWith(QLatin1String("col")))
		{
			int idx = 0;
			if (tryParseInt(k.mid(3), idx))
				idx -= 1;
			else
				idx = 0;
			QString name = QStringLiteral("Column%1").arg(idx);
			QString datatypestr;
			int maxwidth = 50;
			ColumnType datatype = ColumnType::String;
			QString mask;

			// "Name Text Width 50"
			qsizetype spc = vallow.lastIndexOf(QLatin1Char(' '));
			qsizetype pos = vallow.lastIndexOf(QLatin1String("width"));
			if (pos >= 0 && pos == spc - 5)
			{
				QString width = vallow.mid(pos);
				val = val.left(pos).trimmed();
				vallow = val.toLower();
				width.replace(QLatin1String("width "), QString());
				int n = 0;
				if (tryParseInt(width, n))
					maxwidth = n;
			}

			spc = vallow.lastIndexOf(QLatin1Char(' '));
			pos = vallow.indexOf(QLatin1String("text"), spc >= 0 ? spc : 0);
			if (pos == -1)
				pos = vallow.lastIndexOf(QLatin1String("datetime"));
			if (pos == -1)
				pos = vallow.lastIndexOf(QLatin1String("float"));
			if (pos == -1)
				pos = vallow.lastIndexOf(QLatin1String("int"));
			if (pos >= 0 && pos == spc + 1)
			{
				datatypestr = vallow.mid(pos);
				val = val.left(pos).trimmed();
			}

			if (datatypestr == QLatin1String("bit") || datatypestr == QLatin1String("byte") || datatypestr == QLatin1String("short")
				|| datatypestr == QLatin1String("long") || datatypestr == QLatin1String("integer"))
				datatype = ColumnType::Integer;
			if (datatypestr == QLatin1String("currency") || datatypestr == QLatin1String("single") || datatypestr == QLatin1String("double")
				|| datatypestr == QLatin1String("float"))
				datatype = ColumnType::Decimal;
			if (datatypestr == QLatin1String("datetime") || datatypestr == QLatin1String("date"))
				datatype = ColumnType::DateTime;
			if (datatypestr == QLatin1String("text") || datatypestr == QLatin1String("memo") || datatypestr == QLatin1String("longchar"))
				datatype = ColumnType::String;

			if (datatype == ColumnType::DateTime)
				mask = DateTimeFormat;
			if (datatype == ColumnType::Decimal)
			{
				const int dec = NumberDigits;
				int dig = maxwidth - dec - 1;
				if (dig < 0)
					dig = 1;
				mask = QString(dig, QLatin1Char('9')) + DecimalSymbol + QString(dec, QLatin1Char('9'));
			}

			if (!val.trimmed().isEmpty())
				name = val;
			qsizetype quote1 = val.indexOf(QLatin1Char('"'));
			qsizetype quote2 = val.lastIndexOf(QLatin1Char('"'));
			if (quote1 == quote2)
			{
				if (quote1 == 0)
					quote2 = val.size();
				if (quote1 > 0)
					quote1 = -1;
			}
			if (quote1 > 0 || quote2 > 0)
				name = val.mid(quote1 + 1, quote2 - quote1 - 1);

			AddColumn(idx, name, maxwidth, datatype, mask);
		}

		if (k.startsWith(QLatin1String(";col")))
		{
			int idxalt = 0;
			if (tryParseInt(k.mid(4), idxalt))
				idxalt -= 1;
			else
				idxalt = 0;
			QString datatypestr;
			ColumnType datatypealt = ColumnType::String;

			bool isCoded = false;
			QString codedValues;
			qsizetype posalt = val.lastIndexOf(QLatin1String("Enumeration"));
			if (posalt >= 0)
			{
				const qsizetype spcalt = val.indexOf(QLatin1Char(' '), posalt);
				if (spcalt >= 0)
				{
					isCoded = true;
					codedValues = val.mid(spcalt).trimmed();
				}
				val.clear();
			}
			bool isRegex = false;
			QString regexMask;
			posalt = val.lastIndexOf(QLatin1String("Regex"));
			if (posalt >= 0)
			{
				const qsizetype spcalt = val.indexOf(QLatin1Char(' '), posalt);
				if (spcalt >= 0)
				{
					isRegex = true;
					regexMask = val.mid(spcalt).trimmed();
				}
				val.clear();
			}
			posalt = val.lastIndexOf(QLatin1String("DateTime"));
			if (posalt >= 0)
			{
				const qsizetype spcalt = val.indexOf(QLatin1Char(' '), posalt);
				if (spcalt >= 0)
				{
					datatypestr = val.mid(posalt, spcalt - posalt);
					val = val.mid(spcalt).trimmed();
				}
			}
			posalt = val.lastIndexOf(QLatin1String("Float"));
			if (posalt >= 0)
			{
				const qsizetype spcalt = val.indexOf(QLatin1Char(' '), posalt);
				if (spcalt >= 0)
				{
					datatypestr = val.mid(posalt, spcalt - posalt);
					val = val.mid(spcalt).trimmed();
				}
			}
			if (datatypestr == QLatin1String("DateTime"))
				datatypealt = ColumnType::DateTime;
			if (datatypestr == QLatin1String("Float"))
				datatypealt = ColumnType::Decimal;

			if (datatypealt != ColumnType::String || isCoded || isRegex)
			{
				for (CsvColumn& f : Fields)
				{
					if (f.Index != idxalt)
						continue;
					if (isCoded)
					{
						f.isCodedValue = true;
						f.CodedList = codedValues.split(QLatin1Char('|'));
					}
					else if (isRegex)
					{
						f.DataType = ColumnType::String;
						f.isRegexValue = true;
						f.Mask = regexMask;
					}
					else
					{
						f.DataType = datatypealt;
						f.Mask = val;
						f.Initialize();
					}
				}
			}
		}
	}
	FieldWidths.clear();
	for (const CsvColumn& f : Fields)
		FieldWidths << f.MaxWidth;
}

QString CsvDefinition::GetIniLines()
{
	QString res;
	if (Separator == QLatin1Char('\t'))
		res += QStringLiteral("Format=TabDelimited\r\n");
	if (Separator == QLatin1Char(','))
		res += QStringLiteral("Format=CSVDelimited\r\n");
	if (Separator == QChar(0))
		res += QStringLiteral("Format=FixedLength\r\n");
	if (res.isEmpty())
		res += QStringLiteral("Format=Delimited(") + Separator + QStringLiteral(")\r\n");
	res += QStringLiteral("ColNameHeader=") + (ColNameHeader ? QStringLiteral("True") : QStringLiteral("False")) + QStringLiteral("\r\n");
	if (!DateTimeFormat.isEmpty())
	{
		QString tmp = DateTimeFormat;
		tmp.replace(QLatin1Char('m'), QLatin1Char('n'));
		tmp.replace(QLatin1Char('M'), QLatin1Char('m'));
		tmp.replace(QLatin1Char('H'), QLatin1Char('h'));
		res += QStringLiteral("DateTimeFormat=") + tmp + QStringLiteral("\r\n");
	}
	if (DecimalSymbol != QChar(0))
		res += QStringLiteral("DecimalSymbol=") + DecimalSymbol + QStringLiteral("\r\n");

	// the most common amount of decimals (the first one on a tie)
	std::vector<std::pair<int, int>> occurance;
	for (const CsvColumn& fld : Fields)
	{
		if (fld.DataType != ColumnType::Decimal)
			continue;
		auto it = std::find_if(occurance.begin(), occurance.end(), [&](const auto& p) { return p.first == fld.Decimals; });
		if (it == occurance.end())
			occurance.emplace_back(fld.Decimals, 1);
		else
			it->second++;
	}
	NumberDigits = 0;
	int deccommon = 0;
	for (const auto& [dec, count] : occurance)
	{
		if (deccommon < count)
		{
			NumberDigits = dec;
			deccommon = count;
		}
	}
	if (NumberDigits > 0)
		res += QStringLiteral("NumberDigits=%1\r\n").arg(NumberDigits);
	if (SkipLines > 0)
		res += QStringLiteral(";SkipLines=%1\r\n").arg(SkipLines);
	if (CommentChar != QChar(0))
		res += QStringLiteral(";CommentChar=") + CommentChar + QStringLiteral("\r\n");

	bool quotename = false;
	for (const CsvColumn& fld : Fields)
		if (fld.Name.contains(QLatin1Char(' ')))
		{
			quotename = true;
			break;
		}

	for (int i = 0; i < static_cast<int>(Fields.size()); i++)
	{
		const CsvColumn& col = Fields[static_cast<size_t>(i)];
		QString def = col.Name;
		QString com;
		if (quotename)
			def = QStringLiteral("\"%1\"").arg(col.Name);
		if (col.isCodedValue)
			com = QStringLiteral(";Col%1=%2 Enumeration %3\r\n").arg(i + 1).arg(def, col.CodedList.join(QLatin1Char('|')));
		if (col.isRegexValue)
			com = QStringLiteral(";Col%1=%2 Regex %3\r\n").arg(i + 1).arg(def, col.Mask);
		if (col.DataType == ColumnType::String || col.DataType == ColumnType::Unknown)
			def += QStringLiteral(" Text");
		if (col.DataType == ColumnType::Integer)
			def += QStringLiteral(" Integer");
		if (col.DataType == ColumnType::Decimal)
		{
			def += QStringLiteral(" Float");
			if (col.Decimals != NumberDigits)
				com = QStringLiteral(";Col%1=%2 %3\r\n").arg(i + 1).arg(def, col.Mask);
		}
		if (col.DataType == ColumnType::DateTime)
		{
			if (col.Mask == DateTimeFormat)
				def += QStringLiteral(" DateTime");
			else
			{
				com = QStringLiteral(";Col%1=%2 DateTime %3\r\n").arg(i + 1).arg(def, col.Mask);
				def += QStringLiteral(" Text");
			}
		}
		def += QStringLiteral(" Width %1").arg(col.MaxWidth);
		res += QStringLiteral("Col%1=%2\r\n").arg(i + 1).arg(def);
		if (!com.isEmpty())
			res += com;
	}
	return res;
}

int CsvDefinition::SkipCommentLinesAtStart(TextReader& strdata)
{
	int res = 0;
	int skip = SkipLines;
	QString line;
	while (skip > 0 && !strdata.EndOfStream())
	{
		strdata.ReadLine(line);
		skip--;
		res++;
	}
	while (!strdata.EndOfStream() && strdata.Peek() == CommentChar.unicode())
	{
		strdata.ReadLine(line);
		res++;
	}
	ParseCurrentLine += res;
	return res;
}

void CsvDefinition::CopyCommentLinesAtStart(TextReader& strdata, QString& sb, const QString& prefix, const QString& crlf) const
{
	int skip = SkipLines >= 0 ? SkipLines : 0;
	QString line;
	while (skip > 0 && !strdata.EndOfStream())
	{
		strdata.ReadLine(line);
		sb += prefix + line + crlf;
		skip--;
	}
}

void CsvDefinition::CopyCommentLine(const QStringList& sldata, QString& sb, const QString& prefix, const QString& postfix)
{
	if (!sldata.isEmpty())
		sb += prefix + sldata.at(0) + postfix + QLatin1Char('\n');
}

QStringList CsvDefinition::ParseNextLine(TextReader& strdata, bool& iscomment)
{
	QStringList res;
	iscomment = false;
	const Settings& set = settings();
	if (Separator == QChar(0))
	{
		QString line;
		strdata.ReadLine(line);
		ParseCurrentLine++;
		qsizetype pos = 0;
		const int fieldcount = static_cast<int>(FieldWidths.size()) - 1;
		for (int i = 0; i <= fieldcount; i++)
		{
			qsizetype w = FieldWidths.at(i);
			if (pos + w > line.size())
				w = line.size() - pos;
			QString fixval = line.mid(pos, std::max<qsizetype>(w, 0));
			if (set.TrimValues)
				fixval = removeQuotesToString(fixval.trimmed());
			res << fixval;
			pos += std::max<qsizetype>(w, 0);
			if (i == fieldcount && line.size() > pos)
			{
				fixval = line.mid(pos);
				if (set.TrimValues)
					fixval = removeQuotesToString(fixval.trimmed());
				res << fixval;
			}
		}
		return res;
	}

	bool quote = false;
	iscomment = strdata.Peek() == CommentChar.unicode();
	bool wasquoted = false;
	bool bNextCol = false;
	bool isEOL = false;
	const char16_t quoteChar = set.DefaultQuoteChar.unicode();
	const char16_t sep = Separator.unicode();
	bool whitespace = true;
	QString value;
	while (!strdata.EndOfStream())
	{
		const char16_t cur = static_cast<char16_t>(strdata.Read());
		const char16_t next = static_cast<char16_t>(strdata.Peek());
		if (iscomment)
		{
			if (cur == u'\r' && next == u'\n')
			{
				strdata.Read();
				bNextCol = true;
				isEOL = true;
			}
			else if (cur == u'\n' || cur == u'\r')
			{
				bNextCol = true;
				isEOL = true;
			}
			else if (cur != 0)
				value += QChar(cur);
		}
		else if (!quote)
		{
			if (cur == quoteChar && whitespace)
			{
				quote = true;
				wasquoted = true;
				whitespace = false;
				value.clear();
			}
			else if (cur == sep)
				bNextCol = true;
			else if (cur == u'\r' && next == u'\n')
			{
				strdata.Read();
				bNextCol = true;
				isEOL = true;
			}
			else if (cur == u'\n' || cur == u'\r')
			{
				bNextCol = true;
				isEOL = true;
			}
			else if (cur != 0)
				value += QChar(cur);
			if (whitespace && cur != u' ')
				whitespace = false;
		}
		else
		{
			if (cur == quoteChar && next == quoteChar)
			{
				value += QChar(cur);
				strdata.Read();
			}
			else if (cur == quoteChar)
				quote = false;
			else
			{
				value += QChar(cur);
				if (cur == u'\n' || (cur == u'\r' && next != u'\n'))
					ParseCurrentLine++;
			}
		}

		if (bNextCol)
		{
			QString csvval = value;
			if (!wasquoted && csvval == set.NullKeyword)
				csvval.clear();
			if (set.TrimValues)
				csvval = csvval.trimmed();
			res << csvval;
			value.clear();
			bNextCol = false;
			wasquoted = false;
			whitespace = true;
		}
		if (isEOL)
		{
			ParseCurrentLine++;
			break;
		}
		isEOL = false;
	}
	if (!value.isEmpty() || (!isEOL && strdata.EndOfStream()))
	{
		QString val = value;
		if (!wasquoted && val == set.NullKeyword)
			val.clear();
		if (set.TrimValues)
			val = val.trimmed();
		res << val;
	}
	return res;
}

QString CsvDefinition::ConstructHeader() const
{
	QString res;
	for (size_t c = 0; c < Fields.size(); c++)
	{
		QString nam = Fields[c].Name;
		if (Separator == QChar(0))
			res += padRight(nam, Fields[c].MaxWidth);
		else
		{
			nam = applyQuotesToString(nam, Separator, ColumnType::String);
			res += (c > 0 ? QString(Separator) : QString()) + nam;
		}
	}
	return res;
}

QString CsvDefinition::ConstructLine(const QStringList& values, bool iscomment) const
{
	QString res;
	if (iscomment)
	{
		if (!values.isEmpty())
			res = values.at(0);
		return res;
	}
	for (size_t c = 0; c < Fields.size(); c++)
	{
		QString val = static_cast<qsizetype>(c) < values.size() ? values.at(static_cast<qsizetype>(c)) : QString();
		if (Separator == QChar(0))
		{
			if (Fields[c].DataType == ColumnType::Integer || Fields[c].DataType == ColumnType::Decimal)
				res += padLeft(val, Fields[c].MaxWidth);
			else
				res += padRight(val, Fields[c].MaxWidth);
		}
		else
		{
			val = applyQuotesToString(val, Separator, Fields[c].DataType);
			res += (c > 0 ? QString(Separator) : QString()) + val;
		}
	}
	return res;
}

QString CsvDefinition::GetColumnWidths(bool abspos) const
{
	QString res;
	int colwidth = 0;
	for (size_t c = 0; c < Fields.size(); c++)
	{
		if (abspos)
			colwidth += Fields[c].MaxWidth;
		else
			colwidth = Fields[c].MaxWidth;
		res += QString::number(colwidth) + (c < Fields.size() - 1 ? QStringLiteral(", ") : QString());
	}
	return res;
}

// ---------------------------------------------------------------------------------------------------------------
// the .NET custom DateTime formats, invariant culture

namespace
{
const char* const kMonthsShort[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
const char* const kMonthsLong[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
const char* const kDaysShort[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
const char* const kDaysLong[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

struct Token
{
	QChar kind;    // the pattern letter, or 0 for a literal
	int len = 0;
	QString literal;
};

std::vector<Token> tokenize(const QString& format)
{
	std::vector<Token> tokens;
	auto addLiteral = [&](const QString& s) {
		if (!tokens.empty() && tokens.back().kind == QChar(0))
			tokens.back().literal += s;
		else
			tokens.push_back({QChar(0), 0, s});
	};
	for (qsizetype i = 0; i < format.size();)
	{
		const QChar c = format.at(i);
		if (QStringLiteral("dMyhHmsfFtzgK").contains(c))
		{
			qsizetype j = i;
			while (j < format.size() && format.at(j) == c)
				++j;
			tokens.push_back({c, static_cast<int>(j - i), QString()});
			i = j;
		}
		else if (c == QLatin1Char('\'') || c == QLatin1Char('"'))
		{
			qsizetype j = i + 1;
			QString lit;
			while (j < format.size() && format.at(j) != c)
			{
				if (format.at(j) == QLatin1Char('\\') && j + 1 < format.size())
					++j;
				lit += format.at(j++);
			}
			addLiteral(lit);
			i = j + 1;
		}
		else if (c == QLatin1Char('\\') && i + 1 < format.size())
		{
			addLiteral(QString(format.at(i + 1)));
			i += 2;
		}
		else if (c == QLatin1Char('%') && i + 1 < format.size())
		{
			++i; // "%d": a single custom specifier
		}
		else
		{
			addLiteral(QString(c));
			++i;
		}
	}
	return tokens;
}

bool readDigits(const QString& s, qsizetype& pos, int minLen, int maxLen, int& out)
{
	int n = 0;
	int v = 0;
	while (n < maxLen && pos + n < s.size() && s.at(pos + n).isDigit() && s.at(pos + n).unicode() < 128)
	{
		v = v * 10 + (s.at(pos + n).unicode() - '0');
		++n;
	}
	if (n < minLen)
		return false;
	pos += n;
	out = v;
	return true;
}

bool readName(const QString& s, qsizetype& pos, const char* const* names, int count, int& out)
{
	int best = -1;
	qsizetype bestLen = 0;
	for (int i = 0; i < count; ++i)
	{
		const QString n = QString::fromLatin1(names[i]);
		if (s.mid(pos, n.size()).compare(n, Qt::CaseInsensitive) == 0 && n.size() > bestLen)
		{
			best = i;
			bestLen = n.size();
		}
	}
	if (best < 0)
		return false;
	pos += bestLen;
	out = best;
	return true;
}

QString standardFormat(const QString& format)
{
	if (format == QLatin1String("s"))
		return QStringLiteral("yyyy'-'MM'-'dd'T'HH':'mm':'ss");
	return format;
}
} // namespace

qint64 DateTimeValue::key() const
{
	const qint64 days = QDate(year, month, day).toJulianDay();
	return ((days * 24 + hour) * 60 + minute) * 60 * 10000000LL + static_cast<qint64>(second) * 10000000LL + msec;
}

bool parseExactDate(const QString& value, const QString& formatIn, DateTimeValue& out)
{
	if (formatIn.isEmpty() || value.isEmpty())
		return false;
	const QString format = standardFormat(formatIn);
	const QDate today = QDate::currentDate();
	int year = -1, month = -1, day = -1, hour = 0, minute = 0, second = 0, ticks = 0;
	int ampm = -1; // 0 am, 1 pm
	bool twoDigitYear = false;
	qsizetype pos = 0;
	for (const Token& t : tokenize(format))
	{
		int v = 0;
		const int minLen = t.len == 1 ? 1 : t.len;
		const int maxLen = t.len == 1 ? 2 : t.len;
		switch (t.kind.unicode())
		{
		case 0:
			if (value.mid(pos, t.literal.size()) != t.literal)
				return false;
			pos += t.literal.size();
			break;
		case 'd':
			if (t.len <= 2)
			{
				if (!readDigits(value, pos, minLen, maxLen, v))
					return false;
				day = v;
			}
			else if (!readName(value, pos, t.len == 3 ? kDaysShort : kDaysLong, 7, v))
				return false;
			break;
		case 'M':
			if (t.len <= 2)
			{
				if (!readDigits(value, pos, minLen, maxLen, v))
					return false;
				month = v;
			}
			else
			{
				if (!readName(value, pos, t.len == 3 ? kMonthsShort : kMonthsLong, 12, v))
					return false;
				month = v + 1;
			}
			break;
		case 'y':
			if (!readDigits(value, pos, minLen, maxLen, v))
				return false;
			year = v;
			twoDigitYear = t.len <= 2;
			break;
		case 'h':
		case 'H':
			if (!readDigits(value, pos, minLen, maxLen, v))
				return false;
			hour = v;
			if (t.kind == QLatin1Char('h') && (v < 1 || v > 12))
				return false;
			break;
		case 'm':
			if (!readDigits(value, pos, minLen, maxLen, v))
				return false;
			minute = v;
			break;
		case 's':
			if (!readDigits(value, pos, minLen, maxLen, v))
				return false;
			second = v;
			break;
		case 'f':
		case 'F':
		{
			const qsizetype start = pos;
			if (!readDigits(value, pos, t.kind == QLatin1Char('f') ? t.len : 0, t.len, v))
				return false;
			const int n = static_cast<int>(pos - start);
			ticks = v;
			for (int i = n; i < 7; ++i)
				ticks *= 10;
			break;
		}
		case 't':
		{
			const QString am = t.len == 1 ? QStringLiteral("A") : QStringLiteral("AM");
			const QString pm = t.len == 1 ? QStringLiteral("P") : QStringLiteral("PM");
			if (value.mid(pos, am.size()).compare(am, Qt::CaseInsensitive) == 0)
				ampm = 0;
			else if (value.mid(pos, pm.size()).compare(pm, Qt::CaseInsensitive) == 0)
				ampm = 1;
			else
				return false;
			pos += am.size();
			break;
		}
		default:
			return false; // time zones and eras are not used by the plug-in
		}
	}
	if (pos != value.size())
		return false;
	if (twoDigitYear && year < 100)
	{
		const int max = settings().intTwoDigitYearMax > 0 ? settings().intTwoDigitYearMax : today.year();
		const int y = max % 100;
		year = (max / 100 - (year > y ? 1 : 0)) * 100 + year;
	}
	if (year < 0)
		year = today.year();
	if (month < 0)
		month = year == today.year() && day < 0 ? today.month() : 1;
	if (day < 0)
		day = (month == today.month() && year == today.year()) ? today.day() : 1;
	if (ampm == 0 && hour == 12)
		hour = 0;
	if (ampm == 1 && hour < 12)
		hour += 12;
	if (year < 1 || year > 9999 || month < 1 || month > 12 || day < 1 || day > QDate(year, month, 1).daysInMonth()
		|| hour > 23 || minute > 59 || second > 59)
		return false;
	out = {year, month, day, hour, minute, second, ticks};
	return true;
}

QString formatDate(const DateTimeValue& d, const QString& formatIn)
{
	const QString format = standardFormat(formatIn);
	QString res;
	const int dow = QDate(d.year, d.month, d.day).dayOfWeek() % 7; // 0 = Sunday
	for (const Token& t : tokenize(format))
	{
		switch (t.kind.unicode())
		{
		case 0:
			res += t.literal;
			break;
		case 'd':
			if (t.len == 1)
				res += QString::number(d.day);
			else if (t.len == 2)
				res += QStringLiteral("%1").arg(d.day, 2, 10, QLatin1Char('0'));
			else
				res += QString::fromLatin1(t.len == 3 ? kDaysShort[dow] : kDaysLong[dow]);
			break;
		case 'M':
			if (t.len == 1)
				res += QString::number(d.month);
			else if (t.len == 2)
				res += QStringLiteral("%1").arg(d.month, 2, 10, QLatin1Char('0'));
			else
				res += QString::fromLatin1(t.len == 3 ? kMonthsShort[d.month - 1] : kMonthsLong[d.month - 1]);
			break;
		case 'y':
			if (t.len == 1)
				res += QString::number(d.year % 100);
			else if (t.len == 2)
				res += QStringLiteral("%1").arg(d.year % 100, 2, 10, QLatin1Char('0'));
			else
				res += QStringLiteral("%1").arg(d.year, t.len, 10, QLatin1Char('0'));
			break;
		case 'h':
		{
			const int h = d.hour % 12 == 0 ? 12 : d.hour % 12;
			res += t.len == 1 ? QString::number(h) : QStringLiteral("%1").arg(h, 2, 10, QLatin1Char('0'));
			break;
		}
		case 'H':
			res += t.len == 1 ? QString::number(d.hour) : QStringLiteral("%1").arg(d.hour, 2, 10, QLatin1Char('0'));
			break;
		case 'm':
			res += t.len == 1 ? QString::number(d.minute) : QStringLiteral("%1").arg(d.minute, 2, 10, QLatin1Char('0'));
			break;
		case 's':
			res += t.len == 1 ? QString::number(d.second) : QStringLiteral("%1").arg(d.second, 2, 10, QLatin1Char('0'));
			break;
		case 'f':
		case 'F':
		{
			QString digits = QStringLiteral("%1").arg(d.msec, 7, 10, QLatin1Char('0')).left(std::min(t.len, 7));
			if (t.kind == QLatin1Char('F'))
			{
				while (digits.endsWith(QLatin1Char('0')))
					digits.chop(1);
				if (digits.isEmpty() && res.endsWith(QLatin1Char('.')))
					res.chop(1);
			}
			res += digits;
			break;
		}
		case 't':
			res += (d.hour < 12 ? QStringLiteral("AM") : QStringLiteral("PM")).left(t.len == 1 ? 1 : 2);
			break;
		default:
			break;
		}
	}
	return res;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvLint/CsvSchemaIni.cs

QList<QPair<QString, QString>> readIniSection(const QString& filePath)
{
	QList<QPair<QString, QString>> inilines;
	const QFileInfo fi(filePath);
	const QString path = fi.path();
	if (path.isEmpty() || path == QLatin1String(".") || !fi.isAbsolute())
		return inilines;
	const QString section = QStringLiteral("[%1]").arg(fi.fileName().toLower());
	QFile f(path + QStringLiteral("/schema.ini"));
	if (!f.open(QIODevice::ReadOnly))
		return inilines;
	bool bSec = false;
	for (QString line : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
	{
		if (line.endsWith(QLatin1Char('\r')))
			line.chop(1);
		if (line.isEmpty())
			continue;
		if (line.at(0) == QLatin1Char('['))
		{
			if (bSec)
				break;
			bSec = line.toLower() == section;
		}
		else if (bSec)
		{
			const QStringList spl = line.split(QLatin1Char('='));
			QString key = line;
			QString val;
			if (spl.size() > 1)
			{
				key = spl.at(0);
				val = spl.at(1);
			}
			bool exists = false;
			for (const auto& kv : inilines)
				if (kv.first == key)
					exists = true;
			if (!exists)
				inilines.append({key, val});
		}
	}
	return inilines;
}

bool writeIniSection(const QString& filePath, const QString& inikeys, QString& errmsg)
{
	errmsg.clear();
	const QFileInfo fi(filePath);
	if (!fi.isAbsolute())
	{
		errmsg = QStringLiteral("The file has no folder: save it first.");
		return false;
	}
	const QString file = fi.fileName();
	const QString inifile = fi.path() + QStringLiteral("/schema.ini");
	const QString section = QStringLiteral("[%1]").arg(file.toLower());
	QStringList lines;
	int idx = -1;
	QFile in(inifile);
	if (in.open(QIODevice::ReadOnly))
	{
		bool bSec = false;
		QStringList all = QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'));
		if (!all.isEmpty() && all.last().isEmpty())
			all.removeLast();
		for (QString line : all)
		{
			if (line.endsWith(QLatin1Char('\r')))
				line.chop(1);
			if (!line.isEmpty() && line.at(0) == QLatin1Char('['))
			{
				bSec = line.toLower() == section;
				if (bSec)
					idx = static_cast<int>(lines.size());
			}
			if (!bSec)
				lines << line;
		}
		in.close();
	}
	if (idx == -1)
	{
		if (!lines.isEmpty() && !lines.last().isEmpty())
			lines << QString();
		idx = static_cast<int>(lines.size());
	}
	QString keys = inikeys;
	keys.replace(QStringLiteral("\r\n"), QStringLiteral("\n")); // as upstream's WriteLine, the keys end with an empty line
	lines.insert(idx, QStringLiteral("[%1]").arg(file));
	lines.insert(idx + 1, keys);
	QSaveFile out(inifile);
	if (!out.open(QIODevice::WriteOnly))
	{
		errmsg = out.errorString();
		return false;
	}
	out.write((lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
	if (!out.commit())
	{
		errmsg = out.errorString();
		return false;
	}
	return true;
}

} // namespace csvlint
