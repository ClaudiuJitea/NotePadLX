// JSON Tools for NotePadLX: a rewrite in C++/Qt of the JsonTools Notepad++ plugin (C#), version 8.6.0.6.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// From JsonToolsNppPlugin: Main.cs (the commands, TryParseJson and the selection remembering), Utils/Settings.cs and
// Utils/SettingsBase.cs (JsonTools/JsonTools.ini and its dialog), Utils/SelectionManager.cs, Forms/TreeViewer.cs and
// Forms/ErrorForm.cs. The JSON model, parser and formatters are in JtCore.cpp.
//
// NPLX: this is the first part of the rewrite. RemesPath queries (the query box of the tree viewer, "Get recent RemesPath
//       queries"), "Get JSON from files and APIs", "Sort arrays", JSON schema validation and generation, random JSON,
//       "Run tests" and "Regex search to JSON" are not ported yet, and their menu items are left out until they are.
//       Their settings are kept in JsonTools.ini, as upstream writes them.
// NPLX: documents are taken to be UTF-8 (the positions of the JSON nodes are UTF-8 byte offsets, as upstream).
// NPLX: pretty-printed and dumped text uses the end of line of the document (upstream: always CRLF).
// NPLX: one tree viewer panel; it shows the tree of the current file when that file has one, as upstream shows that
//       file's own panel. Its title is "Json Tree View - <file name>" (upstream: "Json Tree View for <file name>").
// NPLX: the "Key/index to clipboard" and "Path to clipboard" items of the tree's menu are submenus only (upstream:
//       clicking the item itself copies it in the key_style or path_separator style).
// NPLX: the tree node images are drawn here (upstream ships its own bitmaps); tree_view_font_size 7.8 (the default)
//       keeps the desktop's font size, other values set it.
// NPLX: the toolbar_icons setting is kept but adds no toolbar buttons (upstream's icons are not shipped).
// NPLX: JsonTools.ini uses LF line breaks.

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCollator>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollArea>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <unordered_map>

#include "JtCore.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "nplx_port_info.h"

using namespace jt;
using nplx::host;

