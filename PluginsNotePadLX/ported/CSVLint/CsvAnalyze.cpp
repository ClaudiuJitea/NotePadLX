// CSV Lint for NotePadLX: CsvLint/CsvAnalyzeColumn.cs, CsvAnalyze.cs and CsvValidate.cs.
// Copyright (C) Bas de Reuver. GNU General Public License v3, see LICENSE.

#include "CsvLint.h"

#include <QElapsedTimer>
#include <QHash>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <optional>

namespace csvlint
{

namespace
{
// a Dictionary<K, int>: counts kept in insertion order (as .NET enumerates them)
template<typename K>
class Counter
{
public:
	void increase(const K& k)
	{
		const auto it = _index.find(k);
		if (it == _index.end())
		{
			_index.insert(k, static_cast<int>(_items.size()));
			_items.emplace_back(k, 1);
		}
		else
			_items[static_cast<size_t>(it.value())].second++;
	}
	int value(const K& k) const
	{
		const auto it = _index.find(k);
		return it == _index.end() ? 0 : _items[static_cast<size_t>(it.value())].second;
	}
	bool contains(const K& k) const { return _index.contains(k); }
	const std::vector<std::pair<K, int>>& items() const { return _items; }
	size_t size() const { return _items.size(); }

private:
	QHash<K, int> _index;
	std::vector<std::pair<K, int>> _items;
};

// .NET's "0.0" (rounded away from zero)
QString formatOneDecimal(double v)
{
	const double r = std::round(v * 10.0) / 10.0;
	return QString::number(r, 'f', 1);
}

// float.TryParse after the decimal separator was made '.'
bool tryParseFloat(const QString& s, double& out)
{
	bool ok = false;
	const double v = s.trimmed().toDouble(&ok);
	if (ok)
		out = static_cast<double>(static_cast<float>(v));
	return ok;
}
} // namespace

// ---------------------------------------------------------------------------------------------------------------
// CsvAnalyzeColumn.cs

class CsvAnalyzeColumn
{
public:
	QString Name;
	int Index = 0;
	int MinWidth = 9999;
	int MaxWidth = 0;
	int CountAll = 0;
	int CountEmpty = 0;
	int CountString = 0;
	int CountInteger = 0;
	int CountDecimal = 0;
	int CountDecimalComma = 0;
	int CountDecimalPoint = 0;
	int DecimalDigMax = 0;
	int DecimalDecMax = 0;
	int DecimalIntMax = 0;
	int CountDateTime = 0;
	QChar DateSep = QChar(0);
	int DateMax1 = 0;
	int DateMax2 = 0;
	int DateMax3 = 0;
	int stat_minint = 0;
	int stat_maxint = 0;
	double stat_mindbl = 0.0;
	double stat_maxdbl = 0.0;
	qint64 stat_mindat = 0;
	qint64 stat_maxdat = 0;
	QString stat_minint_org, stat_maxint_org, stat_mindbl_org, stat_maxdbl_org, stat_mindat_org, stat_maxdat_org;
	int stat_dat_dmy = 0;
	QString stat_dat_format;
	std::map<QString, int> stat_uniquecount;

	explicit CsvAnalyzeColumn(int idx) : Index(idx) {}

