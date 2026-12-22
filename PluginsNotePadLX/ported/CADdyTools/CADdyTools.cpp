// CADdyTools for NotePadLX
// Copyright (C) Mario Rosenbohm. GNU General Public License v2, see LICENSE.
// https://github.com/MarioRosi/CADdyTools
//
// CADdyTools 1.1.3.7 (C#) rewritten in C++ on the plugin kit and Qt, following upstream's sources:
//  - Main.cs: the same 26 menu items in the same order (the "---- coordinate ----", "sort by ...", "measuring
//    data" and "------ all -------" headers are disabled items, "----" items are separators), the items enabled for
//    the kind of the current file (ClassCADdyWhatIAm: coordinates or measurements, from its first line) at every
//    buffer activation, the compare and transform items only with two files open.
//  - CADdy/*.cs: the coordinate list (ClassCADdyPunkte, ClassCADdyPunkt: parse, CADdy fixed-column and Excel
//    formats, sort, codes by point name or old code with upstream's wildcard / regex rules, rotation about a point
//    to a direction in gon, translation of the selected lines or all), the measurements (ClassCADdyMessdaten,
//    stations "-name" and their targets: CADdy, CAPLAN (one station line per station name) and Excel formats,
//    codes, instrument / reflector heights), the 4-parameter Helmert transformation with residuals and sigmas
//    (ClassTransformation) and the coordinate comparison (ClassCADdyPointCompare).
//  - Tools/ClassConverters.cs, ClassStringTools.cs: the number parsing ("1.000,123", "1,000.123", exponents) and
//    the .NET formats used (custom "0.000", "F3", and "F20" without final zeros for Excel).
//  - Settings.cs: CADdyTools.ini in the plugins config dir, same sections (All, coord, measure) and keys
//    (including upstream's "Dz_Column" for the horizontal angle column), booleans as 1/0, saved at shutdown.
//  - Forms/*.cs: the panels (settings, change code, instrument / reflector height, rotation, translation, polar
//    values, compare, transformation) as docking panels, their labels from CADdyTools_Lang.ini (next to the
//    plugin, [Language_DE] or [Language_EN]).
// NPLX: the language is German when NotePadLX's localization file is german.xml (upstream reads the Native-Langue
//       name "Deutsch" from %APPDATA%\Notepad++\nativeLang.xml), English otherwise. CADdyTools_Lang.ini is shipped
//       as UTF-8 (upstream's file is Windows-1252) and its English section gets the missing Menue_MeasCode header.
// NPLX: the rewritten documents keep their end-of-line mode (upstream converts them to CR LF).
// NPLX: "change code" by old code sets the new code (upstream passed the old code twice, so nothing changed);
//       "set default" in the settings panel fills in upstream's default values (upstream only reloaded the saved
//       ones); with an empty selection, "set code" by point name changes every matching point (upstream's range
//       then depended on the caret column).
// NPLX: the panels are hidden, not destroyed, when the current file no longer fits them; settings are also saved
//       when "save settings" is pressed. No tab icons (upstream's bitmaps are its own artwork).

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "menuCmdID.h"
#include "nplx_port_info.h"

using nplx::host;

namespace
{
constexpr double NaN = std::numeric_limits<double>::quiet_NaN();

// ---- the language file (ClassLanguage.cs)
QHash<QString, QString> g_lang;

QString pluginDir()
{
	Dl_info info{};
	if (dladdr(reinterpret_cast<void*>(&pluginDir), &info) && info.dli_fname)
		return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
	return {};
}

void loadLanguage()
{
	g_lang.clear();
	char buf[512] = {};
	host().npp(NPPM_GETNATIVELANGFILENAME, sizeof buf, reinterpret_cast<LPARAM>(buf));
	const QString group = QString::fromUtf8(buf).toLower().startsWith(QLatin1String("german")) ? QStringLiteral("Language_DE") : QStringLiteral("Language_EN");
	QFile f(pluginDir() + QStringLiteral("/CADdyTools_Lang.ini"));
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
		return;
	QTextStream in(&f);
	bool inGroup = false;
	while (!in.atEnd())
	{
		const QString line = in.readLine().trimmed();
		if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
		{
			inGroup = line.mid(1, line.size() - 2).trimmed().compare(group, Qt::CaseInsensitive) == 0;
			continue;
		}
		const int eq = line.indexOf(QLatin1Char('='));
		if (inGroup && eq > 0)
		{
			const QString key = line.left(eq).trimmed();
			if (!g_lang.contains(key))
				g_lang.insert(key, line.mid(eq + 1).trimmed());
		}
	}
}

QString txt(const char* key)
{
	const auto it = g_lang.constFind(QString::fromLatin1(key));
	QString s = it == g_lang.constEnd() ? QStringLiteral("not Text found") : it.value();
	s.replace(QLatin1String("\\n"), QLatin1String("\n"));
	return s;
}

// ---- Settings.cs
struct Settings
{
	int PointName_Column = 1, PointName_Start = 1, PointName_Length = 18;
	bool PointName_ToUpper = true;
	QString Decimalseperator = QStringLiteral(".");
	int Koord_RW_E_Column = 2, Koord_RW_E_Start = 19, Koord_RW_E_Decimals = 5, Koord_RW_E_Length = 14;
	int Koord_HW_N_Column = 3, Koord_HW_N_Start = 33, Koord_HW_N_Decimals = 5, Koord_HW_N_Length = 14;
	int Koord_Elev_Column = 4, Koord_Elev_Start = 48, Koord_Elev_Decimals = 4, Koord_Elev_Length = 10;
	int Koord_Code_Column = 5, Koord_Code_Start = 59, Koord_Code_Length = 3;
	int Koord_Descript_Column = 6, Koord_Descript_Start = 63, Koord_Descript_Length = 20;
	int Messd_I_Column = 2, Messd_I_Start = 19, Messd_I_Decimals = 3, Messd_I_Length = 8;
	int Messd_STPKCode_Column = 3, Messd_STPKCode_Start = 28, Messd_STPKCode_Length = 3;
	int Messd_STPKDescript_Column = 4, Messd_STPKDescript_Start = 32, Messd_STPKDescript_Length = 20;
	int Messd_Hz_Column = 2, Messd_Hz_Start = 19, Messd_Hz_Decimals = 5, Messd_Hz_Length = 10;
	int Messd_S_Column = 3, Messd_S_Start = 29, Messd_S_Decimals = 4, Messd_S_Length = 11;
	int Messd_V_Column = 4, Messd_V_Start = 41, Messd_V_Decimals = 5, Messd_V_Length = 10;
	int Messd_D_Column = 5, Messd_D_Start = 52, Messd_D_Decimals = 3, Messd_D_Length = 8;
	int Messd_Code_Column = 6, Messd_Code_Start = 61, Messd_Code_Length = 3;
	int Messd_Descript_Column = 7, Messd_Descript_Start = 65, Messd_Descript_Length = 20;