namespace
{

const char* const PLUGIN_NAME = "JsonTools";

QWidget* mainWindow()
{
	return static_cast<QWidget*>(host().data()._nppHandle);
}

QString qs(const std::string& s)
{
	return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

std::string ss(const QString& s)
{
	return s.toUtf8().toStdString();
}

// Translator.ShowTranslatedMessageBox with OK
void showMessage(const QString& text, const QString& title, bool warning = false)
{
	nplx::messageBox(ss(title), ss(text), warning);
}

bool askYesNo(const QString& text, const QString& title)
{
	return nplx::askYesNo(ss(title), ss(text));
}

// MessageBoxButtons.OKCancel
bool askOkCancel(const QString& text, const QString& title)
{
	QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::Ok | QMessageBox::Cancel, QApplication::activeWindow());
	box.setObjectName(QStringLiteral("JsonToolsOkCancel"));
	return box.exec() == QMessageBox::Ok;
}

// ---------------------------------------------------------------------------------------------------------------
// Utils/Settings.cs, Utils/SettingsBase.cs

struct SettingDef
{
	const char* name;
	const char* category;
	const char* type;
	const char* def;
	const char* choices;
	const char* description;
};

const SettingDef SETTINGS[] = {
#include "JtSettings.inc"
};

QString dotNetTypeName(const QString& type)
{
	if (type == QLatin1String("bool"))
		return QStringLiteral("Boolean");
	if (type == QLatin1String("int"))
		return QStringLiteral("Int32");
	if (type == QLatin1String("double"))
		return QStringLiteral("Double");
	if (type == QLatin1String("float"))
		return QStringLiteral("Single");
	if (type == QLatin1String("string"))
		return QStringLiteral("String");
	return type;
}

// TypeDescriptor.GetConverter(type).ConvertFromInvariantString, then ConvertToInvariantString
bool normalizeSetting(const SettingDef& d, const QString& raw, QString* out)
{
	const QString type = QString::fromLatin1(d.type);
	const QString v = raw.trimmed();
	if (type == QLatin1String("string"))
	{
		*out = raw;
		return true;
	}
	if (type == QLatin1String("bool"))
	{
		if (v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
			*out = QStringLiteral("True");
		else if (v.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0)
			*out = QStringLiteral("False");
		else
			return false;
		return true;
	}
	if (type == QLatin1String("int"))
	{
		bool ok = false;
		const int i = v.toInt(&ok);
		if (ok)
			*out = QString::number(i);
		return ok;
	}
	if (type == QLatin1String("double") || type == QLatin1String("float"))
	{
		bool ok = false;
		const double x = QLocale::c().toDouble(v, &ok);
		if (!ok)
			return false;
		*out = type == QLatin1String("float") ? QString::number(static_cast<float>(x), 'g', 7) : QString::number(x, 'g', 15);
		return true;
	}
	const QStringList choices = QString::fromLatin1(d.choices).split(QLatin1Char(','));
	for (const QString& c : choices)
		if (c.compare(v, Qt::CaseInsensitive) == 0)
		{
			*out = c;
			return true;
		}
	bool ok = false;
	const int i = v.toInt(&ok);
	if (ok && i >= 0 && i < choices.size())
	{
		*out = choices[i];
		return true;
	}
	return false;
}

class Settings
{
public:
	Settings() { resetToDefaults(); }

	void resetToDefaults()
	{
		for (const SettingDef& d : SETTINGS)
			_values[QString::fromLatin1(d.name)] = QString::fromUtf8(d.def);
	}

	QString get(const QString& name) const { return _values.value(name); }
	void set(const QString& name, const QString& v) { _values[name] = v; }
	QString str(const char* name) const { return get(QString::fromLatin1(name)); }
	bool flag(const char* name) const { return str(name) == QLatin1String("True"); }
	int integer(const char* name) const { return str(name).toInt(); }
	double number(const char* name) const { return QLocale::c().toDouble(str(name)); }

	static QString path() { return qs(host().pluginsConfigDir()) + QStringLiteral("/JsonTools/JsonTools.ini"); }

	// ReadFromIniFile: false if the file is missing or a value could not be converted (the caller then saves)
	bool readFromIniFile()
	{
		QFile f(path());
		if (!f.open(QIODevice::ReadOnly))
			return false;
		std::map<QString, std::map<QString, QString>> loaded;
		QString section;
		for (const QString& rawLine : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
		{
			const QString line = rawLine.trimmed();
			if (line.isEmpty() || line.startsWith(QLatin1Char(';')))
				continue;
			if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
			{
				section = line.mid(1, line.size() - 2);
				continue;
			}
			const int eq = line.indexOf(QLatin1Char('='));
			if (eq > 0)
				loaded[section][line.left(eq).trimmed()] = line.mid(eq + 1);
		}
		bool allConvertedCorrectly = true;
		for (const SettingDef& d : SETTINGS)
		{
			const QString name = QString::fromLatin1(d.name);
			auto sec = loaded.find(QString::fromLatin1(d.category));
			if (sec == loaded.end())
				continue;
			auto it = sec->second.find(name);
			if (it == sec->second.end() || it->second.isEmpty())
				continue;
			QString v;
			if (normalizeSetting(d, it->second, &v))
			{
				_values[name] = v;
				continue;
			}
			allConvertedCorrectly = false;
			_values[name] = QString::fromUtf8(d.def);
			showMessage(QStringLiteral("While parsing JsonTools config file, expected setting \"%1\" to be type %2, but got an error.\n"
										"That setting was set to its default value of %3.\n"
										"The given value %4 could not be converted for an unknown reason.")
							.arg(name, dotNetTypeName(QString::fromLatin1(d.type)), _values[name], it->second),
				QStringLiteral("Unknown error while parsing JsonTools config file"), true);
		}
		return allConvertedCorrectly;
	}

	// SaveToIniFile: "; JsonTools settings file", the categories in declaration order, the keys by name, each after
	// its description as comment lines
	bool saveToIniFile() const
	{
		const QString p = path();
		QDir().mkpath(QFileInfo(p).absolutePath());
		QSaveFile f(p);
		if (!f.open(QIODevice::WriteOnly))
			return false;
		QString out = QStringLiteral("; JsonTools settings file\n");
		QStringList categories;
		for (const SettingDef& d : SETTINGS)
			if (!categories.contains(QString::fromLatin1(d.category)))
				categories << QString::fromLatin1(d.category);
		QCollator collator;
		collator.setCaseSensitivity(Qt::CaseInsensitive);
		for (const QString& cat : categories)
		{
			out += QStringLiteral("\n[%1]\n").arg(cat);
			std::vector<const SettingDef*> defs;
			for (const SettingDef& d : SETTINGS)
				if (cat == QLatin1String(d.category))
					defs.push_back(&d);
			std::stable_sort(defs.begin(), defs.end(), [&collator](const SettingDef* a, const SettingDef* b) {
				return collator.compare(QString::fromLatin1(a->name), QString::fromLatin1(b->name)) < 0;
			});
			for (const SettingDef* d : defs)
			{
				QString desc = QString::fromUtf8(d->description);
				desc.replace(QLatin1String("\r\n"), QLatin1String("\n"));
				out += QStringLiteral("; ") + desc.replace(QLatin1Char('\n'), QLatin1String("\n; ")) + QLatin1Char('\n');
				out += QStringLiteral("%1=%2\n").arg(QString::fromLatin1(d->name), get(QString::fromLatin1(d->name)));
			}
		}
		f.write(out.toUtf8());
		return f.commit();
	}

	bool operator==(const Settings& o) const { return _values == o._values; }

private:
	QHash<QString, QString> _values;
};

Settings& settings()
{
	static Settings s;
	return s;
}

bool g_settingsLoaded = false;

void ensureSettings()
{
	if (g_settingsLoaded)
		return;
	g_settingsLoaded = true;
	if (!settings().readFromIniFile())
		settings().saveToIniFile();
}

LoggerLevel loggerLevelSetting()
{
	const QString v = settings().str("logger_level");
	if (v == QLatin1String("STRICT"))
		return LoggerLevel::STRICT;
	if (v == QLatin1String("OK"))
		return LoggerLevel::OK;
	if (v == QLatin1String("JSONC"))
		return LoggerLevel::JSONC;
	if (v == QLatin1String("JSON5"))
		return LoggerLevel::JSON5;
	return LoggerLevel::NAN_INF;
}

KeyStyle keyStyleSetting()
{
	const QString v = settings().str("key_style");
	if (v == QLatin1String("JavaScript"))
		return KeyStyle::JavaScript;
	if (v == QLatin1String("Python"))
		return KeyStyle::Python;
	return KeyStyle::RemesPath;
}

PrettyPrintStyle prettyPrintStyleSetting()
{
	const QString v = settings().str("pretty_print_style");
	if (v == QLatin1String("Whitesmith"))
		return PrettyPrintStyle::Whitesmith;
	if (v == QLatin1String("PPrint"))
		return PrettyPrintStyle::PPrint;
	return PrettyPrintStyle::Google;
}

QChar g_pathSeparator = DEFAULT_PATH_SEPARATOR;

// SetPathSeparatorFromSettings
void setPathSeparatorFromSettings(const QString& oldPathSepStr = QStringLiteral("\"\\u0001\""))
{
	try
	{
		JsonParser parser;
		JNodePtr sep = parser.parse(settings().str("path_separator"));
		if (sep->type != Dtype::STR || sep->strValue.size() != 1)
			throw std::runtime_error("path_separator setting must be a JSON string containing exactly one character");
		throwIfPathSeparatorInvalid(sep->strValue[0]);
		g_pathSeparator = sep->strValue[0];
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("path_separator setting could not be changed from %1 to %2 due to the following error:\n%3")
						.arg(oldPathSepStr, settings().str("path_separator"), QString::fromUtf8(ex.what())),
			QStringLiteral("Could not change path_separator setting"), true);
		settings().set(QStringLiteral("path_separator"), oldPathSepStr);
		settings().saveToIniFile();
	}
}

// JsonParserFromSettings
JsonParser jsonParserFromSettings()
{
	return JsonParser(loggerLevelSetting(), false, false, settings().flag("remember_comments"));
}

// ---------------------------------------------------------------------------------------------------------------
// the editor

int docLength()
{
	return static_cast<int>(host().sci(SCI_GETLENGTH));
}

QString sliceOf(int start, int end)
{
	return qs(host().textRange(start, end));
}

QString documentText()
{
	return qs(host().text());
}

void setDocumentText(const QString& text)
{
	const QByteArray b = text.toUtf8();
	host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(b.constData()));
}

void goToLegalPos(int pos)
{
	const int len = docLength();
	host().sci(SCI_GOTOPOS, static_cast<WPARAM>(std::clamp(pos, 0, len)));
}

QString currentFname()
{
	return qs(host().currentPath());
}

QString fileExtension(const QString& fname)
{
	return QFileInfo(fname).suffix().toLower();
}

const QStringList FILE_EXTENSIONS_TO_AUTO_PARSE = {QStringLiteral("json"), QStringLiteral("jsonc"), QStringLiteral("jsonl"), QStringLiteral("json5")};

DocumentType documentTypeFromFileExtension(const QString& ext)
{
	if (ext == QLatin1String("json") || ext == QLatin1String("json5") || ext == QLatin1String("jsonc"))
		return DocumentType::JSON;
	if (ext == QLatin1String("jsonl"))
		return DocumentType::JSONL;
	if (ext == QLatin1String("ini"))
		return DocumentType::INI;
	return DocumentType::NONE;
}

QString documentTypeSuperTypeName(DocumentType t)
{
	switch (t)
	{
	case DocumentType::JSON:
	case DocumentType::JSONL:
		return QStringLiteral("JSON");
	case DocumentType::INI:
		return QStringLiteral("INI file");
	case DocumentType::REGEX:
		return QStringLiteral("REGEX");
	default:
		return QStringLiteral("NONE");
	}
}

QString eolOfDocument()
{
	switch (host().sci(SCI_GETEOLMODE))
	{
	case SC_EOL_CRLF:
		return QStringLiteral("\r\n");
	case SC_EOL_CR:
		return QStringLiteral("\r");
	default:
		return QStringLiteral("\n");
	}
}

void newFile()
{
	host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
}

void setLanguage(int lang)
{
	host().npp(NPPM_SETCURRENTLANGTYPE, 0, lang);
}

// Npp.SetLangJson, SetLangIni, SetLangBasedOnDocType
void setLangBasedOnDocType(bool fatalError, bool usesSelections, DocumentType t)
{
	if (docLength() >= settings().number("max_file_size_MB_slow_actions") * 1e6 || fatalError || usesSelections)
		return;
	if (t == DocumentType::JSON || t == DocumentType::JSONL)
		setLanguage(L_JSON);
	else if (t == DocumentType::INI)
		setLanguage(L_INI);
}

void copyToClipboard(const QString& text)
{
	QApplication::clipboard()->setText(text);
}

// ---------------------------------------------------------------------------------------------------------------
// Utils/SelectionManager.cs

using Range = std::pair<int, int>;

int g_indicator1 = 12;
int g_indicator2 = 13;
bool g_indicatorsMayCollide = true;
bool g_hasWarnedIndicatorsMayCollide = false;

QString startEndKey(int start, int end)
{
	return QStringLiteral("%1,%2").arg(start).arg(end);
}

const QRegularExpression& startEndRegex()
{
	static const QRegularExpression re(QStringLiteral("^\\d+,\\d+$"));
	return re;
}

bool isStartEnd(const QString& s)
{
	return startEndRegex().match(s).hasMatch();
}

Range parseStartEnd(const QString& s)
{
	const int comma = s.indexOf(QLatin1Char(','));
	return {s.left(comma).toInt(), s.mid(comma + 1).toInt()};
}

std::vector<Range> getSelectedRanges()
{
	std::vector<Range> sel;
	const int n = static_cast<int>(host().sci(SCI_GETSELECTIONS));
	for (int i = 0; i < n; ++i)
		sel.emplace_back(static_cast<int>(host().sci(SCI_GETSELECTIONNSTART, i)), static_cast<int>(host().sci(SCI_GETSELECTIONNEND, i)));
	std::stable_sort(sel.begin(), sel.end(), [](const Range& a, const Range& b) { return a.first < b.first; });
	return sel;
}

bool noTextSelected(const std::vector<Range>& sel)
{
	return sel.size() < 2 && sel[0].first == sel[0].second;
}

QStringList getRegionsWithIndicator(int ind1, int ind2)
{
	QStringList sels;
	const int len = docLength();
	int indEnd = -1;
	int ind = ind1;
	while (indEnd < len)
	{
		const int previousEnd = indEnd;
		const int indStart = static_cast<int>(host().sci(SCI_INDICATORSTART, ind, indEnd));
		indEnd = static_cast<int>(host().sci(SCI_INDICATOREND, ind, indStart));
		if (host().sci(SCI_INDICATORVALUEAT, ind, indStart) == 1)
		{
			sels << startEndKey(indStart, indEnd);
			ind = ind == ind1 ? ind2 : ind1;
		}
		if ((indEnd == 0 && indStart == 0) || indEnd <= previousEnd)
			break;
	}
	return sels;
}

Range getEnclosingRememberedSelection(int pos)
{
	int ind = g_indicator1;
	if (host().sci(SCI_INDICATORVALUEAT, g_indicator1, pos) == 0)
	{
		if (host().sci(SCI_INDICATORVALUEAT, g_indicator2, pos) == 0)
			return {-1, -1};
		ind = g_indicator2;
	}
	return {static_cast<int>(host().sci(SCI_INDICATORSTART, ind, pos)), static_cast<int>(host().sci(SCI_INDICATOREND, ind, pos))};
}

std::vector<Range> setSelectionsFromStartEnds(const QStringList& startEnds)
{
	std::vector<Range> result;
	host().sci(SCI_CLEARSELECTIONS);
	int i = 0;
	for (const QString& se : startEnds)
	{
		const Range r = parseStartEnd(se);
		result.push_back(r);
		if (i++ == 0)
		{
			host().sci(SCI_SETSELECTIONSTART, r.first);
			host().sci(SCI_SETSELECTIONEND, r.second);
		}
		else
			host().sci(SCI_ADDSELECTION, r.first, r.second);
	}
	return result;
}

QStringList keysSortedByStart(const JNode& obj)
{
	QStringList keys;
	for (const auto& kv : obj.obj)
		keys << kv.first;
	std::stable_sort(keys.begin(), keys.end(), [](const QString& a, const QString& b) { return parseStartEnd(a).first < parseStartEnd(b).first; });
	return keys;
}

bool noSelectionIsValidJson(const JNode& json, bool usesSelections, const std::vector<bool>& fatalErrors)
{
	if (!std::all_of(fatalErrors.begin(), fatalErrors.end(), [](bool b) { return b; }))
		return false;
	if (usesSelections && json.isObject())
		return std::all_of(json.obj.begin(), json.obj.end(), [](const auto& kv) { return kv.second->type == Dtype::NULL_; });
	return json.type == Dtype::NULL_;
}

int applyAndSwapIndicator(int current, int start, int length)
{
	host().sci(SCI_SETINDICATORCURRENT, current);
	host().sci(SCI_INDICATORFILLRANGE, start, length);
	return current == g_indicator1 ? g_indicator2 : g_indicator1;
}

void clearPreviouslyRememberedSelections(int len, int numSelections)
{
	if (g_indicatorsMayCollide && !g_hasWarnedIndicatorsMayCollide)
	{
		g_hasWarnedIndicatorsMayCollide = true;
		showMessage(QStringLiteral("JsonTools is using the indicators %1 and %2 to remember selections, but one or both of those may collide with another plugin.\n"
								   "If you see this message and then you notice NotePadLX or a plugin start to behave oddly, please consider creating an issue describing what happened.")
						.arg(g_indicator1)
						.arg(g_indicator2),
			QStringLiteral("Possible issue with remembering selections"), true);
	}
	host().sci(SCI_SETINDICATORCURRENT, g_indicator1);
	host().sci(SCI_INDICATORCLEARRANGE, 0, len);
	if (numSelections > 1)
	{
		host().sci(SCI_SETINDICATORCURRENT, g_indicator2);
		host().sci(SCI_INDICATORCLEARRANGE, 0, len);
		host().sci(SCI_SETINDICATORCURRENT, g_indicator1);
	}
}

void hideSelectionRememberingIndicators()
{
	for (NppHandle view : {host().data()._scintillaMainHandle, host().data()._scintillaSecondHandle})
		for (int ind : {g_indicator1, g_indicator2})
			if (view && ind >= 0)
				host().sciOn(view, SCI_INDICSETSTYLE, ind, INDIC_HIDDEN);
}

// ---------------------------------------------------------------------------------------------------------------
// JsonFileInfo

struct JsonFileInfo
{
	JNodePtr json;
	std::vector<JsonLint> lints;
	bool hasLints = false; // upstream: lints != null
	std::vector<Comment> comments;
	bool hasComments = false;
	DocumentType documentType = DocumentType::NONE;
	bool usesSelections = false;
	QString statusBarSection;
	bool hasTree = false; // upstream: tv != null
};

std::map<QString, JsonFileInfo> g_infos;
QString g_activeFname;
bool g_errorFormTriggeredParse = false;
qint64 g_lastEditedTime = std::numeric_limits<qint64>::max();
bool g_bufferFinishedOpening = true;
bool g_pluginIsEditing = false;

JsonFileInfo* infoFor(const QString& fname)
{
	auto it = g_infos.find(fname);
	return it == g_infos.end() ? nullptr : &it->second;
}

JsonFileInfo& addJsonForFile(const QString& fname, JNodePtr json)
{
	JsonFileInfo& info = g_infos[fname];
	info.json = std::move(json);
	return info;
}

bool useComments(const JsonFileInfo& info)
{
	return settings().flag("remember_comments") && !info.usesSelections && info.hasComments && !info.comments.empty();
}

void openErrorForm(const QString& fname, bool wasAutoTriggered);
void reloadErrorFormIfOpen(const QString& fname, bool suppressIfNotVisible);
void treeDocumentParsed(const JsonFileInfo& info, DocumentType t);

// SetStatusBarSection
void setStatusBarSection(ParserState state, const QString& fname, JsonFileInfo& info, DocumentType t, int lintCount)
{
	const QString jsonType = t == DocumentType::JSONL ? QStringLiteral("JSON lines") : QStringLiteral("JSON");
	if (state == ParserState::FATAL)
	{
		if (FILE_EXTENSIONS_TO_AUTO_PARSE.contains(fileExtension(fname)))
			host().setStatus(ss(QStringLiteral("%1 with fatal errors - %2 errors (Alt-P-J-E to view)").arg(jsonType).arg(lintCount)));
		return;
	}
	if (static_cast<int>(state) >= static_cast<int>(ParserState::FATAL)
		|| (!info.usesSelections && t != DocumentType::JSON && t != DocumentType::JSONL))
		return;
	QString desc;
	switch (state)
	{
	case ParserState::STRICT:
		desc = jsonType;
		break;
	case ParserState::OK:
		desc = jsonType + QStringLiteral(" (w/ control chars in strings)");
		break;
	case ParserState::NAN_INF:
		desc = jsonType + QStringLiteral(" (w/ NaN and/or Infinity)");
		break;
	case ParserState::JSONC:
		desc = jsonType + QStringLiteral(" with comments");
		break;
	case ParserState::JSON5:
		desc = t == DocumentType::JSONL ? QStringLiteral("JSON5 lines") : QStringLiteral("JSON5");
		break;
	default:
		desc = QStringLiteral("Non-compliant ") + jsonType;
		break;
	}
	info.statusBarSection = lintCount == 0 ? desc : QStringLiteral("%1 - %2 errors (Alt-P-J-E to view)").arg(desc).arg(lintCount);
	host().setStatus(ss(info.statusBarSection));
}

// HandleJsonParserError
QString handleJsonParserError(const QString& text, std::vector<bool>& fatalErrors, std::vector<JsonLint>& lints, const JsonParser& parser,
	const std::exception& ex)
{
	fatalErrors.push_back(true);
	JsonLint l;
	l.lintType = JsonLintType::FATAL_UNSPECIFIED_ERROR;
	if (parser.ii >= text.size())
	{
		l.curChar = QChar(0);
		l.pos = static_cast<int>(text.size());
	}
	else
	{
		l.pos = parser.ii;
		l.curChar = text[parser.ii];
	}
	l.param1 = QString::fromUtf8(ex.what());
	lints.push_back(l);
	return l.param1;
}

struct ParseResult
{
	ParserState state = ParserState::FATAL;
	JNodePtr json;
	bool usesSelections = false;
	DocumentType documentType = DocumentType::NONE;
};

// TryParseJson
ParseResult tryParseJson(DocumentType documentType = DocumentType::JSON, bool wasAutotriggered = false, bool preferPreviousDocumentType = false,
	bool isRecursion = false, bool ignoreSelections = false)
{
	const int len = docLength();
	JsonParser jsonParser = jsonParserFromSettings();
	const QString fname = currentFname();
	g_activeFname = fname;
	std::vector<Range> selRanges = getSelectedRanges();
	QStringList oldSelections;
	const Range firstSel = selRanges[0];
	const int firstSelLen = firstSel.second - firstSel.first;
	const bool oneSelRange = selRanges.size() == 1;
	bool noSelection = (oneSelRange && firstSelLen == 0) || ignoreSelections;
	bool stopUsingSelections = false;
	const double sizeThreshold = settings().number("max_file_size_MB_slow_actions") * 1e6;
	bool hasOldSelections = false;
	DocumentType previouslyChosenDocType = DocumentType::NONE;
	if (JsonFileInfo* info = infoFor(fname))
	{
		previouslyChosenDocType = info->documentType;
		if (info->usesSelections)
		{
			oldSelections = getRegionsWithIndicator(g_indicator1, g_indicator2);
			hasOldSelections = !oldSelections.isEmpty();
		}
	}
	if (noSelection)
	{
		if (hasOldSelections)
		{
			selRanges = setSelectionsFromStartEnds(oldSelections);
			noSelection = selRanges.size() == 1 && selRanges[0].second - selRanges[0].first == 0;
		}
	}
	else if (oneSelRange && firstSelLen == len)
		noSelection = true;

	JNodePtr json = JNode::null();
	std::vector<JsonLint> lints;
	bool hasLints = true;
	std::vector<Comment> comments;
	bool hasComments = false;
	std::vector<bool> fatalErrors;
	QString errorMessage;
	bool hasErrorMessage = false;
	if (noSelection)
	{
		if (wasAutotriggered && len > sizeThreshold)
			return {ParserState::OK, nullptr, false, DocumentType::NONE};
		stopUsingSelections = true;
		const QString text = documentText();
		if (documentType == DocumentType::NONE || preferPreviousDocumentType)
		{
			const DocumentType fromExtension = documentTypeFromFileExtension(fileExtension(fname));
			if (fromExtension != DocumentType::NONE)
				documentType = fromExtension;
			if (previouslyChosenDocType != DocumentType::NONE)
				documentType = previouslyChosenDocType;
		}
		if (documentType == DocumentType::INI)
		{
			IniFileParser iniParser;
			try
			{
				json = iniParser.parse(text);
			}
			catch (const IniParserException& ex)
			{
				errorMessage = ex.toString();
				hasErrorMessage = true;
				lints.push_back(ex.toJsonLint());
			}
			catch (const std::exception& ex)
			{
				errorMessage = QString::fromUtf8(ex.what());
				hasErrorMessage = true;
			}
			fatalErrors.push_back(hasErrorMessage);
			comments = iniParser.comments;
			hasComments = true;
		}
		else
		{
			try
			{
				json = documentType == DocumentType::JSONL ? jsonParser.parseJsonLines(text) : jsonParser.parse(text);
				lints = jsonParser.lint;
				fatalErrors.push_back(jsonParser.fatal());
				if (auto fe = jsonParser.fatalError())
				{
					errorMessage = fe->toString();
					hasErrorMessage = true;
				}
			}
			catch (const std::exception& ex)
			{
				lints = jsonParser.lint;
				errorMessage = handleJsonParserError(text, fatalErrors, lints, jsonParser, ex);
				hasErrorMessage = true;
			}
			if (settings().flag("remember_comments"))
			{
				comments = jsonParser.comments;
				hasComments = true;
			}
		}
	}
	else
	{
		const int previouslySelectedIndicator = static_cast<int>(host().sci(SCI_GETINDICATORCURRENT));
		int currentIndicator = g_indicator1;
		clearPreviouslyRememberedSelections(len, static_cast<int>(selRanges.size()));
		json = JNode::object();
		int combinedLength = 0;
		for (const Range& r : selRanges)
			combinedLength += r.second - r.first;
		if (wasAutotriggered && combinedLength > sizeThreshold)
			return {ParserState::OK, nullptr, false, DocumentType::NONE};
		stopUsingSelections = false;
		for (const Range& r : selRanges)
		{
			const QString selText = sliceOf(r.first, r.second);
			JNodePtr sub;
			try
			{
				sub = jsonParser.parse(selText);
				lints.insert(lints.end(), jsonParser.lint.begin(), jsonParser.lint.end());
				fatalErrors.push_back(jsonParser.fatal());
				if (jsonParser.fatal() && !hasErrorMessage)
					if (auto fe = jsonParser.fatalError())
					{
						errorMessage = fe->toString();
						hasErrorMessage = true;
					}
			}
			catch (const std::exception& ex)
			{
				sub = JNode::null();
				errorMessage = handleJsonParserError(selText, fatalErrors, lints, jsonParser, ex);
				hasErrorMessage = true;
			}
			currentIndicator = applyAndSwapIndicator(currentIndicator, r.first, r.second - r.first);
			json->set(startEndKey(r.first, r.second), sub);
		}
		host().sci(SCI_SETINDICATORCURRENT, previouslySelectedIndicator);
	}
	if (!isRecursion && oneSelRange && noSelectionIsValidJson(*json, !noSelection, fatalErrors))
	{
		setSelectionsFromStartEnds(oldSelections);
		return tryParseJson(documentType, wasAutotriggered, preferPreviousDocumentType, true);
	}
	const int lintCount = hasLints ? static_cast<int>(lints.size()) : 0;
	JsonFileInfo& info = addJsonForFile(fname, json);
	const bool fatal = hasErrorMessage;
	info.documentType = fatal ? DocumentType::NONE : documentType;
	if (stopUsingSelections)
		info.usesSelections = false;
	else
		info.usesSelections |= !noSelection;
	info.lints = lints;
	info.hasLints = hasLints;
	const ParserState stateToSet = fatal ? ParserState::FATAL : jsonParser.state();
	setStatusBarSection(stateToSet, fname, info, documentType, lintCount);
	info.comments = comments;
	info.hasComments = hasComments;
	if (lintCount > 0 && settings().flag("offer_to_show_lint") && !wasAutotriggered)
	{
		if (askYesNo(QStringLiteral("There were %1 syntax errors in the document. Would you like to see them?\n"
									"(You can turn off these prompts in the settings (offer_to_show_lint setting))")
						 .arg(lintCount),
				QStringLiteral("View syntax errors in document?")))
			openErrorForm(fname, true);
	}
	if (lintCount == 0)
		reloadErrorFormIfOpen(fname, false);
	if (fatal)
	{
		if (lintCount > 0 && noSelection && !wasAutotriggered)
			goToLegalPos(lints[lintCount - 1].pos);
		if (!g_errorFormTriggeredParse)
			showMessage(QStringLiteral("Could not parse the document because of error\n%1").arg(errorMessage),
				QStringLiteral("Error while trying to parse %1").arg(documentTypeSuperTypeName(documentType)), true);
	}
	if (JsonFileInfo* i = infoFor(fname); i && i->hasTree)
		treeDocumentParsed(*i, documentType);
	return {stateToSet, json, infoFor(fname)->usesSelections, documentType};
}

// ---------------------------------------------------------------------------------------------------------------
// Main.cs: reformatting

using Formatter = std::function<QString(JNode&)>;

QString prettyPrintFromSettings(JNode& json)
{
	const bool tab = settings().flag("tab_indent_pretty_print");
	const int indent = tab ? 1 : settings().integer("indent_pretty_print");
	return json.prettyPrintAndChangePositions(indent, settings().flag("sort_keys"), prettyPrintStyleSetting(), INT_MAX,
		tab ? QLatin1Char('\t') : QLatin1Char(' '));
}

// ReformatFileWithJson
void reformatFileWithJson(JNodePtr json, const Formatter& formatter, bool usesSelections)
{
	const int len = docLength();
	setNewLine(eolOfDocument());
	host().sci(SCI_BEGINUNDOACTION);
	const QString fname = currentFname();
	if (usesSelections && json->isObject())
	{
		int delta = 0;
		g_pluginIsEditing = true;
		const int previouslySelectedIndicator = static_cast<int>(host().sci(SCI_GETINDICATORCURRENT));
		const QStringList keys = keysSortedByStart(*json);
		clearPreviouslyRememberedSelections(len, static_cast<int>(keys.size()));
		int currentIndicator = g_indicator1;
		std::vector<std::pair<QString, JNodePtr>> renamed;
		for (const QString& key : keys)
		{
			const Range se = parseStartEnd(key);
			JNodePtr child = json->get(key);
			const QByteArray printed = formatter(*child).toUtf8();
			const int newStart = se.first + delta;
			const int newCount = static_cast<int>(printed.size());
			host().sci(SCI_DELETERANGE, newStart, se.second - se.first);
			host().sci(SCI_INSERTTEXT, newStart, reinterpret_cast<LPARAM>(printed.constData()));
			currentIndicator = applyAndSwapIndicator(currentIndicator, newStart, newCount);
			const int newEnd = newStart + newCount;
			delta = newEnd - se.second;
			renamed.emplace_back(startEndKey(newStart, newEnd), child);
		}
		g_pluginIsEditing = false;
		// RenameAll
		json->obj.clear();
		for (auto& kv : renamed)
			json->set(kv.first, kv.second);
		QStringList newKeys;
		for (const auto& kv : json->obj)
			newKeys << kv.first;
		setSelectionsFromStartEnds(newKeys);
		host().sci(SCI_SETINDICATORCURRENT, previouslySelectedIndicator);
	}
	else if (JsonFileInfo* info = infoFor(fname); info && info->documentType == DocumentType::INI && json->isObject())
	{
		QString iniText;
		try
		{
			iniText = json->toIniFile(info->comments);
		}
		catch (const std::exception& ex)
		{
			host().sci(SCI_ENDUNDOACTION);
			showMessage(QStringLiteral("Error while reformatting INI file:\n%1").arg(QString::fromUtf8(ex.what())),
				QStringLiteral("Error while reformatting INI file"), true);
			return;
		}
		setDocumentText(iniText);
	}
	else
	{
		try
		{
			setDocumentText(formatter(*json));
		}
		catch (const std::exception& ex)
		{
			showMessage(QStringLiteral("While attempting to reformat the file's JSON, got a programmatic error (likely due to a mistake in the source code):\n%1")
							.arg(QString::fromUtf8(ex.what())),
				QStringLiteral("Programmatic error while reformatting JSON"), true);
		}
	}
	JsonFileInfo& info = addJsonForFile(fname, json);
	if (!usesSelections)
		host().sci(SCI_SCROLLCARET);
	host().sci(SCI_ENDUNDOACTION);
	g_lastEditedTime = std::numeric_limits<qint64>::max();
	if (!usesSelections)
		setLangBasedOnDocType(false, false, info.documentType);
}

void prettyPrintJsonInNewFile(JNodePtr json)
{
	newFile();
	g_activeFname = currentFname();
	reformatFileWithJson(std::move(json), prettyPrintFromSettings, false);
}

// PrettyPrintJson
void prettyPrintJson()
{
	ParseResult r = tryParseJson(DocumentType::JSON, false, true);
	JsonFileInfo* info = infoFor(g_activeFname);
	if (r.state == ParserState::FATAL || !r.json || !info)
		return;
	const bool isJsonLines = info->documentType == DocumentType::JSONL;
	const QString ask = settings().str("ask_before_pretty_printing_json_lines");
	if (isJsonLines
		&& (ask == QLatin1String("DONT_DO_DONT_ASK")
			|| (ask == QLatin1String("ASK_BEFORE_DOING")
				&& !askYesNo(QStringLiteral("Pretty-printing a JSON Lines document will generally lead to it no longer being a valid JSON Lines document. Pretty-print anyway?"),
					QStringLiteral("Pretty-print JSON Lines document?")))))
		return;
	const bool tab = settings().flag("tab_indent_pretty_print");
	const int indent = tab ? 1 : settings().integer("indent_pretty_print");
	Formatter formatter = prettyPrintFromSettings;
	if (useComments(*info))
	{
		std::vector<Comment>* comments = &info->comments;
		formatter = [comments, indent, tab](JNode& j) {
			return j.prettyPrintWithCommentsAndChangePositions(*comments, indent, settings().flag("sort_keys"), tab ? QLatin1Char('\t') : QLatin1Char(' '),
				prettyPrintStyleSetting());
		};
	}
	if (isJsonLines)
		info->documentType = DocumentType::JSON;
	reformatFileWithJson(r.json, formatter, r.usesSelections);
}

// CompressJson
void compressJson()
{
	ParseResult r = tryParseJson(DocumentType::JSON, false, true);
	JsonFileInfo* info = infoFor(g_activeFname);
	if (r.state == ParserState::FATAL || !r.json || !info)
		return;
	Formatter formatter;
	const bool sortKeys = settings().flag("sort_keys");
	if (useComments(*info))
	{
		std::vector<Comment>* comments = &info->comments;
		formatter = [comments, sortKeys](JNode& j) { return j.toStringWithCommentsAndChangePositions(*comments, sortKeys); };
	}
	else if (settings().flag("minimal_whitespace_compression"))
		formatter = [sortKeys](JNode& j) { return j.toStringAndChangePositions(sortKeys, QStringLiteral(":"), QStringLiteral(",")); };
	else
		formatter = [sortKeys](JNode& j) { return j.toStringAndChangePositions(sortKeys); };
	reformatFileWithJson(r.json, formatter, r.usesSelections);
}

// CheckJsonSyntaxNow
void checkJsonSyntaxNow()
{
	const QString fname = currentFname();
	tryParseJson(fileExtension(fname) == QLatin1String("jsonl") ? DocumentType::JSONL : DocumentType::JSON);
	if (!settings().flag("offer_to_show_lint"))
		reloadErrorFormIfOpen(fname, true);
}

// PathToPosition
QString pathToPosition(KeyStyle style, QChar separator, int pos)
{
	const QString fname = currentFname();
	JNodePtr json;
	bool usesSelections = false;
	if (JsonFileInfo* info = infoFor(fname))
	{
		json = info->json;
		usesSelections = info->usesSelections;
	}
	if (!json)
	{
		ParseResult r = tryParseJson(DocumentType::JSON, false, true);
		if (r.state == ParserState::FATAL || !r.json)
			return {};
		json = r.json;
		usesSelections = r.usesSelections;
	}
	try
	{
		if (usesSelections)
		{
			const Range se = getEnclosingRememberedSelection(pos);
			if (se.first < 0)
				return {};
			JsonParser parser = jsonParserFromSettings();
			JNodePtr selJson = parser.parse(sliceOf(se.first, se.second));
			if (parser.fatal())
				return {};
			return formatKey(startEndKey(se.first, se.second), style, separator) + selJson->pathToPosition(pos - se.first, style, separator);
		}
		return json->pathToPosition(pos, style, separator);
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("While attempting to format the path to the current position, the following error occurred:\n%1").arg(QString::fromUtf8(ex.what())),
			QStringLiteral("Error while formatting path to current position"), true);
		return {};
	}
}