	void InputData(QString data, bool fullstats)
	{
		const Settings& set = settings();
		CountAll++;
		const QString datatrim = data.trimmed();
		if (!datatrim.isEmpty() && datatrim.at(0) == set.DefaultQuoteChar)
			data = trimChar(data.trimmed(), set.DefaultQuoteChar);
		if (set.TrimValues)
			data = data.trimmed();

		if (CountAll == 1)
		{
			Name = data;
			return;
		}
		const int length = static_cast<int>(data.size());
		if (length == 0)
		{
			CountEmpty++;
			return;
		}
		if (length < MinWidth)
			MinWidth = length;
		if (length > MaxWidth)
			MaxWidth = length;
		KeepUniqueValues(data);

		int digits = 0, sign = 0, signpos = 0, point = 0, comma = 0, datesep = 0, other = 0;
		QChar sep1(0), sep2(0), seplast(0);
		int ddmax1 = -1, ddmax2 = -1, ddmax3 = -1;
		QString digitpart;
		int digitpartcount = 0;
		QChar dec(0);
		const int vallength = length;
		for (int charidx = 0; charidx < vallength; charidx++)
		{
			const QChar ch = data.at(charidx);
			const bool isdigit = ch >= QLatin1Char('0') && ch <= QLatin1Char('9');
			if (isdigit)
			{
				digits++;
				digitpart += ch;
			}
			if (!isdigit || charidx == vallength - 1)
			{
				if (!digitpart.isEmpty())
					digitpartcount++;
				bool isNumeric = false;
				bool okn = false;
				const int n1 = digitpart.toInt(&okn);
				if (!digitpart.isEmpty() && okn)
				{
					if (digitpartcount == 1 && ddmax1 < n1)
						ddmax1 = n1;
					if (digitpartcount == 2 && ddmax2 < n1)
						ddmax2 = n1;
					if (digitpartcount == 3 && ddmax3 < n1)
						ddmax3 = n1;
					isNumeric = true;
				}
				if (!isNumeric || digitpart.size() > 4 || (digitpart.size() == 3 && (seplast != QLatin1Char('.') || digitpartcount <= 2)))
					ddmax1 = -1;

				if (ch == QLatin1Char(','))
				{
					comma++;
					dec = ch;
				}
				else if (QStringLiteral("\\/-:. ").contains(ch))
				{
					other++;
					datesep++;
					seplast = ch;
					if (sep1 == QChar(0) && datesep == 1)
						sep1 = ch;
					else if (sep2 == QChar(0) && datesep == 2)
						sep2 = ch;
				}
				else if (!isdigit)
					other++;
				if (ch == QLatin1Char('.'))
				{
					point++;
					dec = ch;
					other--;
				}
				if (ch == QLatin1Char('+') || ch == QLatin1Char('-'))
				{
					sign++;
					signpos = charidx;
					other--;
				}
				digitpart.clear();
			}
		}

		if (datesep == 1 && vallength >= 4 && vallength <= 5)
		{
			const qsizetype pos3 = data.indexOf(sep1) + 1;
			bool ok3 = false;
			const int n3 = data.mid(pos3).toInt(&ok3);
			if (ok3 && ddmax2 < n3)
				ddmax2 = n3;
		}

		auto countDate = [&](int datatype) {
			CountDateTime++;
			if (DateSep == QChar(0))
				DateSep = sep1;
			if (DateMax1 < ddmax1)
				DateMax1 = ddmax1;
			if (DateMax2 < ddmax2)
				DateMax2 = ddmax2;
			if (DateMax3 < ddmax3)
				DateMax3 = ddmax3;
			if (fullstats)
				KeepMinMaxDateTime(data, ddmax1, ddmax2, ddmax3, datatype);
		};
		if (length >= 6 && length <= 10 && datesep == 2 && sep1 != QLatin1Char(':') && sep1 == sep2 && digits >= 4 && digits <= 8 && ddmax1 > 0
			&& (ddmax1 <= 31 || ddmax1 >= 1900))
			countDate(1);
		else if (length >= 13 && length <= 23 && datesep > 2 && datesep <= 6 && digits >= 7 && digits <= 17 && ddmax1 > 0
			&& (ddmax1 <= 31 || ddmax1 >= 1900))
			countDate(3);
		else if (length >= 4 && length <= 12 && sep1 == QLatin1Char(':') && datesep >= 1 && datesep <= 3 && digits >= 3 && digits <= 9 && ddmax1 >= 0
			&& ddmax1 <= 23 && ddmax2 <= 59)
			countDate(2);
		else if (digits > 0 && point == 0 && comma == 0 && sign <= 1 && signpos == 0 && other == 0 && length <= set.IntegerDigitsMax)
		{
			if (data.size() > 1 && data.at(0) == QLatin1Char('0'))
				CountString++;
			else
			{
				CountInteger++;
				if (fullstats)
					KeepMinMaxInteger(data);
				if (data.size() > DecimalIntMax)
					DecimalIntMax = static_cast<int>(data.size());
			}
		}
		else if (digits > 0 && (point == 1 || comma == 1) && sign <= 1 && signpos == 0 && other == 0 && datesep <= 2)
		{
			CountDecimal++;
			if (dec == QLatin1Char('.'))
				CountDecimalPoint++;
			if (dec == QLatin1Char(','))
				CountDecimalComma++;
			const int countdec = static_cast<int>(data.size() - data.lastIndexOf(dec) - 1);
			const int countdig = static_cast<int>(data.size()) - countdec - 1;
			if (countdec <= set.DecimalDigitsMax)
			{
				if (countdec > DecimalDecMax)
					DecimalDecMax = countdec;
				if (countdig > DecimalDigMax)
					DecimalDigMax = countdig;
				if (fullstats)
					KeepMinMaxDecimal(data, dec);
			}
			else
				CountString++;
		}
		else
			CountString++;
	}

	void KeepMinMaxInteger(const QString& value)
	{
		int valint = 0;
		if (tryParseInt(value, valint))
		{
			if (valint < stat_minint || stat_minint_org.isEmpty())
			{
				stat_minint = valint;
				stat_minint_org = value;
			}
			if (valint > stat_maxint || stat_maxint_org.isEmpty())
			{
				stat_maxint = valint;
				stat_maxint_org = value;
			}
		}
	}

	void KeepMinMaxDecimal(const QString& orgval, QChar dec)
	{
		QString value = orgval;
		value.replace(dec, QLatin1Char('.'));
		double valdbl = 0;
		if (tryParseFloat(value, valdbl))
		{
			if (valdbl < stat_mindbl || stat_mindbl_org.isEmpty())
			{
				stat_mindbl = valdbl;
				stat_mindbl_org = orgval;
			}
			if (valdbl > stat_maxdbl || stat_maxdbl_org.isEmpty())
			{
				stat_maxdbl = valdbl;
				stat_maxdbl_org = orgval;
			}
		}
	}

	void DateTimeFormatKnown(const QString& knownformat)
	{
		if (!knownformat.isEmpty())
		{
			const bool d_before_y = knownformat.indexOf(QLatin1Char('d')) < knownformat.indexOf(QLatin1Char('y'));
			const bool M_before_d = knownformat.indexOf(QLatin1Char('M')) < knownformat.indexOf(QLatin1Char('d'));
			stat_dat_dmy = d_before_y ? (M_before_d ? 3 : 2) : 1;
			stat_dat_format = knownformat;
		}
	}