	QChar decimalChar() const { return Decimalseperator.isEmpty() ? QLatin1Char('.') : Decimalseperator.at(0); }
};

struct IntField
{
	const char* section;
	const char* key;
	int Settings::*member;
};

const IntField intFields[] = {
	{ "All", "PointName_Column", &Settings::PointName_Column },
	{ "All", "PointName_Start", &Settings::PointName_Start },
	{ "All", "PointName_Length", &Settings::PointName_Length },
	{ "coord", "RW_E_Column", &Settings::Koord_RW_E_Column },
	{ "coord", "RW_E_Start", &Settings::Koord_RW_E_Start },
	{ "coord", "RW_E_Decimals", &Settings::Koord_RW_E_Decimals },
	{ "coord", "RW_E_Length", &Settings::Koord_RW_E_Length },
	{ "coord", "HW_N_Column", &Settings::Koord_HW_N_Column },
	{ "coord", "HW_N_Start", &Settings::Koord_HW_N_Start },
	{ "coord", "HW_N_Decimals", &Settings::Koord_HW_N_Decimals },
	{ "coord", "HW_N_Length", &Settings::Koord_HW_N_Length },
	{ "coord", "Elev_Column", &Settings::Koord_Elev_Column },
	{ "coord", "Elev_Start", &Settings::Koord_Elev_Start },
	{ "coord", "Elev_Decimals", &Settings::Koord_Elev_Decimals },
	{ "coord", "Elev_Length", &Settings::Koord_Elev_Length },
	{ "coord", "Code_Column", &Settings::Koord_Code_Column },
	{ "coord", "Code_Start", &Settings::Koord_Code_Start },
	{ "coord", "Code_Length", &Settings::Koord_Code_Length },
	{ "coord", "Descript_Column", &Settings::Koord_Descript_Column },
	{ "coord", "Descript_Start", &Settings::Koord_Descript_Start },
	{ "coord", "Descript_Length", &Settings::Koord_Descript_Length },
	{ "measure", "I_Column", &Settings::Messd_I_Column },
	{ "measure", "I_Start", &Settings::Messd_I_Start },
	{ "measure", "I_Decimals", &Settings::Messd_I_Decimals },
	{ "measure", "I_Length", &Settings::Messd_I_Length },
	{ "measure", "STPKCode_Column", &Settings::Messd_STPKCode_Column },
	{ "measure", "STPKCode_Start", &Settings::Messd_STPKCode_Start },
	{ "measure", "STPKCode_Length", &Settings::Messd_STPKCode_Length },
	{ "measure", "STPKDescript_Column", &Settings::Messd_STPKDescript_Column },
	{ "measure", "STPKDescript_Start", &Settings::Messd_STPKDescript_Start },
	{ "measure", "STPKDescript_Length", &Settings::Messd_STPKDescript_Length },
	{ "measure", "Dz_Column", &Settings::Messd_Hz_Column }, // sic: upstream's key for the horizontal angle column
	{ "measure", "Hz_Start", &Settings::Messd_Hz_Start },
	{ "measure", "Hz_Decimals", &Settings::Messd_Hz_Decimals },
	{ "measure", "Hz_Length", &Settings::Messd_Hz_Length },
	{ "measure", "S_Column", &Settings::Messd_S_Column },
	{ "measure", "S_Start", &Settings::Messd_S_Start },
	{ "measure", "S_Decimals", &Settings::Messd_S_Decimals },
	{ "measure", "S_Length", &Settings::Messd_S_Length },
	{ "measure", "V_Column", &Settings::Messd_V_Column },
	{ "measure", "V_Start", &Settings::Messd_V_Start },
	{ "measure", "V_Decimals", &Settings::Messd_V_Decimals },
	{ "measure", "V_Length", &Settings::Messd_V_Length },
	{ "measure", "D_Column", &Settings::Messd_D_Column },
	{ "measure", "D_Start", &Settings::Messd_D_Start },
	{ "measure", "D_Decimals", &Settings::Messd_D_Decimals },
	{ "measure", "D_Length", &Settings::Messd_D_Length },
	{ "measure", "Code_Column", &Settings::Messd_Code_Column },
	{ "measure", "Code_Start", &Settings::Messd_Code_Start },
	{ "measure", "Code_Length", &Settings::Messd_Code_Length },
	{ "measure", "Descript_Column", &Settings::Messd_Descript_Column },
	{ "measure", "Descript_Start", &Settings::Messd_Descript_Start },
	{ "measure", "Descript_Length", &Settings::Messd_Descript_Length },
};

Settings g_settings;

void loadSettings()
{
	nplx::Settings ini("CADdyTools");
	ini.load();
	Settings s;
	for (const IntField& f : intFields)
	{
		bool ok = false;
		const int v = QString::fromStdString(ini.get(f.section, f.key)).trimmed().toInt(&ok);
		if (ok)
			s.*f.member = v;
	}
	const std::string upper = ini.get("All", "PointName_ToUpper");
	if (!QString::fromStdString(upper).trimmed().isEmpty())
		s.PointName_ToUpper = upper == "1";
	const std::string sep = ini.get("All", "Decimalseperator", ".");
	s.Decimalseperator = QString::fromStdString(sep);
	g_settings = s;
}

void saveSettings()
{
	nplx::Settings ini("CADdyTools");
	ini.load();
	for (const IntField& f : intFields)
		ini.setInt(f.section, f.key, g_settings.*f.member);
	ini.set("All", "PointName_ToUpper", g_settings.PointName_ToUpper ? "1" : "0");
	ini.set("All", "Decimalseperator", g_settings.Decimalseperator.toStdString());
	ini.save();
}

// ---- ClassConverters / ClassStringTools
double roundEven(double v, int digits)
{
	const double p = std::pow(10.0, digits);
	return std::nearbyint(v * p) / p;
}

// .NET Framework writes a value that rounds to zero without its minus sign
QString dropNegativeZero(QString s)
{
	if (s.startsWith(QLatin1Char('-')) && std::none_of(s.cbegin() + 1, s.cend(), [](QChar c) { return c.isDigit() && c != QLatin1Char('0'); }))
		s.remove(0, 1);
	return s;
}

// ToString(value, sep, "", digits, [cut0ToDigit,] naNasWithSpace): the "0.000" custom format, "" for NaN
QString fmtCustom(double v, const QString& sep, int digits)
{
	if (!std::isfinite(v))
		return {};
	QString s = dropNegativeZero(QString::number(roundEven(v, digits), 'f', std::max(0, digits)));
	s.replace(QLatin1Char('.'), sep);
	return s;
}

// ToString(value, sep, "", digits): the "F<digits>" format
QString fmtF(double v, const QString& sep, int digits)
{
	if (std::isnan(v))
		return QStringLiteral("NaN");
	if (std::isinf(v))
		return v > 0 ? QStringLiteral("Infinity") : QStringLiteral("-Infinity");
	return fmtCustom(v, sep, digits);
}

// ToString(value, ",", ""): "F20" (15 significant digits on .NET Framework) without the final zeros, at least two decimals
QString fmtExcel(double v)
{
	if (std::isnan(v))
		return QStringLiteral("NaN");
	if (std::isinf(v))
		return v > 0 ? QStringLiteral("Infinity") : QStringLiteral("-Infinity");
	char buf[64];
	std::snprintf(buf, sizeof buf, "%.14e", v);
	const char* e = std::strchr(buf, 'e');
	const int exponent = e ? std::atoi(e + 1) : 0;
	const int decimals = std::clamp(14 - exponent, 0, 20);
	QString s = dropNegativeZero(QString::number(std::strtod(buf, nullptr), 'f', decimals));
	int dot = s.indexOf(QLatin1Char('.'));
	if (dot < 0)
	{
		s += QLatin1Char('.');
		dot = s.size() - 1;
	}
	while (s.size() - dot - 1 < 2)
		s += QLatin1Char('0');
	while (s.size() - dot - 1 > 2 && s.endsWith(QLatin1Char('0')))
		s.chop(1);
	s.replace(QLatin1Char('.'), QLatin1Char(','));
	return s;
}

// StringToDouble with NormalFloatingNumber
bool toDouble(QString v, double& out)
{
	v = v.trimmed();
	if (v == QLatin1String("NaN"))
	{
		out = NaN;
		return true;
	}
	if (v.contains(QLatin1Char(',')) && v.contains(QLatin1Char('.')))
	{
		if (v.indexOf(QLatin1Char(',')) > v.indexOf(QLatin1Char('.')))
			v = v.remove(QLatin1Char('.')).replace(QLatin1Char(','), QLatin1Char('.'));
		else
			v.remove(QLatin1Char(','));
	}
	else if (v.contains(QLatin1Char(',')))
		v.replace(QLatin1Char(','), QLatin1Char('.'));
	v = v.remove(QLatin1Char(' ')).toUpper();
	bool ok = false;
	const double d = QLocale::c().toDouble(v, &ok);
	out = ok ? d : 0.0;
	return ok;
}

// ClassStringTools.IsNumeric: Double.TryParse(NumberStyles.Any, invariant)
bool isNumeric(const QString& v)
{
	bool ok = false;
	QLocale::c().toDouble(v.trimmed().remove(QLatin1Char(',')), &ok);
	return ok;
}

QString lSetFull(const QString& text, int length)
{
	return text.trimmed().leftJustified(std::max(0, length), QLatin1Char(' '), true);
}

QString rSetFull(const QString& text, int length)
{
	const QString t = text.trimmed();
	length = std::max(0, length);
	return t.size() >= length ? t.right(length) : QString(length - t.size(), QLatin1Char(' ')) + t;
}

void overrideSubStr(QString& toOverride, const QString& newText, int start, int length)
{
	if (newText.isEmpty() || toOverride.isEmpty() || start < 0)
		return;
	const QString pre = toOverride.left(start);
	const QString post = toOverride.size() > start + length ? toOverride.mid(start + length) : QString();
	toOverride = pre + newText + post;
}

// GetFieldsManyDelimiters(line, ' ', true) after the tabs and commas were replaced
QStringList fields(QString line, const Settings& s)
{
	line.replace(QLatin1Char('\t'), QLatin1Char(' '));
	line.replace(QLatin1Char(','), s.decimalChar());
	return line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

QString field(const QStringList& split, int column) // column is 1-based
{
	return column >= 1 && column <= split.size() ? split.at(column - 1) : QString();
}

// ClassRegexTools
class Matcher
{
public:
	explicit Matcher(QString s)
	{
		if (s.trimmed().isEmpty())
			return;
		QString re;
		if (s == QLatin1String("*"))
			re = QStringLiteral(".*");
		else if (s.startsWith(QLatin1Char('*')))
			re = QStringLiteral("^(.*)(") + s.replace(QLatin1String("."), QLatin1String("\\.")).mid(1) + QStringLiteral(")$");
		else if (s.endsWith(QLatin1Char('*')))
		{
			s.replace(QLatin1String("."), QLatin1String("\\."));
			re = QStringLiteral("^(") + s.left(s.size() - 1) + QStringLiteral(")(.*)$");
		}
		else if (QRegularExpression(QStringLiteral("^(?:\\w|\\d|\\s|\\.|-)*$")).match(s).hasMatch())
			re = QStringLiteral("^(") + s + QStringLiteral(")$");
		else
			re = s;
		_re.setPattern(re);
	}
	bool isMatch(const QString& s) const { return _re.isValid() && !_re.pattern().isEmpty() && _re.match(s).hasMatch(); }

private:
	QRegularExpression _re;
};

// ---- the editor
QString sciLine(int line) // with its end of line, as ScintillaGateway.GetLine
{
	const auto len = host().sci(SCI_LINELENGTH, static_cast<WPARAM>(line));
	if (len <= 0)
		return {};
	std::string buf(static_cast<size_t>(len), '\0');
	host().sci(SCI_GETLINE, static_cast<WPARAM>(line), reinterpret_cast<LPARAM>(buf.data()));
	return QString::fromUtf8(buf.data(), static_cast<qsizetype>(len));
}

int lineCount()
{
	return static_cast<int>(host().sci(SCI_GETLINECOUNT));
}

QString eol()
{
	switch (host().sci(SCI_GETEOLMODE))
	{
		case SC_EOL_CRLF: return QStringLiteral("\r\n");
		case SC_EOL_CR: return QStringLiteral("\r");
		default: return QStringLiteral("\n");
	}
}

// ClearAll and AppendText of every line, in one undo action
void replaceDocument(const QStringList& lines)
{
	const QString nl = eol();
	QString all;
	for (const QString& l : lines)
		all += l + nl;
	const QByteArray utf8 = all.toUtf8();
	host().sci(SCI_BEGINUNDOACTION);
	host().sci(SCI_CLEARALL);
	host().sci(SCI_APPENDTEXT, static_cast<WPARAM>(utf8.size()), reinterpret_cast<LPARAM>(utf8.constData()));
	host().sci(SCI_ENDUNDOACTION);
}

// the lines of the selection, as upstream's sLnrStart / sLnrEnd (-1, -1: all)
std::pair<int, int> selectedLines(bool singleLineMeansAll)
{
	const auto selStart = host().sci(SCI_GETSELECTIONSTART);
	const auto selEnd = host().sci(SCI_GETSELECTIONEND);
	if (selStart == selEnd)
		return { -1, -1 };
	const int first = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(selStart)));
	int last = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(selEnd)));
	if (host().sci(SCI_GETCOLUMN, static_cast<WPARAM>(selEnd)) < 2)
		--last;
	if (singleLineMeansAll && last - first <= 0)
		return { -1, -1 };
	return { first, last };
}

bool inRange(const std::pair<int, int>& r, int line)
{
	return r.first < 0 || r.second < 0 || (line >= r.first && line <= r.second);
}

std::wstring wide(const QString& s)
{
	return nplx::widen(s.toStdString());
}

QStringList openFileNames()
{
	QStringList out;
	const NppData& d = host().data();
	for (int view : { MAIN_VIEW, SUB_VIEW })
	{
		// the hidden second view keeps a placeholder "new 1" (upstream drops a final "new 1" and counts one file less)
		auto* sci = static_cast<QWidget*>(view == MAIN_VIEW ? d._scintillaMainHandle : d._scintillaSecondHandle);
		if (!sci || !sci->isVisibleTo(static_cast<QWidget*>(d._nppHandle)))
			continue;
		const int n = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
		for (int i = 0; i < n; ++i)
			if (const LRESULT id = host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(i), view))
			{
				const QString path = QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(id)));
				if (!out.contains(path))
					out << path;
			}
	}
	return out;
}

bool g_functionSwitch = false; // Main.isFuctionSwitch: no buffer activation handling while switching files

void switchToFile(const QString& path)
{
	const std::wstring w = wide(path);
	host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str()));
}

QString currentFile()
{
	return QString::fromStdString(host().currentPath());
}

void message(const QString& text)
{
	nplx::messageBox("CADdyTools", text.toStdString());
}

// ---- ClassCADdyPunkt
struct Point
{
	QString nr;
	double e = 0.0, n = 0.0, z = 0.0;
	QString code, descr;
	int line = 0;

	QString cADdyFormat(const Settings& s) const
	{
		QString result(255, QLatin1Char(' '));
		const QString sep = s.Decimalseperator;
		overrideSubStr(result, lSetFull(nr, s.PointName_Length), s.PointName_Start - 1, s.PointName_Length);
		overrideSubStr(result, rSetFull(fmtCustom(e, sep, s.Koord_RW_E_Decimals), s.Koord_RW_E_Length), s.Koord_RW_E_Start - 1, s.Koord_RW_E_Length);
		overrideSubStr(result, rSetFull(fmtCustom(n, sep, s.Koord_HW_N_Decimals), s.Koord_HW_N_Length), s.Koord_HW_N_Start - 1, s.Koord_HW_N_Length);
		overrideSubStr(result, rSetFull(fmtCustom(z, sep, s.Koord_Elev_Decimals), s.Koord_Elev_Length), s.Koord_Elev_Start - 1, s.Koord_Elev_Length);
		overrideSubStr(result, lSetFull(code, s.Koord_Code_Length), s.Koord_Code_Start - 1, s.Koord_Code_Length);
		if (!descr.trimmed().isEmpty())
			overrideSubStr(result, lSetFull(descr, s.Koord_Descript_Length), s.Koord_Descript_Start - 1, s.Koord_Descript_Length);
		while (result.endsWith(QLatin1Char(' ')))
			result.chop(1);
		return result;
	}