// CopyPathToCurrentPosition
void copyPathToCurrentPosition()
{
	const int pos = static_cast<int>(host().sci(SCI_GETCURRENTPOS));
	const QString result = pathToPosition(keyStyleSetting(), g_pathSeparator, pos);
	if (result.isEmpty())
	{
		showMessage(QStringLiteral("Did not find a node at position %1 of this file").arg(pos), QStringLiteral("Could not find a node at this position"), true);
		return;
	}
	copyToClipboard(result);
}

// SelectEveryValidJson
void selectEveryValidJson()
{
	const int utf8Len = docLength();
	std::vector<Range> selections = getSelectedRanges();
	if (noTextSelected(selections))
		selections = {{0, utf8Len}};
	JsonParser checker(LoggerLevel::NAN_INF);
	QStringList startEnds;
	const QString startChars = settings().str("try_parse_start_chars");
	for (const Range& r : selections)
	{
		const QString text = sliceOf(r.first, r.second);
		int ii = 0;
		const int len = static_cast<int>(text.size());
		int utf8Pos = r.first;
		while (ii < len)
		{
			const QChar c = text[ii];
			if (startChars.contains(c))
			{
				const int startUtf8Pos = utf8Pos;
				const int startII = ii;
				checker.reset();
				checker.ii = startII;
				try
				{
					checker.parseSomething(text, 0);
				}
				catch (...)
				{
				}
				ii = checker.ii;
				utf8Pos += checker.utf8Pos() - startII;
				if (!checker.exitedEarly())
					startEnds << startEndKey(startUtf8Pos, std::min(utf8Pos, utf8Len));
			}
			else
			{
				utf8Pos += 1 + extraUtf8Bytes(c);
				ii++;
			}
		}
	}
	if (startEnds.isEmpty())
		showMessage(QStringLiteral("No valid JSON elements starting with chars %1 were found in the document").arg(startChars),
			QStringLiteral("No valid JSON elements found"), true);
	else
		setSelectionsFromStartEnds(startEnds);
	tryParseJson(DocumentType::JSON, false);
}