	void KeepMinMaxDateTime(const QString& value, int ddmax1, int ddmax2, int ddmax3, int datatype)
	{
		const QString sep = DateSep == QChar(0) ? QString() : QString(DateSep);
		if (stat_dat_dmy == 0)
		{
			bool newformat = stat_dat_format.isEmpty();
			if (datatype == 1 || datatype == 3)
			{
				if (ddmax1 > 31 && ddmax3 > 12 && ddmax3 <= 31)
				{
					stat_dat_dmy = 1;
					stat_dat_format = QStringLiteral("%1%2M%2d").arg(ddmax1 >= 1000 ? QStringLiteral("yyyy") : QStringLiteral("yy"), sep);
					newformat = true;
				}
				if (ddmax1 > 12 && ddmax1 <= 31 && ddmax3 > 31)
				{
					stat_dat_dmy = 2;
					stat_dat_format = QStringLiteral("d%2M%2%1").arg(ddmax3 >= 1000 ? QStringLiteral("yyyy") : QStringLiteral("yy"), sep);
					newformat = true;
				}
				if (ddmax2 > 12 && ddmax2 <= 31 && ddmax3 > 31)
				{
					stat_dat_dmy = 3;
					stat_dat_format = QStringLiteral("M%2d%2%1").arg(ddmax3 >= 1000 ? QStringLiteral("yyyy") : QStringLiteral("yy"), sep);
					newformat = true;
				}
				if (stat_dat_format.isEmpty())
				{
					if (ddmax1 > 31)
						stat_dat_format = QStringLiteral("%1%2M%2d").arg(ddmax1 >= 1000 ? QStringLiteral("yyyy") : QStringLiteral("yy"), sep);
					else
					{
						const QString yearmask = ddmax3 >= 1000 ? QStringLiteral("yyyy") : QStringLiteral("yy");
						if (DateSep == QLatin1Char('/'))
							stat_dat_format = QStringLiteral("M/d/") + yearmask;
						else
							stat_dat_format = QStringLiteral("d%2M%2%1").arg(yearmask, sep);
					}
				}
			}
			if (datatype == 2 || datatype == 3)
			{
				if (newformat)
				{
					if (!stat_dat_format.isEmpty())
						stat_dat_format += QLatin1Char(' ');
					const auto count = value.count(QLatin1Char(':'));
					if (count == 1)
						stat_dat_format += QStringLiteral("H:mm");
					if (count == 2)
						stat_dat_format += QStringLiteral("H:mm:ss");
				}
			}
		}
		DateTimeValue valdat;
		if (parseExactDate(value, stat_dat_format, valdat))
		{
			const qint64 k = valdat.key();
			if (k < stat_mindat || stat_mindat_org.isEmpty())
			{
				stat_mindat = k;
				stat_mindat_org = value;
			}
			if (k > stat_maxdat || stat_maxdat_org.isEmpty())
			{
				stat_maxdat = k;
				stat_maxdat_org = value;
			}
		}
	}

	void KeepUniqueValues(const QString& value)
	{
		if (static_cast<int>(stat_uniquecount.size()) <= settings().UniqueValuesMax && !value.trimmed().isEmpty())
			stat_uniquecount[value]++;
	}

	static bool CountDataTypeSignificant(int count1, int count2, int count3, int count4)
	{
		if (count1 + count2 + count3 + count4 == 0)
			return false;
		const double errorratio = (1.0 * (count2 + count3 + count4)) / (count1 + count2 + count3 + count4);
		return errorratio < static_cast<double>(settings().ErrorTolerancePerc);
	}