	QString excelFormat() const
	{
		QString r = nr + QLatin1Char('\t') + fmtExcel(e) + QLatin1Char('\t') + fmtExcel(n) + QLatin1Char('\t') + fmtExcel(z) + QLatin1Char('\t') + code + QLatin1Char('\t');
		if (!descr.trimmed().isEmpty())
			r += descr;
		return r;
	}
};

// operator -(a, b): the coordinate differences
Point minus(const Point& a, const Point& b)
{
	Point d;
	d.nr = a.nr;
	d.e = a.e - b.e;
	d.n = a.n - b.n;
	d.z = a.z - b.z;
	return d;
}

// gonRiwi: the grid bearing in gon of the vector (dE, dN)
double gonRiwi(double dE, double dN)
{
	if (dN == 0.0)
	{
		if (dE > 0.0)
			return 100.0;
		if (dE < 0.0)
			return 300.0;
		return NaN;
	}
	if (dE == 0.0)
		return dN > 0.0 ? 0.0 : 200.0;
	double r = std::atan(dE / dN) * (200.0 / M_PI);
	if (dN < 0.0)
		r += 200.0;
	else if (dE < 0.0)
		r += 400.0;
	return r;
}

double length2D(const Point& d) { return std::sqrt(d.n * d.n + d.e * d.e); }
double distance3D(const Point& d) { return std::sqrt(d.n * d.n + d.e * d.e + d.z * d.z); }
double clination(const Point& d) { return d.z / std::sqrt(d.n * d.n + d.e * d.e) * 100.0; }

enum class Column { Pointnumber, East, North, Elev, Code };

// ---- ClassCADdyPunkte
struct PointList
{
	std::vector<Point> points;
	bool hasPoints = false;

	void clear()
	{
		points.clear();
		hasPoints = false;
	}

	void sortBy(Column c)
	{
		auto cmp = [c](const Point& a, const Point& b) {
			switch (c)
			{
				case Column::Pointnumber: return QString::localeAwareCompare(a.nr, b.nr) < 0;
				case Column::East: return a.e < b.e;
				case Column::North: return a.n < b.n;
				case Column::Elev: return a.z < b.z;
				case Column::Code: return QString::localeAwareCompare(a.code, b.code) < 0;
			}
			return false;
		};
		std::stable_sort(points.begin(), points.end(), cmp);
	}

	void readCurrent(const Settings& s)
	{
		points.clear();
		const int count = lineCount();
		for (int lc = 0; lc < count; ++lc)
		{
			const QStringList split = fields(sciLine(lc), s);
			if (split.size() < 4)
				continue;
			Point p;
			p.nr = field(split, s.PointName_Column).trimmed();
			if (s.PointName_ToUpper)
				p.nr = p.nr.toUpper();
			if (p.nr.isEmpty())
				continue;
			if (!toDouble(field(split, s.Koord_RW_E_Column), p.e) || !toDouble(field(split, s.Koord_HW_N_Column), p.n) || !toDouble(field(split, s.Koord_Elev_Column), p.z))
				continue;
			p.line = lc;
			if (split.size() >= 5)
			{
				p.code = field(split, s.Koord_Code_Column).trimmed();
				if (split.size() >= 6)
					p.descr = field(split, s.Koord_Descript_Column).trimmed();
			}
			points.push_back(p);
		}
		hasPoints = !points.empty();
	}

	void writeCADdy(const Settings& s) const
	{
		if (points.empty())
			return;
		const auto oldPos = host().sci(SCI_GETCURRENTPOS);
		const auto selStart = host().sci(SCI_GETSELECTIONSTART);
		const auto selEnd = host().sci(SCI_GETSELECTIONEND);
		QStringList lines;
		for (const Point& p : points)
			lines << p.cADdyFormat(s);
		replaceDocument(lines);
		host().sci(SCI_SETCURRENTPOS, static_cast<WPARAM>(oldPos));
		host().sci(SCI_SETSELECTION, static_cast<WPARAM>(selStart), static_cast<LPARAM>(selEnd));
	}

	void writeExcel() const
	{
		if (points.empty())
			return;
		const auto oldPos = host().sci(SCI_GETCURRENTPOS);
		QStringList lines;
		for (const Point& p : points)
			lines << p.excelFormat();
		replaceDocument(lines);
		host().sci(SCI_SETCURRENTPOS, static_cast<WPARAM>(oldPos));
		host().sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)));
	}

	bool setPointNumberToCode(QString pointnumber, const QString& newCode)
	{
		if (pointnumber.trimmed().isEmpty())
			pointnumber = QStringLiteral("*");
		if (newCode.trimmed().isEmpty())
			return false;
		const auto range = selectedLines(false);
		const bool all = pointnumber == QLatin1String("*");
		const Matcher m(pointnumber);
		bool changed = false;
		for (Point& p : points)
			if ((all || m.isMatch(p.nr)) && inRange(range, p.line))
			{
				p.code = newCode;
				changed = true;
			}
		return changed;
	}

	bool setOldCodeToNewCode(QString oldCode, const QString& newCode)
	{
		if (oldCode.trimmed().isEmpty())
			oldCode = QStringLiteral("*");
		if (newCode.trimmed().isEmpty())
			return false;
		const bool all = oldCode == QLatin1String("*");
		const Matcher m(oldCode);
		bool changed = false;
		for (Point& p : points)
			if (all || m.isMatch(p.code))
			{
				p.code = newCode;
				changed = true;
			}
		return changed;
	}

	QStringList distinctPointnumbers() const
	{
		QStringList r;
		for (const Point& p : points)
			if (!r.contains(p.nr))
				r << p.nr;
		return r;
	}

	QStringList distinctCodes() const
	{
		QStringList r;
		for (const Point& p : points)
			if (!p.code.trimmed().isEmpty() && !r.contains(p.code))
				r << p.code;
		return r;
	}

	Point* byName(const QString& name)
	{
		for (Point& p : points)
			if (p.nr == name)
				return &p;
		return nullptr;
	}

	bool rotate(const QString& rName, const QString& dName, double direction, bool rPointZTo0)
	{
		Point* r = byName(rName);
		Point* d = byName(dName);
		if (!r || !d)
			return false;
		const double tE = -r->e, tN = -r->n, tZ = rPointZTo0 ? -r->z : 0.0;
		for (Point& p : points)
		{
			p.e += tE;
			p.n += tN;
			p.z += tZ;
		}
		const double dirOld = gonRiwi(d->e - r->e, d->n - r->n);
		const double rad = -1.0 * (direction - dirOld) / 200.0 * M_PI;
		for (Point& p : points)
		{
			const double x = p.e, y = p.n;
			p.e = x * std::cos(rad) - y * std::sin(rad);
			p.n = x * std::sin(rad) + y * std::cos(rad);
		}
		return true;
	}

	bool translate(double tE, double tN, double tZ)
	{
		const auto range = selectedLines(true);
		if (std::isnan(tE))
			tE = 0.0;
		if (std::isnan(tN))
			tN = 0.0;
		if (std::isnan(tZ))
			tZ = 0.0;
		bool changed = false;
		for (Point& p : points)
			if (inRange(range, p.line))
			{
				p.e += tE;
				p.n += tN;
				p.z += tZ;
				changed = true;
			}
		return changed;
	}
};

// ---- ClassCADdyZielung, ClassCADdyStandpunkt, ClassCADdyMessdaten
struct Target
{
	QString nr;
	double d = 0.0, hz = 0.0, v = 0.0, s = 0.0;
	QString code, descr;
	int line = 0;

	QString cADdyFormat(const Settings& st) const
	{
		QString result(255, QLatin1Char(' '));
		const QString sep = st.Decimalseperator;
		overrideSubStr(result, lSetFull(nr, st.PointName_Length), st.PointName_Start - 1, st.PointName_Length);
		overrideSubStr(result, rSetFull(fmtCustom(hz, sep, st.Messd_Hz_Decimals), st.Messd_Hz_Length), st.Messd_Hz_Start - 1, st.Messd_Hz_Length);
		overrideSubStr(result, rSetFull(fmtCustom(s, sep, st.Messd_S_Decimals), st.Messd_S_Length), st.Messd_S_Start - 1, st.Messd_S_Length);
		overrideSubStr(result, rSetFull(fmtCustom(v, sep, st.Messd_V_Decimals), st.Messd_V_Length), st.Messd_V_Start - 1, st.Messd_V_Length);
		overrideSubStr(result, rSetFull(fmtCustom(d, sep, st.Messd_D_Decimals), st.Messd_D_Length), st.Messd_D_Start - 1, st.Messd_D_Length);
		overrideSubStr(result, lSetFull(code, st.Messd_Code_Length), st.Messd_Code_Start - 1, st.Messd_Code_Length);
		if (!descr.trimmed().isEmpty())
			overrideSubStr(result, lSetFull(descr, st.Messd_Descript_Length), st.Messd_Descript_Start - 1, st.Messd_Descript_Length);
		while (result.endsWith(QLatin1Char(' ')))
			result.chop(1);
		return result;
	}

	QString excelFormat() const
	{
		QString r = nr + QLatin1Char('\t') + fmtExcel(hz) + QLatin1Char('\t') + fmtExcel(s) + QLatin1Char('\t') + fmtExcel(v) + QLatin1Char('\t') + fmtExcel(d) + QLatin1Char('\t') + code + QLatin1Char('\t');
		if (!descr.trimmed().isEmpty())
			r += descr;
		return r;
	}
};

struct Station
{
	QString nr; // with its leading '-'
	double i = 0.0;
	QString code, descr;
	int line = 0;
	std::vector<Target> targets;

	QString cADdyFormat(const Settings& s) const
	{
		QString result(255, QLatin1Char(' '));
		overrideSubStr(result, lSetFull(nr, s.PointName_Length), s.PointName_Start - 1, s.PointName_Length);
		overrideSubStr(result, rSetFull(fmtCustom(i, s.Decimalseperator, s.Messd_I_Decimals), s.Messd_I_Length), s.Messd_I_Start - 1, s.Messd_I_Length);
		overrideSubStr(result, lSetFull(code, s.Messd_STPKCode_Length), s.Messd_STPKCode_Start - 1, s.Messd_STPKCode_Length);
		if (!descr.trimmed().isEmpty())
			overrideSubStr(result, lSetFull(descr, s.Messd_STPKDescript_Length), s.Messd_STPKDescript_Start - 1, s.Messd_STPKDescript_Length);
		while (result.endsWith(QLatin1Char(' ')))
			result.chop(1);
		return result;
	}

	QString excelFormat() const
	{
		QString r = nr + QStringLiteral("\t\t\t\t") + fmtExcel(i) + QLatin1Char('\t') + code + QLatin1Char('\t');
		if (!descr.trimmed().isEmpty())
			r += descr;
		return r;
	}
};

struct Measures
{
	std::vector<Station> stations;
	bool hasMeasures = false;

	void clear()
	{
		stations.clear();
		hasMeasures = false;
	}