// DumpSelectedTextAsJsonString
void dumpSelectedTextAsJsonString()
{
	const std::vector<Range> selections = getSelectedRanges();
	if (noTextSelected(selections))
	{
		prettyPrintJsonInNewFile(JNode::string(documentText()));
		return;
	}
	QStringList parts;
	for (const Range& r : selections)
		parts << JNode::string(sliceOf(r.first, r.second))->toString();
	newFile();
	const QString eol = eolOfDocument();
	setDocumentText(parts.join(eol) + eol);
	setLangBasedOnDocType(false, false, DocumentType::JSON);
}

// TryGetSelectedJsonStringValue
bool tryGetSelectedJsonStringValue(JsonParser& parser, QString* out, int start = -1, int end = -1)
{
	const QString text = start < 0 || end < 0 ? documentText() : sliceOf(start, end);
	try
	{
		JNodePtr node = parser.parse(text);
		if (node->type == Dtype::STR)
		{
			*out = node->strValue;
			return true;
		}
	}
	catch (...)
	{
	}
	showMessage(QStringLiteral("Selected text is not a JSON string"), QStringLiteral("Failed to parse selected text as JSON"), true);
	return false;
}

// DumpSelectedJsonStringsAsText
void dumpSelectedJsonStringsAsText()
{
	const std::vector<Range> selections = getSelectedRanges();
	JsonParser parser = jsonParserFromSettings();
	const QString eol = eolOfDocument();
	QString sb;
	if (noTextSelected(selections))
	{
		QString v;
		if (!tryGetSelectedJsonStringValue(parser, &v))
			return;
		sb += v;
	}
	else
		for (const Range& r : selections)
		{
			QString v;
			if (!tryGetSelectedJsonStringValue(parser, &v, r.first, r.second))
				return;
			sb += v + eol;
		}
	newFile();
	setDocumentText(sb);
}

// DumpYaml
void dumpYamlCommand()
{
	if (!askOkCancel(QStringLiteral("This feature has known bugs that may result in invalid YAML being emitted. Run the tests to see examples. Use it anyway?"),
			QStringLiteral("JSON to YAML feature has some bugs")))
		return;
	ParseResult r = tryParseJson(DocumentType::JSON, false, true);
	if (r.state == ParserState::FATAL || !r.json)
		return;
	newFile();
	QString yaml;
	try
	{
		yaml = dumpYaml(*r.json, 4);
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("Could not convert the JSON to YAML because of error\n%1").arg(QString::fromUtf8(ex.what())),
			QStringLiteral("Error while trying to convert JSON to YAML"), true);
		return;
	}
	setDocumentText(yaml);
	host().sci(SCI_SCROLLCARET);
	setLanguage(L_YAML);
}

// DumpJsonLines
void dumpJsonLines()
{
	ParseResult r = tryParseJson(DocumentType::JSON, false, true);
	if (r.state == ParserState::FATAL || !r.json)
		return;
	if (!r.json->isArray())
	{
		showMessage(QStringLiteral("Only JSON arrays can be converted to JSON Lines format."), QStringLiteral("Only arrays can be converted to JSON Lines"), true);
		return;
	}
	newFile();
	g_activeFname = currentFname();
	const bool sortKeys = settings().flag("sort_keys");
	const bool minimal = settings().flag("minimal_whitespace_compression");
	reformatFileWithJson(
		r.json,
		[sortKeys, minimal](JNode& j) {
			return minimal ? j.toJsonLines(sortKeys, QStringLiteral(":"), QStringLiteral(",")) : j.toJsonLines(sortKeys);
		},
		r.usesSelections);
}

// EndOfJNodeAtPos
int endOfJNodeAtPos(int startUtf8Pos, int end)
{
	const QString slice = sliceOf(startUtf8Pos, end);
	JsonParser parser(LoggerLevel::JSON5);
	try
	{
		parser.parseSomething(slice, 0);
	}
	catch (...)
	{
		return startUtf8Pos;
	}
	return startUtf8Pos + parser.utf8Pos();
}

// SelectAllChildren
void selectAllChildren(std::vector<int> positions, bool isJsonLines)
{
	const int len = docLength();
	std::sort(positions.begin(), positions.end());
	positions.erase(std::unique(positions.begin(), positions.end()), positions.end());
	if (positions.empty())
		return;
	const int minPos = positions[0];
	if (!isJsonLines && minPos == 0)
	{
		showMessage(QStringLiteral("Cannot select all children because one or more of the children does not correspond to a JSON node in the document"),
			QStringLiteral("Can't select all children"), true);
		return;
	}
	const QString slice = sliceOf(minPos, len);
	JsonParser parser(LoggerLevel::JSON5);
	int utf8ExtraBytes = 0;
	size_t positionsIdx = 0;
	int nextStartPos = 0;
	QStringList selections;
	int ii = 0;
	while (ii < slice.size())
	{
		if (ii + utf8ExtraBytes == nextStartPos)
		{
			parser.reset();
			parser.ii = ii;
			try
			{
				parser.parseSomething(slice, 0);
				const int selStart = minPos + nextStartPos;
				selections << startEndKey(selStart, selStart + parser.utf8Pos() - ii);
			}
			catch (...)
			{
			}
			const int before = ii;
			ii = parser.ii;
			utf8ExtraBytes += parser.utf8Pos() - ii;
			if (ii <= before && parser.utf8Pos() <= before)
				ii = before + 1; // NPLX: a guard against an endless loop where nothing could be parsed
			positionsIdx++;
			if (positionsIdx == positions.size())
				break;
			nextStartPos = positions[positionsIdx] - minPos;
		}
		else
		{
			utf8ExtraBytes += extraUtf8Bytes(slice[ii]);
			ii++;
		}
	}
	setSelectionsFromStartEnds(selections);
}