	CsvColumn InferDatatype()
	{
		QString mask;
		CsvColumn result(Index, Name, 0, ColumnType::String, QString());
		result.DecimalSymbol = QLatin1Char('.');
		result.Decimals = 0;
		if (CountInteger > 0 && CountDecimal > 0)
		{
			if (!CountDataTypeSignificant(CountInteger, CountDecimal, 0, 0))
			{
				CountDecimal += CountInteger;
				CountInteger = 0;
				if (DecimalDigMax < DecimalIntMax)
					DecimalDigMax = DecimalIntMax;
			}
		}
		if (CountDataTypeSignificant(CountInteger, CountString, CountDecimal, CountDateTime))
			result.DataType = ColumnType::Integer;
		else if (CountDataTypeSignificant(CountDecimal, CountString, CountInteger, CountDateTime))
		{
			result.DataType = ColumnType::Decimal;
			const QChar dec = CountDecimalPoint > CountDecimalComma ? QLatin1Char('.') : QLatin1Char(',');
			mask = QString(DecimalDigMax, QLatin1Char('9')) + dec + QString(DecimalDecMax, QLatin1Char('9'));
			result.Decimals = DecimalDecMax;
			if (mask.size() > MaxWidth)
				MaxWidth = static_cast<int>(mask.size());
			result.DecimalSymbol = dec;
		}
		else if (CountDataTypeSignificant(CountDateTime, CountString, CountInteger, CountDecimal))
		{
			result.DataType = ColumnType::DateTime;
			QString part1 = QStringLiteral("dd"), part2 = QStringLiteral("MM"), part3 = QStringLiteral("yyyy");
			if (DateMax1 > 12 && DateMax1 <= 31 && DateMax2 >= 1 && DateMax2 <= 12)
			{
				part1 = QStringLiteral("dd");
				part2 = QStringLiteral("MM");
			}
			if (DateMax1 >= 1 && DateMax1 <= 12 && DateMax2 > 12 && DateMax2 <= 31)
			{
				part1 = QStringLiteral("MM");
				part2 = QStringLiteral("dd");
			}
			if (DateMax1 > 1000)
			{
				part1 = QStringLiteral("yyyy");
				part2 = QStringLiteral("MM");
				part3 = QStringLiteral("dd");
			}
			if (DateSep == QLatin1Char(':'))
			{
				part1 = QStringLiteral("HH");
				part2 = QStringLiteral("mm");
				part3 = QStringLiteral("ss");
			}
			const QString sep = DateSep == QChar(0) ? QString() : QString(DateSep);
			mask = part1 + sep + part2 + sep + part3;
			if (DateSep == QLatin1Char(':') && MaxWidth <= 5)
				mask.replace(QStringLiteral(":ss"), QString());
			if (MinWidth >= 6 && MinWidth <= 8 && DateMax1 < 100 && DateMax3 < 100)
				mask.replace(QStringLiteral("yyyy"), QStringLiteral("yy"));
			if (MaxWidth >= 13)
				mask += QStringLiteral(" HH:mm");
			if (MaxWidth > 16)
				mask += QStringLiteral(":ss");
			if (MaxWidth > 19)
				mask += QStringLiteral(".fff");
			if (MinWidth < MaxWidth || MaxWidth < mask.size())
				mask = mask.replace(QStringLiteral("dd"), QStringLiteral("d")).replace(QStringLiteral("MM"), QStringLiteral("M")).replace(QStringLiteral("HH"), QStringLiteral("H"));
		}
		result.Mask = mask;
		result.MaxWidth = MaxWidth;
		return result;
	}
};

// ---------------------------------------------------------------------------------------------------------------
// CsvAnalyze.cs

namespace
{
QChar separatorFromVariance(const std::vector<std::pair<QChar, float>>& variances, const Counter<QChar>& occurrences, int lineCount, int& uncertancy)
{
	const QString preferred = settings().charSeparators;
	uncertancy = 0;
	// .Where(variance == 0 && preferred).OrderByDescending(occurrences).First
	std::optional<QChar> separator;
	int bestOcc = -1;
	for (const auto& [ch, var] : variances)
		if (var == 0.0f && preferred.contains(ch) && occurrences.value(ch) > bestOcc)
		{
			separator = ch;
			bestOcc = occurrences.value(ch);
		}
	if (separator)
		return *separator;
	uncertancy++;
	std::vector<std::pair<QChar, float>> sorted = variances;
	std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
	std::vector<QChar> enough;
	for (const auto& [ch, var] : sorted)
		if (occurrences.value(ch) >= lineCount)
			enough.push_back(ch);
	if (!enough.empty() && preferred.contains(enough[0]))
		return enough[0];
	uncertancy++;
	if (enough.size() > 1 && preferred.contains(enough[1]))
		return enough[1];
	uncertancy++;
	return QChar(0);
}

std::vector<std::pair<QChar, float>> varianceOf(const Counter<QChar>& occurrences, const std::vector<Counter<QChar>>& frequencies, int meanCount, int lineContent)
{
	std::vector<std::pair<QChar, float>> variances;
	for (const auto& [key, occ] : occurrences.items())
	{
		const float mean = static_cast<float>(occ) / static_cast<float>(meanCount);
		float variance = 0;
		for (const auto& frequency : frequencies)
		{
			const int f = frequency.value(key);
			variance += (static_cast<float>(f) - mean) * (static_cast<float>(f) - mean);
		}
		variance /= static_cast<float>(lineContent);
		variances.emplace_back(key, variance);
	}
	return variances;
}
} // namespace

CsvDefinition inferFromData(bool autodetect, QChar mansep, const QString& manwid, bool manhead, int manskip, QChar commchar, bool userRequested, bool isCsv)
{
	const Settings& set = settings();
	TextReader strfreq(documentText());
	QString line;
	int lineCount = 0, linesQuoted = 0, lineContent = 0;
	int skipdetect = 0;
	QChar commentdetect(0);
	std::vector<Counter<QChar>> frequencies;
	Counter<QChar> occurrences;
	std::vector<Counter<QChar>> frequenciesQuoted;
	Counter<QChar> occurrencesQuoted;
	Counter<int> multiSpaces, multiZeroes, wordStarts, lineLengths;
	bool inQuotes = false;
	Counter<QChar> letterFrequencyQuoted;

	while (strfreq.ReadLine(line))
	{
		lineCount++;
		const QChar firstchar = !line.isEmpty() ? line.at(0) : QChar(0);
		if (firstchar == commchar)
		{
			line.clear();
			if (commentdetect == QChar(0))
				commentdetect = firstchar;
		}
		if (autodetect)
		{
			if (skipdetect == lineCount - 1 && line.trimmed().isEmpty())
				skipdetect++;
		}
		else if (lineCount <= manskip)
			line.clear();

		if (!line.trimmed().isEmpty())
		{
			Counter<QChar> letterFrequency;
			lineLengths.increase(static_cast<int>(line.size()));
			wordStarts.increase(static_cast<int>(line.size()));
			int spaces = 0, zeroes = 0, pos = 0, num = -1;
			for (const QChar chr : line)
			{
				letterFrequency.increase(chr);
				occurrences.increase(chr);
				if (chr == set.DefaultQuoteChar)
					inQuotes = !inQuotes;
				else if (!inQuotes)
				{
					letterFrequencyQuoted.increase(chr);
					occurrencesQuoted.increase(chr);
					int newcol = 0;
					if (chr == QLatin1Char(' '))
					{
						zeroes = 0;
						if (num == 1)
						{
							num = -1;
							spaces++;
						}
						if (++spaces > 1)
							multiSpaces.increase(pos + 1);
					}
					else
					{
						if (spaces > 1)
							newcol = 1;
						spaces = 0;
						const auto isdigit = QStringLiteral("0123456789").indexOf(chr);
						if (isdigit == 0)
						{
							if (++zeroes > 1)
								multiZeroes.increase(pos - 1);
						}
						else
							zeroes = 0;
						const auto ignore = QStringLiteral(",.-+:/\\").indexOf(chr);
						if (ignore < 0)
						{
							if (isdigit < 0)
							{
								if (num == 1)
									newcol = 1;
								num = 0;
							}
							else
							{
								if (num == 0)
									newcol = 1;
								num = 1;
							}
						}
					}
					if (newcol == 1)
						wordStarts.increase(pos);
				}
				pos++;
			}
			frequencies.push_back(letterFrequency);
			if (!inQuotes)
			{
				frequenciesQuoted.push_back(letterFrequencyQuoted);
				letterFrequencyQuoted = Counter<QChar>();
				linesQuoted++;
			}
			if (++lineContent > 20 - 1 && !inQuotes)
				break;
		}
	}

	const auto variances = varianceOf(occurrences, frequencies, lineContent, lineContent);
	const auto variancesQuoted = varianceOf(occurrencesQuoted, frequenciesQuoted, linesQuoted, lineContent);

	int uncertancy = 0;
	const QChar separator = separatorFromVariance(variances, occurrences, lineContent, uncertancy);
	CsvDefinition result(separator);
	result.ScanState = userRequested || isCsv ? CsvScanState::FullScan : CsvScanState::QuickScan;

	int uncertancyQuoted = 0;
	const QChar separatorQuoted = separatorFromVariance(variancesQuoted, occurrencesQuoted, linesQuoted, uncertancyQuoted);
	if (uncertancyQuoted < uncertancy)
		result.Separator = separatorQuoted;
	else if (uncertancy < uncertancyQuoted || (uncertancy == uncertancyQuoted && lineContent > linesQuoted))
		result.TextQualifier = QChar(0);

	if (!autodetect)
		result.Separator = mansep;
	result.ColNameHeader = result.Separator != QChar(0);
	if (autodetect)
	{
		result.SkipLines = skipdetect;
		result.CommentChar = commentdetect;
	}
	else
	{
		result.ColNameHeader = manhead;
		result.SkipLines = manskip;
		result.CommentChar = commchar;
	}

	if (result.Separator == QChar(0) && (lineLengths.size() > 1 || lineContent <= 1))
	{
		const int xml1 = occurrences.value(QLatin1Char('>'));
		const int xml2 = occurrences.value(QLatin1Char('<'));
		int bin = 0;
		for (const auto& [ch, count] : occurrences.items())
			if (ch.unicode() < 32 && ch.unicode() != 9)
				bin += count;
		QString guess = QStringLiteral("Textfile");
		if (bin > 0)
			guess = QStringLiteral("Binary");
		if (xml1 > 0 && xml1 == xml2)
			guess = QStringLiteral("XML");
		result.AddColumn(guess, 9999, ColumnType::String, QString());
		result.FieldWidths = {9999};
		result.hasFieldWidths = true;
		return result;
	}

	if (result.Separator == QChar(0))
	{
		std::vector<int> commonSpace, commonZero, commonBreaks;
		for (const auto& [k, v] : multiSpaces.items())
			if (v >= lineContent - 1)
				commonSpace.push_back(k);
		std::stable_sort(commonSpace.begin(), commonSpace.end(), std::greater<int>());
		for (const auto& [k, v] : multiZeroes.items())
			if (v >= lineContent - 1 && k != 0)
				commonZero.push_back(k);
		std::stable_sort(commonZero.begin(), commonZero.end());
		int lastvalue = 0;
		QList<int> found;
		for (const QString& pos : manwid.split(QLatin1Char(',')))
		{
			int wid = 0;
			if (tryParseInt(pos, wid))
				found << wid;
		}
		if (autodetect || found.isEmpty())
		{
			for (const int space : commonSpace)
			{
				if (space != lastvalue - 1)
					found << space;
				lastvalue = space;
			}
			for (const int zero : commonZero)
			{
				if (zero != lastvalue + 1 && !found.contains(zero))
					found << zero;
				lastvalue = zero;
			}
			for (const auto& [k, v] : wordStarts.items())
				if (v >= lineContent - 1)
					commonBreaks.push_back(k);
			std::stable_sort(commonBreaks.begin(), commonBreaks.end());
			for (const int br : commonBreaks)
				if (!found.contains(br))
					found << br;
		}
		std::sort(found.begin(), found.end());
		int pos1 = 0;
		for (int& w : found)
		{
			const int pos2 = w;
			w = pos2 - pos1;
			pos1 = pos2;
		}
		result.FieldWidths = found;
		result.hasFieldWidths = true;
	}

	if (result.ScanState == CsvScanState::QuickScan)
		return result;

	const bool fixedwidth = result.Separator == QChar(0);
	TextReader strdata(documentText());
	std::vector<CsvAnalyzeColumn> colstats;
	lineContent = 0;
	result.SkipCommentLinesAtStart(strdata);
	while (!strdata.EndOfStream())
	{
		lineContent++;
		bool iscomm = false;
		const QStringList values = result.ParseNextLine(strdata, iscomm);
		if (iscomm)
			continue;
		for (int i = 0; i < values.size(); i++)
		{
			if (lineContent == 1 && i > static_cast<int>(colstats.size()) - 1)
				colstats.emplace_back(i);
			if (i <= static_cast<int>(colstats.size()) - 1)
				colstats[static_cast<size_t>(i)].InputData(values.at(i), false);
		}
	}

	int idx = 0;
	for (CsvAnalyzeColumn& stats : colstats)
	{
		CsvColumn col = stats.InferDatatype();
		if (fixedwidth && idx < result.FieldWidths.size())
			col.MaxWidth = result.FieldWidths.at(idx);
		result.AddColumn(idx, col.Name, col.MaxWidth, col.DataType, col.Mask);
		if (col.DataType == ColumnType::String || col.DataType == ColumnType::Integer)
			result.Fields[static_cast<size_t>(idx)].AddCodedValues(stats.stat_uniquecount);
		idx++;
	}

	int count = 0;
	bool allstrings = true;
	bool emptyname = false;
	CsvValidate csvvalid;
	static const QRegularExpression digitsRe(QStringLiteral("\\d"));
	for (CsvColumn& namcol : result.Fields)
	{
		if (namcol.DataType != ColumnType::String)
		{
			allstrings = false;
			if (!csvvalid.EvaluateDataValue(namcol.Name, namcol, namcol.Index).isEmpty())
				count++;
		}
		QString testname = namcol.Name;
		testname.remove(digitsRe);
		if (testname.trimmed().isEmpty())
			emptyname = true;
		namcol.Name = namcol.Name.replace(QStringLiteral("\r\n"), QStringLiteral(" ")).replace(QLatin1Char('\r'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' '));
	}
	result.ColNameHeader = (allstrings || count > 0) && !emptyname;
	if (!autodetect)
		result.ColNameHeader = manhead;
	if (!result.ColNameHeader)
		for (CsvColumn& col : result.Fields)
			col.Name = QStringLiteral("FIELD%1").arg(col.Index + 1);
	return result;
}

void statisticalReportData(CsvDefinition& csvdef)
{
	const Settings& set = settings();
	std::vector<CsvAnalyzeColumn> colstats;
	int lineCount = 0;
	TextReader strdata(documentText());
	int commentCount = csvdef.SkipCommentLinesAtStart(strdata);
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList values = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
		{
			commentCount++;
			continue;
		}
		lineCount++;
		for (int i = 0; i < values.size(); i++)
		{
			if (i > static_cast<int>(colstats.size()) - 1)
			{
				colstats.emplace_back(i);
				if (i < static_cast<int>(csvdef.Fields.size()) && csvdef.Fields[static_cast<size_t>(i)].DataType == ColumnType::DateTime)
					colstats.back().DateTimeFormatKnown(csvdef.Fields[static_cast<size_t>(i)].Mask);
			}
			colstats[static_cast<size_t>(i)].InputData(values.at(i), true);
		}
	}
	if (csvdef.ColNameHeader)
		lineCount--;