	void readCurrent(const Settings& s)
	{
		stations.clear();
		const int count = lineCount();
		bool have = false;
		Station cur;
		for (int lc = 0; lc < count; ++lc)
		{
			const QStringList split = fields(sciLine(lc), s);
			if (split.isEmpty())
				continue;
			if (split.size() >= 3 && split.size() <= 4 && split.at(0).startsWith(QLatin1Char('-')))
			{
				if (have)
					stations.push_back(cur);
				cur = Station();
				have = true;
				cur.line = lc;
				cur.nr = field(split, s.PointName_Column).trimmed();
				if (s.PointName_ToUpper)
					cur.nr = cur.nr.toUpper();
				if (toDouble(field(split, s.Messd_I_Column), cur.i))
				{
					cur.code = field(split, s.Messd_STPKCode_Column).trimmed();
					if (split.size() == 4)
						cur.descr = field(split, s.Messd_STPKDescript_Column).trimmed();
				}
			}
			if (split.size() >= 5 && have)
			{
				Target t;
				t.nr = field(split, s.PointName_Column).trimmed();
				if (s.PointName_ToUpper)
					t.nr = t.nr.toUpper();
				if (t.nr.isEmpty())
					continue;
				if (!toDouble(field(split, s.Messd_Hz_Column), t.hz) || !toDouble(field(split, s.Messd_S_Column), t.s) || !toDouble(field(split, s.Messd_V_Column), t.v))
					continue;
				if (toDouble(field(split, s.Messd_D_Column), t.d) && split.size() >= 6)
				{
					t.code = field(split, s.Messd_Code_Column).trimmed();
					if (split.size() >= 7)
						t.descr = field(split, s.Messd_Descript_Column).trimmed();
				}
				t.line = lc;
				cur.targets.push_back(t);
			}
		}
		if (have)
			stations.push_back(cur);
		hasMeasures = !stations.empty();
	}

	void write(const QStringList& lines, bool keepSelection) const
	{
		const auto selStart = host().sci(SCI_GETSELECTIONSTART);
		const auto selEnd = host().sci(SCI_GETSELECTIONEND);
		const auto oldPos = host().sci(SCI_GETCURRENTPOS);
		replaceDocument(lines);
		if (keepSelection)
			host().sci(SCI_SETSELECTION, static_cast<WPARAM>(selStart), static_cast<LPARAM>(selEnd));
		host().sci(SCI_SETCURRENTPOS, static_cast<WPARAM>(oldPos));
	}

	void writeCADdy(const Settings& s) const
	{
		if (stations.empty())
			return;
		QStringList lines;
		for (const Station& st : stations)
		{
			lines << st.cADdyFormat(s);
			for (const Target& t : st.targets)
				lines << t.cADdyFormat(s);
		}
		write(lines, true);
	}

	// one station line per station name, with the targets of all its setups
	void writeCAPLAN(const Settings& s) const
	{
		if (stations.empty())
			return;
		QStringList order;
		QHash<QString, std::vector<size_t>> index;
		for (size_t i = 0; i < stations.size(); ++i)
		{
			if (!index.contains(stations[i].nr))
				order << stations[i].nr;
			index[stations[i].nr].push_back(i);
		}
		QStringList lines;
		for (const QString& nr : order)
		{
			const std::vector<size_t>& ids = index[nr];
			lines << stations[ids.front()].cADdyFormat(s);
			for (size_t id : ids)
				for (const Target& t : stations[id].targets)
					lines << t.cADdyFormat(s);
		}
		write(lines, false);
	}

	void writeExcel() const
	{
		if (stations.empty())
			return;
		QStringList lines;
		for (const Station& st : stations)
		{
			lines << st.excelFormat();
			for (const Target& t : st.targets)
				lines << t.excelFormat();
		}
		write(lines, false);
	}

	bool setPointNumberToCode(QString pointnumber, const QString& newCode)
	{
		if (pointnumber.trimmed().isEmpty())
			pointnumber = QStringLiteral("*");
		if (newCode.trimmed().isEmpty())
			return false;
		const bool all = pointnumber == QLatin1String("*");
		const Matcher m(pointnumber);
		const auto range = selectedLines(false);
		bool changed = false;
		for (Station& st : stations)
		{
			if ((all || m.isMatch(st.nr.mid(1))) && inRange(range, st.line))
			{
				st.code = newCode;
				changed = true;
			}
			for (Target& t : st.targets)
				if ((all || m.isMatch(t.nr)) && inRange(range, t.line))
				{
					t.code = newCode;
					changed = true;
				}
		}
		return changed;
	}

	bool setOldCodeToNewCode(QString oldCode, const QString& newCode)
	{
		if (oldCode.trimmed().isEmpty())
			oldCode = QStringLiteral("*");
		if (newCode.trimmed().isEmpty())
			return false;
		const bool all = oldCode == QLatin1String("*");
		const Matcher m(oldCode);
		bool changed = false;
		for (Station& st : stations)
		{
			if (all || m.isMatch(st.code))
			{
				st.code = newCode;
				changed = true;
			}
			for (Target& t : st.targets)
				if (all || m.isMatch(t.code))
				{
					t.code = newCode;
					changed = true;
				}
		}
		return changed;
	}

	QStringList distinctPointnumbers() const
	{
		QStringList r;
		for (const Station& st : stations)
		{
			const QString nr = st.nr.startsWith(QLatin1Char('-')) ? st.nr.mid(1) : st.nr;
			if (!r.contains(nr))
				r << nr;
			for (const Target& t : st.targets)
				if (!r.contains(t.nr))
					r << t.nr;
		}
		return r;
	}

	QStringList distinctCodes() const
	{
		QStringList r;
		for (const Station& st : stations)
		{
			if (!r.contains(st.code))
				r << st.code;
			for (const Target& t : st.targets)
				if (!r.contains(t.code))
					r << t.code;
		}
		return r;
	}

	// the instrument height of the matching stations and the reflector height of the matching targets
	bool setPointNumberToID(QString pointnumber, double value)
	{
		if (pointnumber.trimmed().isEmpty())
			pointnumber = QStringLiteral("*");
		if (std::isnan(value))
			return false;
		const bool all = pointnumber == QLatin1String("*");
		const Matcher m(pointnumber);
		bool changed = false;
		for (Station& st : stations)
		{
			if (all || m.isMatch(st.nr.mid(1)))
			{
				st.i = value;
				changed = true;
			}
			for (Target& t : st.targets)
				if (all || m.isMatch(t.nr))
				{
					t.d = value;
					changed = true;
				}
		}
		return changed;
	}
};

// ---- ClassCADdyWhatIAm
enum class Kind { Unknown = 0, Coord = 1, Measure = 2 };

Kind check(const Settings& s)
{
	if (lineCount() <= 0)
		return Kind::Unknown;
	const QStringList split = fields(sciLine(0), s);
	const QString sep = s.Decimalseperator;
	auto num = [&](int column) {
		const QString f = field(split, column);
		return f.contains(sep) || isNumeric(f);
	};
	auto hasSep = [&](int column) { return field(split, column).contains(sep); };
	auto measure = [&] { return num(s.Messd_Hz_Column) && num(s.Messd_V_Column) && num(s.Messd_S_Column) && num(s.Messd_D_Column); };
	switch (split.size())
	{
		case 3:
			return field(split, s.PointName_Column).startsWith(QLatin1Char('-')) ? Kind::Measure : Kind::Unknown;
		case 4:
			if (field(split, s.PointName_Column).startsWith(QLatin1Char('-')))
				return Kind::Measure;
			return num(s.Koord_RW_E_Column) && num(s.Koord_HW_N_Column) && num(s.Koord_Elev_Column) ? Kind::Coord : Kind::Unknown;
		case 5:
			if (num(s.Koord_RW_E_Column) && num(s.Koord_HW_N_Column) && num(s.Koord_Elev_Column) && !hasSep(s.Koord_Code_Column))
				return Kind::Coord;
			return measure() ? Kind::Measure : Kind::Unknown;
		case 6:
			if (hasSep(s.Koord_RW_E_Column) && hasSep(s.Koord_HW_N_Column) && hasSep(s.Koord_Elev_Column) && !hasSep(s.Koord_Code_Column))
				return Kind::Coord;
			return measure() && !hasSep(s.Messd_Code_Column) ? Kind::Measure : Kind::Unknown;
		case 7:
			return measure() && !hasSep(s.Messd_Code_Column) ? Kind::Measure : Kind::Unknown;
		default:
			return Kind::Unknown;
	}
}

PointList g_points;
Measures g_measures;
Kind g_kind = Kind::Unknown;

// ---- ClassTransformation (4 parameters: two translations, rotation and scale in the plane, one height shift)
struct PointPair
{
	Point src, dst;
	bool usePoint = true, useZ = true;
	double dE = NaN, dN = NaN, dZ = NaN;
};

struct Transformation
{
	std::vector<PointPair> pairs;
	PointList src, dst;
	std::vector<Point> newPoints;
	QStringList used;
	double a = 0.0, o = 0.0, X0 = 0.0, Y0 = 0.0, m = 0.0, translZ = 0.0;
	double sigmaXY = NaN, sigmaZ = NaN;

	Transformation(PointList s, PointList d)
		: src(std::move(s))
		, dst(std::move(d))
	{
		dst.sortBy(Column::Pointnumber);
		for (const Point& dp : dst.points)
			if (const Point* sp = src.byName(dp.nr))
			{
				PointPair pp;
				pp.src = *sp;
				pp.dst = dp;
				pairs.push_back(pp);
			}
		calcResiduals();
	}

	void calcResiduals()
	{
		if (pairs.size() < 2)
			return;
		double Xs = 0, Ys = 0, Zs = 0, xs = 0, ys = 0, zs = 0, nxy = 0, nz = 0;
		used.clear();
		for (const PointPair& p : pairs)
			if (p.usePoint)
			{
				used << p.src.nr.toLower();
				xs += p.src.e;
				ys += p.src.n;
				Xs += p.dst.e;
				Ys += p.dst.n;
				nxy += 1.0;
				if (p.useZ)
				{
					zs += p.src.z;
					Zs += p.dst.z;
					nz += 1.0;
				}
			}
		xs /= nxy;
		ys /= nxy;
		zs /= nz;
		Xs /= nxy;
		Ys /= nxy;
		Zs /= nz;
		translZ = Zs - zs;
		double SxYyX = 0, SxXyY = 0, Sxxyy = 0, SWxWx = 0, SWyWy = 0, SWzWz = 0;
		for (const PointPair& p : pairs)
			if (p.usePoint)
			{
				const double xr = p.src.e - xs, yr = p.src.n - ys, Xr = p.dst.e - Xs, Yr = p.dst.n - Ys;
				SxYyX += (xr * Yr) - (yr * Xr);
				SxXyY += (xr * Xr) + (yr * Yr);
				Sxxyy += (xr * xr) + (yr * yr);
			}
		a = SxXyY / Sxxyy;
		o = SxYyX / Sxxyy;
		m = std::sqrt(a * a + o * o);
		a /= m;
		o /= m;
		X0 = Xs + (o * ys) - (a * xs);
		Y0 = Ys - (a * ys) - (o * xs);
		for (PointPair& p : pairs)
		{
			if (p.usePoint)
			{
				p.dE = -X0 + (o * p.src.n) - (a * p.src.e) + p.dst.e;
				SWxWx += p.dE * p.dE;
				p.dN = -Y0 - (a * p.src.n) - (o * p.src.e) + p.dst.n;
				SWyWy += p.dN * p.dN;
				if (p.useZ)
				{
					p.dZ = -p.src.z - translZ + p.dst.z;
					SWzWz += p.dZ * p.dZ;
				}
				else
					p.dZ = NaN;
			}
			else
				p.dE = p.dN = p.dZ = NaN;
		}
		sigmaXY = nxy > 2.0 ? std::sqrt((SWxWx + SWyWy) / ((2.0 * nxy) - 4.0)) : NaN;
		sigmaZ = nz > 1.0 ? std::sqrt(SWzWz / (2.0 * (nz - 1.0))) : NaN;
	}

