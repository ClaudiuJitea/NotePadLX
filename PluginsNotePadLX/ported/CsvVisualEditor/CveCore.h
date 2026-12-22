// CSV Visual Editor for NotePadLX: the data part (upstream's CsvVisualEditor.Core)
// Copyright (C) Zolnai Zsolt. GNU General Public License v3, see LICENSE.
#pragma once

#include <QChar>
#include <QList>
#include <QString>
#include <QStringList>

#include <map>
#include <optional>
#include <stdexcept>
#include <vector>

namespace cve
{
// ---- the user errors (CsvErrorDetails / CsvUserError): the message is the text shown
struct UserError : std::runtime_error
{
	explicit UserError(const QString& message) : std::runtime_error(message.toStdString()), text(message) {}
	QString text;
};

QString formatNumber(long long n); // N0 with the English culture: 1,234

// ---- CsvDialect, CsvRecord, CsvParseResult, CsvDiagnostic
enum class HeaderMode { Unknown, FirstRecord, NoHeader };
enum class Severity { Information, Warning, Error };

struct SourceSpan
{
	int start = 0;
	int length = 0;
	int end() const { return start + length; }
};

struct Cell
{
	QString value;
	SourceSpan span;
	bool quoted = false;
};

struct Record
{
	int index = 0;
	std::vector<Cell> cells;
	SourceSpan span;
	int fieldCount() const { return static_cast<int>(cells.size()); }
	bool isBlank() const { return cells.size() == 1 && cells[0].value.isEmpty() && !cells[0].quoted; }
};

struct Diagnostic
{
	Severity severity = Severity::Information;
	QString code;
	int offset = 0;
	std::optional<int> record;
	std::optional<int> actual;
	std::optional<int> expected;
};

QString diagnosticText(const Diagnostic& d); // CsvUiText.Diagnostic
QString severityText(Severity s);

struct ParseResult
{
	QChar delimiter;
	QChar quote = QLatin1Char('"');
	std::vector<Record> records;
	std::vector<Diagnostic> diagnostics;
	std::optional<int> expectedFieldCount;
	bool hasErrors() const;
};

ParseResult parse(const QString& text, QChar delimiter, int maximumRecords = -1, int maximumCharacters = -1, bool sample = false);

// ---- CsvDialectDetector
enum class Confidence { None, Low, Medium, High };
QString confidenceText(std::optional<Confidence> c);
QString delimiterText(QChar d); // comma / semicolon / tab

struct CandidateScore
{
	QChar delimiter;
	int score = 0;
	int sampledRecords = 0;
};

struct DetectionResult
{
	std::optional<QChar> suggested;
	Confidence confidence = Confidence::None;
	std::vector<CandidateScore> candidates;
	std::vector<Diagnostic> diagnostics;
	bool isReliable() const { return confidence == Confidence::Medium || confidence == Confidence::High; }
};

DetectionResult detect(const QString& text);

// ---- CsvTableProjection
struct Column
{
	int index = 0;
	QString name;
	bool generatedName = false;
	QString displayName() const; // CsvUiText.ColumnName
};

struct TableRow
{
	int sourceRecord = 0;
	QStringList values;
};

struct Projection
{
	std::vector<Column> columns;
	std::vector<TableRow> rows;
	int totalDataRecords = 0;
	std::optional<int> headerRecord;
	bool rowLimited = false;
	int columnCount() const { return static_cast<int>(columns.size()); }
	int displayedRows() const { return static_cast<int>(rows.size()); }
};

Projection project(const ParseResult& parse, HeaderMode header, int maxRows, int maxColumns, int maxCells);

// ---- CsvNumericValue (an exact decimal with a dot)
struct Decimal
{
	bool negative = false;
	QString integer;  // without leading zeros
	QString fraction; // without trailing zeros
	int compare(const Decimal& o) const;
	QString toString() const;
};
bool parseNumber(const QString& value, Decimal& out);

// ---- CsvDataViewDefinition, CsvTableView
enum class FilterOp
{
	Contains, DoesNotContain, Equals, DoesNotEqual, StartsWith, EndsWith,
	IsEmpty, IsNotEmpty, IsWhitespace, IsNotWhitespace,
	NumberEquals, GreaterThan, GreaterThanOrEqual, LessThan, LessThanOrEqual
};
enum class SortDirection { None, Ascending, Descending };
enum class SortKind { Text, Number };
QString sortDirectionText(SortDirection d);
QString sortKindText(SortKind k);

bool isWhitespaceOnly(const QString& s); // string.IsNullOrWhiteSpace, for a non-empty value

struct ColumnFilter
{
	static constexpr int MaximumValueLength = 4096;
	ColumnFilter(int column, FilterOp op, const QString& value = QString(), bool matchCase = false);
	int column;
	FilterOp op;
	QString value;
	bool matchCase;
	Decimal number;
	static bool isNumeric(FilterOp op);
	static bool requiresValue(FilterOp op);
	bool matches(const QString& value) const;
};

struct SortKey
{
	int column = 0;
	SortDirection direction = SortDirection::Ascending;
	SortKind kind = SortKind::Text;
};

struct DataView
{
	static constexpr int MaximumFilters = 8;
	static constexpr int MaximumSortKeys = 3;
	DataView() = default;
	DataView(std::vector<ColumnFilter> filters, bool any, std::vector<SortKey> sortKeys); // throws UserError
	std::vector<ColumnFilter> filters;
	bool any = false; // CsvFilterCombination.Any
	std::vector<SortKey> sortKeys;
	bool isActive() const { return !filters.empty() || !sortKeys.empty(); }
	bool matches(const TableRow& row) const;
};

struct ViewOptions
{
	QString searchText;
	std::optional<int> searchColumn;
	std::optional<int> sortColumn;
	SortDirection sortDirection = SortDirection::None;
	DataView dataView;
};

struct ViewResult
{
	std::vector<const TableRow*> rows;
	int totalRows = 0;
	QString searchText; // trimmed
	std::optional<int> searchColumn;
	std::optional<int> sortColumn;
	SortDirection sortDirection = SortDirection::None;
	DataView dataView;
	bool isFiltered() const { return !searchText.isEmpty() || !dataView.filters.empty(); }
	bool isSorted() const { return sortColumn && sortDirection != SortDirection::None; }
};

ViewResult buildView(const Projection& projection, const ViewOptions& options);

// the matching cells of a view, in row then column order (CsvCellSearchIndex)
struct SearchCell
{
	int row;
	int column;
	bool operator==(const SearchCell& o) const { return row == o.row && column == o.column; }
};
std::vector<SearchCell> searchCells(const ViewResult& view);
int searchMove(const std::vector<SearchCell>& cells, int row, int column, bool backwards);
int searchFind(const std::vector<SearchCell>& cells, int row, int column);

// ---- CsvColumnProfile
struct ColumnProfile
{
	int rows = 0, empty = 0, whitespace = 0, numeric = 0, distinct = 0, repeatedValues = 0, maximumLength = 0;
	std::optional<Decimal> minimum, maximum;
	std::vector<std::pair<QString, int>> mostFrequent;
};
ColumnProfile buildProfile(const std::vector<const TableRow*>& rows, int column, int sampleLimit = 20);

// ---- CsvCellTextCodec, CsvNaturalTextEdit
constexpr int MaximumCellLength = 1048576;
QString encodeExact(const QString& value);
bool decodeExact(const QString& encoded, QString& value, int& errorOffset);
struct TextMetrics
{
	int length = 0, spaces = 0, tabs = 0, crlf = 0, lf = 0, cr = 0;
};
TextMetrics measure(const QString& value);
QString naturalDisplay(const QString& value); // LF line breaks (NPLX: a Qt text box)
QString preferredLineEnding(const QString& value);
bool naturalApply(const QString& previous, const QString& editedDisplayCrLf, const QString& newLine, QString& value);

// ---- CsvClipboardMatrix
struct ClipboardMatrix
{
	std::vector<QStringList> rows;
	int columnCount = 1;
	int rowCount() const { return static_cast<int>(rows.size()); }
	bool isSingleCell() const { return rows.size() == 1 && columnCount == 1; }
	static ClipboardMatrix parse(const QString& text); // throws UserError
	QString toTabSeparated(const QString& newLine) const;
};

// ---- CsvSerializationPolicy, CsvSerializer
struct SerializationPolicy
{
	QChar delimiter;
	QChar quote = QLatin1Char('"');
	QString newLine = QStringLiteral("\r\n");
	static SerializationPolicy detect(const QString& source, QChar delimiter, QChar quote);
};
QString serializeRecord(const QStringList& values, int fieldCount, const SerializationPolicy& policy);

// ---- CsvEditSession + CsvRowEditModel
using RowId = long long; // >= 0: a source record, < 0: an inserted row (new:N)

struct EditRow
{
	RowId id = 0;
	QStringList values;
	bool deleted = false;
	bool inserted() const { return id < 0; }
};

struct DeleteResult
{
	int deletedSource = 0;
	int cancelledInserted = 0;
	bool hasChanges() const { return deletedSource + cancelledInserted > 0; }
};

class EditModel
{
public:
	EditModel(const QString& text, const ParseResult& parse, const Projection& projection); // throws UserError