// ---------------------------------------------------------------------------------------------------------------
// styling (FormStyle.ApplyStyle with use_npp_styling)

void applyStyle(QWidget* w)
{
	if (!settings().flag("use_npp_styling"))
	{
		w->setPalette(QPalette());
		return;
	}
	auto color = [](long bgr) { return QColor(bgr & 0xff, (bgr >> 8) & 0xff, (bgr >> 16) & 0xff); };
	const QColor back = color(static_cast<long>(host().sci(SCI_STYLEGETBACK, STYLE_DEFAULT)));
	const QColor fore = color(static_cast<long>(host().sci(SCI_STYLEGETFORE, STYLE_DEFAULT)));
	QPalette p = w->palette();
	p.setColor(QPalette::Base, back);
	p.setColor(QPalette::Window, back);
	p.setColor(QPalette::Text, fore);
	p.setColor(QPalette::WindowText, fore);
	p.setColor(QPalette::AlternateBase, back.lighter(108));
	w->setPalette(p);
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/ErrorForm.cs

constexpr int LINT_MAX_ROW_COUNT = 5000;

class ErrorForm : public QWidget
{
public:
	ErrorForm()
	{
		setObjectName(QStringLiteral("JsonToolsErrorForm"));
		setWindowTitle(QStringLiteral("Syntax errors in JSON"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		grid = new QTableWidget(0, 3, this);
		grid->setObjectName(QStringLiteral("ErrorGrid"));
		grid->setHorizontalHeaderLabels({QStringLiteral("Severity"), QStringLiteral("Description"), QStringLiteral("Position")});
		grid->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
		grid->verticalHeader()->hide();
		grid->setSelectionBehavior(QAbstractItemView::SelectRows);
		grid->setSelectionMode(QAbstractItemView::SingleSelection);
		grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
		grid->setContextMenuPolicy(Qt::CustomContextMenu);
		grid->installEventFilter(this);
		layout->addWidget(grid);
		connect(grid, &QTableWidget::currentCellChanged, this, [this](int row, int, int, int) {
			if (!repopulating)
				goToRow(row);
		});
		connect(grid, &QTableWidget::cellClicked, this, [this](int row, int) { goToRow(row); });
		connect(grid, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
			QMenu menu(this);
			menu.setObjectName(QStringLiteral("errorGridRightClickStrip"));
			QAction* refresh = menu.addAction(QStringLiteral("Refresh with current errors"));
			refresh->setObjectName(QStringLiteral("refreshMenuItem"));
			QAction* exportJson = menu.addAction(QStringLiteral("Export to JSON"));
			exportJson->setObjectName(QStringLiteral("exportToJsonMenuItem"));
			QAction* chosen = menu.exec(grid->viewport()->mapToGlobal(p));
			if (chosen == refresh)
				refreshWithContentsOfCurrentFile();
			else if (chosen == exportJson)
				exportLintsToJson();
		});
		applyStyle(this);
	}

	void reload(const QString& fname_, const std::vector<JsonLint>& lints_)
	{
		repopulating = true;
		fname = fname_;
		lints = lints_;
		grid->setRowCount(0);
		const int lintCount = static_cast<int>(lints.size());
		int interval = 1;
		auto addRow = [this](const QString& sev, const QString& desc, int pos) {
			const int row = grid->rowCount();
			grid->insertRow(row);
			grid->setItem(row, 0, new QTableWidgetItem(sev));
			grid->setItem(row, 1, new QTableWidgetItem(desc));
			auto* p = new QTableWidgetItem();
			if (pos >= 0)
				p->setData(Qt::DisplayRole, pos);
			grid->setItem(row, 2, p);
		};
		if (LINT_MAX_ROW_COUNT < lintCount)
		{
			interval = lintCount / LINT_MAX_ROW_COUNT;
			addRow(QString(), QStringLiteral("Showing approximately %1 of %2 rows").arg(LINT_MAX_ROW_COUNT).arg(lintCount), -1);
		}
		int ii = 0;
		int cycler = 0;
		while (ii < lintCount)
		{
			const JsonLint& l = lints[ii];
			addRow(parserStateName(l.severity()), l.message(), l.pos);
			if (interval == 1)
				ii++;
			else
			{
				ii += (cycler % (2 * interval)) + 1;
				cycler++;
			}
		}
		repopulating = false;
	}

	QString fname;
	std::vector<JsonLint> lints;
	QTableWidget* grid = nullptr;

protected:
	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (o == grid && e->type() == QEvent::KeyPress)
		{
			auto* ke = static_cast<QKeyEvent*>(e);
			if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
			{
				refreshWithContentsOfCurrentFile();
				return true;
			}
			if (ke->key() == Qt::Key_Escape)
			{
				host().sci(SCI_GRABFOCUS);
				return true;
			}
			const QString t = ke->text();
			if (t.size() == 1 && t[0].unicode() >= ' ' && t[0].unicode() <= 126 && !(ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier)))
			{
				// SearchForErrorStartingWithChar: the next description that starts with this char (letters either case)
				const int sel = grid->currentRow();
				const QChar c = t[0];
				auto matches = [this, c](int row) {
					QTableWidgetItem* it = grid->item(row, 1);
					if (!it || it->text().isEmpty())
						return false;
					const QChar d = it->text()[0];
					return d == c || (c.isUpper() && c.isLetter() && d == c.toLower());
				};
				for (int pass = 0; pass < 2; ++pass)
					for (int r = pass == 0 ? sel + 1 : 0; r < (pass == 0 ? grid->rowCount() : sel); ++r)
						if (matches(r))
						{
							grid->setCurrentCell(r, 1);
							return true;
						}
				return true;
			}
		}
		return QWidget::eventFilter(o, e);
	}

private:
	void goToRow(int row)
	{
		QTableWidgetItem* it = row >= 0 ? grid->item(row, 2) : nullptr;
		if (!it || !it->data(Qt::DisplayRole).isValid())
			return;
		goToLegalPos(it->data(Qt::DisplayRole).toInt());
	}

	// RefreshWithContentsOfCurrentFile
	void refreshWithContentsOfCurrentFile()
	{
		g_errorFormTriggeredParse = true;
		const QString previous = settings().str("offer_to_show_lint");
		settings().set(QStringLiteral("offer_to_show_lint"), QStringLiteral("False"));
		tryParseJson(DocumentType::JSON, false, true);
		if (JsonFileInfo* info = infoFor(g_activeFname); info && info->hasLints)
			reload(g_activeFname, info->lints);
		settings().set(QStringLiteral("offer_to_show_lint"), previous);
		g_errorFormTriggeredParse = false;
	}

	// ExportLintsToJsonMenuItem_Click
	void exportLintsToJson()
	{
		if (lints.empty())
		{
			showMessage(QStringLiteral("No JSON syntax errors (at or below %1 level) for %2").arg(settings().str("logger_level"), fname),
				QStringLiteral("No JSON syntax errors for this file"));
			return;
		}
		JNodePtr arr = JNode::array();
		for (const JsonLint& l : lints)
			arr->arr.push_back(l.toJson());
		prettyPrintJsonInNewFile(arr);
	}

	bool repopulating = false;
};

QPointer<ErrorForm> g_errorForm;
DockedWidgetData g_errorDock;

void showErrorDock(bool show)
{
	if (g_errorForm)
		host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_errorForm.data()));
}

// OpenErrorForm
void openErrorForm(const QString& fname, bool wasAutoTriggered)
{
	JsonFileInfo* info = infoFor(fname);
	const bool wasVisible = g_errorForm && g_errorForm->isVisible();
	if ((!info || !info->hasLints || info->lints.empty()) && !wasAutoTriggered)
	{
		showMessage(QStringLiteral("No JSON syntax errors (at or below %1 level) for %2").arg(settings().str("logger_level"), fname),
			QStringLiteral("No JSON syntax errors for this file"));
		return;
	}
	if (wasVisible && !wasAutoTriggered)
	{
		showErrorDock(false);
		return;
	}
	if (!g_errorForm)
	{
		g_errorForm = new ErrorForm();
		g_errorDock = DockedWidgetData();
		g_errorDock.hClient = g_errorForm.data();
		g_errorDock.pszName = "Syntax errors in JSON";
		g_errorDock.dlgID = 0;
		g_errorDock.uMask = DWS_DF_CONT_BOTTOM;
		g_errorDock.pszModuleName = "JsonTools.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_errorDock));
	}
	g_errorForm->reload(fname, info ? info->lints : std::vector<JsonLint>());
	showErrorDock(true);
}