	void calcTransformation()
	{
		newPoints.clear();
		for (const Point& sp : src.points)
			if (!used.contains(sp.nr.toLower()))
			{
				Point t = sp;
				t.e = X0 - (o * sp.n) + (a * sp.e);
				t.n = Y0 + (a * sp.n) + (o * sp.e);
				t.z = sp.z + translZ;
				newPoints.push_back(t);
			}
	}
};

void bufferIsActivated();
// the buffer activations of makeTransform's switches, once it is done (upstream handles each one as it comes)
void bufferIsActivatedLater()
{
	nplx::post([] { bufferIsActivated(); });
}

// reads the coordinates of another open file (switching to it and back, as upstream)
PointList pointsOf(const QString& path)
{
	PointList l;
	switchToFile(path);
	l.readCurrent(g_settings);
	return l;
}

// ---- the panels
class Panel : public QWidget
{
public:
	virtual void readCuDatas() {}
	void closeMe() { host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(this)); }
};

QComboBox* editableCombo(const char* name)
{
	auto* c = new QComboBox;
	c->setObjectName(QString::fromLatin1(name));
	c->setEditable(true);
	c->setInsertPolicy(QComboBox::NoInsert);
	return c;
}

QLineEdit* lineEdit(const char* name, bool readOnly = false)
{
	auto* e = new QLineEdit;
	e->setObjectName(QString::fromLatin1(name));
	e->setReadOnly(readOnly);
	return e;
}

QPushButton* button(const char* name, const QString& text)
{
	auto* b = new QPushButton(text);
	b->setObjectName(QString::fromLatin1(name));
	return b;
}

void fill(QComboBox* c, const QStringList& items)
{
	const QString keep = c->currentText();
	c->clear();
	c->addItems(items);
	c->setEditText(keep);
}

// frmCADdyToolsSettings
class SettingsPanel : public Panel
{
public:
	SettingsPanel()
	{
		setObjectName(QStringLiteral("CADdyToolsSettings"));
		auto* tabs = new QTabWidget;
		tabs->setObjectName(QStringLiteral("tabs"));

		auto* general = new QWidget;
		auto* gl = new QVBoxLayout(general);
		auto* gbPoint = group(txt("frmSettings_Group_PointName"), { &Settings::PointName_Column, &Settings::PointName_Start, &Settings::PointName_Length, nullptr }, "PointName");
		upper = new QCheckBox(txt("frmSettings_PointName_Uppercase"));
		upper->setObjectName(QStringLiteral("PointName_ToUpper"));
		static_cast<QGridLayout*>(gbPoint->layout())->addWidget(upper, 2, 0, 1, 4);
		gl->addWidget(gbPoint);
		auto* gbSep = new QGroupBox(txt("frmSettings_Delimiter"));
		auto* sl = new QFormLayout(gbSep);
		separator = lineEdit("Decimalseperator");
		separator->setMaxLength(1);
		sl->addRow(txt("frmSettings_Delimiter"), separator);
		gl->addWidget(gbSep);
		gl->addStretch();
		tabs->addTab(general, txt("frmSettings_TAB_General"));

		auto* coord = new QWidget;
		auto* cl = new QVBoxLayout(coord);
		cl->addWidget(group(txt("frmSettings_Group_East"), { &Settings::Koord_RW_E_Column, &Settings::Koord_RW_E_Start, &Settings::Koord_RW_E_Length, &Settings::Koord_RW_E_Decimals }, "RW_E"));
		cl->addWidget(group(txt("frmSettings_Group_North"), { &Settings::Koord_HW_N_Column, &Settings::Koord_HW_N_Start, &Settings::Koord_HW_N_Length, &Settings::Koord_HW_N_Decimals }, "HW_N"));
		cl->addWidget(group(txt("frmSettings_Group_Elev"), { &Settings::Koord_Elev_Column, &Settings::Koord_Elev_Start, &Settings::Koord_Elev_Length, &Settings::Koord_Elev_Decimals }, "Elev"));
		cl->addWidget(group(txt("frmSettings_Group_C_Code"), { &Settings::Koord_Code_Column, &Settings::Koord_Code_Start, &Settings::Koord_Code_Length, nullptr }, "Code"));
		cl->addWidget(group(txt("frmSettings_Group_C_Descript"), { &Settings::Koord_Descript_Column, &Settings::Koord_Descript_Start, &Settings::Koord_Descript_Length, nullptr }, "Descript"));
		cl->addStretch();
		tabs->addTab(coord, txt("frmSettings_TAB_Coord"));

		auto* meas = new QWidget;
		auto* ml = new QVBoxLayout(meas);
		auto* gbStation = new QGroupBox(txt("frmSettings_Group_Position"));
		auto* stl = new QVBoxLayout(gbStation);
		stl->addWidget(group(txt("frmSettings_Group_P_InstrH"), { &Settings::Messd_I_Column, &Settings::Messd_I_Start, &Settings::Messd_I_Length, &Settings::Messd_I_Decimals }, "I"));
		stl->addWidget(group(txt("frmSettings_Group_P_Code"), { &Settings::Messd_STPKCode_Column, &Settings::Messd_STPKCode_Start, &Settings::Messd_STPKCode_Length, nullptr }, "STPKCode"));
		stl->addWidget(group(txt("frmSettings_Group_P_Descript"), { &Settings::Messd_STPKDescript_Column, &Settings::Messd_STPKDescript_Start, &Settings::Messd_STPKDescript_Length, nullptr }, "STPKDescript"));
		ml->addWidget(gbStation);
		auto* gbTarget = new QGroupBox(txt("frmSettings_Group_Target"));
		auto* tl = new QVBoxLayout(gbTarget);
		tl->addWidget(group(txt("frmSettings_Group_T_Direction"), { &Settings::Messd_Hz_Column, &Settings::Messd_Hz_Start, &Settings::Messd_Hz_Length, &Settings::Messd_Hz_Decimals }, "Hz"));
		tl->addWidget(group(txt("frmSettings_Group_T_Zenith"), { &Settings::Messd_V_Column, &Settings::Messd_V_Start, &Settings::Messd_V_Length, &Settings::Messd_V_Decimals }, "V"));
		tl->addWidget(group(txt("frmSettings_Group_T_Distance"), { &Settings::Messd_S_Column, &Settings::Messd_S_Start, &Settings::Messd_S_Length, &Settings::Messd_S_Decimals }, "S"));
		tl->addWidget(group(txt("frmSettings_Group_T_Reflector"), { &Settings::Messd_D_Column, &Settings::Messd_D_Start, &Settings::Messd_D_Length, &Settings::Messd_D_Decimals }, "D"));
		tl->addWidget(group(txt("frmSettings_Group_T_Code"), { &Settings::Messd_Code_Column, &Settings::Messd_Code_Start, &Settings::Messd_Code_Length, nullptr }, "MCode"));
		tl->addWidget(group(txt("frmSettings_Group_T_Descript"), { &Settings::Messd_Descript_Column, &Settings::Messd_Descript_Start, &Settings::Messd_Descript_Length, nullptr }, "MDescript"));
		ml->addWidget(gbTarget);
		ml->addStretch();
		tabs->addTab(meas, txt("frmSettings_TAB_Measure"));

		auto* apply = button("apply", txt("frmSettings_BTNOkay"));
		auto* defaults = button("setDefault", txt("frmSettings_BTNSetDefault"));
		connect(apply, &QPushButton::clicked, this, [this] { applySettings(); });
		connect(defaults, &QPushButton::clicked, this, [this] {
			if (nplx::askYesNo(txt("frmSettings_MSGBox_Reset_Title").toStdString(), txt("frmSettings_MSGBox_Reset_Message").toStdString()))
				showValues(Settings());
		});
		auto* buttons = new QHBoxLayout;
		buttons->addWidget(defaults);
		buttons->addStretch();
		buttons->addWidget(apply);
		auto* l = new QVBoxLayout(this);
		l->addWidget(tabs);
		l->addLayout(buttons);
		showValues(g_settings);
	}

	void readCuDatas() override { showValues(g_settings); }

private:
	struct Edit
	{
		QLineEdit* edit;
		int Settings::*member;
	};
	std::vector<Edit> edits;
	QCheckBox* upper = nullptr;
	QLineEdit* separator = nullptr;

	QGroupBox* group(const QString& title, std::initializer_list<int Settings::*> members, const char* name)
	{
		static const char* labels[] = { "frmSettings_Label_Column", "frmSettings_Label_Start", "frmSettings_Label_Length", "frmSettings_Label_Decimal" };
		static const char* suffixes[] = { "Column", "Start", "Length", "Decimals" };
		auto* gb = new QGroupBox(title);
		auto* grid = new QGridLayout(gb);
		int col = 0;
		for (int Settings::*m : members)
		{
			if (m)
			{
				auto* e = lineEdit((std::string(name) + "_" + suffixes[col]).c_str());
				grid->addWidget(new QLabel(txt(labels[col])), 0, col);
				grid->addWidget(e, 1, col);
				edits.push_back({ e, m });
			}
			++col;
		}
		return gb;
	}

	void showValues(const Settings& s)
	{
		for (const Edit& e : edits)
			e.edit->setText(QString::number(s.*e.member));
		upper->setChecked(s.PointName_ToUpper);
		separator->setText(s.Decimalseperator);
	}

	void applySettings()
	{
		for (const Edit& e : edits)
		{
			bool ok = false;
			const int v = e.edit->text().trimmed().toInt(&ok);
			g_settings.*e.member = ok ? v : 0; // StringToInt16 gives 0 for a bad value
		}
		g_settings.PointName_ToUpper = upper->isChecked();
		g_settings.Decimalseperator = separator->text();
		saveSettings();
	}
};

// frmChangeCode
class ChangeCodePanel : public Panel
{
public:
	ChangeCodePanel()
	{
		setObjectName(QStringLiteral("CADdyToolsChangeCode"));
		auto* tabs = new QTabWidget;
		auto* byPoint = new QWidget;
		auto* pl = new QFormLayout(byPoint);
		pointnumber = editableCombo("pointnumber");
		pointnumber->setToolTip(txt("frmChangeCode_PNR_Tooltip_Pointnumber"));
		pointCodeNew = editableCombo("pointCodeNew");
		pointSet = button("setPointCode", txt("frmChangeCode_BTN_SetCode"));
		pl->addRow(txt("frmChangeCode_PNR_Pointnmber"), pointnumber);
		pl->addRow(txt("frmChangeCode_PNR_CodeNew"), pointCodeNew);
		pl->addRow(pointSet);
		tabs->addTab(byPoint, txt("frmChangeCode_TAB_Pointnumber"));
		auto* byCode = new QWidget;
		auto* cl = new QFormLayout(byCode);
		codeOld = editableCombo("codeOld");
		codeOld->setToolTip(txt("frmChangeCode_COD_Tooltip_CodeOld"));
		codeNew = editableCombo("codeNew");
		codeSet = button("setCode", txt("frmChangeCode_BTN_SetCode"));
		cl->addRow(txt("frmChangeCode_COD_CodeOld"), codeOld);
		cl->addRow(txt("frmChangeCode_COD_CodeNew"), codeNew);
		cl->addRow(codeSet);
		tabs->addTab(byCode, txt("frmChangeCode_TAB_Code"));
		auto* l = new QVBoxLayout(this);
		l->addWidget(tabs);
		l->addStretch();
		connect(pointSet, &QPushButton::clicked, this, [this] {
			if (g_points.hasPoints)
			{
				if (g_points.setPointNumberToCode(pointnumber->currentText(), pointCodeNew->currentText()))
					g_points.writeCADdy(g_settings);
			}
			else if (g_measures.hasMeasures)
			{
				g_measures.readCurrent(g_settings);
				if (g_measures.setPointNumberToCode(pointnumber->currentText(), pointCodeNew->currentText()))
					g_measures.writeCADdy(g_settings);
			}
			readCuDatas();
		});
		connect(codeSet, &QPushButton::clicked, this, [this] {
			if (g_points.hasPoints)
			{
				if (g_points.setOldCodeToNewCode(codeOld->currentText(), codeNew->currentText()))
					g_points.writeCADdy(g_settings);
			}
			else if (g_measures.hasMeasures)
			{
				if (g_measures.setOldCodeToNewCode(codeOld->currentText(), codeNew->currentText()))
					g_measures.writeCADdy(g_settings);
			}
			readCuDatas();
		});
	}