	auto percentage = [&](int part) { return formatOneDecimal(part * 100.0 / lineCount); };
	QString sb = QStringLiteral("Analyze data report\r\n");
	for (const QString& str : scriptInfo())
		sb += str + QStringLiteral("\r\n");
	sb += QStringLiteral("\r\nData records: %1%2\r\n").arg(lineCount).arg(csvdef.ColNameHeader ? QStringLiteral(" (+1 header line)") : QString());
	if (commentCount > 0)
		sb += QStringLiteral("Comment lines total: %1\r\n").arg(commentCount);
	sb += QStringLiteral("Max.unique values: %1\r\n").arg(set.UniqueValuesMax);
	sb += QStringLiteral("\r\n");

	QString nameempty;
	for (size_t i = 0; i < csvdef.Fields.size(); i++)
		if (csvdef.Fields[i].Name.isEmpty())
			nameempty += QStringLiteral("%1, ").arg(i + 1);
	if (!nameempty.isEmpty())
	{
		nameempty.chop(2);
		sb += QStringLiteral("**Warning: empty column name(s) (column %1) **\r\n").arg(nameempty);
	}
	// GroupBy(Name).Where(Count > 1), in the order of first occurrence
	std::vector<std::pair<QString, int>> groups;
	for (const CsvAnalyzeColumn& c : colstats)
	{
		auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == c.Name; });
		if (it == groups.end())
			groups.emplace_back(c.Name, 1);
		else
			it->second++;
	}
	std::vector<std::pair<QString, int>> duplicates;
	for (const auto& g : groups)
		if (g.second > 1)
			duplicates.push_back(g);
	if (!duplicates.empty())
	{
		sb += QStringLiteral("**Warning: duplicate column names (%1) **\r\n").arg(duplicates.size());
		for (const auto& [name, many] : duplicates)
			sb += QStringLiteral("n=%1: %2\r\n").arg(padRight(QString::number(many), 13), name);
		sb += QStringLiteral("\r\n");
	}

	int idx = 0;
	for (CsvAnalyzeColumn& stats : colstats)
	{
		idx++;
		sb += QStringLiteral("----------------------------------------\r\n");
		sb += QStringLiteral("%1: %2\r\n").arg(idx).arg(stats.Name);
		sb += QStringLiteral("DataTypes      : ");
		if (stats.CountDecimal > 0)
			sb += QStringLiteral("decimal (%1 = %2%), ").arg(stats.CountDecimal).arg(percentage(stats.CountDecimal));
		if (stats.CountInteger > 0)
			sb += QStringLiteral("integer (%1 = %2%), ").arg(stats.CountInteger).arg(percentage(stats.CountInteger));
		if (stats.CountString > 0)
			sb += QStringLiteral("string (%1 = %2%), ").arg(stats.CountString).arg(percentage(stats.CountString));
		if (stats.CountDateTime > 0)
			sb += QStringLiteral("datetime (%1 = %2%), ").arg(stats.CountDateTime).arg(percentage(stats.CountDateTime));
		if (stats.CountEmpty > 0)
			sb += QStringLiteral("empty (%1 = %2%), ").arg(stats.CountEmpty).arg(percentage(stats.CountEmpty));
		sb.chop(2);
		sb += QStringLiteral("\r\n");
		if (stats.MaxWidth > 0)
		{
			const QString strwid = stats.MinWidth == stats.MaxWidth ? QString::number(stats.MaxWidth) : QStringLiteral("%1 ~ %2").arg(stats.MinWidth).arg(stats.MaxWidth);
			sb += QStringLiteral("Width range    : %1 characters\r\n").arg(strwid);
		}
		if (stats.CountInteger > 0)
			sb += QStringLiteral("Integer range  : %1 ~ %2\r\n").arg(stats.stat_minint_org, stats.stat_maxint_org);
		if (stats.CountDecimal > 0)
			sb += QStringLiteral("Decimal range  : %1 ~ %2\r\n").arg(stats.stat_mindbl_org, stats.stat_maxdbl_org);
		if (stats.CountDateTime > 0)
			sb += QStringLiteral("DateTime range : %1 ~ %2\r\n").arg(stats.stat_mindat_org, stats.stat_maxdat_org);
		if (!stats.stat_uniquecount.empty() && static_cast<int>(stats.stat_uniquecount.size()) <= set.UniqueValuesMax)
		{
			std::vector<std::pair<QString, int>> sorted(stats.stat_uniquecount.begin(), stats.stat_uniquecount.end());
			std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return cultureCompare(a.first, b.first) < 0; });
			sb += QStringLiteral("-- Unique values (%1) --\r\n").arg(sorted.size());
			for (const auto& [key, cnt] : sorted)
				sb += QStringLiteral("n=%1: %2\r\n").arg(padRight(QString::number(cnt), 13), key);
		}
		sb += QStringLiteral("\r\n");
	}
	newDocument(sb);
}