	int columnCount() const { return _columns; }
	int visibleRowCount() const;
	int insertedRowCount() const;
	int deletedRowCount() const;
	int changedCellCount() const;
	int changedRowCount() const;
	bool isDirty() const { return changedRowCount() > 0; }
	bool isRecordDirty(int sourceRecord) const;

	std::vector<EditRow> visibleRows() const;
	EditRow row(RowId id) const; // throws std::out_of_range
	bool setCellValue(RowId id, int column, const QString& value);
	RowId appendRow();
	RowId insertRowAfter(RowId anchor);
	DeleteResult deleteRows(const std::vector<RowId>& ids);
	bool revertAll();
	QString preview() const; // the new document text

private:
	struct SourceRecord
	{
		QString raw;
		QString separatorAfter;
		QStringList original;
		QStringList current;
		int originalFieldCount = 0;
	};
	struct RowState
	{
		RowId id;
		QStringList inserted;
		bool deleted = false;
	};
	QStringList sourceValues(int record) const;
	int serializedFieldCount(int record) const;
	RowId insertAt(size_t index);
	size_t indexOf(RowId id) const;

	int _columns = 0;
	QString _prefix;
	QString _terminalSeparator;
	SerializationPolicy _policy;
	std::optional<int> _header;
	std::map<int, SourceRecord> _records;
	std::vector<int> _recordOrder;
	std::vector<RowState> _rows;
	std::vector<RowId> _baseline;
	RowId _nextInserted = -1;
};

// ---- CsvCellTransformPlan
enum class TransformKind { ReplaceText, Trim, Uppercase, Lowercase };
struct Transform
{
	TransformKind kind = TransformKind::ReplaceText;
	QString find;
	QString replacement;
	bool matchCase = true;
};
struct CellAddress
{
	RowId row;
	int column;
	bool operator<(const CellAddress& o) const { return row != o.row ? row < o.row : column < o.column; }
};
struct TransformChange
{
	CellAddress address;
	QString before;
	QString after;
};
struct TransformPlan
{
	int targetCells = 0;
	int changedRows = 0;
	std::vector<TransformChange> targets;
	std::vector<TransformChange> changes;
};
TransformPlan createTransform(const EditModel& model, const std::vector<CellAddress>& addresses, const Transform& transform); // throws
int applyTransform(EditModel& model, const TransformPlan& plan);                                                            // throws
QString transformSample(const QString& value);
} // namespace cve