	void readCuDatas() override
	{
		QStringList numbers, codes;
		const bool enable = g_points.hasPoints || g_measures.hasMeasures;
		if (g_points.hasPoints)
		{
			numbers = g_points.distinctPointnumbers();
			codes = g_points.distinctCodes();
		}
		else if (g_measures.hasMeasures)
		{
			numbers = g_measures.distinctPointnumbers();
			codes = g_measures.distinctCodes();
		}
		codeSet->setEnabled(enable);
		pointSet->setEnabled(enable);
		fill(pointnumber, numbers);
		fill(codeNew, codes);
		fill(codeOld, codes);
		fill(pointCodeNew, codes);
	}

private:
	QComboBox *pointnumber, *pointCodeNew, *codeOld, *codeNew;
	QPushButton *pointSet, *codeSet;
};

// frmChangeID
class ChangeIDPanel : public Panel
{
public:
	ChangeIDPanel()
	{
		setObjectName(QStringLiteral("CADdyToolsChangeID"));
		auto* tabs = new QTabWidget;
		auto* page = new QWidget;
		auto* fl = new QFormLayout(page);
		pointnumber = editableCombo("pointnumber");
		pointnumber->setToolTip(txt("frmChangeID_Tooltip_Pointnumber"));
		newId = lineEdit("newId");
		set = button("setId", txt("frmChangeID_BTN_MakeIt"));
		fl->addRow(txt("frmChangeID_TIR_Pointnumber"), pointnumber);
		fl->addRow(txt("frmChangeID_TIR_IDnew"), newId);
		fl->addRow(set);
		tabs->addTab(page, txt("frmChangeID_TAB_IR"));
		auto* l = new QVBoxLayout(this);
		l->addWidget(tabs);
		l->addStretch();
		connect(set, &QPushButton::clicked, this, [this] {
			if (!g_measures.hasMeasures)
				return;
			g_measures.readCurrent(g_settings);
			double v = NaN;
			if (toDouble(newId->text(), v) && g_measures.setPointNumberToID(pointnumber->currentText(), v))
				g_measures.writeCADdy(g_settings);
		});
	}

	void readCuDatas() override
	{
		const bool enable = g_measures.hasMeasures;
		pointnumber->setEnabled(enable);
		newId->setEnabled(enable);
		set->setEnabled(enable);
		if (enable)
			fill(pointnumber, g_measures.distinctPointnumbers());
	}

private:
	QComboBox* pointnumber;
	QLineEdit* newId;
	QPushButton* set;
};

// frmRotateCoord
class RotatePanel : public Panel
{
public:
	RotatePanel()
	{
		setObjectName(QStringLiteral("CADdyToolsRotate"));
		auto* tabs = new QTabWidget;
		auto* page = new QWidget;
		auto* fl = new QFormLayout(page);
		rotPoint = editableCombo("rotPoint");
		zTo0 = new QCheckBox(txt("frmRotateCoord_CBRotPointZTo0"));
		zTo0->setObjectName(QStringLiteral("zTo0"));
		dirPoint = editableCombo("dirPoint");
		direction = lineEdit("direction");
		direction->setToolTip(txt("frmRotateCoord_DirPointTolTip"));
		calc = button("calcRotation", txt("frmRotateCoord_BTN_MakeIt"));
		fl->addRow(txt("frmRotateCoord_RotPoint"), rotPoint);
		fl->addRow(txt("frmRotateCoord_RotPointZTo0"), zTo0);
		fl->addRow(txt("frmRotateCoord_DirPoint"), dirPoint);
		fl->addRow(txt("frmRotateCoord_Direction"), direction);
		fl->addRow(calc);
		tabs->addTab(page, txt("frmRotateCoord_TAB"));
		auto* l = new QVBoxLayout(this);
		l->addWidget(tabs);
		l->addStretch();
		connect(calc, &QPushButton::clicked, this, [this] {
			if (!g_points.hasPoints)
				return;
			double dir = 0.0;
			if (!toDouble(direction->text(), dir))
				message(txt("MSG_BOX_frmRotateCoord_notdirection"));
			else if (rotPoint->currentText() == dirPoint->currentText())
				message(txt("MSG_BOX_frmRotateCoord_identPoint"));
			else if (g_points.rotate(rotPoint->currentText(), dirPoint->currentText(), dir, zTo0->isChecked()))
				g_points.writeCADdy(g_settings);
			else
				g_points.readCurrent(g_settings);
		});
	}

	void readCuDatas() override
	{
		const bool enable = g_points.hasPoints;
		for (QWidget* w : std::initializer_list<QWidget*>{ rotPoint, dirPoint, direction, zTo0, calc })
			w->setEnabled(enable);
		if (enable)
		{
			const QStringList numbers = g_points.distinctPointnumbers();
			fill(rotPoint, numbers);
			fill(dirPoint, numbers);
			direction->setText(QStringLiteral("0.0"));
		}
	}

private:
	QComboBox *rotPoint, *dirPoint;
	QCheckBox* zTo0;
	QLineEdit* direction;
	QPushButton* calc;
};

// frmTranslateCoord
class TranslatePanel : public Panel
{
public:
	TranslatePanel()
	{
		setObjectName(QStringLiteral("CADdyToolsTranslate"));
		auto* tabs = new QTabWidget;
		auto* page = new QWidget;
		auto* fl = new QFormLayout(page);
		tE = lineEdit("translEast");
		tN = lineEdit("translNorth");
		tZ = lineEdit("translElev");
		run = button("translate", txt("frmTranslateCoord_BTN_MakeIt"));
		fl->addRow(txt("frmTranslateCoord_RW"), tE);
		fl->addRow(txt("frmTranslateCoord_HW"), tN);
		fl->addRow(txt("frmTranslateCoord_HO"), tZ);
		fl->addRow(run);
		tabs->addTab(page, txt("frmTranslateCoord_TAB"));
		auto* l = new QVBoxLayout(this);
		l->addWidget(tabs);
		l->addStretch();
		connect(run, &QPushButton::clicked, this, [this] {
			if (!g_points.hasPoints)
				return;
			double e = 0, n = 0, z = 0;
			toDouble(tE->text(), e);
			toDouble(tN->text(), n);
			toDouble(tZ->text(), z);
			if (g_points.translate(e, n, z))
				g_points.writeCADdy(g_settings);
		});
	}

	void readCuDatas() override { run->setEnabled(g_points.hasPoints); }

private:
	QLineEdit *tE, *tN, *tZ;
	QPushButton* run;
};

// frmPolarCoord
class PolarPanel : public Panel
{
public:
	PolarPanel()
	{
		setObjectName(QStringLiteral("CADdyToolsPolar"));
		auto* tabs = new QTabWidget;
		auto* page = new QWidget;
		auto* fl = new QFormLayout(page);
		start = editableCombo("startPoint");
		end = editableCombo("endPoint");
		calc = button("calculate", txt("frmPolarCoord_MakeCalc"));
		riwi = lineEdit("riwi", true);
		length = lineEdit("length", true);
		deltaH = lineEdit("deltaH", true);
		distance = lineEdit("distance", true);
		incl = lineEdit("clination", true);
		fl->addRow(txt("frmPolarCoord_Startpoint"), start);
		fl->addRow(txt("frmPolarCoord_Endpoint"), end);
		fl->addRow(calc);
		fl->addRow(txt("frmPolarCoord_Riwi"), riwi);
		fl->addRow(txt("frmPolarCoord_Length"), length);
		fl->addRow(txt("frmPolarCoord_DeltaElev"), deltaH);
		fl->addRow(txt("frmPolarCoord_Distance"), distance);
		fl->addRow(txt("frmPolarCoord_Clination"), incl);
		tabs->addTab(page, txt("frmPolarCoord_TAB"));
		auto* l = new QVBoxLayout(this);
		l->addWidget(tabs);
		l->addStretch();
		connect(calc, &QPushButton::clicked, this, [this] {
			if (!g_points.hasPoints)
				return;
			reset();
			if (start->currentText() == end->currentText())
				return;
			const Point* first = g_points.byName(start->currentText());
			const Point* second = g_points.byName(end->currentText());
			if (!first || !second)
				return;
			const Point d = minus(*second, *first);
			const QString dot = QStringLiteral(".");
			riwi->setText(fmtCustom(gonRiwi(d.e, d.n), dot, 4));
			length->setText(fmtCustom(length2D(d), dot, 3));
			deltaH->setText(fmtCustom(d.z, dot, 3));
			distance->setText(fmtCustom(distance3D(d), dot, 3));
			incl->setText(fmtCustom(clination(d), dot, 1));
		});
	}

	void readCuDatas() override
	{
		const bool enable = g_points.hasPoints;
		const QStringList numbers = enable ? g_points.distinctPointnumbers() : QStringList();
		calc->setEnabled(enable);
		start->setEnabled(enable);
		end->setEnabled(enable);
		fill(start, numbers);
		fill(end, numbers);
		reset();
	}

private:
	void reset()
	{
		for (QLineEdit* e : { riwi, length, deltaH, distance, incl })
			e->clear();
	}

	QComboBox *start, *end;
	QPushButton* calc;
	QLineEdit *riwi, *length, *deltaH, *distance, *incl;
};

QTableWidget* table(const char* name, const QStringList& headers)
{
	auto* t = new QTableWidget(0, static_cast<int>(headers.size()));
	t->setObjectName(QString::fromLatin1(name));
	t->setHorizontalHeaderLabels(headers);
	t->setEditTriggers(QAbstractItemView::NoEditTriggers);
	t->verticalHeader()->hide();
	return t;
}

QTableWidgetItem* cell(const QString& text, bool number = true)
{
	auto* it = new QTableWidgetItem(text);
	if (number)
		it->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
	return it;
}

QStringList comparableFileNames()
{
	QStringList names = openFileNames();
	if (names.size() > 1 && names.last().toLower() == QLatin1String("new 1"))
		names.removeLast();
	return names;
}

