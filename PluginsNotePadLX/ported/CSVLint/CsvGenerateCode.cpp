// CSV Lint for NotePadLX: CsvLint/CsvGenerateCode.cs (schema.ini, W3C CSV schema JSON, data dictionary CSV, Python,
// R and PowerShell scripts).
// Copyright (C) Bas de Reuver. GNU General Public License v3, see LICENSE.

#include "CsvLint.h"

#include <QDate>
#include <QFileInfo>
#include <QRegularExpression>

#include <initializer_list>

#include "Notepad_plus_msgs.h"

namespace csvlint
{

namespace
{
// string.Format with {n}, {{ and }}
QString F(const char* fmt, std::initializer_list<QString> args)
{
	const QString f = QString::fromUtf8(fmt);
	const std::vector<QString> a(args);
	QString res;
	for (qsizetype i = 0; i < f.size(); ++i)
	{
		const QChar c = f.at(i);
		if (c == QLatin1Char('{') && i + 1 < f.size() && f.at(i + 1) == QLatin1Char('{'))
		{
			res += QLatin1Char('{');
			++i;
		}
		else if (c == QLatin1Char('}') && i + 1 < f.size() && f.at(i + 1) == QLatin1Char('}'))
		{
			res += QLatin1Char('}');
			++i;
		}
		else if (c == QLatin1Char('{'))
		{
			const qsizetype end = f.indexOf(QLatin1Char('}'), i);
			const int n = f.mid(i + 1, end - i - 1).toInt();
			if (n >= 0 && n < static_cast<int>(a.size()))
				res += a[static_cast<size_t>(n)];
			i = end;
		}
		else
			res += c;
	}
	return res;
}

QString S(const char* s)
{
	return QString::fromUtf8(s);
}

QString N(int v)
{
	return QString::number(v);
}

QString dateMaskStandardToCstr(QString mask)
{
	mask.replace(S("HH"), S("H"));
	mask.replace(S("H"), S("%H"));
	mask.replace(S("mm"), S("m"));
	mask.replace(S("m"), S("n"));
	mask.replace(S("ss"), S("s"));
	mask.replace(S("s"), S("%S"));
	mask.replace(S("yy"), S("y"));
	mask.replace(S("yy"), S("y"));
	mask.replace(S("yy"), S("y"));
	mask.replace(S("y"), S("%Y"));
	mask.replace(S("MM"), S("M"));
	mask.replace(S("M"), S("%m"));
	mask.replace(S("dd"), S("d"));
	mask.replace(S("d"), S("%d"));
	mask.replace(S("n"), S("%M"));
	return mask;
}

void scriptDisclaimer(QString& sb)
{
	sb += S("#\r\n# NOTE:\r\n");
	sb += S("# This is a generated script and it doesn't handle all potential data errors.\r\n");
	sb += S("# The script is meant as a starting point for processing your data files.\r\n");
	sb += S("# Adjust and expand the script for your specific data processing needs.\r\n");
	sb += S("# Always back-up your data files to prevent data loss.\r\n\r\n");
}

void scriptHeader(QString& sb, const QString& stext)
{
	sb += S("# --------------------------------------\r\n");
	sb += F("# {0}\r\n", {stext});
	sb += S("# --------------------------------------\r\n");
}

QString separatorText(const CsvDefinition& csvdef)
{
	QString separator = csvdef.Separator == QChar(0) ? S("{fixed-width}") : QString(csvdef.Separator);
	if (separator == S("\t"))
		separator = S("\\t");
	return separator;
}

QString enumValues(const CsvColumn& coldef)
{
	QString enumvals = coldef.CodedList.join(S("\", \""));
	if (coldef.DataType == ColumnType::String)
		enumvals = F("\"{0}\"", {enumvals});
	else
		enumvals.remove(QLatin1Char('"'));
	return enumvals;
}
} // namespace

void generateSchemaJSON(CsvDefinition& csvdef)
{
	const QString fileName = fileNameOf(currentFilePath());
	const QString separator = separatorText(csvdef);
	QString jsonmeta = S("{\r\n");
	jsonmeta += F("\t\"url\": \"{0}\",\r\n", {fileName});
	jsonmeta += S("\t\"dialect\": {");
	if (csvdef.Separator == QChar(0))
		jsonmeta += F("\r\n\t\t\"columnpositions\": [0, {0}]", {csvdef.GetColumnWidths(true)});
	else
		jsonmeta += F("\r\n\t\t\"delimiter\": \"{0}\"", {separator});
	jsonmeta += F(",\r\n\t\t\"header\": \"{0}\"", {csvdef.ColNameHeader ? S("true") : S("false")});
	if (csvdef.SkipLines > 0)
		jsonmeta += F(",\r\n\t\t\"skipRows\": \"{0}\"", {N(csvdef.SkipLines)});
	if (csvdef.CommentChar != QChar(0))
		jsonmeta += F(",\r\n\t\t\"commentPrefix\": \"{0}\"", {QString(csvdef.CommentChar)});
	jsonmeta += S("\r\n\t},\r\n");
	jsonmeta += S("\t\"tableSchema\": {\r\n");
	jsonmeta += S("\t\t\"columns\": [");
	for (size_t c = 0; c < csvdef.Fields.size(); c++)
	{
		const CsvColumn& coldef = csvdef.Fields[c];
		QString dattyp = S("string");
		QString mask;
		QString dec;
		const QString len = N(coldef.MaxWidth);
		switch (coldef.DataType)
		{
		case ColumnType::DateTime:
			mask = coldef.Mask;
			dattyp = (mask.contains(QLatin1Char('y')) ? S("date") : QString()) + (mask.contains(QLatin1Char('H')) ? S("time") : QString());
			break;
		case ColumnType::Integer:
			dattyp = S("integer");
			break;
		case ColumnType::Decimal:
			dattyp = S("number");
			mask = S("#0") + coldef.DecimalSymbol + QString(coldef.Decimals, QLatin1Char('0'));
			dec = QString(coldef.DecimalSymbol);
			break;
		default:
			break;
		}
		if (c > 0)
			jsonmeta += S(",");
		jsonmeta += S("\r\n\t\t\t{\r\n");
		jsonmeta += F("\t\t\t\t\"name\": \"{0}\"", {coldef.Name});
		if (coldef.isCodedValue)
		{
			jsonmeta += S(",\r\n\t\t\t\t\"datatype\": {");
			jsonmeta += F("\r\n\t\t\t\t\t\"base\": \"{0}\"", {dattyp});
			jsonmeta += F(",\r\n\t\t\t\t\t\"format\": \"{0}\"", {coldef.CodedList.join(QLatin1Char('|'))});
			jsonmeta += S("\r\n\t\t\t\t}");
		}
		else if (!mask.isEmpty() && !dec.isEmpty())
		{
			jsonmeta += S(",\r\n\t\t\t\t\"datatype\": {");
			jsonmeta += F("\r\n\t\t\t\t\t\"base\": \"{0}\"", {dattyp});
			jsonmeta += F(",\r\n\t\t\t\t\t\"length\": \"{0}\"", {len});
			jsonmeta += S(",\r\n\t\t\t\t\t\"format\": {");
			jsonmeta += F("\r\n\t\t\t\t\t\t\"decimalChar\": \"{0}\"", {dec});
			jsonmeta += F(",\r\n\t\t\t\t\t\t\"pattern\": \"{0}\"", {mask});
			jsonmeta += S("\r\n\t\t\t\t\t}");
			jsonmeta += S("\r\n\t\t\t\t}");
		}
		else if (!mask.isEmpty())
		{
			jsonmeta += S(",\r\n\t\t\t\t\"datatype\": {");
			jsonmeta += F("\r\n\t\t\t\t\t\"base\": \"{0}\"", {dattyp});
			jsonmeta += F(",\r\n\t\t\t\t\t\"length\": \"{0}\"", {len});
			jsonmeta += F(",\r\n\t\t\t\t\t\"format\": \"{0}\"", {mask});
			jsonmeta += S("\r\n\t\t\t\t}");
		}
		else
		{
			jsonmeta += F(",\r\n\t\t\t\t\"datatype\": \"{0}\"", {dattyp});
			jsonmeta += F(",\r\n\t\t\t\t\"length\": \"{0}\"", {len});
		}
		jsonmeta += S("\r\n\t\t\t}");
	}
	jsonmeta += S("\r\n\t\t]\r\n");
	jsonmeta += S("\t}\r\n");
	jsonmeta += S("}\r\n");
	newDocument(jsonmeta, L_JSON);
}

void generateDatadictionaryCSV(CsvDefinition& csvdef)
{
	CsvDefinition datadict(QLatin1Char(','));
	datadict.AddColumn(S("Nr"), 8, ColumnType::Integer);
	datadict.AddColumn(S("ColumnName"), 1000, ColumnType::String);
	datadict.AddColumn(S("DataType"), 1000, ColumnType::String);
	datadict.AddColumn(S("Width"), 8, ColumnType::Integer);
	datadict.AddColumn(S("Decimals"), 8, ColumnType::Integer);
	datadict.AddColumn(S("Mask"), 1000, ColumnType::String);
	datadict.AddColumn(S("Enumeration"), 9999, ColumnType::String);
	QString csvmeta = S("Nr,ColumnName,DataType,Width,Decimals,Mask,Enumeration\r\n");
	for (size_t c = 0; c < csvdef.Fields.size(); c++)
	{
		const CsvColumn& coldef = csvdef.Fields[c];
		QString dattyp = S("String");
		QString mask;
		QString dec;
		QString enumvals;
		switch (coldef.DataType)
		{
		case ColumnType::DateTime:
			mask = coldef.Mask;
			dattyp = (mask.contains(QLatin1Char('y')) ? S("Date") : QString()) + (mask.contains(QLatin1Char('H')) ? S("Time") : QString());
			break;
		case ColumnType::Integer:
			dattyp = S("Integer");
			break;
		case ColumnType::Decimal:
			dattyp = S("Decimal");
			mask = S("#0") + coldef.DecimalSymbol + QString(coldef.Decimals, QLatin1Char('0'));
			dec = N(coldef.Decimals);
			break;
		default:
			break;
		}
		if (coldef.isCodedValue)
			enumvals = coldef.CodedList.join(QLatin1Char('|'));
		const QStringList sl = {N(static_cast<int>(c) + 1), coldef.Name, dattyp, N(coldef.MaxWidth), dec, mask, enumvals};
		csvmeta += datadict.ConstructLine(sl, false) + S("\r\n");
	}
	newDocument(csvmeta);
}

void generatePythonPanda(CsvDefinition& csvdef)
{
	QString fileName = currentFilePath();
	QString filePath = QFileInfo(fileName).isAbsolute() ? QFileInfo(fileName).path() : QString();
	filePath.replace(S("\\"), S("\\\\"));
	fileName.replace(S("\\"), S("\\\\"));

	QString python = S("# Python - read csv with datatypes\r\n");
	for (const QString& str : scriptInfo())
		python += F("# {0}\r\n", {str});
	scriptDisclaimer(python);
	python += S("# Library\r\n");
	python += S("import os\r\n");
	python += S("import numpy as np\r\n");
	python += S("import pandas as pd\r\n\r\n");
	python += S("# working directory and filename\r\n");
	python += F("os.chdir(\"{0}\")\r\n", {filePath});
	python += F("filename = \"{0}\"\r\n\r\n", {fileName});

	QString col_names, col_types, col_dates, col_datef, col_ints, col_enums, exampleDate, r_dec;
	const size_t count = csvdef.Fields.size();
	for (size_t c = 0; c < count; c++)
	{
		const CsvColumn& coldef = csvdef.Fields[c];
		const QString colname = coldef.Name;
		const QString comma = c < count - 1 ? S(",") : QString();
		col_names += F("    '{0}'{1}\r\n", {colname, comma});
		if (coldef.isCodedValue)
			col_enums += F("    \"{0}\": [{1}],\r\n", {coldef.Name, enumValues(coldef)});
		switch (coldef.DataType)
		{
		case ColumnType::DateTime:
			col_datef += F("'{0}', ", {dateMaskStandardToCstr(coldef.Mask)});
			col_dates += F("'{0}', ", {colname});
			if (exampleDate.isEmpty())
				exampleDate = colname;
			break;
		case ColumnType::Integer:
			col_types += F("    \"{0}\": np.int64{1}\r\n", {colname, comma});
			col_ints += F("#df['{0}'] = df['{0}'].astype(str).str.rstrip('0').str.rstrip('.')\r\n", {colname});
			break;
		case ColumnType::Decimal:
			col_types += F("    \"{0}\": str{1} # numeric\n", {colname, comma});
			if (r_dec.isEmpty())
				r_dec = QString(coldef.DecimalSymbol);
			break;
		default:
			col_types += F("    \"{0}\": str{1}\r\n", {colname, comma});
			break;
		}
	}
	python += S("# column datatypes\r\n");
	python += S("# NOTE: using colClasses parameter doesn't work when for example integers are in quotes etc.\r\n");
	python += S("# and read.csv will mostly interpret datatypes correctly anyway\r\n");
	if (r_dec.isEmpty())
		r_dec = S(".");
	QString nameparam = S(", header=0");
	if (!csvdef.ColNameHeader)
	{
		python += F("col_names = [\r\n{0}]\r\n", {col_names});
		nameparam = S(", names=col_names, header=None");
	}
	if (csvdef.SkipLines > 0)
		nameparam += F(", skiprows={0}", {N(csvdef.SkipLines)});
	if (csvdef.CommentChar != QChar(0))
		nameparam += F(", comment='{0}'", {QString(csvdef.CommentChar)});
	python += F("col_types = {{\r\n{0}}}\r\n", {col_types});
	QString separator = separatorText(csvdef);
	if (!col_dates.isEmpty())
	{
		col_datef.chop(2);
		col_dates.chop(2);
		python += S("\r\n");
		python += F("# datetime columns; {0}\r\n", {col_datef});
		python += F("col_dates = [{0}]\r\n\r\n", {col_dates});
		col_dates = S(", parse_dates=col_dates");
	}
	if (csvdef.Separator == QChar(0))
	{
		python += F("# fixed width, positions {0}\r\n", {csvdef.GetColumnWidths(true)});
		python += F("col_widths = [{0}]\r\n", {csvdef.GetColumnWidths(false)});
		python += F("df = pd.read_fwf(filename, decimal='{0}'{1}{2}, dtype=col_types, widths=col_widths)\r\n\r\n", {r_dec, nameparam, col_dates});
	}
	else
	{
		python += S("# read csv file\r\n");
		python += F("#df = pd.read_csv(filename, sep='{0}', decimal='{1}'{2}{3}, dtype=col_types)\r\n", {separator, r_dec, nameparam, col_dates});
		python += F("df = pd.read_csv(filename, sep='{0}', decimal='{1}'{2}{3})\r\n\r\n", {separator, r_dec, nameparam, col_dates});
	}
	if (!col_ints.isEmpty())
	{
		python += S("# NOTE: Python treats NaN values as float, thus columns with Int64+NaNs are converted to float,\r\n");
		python += S("# you can convert them to string and then rstrip to undo the float '.0' parts\r\n");
		python += col_ints;
		python += S("\r\n");
	}
	if (!col_dates.isEmpty())
		python += S("# NOTE: Python treats datetime columns that also have NaN/string values as string\r\n\r\n");
	if (!col_ints.isEmpty() || !col_dates.isEmpty())
		python += S("# double check datatypes\r\nprint(df.dtypes)\r\n\r\n");
	if (!col_enums.isEmpty())
	{
		col_enums.chop(3);
		python += F("# enumeration allowed values\r\nallowed_values = {{\r\n{0}\r\n}}\r\n\r\n", {col_enums});
		python += S("# check enumeration\r\ndf_invalid = {\r\n    column_name: df[~df[column_name].isin(allowed_values)]\r\n                 .value_counts(subset = column_name)\r\n                 .to_frame().reset_index(names = \"Invalid_value\")\r\n    for column_name, allowed_values in allowed_values.items()\r\n}\r\ndf_chk = pd.concat(df_invalid, names = (\"Column_name\", None)).droplevel(1)\r\n");
		python += S("if not df_chk.empty:\r\n    print(\"Invalid values found:\")\r\n    print(df_chk)\r\n\r\n");
	}
	if (exampleDate.isEmpty())
		exampleDate = S("myDateField");
	const QString exampleYear = N(QDate::currentDate().year());
	python += S("# Remove or uncomment the script parts below to filter, transform, merge as needed\r\n\r\n");
	scriptHeader(python, S("Data filter and sort suggestions"));
	python += S("# filter on value or date range\r\n");
	python += S("#df = df[(df[\"date_column\"] == \"test\")]\r\n");
	python += F("#df = df[(df[\"{0}\"] >= \"{1}-01-01\") & (df[\"{0}\"] < \"{1}-07-01\")]\r\n\r\n", {exampleDate, exampleYear});
	python += S("# sort on column\r\n");
	python += F("#df = df.sort_values(\"{0}\") # or descending; .sort_values(by=[\"{0}\"], ascending=False)\r\n\r\n", {exampleDate});
	python += S("# Reorder or remove columns (edit code below)\r\n");
	python += F("df = df[[\r\n{0}]]\r\n\r\n", {col_names});
	scriptHeader(python, S("Data transformation suggestions"));
	python += S("# Date to string example, format as MM/dd/yyyy\r\n");
	python += F("#df['{0}'] = df['{0}'].dt.strftime('%m/%d/%Y')\r\n\r\n", {exampleDate});
	python += S("# Replace labels with codes example, when column contains 'Yes' or 'No' replace with '1' or '0'\r\n");
	python += S("#lookuplist = {'Yes': 1, 'No': 0}\r\n");
	python += S("#df['yesno_int'] = df['yesno_str'].map(lookuplist)\r\n\r\n");
	python += S("# Calculate new values example\r\n");
	python += S("#df['bmi_calc'] = round(df['weight'] / (df['height'] / 100) ** 2, 1)\r\n");
	python += S("#df['center_patient'] = df['centercode'].str.slice(0, 2) + '-' + df['patientcode'].map(str) # '01-123' etc\r\n\r\n");
	scriptHeader(python, S("Data merge example"));
	python += S("# Merge dataframes example, to join on multiple columns use a list, for example: on=['patient_id', 'center_id']\r\n");
	python += S("#merged_df = pd.merge(df1, df2, how='left', on='patient_id') # same key column name\r\n");
	python += S("#merged_df = pd.merge(df1, df2, how='left', left_on='df1 key', right_on='df2 id') # different key column names\r\n\r\n");
	scriptHeader(python, S("Export new csv"));
	if (csvdef.Separator == QChar(0))
		separator = S(",");
	python += S("filenew = \"output.txt\"\r\n");
	python += F("df.to_csv(filenew, sep='{0}', decimal=',', na_rep='', header=True, index=False, encoding='utf-8')\r\n", {separator});
	newDocument(python, L_PYTHON);
}

void generateSchemaIni(CsvDefinition& csvdef)
{
	QString comment;
	if (csvdef.Separator == QChar(0))
		comment += F("\r\n; Fixed Length positions {0}\r\n", {csvdef.GetColumnWidths(true)});
	bool notsup = csvdef.SkipLines > 0 || csvdef.CommentChar != QChar(0);
	for (const CsvColumn& col : csvdef.Fields)
		if (col.isCodedValue || (col.DataType == ColumnType::Decimal && col.Decimals != csvdef.NumberDigits)
			|| (col.DataType == ColumnType::DateTime && col.Mask != csvdef.DateTimeFormat))
			notsup = true;
	if (notsup)
		comment += S("\r\n; NOTE: some CSV Lint features are not supported by the ODBC Text driver, that is why these lines are commented out");
	const QString txt = F("[{0}]\r\n{1}{2}", {fileNameOf(currentFilePath()), csvdef.GetIniLines(), comment});
	newDocument(txt, L_INI);
}

void generateRScript(CsvDefinition& csvdef)
{
	QString fileName = currentFilePath();
	QString filePath = QFileInfo(fileName).isAbsolute() ? QFileInfo(fileName).path() : QString();
	filePath.replace(S("\\"), S("/"));
	fileName.replace(S("\\"), S("/"));

	QString rscript = S("# R-script - read csv with datatypes\r\n");
	for (const QString& str : scriptInfo())
		rscript += F("# {0}\r\n", {str});
	scriptDisclaimer(rscript);
	rscript += S("# Library\r\n");
	rscript += S("library(dplyr)\r\n\r\n");
	rscript += F("setwd(\"{0}\")\r\n\r\n", {filePath});
	rscript += F("filename = \"{0}\"\r\n\r\n", {fileName});
	rscript += S("# column datatypes\r\n");
	rscript += S("# NOTE: using colClasses parameter doesn't work when for example integers are in quotes etc.\r\n");
	rscript += S("# and read.csv will mostly interpret datatypes correctly anyway\r\n");

	QString col_names = S("c("), col_types = S("c("), col_dates, col_numbs, col_enums, exampleDate, r_dec;
	static const QRegularExpression notIdent(QStringLiteral("[^a-zA-Z0-9_]"));
	const size_t count = csvdef.Fields.size();
	for (size_t c = 0; c < count; c++)
	{
		const CsvColumn& coldef = csvdef.Fields[c];
		QString colname = coldef.Name;
		colname.replace(notIdent, S("."));
		const QString comma = c < count - 1 ? S(",") : S(")");
		const QString indent = c > 0 ? S("              ") : QString();
		col_names += F("{0}\"{1}\"{2}\r\n", {indent, colname, comma});
		if (c > 0)
			col_types += S("              ");
		if (coldef.isCodedValue)
			col_enums += F("  \"{0}\" = c({1}),\r\n", {coldef.Name, enumValues(coldef)});
		switch (coldef.DataType)
		{
		case ColumnType::DateTime:
		{
			col_types += F("\"{0}\" = \"character\"{1} # {2}\r\n", {colname, comma, coldef.Mask});
			const QString msk = dateMaskStandardToCstr(coldef.Mask);
			const QString rtype = msk.contains(QLatin1Char('H')) ? S("POSIXct") : S("Date");
			col_dates += F("df${0} <- as.{1}(df${0}, format=\"{2}\")\r\n", {colname, rtype, msk});
			if (exampleDate.isEmpty())
				exampleDate = colname;
			break;
		}
		case ColumnType::Integer:
			col_types += F("\"{0}\" = \"integer\"{1}\r\n", {colname, comma});
			break;
		case ColumnType::Decimal:
			col_types += F("\"{0}\" = \"character\"{1} # numeric\n", {colname, comma});
			col_numbs += F("df${0} <- as.numeric(df${0})\r\n", {colname});
			if (r_dec.isEmpty())
				r_dec = QString(coldef.DecimalSymbol);
			break;
		default:
			col_types += F("\"{0}\" = \"character\"{1}\r\n", {colname, comma});
			break;
		}
	}
	if (r_dec.isEmpty())
		r_dec = S(".");
	QString nameparam;
	if (!csvdef.ColNameHeader)
	{
		rscript += F("colNames <- {0}\r\n", {col_names});
		nameparam = S("col.name=colNames, ");
	}
	if (csvdef.SkipLines > 0)
		nameparam += F("skip={0}, ", {N(csvdef.SkipLines)});
	if (csvdef.CommentChar != QChar(0))
		nameparam += F("comment.char=\"{0}\", ", {QString(csvdef.CommentChar)});
	rscript += F("colTypes <- {0}\r\n", {col_types});
	const QString separator = separatorText(csvdef);
	const QString header = csvdef.ColNameHeader ? S("TRUE") : S("FALSE");
	if (csvdef.Separator == QChar(0))
	{
		rscript += F("# fixed width, positions {0}\r\n", {csvdef.GetColumnWidths(true)});
		rscript += F("colWidths <- c({0})\r\n", {csvdef.GetColumnWidths(false)});
		rscript += F("df <- read.fwf(filename, {0}colClasses=colTypes, width=colWidths, stringsAsFactors=FALSE, comment.char='', header={1})\r\n\r\n", {nameparam, header});
	}
	else
	{
		rscript += S("# read csv file\r\n");
		rscript += F("#df <- read.csv(filename, sep='{0}', dec=\"{1}\", {2}colClasses=colTypes, header={3})\r\n", {separator, r_dec, nameparam, header});
		rscript += F("df <- read.csv(filename, sep='{0}', dec=\"{1}\", {2}header={3})\r\n\r\n", {separator, r_dec, nameparam, header});
	}
	if (!col_dates.isEmpty())
	{
		rscript += S("# datetime values\r\n");
		rscript += S("# NOTE: any datetime formatting errors will result in empty/NA values without any warning\r\n");
		rscript += col_dates;
		rscript += S("\r\n");
	}
	if (!col_numbs.isEmpty())
	{
		rscript += S("# numeric values\r\n");
		rscript += S("# NOTE: the error message \"NAs introduced by coercion\" means there are decimal formatting errors\r\n");
		rscript += col_numbs;
		rscript += S("\r\n");
	}
	if (!col_enums.isEmpty())
	{
		col_enums.chop(3);
		rscript += F("# enumeration allowed values\r\nallowed_values <- list(\r\n{0}\r\n)\r\n\r\n", {col_enums});
		rscript += S("# check enumeration\r\ndf_invalid <- lapply(names(allowed_values), function(column_name) {\r\n  df[[column_name]] <- as.character(df[[column_name]])  # Convert values to strings\r\n  invalid_values <- df[!df[[column_name]] %in% as.character(allowed_values[[column_name]]), column_name]\r\n  invalid_counts <- table(invalid_values)\r\n  data.frame(Column_name = column_name, Invalid_value = names(invalid_counts), Count = as.numeric(invalid_counts), stringsAsFactors = FALSE)\r\n})\r\n");
		rscript += S("df_chk <- bind_rows(df_invalid)\r\nif (nrow(df_chk) > 0) {\r\n  cat(\"Invalid values found:\\n\")\r\n  print(df_chk)\r\n}\r\n\r\n");
	}
	if (exampleDate.isEmpty())
		exampleDate = S("myDateField");
	const QString exampleYear = N(QDate::currentDate().year());
	rscript += S("# Remove or uncomment the script parts below to filter, transform, merge as needed\r\n\r\n");
	scriptHeader(rscript, S("Data filter and sort suggestions"));
	rscript += S("# filter on value or date range\r\n");
	rscript += S("#filtered_df <- df[df$study == \"123\"), ]\r\n");
	rscript += F("#filtered_df <- df[df${0} >= as.Date(\"{1}-01-01\") & df${0} < as.Date(\"{1}-07-01\"), ]\r\n\r\n", {exampleDate, exampleYear});
	rscript += S("# sort on column\r\n");
	rscript += F("#df <- df[order(df${0}), ] # or descending: order(df${0}, decreasing=TRUE)\r\n\r\n", {exampleDate});
	rscript += S("# Reorder or remove columns (edit code below)\r\n");
	rscript += F("colOrder <- {0}", {col_names});
	rscript += S("df <- df[, colOrder]\r\n\r\n");
	scriptHeader(rscript, S("Data transformation suggestions"));
	rscript += S("# Date to string example, format as MM/dd/yyyy\r\n");
	rscript += F("#df${0} <- format(df${0}, \"%m/%d/%Y\")\r\n\r\n", {exampleDate});
	rscript += S("# Replace labels with codes example, when column contains 'Yes' or 'No' replace with '1' or '0'\r\n");
	rscript += S("#lookuplist <- data.frame(\"code\" = c(\"0\", \"1\"),\r\n");
	rscript += S("#                    \"label\" = c(\"No\", \"Yes\") )\r\n");
	rscript += S("#df$yesno_int <- lookuplist$code[match(df$yesno_str, lookuplist$label)]\r\n\r\n");
	rscript += S("# Calculate new values example\r\n");
	rscript += S("#df$bmi_calc <- df$weight / (df$height / 100) ^ 2\r\n");
	rscript += S("#df$center_patient <- paste(substr(df$centercode, 1, 2), '-', df$patientcode) # '01-123' etc.\r\n\r\n");
	scriptHeader(rscript, S("Merge examples"));
	rscript += S("# Merge dataframes example, all.x=TRUE meaning take all df1 records(=x) and left outer join with df2(=y)\r\n");
	rscript += S("#merged_df <- merge(df1, df2, all.x=TRUE, by=c('patient_id')) # same key column name\r\n");
	rscript += S("#merged_df <- merge(df1, df2, all.x=TRUE, by.x=c('df1 key'), by.y=c('df2 id')) # different key column name\r\n\r\n");
	scriptHeader(rscript, S("Export new csv"));
	rscript += S("filenew = \"output.txt\"\r\n");
	rscript += S("write.table(df, file=filenew, sep=\";\", dec=\",\", na=\"\", row.names=FALSE)\r\n");
	newDocument(rscript, L_R);
}

void generatePowerShell(CsvDefinition& csvdef)
{
	const Settings& set = settings();
	const QString fullPath = currentFilePath();
	const QString filePath = QFileInfo(fullPath).isAbsolute() ? QFileInfo(fullPath).path() + QLatin1Char('/') : QString();
	const QString fileName = fileNameOf(fullPath);

	QString ps1 = S("# PowerShell - read csv with datatypes\r\n");
	for (const QString& str : scriptInfo())
		ps1 += F("# {0}\r\n", {str});
	scriptDisclaimer(ps1);
	ps1 += S("# working directory and filename\r\n");
	ps1 += F("$pathname = \"{0}\"\r\n", {filePath});
	ps1 += F("$filename = $pathname + \"{0}\"\r\n\r\n", {fileName});

	QString col_names, col_fixed, col_fixed_write1, col_fixed_write2, col_order, col_types, col_enums, check_enums, exampleDate, r_dec;
	int startpos = 0;
	int MAX_COLNAME = 1;
	for (const CsvColumn& f : csvdef.Fields)
		if (f.Name.size() > MAX_COLNAME)
			MAX_COLNAME = static_cast<int>(f.Name.size());
	static const QRegularExpression notAlnum(QStringLiteral("[^a-zA-Z0-9]"));
	const size_t count = csvdef.Fields.size();
	for (size_t c = 0; c < count; c++)
	{
		const CsvColumn& coldef = csvdef.Fields[c];
		QString colname = coldef.Name;
		const QString colname_fix = QString(colname).replace(notAlnum, S("_"));
		if (colname != colname_fix)
			colname = F("\"{0}\"", {colname});
		const QString colnamepad = padRight(colname, MAX_COLNAME);
		const QString comma = c < count - 1 ? S(", ") : QString();
		col_names += F("\"{0}\"{1}", {coldef.Name, comma});
		const QString datemask = coldef.DataType == ColumnType::DateTime ? F(".ToString(\"{0}\")", {coldef.Mask}) : QString();
		col_order += F("\t\t{0} = $_.{1}{2}\r\n", {colnamepad, colname, datemask});
		if (coldef.isCodedValue)
		{
			col_enums += F("${0}_array = @({1})\r\n", {colname_fix, enumValues(coldef)});
			check_enums += F("\tif ($row.{1} -and !(${0}_array -contains $row.{1})) {{$errmsg += \"Invalid {2} \"\"$($row.{1})\"\" \"}}\r\n",
				{colname_fix, colname, QString(colname).replace(S("\""), S("\"\""))});
		}
		switch (coldef.DataType)
		{
		case ColumnType::DateTime:
			col_types += F("\t\t$row.{0} = [datetime]::parseexact($row.{1}, '{2}', $null)\r\n", {colnamepad, colname, coldef.Mask});
			if (exampleDate.isEmpty())
				exampleDate = colname;
			break;
		case ColumnType::Integer:
			col_types += F("\t\t$row.{0} = [int]($row.{1} -replace '{2}', '')\r\n", {colnamepad, colname, set.NullKeyword});
			break;
		case ColumnType::Decimal:
		{
			const QString repl = coldef.DecimalSymbol == QLatin1Char('.') ? S("-replace ',', ''") : S("-replace '\\.', '' -replace ',', '.'");
			col_types += F("\t\t$row.{0} = [decimal]($row.{1} {2})\r\n", {colnamepad, colname, repl});
			if (r_dec.isEmpty())
				r_dec = QString(coldef.DecimalSymbol);
			break;
		}
		default:
			col_types += F("\t\t$row.{0} = $row.{1}.Trim(' \"')\r\n", {colnamepad, colname});
			break;
		}
		if (csvdef.Separator == QChar(0))
		{
			col_fixed += F("\t\t{0} = $line.Substring({1}, {2}).Trim(' \"')\r\n", {colnamepad, padLeft(N(startpos), 3), padLeft(N(coldef.MaxWidth), 2)});
			startpos += coldef.MaxWidth;
		}
		const bool numeric = coldef.DataType == ColumnType::Integer || coldef.DataType == ColumnType::Decimal;
		col_fixed_write1 += F("{{{0},{1}{2}}} ", {N(static_cast<int>(c)), numeric ? QString() : S("-"), N(coldef.MaxWidth)});
		col_fixed_write2 += F("$row.{0}{1}", {colname, comma});
	}
	if (r_dec.isEmpty())
		r_dec = S(".");
	QString nameparam;
	QString separator = QString(csvdef.Separator);
	if (csvdef.Separator != QChar(0))
	{
		if (separator == S("\t"))
			separator = S("`t");
		nameparam += F(" -Delimiter \"{0}\"", {separator});
	}
	if (!csvdef.ColNameHeader)
		nameparam += F(" -Header @({0})", {col_names});

	if (csvdef.Separator == QChar(0))
	{
		ps1 += F("# read fixed width data file, positions {0}\r\n", {csvdef.GetColumnWidths(true)});
		ps1 += S("$stream_in = [System.IO.StreamReader]::new($filename)\r\n\r\n");
		if (csvdef.SkipLines > 0)
		{
			ps1 += F("# skip first {0} lines\r\n", {N(csvdef.SkipLines)});
			// NPLX: upstream's string.Format had unescaped braces here and threw a FormatException
			ps1 += F("for ($i=0; $i -lt {0}; $i=$i+1) {{ $skipline = $stream_in.ReadLine() }}\r\n", {N(csvdef.SkipLines)});
		}
		if (csvdef.ColNameHeader)
		{
			ps1 += S("# skip header\r\n");
			ps1 += S("$skipline = $stream_in.ReadLine()\r\n");
		}
		ps1 += S("# read fixed width data\r\n");
		ps1 += S("$csvdata = while ($line = $stream_in.ReadLine()) {\r\n");
		ps1 += S("\t[PSCustomObject]@{\r\n");
		ps1 += col_fixed;
		ps1 += S("\t}\r\n}\r\n$stream_in.Dispose()\r\n\r\n");
	}
	else
	{
		ps1 += S("# read csv data file\r\n");
		if (csvdef.SkipLines > 0)
			ps1 += F("$csvdata = Get-Content -Path $filename | Select-Object -Skip {0} | ConvertFrom-Csv{1}\r\n\r\n", {N(csvdef.SkipLines), nameparam});
		else
			ps1 += F("$csvdata = Import-Csv -Path $filename{0}\r\n\r\n", {nameparam});
	}
	if (!col_types.isEmpty())
	{
		ps1 += S("# Explicit datatypes\r\n");
		ps1 += S("# WARNING: PowerShell has very basic error handling for null or invalid values,\r\n");
		ps1 += S("# so if your data file contains integer, decimal or datetime columns with empty or incorrect values,\r\n");
		ps1 += S("# this script can throw errors, silently change values to '0' or omit rows in the output csv, so beware.\r\n");
		ps1 += S("$line = 0\r\n");
		ps1 += S("foreach ($row in $csvdata)\r\n{\r\n");
		ps1 += S("\t$line += 1\r\n");
		ps1 += S("\ttry {\r\n");
		ps1 += col_types;
		ps1 += S("\t} catch {\r\n");
		ps1 += S("\t\tWrite-Error \"Data conversion error(s) on line $line\" -TargetObject $row\r\n");
		ps1 += S("\t}\r\n");
		ps1 += S("}\r\n\r\n");
	}
	if (!col_enums.isEmpty())
	{
		ps1 += S("# Enumeration allowed values\r\n");
		ps1 += F("{0}\r\n", {col_enums});
		ps1 += S("# enumeration check invalid values\r\n");
		ps1 += S("$line = 0\r\n");
		ps1 += S("foreach ($row in $csvdata)\r\n{\r\n");
		ps1 += S("\t# check invalid values\r\n");
		ps1 += S("\t$errmsg = \"\"\r\n");
		ps1 += F("{0}\r\n", {check_enums});
		ps1 += S("\t# report invalid values\r\n");
		ps1 += S("\t$line = $line + 1\r\n");
		ps1 += S("\tif ($errmsg) {Write-Error \"$errmsg on line $line\" -TargetObject $row}\r\n}\r\n\r\n");
	}
	if (exampleDate.isEmpty())
		exampleDate = S("myDateField");
	const QString exampleYear = N(QDate::currentDate().year());
	ps1 += S("# Remove or uncomment the script parts below to filter, transform, merge as needed\r\n\r\n");
	scriptHeader(ps1, S("Data filter and sort suggestions"));
	ps1 += S("# filter on value or date range\r\n");
	ps1 += F("#$csvdata = $csvdata | Where-Object {{ $_.{0} -gt [DateTime]::Parse(\"{1}-01-01\") -and $_.{0} -lt [DateTime]::Parse(\"{1}-07-01\") }}\r\n\r\n", {exampleDate, exampleYear});
	ps1 += S("# sort on column\r\n");
	ps1 += F("#$csvdata = $csvdata | Sort-Object -Property \"{0}\" # -Descending\r\n\r\n", {exampleDate});
	ps1 += S("# Reorder or remove columns (edit code below)\r\n");
	ps1 += S("$csvnew = $csvdata | ForEach-Object {\r\n");
	ps1 += S("\t[PSCustomObject]@{\r\n");
	ps1 += S("\t\t# Reorder columns\r\n");
	ps1 += col_order;
	ps1 += S("#\t\t# Data transformation suggestions\r\n");
	ps1 += F("#\t\t{0} = $_.{1}.ToString(\"yyyy-MM-dd\")\r\n", {padRight(exampleDate, MAX_COLNAME), exampleDate});
	ps1 += F("#\t\t{0} = switch ($_.YesNo_str) {{\r\n", {padRight(S("YesNo_int"), MAX_COLNAME)});
	ps1 += S("#\t\t\t\t\"No\" {\"0\"}\r\n");
	ps1 += S("#\t\t\t\t\"Yes\" {\"1\"}\r\n");
	ps1 += S("#\t\t\t\tdefault {$_}\r\n");
	ps1 += S("#\t\t\t}\r\n");
	ps1 += F("#\t\t{0} = [math]::Round($_.Weight / ($_.Height * $_.Height), 2)\r\n", {padRight(S("bmi"), MAX_COLNAME)});
	ps1 += F("#\t\t{0} = $_.centercode.SubString(0, 2) + \"-\" + patientcode # '01-123' etc\r\n", {padRight(S("cent_pat"), MAX_COLNAME)});
	ps1 += S("\t}\r\n");
	ps1 += S("}\r\n\r\n");
	scriptHeader(ps1, S("Merge data example"));
	ps1 += S("## Merge datasets in PowerShell requires custom external modules which goes beyond the scope of this generated script\r\n");
	ps1 += S("##Install-Module -Name Join-Object\r\n");
	ps1 += S("##$merged_df = Join-Object -Left $patients -Right $visits -LeftJoinProperty 'PATIENT_ID' -RightJoinProperty 'PATIENT_ID' -ExcludeRightProperties 'Junk' -Prefix 'R_' | Format-Table\r\n\r\n");
	scriptHeader(ps1, S("Export new csv"));
	ps1 += S("$filenew = $pathname + \"output.txt\"\r\n");
	ps1 += S("$csvnew | Export-Csv -Path $filenew -Encoding utf8 -Delimiter \"`t\" -NoTypeInformation\r\n\r\n");
	ps1 += S("# alternatively, write as fixed width\r\n");
	ps1 += S("#$stream_out = New-Object System.IO.StreamWriter $filenew\r\n");
	ps1 += S("#foreach ($row in $csvnew)\r\n");
	ps1 += S("#{\r\n");
	ps1 += S("#\t# {colnr,width} space etc, negative width means left aligned\r\n");
	ps1 += F("#\t$stream_out.WriteLine((\"{0}\" -f {1}))\r\n", {col_fixed_write1.trimmed(), col_fixed_write2});
	ps1 += S("#}\r\n");
	ps1 += S("#$stream_out.Dispose()\r\n");
	newDocument(ps1, L_POWERSHELL);
}

} // namespace csvlint