void reloadErrorFormIfOpen(const QString& fname, bool suppressIfNotVisible)
{
	if (!g_errorForm || (suppressIfNotVisible && !g_errorForm->isVisible()))
		return;
	JsonFileInfo* info = infoFor(fname);
	if (!info || !info->hasLints)
		return;
	g_errorForm->reload(fname, info->lints);
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/TreeViewer.cs

constexpr int MAX_TREENODE_JSON_LENGTH = 1024;
constexpr int ROLE_KEY = Qt::UserRole;      // the object key (TreeNode.Name); empty for array members
constexpr int ROLE_INDEX = Qt::UserRole + 1; // the array index, -1 for object members and the root

QString jsonStringCappedLength(const JNode& node)
{
	const QString s = node.toString(true, QStringLiteral(": "), QStringLiteral(", "), MAX_TREENODE_JSON_LENGTH + 1);
	if (s.size() > MAX_TREENODE_JSON_LENGTH)
		return s.left(MAX_TREENODE_JSON_LENGTH) + QStringLiteral("...");
	return s;
}

QString textForTreeNode(const QString& key, const JNode& node)
{
	const QString escapedKey = strToString(key, false);
	if (node.isArray())
		return node.arr.empty() ? escapedKey + QStringLiteral(" : []") : QStringLiteral("%1 : [%2]").arg(escapedKey).arg(node.arr.size());
	if (node.isObject())
		return node.obj.empty() ? escapedKey + QStringLiteral(" : {}") : QStringLiteral("%1 : {%2}").arg(escapedKey).arg(node.obj.size());
	return escapedKey + QStringLiteral(" : ") + jsonStringCappedLength(node);
}

// TypeIconList: 0 array, 1 bool, 2 date, 3 float, 4 int, 5 object, 6 string, 7 everything else
QIcon typeIcon(const JNode& node)
{
	static std::map<int, QIcon> cache;
	int kind = 7;
	switch (node.type)
	{
	case Dtype::ARR:
		kind = 0;
		break;
	case Dtype::BOOL:
		kind = 1;
		break;
	case Dtype::FLOAT:
		kind = 3;
		break;
	case Dtype::INT:
		kind = 4;
		break;
	case Dtype::OBJ:
		kind = 5;
		break;
	case Dtype::STR:
		kind = 6;
		break;
	default:
		break;
	}
	auto it = cache.find(kind);
	if (it != cache.end())
		return it->second;
	static const char* const glyphs[] = {"[]", "tf", "", "1.", "1", "{}", "\"\"", "?"};
	static const QColor colors[] = {QColor(0x2e, 0x7d, 0x32), QColor(0x6a, 0x1b, 0x9a), QColor(), QColor(0x15, 0x65, 0xc0), QColor(0x00, 0x83, 0x8f),
		QColor(0xc6, 0x28, 0x28), QColor(0xef, 0x6c, 0x00), QColor(0x61, 0x61, 0x61)};
	QPixmap pm(16, 16);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(colors[kind]);
	p.drawRoundedRect(QRectF(0.5, 0.5, 15, 15), 3, 3);
	QFont f = p.font();
	f.setPixelSize(10);
	f.setBold(true);
	p.setFont(f);
	p.setPen(Qt::white);
	p.drawText(QRect(0, 0, 16, 16), Qt::AlignCenter, QString::fromLatin1(glyphs[kind]));
	p.end();
	return cache[kind] = QIcon(pm);
}

class TreeViewer;
QPointer<TreeViewer> g_tree;
DockedWidgetData g_treeDock;
QByteArray g_treeAddInfo;
int g_treeCmdIndex = 0;

void setTreeMenuCheck(bool checked);

class TreeViewer : public QWidget
{
public:
	TreeViewer()
	{
		setObjectName(QStringLiteral("JsonToolsTreeViewer"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		auto* top = new QHBoxLayout();
		refreshButton = new QPushButton(QStringLiteral("Refresh"), this);
		refreshButton->setObjectName(QStringLiteral("RefreshButton"));
		documentTypeComboBox = new QComboBox(this);
		documentTypeComboBox->setObjectName(QStringLiteral("DocumentTypeComboBox"));
		documentTypeComboBox->addItems({QStringLiteral("JSON mode"), QStringLiteral("JSON lines mode"), QStringLiteral("INI mode")});
		top->addWidget(refreshButton);
		top->addWidget(documentTypeComboBox, 1);
		layout->addLayout(top);
		tree = new QTreeWidget(this);
		tree->setObjectName(QStringLiteral("Tree"));
		tree->setHeaderHidden(true);
		tree->setContextMenuPolicy(Qt::CustomContextMenu);
		tree->installEventFilter(this);
		layout->addWidget(tree, 1);
		currentPathBox = new QLineEdit(this);
		currentPathBox->setObjectName(QStringLiteral("CurrentPathBox"));
		currentPathBox->setReadOnly(true);
		layout->addWidget(currentPathBox);
		connect(refreshButton, &QPushButton::clicked, this, [this] { refresh(); });
		connect(documentTypeComboBox, &QComboBox::currentIndexChanged, this, [this](int) { documentTypeChanged(); });
		connect(tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
			if (isExpandingAllSubtrees)
				return;
			populateChildrenIfNeeded(item);
		});
		connect(tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item, QTreeWidgetItem*) { nodeSelection(item); });
		connect(tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) { nodeSelection(item); });
		connect(tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) { showNodeMenu(p); });
		applyStyles();
	}

	void applyStyles()
	{
		applyStyle(this);
		// ChangeTreeViewFont
		const double size = settings().number("tree_view_font_size");
		QFont f = QApplication::font();
		if (std::abs(size - 7.8) > 1e-6 && size > 0)
			f.setPointSizeF(size);
		tree->setFont(f);
	}

	void display(const QString& fname_, JNodePtr json_, DocumentType t)
	{
		fname = fname_;
		json = std::move(json_);
		setDocumentTypeComboBoxIndex(t);
		g_treeAddInfo = QFileInfo(fname).fileName().toUtf8();
		g_treeDock.pszAddInfo = g_treeAddInfo.constData();
		jsonTreePopulate();
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(this));
		host().npp(NPPM_DMMUPDATEDISPINFO, 0, reinterpret_cast<LPARAM>(this));
	}

	void setJson(JNodePtr j, DocumentType t)
	{
		json = std::move(j);
		setDocumentTypeComboBoxIndex(t);
		jsonTreePopulate();
	}

	// SetDocumentTypeComboBoxIndex
	void setDocumentTypeComboBoxIndex(DocumentType t)
	{
		indexChangeWasAutomatic = true;
		documentTypeComboBox->setCurrentIndex(t == DocumentType::JSONL ? 1 : t == DocumentType::INI ? 2 : 0);
		indexChangeWasAutomatic = false;
	}

	DocumentType documentTypeFromComboBox() const
	{
		switch (documentTypeComboBox->currentIndex())
		{
		case 1:
			return DocumentType::JSONL;
		case 2:
			return DocumentType::INI;
		default:
			return DocumentType::JSON;
		}
	}

	// JsonTreePopulate
	void jsonTreePopulate()
	{
		tree->clear();
		nodes.clear();
		currentPathBox->clear();
		if (!json)
		{
			showMessage(QStringLiteral("Cannot populate the JSON tree because no JSON is stored."), QStringLiteral("Can't populate JSON tree"), true);
			return;
		}
		auto* root = new QTreeWidgetItem();
		root->setData(0, ROLE_INDEX, -1);
		if (json->isIterable())
		{
			root->setText(0, textForTreeNode(QStringLiteral("JSON"), *json));
			if (json->length() > 0)
				root->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
		}
		else if (json->type == Dtype::STR && json->strValue.size() > MAX_TREENODE_JSON_LENGTH)
			root->setText(0, strToString(json->strValue.left(MAX_TREENODE_JSON_LENGTH), true).left(MAX_TREENODE_JSON_LENGTH) + QStringLiteral("..."));
		else
			root->setText(0, jsonStringCappedLength(*json));
		if (settings().flag("tree_node_images"))
			root->setIcon(0, typeIcon(*json));
		tree->addTopLevelItem(root);
		nodes[root] = json;
	}

	QString fname;
	JNodePtr json;
	QTreeWidget* tree = nullptr;
	QLineEdit* currentPathBox = nullptr;
	QComboBox* documentTypeComboBox = nullptr;
	QPushButton* refreshButton = nullptr;
	bool shouldRefresh = false;

	bool usesSelections() const
	{
		const JsonFileInfo* info = infoFor(fname);
		return info && info->usesSelections;
	}

	JNodePtr nodeOf(QTreeWidgetItem* item) const
	{
		auto it = nodes.find(item);
		return it == nodes.end() ? nullptr : it->second;
	}

	// PathToTreeNode
	QString pathToTreeNode(QTreeWidgetItem* item, KeyStyle style, QChar separator = DEFAULT_PATH_SEPARATOR)
	{
		QStringList path;
		for (; item && item->parent(); item = item->parent())
			path.prepend(keyOfTreeNode(item, style, separator));
		return path.join(QString());
	}

	// KeyOfTreeNode
	QString keyOfTreeNode(QTreeWidgetItem* item, KeyStyle style, QChar separator = DEFAULT_PATH_SEPARATOR)
	{
		const int idx = item->data(0, ROLE_INDEX).toInt();
		if (idx >= 0)
			return formatIndex(idx, separator);
		const QString name = item->data(0, ROLE_KEY).toString();
		try
		{
			return formatKey(name, style, separator);
		}
		catch (const std::exception& ex)
		{
			showMessage(QStringLiteral("While attempting to format key %1 using style %2, the following error occurred:\n%3")
							.arg(name, settings().str("key_style"), QString::fromUtf8(ex.what())),
				QStringLiteral("Error while formatting key of tree node"), true);
			return {};
		}
	}

	// SelectTreeNodeJson
	void selectTreeNodeJson(QTreeWidgetItem* item)
	{
		if (currentFname() != fname)
			return;
		const int len = docLength();
		const Range sel = parentSelectionStartEnd(item);
		int start = 0, end = 0;
		if (JNodePtr j = nodeOf(item))
		{
			start = sel.first + j->position;
			end = endOfJNodeAtPos(start, sel.second < 0 ? len : sel.second);
		}
		if (start == end)
			showMessage(QStringLiteral("The selected tree node does not appear to correspond to a JSON element in the document."),
				QStringLiteral("Couldn't select associated JSON"), true);
		else
		{
			host().sci(SCI_CLEARSELECTIONS);
			host().sci(SCI_SETSELECTION, start, end);
			host().sci(SCI_GRABFOCUS);
		}
	}

	// SelectTreeNodeJsonChildren
	void selectTreeNodeJsonChildren(QTreeWidgetItem* item)
	{
		JsonFileInfo* info = infoFor(fname);
		if (currentFname() != fname || !info)
			return;
		if (info->usesSelections && !item->parent() && json && json->isObject())
		{
			QStringList keys;
			for (const auto& kv : json->obj)
				keys << kv.first;
			setSelectionsFromStartEnds(keys);
			return;
		}
		JNodePtr j = nodeOf(item);
		if (!j)
		{
			showMessage(QStringLiteral("The selected tree node does not appear to correspond to a JSON element in the document."),
				QStringLiteral("Couldn't select children of JSON"), true);
			return;
		}
		const int selStart = parentSelectionStartEnd(item).first;
		std::vector<int> positions;
		if (j->isArray())
			for (const JNodePtr& c : j->arr)
				positions.push_back(selStart + c->position);
		else if (j->isObject())
			for (const auto& kv : j->obj)
				positions.push_back(selStart + kv.second->position);
		else
		{
			showMessage(QStringLiteral("The selected JSON is not an object or array, and thus has no children."),
				QStringLiteral("Can only select children of object or array"), true);
			return;
		}
		selectAllChildren(positions, info->documentType == DocumentType::JSONL);
	}

	// RefreshButton_Click
	void refresh()
	{
		shouldRefresh = false;
		const QString cur = currentFname();
		ParseResult r = tryParseJson(documentTypeFromComboBox());
		if (!r.json)
			return;
		transferToNewFile(cur);
		json = r.json;
		jsonTreePopulate();
	}

protected:
	void showEvent(QShowEvent* e) override
	{
		QWidget::showEvent(e);
		setTreeMenuCheck(true);
	}

	void hideEvent(QHideEvent* e) override
	{
		QWidget::hideEvent(e);
		setTreeMenuCheck(false);
	}

	bool eventFilter(QObject* o, QEvent* e) override
	{
		// TreeViewer_KeyUp: Enter on a node selects its JSON, Escape goes back to the editor
		if (o == tree && e->type() == QEvent::KeyPress)
		{
			auto* ke = static_cast<QKeyEvent*>(e);
			if (ke->key() == Qt::Key_Escape)
			{
				host().sci(SCI_GRABFOCUS);
				return true;
			}
			if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) && tree->currentItem())
			{
				selectTreeNodeJson(tree->currentItem());
				return true;
			}
		}
		return QWidget::eventFilter(o, e);
	}

private:
	// JsonTreePopulateHelper_DirectChildren
	void populateDirectChildren(QTreeWidgetItem* parent, const JNodePtr& j)
	{
		const int maxFull = std::max(1, settings().integer("max_json_length_full_tree"));
		int interval = j->length() / maxFull;
		if (interval < 1)
			interval = 1;
		const bool images = settings().flag("tree_node_images");
		auto addChild = [&](const QString& keyText, const QString& name, int index, const JNodePtr& child) {
			auto* item = new QTreeWidgetItem(parent);
			item->setText(0, textForTreeNode(keyText, *child));
			item->setData(0, ROLE_KEY, name);
			item->setData(0, ROLE_INDEX, index);
			if (child->isIterable() && child->length() > 0)
				item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
			if (images)
				item->setIcon(0, typeIcon(*child));
			nodes[item] = child;
		};
		if (j->isArray())
		{
			for (int i = 0; i < static_cast<int>(j->arr.size()); i += interval)
				addChild(QString::number(i), QString(), i, j->arr[i]);
		}
		else if (j->isObject())
		{
			QStringList keys;
			for (const auto& kv : j->obj)
				keys << kv.first;
			// SortRootKeysIfUsesSelections
			if (!parent->parent() && usesSelections() && std::all_of(keys.begin(), keys.end(), isStartEnd))
				keys = keysSortedByStart(*j);
			int count = 0;
			for (const QString& k : keys)
			{
				if (count++ % interval != 0)
					continue;
				addChild(k, k, -1, j->get(k));
			}
		}
	}

	void populateChildrenIfNeeded(QTreeWidgetItem* item)
	{
		if (item->childCount() > 0)
			return;
		if (JNodePtr j = nodeOf(item); j && j->isIterable())
			populateDirectChildren(item, j);
		item->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicatorWhenChildless);
	}

	// JsonTreePopulate_FullRecursive
	void populateFullRecursive(QTreeWidgetItem* item)
	{
		populateChildrenIfNeeded(item);
		for (int i = 0; i < item->childCount(); ++i)
			populateFullRecursive(item->child(i));
	}

	// ParentSelectionStartEnd: the remembered selection the node is in, (0, -1) without selections
	Range parentSelectionStartEnd(QTreeWidgetItem* item) const
	{
		if (!usesSelections())
			return {0, -1};
		static const QRegularExpression re(QStringLiteral("^\\d+,\\d+(?= : )"));
		for (; item && item->parent(); item = item->parent())
		{
			const QRegularExpressionMatch m = re.match(item->text(0));
			if (m.hasMatch())
				return parseStartEnd(m.captured(0));
		}
		return {0, -1};
	}

	int nodePosInJsonDoc(QTreeWidgetItem* item) const
	{
		JNodePtr j = nodeOf(item);
		return (j ? j->position : 0) + parentSelectionStartEnd(item).first;
	}

	// Tree_NodeSelection
	void nodeSelection(QTreeWidgetItem* item)
	{
		if (!item || isExpandingAllSubtrees || currentFname() != fname)
			return;
		host().sci(SCI_GOTOPOS, nodePosInJsonDoc(item));
		currentPathBox->setText(pathToTreeNode(item, keyStyleSetting()));
	}

	// Tree_NodeMouseClick with the right button: NodeRightClickMenu
	void showNodeMenu(const QPoint& p)
	{
		QTreeWidgetItem* item = tree->itemAt(p);
		if (!item)
			return;
		JNodePtr j = nodeOf(item);
		QMenu menu(this);
		menu.setObjectName(QStringLiteral("NodeRightClickMenu"));
		QAction* copyValue = menu.addAction(QStringLiteral("Value to clipboard"));
		copyValue->setObjectName(QStringLiteral("CopyValueMenuItem"));
		connect(copyValue, &QAction::triggered, this, [j] {
			if (j && !j->isIterable())
				copyToClipboard(j->toString());
		});
		auto addStyles = [this, item](QMenu* sub, bool path) {
			const std::pair<const char*, KeyStyle> styles[] = {
				{"JavaScript style", KeyStyle::JavaScript}, {"Python style", KeyStyle::Python}, {"RemesPath style", KeyStyle::RemesPath}};
			for (const auto& s : styles)
			{
				QAction* a = sub->addAction(QString::fromLatin1(s.first));
				const KeyStyle style = s.second;
				connect(a, &QAction::triggered, this, [this, item, style, path] {
					copyToClipboard(path ? pathToTreeNode(item, style) : keyOfTreeNode(item, style));
				});
			}
			QAction* a = sub->addAction(QStringLiteral("Use path_separator setting (%1)").arg(settings().str("path_separator")));
			connect(a, &QAction::triggered, this, [this, item, path] {
				if (g_pathSeparator == DEFAULT_PATH_SEPARATOR && !hasWarnedNoPathSeparator)
				{
					showMessage(QStringLiteral("You chose \"Key/index to clipboard\" with the \"Use path_separator setting\" option, but your path_separator is still the default %1. The %2 style is being used instead.")
									.arg(settings().str("path_separator"), settings().str("key_style")),
						QStringLiteral("path_separator setting not configured"), true);
					hasWarnedNoPathSeparator = true;
				}
				copyToClipboard(path ? pathToTreeNode(item, keyStyleSetting(), g_pathSeparator) : keyOfTreeNode(item, keyStyleSetting(), g_pathSeparator));
			});
		};
		QMenu* keyMenu = menu.addMenu(QStringLiteral("Key/index to clipboard"));
		keyMenu->setObjectName(QStringLiteral("CopyKeyItem"));
		addStyles(keyMenu, false);
		QMenu* pathMenu = menu.addMenu(QStringLiteral("Path to clipboard"));
		pathMenu->setObjectName(QStringLiteral("CopyPathItem"));
		addStyles(pathMenu, true);
		QAction* toggle = menu.addAction(QStringLiteral("Expand/collapse all subtrees"));
		toggle->setObjectName(QStringLiteral("ToggleSubtreesItem"));
		connect(toggle, &QAction::triggered, this, [this, item, j] {
			if (!j || !j->isIterable() || j->length() == 0)
				return;
			if (item->isExpanded())
			{
				item->setExpanded(false);
				return;
			}
			isExpandingAllSubtrees = true;
			tree->setUpdatesEnabled(false);
			populateFullRecursive(item);
			tree->expandRecursively(tree->indexFromItem(item));
			tree->setUpdatesEnabled(true);
			isExpandingAllSubtrees = false;
		});
		QAction* selectThis = menu.addAction(QStringLiteral("Select this"));
		selectThis->setObjectName(QStringLiteral("SelectThisItem"));
		connect(selectThis, &QAction::triggered, this, [this, item] { selectTreeNodeJson(item); });
		if (j && j->isIterable())
		{
			QAction* selectChildren = menu.addAction(QStringLiteral("Select all children"));
			selectChildren->setObjectName(QStringLiteral("SelectAllChildrenItem"));
			connect(selectChildren, &QAction::triggered, this, [this, item] { selectTreeNodeJsonChildren(item); });
		}
		QAction* makeVisible = menu.addAction(QStringLiteral("Make this visible"));
		makeVisible->setObjectName(QStringLiteral("MakeThisVisibleItem"));
		connect(makeVisible, &QAction::triggered, this, [this, item] {
			const int pos = nodePosInJsonDoc(item);
			const int line = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, pos));
			host().sci(SCI_ENSUREVISIBLE, line);
			host().sci(SCI_GOTOPOS, pos);
		});
		menu.exec(tree->viewport()->mapToGlobal(p));
	}

	// DocumentTypeComboBox_SelectedIndexChanged
	void documentTypeChanged()
	{
		if (indexChangeWasAutomatic)
			return;
		const DocumentType newType = documentTypeFromComboBox();
		const JsonFileInfo* info = infoFor(fname);
		if (info && info->documentType == newType)
			return;
		ParseResult r = tryParseJson(newType);
		transferToNewFile(currentFname());
		json = r.json;
		jsonTreePopulate();
	}

	// TransferToNewFile
	void transferToNewFile(const QString& newFname)
	{
		if (newFname == fname)
			return;
		if (JsonFileInfo* old = infoFor(fname))
			old->hasTree = false;
		fname = newFname;
		if (JsonFileInfo* info = infoFor(newFname))
			info->hasTree = true;
		g_treeAddInfo = QFileInfo(fname).fileName().toUtf8();
		g_treeDock.pszAddInfo = g_treeAddInfo.constData();
		host().npp(NPPM_DMMUPDATEDISPINFO, 0, reinterpret_cast<LPARAM>(this));
	}

	std::unordered_map<QTreeWidgetItem*, JNodePtr> nodes;
	bool isExpandingAllSubtrees = false;
	bool indexChangeWasAutomatic = false;
	bool hasWarnedNoPathSeparator = false;
};

// TryParseJson: the open tree of the file gets the new JSON
void treeDocumentParsed(const JsonFileInfo& info, DocumentType t)
{
	if (g_tree && g_tree->fname == g_activeFname)
		g_tree->setJson(info.json, t);
}

bool treeVisible()
{
	return g_tree && g_tree->isVisible();
}

void hideTree()
{
	if (g_tree)
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_tree.data()));
}

void ensureTree()
{
	if (g_tree)
		return;
	g_tree = new TreeViewer();
	g_treeDock = DockedWidgetData();
	g_treeDock.hClient = g_tree.data();
	g_treeDock.pszName = "Json Tree View";
	g_treeDock.dlgID = g_treeCmdIndex;
	g_treeDock.uMask = DWS_DF_CONT_RIGHT | DWS_ADDINFO;
	g_treeDock.pszAddInfo = g_treeAddInfo.constData();
	g_treeDock.pszModuleName = "JsonTools.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_treeDock));
}

// OpenJsonTree
void openJsonTree(DocumentType documentType = DocumentType::JSON)
{
	const QString fname = currentFname();
	JsonFileInfo* info = infoFor(fname);
	if (info && info->hasTree && g_tree)
	{
		const bool wasVisible = treeVisible() && g_tree->fname == fname;
		hideTree();
		info->hasTree = false;
		if (wasVisible)
			return;
	}
	ParseResult r = tryParseJson(documentType);
	info = infoFor(fname);
	if (!r.json || !info)
		return;
	if (g_tree && g_tree->fname != fname)
		if (JsonFileInfo* old = infoFor(g_tree->fname))
			old->hasTree = false;
	ensureTree();
	info->hasTree = true;
	setLangBasedOnDocType(r.state == ParserState::FATAL, r.usesSelections, r.documentType);
	g_tree->display(fname, r.json, r.documentType);
	g_tree->tree->setFocus();
}

// ---------------------------------------------------------------------------------------------------------------
// SettingsBase.ShowDialog

void openSettings()
{
	ensureSettings();
	Settings& s = settings();
	const QString oldPathSep = s.str("path_separator");
	const QString oldFontSize = s.str("tree_view_font_size");
	const QString oldStyling = s.str("use_npp_styling");

	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("JsonToolsSettings"));
	dlg.setWindowTitle(QStringLiteral("Settings - JsonTools plug-in"));
	dlg.resize(520, 600);
	auto* outer = new QVBoxLayout(&dlg);
	auto* scroll = new QScrollArea(&dlg);
	scroll->setWidgetResizable(true);
	auto* page = new QWidget(scroll);
	auto* pageLayout = new QVBoxLayout(page);
	auto* description = new QLabel(&dlg);
	description->setObjectName(QStringLiteral("description"));
	description->setWordWrap(true);
	description->setTextInteractionFlags(Qt::TextSelectableByMouse);
	description->setMinimumHeight(64);
	struct Editor
	{
		const SettingDef* def;
		std::function<QString()> value;
	};
	std::vector<Editor> editors;
	std::map<QString, QFormLayout*> forms;
	for (const SettingDef& d : SETTINGS)
	{
		const QString cat = QString::fromLatin1(d.category);
		if (!forms.count(cat))
		{
			auto* box = new QGroupBox(cat, page);
			box->setObjectName(cat);
			forms[cat] = new QFormLayout(box);
			pageLayout->addWidget(box);
		}
		const QString name = QString::fromLatin1(d.name);
		const QString value = s.get(name);
		QString desc = QString::fromUtf8(d.description);
		desc.replace(QLatin1String("\r\n"), QLatin1String("\n"));
		QWidget* w = nullptr;
		if (QLatin1String(d.type) == QLatin1String("bool"))
		{
			auto* c = new QCheckBox(page);
			c->setChecked(value == QLatin1String("True"));
			editors.push_back({&d, [c] { return c->isChecked() ? QStringLiteral("True") : QStringLiteral("False"); }});
			w = c;
		}
		else if (d.choices[0])
		{
			auto* c = new QComboBox(page);
			c->addItems(QString::fromLatin1(d.choices).split(QLatin1Char(',')));
			c->setCurrentText(value);
			editors.push_back({&d, [c] { return c->currentText(); }});
			w = c;
		}
		else
		{
			auto* e = new QLineEdit(value, page);
			editors.push_back({&d, [e] { return e->text(); }});
			w = e;
		}
		w->setObjectName(name);
		w->setToolTip(desc);
		auto* label = new QLabel(name, page);
		label->setToolTip(desc);
		forms[cat]->addRow(label, w);
		QObject::connect(qApp, &QApplication::focusChanged, description, [w, desc, description](QWidget*, QWidget* now) {
			if (now && (now == w || w->isAncestorOf(now)))
				description->setText(desc);
		});
	}
	pageLayout->addStretch(1);
	scroll->setWidget(page);
	outer->addWidget(scroll, 1);
	outer->addWidget(description);
	auto* buttons = new QHBoxLayout();
	auto* ok = new QPushButton(QStringLiteral("&Ok"), &dlg);
	ok->setObjectName(QStringLiteral("Ok"));
	ok->setDefault(true);
	auto* reset = new QPushButton(QStringLiteral("&Reset"), &dlg);
	reset->setObjectName(QStringLiteral("Reset"));
	auto* cancel = new QPushButton(QStringLiteral("&Cancel"), &dlg);
	cancel->setObjectName(QStringLiteral("Cancel"));
	buttons->addStretch(1);
	buttons->addWidget(ok);
	buttons->addWidget(reset);
	buttons->addWidget(cancel);
	outer->addLayout(buttons);
	QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
	QObject::connect(reset, &QPushButton::clicked, &dlg, [&dlg, &s] {
		s.resetToDefaults();
		s.saveToIniFile();
		dlg.accept();
	});
	QObject::connect(ok, &QPushButton::clicked, &dlg, [&dlg, &editors, &s] {
		Settings copy = s;
		std::vector<std::pair<const SettingDef*, QString>> invalid;
		for (const Editor& e : editors)
		{
			QString v;
			const QString raw = e.value();
			if (normalizeSetting(*e.def, raw, &v))
				copy.set(QString::fromLatin1(e.def->name), v);
			else
				invalid.emplace_back(e.def, raw);
		}
		if (!(copy == s))
		{
			copy.saveToIniFile();
			s = copy;
		}
		for (const auto& iv : invalid)
		{
			const QString name = QString::fromLatin1(iv.first->name);
			showMessage(QStringLiteral("Could not change setting %1 to value %2, so it will remain set as %3.\nGot the following exception:\n%4")
							.arg(name, iv.second, s.get(name), QStringLiteral("%1 is not a valid value for %2.").arg(iv.second, dotNetTypeName(QString::fromLatin1(iv.first->type)))),
				QStringLiteral("Invalid value for setting %1").arg(name), true);
		}
		dlg.accept();
	});
	dlg.exec();
	if (s.str("path_separator") != oldPathSep)
		setPathSeparatorFromSettings(oldPathSep);
	if (s.str("tree_view_font_size") != oldFontSize || s.str("use_npp_styling") != oldStyling)
	{
		if (g_tree)
			g_tree->applyStyles();
		if (g_errorForm)
			applyStyle(g_errorForm);
	}
}