// frmCompareCoord
class ComparePanel : public Panel
{
public:
	ComparePanel()
	{
		setObjectName(QStringLiteral("CADdyToolsCompare"));
		list1 = new QComboBox;
		list1->setObjectName(QStringLiteral("epoch1"));
		list2 = new QComboBox;
		list2->setObjectName(QStringLiteral("epoch2"));
		auto* compare = button("compare", txt("frmCompareCoord_btnMakeCompare"));
		auto* swap = button("swapEpoch", txt("frmCompareCoord_btnSwapEpoch"));
		auto* close = button("close", txt("frmCompareCoord_btnClose"));
		grid = table("compareGrid", { txt("frmCompareCoord_ColPNR"), txt("frmCompareCoord_Colep1RW"), txt("frmCompareCoord_Colep1HW"), txt("frmCompareCoord_Colep1Z"),
										txt("frmCompareCoord_Colep2RW"), txt("frmCompareCoord_Colep2HW"), txt("frmCompareCoord_Colep2Z"), txt("frmCompareCoord_ColdeltaRW"),
										txt("frmCompareCoord_ColdeltaHW"), txt("frmCompareCoord_ColdeltaZ"), txt("frmCompareCoord_Coldelta2D"), txt("frmCompareCoord_Coldelta3D"),
										txt("frmCompareCoord_ColdeltaRiwi") });
		auto* top = new QGridLayout;
		top->addWidget(new QLabel(txt("frmCompareCoord_lblEpoche1")), 0, 0);
		top->addWidget(list1, 0, 1);
		top->addWidget(compare, 0, 2);
		top->addWidget(new QLabel(txt("frmCompareCoord_lblEpoche2")), 1, 0);
		top->addWidget(list2, 1, 1);
		top->addWidget(swap, 1, 2);
		top->addWidget(close, 0, 3);
		top->setColumnStretch(1, 1);
		auto* l = new QVBoxLayout(this);
		l->addLayout(top);
		l->addWidget(grid);
		connect(compare, &QPushButton::clicked, this, [this] { makeCompare(); });
		connect(swap, &QPushButton::clicked, this, [this] {
			const QString first = list1->currentText();
			list1->setCurrentText(list2->currentText());
			list2->setCurrentText(first);
			makeCompare();
		});
		connect(close, &QPushButton::clicked, this, [this] {
			grid->setRowCount(0);
			closeMe();
		});
	}

	void readCuDatas() override
	{
		list1->clear();
		list2->clear();
		const QStringList names = comparableFileNames();
		list1->addItems(names);
		list2->addItems(names);
		if (names.size() == 2)
		{
			list1->setCurrentIndex(0);
			list2->setCurrentIndex(1);
			makeCompare();
		}
	}

	void makeCompare()
	{
		const QString cur = currentFile();
		g_functionSwitch = true;
		PointList file1 = pointsOf(list1->currentText());
		PointList file2 = pointsOf(list2->currentText());
		switchToFile(cur);
		g_functionSwitch = false;
		grid->setRowCount(0);
		file1.sortBy(Column::Pointnumber);
		file2.sortBy(Column::Pointnumber);
		const QString c = QStringLiteral(",");
		for (const Point& p1 : file1.points)
		{
			const Point* p2 = file2.byName(p1.nr);
			if (!p2)
				continue;
			const Point d = minus(*p2, p1);
			const int row = grid->rowCount();
			grid->insertRow(row);
			const QString values[] = { fmtF(p1.e, c, 3), fmtF(p1.n, c, 3), fmtF(p1.z, c, 3), fmtF(p2->e, c, 3), fmtF(p2->n, c, 3), fmtF(p2->z, c, 3),
				fmtF(d.e, c, 3), fmtF(d.n, c, 3), fmtF(d.z, c, 3), fmtF(length2D(d), c, 3), fmtF(distance3D(d), c, 3), fmtF(gonRiwi(d.e, d.n), c, 4) };
			grid->setItem(row, 0, cell(p1.nr, false));
			for (int i = 0; i < 12; ++i)
				grid->setItem(row, i + 1, cell(values[i]));
		}
		grid->resizeColumnsToContents();
	}

private:
	QComboBox *list1, *list2;
	QTableWidget* grid;
};

// frmTransformCoord
class TransformPanel : public Panel
{
public:
	TransformPanel()
	{
		setObjectName(QStringLiteral("CADdyToolsTransform"));
		src = new QComboBox;
		src->setObjectName(QStringLiteral("source"));
		dst = new QComboBox;
		dst->setObjectName(QStringLiteral("destination"));
		auto* calc = button("calcTransform", txt("frmTransformCoord_btnCalcTransform"));
		make = button("makeTransform", txt("frmTransformCoord_btnMakeTransform"));
		auto* swap = button("swapSrcDest", txt("frmTransformCoord_btnChangeSrcDest"));
		auto* close = button("close", txt("frmTransformCoord_btnClose"));
		newTab = new QCheckBox(txt("frmTransformCoord_cbNewPointsNewTab"));
		newTab->setObjectName(QStringLiteral("newPointsNewTab"));
		sigmaXY = lineEdit("sigmaXY", true);
		sigmaZ = lineEdit("sigmaZ", true);
		grid = table("transformGrid", { txt("frmTransformCoord_ColPNR"), txt("frmTransformCoord_ColSrcRW"), txt("frmTransformCoord_ColSrcHW"), txt("frmTransformCoord_ColSrcZ"),
										  txt("frmTransformCoord_ColdeltaRW"), txt("frmTransformCoord_ColdeltaHW"), txt("frmTransformCoord_ColdeltaZ"), txt("frmTransformCoord_ColDstRW"),
										  txt("frmTransformCoord_ColDstHW"), txt("frmTransformCoord_ColDstZ"), txt("frmTransformCoord_ColusePoint"), txt("frmTransformCoord_ColuseZ") });
		auto* top = new QGridLayout;
		top->addWidget(new QLabel(txt("frmTransformCoord_lblSrc")), 0, 0);
		top->addWidget(src, 0, 1);
		top->addWidget(calc, 0, 2);
		top->addWidget(close, 0, 3);
		top->addWidget(new QLabel(txt("frmTransformCoord_lblDest")), 1, 0);
		top->addWidget(dst, 1, 1);
		top->addWidget(swap, 1, 2);
		top->addWidget(make, 1, 3);
		top->addWidget(new QLabel(txt("frmTransformCoord_lblSigmaXY")), 2, 0);
		top->addWidget(sigmaXY, 2, 1);
		top->addWidget(newTab, 2, 2, 1, 2);
		top->addWidget(new QLabel(txt("frmTransformCoord_lblSigmaZ")), 3, 0);
		top->addWidget(sigmaZ, 3, 1);
		top->setColumnStretch(1, 1);
		auto* l = new QVBoxLayout(this);
		l->addLayout(top);
		l->addWidget(grid);
		connect(calc, &QPushButton::clicked, this, [this] { calcTransform(); });
		connect(make, &QPushButton::clicked, this, [this] { makeTransform(); });
		connect(swap, &QPushButton::clicked, this, [this] {
			grid->setRowCount(0);
			const QString first = src->currentText();
			const QSignalBlocker b1(src), b2(dst);
			src->setCurrentText(dst->currentText());
			dst->setCurrentText(first);
			transformation.reset();
		});
		connect(close, &QPushButton::clicked, this, [this] {
			grid->setRowCount(0);
			closeMe();
		});
		connect(src, &QComboBox::currentIndexChanged, this, [this] { resetTransform(); });
		connect(grid, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* it) {
			if (!transformation || it->column() < 10 || it->row() >= static_cast<int>(transformation->pairs.size()))
				return;
			PointPair& p = transformation->pairs[static_cast<size_t>(it->row())];
			(it->column() == 10 ? p.usePoint : p.useZ) = it->checkState() == Qt::Checked;
		});
		resetTransform();
	}

	void readCuDatas() override
	{
		const QString keepSrc = src->currentText(), keepDst = dst->currentText();
		const QSignalBlocker b1(src), b2(dst);
		src->clear();
		dst->clear();
		const QStringList names = comparableFileNames();
		src->addItems(names);
		dst->addItems(names);
		if (names.size() == 2 && keepSrc.isEmpty() && keepDst.isEmpty())
		{
			src->setCurrentIndex(0);
			dst->setCurrentIndex(1);
			return;
		}
		src->setCurrentIndex(static_cast<int>(names.indexOf(keepSrc)));
		dst->setCurrentIndex(static_cast<int>(names.indexOf(keepDst)));
		if ((!keepSrc.isEmpty() && !names.contains(keepSrc)) || (!keepDst.isEmpty() && !names.contains(keepDst)))
			resetTransform();
	}

	void resetTransform()
	{
		transformation.reset();
		grid->setRowCount(0);
		sigmaXY->clear();
		sigmaZ->clear();
		setColor(sigmaXY, NaN);
		setColor(sigmaZ, NaN);
		make->setEnabled(false);
	}

private:
	static void setColor(QLineEdit* e, double sigma)
	{
		const char* color = std::isnan(sigma) ? "lightgray" : sigma < 0.1 ? "lightgreen" : "orange";
		e->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: black; }").arg(QLatin1String(color)));
	}

	void calcTransform()
	{
		if (!transformation)
		{
			const QString cur = currentFile();
			g_functionSwitch = true;
			PointList file1 = pointsOf(src->currentText());
			PointList file2 = pointsOf(dst->currentText());
			switchToFile(cur);
			g_functionSwitch = false;
			transformation = std::make_unique<Transformation>(std::move(file1), std::move(file2));
		}
		else
			transformation->calcResiduals();
		const QSignalBlocker block(grid);
		grid->setRowCount(0);
		const QString c = QStringLiteral(",");
		for (const PointPair& p : transformation->pairs)
		{
			const int row = grid->rowCount();
			grid->insertRow(row);
			grid->setItem(row, 0, cell(p.src.nr, false));
			const QString values[] = { fmtF(p.src.e, c, 3), fmtF(p.src.n, c, 3), fmtF(p.src.z, c, 3), fmtCustom(p.dE, c, 3), fmtCustom(p.dN, c, 3), fmtCustom(p.dZ, c, 3),
				fmtF(p.dst.e, c, 3), fmtF(p.dst.n, c, 3), fmtF(p.dst.z, c, 3) };
			for (int i = 0; i < 9; ++i)
				grid->setItem(row, i + 1, cell(values[i]));
			for (int col : { 10, 11 })
			{
				auto* check = new QTableWidgetItem;
				check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
				check->setCheckState((col == 10 ? p.usePoint : p.useZ) ? Qt::Checked : Qt::Unchecked);
				grid->setItem(row, col, check);
			}
		}
		grid->resizeColumnsToContents();
		sigmaXY->setText(fmtCustom(transformation->sigmaXY, c, 3));
		sigmaZ->setText(fmtCustom(transformation->sigmaZ, c, 3));
		setColor(sigmaXY, transformation->sigmaXY);
		setColor(sigmaZ, transformation->sigmaZ);
		make->setEnabled(true);
	}

	void makeTransform()
	{
		if (!transformation)
			return;
		transformation->calcTransformation();
		g_functionSwitch = true;
		PointList out;
		if (newTab->isChecked())
		{
			const QFileInfo fi(src->currentText());
			const QString suffix = fi.suffix().isEmpty() ? QString() : QStringLiteral(".") + fi.suffix();
			const QString path = fi.path() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral("_WORLD") + suffix;
			if (openFileNames().contains(path))
			{
				switchToFile(path);
				host().sci(SCI_SETSAVEPOINT);
				host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_CLOSE);
			}
			if (QFileInfo::exists(path))
				QFile::remove(path);
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
			const std::wstring w = wide(path);
			host().npp(NPPM_SAVECURRENTFILEAS, 0, reinterpret_cast<LPARAM>(w.c_str()));
			switchToFile(path);
		}
		else
		{
			switchToFile(dst->currentText());
			out.readCurrent(g_settings);
		}
		for (const Point& p : transformation->newPoints)
			out.points.push_back(p);
		out.writeCADdy(g_settings);
		g_functionSwitch = false;
		bufferIsActivatedLater();
	}

	QComboBox *src, *dst;
	QPushButton* make;
	QCheckBox* newTab;
	QLineEdit *sigmaXY, *sigmaZ;
	QTableWidget* grid;
	std::unique_ptr<Transformation> transformation;
};