void countUniqueValues(CsvDefinition& csvdef, const QList<int>& colidx, bool addCount, int sortAsc)
{
	const Settings& set = settings();
	Counter<QString> uniquecount;
	TextReader strdata(documentText());
	bool iscomm = false;
	csvdef.SkipCommentLinesAtStart(strdata);
	if (csvdef.ColNameHeader)
		csvdef.ParseNextLine(strdata, iscomm);
	const QChar newsep = csvdef.Separator == QChar(0) ? QLatin1Char(',') : csvdef.Separator;
	while (!strdata.EndOfStream())
	{
		const QStringList values = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
			continue;
		QString uniq;
		for (int i = 0; i < colidx.size(); i++)
		{
			const int col = colidx.at(i);
			QString val = col < values.size() ? values.at(col) : QString();
			if (val.contains(newsep))
				val = QStringLiteral("\"%1\"").arg(val.replace(QStringLiteral("\""), QStringLiteral("\"\"")));
			uniq += (i > 0 ? QString(newsep) : QString()) + val;
		}
		uniquecount.increase(uniq);
	}

	QString sb;
	CsvDefinition csvnew(newsep);
	for (int i = 0; i < colidx.size(); i++)
	{
		const CsvColumn& src = csvdef.Fields[static_cast<size_t>(colidx.at(i))];
		QString colname = src.Name;
		if (colname.contains(newsep))
			colname = QStringLiteral("\"%1\"").arg(colname);
		if (i != 0)
			sb += newsep;
		sb += colname;
		csvnew.AddColumn(i, colname, src.MaxWidth, src.DataType, src.Mask);
	}
	if (set.SelectColsCountDistinct)
		sb += QString(newsep) + QStringLiteral("count_distinct");
	sb += QStringLiteral("\r\n");

	std::vector<std::pair<QString, int>> items = uniquecount.items();
	if (set.SelectColsCountDistinct && sortAsc != 0)
	{
		if (sortAsc == 1)
			std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
		if (sortAsc == 2)
			std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
	}
	int maxwidth = 0;
	for (const auto& [key, value] : items)
	{
		if (addCount)
			sb += key + newsep + QString::number(value) + QStringLiteral("\r\n");
		else
			sb += key + QStringLiteral("\r\n");
		if (maxwidth < value)
			maxwidth = value;
	}
	csvnew.AddColumn(QStringLiteral("count_distinct"), static_cast<int>(QString::number(maxwidth).size()), ColumnType::Integer);
	fileNew();
	updateCsvChanges(csvnew, false);
	const QString eol = editorEol();
	setDocumentText(eol == QLatin1String("\r\n") ? sb : sb.replace(QStringLiteral("\r\n"), eol));
}

