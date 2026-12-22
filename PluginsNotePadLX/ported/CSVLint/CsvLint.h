// CSV Lint for NotePadLX: the shared declarations of the rewrite (see CSVLint.cpp for the notes).
// Copyright (C) Bas de Reuver. GNU General Public License v3, see LICENSE.
#pragma once

#include <QFont>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <map>
#include <vector>

namespace csvlint
{

// ---- Tools/Settings.cs
struct Settings
{
	// Analyze
	QChar CommentCharacter = QLatin1Char('#');
	int UniqueValuesMax = 15;
	int IntegerDigitsMax = 12;
	int DecimalDigitsMax = 20;
	bool DecimalLeadingZero = true;
	int ErrorTolerance = 1;
	float ErrorTolerancePerc = 0.01f;
	int YearMinimum = 1900;
	int YearMaximum = 2050;
	// Edit
	QString TwoDigitYearMax = QStringLiteral("CurrentYear");
	int intTwoDigitYearMax = 0;
	bool TrimValues = true;
	int ReformatQuotes = 0;
	// General
	int AutoSyntaxLimit = 1024 * 1024;
	QChar DefaultQuoteChar = QLatin1Char('"');
	bool DockAutoOpen = false;
	QString DockFont = QStringLiteral("Courier New, 11.25pt");
	QString NullKeyword = QStringLiteral("NaN");
	bool SeparatorColor = false;
	QString Separators = QStringLiteral(",;\\t|");
	QString charSeparators = QStringLiteral(",;\t|");
	bool TransparentCursor = false;
	// UserDialogs
	bool AutoDetectColumns = true;
	int DataConvertBatch = 1000;
	int DataConvertStyle = 1;
	QString DataConvertName;
	int DataConvertSQL = 0;
	int DataConvertType = 0;
	bool DetectColumnHeader = false;
	QString DetectColumnSep = QStringLiteral(",");
	QString DetectColumnWidths;
	bool DetectCommentChar = false;
	bool DetectSkipLines = false;
	int DetectSkipLinesCount = 0;
	QString EditColPad = QStringLiteral("0");
	int EditColPadLength = 10;
	QString EditColReplace = QStringLiteral("xyz");
	QString EditColSearch = QStringLiteral("abc");
	int MetadataType = 0;
	QString ReformatColSep = QStringLiteral(";");
	QString ReformatDateFormat = QStringLiteral("yyyy-MM-dd");
	QString ReformatDecSep = QStringLiteral(".");
	QString ReformatOptions;
	QString ReformatReplaceCrLf = QStringLiteral("<br>");
	bool SortAscending = true;
	QString SortColName;
	bool SortValue = true;
	QString SplitChar = QStringLiteral("/");
	int SplitCharNth = 1;
	QString SplitColName;
	int SplitOption = 0;
	int SplitPos = 3;
	bool SplitRemoveOrg = false;
	QString SelectCols;
	bool SelectColsNewfile = true;
	bool SelectColsDistinct = false;
	bool SelectColsCountDistinct = false;
	int SelectColsSort = 1;

	void setErrorTolerance(int v);
	void setTwoDigitYearMax(const QString& v);
	void setSeparators(const QString& v);
	void setDataConvertBatch(int v);
	QFont dockFont() const;

	// one property for the ini file and the settings dialog
	struct Property
	{
		const char* name;
		const char* category;
		const char* description; // nullptr: none
		bool browsable;
	};
	static const std::vector<Property>& properties();
	QString get(const QString& name) const;
	bool set(const QString& name, const QString& value); // false when the value does not convert

	QString iniPath() const;
	void readFromIniFile();
	void saveToIniFile() const;
};
Settings& settings();

// ---- CsvLint/CsvDefinition.cs
enum class CsvScanState { None = 0, QuickScan = 1, FullScan = 2, LoadIni = 3, TooBig = 99 };
enum class ColumnType { Unknown = 0, Integer = 1, Decimal = 2, String = 4, DateTime = 8 };

// StrCmpLogicalW
int strCmpLogical(const QString& a, const QString& b);
// the culture string comparison of .NET's OrderBy on strings (case-insensitive first, lower case first on a tie)
int cultureCompare(const QString& a, const QString& b);

struct CsvColumn
{
	int Index = 0;
	QString Name;
	int MaxWidth = 50;
	ColumnType DataType = ColumnType::String;
	QString Mask;
	QChar DecimalSymbol = QLatin1Char('.');
	int Decimals = 0;
	QString sTag;
	int iTag = -1;
	bool isCodedValue = false;
	QStringList CodedList;
	bool isRegexValue = false;

	explicit CsvColumn(int idx);
	CsvColumn(int idx, const QString& name, int maxwidth, ColumnType datatype, const QString& mask);
	void Initialize();
	void UpdateDateTimeMask(const QString& newmask);
	void AddCodedValues(const std::map<QString, int>& slcodes);
};

// a StreamReader over the document text
class TextReader
{
public:
	explicit TextReader(QString text) : _text(std::move(text)) {}
	bool EndOfStream() const { return _pos >= _text.size(); }
	int Peek() const { return EndOfStream() ? -1 : _text.at(_pos).unicode(); }
	int Read() { return EndOfStream() ? -1 : _text.at(_pos++).unicode(); }
	bool ReadLine(QString& line); // false at the end
private:
	QString _text;
	qsizetype _pos = 0;
};

struct CsvDefinition
{
	CsvScanState ScanState = CsvScanState::None;
	int DefaultLanguageId = 0;
	QChar Separator = QChar(0);
	QString DateTimeFormat;
	QChar DecimalSymbol = QChar(0);
	int NumberDigits = 0;
	bool NumberLeadingZeros = true;
	QString CurrencySymbol;
	QString CurrencyPosFormat = QStringLiteral("($1)");
	int CurrencyDigits = 2;
	QString CurrencyNegFormat = QStringLiteral("-$1");
	QChar CurrencyThousandSymbol = QChar(0);
	QChar CurrencyDecimalSymbol = QLatin1Char('.');
	bool ColNameHeader = true;
	QChar TextQualifier = QLatin1Char('"');
	int SkipLines = 0;
	QChar CommentChar = QChar(0);
	QList<int> FieldWidths;
	bool hasFieldWidths = false; // upstream's FieldWidths != null
	std::vector<CsvColumn> Fields;
	int ParseCurrentLine = 0;

	CsvDefinition() = default;
	explicit CsvDefinition(QChar separator) : Separator(separator) {}
	static CsvDefinition fromIniText(const QString& inilines, bool* ok = nullptr);
	static CsvDefinition fromIniKeys(const QList<QPair<QString, QString>>& inikeys);

	void AddColumn(const QString& name, int maxwidth = 50, ColumnType datatype = ColumnType::String, const QString& mask = QString());
	void AddColumn(int idx, const QString& name, int maxwidth, ColumnType datatype, QString mask);
	QString SplitColumnNamePostfix(const QString& namein, int& postfix) const;
	QString GetUniqueColumnName(const QString& fieldname, int& postfix) const;
	QString GetIniLines();
	int SkipCommentLinesAtStart(TextReader& strdata);
	void CopyCommentLinesAtStart(TextReader& strdata, QString& sb, const QString& prefix, const QString& crlf) const;
	static void CopyCommentLine(const QStringList& sldata, QString& sb, const QString& prefix, const QString& postfix);
	QStringList ParseNextLine(TextReader& strdata, bool& iscomment);
	QString ConstructHeader() const;
	QString ConstructLine(const QStringList& values, bool iscomment) const;
	QString GetColumnWidths(bool abspos) const;

private:
	void initFromKeys(const QList<QPair<QString, QString>>& inikeys);
};

// ---- the .NET DateTime custom formats (ParseExact / ToString) with the plug-in's culture (invariant, TwoDigitYearMax)
struct DateTimeValue
{
	int year = 1, month = 1, day = 1, hour = 0, minute = 0, second = 0, msec = 0; // msec in 1/10000000 s ticks
	qint64 key() const;
};
bool parseExactDate(const QString& value, const QString& format, DateTimeValue& out);
QString formatDate(const DateTimeValue& value, const QString& format);

// ---- CsvLint/CsvSchemaIni.cs
QList<QPair<QString, QString>> readIniSection(const QString& filePath);
bool writeIniSection(const QString& filePath, const QString& inikeys, QString& errmsg);

// ---- CsvLint/CsvValidate.cs
class CsvValidate
{
public:
	void ValidateData(TextReader& strdata, CsvDefinition& csvdef);
	QString EvaluateDataValue(QString val, const CsvColumn& coldef, int idx) const;
	static bool EvaluateInteger(QString val);
	static bool EvaluateDecimal(QString val, const CsvColumn& coldef, QString& err);
	static bool EvaluateDateTime(const QString& val, const CsvColumn& coldef, QString& err);
	QString Report() const;

private:
	struct LogLine
	{
		QString Message;
		int LineNumber;
		int Severity;
	};
	std::vector<LogLine> log;
};

// ---- the host side (CSVLint.cpp)
QString documentText();             // the current document, decoded (ScintillaStreams.TryStreamAllText)
void setDocumentText(const QString& text); // SCI_SETTEXT
QString currentFilePath();
QString editorEol();                // getEditorEOLchars
void fileNew();
void setCurrentLanguage(int langType);
QString pluginVersion();
void newDocument(const QString& text, int langType = -1); // a new tab with text, in the language langType
QStringList scriptInfo();           // CsvEdit.ScriptInfo
void updateCsvChanges(const CsvDefinition& csvdef, bool saveini); // Main.UpdateCSVChanges
void csvChangeFileTab();            // Main.CSVChangeFileTab
void showMessage(const QString& title, const QString& text, bool warning = false);

// ---- CsvLint/CsvAnalyze.cs
CsvDefinition inferFromData(bool autodetect, QChar mansep, const QString& manwid, bool manhead, int manskip, QChar commchar,
	bool userRequested, bool isCsv);
void statisticalReportData(CsvDefinition& csvdef);
void countUniqueValues(CsvDefinition& csvdef, const QList<int>& colidx, bool addCount, int sortAsc);

// ---- CsvLint/CsvEdit.cs
QString applyQuotesToString(QString strinput, QChar separator, ColumnType dataType);
QString removeQuotesToString(const QString& strinput);
void reformatDataFile(CsvDefinition& csvdef, const QString& reformatSeparator, bool updateSeparator, const QString& reformatDatTime,
	const QString& reformatDecimal, const QString& replaceCrLf, bool align);
void convertToSQL(CsvDefinition& csvdef);
void convertToXML(CsvDefinition& csvdef);
void convertToJSON(CsvDefinition& csvdef);
void convertToHTML(CsvDefinition& csvdef);
void sortData(CsvDefinition& csvdef, int sortIdx, bool ascDesc, bool onValue);
void columnSplit(CsvDefinition& csvdef, int columnIndex, int splitCode, const QString& parameter1, const QString& parameter2, bool bRemove);
void selectColumns(CsvDefinition& csvdef, const QList<int>& selIdx);

// ---- CsvLint/CsvGenerateCode.cs
void generateSchemaIni(CsvDefinition& csvdef);
void generateSchemaJSON(CsvDefinition& csvdef);
void generateDatadictionaryCSV(CsvDefinition& csvdef);
void generatePythonPanda(CsvDefinition& csvdef);
void generateRScript(CsvDefinition& csvdef);
void generatePowerShell(CsvDefinition& csvdef);

// ---- the lexer (CsvLexer.cpp)
extern int g_lexerColorsMax; // upstream ILexer.LEXER_COLORS_MAX, set by the plugin from the styles of a CSVLint view

// helpers
inline QString padLeft(const QString& s, int width, QChar c = QLatin1Char(' ')) { return s.rightJustified(width, c, false); }
inline QString padRight(const QString& s, int width, QChar c = QLatin1Char(' ')) { return s.leftJustified(width, c, false); }
QString trimChar(const QString& s, QChar c); // String.Trim(char)
QString dotnetTrim(const QString& s);        // String.Trim()
bool tryParseInt(const QString& s, int& out); // int.TryParse
QString fileNameOf(const QString& path);     // Path.GetFileName
QString elapsed(qint64 msecs);               // hh\:mm\:ss\.fff

} // namespace csvlint