// ---- the menu (Main.cs CADdyToolsMenuId)
enum MenuId
{
	Menue_Coord = 0,
	Menue_Coord_FormCADdy,
	Menue_Coord_FormExcel,
	Menue_Coord_Sort,
	Menue_Coord_SortCol1,
	Menue_Coord_SortCol2,
	Menue_Coord_SortCol3,
	Menue_Coord_SortCol4,
	Menue_Coord_SortCol5,
	Menue_Coord_Rotation,
	Menue_Coord_Translation,
	Menue_Coord_Transformation,
	Menue_Coord_Polar,
	Menue_Coord_Compare,
	Menue_Dummy_1,
	Menue_Measure,
	Menue_Measure_FormCADdy,
	Menue_Measure_FormExcel,
	Menue_Measure_FormCAPLAN,
	Menue_Measure_SetID,
	Menue_Dummy_2,
	Menue_MeasCode,
	Menue_ChangeCode,
	Menue_Dummy_3,
	Menue_Settings,
	About,
	MenuCount
};

FuncItem funcItems[MenuCount];

struct PanelSlot
{
	QPointer<Panel> widget;
	DockedWidgetData dock;
	std::string title;
};

enum PanelId { P_Settings, P_ChangeCode, P_ChangeID, P_Rotate, P_Translate, P_Polar, P_Compare, P_Transform, PanelCount };
PanelSlot g_panels[PanelCount];

void showPanel(PanelId id, int menuIndex, const char* titleKey, const std::function<Panel*()>& make)
{
	PanelSlot& s = g_panels[id];
	if (!s.widget)
	{
		s.widget = make();
		s.title = txt(titleKey).toStdString();
		s.dock = DockedWidgetData();
		s.dock.hClient = s.widget.data();
		s.dock.pszName = s.title.c_str();
		s.dock.dlgID = menuIndex;
		s.dock.uMask = DWS_DF_CONT_RIGHT;
		s.dock.pszModuleName = "CADdyTools.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&s.dock));
	}
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(s.widget.data()));
	s.widget->readCuDatas();
}

void hidePanel(PanelId id)
{
	if (g_panels[id].widget)
		g_panels[id].widget->closeMe();
}

QAction* findCommandAction(int cmdId)
{
	auto* plugins = static_cast<QMenu*>(reinterpret_cast<void*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU)));
	if (!plugins)
		return nullptr;
	std::function<QAction*(QMenu*)> search = [&](QMenu* m) -> QAction* {
		for (QAction* a : m->actions())
		{
			if (a->menu())
			{
				if (QAction* found = search(a->menu()))
					return found;
			}
			else if (!a->isSeparator() && a->data().toInt() == cmdId)
				return a;
		}
		return nullptr;
	};
	return search(plugins);
}

void enableItem(int index, bool enable)
{
	if (QAction* a = findCommandAction(funcItems[index]._cmdID))
		a->setEnabled(enable);
}

// Main.bufferIsActivated
void bufferIsActivated()
{
	if (g_functionSwitch)
		return;
	g_kind = check(g_settings);
	if (g_kind == Kind::Measure)
	{
		g_measures.readCurrent(g_settings);
		g_points.clear();
	}
	else if (g_kind == Kind::Coord)
	{
		g_points.readCurrent(g_settings);
		g_measures.clear();
	}
	else
	{
		g_points.clear();
		g_measures.clear();
	}
	const int files = static_cast<int>(openFileNames().size());
	const bool coord = g_kind == Kind::Coord, meas = g_kind == Kind::Measure;
	for (int i : { Menue_Coord_FormCADdy, Menue_Coord_FormExcel, Menue_Coord_SortCol1, Menue_Coord_SortCol2, Menue_Coord_SortCol3, Menue_Coord_SortCol4, Menue_Coord_SortCol5,
			 Menue_Coord_Rotation, Menue_Coord_Translation, Menue_Coord_Polar })
		enableItem(i, coord);
	enableItem(Menue_Coord_Transformation, coord && files == 2);
	enableItem(Menue_Coord_Compare, coord && files == 2);
	for (int i : { Menue_Measure_FormCADdy, Menue_Measure_FormExcel, Menue_Measure_FormCAPLAN, Menue_Measure_SetID })
		enableItem(i, meas);
	enableItem(Menue_ChangeCode, g_kind != Kind::Unknown);
	for (int i : { Menue_Coord, Menue_Coord_Sort, Menue_Measure, Menue_MeasCode })
		enableItem(i, false);

	if (g_panels[P_ChangeCode].widget)
	{
		if (g_kind != Kind::Unknown)
			g_panels[P_ChangeCode].widget->readCuDatas();
		else
			hidePanel(P_ChangeCode);
	}
	if (g_panels[P_ChangeID].widget)
	{
		if (meas)
			g_panels[P_ChangeID].widget->readCuDatas();
		else
			hidePanel(P_ChangeID);
	}
	if (coord)
	{
		for (PanelId id : { P_Rotate, P_Polar, P_Translate })
			if (g_panels[id].widget)
				g_panels[id].widget->readCuDatas();
		if (files != 2)
		{
			hidePanel(P_Compare);
			hidePanel(P_Transform);
		}
	}
	else
		for (PanelId id : { P_Rotate, P_Polar, P_Compare, P_Translate, P_Transform })
			hidePanel(id);
}

// ---- the commands
void dummy() {}

void withPoints(const std::function<void()>& fn)
{
	if (g_kind == Kind::Coord)
	{
		g_points.readCurrent(g_settings);
		fn();
	}
	else
		message(txt("MSGBox_ClassCADdyPunkte_NoPoints"));
}

void withMeasures(const std::function<void()>& fn)
{
	if (g_kind == Kind::Measure)
	{
		g_measures.readCurrent(g_settings);
		fn();
	}
	else
		message(txt("MSGBox_ClassCADdyMessdaten_NoMeasures"));
}

void sortBy(Column c)
{
	withPoints([c] {
		g_points.sortBy(c);
		g_points.writeCADdy(g_settings);
	});
}

void formatCADdyKoord() { withPoints([] { g_points.writeCADdy(g_settings); }); }
void formatExcelKoord() { withPoints([] { g_points.writeExcel(); }); }
void sortByNumber() { sortBy(Column::Pointnumber); }
void sortByEast() { sortBy(Column::East); }
void sortByNorth() { sortBy(Column::North); }
void sortByElev() { sortBy(Column::Elev); }
void sortByCode() { sortBy(Column::Code); }
void formatCADdyMessdaten() { withMeasures([] { g_measures.writeCADdy(g_settings); }); }
void formatExcelMessdaten() { withMeasures([] { g_measures.writeExcel(); }); }
void formatCAPLANMessdaten() { withMeasures([] { g_measures.writeCAPLAN(g_settings); }); }

void settingsDialog() { showPanel(P_Settings, Menue_Settings, "frmSettings_Title", [] { return new SettingsPanel; }); }
void changeCodeDialog() { showPanel(P_ChangeCode, Menue_ChangeCode, "frmChangeCode_Title", [] { return new ChangeCodePanel; }); }
void changeIDDialog() { showPanel(P_ChangeID, Menue_Measure_SetID, "frmChangeID_Title", [] { return new ChangeIDPanel; }); }
void rotateCoordDialog() { showPanel(P_Rotate, Menue_Coord_Rotation, "frmRotateCoord_Title", [] { return new RotatePanel; }); }
void translateCoordDialog() { showPanel(P_Translate, Menue_Coord_Translation, "frmTranslateCoord_Title", [] { return new TranslatePanel; }); }
void polarCoordDialog() { showPanel(P_Polar, Menue_Coord_Polar, "frmPolarCoord_Title", [] { return new PolarPanel; }); }
void compareCoordDialog() { showPanel(P_Compare, Menue_Coord_Compare, "frmCompareCoord_Title", [] { return new ComparePanel; }); }
void transformationCoordDialog() { showPanel(P_Transform, Menue_Coord_Transformation, "frmTransformCoord_Title", [] { return new TransformPanel; }); }

void aboutDialog()
{
	nplx::showAbout(NPLX_PORT_INFO,
		"Formats and edits CADdy coordinate and measurement text files (surveying): CADdy, Excel and CAPLAN formats, sorting, codes, "
		"instrument and reflector heights, rotation, translation, a 4-parameter transformation, polar values and comparisons.\n"
		"Copyright (C) Mario Rosenbohm. GNU General Public License v2.");
}

void setCommand(int index, const QString& name, PFUNCPLUGINCMD fn)
{
	nplx::setItemName(funcItems[index], name.toUtf8().constData());
	funcItems[index]._pFunc = fn;
}

// CommandMenuInit (the names depend on the language, known once NotePadLX is there)
void commandMenuInit()
{
	loadLanguage();
	setCommand(Menue_Coord, txt("Menue_Coord"), dummy);
	setCommand(Menue_Coord_FormCADdy, txt("Menue_Coord_FormCADdy"), formatCADdyKoord);
	setCommand(Menue_Coord_FormExcel, txt("Menue_Coord_FormExcel"), formatExcelKoord);
	setCommand(Menue_Coord_Sort, txt("Menue_Coord_Sort"), dummy);
	setCommand(Menue_Coord_SortCol1, txt("Menue_Coord_SortCol1"), sortByNumber);
	setCommand(Menue_Coord_SortCol2, txt("Menue_Coord_SortCol2"), sortByEast);
	setCommand(Menue_Coord_SortCol3, txt("Menue_Coord_SortCol3"), sortByNorth);
	setCommand(Menue_Coord_SortCol4, txt("Menue_Coord_SortCol4"), sortByElev);
	setCommand(Menue_Coord_SortCol5, txt("Menue_Coord_SortCol5"), sortByCode);
	setCommand(Menue_Coord_Rotation, txt("Menue_Coord_Rotation"), rotateCoordDialog);
	setCommand(Menue_Coord_Translation, txt("Menue_Coord_Translation"), translateCoordDialog);
	setCommand(Menue_Coord_Transformation, txt("Menue_Coord_Transformation"), transformationCoordDialog);
	setCommand(Menue_Coord_Polar, txt("Menue_Coord_Polar"), polarCoordDialog);
	setCommand(Menue_Coord_Compare, txt("Menue_Coord_Compare"), compareCoordDialog);
	setCommand(Menue_Dummy_1, QStringLiteral("----"), nullptr);
	setCommand(Menue_Measure, txt("Menue_Measure"), dummy);
	setCommand(Menue_Measure_FormCADdy, txt("Menue_Measure_FormCADdy"), formatCADdyMessdaten);
	setCommand(Menue_Measure_FormExcel, txt("Menue_Measure_FormExcel"), formatExcelMessdaten);
	setCommand(Menue_Measure_FormCAPLAN, txt("Menue_Measure_FormCAPLAN"), formatCAPLANMessdaten);
	setCommand(Menue_Measure_SetID, txt("Menue_Measure_SetID"), changeIDDialog);
	setCommand(Menue_Dummy_2, QStringLiteral("----"), nullptr);
	setCommand(Menue_MeasCode, txt("Menue_MeasCode"), dummy);
	setCommand(Menue_ChangeCode, txt("Menue_ChangeCode"), changeCodeDialog);
	setCommand(Menue_Dummy_3, QStringLiteral("----"), nullptr);
	setCommand(Menue_Settings, txt("Menue_Settings"), settingsDialog);
	setCommand(About, QStringLiteral("About ..."), aboutDialog);
}

bool g_ready = false;

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			g_ready = true;
			bufferIsActivated();
			break;
		case NPPN_BUFFERACTIVATED:
			if (g_ready)
				bufferIsActivated();
			break;
		case NPPN_SHUTDOWN:
			saveSettings();
			break;
		default: break;
	}
}
} // namespace

NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	host().setInfo(data);
	loadSettings();
	commandMenuInit();
}
NPLX_PLUGIN_EXPORT const char* getName() { return "CADdyTools"; }
NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = MenuCount;
	return funcItems;
}
NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n) { onNotify(n); }
NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }
