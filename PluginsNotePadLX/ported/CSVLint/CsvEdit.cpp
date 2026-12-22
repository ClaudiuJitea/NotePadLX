// CSV Lint for NotePadLX: CsvLint/CsvEdit.cs (quotes, reformat, convert to SQL / XML / JSON / HTML, sort, add column,
// select columns).
// Copyright (C) Bas de Reuver. GNU General Public License v3, see LICENSE.

#include "CsvLint.h"

#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <memory>

#include "Notepad_plus_msgs.h"
#include "NplxPluginKit.h"
#include "Scintilla.h"

using nplx::host;

namespace csvlint
{

QString applyQuotesToString(QString strinput, QChar separator, ColumnType dataType)
{
	const Settings& set = settings();
	const int applyCode = set.ReformatQuotes;
	bool apl = strinput.contains(separator) || strinput.contains(set.DefaultQuoteChar) || strinput.contains(QLatin1Char('\r'))
		|| strinput.contains(QLatin1Char('\n'));
	if (!apl && applyCode > 0)
		apl = (applyCode == 1 && strinput.contains(QLatin1Char(' '))) || (applyCode == 2 && dataType == ColumnType::String)
			|| (applyCode == 3 && dataType != ColumnType::Integer && dataType != ColumnType::Decimal) || applyCode == 4;
	if (apl)
	{
		const QString q(set.DefaultQuoteChar);
		strinput.replace(q, q + q);
		strinput = q + strinput + q;
	}
	return strinput;
}

QString removeQuotesToString(const QString& strinput)
{
	const QChar q = settings().DefaultQuoteChar;
	QString res = strinput;
	if (res.size() > 1 && res.at(0) == q && res.at(res.size() - 1) == q)
	{
		res = trimChar(res, q);
		res.replace(QString(q) + q, QString(q));
	}
	return res;
}

namespace
{
QString unquoteTrim(QString colvalue)
{
	const Settings& set = settings();
	const QString strtrim = colvalue.trimmed();
	if (!strtrim.isEmpty() && strtrim.at(0) == set.DefaultQuoteChar)
		colvalue = trimChar(colvalue.trimmed(), set.DefaultQuoteChar);
	if (set.TrimValues)
		colvalue = colvalue.trimmed();
	return colvalue;
}

QString stringToVariable(const QString& s)
{
	QString r = s;
	return r.replace(QLatin1Char(' '), QLatin1Char('_'));
}

QString tableNameDefault()
{
	QString name = settings().DataConvertName;
	if (name.isEmpty())
		name = stringToVariable(QFileInfo(currentFilePath()).completeBaseName());
	return name;
}

QString decimalToPoint(QString v, QChar decimalSymbol)
{
	v.remove(decimalSymbol == QLatin1Char('.') ? QStringLiteral(",") : QStringLiteral("."));
	v.replace(decimalSymbol, QLatin1Char('.'));
	return v;
}


QString sqlSafeName(const QString& sqlname)
{
	QString res = sqlname;
	if (res.contains(QLatin1Char(' ')) || res.contains(QLatin1Char('\'')))
	{
		if (settings().DataConvertSQL == 1)
			res = QStringLiteral("[%1]").arg(res);
		else
		{
			const QString q = settings().DataConvertSQL == 0 ? QStringLiteral("`") : QStringLiteral("\"");
			res = q + res + q;
		}
	}
	return res;
}

QString xmlSafeName(QString name)
{
	static const QRegularExpression notAlnum(QStringLiteral("[^a-zA-Z0-9]"));
	static const QRegularExpression underscores(QStringLiteral("[_]{2,}"));
	name.replace(notAlnum, QStringLiteral("_"));
	name.replace(underscores, QStringLiteral("_"));
	return name;
}

// XmlConvert.EncodeLocalName
QString encodeLocalName(const QString& name)
{
	QString res;
	for (qsizetype i = 0; i < name.size(); ++i)
	{
		const QChar c = name.at(i);
		const bool start = c.isLetter() || c == QLatin1Char('_');
		const bool ok = i == 0 ? start : (start || c.isDigit() || c == QLatin1Char('.') || c == QLatin1Char('-') || c.isMark());
		if (ok)
			res += c;
		else
			res += QStringLiteral("_x%1_").arg(static_cast<int>(c.unicode()), 4, 16, QLatin1Char('0')).toUpper().replace(QLatin1String("_X"), QLatin1String("_x"));
	}
	return res;
}

QString xmlEscape(QString s, bool attribute)
{
	s.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
	s.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
	s.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
	if (attribute)
		s.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
	return s;
}

// the XmlDocument built by AddXmlValue, written as XmlWriter does (Indent, IndentChars "\t", NewLineChars "\r\n\t")
struct XmlNode
{
	QString name;
	std::vector<std::pair<QString, QString>> attributes;
	std::vector<std::unique_ptr<XmlNode>> children;
	bool hasText = false;
	QString text; // already escaped

	void write(QString& out, int depth) const
	{
		out += QLatin1Char('<') + name;
		for (const auto& [k, v] : attributes)
			out += QLatin1Char(' ') + k + QStringLiteral("=\"") + xmlEscape(v, true) + QLatin1Char('"');
		if (!hasText && children.empty())
		{
			out += QStringLiteral(" />");
			return;
		}
		out += QLatin1Char('>');
		if (hasText)
			out += text;
		const bool indent = !hasText;
		for (const auto& c : children)
		{
			if (indent)
				out += QStringLiteral("\r\n\t") + QString(depth + 1, QLatin1Char('\t'));
			c->write(out, depth + 1);
		}
		if (indent && !children.empty())
			out += QStringLiteral("\r\n\t") + QString(depth, QLatin1Char('\t'));
		out += QStringLiteral("</") + name + QLatin1Char('>');
	}
};

void addXmlValue(XmlNode& root, const QString& xpath, const QString& escapedValue, const QString& rawValue)
{
	const QStringList parts = xpath.split(QLatin1Char('/'));
	XmlNode* current = &root;
	const int start = parts.at(0) == root.name ? 1 : 0;
	for (int i = start; i < parts.size(); i++)
	{
		QString part = parts.at(i);
		if (part.startsWith(QLatin1Char('@')))
		{
			part = encodeLocalName(part.mid(1));
			auto it = std::find_if(current->attributes.begin(), current->attributes.end(), [&](const auto& a) { return a.first == part; });
			if (it == current->attributes.end())
				current->attributes.emplace_back(part, rawValue);
			else
				it->second = rawValue;
			return;
		}
		if (part == QLatin1String("text()"))
		{
			current->hasText = true;
			current->text = escapedValue;
			current->children.clear();
			return;
		}
		QString name = part;
		int index = 1;
		const qsizetype bracket = part.indexOf(QLatin1Char('['));
		if (bracket >= 0)
		{
			name = part.left(bracket);
			index = part.mid(bracket + 1, part.size() - bracket - 2).toInt();
		}
		name = encodeLocalName(name);
		std::vector<XmlNode*> nodes;
		for (auto& c : current->children)
			if (c->name == name)
				nodes.push_back(c.get());
		while (static_cast<int>(nodes.size()) < index)
		{
			current->hasText = false;
			current->children.push_back(std::make_unique<XmlNode>());
			current->children.back()->name = name;
			nodes.push_back(current->children.back().get());
		}
		current = nodes[static_cast<size_t>(std::max(index, 1) - 1)];
	}
	current->children.clear();
	current->hasText = true;
	current->text = escapedValue;
}

int bgrToRgb(int bgr)
{
	return ((bgr & 0xFF) << 16) | (bgr & 0xFF00) | ((bgr >> 16) & 0xFF);
}

QString hex6(int v)
{
	return QStringLiteral("%1").arg(v, 6, 16, QLatin1Char('0')).toUpper();
}

QString generateCSS(const CsvDefinition& csvdef, int style_idx)
{
	if (style_idx == 0)
		return QString();
	QString style_str = QStringLiteral(
		"\t<style type=\"text/css\">\r\n"
		"body {\r\n"
		"\tfont-family: Arial, Helvetica, sans-serif;\r\n"
		"\tbackground: #fff;\r\n"
		"\tcolor: #000;\r\n"
		"}\r\n"
		"\r\n"
		"/* Table structure */\r\n"
		".csvlint-table {\r\n"
		"\tborder-collapse: collapse;\r\n"
		"}\r\n"
		"\r\n"
		"/* Column headers */\r\n"
		".csvlint-table thead th {\r\n"
		"\tbackground: #dbeafe;\r\n"
		"\tpadding: 8px 12px;\r\n"
		"\tborder-bottom: 2px solid #9bbce3;\r\n"
		"}\r\n"
		"\r\n"
		"/* Table cells */\r\n"
		".csvlint-table td {\r\n"
		"\tpadding: 8px 12px;\r\n"
		"\tborder-bottom: 1px solid #ddd;\r\n"
		"\twhite-space: nowrap;\r\n"
		"}\r\n"
		"\r\n"
		"/* rows columns */\r\n");
	QString hl_clr = QStringLiteral("#eef5ff");
	switch (style_idx)
	{
	case 1:
		style_str.replace(QStringLiteral("font-family: "), QStringLiteral("font-family: system-ui, -apple-system, \"Segoe UI\", Roboto, "));
		style_str.replace(QStringLiteral("background: #dbeafe;\r\n"), QStringLiteral("font-weight: 600;\r\n"));
		style_str.replace(QStringLiteral("solid #9bbce3;\r\n"), QStringLiteral("solid #000;\r\n"));
		style_str.replace(QStringLiteral("/* rows columns */\r\n"), QString());
		break;
	case 2:
		style_str.replace(QStringLiteral("/* rows columns */\r\n"),
			QStringLiteral("/* Zebra rows */\r\n.csvlint-table tr:nth-child(even) {\r\n\tbackground: #f6f9fc;\r\n}\r\n\r\n"));
		break;
	case 3:
		style_str.replace(QStringLiteral("/* rows columns */\r\n"),
			QStringLiteral("/* Zebra columns */\r\n.csvlint-table td:nth-child(even) {\r\n\tbackground: #f6f9fc;\r\n}\r\n\r\n"));
		break;
	case 4:
	{
		int colmax = -1;
		int bg_prev = -1, fg_prev = -1;
		std::vector<std::pair<int, int>> colors; // fg, bg of styles 0..32
		for (int stl = 32; stl >= 0; stl--)
		{
			const int bg = static_cast<int>(host().sci(SCI_STYLEGETBACK, static_cast<WPARAM>(stl)));
			const int fg = static_cast<int>(host().sci(SCI_STYLEGETFORE, static_cast<WPARAM>(stl)));
			if (colmax == -1 && stl != 32 && (bg != bg_prev || fg != fg_prev))
				colmax = stl;
			colors.insert(colors.begin(), {fg, bg});
			bg_prev = bg;
			fg_prev = fg;
		}
		const int bg_def = bgrToRgb(colors[0].second);
		const int fg_def = bgrToRgb(colors[0].first);
		QString csscolors = QStringLiteral("/* CSV Lint columns */\r\n");
		for (int i = 1; i <= colmax; i++)
		{
			const QString hexclr = QStringLiteral("color: #") + hex6(bgrToRgb(colors[static_cast<size_t>(i)].first)) + QLatin1Char(';');
			const QString hexback = QStringLiteral("background: #") + hex6(bgrToRgb(colors[static_cast<size_t>(i)].second)) + QLatin1Char(';');
			const QString padspace = i < 10 ? QStringLiteral(" ") : QString();
			csscolors += QStringLiteral(".csvlint-table th:nth-child(%1n+%2), ").arg(colmax).arg(i) + padspace
				+ QStringLiteral(".csvlint-table td:nth-child(%1n+%2) ").arg(colmax).arg(i) + padspace + QLatin1Char('{') + hexclr + hexback
				+ QStringLiteral("}\r\n");
		}
		style_str.replace(QStringLiteral("background: #fff;\r\n"), QStringLiteral("background: #%1;\r\n").arg(hex6(bg_def)));
		style_str.replace(QStringLiteral("color: #000;\r\n"), QStringLiteral("color: #%1;\r\n").arg(hex6(fg_def)));
		style_str.replace(QStringLiteral("solid #9bbce3;\r\n"), QStringLiteral("solid #ddd;\r\n"));
		style_str.replace(QStringLiteral("\tbackground: #dbeafe;\r\n"), QString());
		if (fg_def > 0x808080)
			hl_clr = QStringLiteral("#110a00");
		style_str.replace(QStringLiteral("/* rows columns */"), csscolors);
		break;
	}
	default:
		break;
	}
	QList<int> num;
	for (size_t i = 0; i < csvdef.Fields.size(); i++)
		if (csvdef.Fields[i].DataType == ColumnType::Decimal || csvdef.Fields[i].DataType == ColumnType::Integer)
			num << static_cast<int>(i) + 1;
	if (!num.isEmpty())
	{
		style_str += QStringLiteral("/* Numeric columns */\r\n");
		for (int i = 0; i < num.size(); i++)
			style_str += QStringLiteral(".csvlint-table td:nth-child(%1)%2\r\n").arg(num.at(i)).arg(i == num.size() - 1 ? QStringLiteral(" {") : QStringLiteral(","));
		style_str += QStringLiteral("\ttext-align: right;\r\n}\r\n");
	}
	if (style_idx != 1)
		style_str += QStringLiteral("\r\n/* Optional hover highlight */\r\n.csvlint-table tbody tr:hover td {\r\n\tbackground: ") + hl_clr + QStringLiteral(";\r\n}\r\n");
	style_str += QStringLiteral("\t</style>\r\n");
	return style_str;
}

QString sortableString(QString val, const CsvColumn& csvcol)
{
	if (csvcol.isCodedValue)
		return QStringLiteral("%1").arg(1 + csvcol.CodedList.indexOf(val), 10, 10, QLatin1Char('0'));
	if (csvcol.DataType == ColumnType::Integer || csvcol.DataType == ColumnType::Decimal)
	{
		if (csvcol.DataType == ColumnType::Decimal)
		{
			val.remove(csvcol.DecimalSymbol == QLatin1Char('.') ? QStringLiteral(",") : QStringLiteral("."));
			qsizetype decpos = val.indexOf(csvcol.DecimalSymbol);
			if (decpos == -1)
			{
				val += csvcol.DecimalSymbol;
				decpos = val.size() - 1;
			}
			const qsizetype paddec = csvcol.Decimals - (val.size() - decpos - 1);
			if (paddec > 0)
				val = padRight(val, static_cast<int>(val.size() + paddec), QLatin1Char('0'));
		}
		if (!val.contains(QLatin1Char('-')))
			return QStringLiteral("9") + padLeft(val, csvcol.MaxWidth, QLatin1Char('0'));
		QString ret;
		for (const QChar c : val)
		{
			QChar digitinvert = c;
			if (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
				digitinvert = QChar(static_cast<char16_t>(48 + 57 - c.unicode()));
			else if (c == QLatin1Char('-'))
				digitinvert = QLatin1Char('9');
			ret += digitinvert;
		}
		return QStringLiteral("0") + padLeft(ret, csvcol.MaxWidth, QLatin1Char('9'));
	}
	if (csvcol.DataType == ColumnType::DateTime)
	{
		DateTimeValue d;
		if (parseExactDate(val, csvcol.Mask, d))
			return formatDate(d, QStringLiteral("yyyyMMddHHmmssfff"));
		return QStringLiteral("00000000000000000");
	}
	return val;
}
} // namespace

void reformatDataFile(CsvDefinition& csvdef, const QString& reformatSeparator, bool updateSeparator, const QString& reformatDatTime,
	const QString& reformatDecimal, const QString& replaceCrLf, bool align)
{
	const Settings& set = settings();
	QList<int> alignwidths;
	ColumnType tmpColumnType = ColumnType::String;
	if (align)
	{
		const int applyCode = set.ReformatQuotes;
		for (const CsvColumn& f : csvdef.Fields)
		{
			int algwid = f.MaxWidth;
			if (algwid < f.Name.size())
				algwid = static_cast<int>(f.Name.size());
			if ((applyCode == 2 && f.DataType == ColumnType::String)
				|| (applyCode == 3 && f.DataType != ColumnType::Integer && f.DataType != ColumnType::Decimal) || applyCode == 4)
				algwid += 2;
			alignwidths << algwid;
		}
	}
	const QString crlf = editorEol();
	TextReader strdata(documentText());
	int linenr = 0;
	QString datanew;
	const QChar newSep = updateSeparator ? (reformatSeparator.isEmpty() ? QChar(0) : reformatSeparator.at(0)) : csvdef.Separator;
	const bool skipheader = updateSeparator && newSep == QChar(0) && csvdef.ColNameHeader;
	if (updateSeparator && newSep != QChar(0) && !csvdef.ColNameHeader)
	{
		for (size_t c = 0; c < csvdef.Fields.size(); c++)
			datanew += csvdef.Fields[c].Name + (c < csvdef.Fields.size() - 1 ? QString(newSep) : QString());
		datanew += QLatin1Char('\n');
	}
	csvdef.CopyCommentLinesAtStart(strdata, datanew, QString(), crlf);
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList values = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
		{
			CsvDefinition::CopyCommentLine(values, datanew, QString(), QString());
			continue;
		}
		linenr++;
		if (linenr == 1 && skipheader)
			continue;
		for (int c = 0; c < values.size(); c++)
		{
			QString val = values.at(c);
			int wid = static_cast<int>(val.size());
			bool alignleft = true;
			if (c < static_cast<int>(csvdef.Fields.size()))
			{
				const CsvColumn& f = csvdef.Fields[static_cast<size_t>(c)];
				if (f.DataType == ColumnType::DateTime && !reformatDatTime.isEmpty())
				{
					DateTimeValue d;
					if (parseExactDate(val, f.Mask, d))
						val = formatDate(d, reformatDatTime);
				}
				if (f.DataType == ColumnType::Decimal && !reformatDecimal.isEmpty() && csvdef.DecimalSymbol != QChar(0))
					val.replace(csvdef.DecimalSymbol, reformatDecimal.at(0));
				tmpColumnType = f.DataType;
				wid = align ? alignwidths.at(c) : f.MaxWidth;
				alignleft = !(tmpColumnType == ColumnType::Integer || tmpColumnType == ColumnType::Decimal);
				if (linenr == 1 && csvdef.ColNameHeader)
					alignleft = true;
			}
			if (newSep == QChar(0))
				datanew += alignleft ? padRight(val, wid) : padLeft(val, wid);
			else
			{
				if (replaceCrLf != QLatin1String("\r\n") && (val.contains(QLatin1Char('\r')) || val.contains(QLatin1Char('\n'))))
				{
					val.replace(QStringLiteral("\r\n"), replaceCrLf);
					val.replace(QStringLiteral("\n"), replaceCrLf);
					val.replace(QStringLiteral("\r"), replaceCrLf);
				}
				val = applyQuotesToString(val, newSep, tmpColumnType);
				if (c > 0)
					datanew += newSep;
				if (align)
					datanew += alignleft ? padRight(val, wid) : padLeft(val, wid);
				else
					datanew += val;
			}
		}
		datanew += crlf;
	}
	setDocumentText(datanew);
}

void convertToSQL(CsvDefinition& csvdef)
{
	const Settings& set = settings();
	const int SQL_BATCH_SIZE = set.DataConvertBatch;
	const int sqlType = set.DataConvertSQL;
	QString sb;
	int postfix = 0;
	QString recidname = csvdef.GetUniqueColumnName(QStringLiteral("_record_number"), postfix);
	if (postfix > 0)
		recidname = sqlSafeName(QStringLiteral("%1 (%2)").arg(recidname).arg(postfix));

	QString TABLE_NAME = tableNameDefault();
	const QString constr_table = TABLE_NAME;
	TABLE_NAME = sqlSafeName(TABLE_NAME);
	const QString SQL_TYPE = sqlType <= 1 ? (sqlType == 0 ? QStringLiteral("MySQL / MariaDB") : QStringLiteral("MS-SQL")) : QStringLiteral("PostgreSQL");

	QStringList comment = scriptInfo();
	sb += QStringLiteral("-- -------------------------------------\r\n");
	for (const QString& str : comment)
		sb += QStringLiteral("-- ") + str + QStringLiteral("\r\n");
	sb += QStringLiteral("-- SQL type: ") + SQL_TYPE + QStringLiteral("\r\n");
	sb += QStringLiteral("-- -------------------------------------\r\n");
	sb += QStringLiteral("CREATE TABLE ") + TABLE_NAME + QStringLiteral(" (\r\n\t");
	switch (sqlType)
	{
	case 1:
		sb += recidname + QStringLiteral(" int IDENTITY(1,1) PRIMARY KEY,\r\n\t");
		break;
	case 2:
		sb += recidname + QStringLiteral(" SERIAL PRIMARY KEY,\r\n\t");
		break;
	default:
		sb += recidname + QStringLiteral(" int NOT NULL AUTO_INCREMENT,\r\n\t");
		break;
	}
	QString cols = QStringLiteral("\t");
	QString colscom, enumcols1, enumcols2;
	const int count = static_cast<int>(csvdef.Fields.size());
	for (int r = 0; r < count; r++)
	{
		CsvColumn& f = csvdef.Fields[static_cast<size_t>(r)];
		const QString sqlname = sqlSafeName(f.Name);
		QString sqltype = QStringLiteral("varchar");
		QString widunk = r == 0 ? QStringLiteral(" -- NOT NULL") : QString();
		QString comm;
		if (f.DataType == ColumnType::Integer)
			sqltype = QStringLiteral("integer");
		if (f.DataType == ColumnType::DateTime)
			sqltype = sqlType < 2 ? QStringLiteral("datetime") : QStringLiteral("timestamp");
		if (f.DataType == ColumnType::Decimal)
			sqltype = QStringLiteral("numeric(%1,%2)").arg(f.MaxWidth).arg(f.Decimals);
		if (f.DataType == ColumnType::String)
		{
			int wd = f.MaxWidth;
			if (wd == 0)
			{
				widunk = QStringLiteral(" -- width unknown");
				wd = 10;
			}
			sqltype = QStringLiteral("varchar(%1)").arg(wd);
		}
		if (f.DataType == ColumnType::DateTime)
			comm = f.Mask;
		const QString comma = r < count - 1 || sqlType == 0 ? QStringLiteral(",") : QString();
		sb += sqlname + QLatin1Char(' ') + sqltype + comma + widunk;
		cols += sqlname;
		if (r < count - 1)
		{
			sb += QStringLiteral("\r\n\t");
			cols += QStringLiteral(",\r\n\t");
		}
		if (r == 0)
		{
			const QString pk_name = sqlSafeName(stringToVariable(QStringLiteral("PK_") + constr_table + QLatin1Char('_') + f.Name));
			const QString uq_name = sqlSafeName(stringToVariable(QStringLiteral("UQ_") + constr_table + QLatin1Char('_') + f.Name));
			enumcols1 += QStringLiteral("ALTER TABLE ") + constr_table + QStringLiteral(" ADD CONSTRAINT ") + pk_name + QStringLiteral(" PRIMARY KEY(") + sqlname
				+ QStringLiteral("); --note: pk column(s) must also be NOT NULL\r\n");
			enumcols1 += QStringLiteral("ALTER TABLE ") + constr_table + QStringLiteral(" ADD CONSTRAINT ") + uq_name + QStringLiteral(" UNIQUE(") + sqlname
				+ QStringLiteral("); --any column(s) that should be unique\r\n");
		}
		if (f.isCodedValue)
		{
			QString enumvals = f.CodedList.join(QStringLiteral("\", \"")).replace(QLatin1Char('\''), QStringLiteral("''"));
			comm = f.CodedList.join(QStringLiteral(", ")).replace(QLatin1Char('\''), QStringLiteral("''"));
			switch (sqlType)
			{
			case 1:
			{
				const QString chkname = sqlSafeName(QStringLiteral("CHK_") + f.Name);
				QString mscolate;
				if (f.DataType == ColumnType::String)
				{
					enumvals = QStringLiteral("'%1'").arg(enumvals.replace(QLatin1Char('"'), QLatin1Char('\'')));
					mscolate = QStringLiteral(" COLLATE Latin1_General_CS_AS");
				}
				else
					enumvals.remove(QLatin1Char('"'));
				enumcols1 += QStringLiteral("ALTER TABLE ") + TABLE_NAME + QStringLiteral(" ADD CONSTRAINT ") + chkname + QStringLiteral(" CHECK(") + sqlname
					+ mscolate + QStringLiteral(" IN (") + enumvals + QStringLiteral("));\r\n");
				break;
			}
			case 2:
			{
				const QString postenum = sqlSafeName(QStringLiteral("enum_") + f.Name);
				enumcols1 += QStringLiteral("CREATE TYPE ") + postenum + QStringLiteral(" AS ENUM ('") + QString(enumvals).replace(QLatin1Char('"'), QLatin1Char('\''))
					+ QStringLiteral("');\r\n");
				enumcols2 += QStringLiteral("ALTER TABLE ") + TABLE_NAME + QStringLiteral(" ALTER COLUMN ") + sqlname + QStringLiteral(" TYPE ") + postenum
					+ QStringLiteral(" USING (") + sqlname + QStringLiteral("::text)::") + postenum + QStringLiteral(";\r\n");
				if (f.DataType == ColumnType::Integer)
					f.DataType = ColumnType::String;
				break;
			}
			default:
				enumvals.replace(QLatin1Char('"'), QLatin1Char('\''));
				enumcols1 += QStringLiteral("ALTER TABLE ") + TABLE_NAME + QStringLiteral(" MODIFY COLUMN ") + sqlname + QStringLiteral(" ENUM('") + enumvals
					+ QStringLiteral("');\r\n");
				if (f.DataType == ColumnType::Integer)
					f.DataType = ColumnType::String;
				break;
			}
		}
		const QString str_colheader = QString(f.Name).replace(QLatin1Char('\''), QStringLiteral("''"));
		if (!comm.isEmpty())
			comm = QStringLiteral(" (") + comm + QLatin1Char(')');
		switch (sqlType)
		{
		case 1:
			colscom += QStringLiteral("EXEC sp_addextendedproperty N'comment', N'") + str_colheader + comm + QStringLiteral(" comment', N'USER', DBO, N'TABLE', ")
				+ TABLE_NAME + QStringLiteral(", N'COLUMN', ") + sqlname + QStringLiteral(";\r\n");
			break;
		case 2:
			colscom += QStringLiteral("COMMENT ON COLUMN ") + TABLE_NAME + QLatin1Char('.') + sqlname + QStringLiteral(" IS '") + str_colheader + comm
				+ QStringLiteral(" comment';\r\n");
			break;
		default:
			colscom += QStringLiteral("MODIFY COLUMN ") + sqlname + QLatin1Char(' ') + sqltype + QStringLiteral(" COMMENT '") + str_colheader + comm
				+ QStringLiteral(" comment'") + (r < count - 1 ? QStringLiteral(",") : QStringLiteral(";")) + QStringLiteral("\r\n");
			break;
		}
	}
	if (sqlType == 0)
		sb += QStringLiteral("\r\n\tprimary key(") + recidname + QLatin1Char(')');
	sb += QStringLiteral("\r\n);\r\n");

	TextReader strdata(documentText());
	int lineCount = csvdef.ColNameHeader ? -1 : 0;
	qsizetype batchcomm = -1;
	int batchstart = 1;
	qsizetype lastend = -1;
	csvdef.CopyCommentLinesAtStart(strdata, sb, QStringLiteral("-- "), QStringLiteral("\r\n"));
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList list = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
		{
			CsvDefinition::CopyCommentLine(list, sb, QStringLiteral("-- "), QString());
			continue;
		}
		if (lineCount >= 0)
		{
			if (lineCount % SQL_BATCH_SIZE == 0)
			{
				if (batchcomm > -1 && SQL_BATCH_SIZE > 1)
				{
					sb.insert(batchcomm, QStringLiteral("%1 - %2").arg(batchstart).arg(lineCount));
					batchstart = lineCount + 1;
				}
				if (SQL_BATCH_SIZE > 1 || batchcomm == -1)
				{
					sb += QStringLiteral("\r\n-- -------------------------------------\r\n");
					sb += QStringLiteral("-- insert records \r\n");
					batchcomm = sb.size() - 2;
					sb += QStringLiteral("-- -------------------------------------\r\n");
				}
				sb += QStringLiteral("INSERT INTO ") + TABLE_NAME + QStringLiteral(" (\r\n");
				sb += cols;
				sb += QStringLiteral("\r\n) VALUES\r\n");
			}
			sb += QLatin1Char('(');
			for (int col = 0; col < count; col++)
			{
				const CsvColumn& f = csvdef.Fields[static_cast<size_t>(col)];
				QString colvalue = unquoteTrim(col < list.size() ? list.at(col) : QString());
				if (colvalue.isEmpty())
					colvalue = QStringLiteral("NULL");
				else if (f.DataType == ColumnType::Decimal)
					colvalue = decimalToPoint(colvalue, f.DecimalSymbol);
				else if (f.DataType == ColumnType::String || f.DataType == ColumnType::DateTime)
				{
					if (f.DataType == ColumnType::DateTime)
					{
						DateTimeValue d;
						if (parseExactDate(colvalue, f.Mask, d))
							colvalue = formatDate(d, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
					}
					if (sqlType == 0)
						colvalue.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
					colvalue.replace(QLatin1Char('\''), QStringLiteral("''"));
					colvalue = QLatin1Char('\'') + colvalue + QLatin1Char('\'');
				}
				sb += (col > 0 ? QStringLiteral(", ") : QString()) + colvalue;
			}
			sb += QStringLiteral(")") + ((lineCount + 1) % SQL_BATCH_SIZE != 0 ? QStringLiteral(",") : QStringLiteral(";")) + QStringLiteral("\r\n");
			lastend = sb.size() - 3;
		}
		lineCount++;
	}
	if (lastend > -1)
	{
		sb.remove(lastend, 1);
		sb.insert(lastend, QLatin1Char(';'));
	}
	if (batchcomm > -1)
		sb.insert(batchcomm, QStringLiteral("%1 - %2").arg(batchstart).arg(lineCount));

	sb += QStringLiteral("\r\n-- -------------------------------------\r\n");
	sb += QStringLiteral("-- Add extra table constraints (optional)\r\n");
	sb += QStringLiteral("-- -------------------------------------\r\n");
	sb += QStringLiteral("/*\r\n") + enumcols1 + enumcols2 + QStringLiteral("*/\r\n");
	sb += QStringLiteral("\r\n-- -------------------------------------\r\n");
	sb += QStringLiteral("-- Add comments (recommended, especially when archiving)\r\n");
	sb += QStringLiteral("-- -------------------------------------\r\n");
	comment.insert(0, QStringLiteral("Table imported using"));
	const QString tabcomment = comment.join(QStringLiteral("\r\n")).replace(QLatin1Char('\''), QStringLiteral("''"));
	sb += QStringLiteral("-- Table comment\r\n");
	switch (sqlType)
	{
	case 1:
		sb += QStringLiteral("EXEC sp_addextendedproperty 'Comment', N'") + tabcomment + QStringLiteral("', N'SCHEMA', DBO, N'TABLE', ") + TABLE_NAME + QLatin1Char(';');
		break;
	case 2:
		sb += QStringLiteral("COMMENT ON TABLE ") + TABLE_NAME + QStringLiteral(" IS '") + tabcomment + QStringLiteral("';");
		break;
	default:
		sb += QStringLiteral("ALTER TABLE ") + TABLE_NAME + QStringLiteral(" COMMENT '") + tabcomment + QStringLiteral("';");
		break;
	}
	sb += QStringLiteral("\r\n\r\n-- Column comments (optional)\r\n/*\r\n");
	if (sqlType == 0)
	{
		sb += QStringLiteral("-- NOTE! MySQL/MariaDB requires repeating the name AND datatype when modifying a column,\r\n");
		sb += QStringLiteral("-- so if you have changed any column datatypes make sure they are the same here!\r\n");
		sb += QStringLiteral("-- It is safer to add any column comments at the CREATE TABLE statement instead of using MODIFY COLUMN.\r\n");
		sb += QStringLiteral("ALTER TABLE ") + TABLE_NAME + QStringLiteral("\r\n");
	}
	sb += colscom;
	sb += QStringLiteral("*/\r\n");
	newDocument(sb, L_SQL);
}

void convertToXML(CsvDefinition& csvdef)
{
	QString sb;
	const QString TABLE_NAME = xmlSafeName(tableNameDefault());
	const QStringList comment = scriptInfo();
	QStringList xmlnames;
	for (const CsvColumn& f : csvdef.Fields)
		xmlnames << QString(f.Name).replace(QLatin1Char(' '), QLatin1Char('_'));

	sb += QStringLiteral("<xml>\r\n");
	sb += QStringLiteral("\t<!--\r\n");
	for (const QString& str : comment)
		sb += QStringLiteral("\t\t") + str + QStringLiteral("\r\n");
	sb += QStringLiteral("\t-->\r\n");

	TextReader strdata(documentText());
	int lineCount = csvdef.ColNameHeader ? -1 : 0;
	if (csvdef.SkipLines > 0)
	{
		sb += QStringLiteral("\t<!--\r\n");
		csvdef.CopyCommentLinesAtStart(strdata, sb, QStringLiteral("\t"), QStringLiteral("\r\n"));
		sb += QStringLiteral("\t-->\r\n");
	}
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList list = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
		{
			CsvDefinition::CopyCommentLine(list, sb, QStringLiteral("\t<!-- "), QStringLiteral(" -->"));
			continue;
		}
		if (lineCount >= 0)
		{
			XmlNode root;
			root.name = TABLE_NAME;
			for (size_t col = 0; col < csvdef.Fields.size(); col++)
			{
				const CsvColumn& f = csvdef.Fields[col];
				QString colvalue = unquoteTrim(static_cast<qsizetype>(col) < list.size() ? list.at(static_cast<qsizetype>(col)) : QString());
				if (f.DataType == ColumnType::Decimal)
					colvalue = decimalToPoint(colvalue, f.DecimalSymbol);
				else if (f.DataType == ColumnType::DateTime && !colvalue.isEmpty())
				{
					DateTimeValue d;
					if (parseExactDate(colvalue, f.Mask, d))
						colvalue = formatDate(d, QStringLiteral("s"));
				}
				QString escaped = xmlEscape(colvalue, false);
				if (f.DataType == ColumnType::String && !colvalue.isEmpty())
				{
					escaped.replace(QLatin1Char('\n'), QStringLiteral("&#10;"));
					escaped.replace(QLatin1Char('\r'), QStringLiteral("&#13;"));
					escaped.replace(QLatin1Char('\t'), QStringLiteral("&#09;"));
					escaped.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
					escaped.replace(QLatin1Char('\''), QStringLiteral("&apos;"));
				}
				addXmlValue(root, xmlnames.at(static_cast<qsizetype>(col)), escaped, colvalue);
			}
			sb += QLatin1Char('\t');
			root.write(sb, 0);
			sb += QStringLiteral("\r\n");
		}
		lineCount++;
	}
	sb += QStringLiteral("</xml>\r\n");
	newDocument(sb, L_XML);
}

void convertToJSON(CsvDefinition& csvdef)
{
	QString sb = QStringLiteral("{\r\n");
	for (const QString& str : scriptInfo())
		sb += QStringLiteral("\t\"") + QString(str).replace(QStringLiteral(": "), QStringLiteral("\": \"")) + QStringLiteral("\",\r\n");
	sb += QStringLiteral("\t\"JSONdata\":[");

	TextReader strdata(documentText());
	int lineCount = csvdef.ColNameHeader ? -1 : 0;
	csvdef.SkipCommentLinesAtStart(strdata);
	const int count = static_cast<int>(csvdef.Fields.size());
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList list = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
			continue;
		if (lineCount >= 0)
		{
			if (lineCount > 0)
				sb += QLatin1Char(',');
			sb += QStringLiteral("\r\n\t\t{\r\n");
			for (int col = 0; col < count; col++)
			{
				const CsvColumn& f = csvdef.Fields[static_cast<size_t>(col)];
				QString colvalue = unquoteTrim(col < list.size() ? list.at(col) : QString());
				const QString colname = QString(f.Name).replace(QLatin1Char('"'), QStringLiteral("\\\""));
				if (f.DataType == ColumnType::Integer)
				{
					if (!CsvValidate::EvaluateInteger(colvalue))
						colvalue = QStringLiteral("\"%1\"").arg(colvalue);
				}
				else if (f.DataType == ColumnType::Decimal)
				{
					QString err;
					if (!CsvValidate::EvaluateDecimal(colvalue, f, err))
						colvalue = QStringLiteral("\"%1\"").arg(colvalue);
					else
						colvalue = decimalToPoint(colvalue, f.DecimalSymbol);
				}
				else if (f.DataType == ColumnType::DateTime && !colvalue.isEmpty())
				{
					DateTimeValue d;
					if (parseExactDate(colvalue, f.Mask, d))
						colvalue = formatDate(d, QStringLiteral("s"));
				}
				else if (f.DataType == ColumnType::String)
				{
					colvalue.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
					colvalue.replace(QLatin1Char('\b'), QStringLiteral("\\b"));
					colvalue.replace(QLatin1Char('\f'), QStringLiteral("\\f"));
					colvalue.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
					colvalue.replace(QLatin1Char('\r'), QStringLiteral("\\r"));
					colvalue.replace(QLatin1Char('\t'), QStringLiteral("\\t"));
					colvalue.replace(QLatin1Char('"'), QStringLiteral("\\\""));
				}
				if (f.DataType == ColumnType::String || f.DataType == ColumnType::DateTime)
					colvalue = QLatin1Char('"') + colvalue + QLatin1Char('"');
				const QString comma = col < count - 1 ? QStringLiteral(",") : QString();
				if (!colvalue.isEmpty())
					sb += QStringLiteral("\t\t\t\"") + colname + QStringLiteral("\": ") + colvalue + comma + QStringLiteral("\r\n");
			}
			sb += QStringLiteral("\t\t}");
		}
		lineCount++;
	}
	sb += QStringLiteral("\r\n\t]\r\n}\r\n");
	newDocument(sb, L_JSON);
}

void convertToHTML(CsvDefinition& csvdef)
{
	const Settings& set = settings();
	const QString TABLE_NAME = fileNameOf(currentFilePath());
	const int HTML_BATCH_SIZE = set.DataConvertBatch;
	const QString cssstyle = generateCSS(csvdef, set.DataConvertStyle);
	const QStringList comment = scriptInfo();

	QString sb = QStringLiteral("<!DOCTYPE html>\r\n<html>\r\n<head>\r\n");
	sb += QStringLiteral("\t<meta http-equiv=\"Content-Type\" content=\"text/html; charset=UTF-8\">\r\n");
	sb += QStringLiteral("\t<meta name=\"generator\" content=\"") + comment.at(0) + QStringLiteral("\">\r\n");
	sb += QStringLiteral("\t<title>") + TABLE_NAME + QStringLiteral("</title>\r\n");
	sb += cssstyle;
	sb += QStringLiteral("</head>\r\n");
	sb += QStringLiteral("<body>\r\n<p>\r\n");
	for (const QString& str : comment)
		sb += str + QStringLiteral("<br/>\r\n");
	sb += QStringLiteral("</p>\r\n");

	TextReader strdata(documentText());
	QString htmlTableStart = QStringLiteral("<table class=\"csvlint-table\">\r\n\t<thead>\r\n\t\t<tr>\r\n");
	for (const CsvColumn& f : csvdef.Fields)
		htmlTableStart += QStringLiteral("\t\t\t<th>") + f.Name + QStringLiteral("</th>\r\n");
	htmlTableStart += QStringLiteral("\t\t</tr>\r\n\t</thead>\r\n");

	int lineCount = csvdef.ColNameHeader ? -1 : 0;
	qsizetype batchcomm = -1;
	int batchstart = 1;
	if (csvdef.SkipLines > 0)
	{
		sb += QStringLiteral("<p>\r\n");
		csvdef.CopyCommentLinesAtStart(strdata, sb, QString(), QStringLiteral("</br>\r\n"));
		sb += QStringLiteral("</p>\r\n");
	}
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList list = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
		{
			CsvDefinition::CopyCommentLine(list, sb, QStringLiteral("<p>"), QStringLiteral("</p>"));
			continue;
		}
		if (lineCount >= 0)
		{
			if (lineCount % HTML_BATCH_SIZE == 0)
			{
				// NPLX: a new batch closes the previous table only (upstream also closed body and html here)
				if (lineCount > 0)
					sb += QStringLiteral("\t</tbody>\r\n</table>\r\n");
				if (batchcomm > -1 && HTML_BATCH_SIZE > 1)
				{
					sb.insert(batchcomm, QStringLiteral("%1 - %2").arg(batchstart).arg(lineCount));
					batchstart = lineCount + 1;
				}
				if (HTML_BATCH_SIZE > 1 || batchcomm == -1)
				{
					sb += QStringLiteral("<p>HTML table, records </p>\r\n");
					batchcomm = sb.size() - 6;
				}
				sb += htmlTableStart;
				sb += QStringLiteral("\t<tbody>\r\n");
			}
			sb += QStringLiteral("\t\t<tr>\r\n");
			for (size_t col = 0; col < csvdef.Fields.size(); col++)
			{
				QString colvalue = unquoteTrim(static_cast<qsizetype>(col) < list.size() ? list.at(static_cast<qsizetype>(col)) : QString());
				if (colvalue.isEmpty())
					sb += QStringLiteral("\t\t\t<td/>\r\n");
				else
				{
					colvalue.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
					colvalue.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
					colvalue.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
					colvalue.replace(QStringLiteral("\r\n"), QStringLiteral("<br/>"));
					colvalue.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
					colvalue.replace(QLatin1Char('\r'), QStringLiteral("<br/>"));
					sb += QStringLiteral("\t\t\t<td>") + colvalue + QStringLiteral("</td>\r\n");
				}
			}
			sb += QStringLiteral("\t\t</tr>\r\n");
		}
		lineCount++;
	}
	sb += QStringLiteral("\t</tbody>\r\n</table>\r\n</body>\r\n</html>\r\n");
	if (batchcomm > -1)
		sb.insert(batchcomm, QStringLiteral("%1 - %2").arg(batchstart).arg(lineCount));
	newDocument(sb, L_HTML);
}

void sortData(CsvDefinition& csvdef, int sortIdx, bool ascDesc, bool onValue)
{
	if (sortIdx > static_cast<int>(csvdef.Fields.size()) - 1 || sortIdx < 0)
	{
		showMessage(QStringLiteral("Sort on column error"),
			QStringLiteral("Sort on column index out of bounds, index is %1 and column count is %2").arg(sortIdx).arg(csvdef.Fields.size()), true);
		return;
	}
	const QString crlf = editorEol();
	std::vector<std::pair<QString, QString>> sortlines;
	TextReader strdata(documentText());
	int linecount = 0;
	const CsvColumn csvcol = csvdef.Fields[static_cast<size_t>(sortIdx)];
	QString sbsort;
	csvdef.CopyCommentLinesAtStart(strdata, sbsort, QString(), crlf);
	if (csvdef.ColNameHeader)
	{
		bool iscomm = false;
		const QStringList values = csvdef.ParseNextLine(strdata, iscomm);
		sbsort += csvdef.ConstructLine(values, iscomm);
		sbsort += crlf;
	}
	QString sortkey;
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList values = csvdef.ParseNextLine(strdata, iscomm);
		if (!iscomm)
		{
			const QString val = sortIdx < values.size() ? values.at(sortIdx) : QString();
			if (onValue)
				sortkey = sortableString(val, csvcol);
			else
				sortkey = padLeft(QString::number(val.size()), 8, QLatin1Char('0'));
		}
		sortlines.emplace_back(sortkey + QStringLiteral("%1").arg(linecount, 10, 10, QLatin1Char('0')), csvdef.ConstructLine(values, iscomm));
		linecount += 1;
	}
	std::stable_sort(sortlines.begin(), sortlines.end(), [ascDesc](const auto& a, const auto& b) {
		const int c = cultureCompare(a.first, b.first);
		return ascDesc ? c < 0 : c > 0;
	});
	for (const auto& rec : sortlines)
		sbsort += rec.second + crlf;
	setDocumentText(sbsort);
}

void columnSplit(CsvDefinition& csvdef, int columnIndex, int splitCode, const QString& parameter1, const QString& parameter2, bool bRemove)
{
	const QString crlf = editorEol();
	TextReader strdata(documentText());
	const int addmax = splitCode > 0 ? (splitCode > 2 ? 2 : 1) : 0;
	int intPar2 = 0;
	tryParseInt(parameter2, intPar2);
	const int intPar2a = -1 * intPar2;
	QString datanew;
	CsvValidate csvvalid;
	CsvDefinition csvnew(csvdef);
	if (columnIndex < static_cast<int>(csvdef.Fields.size()))
	{
		const CsvColumn& org = csvdef.Fields[static_cast<size_t>(columnIndex)];
		for (int cnew = 0; cnew < addmax; cnew++)
		{
			int postfix = 0;
			QString newname = csvnew.GetUniqueColumnName(org.Name, postfix);
			newname = QStringLiteral("%1 (%2)").arg(newname).arg(postfix);
			int wid = org.MaxWidth;
			if (splitCode == 5)
			{
				if (intPar2 > 0)
					wid = cnew == 0 ? intPar2 : org.MaxWidth - intPar2;
				else
					wid = cnew == 0 ? org.MaxWidth - intPar2a : intPar2a;
			}
			csvnew.Fields.insert(csvnew.Fields.begin() + columnIndex + cnew + 1, CsvColumn(columnIndex, newname, wid, ColumnType::String, QString()));
		}
	}
	if (bRemove && columnIndex < static_cast<int>(csvnew.Fields.size()))
		csvnew.Fields.erase(csvnew.Fields.begin() + columnIndex);

	csvdef.CopyCommentLinesAtStart(strdata, datanew, QString(), crlf);
	QStringList newcols;
	if (csvdef.ColNameHeader)
	{
		bool dummy = false;
		csvdef.ParseNextLine(strdata, dummy);
		for (const CsvColumn& f : csvnew.Fields)
			newcols << f.Name;
		datanew += csvnew.ConstructLine(newcols, false);
		datanew += crlf;
	}
	while (!strdata.EndOfStream())
	{
		newcols.clear();
		bool iscomm = false;
		const QStringList values = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
		{
			CsvDefinition::CopyCommentLine(values, datanew, QString(), QString());
			continue;
		}
		for (int col = 0; col < values.size(); col++)
		{
			const QString val = values.at(col);
			if (col != columnIndex || !bRemove)
				newcols << val;
			if (col == columnIndex && splitCode > 0)
			{
				QString val1 = val;
				QString val2;
				if (splitCode == 1)
				{
					if (!parameter1.isEmpty())
						val1 = intPar2 > 0 ? padLeft(val, intPar2, parameter1.at(0)) : padRight(val, intPar2a, parameter1.at(0));
				}
				else if (splitCode == 2)
				{
					if (!parameter1.isEmpty())
						val1 = QString(val).replace(parameter1, parameter2);
				}
				else if (splitCode == 3)
				{
					if (!csvvalid.EvaluateDataValue(val, csvdef.Fields[static_cast<size_t>(columnIndex)], columnIndex).isEmpty())
					{
						val1.clear();
						val2 = val;
					}
				}
				else if (splitCode == 4)
				{
					qsizetype pos = -1;
					if (!parameter1.isEmpty())
					{
						qsizetype index = 0;
						int i = 0;
						if (intPar2 >= 0)
						{
							while (++i <= intPar2 && (index = val.indexOf(parameter1, index)) != -1)
							{
								if (i == intPar2)
								{
									pos = index;
									break;
								}
								index++;
							}
						}
						else
						{
							index = val.size();
							// C# LastIndexOf(value, startIndex): the match ends at or before startIndex
							while (--i >= intPar2 && (index = val.lastIndexOf(parameter1, index - parameter1.size() + 1)) != -1)
							{
								if (i == intPar2)
								{
									pos = index;
									break;
								}
								if (--index < 0)
									break;
							}
						}
					}
					if (pos >= 0)
					{
						val1 = val.left(pos);
						val2 = val.mid(pos + parameter1.size());
					}
				}
				else if (splitCode == 5)
				{
					if (intPar2 > 0 && intPar2 < val.size())
					{
						val1 = val.left(intPar2);
						val2 = val.mid(intPar2);
					}
					else if (intPar2 < 0)
					{
						if (intPar2a < val.size())
						{
							val1 = val.left(val.size() - intPar2a);
							val2 = val.mid(val.size() - intPar2a);
						}
						else
						{
							val1.clear();
							val2 = val;
						}
					}
				}
				newcols << val1;
				if (splitCode > 2)
					newcols << val2;
			}
		}
		datanew += csvnew.ConstructLine(newcols, iscomm);
		datanew += crlf;
	}
	setDocumentText(datanew);
}

void selectColumns(CsvDefinition& csvdef, const QList<int>& selIdx)
{
	CsvDefinition csvnew(csvdef.Separator);
	for (int c = 0; c < selIdx.size(); c++)
	{
		const CsvColumn& coldef = csvdef.Fields[static_cast<size_t>(selIdx.at(c))];
		csvnew.AddColumn(c, coldef.Name, coldef.MaxWidth, coldef.DataType, coldef.Mask);
	}
	csvnew.FieldWidths.clear();
	for (const CsvColumn& f : csvnew.Fields)
		csvnew.FieldWidths << f.MaxWidth;
	csvnew.hasFieldWidths = csvdef.Separator == QChar(0);
	const QString crlf = editorEol();
	TextReader strdata(documentText());
	int linenr = 0;
	QString datanew;
	const bool skipheader = csvdef.ColNameHeader;
	csvdef.CopyCommentLinesAtStart(strdata, datanew, QString(), crlf);
	if (csvdef.ColNameHeader)
	{
		datanew += csvnew.ConstructHeader();
		datanew += crlf;
	}
	while (!strdata.EndOfStream())
	{
		bool iscomm = false;
		const QStringList values = csvdef.ParseNextLine(strdata, iscomm);
		if (iscomm)
		{
			CsvDefinition::CopyCommentLine(values, datanew, QString(), QString());
			continue;
		}
		linenr++;
		if (linenr == 1 && skipheader)
			continue;
		QStringList valselect;
		for (const int idx : selIdx)
			if (idx >= 0 && idx < values.size())
				valselect << values.at(idx);
		datanew += csvnew.ConstructLine(valselect, false);
		datanew += crlf;
	}
	if (settings().SelectColsNewfile)
		fileNew();
	csvChangeFileTab();
	updateCsvChanges(csvnew, false);
	setDocumentText(datanew);
}

// a new tab with a generated text, its end of lines those of the new document (upstream: always CrLf)
void newDocument(const QString& text, int langType)
{
	fileNew();
	const QString eol = editorEol();
	setDocumentText(eol == QLatin1String("\r\n") ? text : QString(text).replace(QStringLiteral("\r\n"), eol));
	if (langType >= 0 && text.size() < settings().AutoSyntaxLimit)
		setCurrentLanguage(langType);
}

} // namespace csvlint