// ---------------------------------------------------------------------------------------------------------------
// the menu

enum Cmd
{
	CmdDocs,
	CmdPrettyPrint,
	CmdCompress,
	CmdPathToPosition,
	CmdSelectEveryValidJson,
	CmdCheckSyntax,
	CmdSep1,
	CmdTree,
	CmdSettings,
	CmdSep2,
	CmdAbout,
	CmdErrors,
	CmdYaml,
	CmdSep3,
	CmdJsonLines,
	CmdArrayToJsonLines,
	CmdSep4,
	CmdDumpAsString,
	CmdDumpStringsAsText,
	CmdSep5,
	CmdIniTree,
	CmdCount
};

FuncItem g_funcs[CmdCount];
ShortcutKey g_keys[5];

void setTreeMenuCheck(bool checked)
{
	host().setMenuCheck(g_funcs[CmdTree], checked);
}

void docs()
{
	nplx::openUrl(nplx::portUrl(NPLX_PORT_FOLDER));
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO,
		"A JSON parser, linter, pretty-printer, compressor and tree viewer, with JSON Lines, JSON5, INI and YAML.\n"
		"Not ported yet: RemesPath queries, JSON schema tools, random JSON, sorting, the grepper and regex search.",
		mainWindow());
}

template <void (*F)()>
void guarded()
{
	ensureSettings();
	try
	{
		F();
	}
	catch (const std::exception& ex)
	{
		showMessage(QString::fromUtf8(ex.what()), QStringLiteral("JsonTools"), true);
	}
}

void cmdOpenTree()
{
	openJsonTree(DocumentType::JSON);
}

void cmdJsonLinesTree()
{
	openJsonTree(DocumentType::JSONL);
}

void cmdIniTree()
{
	openJsonTree(DocumentType::INI);
}

void cmdErrors()
{
	g_activeFname = currentFname();
	openErrorForm(g_activeFname, false);
}

void setCommand(Cmd i, const char* name, PFUNCPLUGINCMD f, ShortcutKey* key = nullptr)
{
	nplx::setItemName(g_funcs[i], name);
	g_funcs[i]._pFunc = f;
	g_funcs[i]._pShKey = key;
}

FuncItem* funcs()
{
	static bool built = false;
	if (built)
		return g_funcs;
	built = true;
	ensureSettings();
	setPathSeparatorFromSettings();
	const bool keys = settings().flag("keyboard_shortcuts");
	auto key = [keys](int i, UCHAR k) -> ShortcutKey* {
		if (!keys)
			return nullptr;
		g_keys[i] = ShortcutKey{true, true, true, k};
		return &g_keys[i];
	};
	setCommand(CmdDocs, "&Documentation", docs);
	setCommand(CmdPrettyPrint, "&Pretty-print current JSON file", guarded<prettyPrintJson>, key(0, 'P'));
	setCommand(CmdCompress, "&Compress current JSON file", guarded<compressJson>, key(1, 'C'));
	setCommand(CmdPathToPosition, "Path to current p&osition", guarded<copyPathToCurrentPosition>, key(2, 'L'));
	setCommand(CmdSelectEveryValidJson, "Select every val&id JSON in selection", guarded<selectEveryValidJson>);
	setCommand(CmdCheckSyntax, "Chec&k JSON syntax now", guarded<checkJsonSyntaxNow>);
	setCommand(CmdSep1, "---", nullptr);
	setCommand(CmdTree, "Open &JSON tree viewer", guarded<cmdOpenTree>, key(3, 'J'));
	setCommand(CmdSettings, "&Settings", openSettings, key(4, 'S'));
	setCommand(CmdSep2, "---", nullptr);
	setCommand(CmdAbout, "A&bout", about);
	setCommand(CmdErrors, "See most recent syntax &errors in this file", guarded<cmdErrors>);
	setCommand(CmdYaml, "JSON to YAML", guarded<dumpYamlCommand>);
	setCommand(CmdSep3, "---", nullptr);
	setCommand(CmdJsonLines, "Parse JSON Li&nes document", guarded<cmdJsonLinesTree>);
	setCommand(CmdArrayToJsonLines, "&Array to JSON Lines", guarded<dumpJsonLines>);
	setCommand(CmdSep4, "---", nullptr);
	setCommand(CmdDumpAsString, "D&ump selected text as JSON string(s)", guarded<dumpSelectedTextAsJsonString>);
	setCommand(CmdDumpStringsAsText, "Dump JSON string(s) as ra&w text", guarded<dumpSelectedJsonStringsAsText>);
	setCommand(CmdSep5, "---", nullptr);
	setCommand(CmdIniTree, "Open tree for &INI file", guarded<cmdIniTree>);
	g_treeCmdIndex = CmdTree;
	return g_funcs;
}

// ---------------------------------------------------------------------------------------------------------------
// OnNotification, DelayedParseAfterEditing

QTimer* g_parseTimer = nullptr;
std::map<UINT_PTR, QString> g_renamed;

// DelayedParseAfterEditing
void delayedParseAfterEditing()
{
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	const int seconds = settings().integer("inactivity_seconds_before_parse");
	const qint64 wait = seconds < 1 ? 1000 : 1000LL * seconds;
	if (!settings().flag("auto_validate") || !g_bufferFinishedOpening || docLength() > settings().number("max_file_size_MB_slow_actions") * 1e6
		|| g_lastEditedTime == std::numeric_limits<qint64>::max() || g_lastEditedTime + wait > now)
		return;
	g_lastEditedTime = std::numeric_limits<qint64>::max();
	const QString fname = currentFname();
	const QString ext = fileExtension(fname);
	if (const JsonFileInfo* info = infoFor(fname); info && (info->documentType == DocumentType::INI || info->usesSelections))
		return;
	if (!FILE_EXTENSIONS_TO_AUTO_PARSE.contains(ext))
		return;
	tryParseJson(ext == QLatin1String("jsonl") ? DocumentType::JSONL : DocumentType::JSON, true, false, false, true);
	reloadErrorFormIfOpen(fname, true);
}

void onReady()
{
	ensureSettings();
	int ids[2] = {-1, -1};
	if (host().npp(NPPM_ALLOCATEINDICATOR, 2, reinterpret_cast<LPARAM>(ids)) && ids[0] >= 0)
	{
		g_indicatorsMayCollide = false;
		g_indicator1 = ids[0];
		g_indicator2 = ids[0] + 1;
	}
	hideSelectionRememberingIndicators();
	g_activeFname = currentFname();
	if (!g_parseTimer)
	{
		g_parseTimer = new QTimer(mainWindow());
		g_parseTimer->setObjectName(QStringLiteral("JsonToolsParseTimer"));
		QObject::connect(g_parseTimer, &QTimer::timeout, [] { delayedParseAfterEditing(); });
		g_parseTimer->start(1000);
	}
}

void bufferActivated()
{
	g_bufferFinishedOpening = true;
	const QString newFname = currentFname();
	JsonFileInfo* info = infoFor(newFname);
	if (info && info->usesSelections && info->json && info->json->isObject() && info->json->length() > 0)
	{
		int firstSelStart = INT_MAX;
		for (const auto& kv : info->json->obj)
			firstSelStart = std::min(firstSelStart, parseStartEnd(kv.first).first);
		setSelectionsFromStartEnds({startEndKey(firstSelStart, firstSelStart)});
	}
	if (info && info->hasTree)
	{
		ensureTree();
		g_tree->display(newFname, info->json, info->documentType);
	}
	else if (treeVisible())
		hideTree();
	g_activeFname = newFname;
	if (info && !info->statusBarSection.isEmpty())
		host().setStatus(ss(info->statusBarSection));
}

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
	case NPPN_READY:
		onReady();
		break;
	case NPPN_FILEBEFOREOPEN:
		g_bufferFinishedOpening = false;
		break;
	case NPPN_BUFFERACTIVATED:
		g_bufferFinishedOpening = true;
		if (g_settingsLoaded)
			bufferActivated();
		break;
	case NPPN_FILEBEFORECLOSE:
	{
		const QString closed = qs(host().pathOfBuffer(n->nmhdr.idFrom));
		if (g_tree && g_tree->fname == closed)
			hideTree();
		g_infos.erase(closed);
		break;
	}
	case NPPN_FILEBEFORESAVE:
	case NPPN_FILEBEFORERENAME:
		g_renamed[n->nmhdr.idFrom] = qs(host().pathOfBuffer(n->nmhdr.idFrom));
		break;
	case NPPN_FILESAVED:
	case NPPN_FILERENAMED:
	{
		auto it = g_renamed.find(n->nmhdr.idFrom);
		if (it == g_renamed.end())
			break;
		const QString oldName = it->second;
		g_renamed.erase(it);
		const QString newName = qs(host().pathOfBuffer(n->nmhdr.idFrom));
		if (oldName == newName)
			break;
		auto info = g_infos.find(oldName);
		if (info != g_infos.end())
		{
			g_infos[newName] = info->second;
			g_infos.erase(oldName);
		}
		if (g_activeFname == oldName)
			g_activeFname = newName;
		if (g_tree && g_tree->fname == oldName)
		{
			g_tree->fname = newName;
			g_treeAddInfo = QFileInfo(newName).fileName().toUtf8();
			g_treeDock.pszAddInfo = g_treeAddInfo.constData();
			host().npp(NPPM_DMMUPDATEDISPINFO, 0, reinterpret_cast<LPARAM>(g_tree.data()));
		}
		break;
	}
	case NPPN_FILERENAMECANCEL:
		g_renamed.erase(n->nmhdr.idFrom);
		break;
	case NPPN_WORDSTYLESUPDATED:
		if (g_tree)
			g_tree->applyStyles();
		if (g_errorForm)
			applyStyle(g_errorForm);
		break;
	case SCN_MODIFIED:
		if (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
		{
			g_lastEditedTime = QDateTime::currentMSecsSinceEpoch();
			if (g_tree)
				g_tree->shouldRefresh = true;
		}
		break;
	case NPPN_SHUTDOWN:
		if (g_parseTimer)
			g_parseTimer->stop();
		break;
	default:
		break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM)
{
	return TRUE;
}

} // namespace

NPLX_PLUGIN_ENTRY_POINTS(PLUGIN_NAME, funcs(), CmdCount, onNotify, onMessage)