// ---------------------------------------------------------------------------------------------------------------
// CsvValidate.cs

void CsvValidate::ValidateData(TextReader& strdata, CsvDefinition& csvdef)
{
	const Settings& set = settings();
	if (csvdef.Fields.size() == 1 && csvdef.Fields[0].DataType == ColumnType::String && csvdef.Fields[0].MaxWidth >= 9999)
	{
		log.push_back({QStringLiteral("Nothing to inspect, not tabular data (%1).").arg(csvdef.Fields[0].Name), -1, -1});
		return;
	}
	QString nameempty;
	for (size_t i = 0; i < csvdef.Fields.size(); i++)
		if (csvdef.Fields[i].Name.isEmpty())
			nameempty += QStringLiteral("%1, ").arg(i + 1);
	if (!nameempty.isEmpty())
	{
		nameempty.chop(2);
		log.push_back({QStringLiteral("empty column names (column %1)").arg(nameempty), -1, 0});
	}
	QStringList seen, dups;
	for (const CsvColumn& c : csvdef.Fields)
	{
		if (seen.contains(c.Name) && !dups.contains(c.Name))
			dups << c.Name;
		seen << c.Name;
	}
	if (!dups.isEmpty())
		log.push_back({QStringLiteral("duplicate column names (%1)").arg(dups.join(QStringLiteral(", "))), -1, 0});

	int counterr = 0;
	QElapsedTimer timer;
	timer.start();
	int lineCount = 0;
	csvdef.SkipCommentLinesAtStart(strdata);
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList values = csvdef.ParseNextLine(strdata, iscomm);
		lineCount++;
		if (iscomm)
			continue;
		QString err;
		if (values.size() != static_cast<qsizetype>(csvdef.Fields.size()))
		{
			err += QStringLiteral("Too %1 columns, ").arg(values.size() > static_cast<qsizetype>(csvdef.Fields.size()) ? QStringLiteral("many") : QStringLiteral("few"));
			counterr++;
		}
		for (int i = 0; i < values.size(); i++)
		{
			QString val = values.at(i);
			const QString valtrim = val.trimmed();
			if (!valtrim.isEmpty() && valtrim.at(0) == set.DefaultQuoteChar)
				val = trimChar(val.trimmed(), set.DefaultQuoteChar);
			if (set.TrimValues)
				val = val.trimmed();
			if (val.isEmpty() || i >= static_cast<int>(csvdef.Fields.size()))
				continue;
			if (lineCount == 1 && csvdef.ColNameHeader)
			{
				if (val != csvdef.Fields[static_cast<size_t>(i)].Name)
				{
					err += QStringLiteral("unexpected column name \"%1\", ").arg(val);
					counterr++;
				}
			}
			else
			{
				const QString evalerr = EvaluateDataValue(val, csvdef.Fields[static_cast<size_t>(i)], i);
				if (!evalerr.isEmpty())
				{
					err += evalerr;
					counterr++;
				}
			}
		}
		if (!err.isEmpty())
		{
			err.chop(2);
			log.push_back({err, csvdef.ParseCurrentLine, 1});
		}
	}
	const QString line = QStringLiteral("Inspected %1 lines, %2 data errors found, time elapsed %3")
		.arg(lineCount).arg(log.empty() ? QStringLiteral("no") : QString::number(counterr), elapsed(timer.elapsed()));
	log.push_back({line, -1, -1});
}

