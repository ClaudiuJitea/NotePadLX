// CSV Visual Editor for NotePadLX: the data part, following upstream's CsvVisualEditor.Core (CsvParser,
// CsvDialectDetector, CsvTableProjector, CsvTableView, CsvDataViewDefinition, CsvNumericValue, CsvColumnProfile,
// CsvCellTextCodec, CsvNaturalTextEdit, CsvClipboardMatrix, CsvSerializer, CsvSerializationPolicy, CsvEditSession,
// CsvRowEditModel, CsvCellTransformPlan).
// Copyright (C) Zolnai Zsolt. GNU General Public License v3, see LICENSE.

#include "CveCore.h"

#include <QLocale>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <set>

namespace cve
{
QString formatNumber(long long n)
{
	static const QLocale english(QLocale::English, QLocale::UnitedStates);
	return english.toString(n);
}

bool isWhitespaceOnly(const QString& s)
{
	for (const QChar c : s)
		if (!c.isSpace())
			return false;
	return true;
}

QString severityText(Severity s)
{
	switch (s)
	{
	case Severity::Error:
		return QStringLiteral("Error");
	case Severity::Warning:
		return QStringLiteral("Warning");
	default:
		return QStringLiteral("Information");
	}
}

QString diagnosticText(const Diagnostic& d)
{
	if (d.code == QLatin1String("CSV001"))
		return QStringLiteral("A quote appeared inside an unquoted field.");
	if (d.code == QLatin1String("CSV002"))
		return QStringLiteral("Unexpected characters followed a closing quote.");
	if (d.code == QLatin1String("CSV003"))
		return QStringLiteral("The final quoted field was not terminated before the end of text.");
	if (d.code == QLatin1String("CSV004"))
	{
		if (d.actual && d.expected)
			return QStringLiteral("Record has %1 fields; expected %2 based on the sampled mode.").arg(*d.actual).arg(*d.expected);
		return QStringLiteral("The number of fields differs from the other records.");
	}
	if (d.code == QLatin1String("CSV005"))
		return QStringLiteral("A leading byte-order mark was excluded from the first field.");
	if (d.code == QLatin1String("CSVD001"))
		return QStringLiteral("The suggested delimiter has low confidence. Check the delimiter setting.");
	if (d.code == QLatin1String("CSVD002"))
		return QStringLiteral("No supported delimiter produced a sufficiently reliable multi-field structure.");
	if (d.code == QLatin1String("CSVD003"))
		return QStringLiteral("Two delimiter candidates have similar scores. Check the delimiter setting.");
	return QStringLiteral("Diagnostic code: %1.").arg(d.code);
}

bool ParseResult::hasErrors() const
{
	for (const Diagnostic& d : diagnostics)
		if (d.severity == Severity::Error)
			return true;
	return false;
}

namespace
{
// DetermineExpectedFieldCount / the mode group: the most frequent field count, the earliest on a tie
std::optional<std::pair<int, int>> modeFieldCount(const std::vector<Record>& records)
{
	std::map<int, std::pair<int, int>> groups; // count -> (records, first index)
	for (const Record& r : records)
	{
		if (r.isBlank())
			continue;
		auto it = groups.find(r.fieldCount());
		if (it == groups.end())
			groups.emplace(r.fieldCount(), std::make_pair(1, r.index));
		else
			it->second.first++;
	}
	std::optional<std::pair<int, int>> best; // (field count, records)
	int bestFirst = 0;
	for (const auto& [count, g] : groups)
		if (!best || g.first > best->second || (g.first == best->second && g.second < bestFirst))
		{
			best = std::make_pair(count, g.first);
			bestFirst = g.second;
		}
	return best;
}
} // namespace

ParseResult parse(const QString& text, QChar delimiter, int maximumRecords, int maximumCharacters, bool sample)
{
	ParseResult result;
	result.delimiter = delimiter;
	const QChar quote = result.quote;
	std::vector<Record>& records = result.records;
	std::vector<Diagnostic>& diagnostics = result.diagnostics;
	std::vector<Cell> cells;
	QString field;
	int position = 0;
	if (text.startsWith(QChar(0xFEFF)))
	{
		diagnostics.push_back({Severity::Information, QStringLiteral("CSV005"), 0, std::nullopt, std::nullopt, std::nullopt});
		position = 1;
	}
	const int length = static_cast<int>(text.size());
	const int scanEnd = maximumCharacters > 0 ? std::min(length, maximumCharacters) : length;
	bool stoppedAtSampleLimit = false;
	int recordIndex = 0;
	int recordStart = position;
	int fieldStart = position;
	bool fieldAtStart = true;
	bool fieldIsQuoted = false;
	bool inQuotedField = false;
	bool afterClosingQuote = false;
	bool recordHasData = false;

	auto addCell = [&](int endExclusive) { cells.push_back({field, {fieldStart, endExclusive - fieldStart}, fieldIsQuoted}); };
	auto addRecord = [&](int endExclusive) {
		records.push_back({recordIndex, cells, {recordStart, endExclusive - recordStart}});
		recordIndex++;
	};
	auto reachedLimit = [&] { return maximumRecords > 0 && static_cast<int>(records.size()) >= maximumRecords; };
	auto resetField = [&](int start) {
		field.clear();
		fieldStart = start;
		fieldAtStart = true;
		fieldIsQuoted = false;
		inQuotedField = false;
		afterClosingQuote = false;
	};
	auto resetRecord = [&](int start) {
		cells.clear();
		recordStart = start;
		recordHasData = false;
		resetField(start);
	};
	auto consumeLineBreak = [&](int pos) {
		if (text.at(pos) == QLatin1Char('\r') && pos + 1 < scanEnd && text.at(pos + 1) == QLatin1Char('\n'))
			return pos + 2;
		return pos + 1;
	};
	auto isLineBreak = [](QChar c) { return c == QLatin1Char('\r') || c == QLatin1Char('\n'); };

	while (position < scanEnd)
	{
		const QChar current = text.at(position);
		if (inQuotedField)
		{
			if (current == quote)
			{
				if (position + 1 < scanEnd && text.at(position + 1) == quote)
				{
					field += quote;
					position += 2;
					continue;
				}
				inQuotedField = false;
				afterClosingQuote = true;
				position++;
				continue;
			}
			field += current;
			position++;
			continue;
		}
		if (afterClosingQuote)
		{
			if (current == delimiter)
			{
				addCell(position);
				recordHasData = true;
				position++;
				resetField(position);
				continue;
			}
			if (isLineBreak(current))
			{
				addCell(position);
				addRecord(position);
				position = consumeLineBreak(position);
				if (reachedLimit())
				{
					stoppedAtSampleLimit = true;
					break;
				}
				resetRecord(position);
				continue;
			}
			diagnostics.push_back({Severity::Error, QStringLiteral("CSV002"), position, recordIndex, std::nullopt, std::nullopt});
			field += current;
			afterClosingQuote = false;
			fieldAtStart = false;
			recordHasData = true;
			position++;
			continue;
		}
		if (fieldAtStart && current == quote)
		{
			fieldIsQuoted = true;
			inQuotedField = true;
			fieldAtStart = false;
			recordHasData = true;
			position++;
			continue;
		}
		if (current == delimiter)
		{
			addCell(position);
			recordHasData = true;
			position++;
			resetField(position);
			continue;
		}
		if (isLineBreak(current))
		{
			addCell(position);
			addRecord(position);
			position = consumeLineBreak(position);
			if (reachedLimit())
			{
				stoppedAtSampleLimit = true;
				break;
			}
			resetRecord(position);
			continue;
		}
		if (current == quote)
			diagnostics.push_back({Severity::Error, QStringLiteral("CSV001"), position, recordIndex, std::nullopt, std::nullopt});
		field += current;
		fieldAtStart = false;
		recordHasData = true;
		position++;
	}
	const bool reachedTextEnd = position >= length;
	const bool reachedCharacterLimit = !reachedTextEnd && position >= scanEnd;
	if (!stoppedAtSampleLimit && !reachedCharacterLimit)
	{
		if (inQuotedField)
			diagnostics.push_back({Severity::Error, QStringLiteral("CSV003"), length, recordIndex, std::nullopt, std::nullopt});
		if (recordHasData || fieldStart < length || afterClosingQuote)
		{
			addCell(length);
			addRecord(length);
		}
	}
	if (auto mode = modeFieldCount(records))
		result.expectedFieldCount = mode->first;
	if (!sample && result.expectedFieldCount)
		for (const Record& r : records)
		{
			if (r.isBlank() || r.fieldCount() == *result.expectedFieldCount)
				continue;
			diagnostics.push_back({Severity::Warning, QStringLiteral("CSV004"), r.span.start, r.index, r.fieldCount(), *result.expectedFieldCount});
		}
	return result;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvDialectDetector

QString confidenceText(std::optional<Confidence> c)
{
	if (!c)
		return QStringLiteral("unknown");
	switch (*c)
	{
	case Confidence::High:
		return QStringLiteral("high");
	case Confidence::Medium:
		return QStringLiteral("medium");
	case Confidence::Low:
		return QStringLiteral("low");
	default:
		return QStringLiteral("none");
	}
}

QString delimiterText(QChar d)
{
	if (d == QLatin1Char(','))
		return QStringLiteral("comma");
	if (d == QLatin1Char(';'))
		return QStringLiteral("semicolon");
	if (d == QLatin1Char('\t'))
		return QStringLiteral("tab");
	return QString(d);
}

namespace
{
int candidateOrder(QChar d)
{
	if (d == QLatin1Char(','))
		return 0;
	if (d == QLatin1Char(';'))
		return 1;
	if (d == QLatin1Char('\t'))
		return 2;
	return 3;
}

CandidateScore scoreCandidate(const QString& text, QChar delimiter)
{
	const int maxRecords = 20, maxChars = 1048576;
	const ParseResult parsed = parse(text, delimiter, maxRecords, maxChars, true);
	int sampled = 0, mode = 0, consistent = 0, multi = 0;
	for (const Record& r : parsed.records)
		if (!r.isBlank())
		{
			sampled++;
			if (r.fieldCount() > 1)
				multi++;
		}
	if (sampled > 0)
		if (auto m = modeFieldCount(parsed.records))
		{
			mode = m->first;
			consistent = m->second;
		}
	const int sampledEnd = !parsed.records.empty() ? parsed.records.back().span.end() : std::min(static_cast<int>(text.size()), maxChars);
	// CountDelimitersOutsideQuotes
	int delimiterCount = 0, numericAdjacent = 0;
	bool inQuotes = false;
	const int scanEnd = std::min(static_cast<int>(text.size()), sampledEnd);
	for (int i = 0; i < scanEnd; i++)
	{
		const QChar c = text.at(i);
		if (c == QLatin1Char('"'))
		{
			if (inQuotes && i + 1 < scanEnd && text.at(i + 1) == QLatin1Char('"'))
			{
				i++;
				continue;
			}
			inQuotes = !inQuotes;
			continue;
		}
		if (inQuotes || c != delimiter)
			continue;
		delimiterCount++;
		if (delimiter == QLatin1Char(',') && i > 0 && i + 1 < scanEnd && text.at(i - 1).isDigit() && text.at(i + 1).isDigit())
			numericAdjacent++;
	}
	int errors = 0;
	for (const Diagnostic& d : parsed.diagnostics)
		if (d.severity == Severity::Error)
			errors++;
	int score = 0;
	if (sampled > 0 && mode > 1 && multi > 0)
	{
		const double ratio = consistent / static_cast<double>(sampled);
		score = 20;
		score += static_cast<int>(std::round(45 * ratio)); // MidpointRounding.AwayFromZero
		score += std::min(20, multi * 4);
		score += std::min(15, delimiterCount);
		score -= (sampled - consistent) * 8;
		score -= errors * 15;
		if (delimiter == QLatin1Char(',') && delimiterCount > 0 && numericAdjacent * 4 >= delimiterCount * 3 && mode <= 2)
			score -= 35;
		if (sampled == 1)
			score = std::min(score, 45);
		else if (sampled == 2)
			score = std::min(score, 70);
		score = std::clamp(score, 0, 100);
	}
	return {delimiter, score, sampled};
}
} // namespace

DetectionResult detect(const QString& text)
{
	DetectionResult result;
	for (const QChar d : {QChar(QLatin1Char(',')), QChar(QLatin1Char(';')), QChar(QLatin1Char('\t'))})
		result.candidates.push_back(scoreCandidate(text, d));
	std::stable_sort(result.candidates.begin(), result.candidates.end(), [](const CandidateScore& a, const CandidateScore& b) {
		if (a.score != b.score)
			return a.score > b.score;
		return candidateOrder(a.delimiter) < candidateOrder(b.delimiter);
	});
	const CandidateScore& best = result.candidates[0];
	const int gap = best.score - result.candidates[1].score;
	if (best.score < 35)
	{
		result.diagnostics.push_back({Severity::Warning, QStringLiteral("CSVD002"), 0, std::nullopt, std::nullopt, std::nullopt});
		return result;
	}
	if (best.score >= 80 && gap >= 15 && best.sampledRecords >= 3)
		result.confidence = Confidence::High;
	else if (best.score >= 60 && gap >= 10 && best.sampledRecords >= 2)
		result.confidence = Confidence::Medium;
	else
		result.confidence = Confidence::Low;
	if (gap < 10)
		result.diagnostics.push_back({Severity::Warning, QStringLiteral("CSVD003"), 0, std::nullopt, std::nullopt, std::nullopt});
	if (result.confidence == Confidence::Low)
		result.diagnostics.push_back({Severity::Warning, QStringLiteral("CSVD001"), 0, std::nullopt, std::nullopt, std::nullopt});
	result.suggested = best.delimiter;
	return result;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvTableProjector

QString Column::displayName() const
{
	return generatedName ? QStringLiteral("Column %1").arg(index + 1) : name;
}

Projection project(const ParseResult& parsed, HeaderMode header, int maxRows, int maxColumns, int maxCells)
{
	Projection p;
	const Record* headerRecord = header == HeaderMode::FirstRecord && !parsed.records.empty() ? &parsed.records[0] : nullptr;
	const int dataStart = headerRecord ? 1 : 0;
	p.totalDataRecords = static_cast<int>(parsed.records.size()) - dataStart;
	int columnCount = 0;
	for (const Record& r : parsed.records)
		columnCount = std::max(columnCount, r.fieldCount());
	if (columnCount > maxColumns)
		throw UserError(QStringLiteral("The parsed document contains %1 columns, which exceeds the current visual-table limit of %2. No columns were hidden.")
				.arg(formatNumber(columnCount), formatNumber(maxColumns)));
	if (columnCount > maxCells)
		throw UserError(QStringLiteral("One visual row would require %1 cells, which exceeds the current aggregate cell limit of %2. No columns were hidden.")
				.arg(formatNumber(columnCount), formatNumber(maxCells)));
	// the column names: the header, white space collapsed, unique ("name (2)"), or "Column N"
	QSet<QString> used; // OrdinalIgnoreCase
	for (int i = 0; i < columnCount; i++)
	{
		Column c;
		c.index = i;
		const QString raw = headerRecord && i < headerRecord->fieldCount() ? headerRecord->cells[static_cast<size_t>(i)].value : QString();
		c.generatedName = !headerRecord || i >= headerRecord->fieldCount() || isWhitespaceOnly(raw);
		QString base;
		if (headerRecord && !isWhitespaceOnly(raw))
		{
			bool previousWhitespace = false;
			for (const QChar ch : raw)
			{
				if (ch.isSpace())
				{
					if (!previousWhitespace && !base.isEmpty())
						base += QLatin1Char(' ');
					previousWhitespace = true;
					continue;
				}
				base += ch;
				previousWhitespace = false;
			}
			base = base.trimmed();
		}
		if (base.isEmpty())
			base = QStringLiteral("Column %1").arg(i + 1);
		if (headerRecord)
		{
			QString name = base;
			for (int suffix = 2; used.contains(name.toLower()); suffix++)
				name = QStringLiteral("%1 (%2)").arg(base).arg(suffix);
			used.insert(name.toLower());
			base = name;
		}
		c.name = base;
		p.columns.push_back(c);
	}
	const int byCells = columnCount == 0 ? maxRows : maxCells / columnCount;
	const int rowsToDisplay = std::min(p.totalDataRecords, std::min(maxRows, byCells));
	p.rows.reserve(static_cast<size_t>(std::max(0, rowsToDisplay)));
	for (int i = 0; i < rowsToDisplay; i++)
	{
		const Record& r = parsed.records[static_cast<size_t>(dataStart + i)];
		TableRow row;
		row.sourceRecord = r.index;
		for (int c = 0; c < columnCount; c++)
			row.values << (c < r.fieldCount() ? r.cells[static_cast<size_t>(c)].value : QString());
		p.rows.push_back(row);
	}
	if (headerRecord)
		p.headerRecord = headerRecord->index;
	p.rowLimited = p.totalDataRecords > rowsToDisplay;
	return p;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvNumericValue

int Decimal::compare(const Decimal& o) const
{
	const bool zero = integer.isEmpty() && fraction.isEmpty();
	const bool ozero = o.integer.isEmpty() && o.fraction.isEmpty();
	if (zero && ozero)
		return 0;
	const bool neg = negative && !zero, oneg = o.negative && !ozero;
	if (neg != oneg)
		return neg ? -1 : 1;
	int magnitude = 0;
	if (integer.size() != o.integer.size())
		magnitude = integer.size() < o.integer.size() ? -1 : 1;
	else if (integer != o.integer)
		magnitude = integer < o.integer ? -1 : 1;
	else
	{
		const qsizetype n = std::max(fraction.size(), o.fraction.size());
		const QString a = fraction.leftJustified(n, QLatin1Char('0')), b = o.fraction.leftJustified(n, QLatin1Char('0'));
		magnitude = a == b ? 0 : (a < b ? -1 : 1);
	}
	return neg ? -magnitude : magnitude;
}

QString Decimal::toString() const
{
	QString s = negative ? QStringLiteral("-") : QString();
	s += integer.isEmpty() ? QStringLiteral("0") : integer;
	if (!fraction.isEmpty())
		s += QLatin1Char('.') + fraction;
	return s;
}

bool parseNumber(const QString& value, Decimal& out)
{
	QString text = value.trimmed();
	if (text.isEmpty())
		return false;
	bool negative = text.at(0) == QLatin1Char('-');
	if (text.at(0) == QLatin1Char('-') || text.at(0) == QLatin1Char('+'))
		text = text.mid(1);
	if (text.isEmpty())
		return false;
	int dot = -1, digits = 0;
	for (int i = 0; i < text.size(); i++)
	{
		const QChar c = text.at(i);
		if (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
		{
			digits++;
			continue;
		}
		if (c == QLatin1Char('.') && dot < 0)
		{
			dot = i;
			continue;
		}
		return false;
	}
	if (digits == 0)
		return false;
	QString integer = dot < 0 ? text : text.left(dot);
	QString fraction = dot < 0 ? QString() : text.mid(dot + 1);
	while (integer.startsWith(QLatin1Char('0')))
		integer.remove(0, 1);
	while (fraction.endsWith(QLatin1Char('0')))
		fraction.chop(1);
	if (integer.size() > 29 || fraction.size() > 28)
		return false;
	// System.Decimal: 96-bit integer, at most 28 decimals; the round trip fails beyond its precision
	if (integer.size() + fraction.size() > 29
		|| (integer.size() + fraction.size() == 29 && (integer + fraction) > QLatin1String("79228162514264337593543950335")))
		return false;
	if (integer.isEmpty() && fraction.isEmpty())
		negative = false;
	out.negative = negative;
	out.integer = integer;
	out.fraction = fraction;
	return true;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvDataViewDefinition, CsvTableViewBuilder

QString sortDirectionText(SortDirection d)
{
	switch (d)
	{
	case SortDirection::Ascending:
		return QStringLiteral("Ascending");
	case SortDirection::Descending:
		return QStringLiteral("Descending");
	default:
		return QStringLiteral("Original order");
	}
}

QString sortKindText(SortKind k)
{
	return k == SortKind::Number ? QStringLiteral("Number") : QStringLiteral("Text");
}

bool ColumnFilter::isNumeric(FilterOp op)
{
	return op == FilterOp::NumberEquals || op == FilterOp::GreaterThan || op == FilterOp::GreaterThanOrEqual || op == FilterOp::LessThan || op == FilterOp::LessThanOrEqual;
}

bool ColumnFilter::requiresValue(FilterOp op)
{
	return !(op == FilterOp::IsEmpty || op == FilterOp::IsNotEmpty || op == FilterOp::IsWhitespace || op == FilterOp::IsNotWhitespace);
}

ColumnFilter::ColumnFilter(int column_, FilterOp op_, const QString& value_, bool matchCase_) : column(column_), op(op_), matchCase(matchCase_)
{
	if (value_.size() > MaximumValueLength)
		throw UserError(QStringLiteral("A filter value may contain at most 4,096 characters."));
	value = requiresValue(op) ? value_ : QString();
	if (isNumeric(op) && !parseNumber(value_, number))
		throw UserError(QStringLiteral("Use an exact decimal number with a dot, such as -12.5. Grouping, exponents and rounded values are not supported."));
}

bool ColumnFilter::matches(const QString& v) const
{
	const Qt::CaseSensitivity cs = matchCase ? Qt::CaseSensitive : Qt::CaseInsensitive;
	if (isNumeric(op))
	{
		Decimal n;
		if (!parseNumber(v, n))
			return false;
		const int r = n.compare(number);
		switch (op)
		{
		case FilterOp::NumberEquals:
			return r == 0;
		case FilterOp::GreaterThan:
			return r > 0;
		case FilterOp::GreaterThanOrEqual:
			return r >= 0;
		case FilterOp::LessThan:
			return r < 0;
		case FilterOp::LessThanOrEqual:
			return r <= 0;
		default:
			return false;
		}
	}
	switch (op)
	{
	case FilterOp::Contains:
		return v.contains(value, cs);
	case FilterOp::DoesNotContain:
		return !v.contains(value, cs);
	case FilterOp::Equals:
		return v.compare(value, cs) == 0;
	case FilterOp::DoesNotEqual:
		return v.compare(value, cs) != 0;
	case FilterOp::StartsWith:
		return v.startsWith(value, cs);
	case FilterOp::EndsWith:
		return v.endsWith(value, cs);
	case FilterOp::IsEmpty:
		return v.isEmpty();
	case FilterOp::IsNotEmpty:
		return !v.isEmpty();
	case FilterOp::IsWhitespace:
		return !v.isEmpty() && isWhitespaceOnly(v);
	case FilterOp::IsNotWhitespace:
		return v.isEmpty() || !isWhitespaceOnly(v);
	default:
		return false;
	}
}

DataView::DataView(std::vector<ColumnFilter> filters_, bool any_, std::vector<SortKey> sortKeys_)
	: filters(std::move(filters_)), any(any_), sortKeys(std::move(sortKeys_))
{
	if (filters.size() > MaximumFilters)
		throw UserError(QStringLiteral("Use at most eight non-null filter conditions."));
	if (sortKeys.size() > MaximumSortKeys)
		throw UserError(QStringLiteral("Use at most three non-null sort levels."));
	QSet<int> columns;
	for (const SortKey& k : sortKeys)
		columns.insert(k.column);
	if (columns.size() != static_cast<qsizetype>(sortKeys.size()))
		throw UserError(QStringLiteral("Each sort level must use a different column."));
}

bool DataView::matches(const TableRow& row) const
{
	if (filters.empty())
		return true;
	for (const ColumnFilter& f : filters)
	{
		const bool m = f.matches(row.values.at(f.column));
		if (!any && !m)
			return false;
		if (any && m)
			return true;
	}
	return !any;
}

ViewResult buildView(const Projection& projection, const ViewOptions& options)
{
	for (const ColumnFilter& f : options.dataView.filters)
		if (f.column >= projection.columnCount())
			throw UserError(QStringLiteral("View rules refer to a column outside the current table."));
	for (const SortKey& k : options.dataView.sortKeys)
		if (k.column >= projection.columnCount())
			throw UserError(QStringLiteral("View rules refer to a column outside the current table."));
	ViewResult view;
	view.totalRows = projection.displayedRows();
	view.searchText = options.searchText.trimmed();
	view.searchColumn = options.searchColumn;
	view.dataView = options.dataView;
	struct Indexed
	{
		const TableRow* row;
		int index;
	};
	std::vector<Indexed> rows;
	for (size_t i = 0; i < projection.rows.size(); ++i)
	{
		const TableRow& r = projection.rows[i];
		if (!view.searchText.isEmpty())
		{
			bool match = false;
			if (options.searchColumn)
				match = r.values.at(*options.searchColumn).contains(view.searchText, Qt::CaseInsensitive);
			else
				for (const QString& v : r.values)
					if (v.contains(view.searchText, Qt::CaseInsensitive))
					{
						match = true;
						break;
					}
			if (!match)
				continue;
		}
		if (!options.dataView.matches(r))
			continue;
		rows.push_back({&r, static_cast<int>(i)});
	}
	const auto& keys = options.dataView.sortKeys;
	if (!keys.empty())
	{
		std::vector<std::map<int, std::optional<Decimal>>> numbers(keys.size());
		for (size_t k = 0; k < keys.size(); k++)
			if (keys[k].kind == SortKind::Number)
				for (const Indexed& e : rows)
				{
					Decimal n;
					numbers[k][e.index] = parseNumber(e.row->values.at(keys[k].column), n) ? std::optional<Decimal>(n) : std::nullopt;
				}
		std::sort(rows.begin(), rows.end(), [&](const Indexed& l, const Indexed& r) {
			for (size_t k = 0; k < keys.size(); k++)
			{
				int c = 0;
				if (keys[k].kind == SortKind::Number)
				{
					const auto& a = numbers[k][l.index];
					const auto& b = numbers[k][r.index];
					if (a.has_value() != b.has_value())
						return a.has_value(); // invalid values last in either direction
					c = a ? a->compare(*b) : 0;
				}
				else
					c = QString::compare(l.row->values.at(keys[k].column), r.row->values.at(keys[k].column), Qt::CaseInsensitive);
				if (c != 0)
					return keys[k].direction == SortDirection::Ascending ? c < 0 : c > 0;
			}
			return l.index < r.index;
		});
		view.sortColumn = keys.front().column;
		view.sortDirection = keys.front().direction;
	}
	else if (options.sortColumn && options.sortDirection != SortDirection::None)
	{
		const int col = *options.sortColumn;
		const bool asc = options.sortDirection == SortDirection::Ascending;
		std::stable_sort(rows.begin(), rows.end(), [&](const Indexed& l, const Indexed& r) {
			const int c = QString::compare(l.row->values.at(col), r.row->values.at(col), Qt::CaseInsensitive);
			return asc ? c < 0 : c > 0;
		});
		view.sortColumn = options.sortColumn;
		view.sortDirection = options.sortDirection;
	}
	else
	{
		view.sortColumn = options.sortColumn;
		view.sortDirection = options.sortDirection;
	}
	for (const Indexed& e : rows)
		view.rows.push_back(e.row);
	return view;
}

std::vector<SearchCell> searchCells(const ViewResult& view)
{
	std::vector<SearchCell> cells;
	if (view.searchText.isEmpty())
		return cells;
	for (size_t r = 0; r < view.rows.size(); r++)
	{
		const QStringList& values = view.rows[r]->values;
		const int first = view.searchColumn.value_or(0);
		const int last = view.searchColumn ? first + 1 : static_cast<int>(values.size());
		for (int c = first; c < last; c++)
			if (c >= 0 && c < values.size() && values.at(c).contains(view.searchText, Qt::CaseInsensitive))
				cells.push_back({static_cast<int>(r), c});
	}
	return cells;
}

namespace
{
int lowerBound(const std::vector<SearchCell>& cells, int row, int column)
{
	int low = 0, high = static_cast<int>(cells.size());
	while (low < high)
	{
		const int middle = low + (high - low) / 2;
		const SearchCell& c = cells[static_cast<size_t>(middle)];
		if (c.row < row || (c.row == row && c.column < column))
			low = middle + 1;
		else
			high = middle;
	}
	return low;
}
} // namespace

int searchFind(const std::vector<SearchCell>& cells, int row, int column)
{
	const int p = lowerBound(cells, row, column);
	return p < static_cast<int>(cells.size()) && cells[static_cast<size_t>(p)] == SearchCell{row, column} ? p : -1;
}

int searchMove(const std::vector<SearchCell>& cells, int row, int column, bool backwards)
{
	const int count = static_cast<int>(cells.size());
	if (count == 0)
		return -1;
	if (row < 0 || column < 0)
		return backwards ? count - 1 : 0;
	int p = lowerBound(cells, row, column);
	const bool exact = p < count && cells[static_cast<size_t>(p)] == SearchCell{row, column};
	if (backwards)
		return p == 0 ? count - 1 : p - 1;
	if (exact)
		p++;
	return p == count ? 0 : p;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvColumnProfile

ColumnProfile buildProfile(const std::vector<const TableRow*>& rows, int column, int sampleLimit)
{
	ColumnProfile p;
	std::map<QString, int> frequencies; // ordinal
	for (const TableRow* row : rows)
	{
		const QString& v = row->values.at(column);
		if (v.isEmpty())
			p.empty++;
		else if (isWhitespaceOnly(v))
			p.whitespace++;
		p.maximumLength = std::max(p.maximumLength, static_cast<int>(v.size()));
		frequencies[v]++;
		Decimal n;
		if (parseNumber(v, n))
		{
			p.numeric++;
			if (!p.minimum || n.compare(*p.minimum) < 0)
				p.minimum = n;
			if (!p.maximum || n.compare(*p.maximum) > 0)
				p.maximum = n;
		}
	}
	p.rows = static_cast<int>(rows.size());
	p.distinct = static_cast<int>(frequencies.size());
	std::vector<std::pair<QString, int>> sorted(frequencies.begin(), frequencies.end());
	for (const auto& e : sorted)
		if (e.second > 1)
			p.repeatedValues++;
	std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
	sorted.resize(std::min(sorted.size(), static_cast<size_t>(sampleLimit)));
	p.mostFrequent = sorted;
	return p;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvCellTextCodec, CsvNaturalTextEdit

QString encodeExact(const QString& value)
{
	QString r;
	r.reserve(value.size());
	for (const QChar c : value)
	{
		switch (c.unicode())
		{
		case ' ':
			r += QChar(0x00B7);
			break;
		case '\\':
			r += QStringLiteral("\\\\");
			break;
		case '\t':
			r += QStringLiteral("\\t");
			break;
		case '\r':
			r += QStringLiteral("\\r");
			break;
		case '\n':
			r += QStringLiteral("\\n");
			break;
		default:
			if (c.unicode() == 0x00B7 || c.isSpace() || c.category() == QChar::Other_Control || c.isSurrogate() || c.category() == QChar::Other_Format)
				r += QStringLiteral("\\u") + QStringLiteral("%1").arg(static_cast<int>(c.unicode()), 4, 16, QLatin1Char('0')).toUpper();
			else
				r += c;
		}
	}
	return r;
}

bool decodeExact(const QString& encoded, QString& value, int& errorOffset)
{
	value.clear();
	errorOffset = -1;
	if (encoded.size() > MaximumCellLength * 6)
		return false;
	QString r;
	for (int i = 0; i < encoded.size(); i++)
	{
		QChar c = encoded.at(i);
		if (c.unicode() == 0x00B7)
			c = QLatin1Char(' ');
		else if (c == QLatin1Char('\\'))
		{
			const int start = i;
			if (++i == encoded.size())
			{
				errorOffset = start;
				return false;
			}
			switch (encoded.at(i).unicode())
			{
			case '\\':
				c = QLatin1Char('\\');
				break;
			case 't':
				c = QLatin1Char('\t');
				break;
			case 'r':
				c = QLatin1Char('\r');
				break;
			case 'n':
				c = QLatin1Char('\n');
				break;
			case 'u':
			{
				bool ok = false;
				const QString hex = encoded.mid(i + 1, 4);
				const ushort code = hex.size() == 4 ? hex.toUShort(&ok, 16) : 0;
				if (i + 4 >= encoded.size() || !ok || hex.contains(QLatin1Char('+')) || hex.contains(QLatin1Char('-')))
				{
					errorOffset = start;
					return false;
				}
				c = QChar(code);
				i += 4;
				break;
			}
			default:
				errorOffset = start;
				return false;
			}
		}
		if (r.size() == MaximumCellLength)
			return false;
		r += c;
	}
	value = r;
	return true;
}

TextMetrics measure(const QString& value)
{
	TextMetrics m;
	m.length = static_cast<int>(value.size());
	for (int i = 0; i < value.size(); i++)
	{
		switch (value.at(i).unicode())
		{
		case ' ':
			m.spaces++;
			break;
		case '\t':
			m.tabs++;
			break;
		case '\r':
			if (i + 1 < value.size() && value.at(i + 1) == QLatin1Char('\n'))
			{
				m.crlf++;
				i++;
			}
			else
				m.cr++;
			break;
		case '\n':
			m.lf++;
			break;
		default:
			break;
		}
	}
	return m;
}

namespace
{
QString normalizeBreaks(const QString& v)
{
	return QString(v).replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
}

int rawOffset(const QString& raw, int normalizedOffset)
{
	int rawIndex = 0;
	for (int count = 0; count < normalizedOffset; count++, rawIndex++)
		if (raw.at(rawIndex) == QLatin1Char('\r') && rawIndex + 1 < raw.size() && raw.at(rawIndex + 1) == QLatin1Char('\n'))
			rawIndex++;
	return rawIndex;
}
} // namespace

QString naturalDisplay(const QString& value)
{
	return normalizeBreaks(value);
}

QString preferredLineEnding(const QString& value)
{
	for (int i = 0; i < value.size(); i++)
	{
		if (value.at(i) == QLatin1Char('\n'))
			return QStringLiteral("\n");
		if (value.at(i) == QLatin1Char('\r'))
			return i + 1 < value.size() && value.at(i + 1) == QLatin1Char('\n') ? QStringLiteral("\r\n") : QStringLiteral("\r");
	}
	return QStringLiteral("\r\n");
}

bool naturalApply(const QString& previous, const QString& editedDisplay, const QString& newLine, QString& value)
{
	value.clear();
	if (previous.size() > MaximumCellLength || editedDisplay.size() > 2 * MaximumCellLength)
		return false;
	const QString before = normalizeBreaks(previous);
	const QString after = normalizeBreaks(editedDisplay);
	if (before == after)
	{
		value = previous;
		return true;
	}
	int prefix = 0;
	while (prefix < before.size() && prefix < after.size() && before.at(prefix) == after.at(prefix))
		prefix++;
	int suffix = 0;
	while (suffix < before.size() - prefix && suffix < after.size() - prefix && before.at(before.size() - 1 - suffix) == after.at(after.size() - 1 - suffix))
		suffix++;
	const int start = rawOffset(previous, prefix);
	const int end = rawOffset(previous, static_cast<int>(before.size()) - suffix);
	const int insertedStart = rawOffset(editedDisplay, prefix);
	const int insertedEnd = rawOffset(editedDisplay, static_cast<int>(after.size()) - suffix);
	QString replacement = editedDisplay.mid(insertedStart, insertedEnd - insertedStart);
	const QString withoutPairs = QString(replacement).remove(QStringLiteral("\r\n"));
	if (!withoutPairs.contains(QLatin1Char('\r')) && !withoutPairs.contains(QLatin1Char('\n')))
		replacement.replace(QStringLiteral("\r\n"), newLine);
	if (start + replacement.size() + previous.size() - end > MaximumCellLength)
		return false;
	value = previous.left(start) + replacement + previous.mid(end);
	return true;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvClipboardMatrix

ClipboardMatrix ClipboardMatrix::parse(const QString& text)
{
	const int maxRows = 10000, maxColumns = 512, maxCells = 250000;
	if (text.size() > 16 * 1024 * 1024)
		throw UserError(QStringLiteral("The clipboard text exceeds the safe 16 Mi UTF-16-character limit."));
	for (const QChar c : text)
	{
		if (c == QLatin1Char('\t') || c == QLatin1Char('\r') || c == QLatin1Char('\n'))
			continue;
		if (c.unicode() == 0 || c.category() == QChar::Other_Control)
			throw UserError(QStringLiteral("The clipboard contains an unsupported control character."));
	}
	QStringList physical;
	const QString tooManyRows = QStringLiteral("The clipboard contains more rows than the editor can paste safely.");
	int start = 0;
	for (int i = 0; i < text.size(); i++)
	{
		if (text.at(i) != QLatin1Char('\r') && text.at(i) != QLatin1Char('\n'))
			continue;
		if (physical.size() >= maxRows)
			throw UserError(tooManyRows);
		physical << text.mid(start, i - start);
		if (text.at(i) == QLatin1Char('\r') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\n'))
			i++;
		start = i + 1;
	}
	if (start < text.size())
	{
		if (physical.size() >= maxRows)
			throw UserError(tooManyRows);
		physical << text.mid(start);
	}
	else if (physical.isEmpty())
		physical << QString();
	ClipboardMatrix m;
	int expected = -1;
	for (int r = 0; r < physical.size(); r++)
	{
		const QStringList cells = physical.at(r).split(QLatin1Char('\t'));
		if (cells.size() > maxColumns)
			throw UserError(QStringLiteral("The clipboard contains more columns than the editor can paste safely."));
		expected = expected < 0 ? static_cast<int>(cells.size()) : expected;
		if (cells.size() != expected)
			throw UserError(QStringLiteral("Clipboard rows must form one rectangular cell matrix."));
		if (static_cast<long long>(r + 1) * expected > maxCells)
			throw UserError(QStringLiteral("The clipboard cell matrix exceeds the safe paste limit."));
		m.rows.push_back(cells);
	}
	m.columnCount = std::max(expected, 1);
	return m;
}

QString ClipboardMatrix::toTabSeparated(const QString& newLine) const
{
	QStringList lines;
	for (const QStringList& r : rows)
		lines << r.join(QLatin1Char('\t'));
	return lines.join(newLine);
}

// ---------------------------------------------------------------------------------------------------------------
// CsvSerializationPolicy, CsvSerializer

SerializationPolicy SerializationPolicy::detect(const QString& source, QChar delimiter, QChar quote)
{
	SerializationPolicy p;
	p.delimiter = delimiter;
	p.quote = quote;
	auto lineBreak = [&](int i) {
		return source.at(i) == QLatin1Char('\r') && i + 1 < source.size() && source.at(i + 1) == QLatin1Char('\n') ? QStringLiteral("\r\n") : QString(source.at(i));
	};
	bool fieldAtStart = true, inQuoted = false, afterClosing = false;
	for (int i = 0; i < source.size(); i++)
	{
		const QChar c = source.at(i);
		if (inQuoted)
		{
			if (c != quote)
				continue;
			if (i + 1 < source.size() && source.at(i + 1) == quote)
			{
				i++;
				continue;
			}
			inQuoted = false;
			afterClosing = true;
			continue;
		}
		if (afterClosing)
		{
			if (c == delimiter)
			{
				fieldAtStart = true;
				afterClosing = false;
				continue;
			}
			if (c == QLatin1Char('\r') || c == QLatin1Char('\n'))
			{
				p.newLine = lineBreak(i);
				return p;
			}
			fieldAtStart = false;
			afterClosing = false;
			continue;
		}
		if (fieldAtStart && c == quote)
		{
			fieldAtStart = false;
			inQuoted = true;
			continue;
		}
		if (c == delimiter)
		{
			fieldAtStart = true;
			continue;
		}
		if (c == QLatin1Char('\r') || c == QLatin1Char('\n'))
		{
			p.newLine = lineBreak(i);
			return p;
		}
		fieldAtStart = false;
	}
	return p;
}

QString serializeRecord(const QStringList& values, int fieldCount, const SerializationPolicy& policy)
{
	QString out;
	for (int i = 0; i < fieldCount; i++)
	{
		if (i > 0)
			out += policy.delimiter;
		const QString& v = values.at(i);
		const bool quote = v.contains(policy.delimiter) || v.contains(policy.quote) || v.contains(QLatin1Char('\r')) || v.contains(QLatin1Char('\n'))
			|| (!v.isEmpty() && (v.at(0).isSpace() || v.at(v.size() - 1).isSpace()));
		if (!quote)
		{
			out += v;
			continue;
		}
		out += policy.quote;
		for (const QChar c : v)
		{
			if (c == policy.quote)
				out += policy.quote;
			out += c;
		}
		out += policy.quote;
	}
	return out;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvEditSession + CsvRowEditModel

EditModel::EditModel(const QString& text, const ParseResult& parsed, const Projection& projection)
{
	if (parsed.hasErrors())
		throw UserError(QStringLiteral("Editing cannot start while the parsed CSV contains errors."));
	if (projection.rowLimited || projection.displayedRows() != projection.totalDataRecords)
		throw UserError(QStringLiteral("Editing cannot start from a row-limited visual projection."));
	_columns = projection.columnCount();
	_header = projection.headerRecord;
	_policy = SerializationPolicy::detect(text, parsed.delimiter, parsed.quote);
	_prefix = parsed.records.empty() ? text : text.left(parsed.records[0].span.start);
	for (size_t i = 0; i < parsed.records.size(); ++i)
	{
		const Record& r = parsed.records[i];
		const int next = i + 1 < parsed.records.size() ? parsed.records[i + 1].span.start : static_cast<int>(text.size());
		SourceRecord s;
		s.raw = text.mid(r.span.start, r.span.length);
		s.separatorAfter = text.mid(r.span.end(), next - r.span.end());
		for (int c = 0; c < _columns; c++)
			s.original << (c < r.fieldCount() ? r.cells[static_cast<size_t>(c)].value : QString());
		s.current = s.original;
		s.originalFieldCount = r.fieldCount();
		_records.emplace(r.index, s);
		_recordOrder.push_back(r.index);
	}
	// ValidateExactSourceReconstruction
	QString rebuilt = _prefix;
	for (const int idx : _recordOrder)
		rebuilt += _records[idx].raw + _records[idx].separatorAfter;
	if (rebuilt != text)
		throw UserError(QStringLiteral("The operation could not be completed. Check the document, selected values and size limits."));
	if (!parsed.records.empty())
		_terminalSeparator = _records[parsed.records.back().index].separatorAfter;
	for (const TableRow& r : projection.rows)
	{
		_rows.push_back({static_cast<RowId>(r.sourceRecord), QStringList(), false});
		_baseline.push_back(r.sourceRecord);
	}
}

int EditModel::visibleRowCount() const
{
	int n = 0;
	for (const RowState& r : _rows)
		if (!r.deleted)
			n++;
	return n;
}

int EditModel::insertedRowCount() const
{
	int n = 0;
	for (const RowState& r : _rows)
		if (r.id < 0)
			n++;
	return n;
}

int EditModel::deletedRowCount() const
{
	int n = 0;
	for (const RowState& r : _rows)
		if (r.id >= 0 && r.deleted)
			n++;
	return n;
}

bool EditModel::isRecordDirty(int record) const
{
	auto it = _records.find(record);
	return it != _records.end() && it->second.current != it->second.original;
}

int EditModel::changedCellCount() const
{
	int n = 0;
	for (const auto& [idx, s] : _records)
		for (int c = 0; c < _columns; c++)
			if (s.current.at(c) != s.original.at(c))
				n++;
	return n;
}

int EditModel::changedRowCount() const
{
	int changed = insertedRowCount() + deletedRowCount();
	for (const auto& [idx, s] : _records)
		if (s.current != s.original)
			changed++;
	for (const RowState& r : _rows)
		if (r.id >= 0 && r.deleted && isRecordDirty(static_cast<int>(r.id)))
			changed--;
	return changed;
}

QStringList EditModel::sourceValues(int record) const
{
	return _records.at(record).current;
}

size_t EditModel::indexOf(RowId id) const
{
	for (size_t i = 0; i < _rows.size(); ++i)
		if (_rows[i].id == id)
			return i;
	throw std::out_of_range("The row is not part of this edit session.");
}

std::vector<EditRow> EditModel::visibleRows() const
{
	std::vector<EditRow> rows;
	for (const RowState& r : _rows)
		if (!r.deleted)
			rows.push_back({r.id, r.id < 0 ? r.inserted : sourceValues(static_cast<int>(r.id)), false});
	return rows;
}

EditRow EditModel::row(RowId id) const
{
	const RowState& r = _rows[indexOf(id)];
	return {r.id, r.id < 0 ? r.inserted : sourceValues(static_cast<int>(r.id)), r.deleted};
}

bool EditModel::setCellValue(RowId id, int column, const QString& value)
{
	if (column < 0 || column >= _columns)
		throw std::out_of_range("The column index is outside the edit session.");
	RowState& r = _rows[indexOf(id)];
	if (r.deleted)
		throw std::out_of_range("A deleted row cannot be edited.");
	QString& target = r.id < 0 ? r.inserted[column] : _records[static_cast<int>(r.id)].current[column];
	if (target == value)
		return false;
	target = value;
	return true;
}

RowId EditModel::insertAt(size_t index)
{
	const RowId id = _nextInserted--;
	RowState r{id, QStringList(), false};
	for (int c = 0; c < _columns; c++)
		r.inserted << QString();
	_rows.insert(_rows.begin() + static_cast<std::ptrdiff_t>(index), r);
	return id;
}

RowId EditModel::appendRow()
{
	return insertAt(_rows.size());
}

RowId EditModel::insertRowAfter(RowId anchor)
{
	return insertAt(indexOf(anchor) + 1);
}

DeleteResult EditModel::deleteRows(const std::vector<RowId>& ids)
{
	DeleteResult result;
	for (const RowId id : ids)
		indexOf(id); // all of them must exist first
	for (const RowId id : ids)
	{
		const size_t i = indexOf(id);
		if (id < 0)
		{
			_rows.erase(_rows.begin() + static_cast<std::ptrdiff_t>(i));
			result.cancelledInserted++;
		}
		else if (!_rows[i].deleted)
		{
			_rows[i].deleted = true;
			result.deletedSource++;
		}
	}
	return result;
}

bool EditModel::revertAll()
{
	if (!isDirty())
		return false;
	for (auto& [idx, s] : _records)
		s.current = s.original;
	_rows.clear();
	for (const RowId id : _baseline)
		_rows.push_back({id, QStringList(), false});
	return true;
}

int EditModel::serializedFieldCount(int record) const
{
	const SourceRecord& s = _records.at(record);
	for (int i = static_cast<int>(s.current.size()) - 1; i >= s.originalFieldCount; i--)
		if (!s.current.at(i).isEmpty())
			return i + 1;
	return s.originalFieldCount;
}

QString EditModel::preview() const
{
	struct Out
	{
		std::optional<int> source;
		QStringList inserted;
	};
	std::vector<Out> out;
	if (_header)
		out.push_back({*_header, QStringList()});
	for (const RowState& r : _rows)
	{
		if (r.deleted)
			continue;
		if (r.id < 0)
			out.push_back({std::nullopt, r.inserted});
		else
			out.push_back({static_cast<int>(r.id), QStringList()});
	}
	QString text = _prefix;
	for (size_t i = 0; i < out.size(); ++i)
	{
		const Out& o = out[i];
		if (o.source)
		{
			const SourceRecord& s = _records.at(*o.source);
			if (s.current == s.original)
				text += s.raw;
			else
				text += serializeRecord(s.current, serializedFieldCount(*o.source), _policy);
		}
		else
			text += serializeRecord(o.inserted, _columns, _policy);
		if (i + 1 < out.size())
		{
			QString separator;
			if (o.source)
				separator = _records.at(*o.source).separatorAfter;
			text += separator.isEmpty() ? _policy.newLine : separator;
		}
		else
			text += _terminalSeparator;
	}
	return text;
}

// ---------------------------------------------------------------------------------------------------------------
// CsvCellTransformPlan

TransformPlan createTransform(const EditModel& model, const std::vector<CellAddress>& addresses, const Transform& t)
{
	if (t.kind == TransformKind::ReplaceText && t.find.isEmpty())
		throw UserError(QStringLiteral("Enter non-empty text to find."));
	TransformPlan plan;
	std::set<CellAddress> seen;
	std::map<RowId, EditRow> rows;
	long long resultCharacters = 0;
	const long long maxCharacters = 16LL * 1024 * 1024;
	const Qt::CaseSensitivity cs = t.matchCase ? Qt::CaseSensitive : Qt::CaseInsensitive;
	for (const CellAddress& a : addresses)
	{
		if (!seen.insert(a).second)
			continue;
		if (seen.size() > 250000)
			throw UserError(QStringLiteral("The transformation exceeds the cell limit. Select a smaller scope."));
		auto it = rows.find(a.row);
		if (it == rows.end())
			it = rows.emplace(a.row, model.row(a.row)).first;
		if (it->second.deleted || a.column < 0 || a.column >= model.columnCount())
			throw UserError(QStringLiteral("The target is not an editable CSV cell."));
		const QString before = it->second.values.at(a.column);
		QString after;
		switch (t.kind)
		{
		case TransformKind::ReplaceText:
			after = QString(before).replace(t.find, t.replacement, cs);
			break;
		case TransformKind::Trim:
			after = before.trimmed();
			break;
		case TransformKind::Uppercase:
			after = before.toUpper();
			break;
		case TransformKind::Lowercase:
			after = before.toLower();
			break;
		}
		resultCharacters += after.size();
		if (resultCharacters > maxCharacters)
			throw UserError(QStringLiteral("The transformation exceeds the text limit. Select a smaller scope."));
		plan.targets.push_back({a, before, after});
	}
	std::set<RowId> changedRows;
	for (const TransformChange& c : plan.targets)
		if (c.before != c.after)
		{
			plan.changes.push_back(c);
			changedRows.insert(c.address.row);
		}
	plan.targetCells = static_cast<int>(plan.targets.size());
	plan.changedRows = static_cast<int>(changedRows.size());
	return plan;
}

int applyTransform(EditModel& model, const TransformPlan& plan)
{
	for (const TransformChange& c : plan.targets)
	{
		const EditRow r = model.row(c.address.row);
		if (r.deleted || r.values.at(c.address.column) != c.before)
			throw UserError(QStringLiteral("Previewed cells changed. Create a new preview."));
	}
	int applied = 0;
	for (const TransformChange& c : plan.changes)
	{
		model.setCellValue(c.address.row, c.address.column, c.after);
		applied++;
	}
	return applied;
}

QString transformSample(const QString& value)
{
	qsizetype length = std::min<qsizetype>(value.size(), 240);
	if (length < value.size() && length > 0 && value.at(length - 1).isHighSurrogate())
		length--;
	QString b = QStringLiteral("\u27E6");
	for (qsizetype i = 0; i < length; ++i)
	{
		const QChar c = value.at(i);
		switch (c.unicode())
		{
		case ' ':
			b += QChar(0x00B7);
			break;
		case '\t':
			b += QStringLiteral("\\t");
			break;
		case '\r':
			b += QStringLiteral("\\r");
			break;
		case '\n':
			b += QStringLiteral("\\n");
			break;
		case '\\':
			b += QStringLiteral("\\\\");
			break;
		case 0x00B7:
			b += QStringLiteral("\\u00B7");
			break;
		case 0x27E6:
			b += QStringLiteral("\\u27E6");
			break;
		case 0x27E7:
			b += QStringLiteral("\\u27E7");
			break;
		default:
			if (c.isSpace() || c.category() == QChar::Other_Control)
				b += QStringLiteral("\\u") + QStringLiteral("%1").arg(static_cast<int>(c.unicode()), 4, 16, QLatin1Char('0')).toUpper();
			else
				b += c;
		}
	}
	if (length < value.size())
		b += QChar(0x2026);
	b += QStringLiteral("\u27E7 (%1)").arg(value.size());
	return b;
}
} // namespace cve