QString CsvValidate::EvaluateDataValue(QString val, const CsvColumn& coldef, int idx) const
{
	const Settings& set = settings();
	QString err;
	const int colnr = idx + 1;
	if (val == set.NullKeyword)
		val.clear();
	if (val.size() > coldef.MaxWidth)
		return QStringLiteral("Column %1 value \"%2\" is too long, ").arg(colnr).arg(val);
	bool valid = true;
	QString typ;
	QString msg;
	if (coldef.isCodedValue && !coldef.CodedList.contains(val))
	{
		msg = QStringLiteral("is not a valid enumeration member");
		valid = false;
	}
	if (coldef.isRegexValue)
	{
		const QRegularExpression re(coldef.Mask, QRegularExpression::CaseInsensitiveOption);
		if (!re.match(val).hasMatch())
		{
			msg = QStringLiteral("does not match expected regex pattern");
			valid = false;
		}
	}
	if (valid)
	{
		switch (coldef.DataType)
		{
		case ColumnType::Integer:
			typ = QStringLiteral("integer");
			valid = EvaluateInteger(val);
			break;
		case ColumnType::Decimal:
			typ = QStringLiteral("decimal");
			valid = EvaluateDecimal(val, coldef, msg);
			break;
		case ColumnType::DateTime:
			typ = QStringLiteral("datetime");
			valid = EvaluateDateTime(val, coldef, msg);
			break;
		default:
			break;
		}
	}
	if (!valid)
	{
		if (msg.isEmpty())
			err += QStringLiteral("Column %1 value \"%2\" not a valid %3 value, ").arg(colnr).arg(val, typ);
		else
			err += QStringLiteral("Column %1 value \"%2\" %3, ").arg(colnr).arg(val, msg);
	}
	return err;
}

bool CsvValidate::EvaluateInteger(QString val)
{
	val = val.trimmed();
	bool isNumeric = true;
	int sign = 0;
	for (int i = 0; i < val.size(); i++)
	{
		const char16_t ch = val.at(i).unicode();
		if (ch < 48 || ch > 57)
		{
			if (i == 0 && (ch == 43 || ch == 45))
				sign = 1;
			else
			{
				isNumeric = false;
				break;
			}
		}
	}
	if (val.size() - sign > settings().IntegerDigitsMax)
		isNumeric = false;
	return isNumeric;
}

bool CsvValidate::EvaluateDecimal(QString val, const CsvColumn& coldef, QString& err)
{
	err.clear();
	val = val.trimmed();
	bool isDecimal = true;
	int digits = 0;
	qsizetype sign = -1, decsep = -1, thosep = -1;
	const QChar thousandSep = coldef.sTag.size() > 1 ? coldef.sTag.at(0) : QLatin1Char(',');
	const QChar decimalSep = coldef.sTag.size() > 1 ? coldef.sTag.at(1) : QLatin1Char('.');
	for (qsizetype i = val.size() - 1; i >= 0; i--)
	{
		const QChar ch = val.at(i);
		if (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
			digits++;
		else if (ch == QLatin1Char('+') || ch == QLatin1Char('-'))
		{
			if (i > 0)
			{
				isDecimal = false;
				break;
			}
			sign = i;
		}
		else if (decsep == -1 && ch == decimalSep)
		{
			if (thosep != -1)
			{
				err += QStringLiteral("incorrect position of thousand separator");
				isDecimal = false;
				break;
			}
			if (digits > coldef.iTag)
			{
				isDecimal = false;
				if (!err.isEmpty())
					err += QStringLiteral(" and ");
				err += QStringLiteral("has too many decimals");
			}
			decsep = i;
			thosep = i;
		}
		else if (ch == thousandSep)
		{
			if (thosep == -1)
				thosep = val.size();
			if (thosep - i != 3 + 1)
			{
				err += decsep == -1 ? QStringLiteral("incorrect decimal separator") : QStringLiteral("incorrect position of thousand separator");
				isDecimal = false;
				break;
			}
			thosep = i;
		}
		else
		{
			isDecimal = false;
			break;
		}
	}
	if (decsep - sign == 1 && settings().DecimalLeadingZero)
	{
		err += QStringLiteral("missing leading zero not allowed");
		isDecimal = false;
	}
	return isDecimal;
}

bool CsvValidate::EvaluateDateTime(const QString& val, const CsvColumn& coldef, QString& err)
{
	err.clear();
	DateTimeValue dateValue;
	if (!parseExactDate(val, coldef.Mask, dateValue))
		return false;
	if (dateValue.year < settings().YearMinimum || dateValue.year > settings().YearMaximum)
	{
		err = QStringLiteral("is out of range");
		return false;
	}
	return true;
}

QString CsvValidate::Report() const
{
	QString sb;
	for (const LogLine& line : log)
	{
		if (line.Severity == 0)
			sb += QStringLiteral("** warning");
		if (line.Severity > 0)
			sb += QStringLiteral("** error");
		if (line.LineNumber > 0)
			sb += QStringLiteral(" line %1").arg(line.LineNumber);
		if (line.Severity >= 0)
			sb += QStringLiteral(": ");
		sb += line.Message + QStringLiteral("\r\n");
	}
	return sb;
}

} // namespace csvlint
