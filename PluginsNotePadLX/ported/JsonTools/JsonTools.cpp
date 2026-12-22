// JSON Tools for NotePadLX: a rewrite in C++/Qt of the JsonTools Notepad++ plugin (C#), version 8.6.0.6.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// From JsonToolsNppPlugin: Main.cs (the commands, TryParseJson and the selection remembering), Utils/Settings.cs and
// Utils/SettingsBase.cs (JsonTools/JsonTools.ini and its dialog), Utils/SelectionManager.cs, Forms/TreeViewer.cs and
// Forms/ErrorForm.cs, FindReplaceForm.cs, JsonToCsvForm.cs, SortForm.cs, RegexSearchForm.cs and GrepperForm.cs. The JSON
// model, parser and formatters are in JtCore.cpp, RemesPath in JtRemesPath.cpp and JtRemesFunctions.cpp, the schemas, random
// JSON and tables in JtSchema.cpp, the file and API search in JtGrepper.cpp, "Run tests" in JtTests.cpp.
//
// NPLX: documents are taken to be UTF-8 (the positions of the JSON nodes are UTF-8 byte offsets, as upstream).
// NPLX: pretty-printed and dumped text uses the end of line of the document (upstream: always CRLF).
// NPLX: one tree viewer panel; it shows the tree of the current file when that file has one, as upstream shows that
//       file's own panel. Its title is "Json Tree View - <file name>" (upstream: "Json Tree View for <file name>").
// NPLX: the "Key/index to clipboard" and "Path to clipboard" items of the tree's menu are submenus only (upstream:
//       clicking the item itself copies it in the key_style or path_separator style).
// NPLX: the tree node images are drawn here (upstream ships its own bitmaps); tree_view_font_size 7.8 (the default)
//       keeps the desktop's font size, other values set it.
// NPLX: "View results in buffer" of "Get JSON from files and APIs" shows its tree in the same panel, as the tree of the new
//       document; closing the form leaves it open. "Previously visited directories" and the queried URLs are saved when the
//       form is closed, in upstream's files.
// NPLX: schemasToFnamePatterns.json is read at start-up and when it is saved here, and only written when it does not exist
//       (upstream also rewrites it at exit, without the entries it could not use). The patterns are PCRE regular
//       expressions with a match limit, so upstream's emergency shut-off is not needed.
// NPLX: a parse that was not asked for (auto_validate) leaves the result of a query in the tree.
// NPLX: the "DSON" button of upstream's About box and the translation files are left out.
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
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollArea>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <unordered_map>

#include "JtGrepper.h"
#include "NplxPluginKit.h"
#include "NplxIcons.h"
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
	QString query;          // what the query box and the tree of this file show
	JNodePtr queryResult;
	QString validatingSchema; // filenameOfMostRecentValidatingSchema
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
bool isGrepperFile(const QString& fname);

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
	bool noSelection = (oneSelRange && firstSelLen == 0) || isGrepperFile(fname) || ignoreSelections;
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
		else if (documentType == DocumentType::REGEX)
		{
			json = JNode::string(text);
			hasLints = false;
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
			if (documentType == DocumentType::REGEX)
				sub = JNode::string(selText);
			else try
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
	if (JsonFileInfo* i = infoFor(fname); i && i->hasTree)
		treeDocumentParsed(*i, documentType);
	if (fatal)
	{
		if (lintCount > 0 && noSelection && !wasAutotriggered)
			goToLegalPos(lints[lintCount - 1].pos);
		if (!g_errorFormTriggeredParse)
			showMessage(QStringLiteral("Could not parse the document because of error\n%1").arg(errorMessage),
				QStringLiteral("Error while trying to parse %1").arg(documentTypeSuperTypeName(documentType)), true);
	}
	return {stateToSet, json, infoFor(fname)->usesSelections, documentType};
}

// ---------------------------------------------------------------------------------------------------------------
// Main.cs: reformatting

using Formatter = std::function<QString(JNode&)>;
using KeyChanges = std::vector<std::pair<QString, QString>>; // the old and the new "start,end" of every selection

// RenameAll
void renameAll(const KeyChanges& changes, JNode& obj)
{
	std::vector<std::pair<QString, JNodePtr>> renamed;
	for (const auto& [oldKey, newKey] : changes)
		if (JNodePtr child = obj.get(oldKey))
			renamed.emplace_back(newKey, child);
	obj.obj = std::move(renamed);
}

QString prettyPrintFromSettings(JNode& json)
{
	const bool tab = settings().flag("tab_indent_pretty_print");
	const int indent = tab ? 1 : settings().integer("indent_pretty_print");
	return json.prettyPrintAndChangePositions(indent, settings().flag("sort_keys"), prettyPrintStyleSetting(), INT_MAX,
		tab ? QLatin1Char('\t') : QLatin1Char(' '));
}

// ReformatFileWithJson
KeyChanges reformatFileWithJson(JNodePtr json, const Formatter& formatter, bool usesSelections)
{
	KeyChanges changes;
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
			changes.emplace_back(key, startEndKey(newStart, newEnd));
		}
		g_pluginIsEditing = false;
		renameAll(changes, *json);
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
			return changes;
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
	return changes;
}

void prettyPrintJsonInNewFile(JNodePtr json)
{
	newFile();
	g_activeFname = currentFname();
	reformatFileWithJson(std::move(json), prettyPrintFromSettings, false);
}

QString toJsonLinesFromSettings(JNode& j)
{
	const bool sortKeys = settings().flag("sort_keys");
	return settings().flag("minimal_whitespace_compression") ? j.toJsonLines(sortKeys, QStringLiteral(":"), QStringLiteral(",")) : j.toJsonLines(sortKeys);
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
	reformatFileWithJson(r.json, toJsonLinesFromSettings, r.usesSelections);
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

void validateJson(const QString& schemaPath, bool messageOnSuccess, bool ignoreSelections, bool wasAutotriggered);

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
		{
			if (info->validatingSchema.isEmpty())
				reload(g_activeFname, info->lints);
			else
				validateJson(info->validatingSchema, false, false, false);
		}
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
	static const char* const names[] = {"type_array", "type_bool", "type_null", "type_float", "type_int", "type_object", "type_string", "type_null"};
	return nplx::icon(QLatin1String(names[kind]));
}

void openSortForm(const QString& path);

// ShowMessageIfJsonTooDeep
bool isTooDeep(const JNode& json, int depth = 0)
{
	if (depth > MAX_RECURSION_DEPTH)
		return true;
	for (const JNodePtr& c : json.arr)
		if (isTooDeep(*c, depth + 1))
			return true;
	for (const auto& kv : json.obj)
		if (isTooDeep(*kv.second, depth + 1))
			return true;
	return false;
}

bool showMessageIfJsonTooDeep(const JNode& json, const QString& prefix)
{
	if (!isTooDeep(json))
		return false;
	showMessage(QStringLiteral("%1: JSON has recursion depth greater than max recursion depth (%2)").arg(prefix).arg(MAX_RECURSION_DEPTH),
		QStringLiteral("Max recursion depth reached"), true);
	return true;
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
		queryBox = new QPlainTextEdit(this);
		queryBox->setObjectName(QStringLiteral("QueryBox"));
		queryBox->setTabChangesFocus(true);
		queryBox->setPlainText(QStringLiteral("@"));
		queryBox->setFixedHeight(queryBox->fontMetrics().lineSpacing() * 4 + 10);
		queryBox->setToolTip(QStringLiteral("A RemesPath query; Ctrl+Enter submits it"));
		queryBox->installEventFilter(this);
		layout->addWidget(queryBox);
		auto* queryRow = new QHBoxLayout();
		auto button = [this](const char* text, const char* name) {
			auto* b = new QPushButton(QString::fromLatin1(text), this);
			b->setObjectName(QString::fromLatin1(name));
			b->setMinimumWidth(20);
			return b;
		};
		submitQueryButton = button("Submit query", "SubmitQueryButton");
		QPushButton* saveQueryButton = button("Save query result", "SaveQueryButton");
		QPushButton* queryToCsvButton = button("Query to CSV", "QueryToCsvButton");
		queryRow->addWidget(submitQueryButton);
		queryRow->addWidget(saveQueryButton);
		queryRow->addWidget(queryToCsvButton);
		layout->addLayout(queryRow);
		refreshButton = button("Refresh", "RefreshButton");
		QPushButton* findReplaceButton = button("Find/replace", "FindReplaceButton");
		documentTypeComboBox = new QComboBox(this);
		documentTypeComboBox->setObjectName(QStringLiteral("DocumentTypeComboBox"));
		documentTypeComboBox->addItems({QStringLiteral("JSON mode"), QStringLiteral("JSONL mode"), QStringLiteral("INI mode"), QStringLiteral("REGEX mode")});
		top->addWidget(refreshButton);
		top->addWidget(findReplaceButton);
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
		connect(submitQueryButton, &QPushButton::clicked, this, [this] { submitQuery(); });
		connect(saveQueryButton, &QPushButton::clicked, this, [this] { saveQueryResult(); });
		connect(queryToCsvButton, &QPushButton::clicked, this, [this] { queryToCsv(); });
		connect(findReplaceButton, &QPushButton::clicked, this, [this] { openFindReplaceForm(); });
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
		queryResult = json;
		QString query = QStringLiteral("@");
		if (const JsonFileInfo* info = infoFor(fname); info && info->queryResult)
		{
			queryResult = info->queryResult;
			query = info->query;
		}
		queryBox->setPlainText(query);
		setDocumentTypeComboBoxIndex(t);
		g_treeAddInfo = QFileInfo(fname).fileName().toUtf8();
		g_treeDock.pszAddInfo = g_treeAddInfo.constData();
		jsonTreePopulate();
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(this));
		host().npp(NPPM_DMMUPDATEDISPINFO, 0, reinterpret_cast<LPARAM>(this));
	}

	void setJson(JNodePtr j, DocumentType t)
	{
		const bool showsDocument = !queryResult || queryResult == json;
		json = std::move(j);
		setDocumentTypeComboBoxIndex(t);
		if (showsDocument)
			showResult(json);
	}

	// the tree of a query's result, or of the whole JSON
	void showResult(JNodePtr result)
	{
		queryResult = std::move(result);
		if (JsonFileInfo* info = infoFor(fname))
		{
			info->queryResult = queryResult == json ? nullptr : queryResult;
			info->query = queryBox->toPlainText();
		}
		jsonTreePopulate();
	}

	// SetDocumentTypeComboBoxIndex
	void setDocumentTypeComboBoxIndex(DocumentType t)
	{
		indexChangeWasAutomatic = true;
		documentTypeComboBox->setCurrentIndex(t == DocumentType::JSONL ? 1 : t == DocumentType::INI ? 2 : t == DocumentType::REGEX ? 3 : 0);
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
		case 3:
			return DocumentType::REGEX;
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
		if (!queryResult)
		{
			showMessage(QStringLiteral("Cannot populate the JSON tree because no JSON is stored."), QStringLiteral("Can't populate JSON tree"), true);
			return;
		}
		auto* root = new QTreeWidgetItem();
		root->setData(0, ROLE_INDEX, -1);
		if (queryResult->isIterable())
		{
			root->setText(0, textForTreeNode(QStringLiteral("JSON"), *queryResult));
			if (queryResult->length() > 0)
				root->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
		}
		else if (queryResult->type == Dtype::STR && queryResult->strValue.size() > MAX_TREENODE_JSON_LENGTH)
			root->setText(0, strToString(queryResult->strValue.left(MAX_TREENODE_JSON_LENGTH), true).left(MAX_TREENODE_JSON_LENGTH) + QStringLiteral("..."));
		else
			root->setText(0, jsonStringCappedLength(*queryResult));
		if (settings().flag("tree_node_images"))
			root->setIcon(0, typeIcon(*queryResult));
		tree->addTopLevelItem(root);
		nodes[root] = queryResult;
	}

	QString fname;
	JNodePtr json;
	JNodePtr queryResult;
	QPlainTextEdit* queryBox = nullptr;
	QPushButton* submitQueryButton = nullptr;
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
		const bool isRegex = documentType() == DocumentType::REGEX;
		const Range sel = parentSelectionStartEnd(item);
		int start = 0, end = 0;
		if (JNodePtr j = nodeOf(item))
		{
			start = sel.first + j->position;
			if (isRegex)
			{
				const int length = lengthInRegexMode(*j, start, sel.second < 0 ? len : sel.second);
				if (length < 0)
					return;
				end = start + length;
			}
			else
				end = endOfJNodeAtPos(start, sel.second < 0 ? len : sel.second);
		}
		if (!isRegex && start == end)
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
		const Range sel = parentSelectionStartEnd(item);
		const int selStart = sel.first;
		std::vector<int> positions;
		if (info->documentType == DocumentType::REGEX)
		{
			std::vector<Range> ranges;
			auto add = [&](const JNode& c) {
				const int start = selStart + c.position;
				const int length = lengthInRegexMode(c, start, sel.second < 0 ? docLength() : sel.second);
				if (length >= 0)
					ranges.emplace_back(start, start + length);
				return length >= 0;
			};
			for (const JNodePtr& c : j->arr)
				if (!add(*c))
					return;
			for (const auto& kv : j->obj)
				if (!add(*kv.second))
					return;
			std::sort(ranges.begin(), ranges.end());
			for (size_t i = 0; i < ranges.size(); i++)
				host().sci(i ? SCI_ADDSELECTION : SCI_SETSELECTION, ranges[i].first, ranges[i].second);
			return;
		}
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
		showResult(json);
	}

	DocumentType documentType() const
	{
		const JsonFileInfo* info = infoFor(fname);
		return info ? info->documentType : DocumentType::JSON;
	}

	void submitQuery();
	void saveQueryResult();
	void queryToCsv();
	void openFindReplaceForm();
	QPointer<QDialog> findReplaceForm;
	RemesParser remesParser;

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
		if (findReplaceForm)
			findReplaceForm->close();
	}

	bool eventFilter(QObject* o, QEvent* e) override
	{
		// the keys below are the plugin's while the focus is here, also where a menu item has them as its shortcut
		if (e->type() == QEvent::ShortcutOverride && (o == tree || o == queryBox))
		{
			auto* ke = static_cast<QKeyEvent*>(e);
			const int k = ke->key();
			if (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Escape || (o == tree && (k == Qt::Key_Space || k == Qt::Key_Up || k == Qt::Key_Down)))
			{
				e->accept();
				return true;
			}
		}
		// TreeViewer_KeyUp
		if (e->type() == QEvent::KeyPress && (o == tree || o == queryBox))
		{
			auto* ke = static_cast<QKeyEvent*>(e);
			const bool enter = ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter;
			const bool ctrl = ke->modifiers() & Qt::ControlModifier;
			if (ke->key() == Qt::Key_Escape)
			{
				host().sci(SCI_GRABFOCUS);
				return true;
			}
			if (o == queryBox)
			{
				if (!enter || !ctrl)
					return false;
				submitQueryButton->click();
				return true;
			}
			QTreeWidgetItem* item = tree->currentItem();
			if (!item)
				return false;
			if (enter || ke->key() == Qt::Key_Space)
			{
				item->setExpanded(!item->isExpanded());
				return true;
			}
			if (ctrl && ke->key() == Qt::Key_Up)
			{
				if (item->parent())
					tree->setCurrentItem(item->parent());
				return true;
			}
			if (ctrl && ke->key() == Qt::Key_Down)
			{
				item->setExpanded(true);
				if (item->childCount() > 0)
					tree->setCurrentItem(item->child(item->childCount() - 1));
				return true;
			}
		}
		return QWidget::eventFilter(o, e);
	}

private:
	// LengthOfStringInRegexMode: how long the text of a node is in the document, -1 when it has none
	int lengthInRegexMode(const JNode& node, int start, int end)
	{
		if (node.isIterable())
		{
			showMessage(QStringLiteral("Cannot select an object or an array in a non-JSON document, as it does not correspond to a specific text region"),
				QStringLiteral("Can't select object or array in non-JSON"), true);
			return -1;
		}
		if (node.type == Dtype::INT || node.type == Dtype::FLOAT)
		{
			static const QRegularExpression number(QStringLiteral("\\A[+-]?(?:0x[\\da-fA-F]+|\\d+(?:\\.\\d*)?|\\.\\d+)(?:[eE][+-]?\\d+)?"));
			const QRegularExpressionMatch m = number.match(sliceOf(start, std::min(end, start + 400)));
			if (m.hasMatch())
			{
				const JNodePtr parsed = tryParseNumber(m.captured(0), 0);
				if (parsed->type != Dtype::STR && convertToDouble(*parsed) == convertToDouble(node))
					return static_cast<int>(m.capturedLength());
			}
			return static_cast<int>(node.toString().size());
		}
		QString csv;
		csvStringToSb(csv, node, csvDelim, csvQuote, false);
		int length = static_cast<int>(csv.toUtf8().size());
		if ((csv.isEmpty() || csv.at(0) != csvQuote) && start < docLength())
		{
			const int quoteLength = 1 + extraUtf8Bytes(csvQuote);
			if (sliceOf(start, std::min(start + quoteLength, docLength())) == QString(csvQuote))
				length += 2 * quoteLength;
		}
		return std::min(length, end - start);
	}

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
			if (!item->isExpanded() && showMessageIfJsonTooDeep(*j, QStringLiteral("Could not expand tree node")))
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
			QAction* sort = menu.addAction(QStringLiteral("Sort array..."));
			sort->setObjectName(QStringLiteral("OpenSortFormItem"));
			connect(sort, &QAction::triggered, this, [this, item] { openSortForm(pathToTreeNode(item, KeyStyle::RemesPath)); });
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
		showResult(json);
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
	QChar csvDelim, csvQuote;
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
	ensureTree();
	info->hasTree = true;
	info->queryResult = nullptr;
	setLangBasedOnDocType(r.state == ParserState::FATAL, r.usesSelections, r.documentType);
	g_tree->display(fname, r.json, r.documentType);
	g_tree->queryBox->setFocus();
}

// ---------------------------------------------------------------------------------------------------------------
// TreeViewer.cs: the queries

QString pluginDir()
{
	Dl_info info;
	if (dladdr(reinterpret_cast<const void*>(&pluginDir), &info) && info.dli_fname)
		return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
	return {};
}

QString configFile(const char* name)
{
	return qs(host().pluginsConfigDir()) + QStringLiteral("/JsonTools/") + QString::fromLatin1(name);
}

bool writeConfigFile(const QString& path, const QString& text)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	return f.open(QIODevice::WriteOnly) && f.write(text.toUtf8()) >= 0 && f.commit();
}

bool readConfigFile(const QString& path, QString* text)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return false;
	QByteArray bytes = f.readAll();
	if (bytes.startsWith("\xEF\xBB\xBF"))
		bytes.remove(0, 3);
	*text = QString::fromUtf8(bytes);
	return true;
}

void openDocument(const QString& path)
{
	host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.toStdWString().c_str()));
}

// a window of the plugin that does not block the editor: Escape goes back to the text, as upstream
class ToolForm : public QDialog
{
public:
	ToolForm(const char* name, const char* title) : QDialog(mainWindow())
	{
		setObjectName(QString::fromLatin1(name));
		setWindowTitle(QString::fromLatin1(title));
		setAttribute(Qt::WA_DeleteOnClose);
	}
	QPushButton* button(const char* text, const char* name)
	{
		auto* b = new QPushButton(QString::fromLatin1(text), this);
		b->setObjectName(QString::fromLatin1(name));
		b->setAutoDefault(false);
		return b;
	}
	QCheckBox* checkBox(const char* text, const char* name, bool checked = false)
	{
		auto* b = new QCheckBox(QString::fromLatin1(text), this);
		b->setObjectName(QString::fromLatin1(name));
		b->setChecked(checked);
		return b;
	}
	QLineEdit* lineEdit(const char* name, const char* text = "")
	{
		auto* e = new QLineEdit(QString::fromLatin1(text), this);
		e->setObjectName(QString::fromLatin1(name));
		return e;
	}
	QComboBox* comboBox(const char* name, const QStringList& items)
	{
		auto* c = new QComboBox(this);
		c->setObjectName(QString::fromLatin1(name));
		c->addItems(items);
		return c;
	}

protected:
	void keyPressEvent(QKeyEvent* e) override
	{
		if (e->key() == Qt::Key_Escape && !isModal())
		{
			host().sci(SCI_GRABFOCUS);
			return;
		}
		QDialog::keyPressEvent(e);
	}
};

QList<QDialog*> openForms()
{
	QList<QDialog*> forms;
	for (QObject* o : mainWindow()->children())
		if (auto* f = dynamic_cast<ToolForm*>(o))
			forms << f;
	return forms;
}

void present(QDialog* form)
{
	form->show();
	form->raise();
	form->activateWindow();
}

constexpr int MAX_RECENT_QUERIES = 16;
QStringList g_recentQueries; // the last one first
bool g_recentQueriesLoaded = false;

// LoadRemesPathQueryCache
void loadRecentQueries()
{
	g_recentQueriesLoaded = true;
	const QString path = configFile("recentRemesPathQueries.json5");
	QString text;
	if (!readConfigFile(path, &text))
		return;
	try
	{
		const JNodePtr json = JsonParser(LoggerLevel::JSON5).parse(text);
		for (const JNodePtr& n : asArray(json).arr)
			if (g_recentQueries.size() < MAX_RECENT_QUERIES)
				g_recentQueries << asString(n);
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("Failed to parse %1. Got error\n%2").arg(path, prettifyException(ex)), QStringLiteral("Couldn't parse %1").arg(path), true);
	}
}

// StoreRemesPathQueryCache
void storeRecentQueries()
{
	if (!g_recentQueriesLoaded)
		loadRecentQueries();
	JNodePtr arr = JNode::array();
	for (const QString& query : g_recentQueries)
		arr->arr.push_back(JNode::string(query));
	setNewLine(QStringLiteral("\n"));
	writeConfigFile(configFile("recentRemesPathQueries.json5"),
		QStringLiteral("// This array contains the last %1 RemesPath queries made in any tree view, in reverse chronological order.\n").arg(MAX_RECENT_QUERIES)
			+ arr->prettyPrintAndChangePositions());
}

void getRecentRemesPathQueries()
{
	storeRecentQueries();
	openDocument(configFile("recentRemesPathQueries.json5"));
}

void rememberQuery(const QString& query)
{
	if (query.trimmed() == QLatin1String("@"))
		return;
	if (!g_recentQueriesLoaded)
		loadRecentQueries();
	g_recentQueries.removeAll(query);
	g_recentQueries.prepend(query);
	while (g_recentQueries.size() > MAX_RECENT_QUERIES)
		g_recentQueries.removeLast();
}

// JObject.StringifyAllValuesInIniFile
void stringifyAllValuesInIniFile(JNode& json)
{
	for (const auto& section : json.obj)
		if (!section.second->isObject())
			throw std::runtime_error("Only objects where all children are objects with only string values can be converted to ini files");
	for (auto& section : json.obj)
		for (auto& kv : section.second->obj)
			if (kv.second->type != Dtype::STR)
				kv.second = JNode::string(kv.second->toString());
}

// SubmitQueryButton_Click
void TreeViewer::submitQuery()
{
	if (!json)
		return;
	if (shouldRefresh && currentFname() == fname)
		refresh();
	const bool selections = usesSelections() && json->isObject();
	const QString query = queryBox->toPlainText();
	JNodePtr compiled;
	try
	{
		compiled = remesParser.compile(query);
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("Could not execute query %1 because of compilation error:\n%2").arg(query, prettifyException(ex)),
			QStringLiteral("Compilation error in RemesPath query"), true);
		return;
	}
	int errorsShown = 0;
	bool suppressErrors = false;
	auto runtimeError = [&](const std::exception& ex, const QString& selection = QString()) {
		if (!suppressErrors && ++errorsShown % 5 == 0
			&& askYesNo(QStringLiteral("Select Yes to stop seeing error message boxes for this query"), QStringLiteral("Stop seeing errors?")))
			suppressErrors = true;
		if (suppressErrors)
			return;
		const QString pretty = prettifyException(ex);
		if (isStartEnd(selection))
		{
			const Range r = parseStartEnd(selection);
			showMessage(QStringLiteral("While executing query %1 on selection between positions %2 and %3, encountered runtime error:\n%4")
							.arg(query, QString::number(r.first), QString::number(r.second), pretty),
				QStringLiteral("Runtime error while executing query on selection"), true);
		}
		else
			showMessage(QStringLiteral("While executing query %1, encountered runtime error:\n%2").arg(query, pretty),
				QStringLiteral("Runtime error while executing query"), true);
	};
	JNodePtr result = compiled;
	if (RemesParser::isMutator(compiled))
	{
		const bool isMultiStep = compiled->kind() == KindContext;
		JNodePtr mutated;
		if (selections)
		{
			mutated = JNode::object();
			result = isMultiStep ? JNode::object() : mutated;
			for (const auto& [key, value] : json->obj)
			{
				try
				{
					const JNodePtr one = RemesParser::operate(compiled, value);
					if (isMultiStep)
						result->set(key, one);
					mutated->set(key, isMultiStep ? value : one);
				}
				catch (const std::exception& ex)
				{
					runtimeError(ex, key);
				}
			}
		}
		else
		{
			try
			{
				result = RemesParser::operate(compiled, json);
				mutated = isMultiStep ? json : result;
			}
			catch (const std::exception& ex)
			{
				runtimeError(ex);
				return;
			}
		}
		Formatter formatter = prettyPrintFromSettings;
		const DocumentType type = documentType();
		if (type == DocumentType::INI && mutated->isObject())
		{
			try
			{
				stringifyAllValuesInIniFile(*mutated);
			}
			catch (const std::exception& ex)
			{
				showMessage(QStringLiteral("Could not mutate ini file because of error while trying to stringify all values:\n%1").arg(QString::fromUtf8(ex.what())),
					QStringLiteral("Error while formatting ini file values as strings after RemesPath mutation"), true);
				return;
			}
		}
		else if (type == DocumentType::JSONL && mutated->isArray())
			formatter = toJsonLinesFromSettings;
		else if (type == DocumentType::REGEX)
			formatter = [](JNode& n) { return n.valueOrToString(); };
		const KeyChanges changes = reformatFileWithJson(mutated, formatter, selections);
		if (isMultiStep && selections)
			renameAll(changes, *result);
		json = mutated;
	}
	else if (RemesParser::canOperate(compiled))
	{
		if (selections)
		{
			result = JNode::object();
			for (const auto& [key, value] : json->obj)
			{
				try
				{
					result->set(key, RemesParser::operate(compiled, value));
				}
				catch (const std::exception& ex)
				{
					runtimeError(ex, key);
				}
			}
		}
		else
		{
			try
			{
				result = RemesParser::operate(compiled, json);
			}
			catch (const std::exception& ex)
			{
				runtimeError(ex);
				return;
			}
		}
	}
	rememberQuery(query);
	csvDelim = g_csvDelimiterInLastQuery;
	csvQuote = g_csvQuoteCharInLastQuery;
	showResult(result);
}

void TreeViewer::saveQueryResult()
{
	if (queryResult && !showMessageIfJsonTooDeep(*queryResult, QStringLiteral("Could not display query result")))
		prettyPrintJsonInNewFile(queryResult->copy());
}

// JsonToCsvForm.cs
void TreeViewer::queryToCsv()
{
	if (!queryResult || showMessageIfJsonTooDeep(*queryResult, QStringLiteral("Could not open JSON to CSV form")))
		return;
	const JNodePtr toConvert = queryResult;
	auto* form = new ToolForm("JsonToCsvForm", "JSON to CSV");
	applyStyle(form);
	auto* layout = new QFormLayout(form);
	QLineEdit* keySep = form->lineEdit("KeySepBox", ".");
	keySep->setMaxLength(1);
	QComboBox* delimiter = form->comboBox("DelimBox", {QStringLiteral(","), QStringLiteral("\\t (Tab)"), QStringLiteral("|")});
	QComboBox* eol = form->comboBox("eolComboBox", {QStringLiteral("CRLF"), QStringLiteral("CR"), QStringLiteral("LF")});
	const QString csvNewline = settings().str("csv_newline");
	eol->setCurrentText(csvNewline);
	QComboBox* strategy = form->comboBox("StrategyBox",
		{QStringLiteral("Default"), QStringLiteral("Full recursive"), QStringLiteral("No recursion"), QStringLiteral("Stringify iterables")});
	QCheckBox* boolsToInts = form->checkBox("Convert true/false to 1/0?", "BoolsToIntsCheckBox");
	QCheckBox* sortColumns = form->checkBox("Sort column names alphabetically", "SortColNamesCheckBox", true);
	QPushButton* generate = form->button("Generate CSV", "GenerateCSVButton");
	QPushButton* docsButton = form->button("Docs", "DocsButton");
	layout->addRow(QStringLiteral("Key Separator"), keySep);
	layout->addRow(QStringLiteral("Delimiter in output file"), delimiter);
	layout->addRow(QStringLiteral("Line terminator in output file"), eol);
	layout->addRow(boolsToInts);
	layout->addRow(sortColumns);
	layout->addRow(QStringLiteral("Strategy"), strategy);
	auto* buttons = new QHBoxLayout();
	buttons->addWidget(docsButton);
	buttons->addStretch();
	buttons->addWidget(generate);
	layout->addRow(buttons);
	generate->setDefault(true);
	connect(docsButton, &QPushButton::clicked, form,
		[] { nplx::openUrl("https://github.com/molsonkiko/JsonToolsNppPlugin/blob/main/docs/json-to-csv.md"); });
	connect(generate, &QPushButton::clicked, form, [=] {
		static const char delimiters[] = {',', '\t', '|'};
		static const TabularizerStrategy strategies[] = {TabularizerStrategy::DEFAULT, TabularizerStrategy::FULL_RECURSIVE, TabularizerStrategy::NO_RECURSION,
			TabularizerStrategy::STRINGIFY_ITERABLES};
		static const char* const eols[] = {"\r\n", "\r", "\n"};
		QString csv;
		try
		{
			if (keySep->text().isEmpty())
				throw RemesPathError(QStringLiteral("the key separator must have one character"));
			const JNodePtr table = buildTable(toConvert, *buildSchema(*toConvert), strategies[strategy->currentIndex()], keySep->text());
			csv = tableToCsv(*table, QLatin1Char(delimiters[delimiter->currentIndex()]), QLatin1Char('"'), QString::fromLatin1(eols[eol->currentIndex()]), {},
				boolsToInts->isChecked(), !sortColumns->isChecked());
		}
		catch (const std::exception& ex)
		{
			showMessage(QStringLiteral("While trying to create CSV from JSON, raised this exception:\n%1").arg(prettifyException(ex)),
				QStringLiteral("Exception while converting JSON to CSV"), true);
			return;
		}
		newFile();
		static const int modes[] = {SC_EOL_CRLF, SC_EOL_CR, SC_EOL_LF};
		host().sci(SCI_SETEOLMODE, modes[eol->currentIndex()]);
		setDocumentText(csv);
		form->close();
	});
	form->setModal(true);
	form->exec();
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/FindReplaceForm.cs

class FindReplaceForm : public ToolForm
{
public:
	explicit FindReplaceForm(TreeViewer* viewer) : ToolForm("FindReplaceForm", "Find/replace in JSON"), tv(viewer)
	{
		find = lineEdit("FindTextBox");
		replace = lineEdit("ReplaceTextBox");
		root = lineEdit("RootTextBox");
		if (QTreeWidgetItem* item = tv->tree->currentItem())
			root->setText(tv->pathToTreeNode(item, KeyStyle::RemesPath));
		if (tv->usesSelections())
		{
			// the path within the selection
			static const QRegularExpression re(QStringLiteral("\\d+[\"'`]\\]?"));
			const QRegularExpressionMatch m = re.match(root->text());
			if (m.hasMatch())
				root->setText(root->text().mid(m.capturedEnd()));
		}
		auto* grid = new QGridLayout(this);
		grid->addWidget(new QLabel(QStringLiteral("Find..."), this), 0, 0);
		grid->addWidget(find, 0, 1);
		QPushButton* swap = button("Swap", "SwapFindReplaceButton");
		grid->addWidget(swap, 0, 2, 2, 1);
		grid->addWidget(new QLabel(QStringLiteral("Replace with..."), this), 1, 0);
		grid->addWidget(replace, 1, 1);
		auto* buttons = new QHBoxLayout();
		QPushButton* findButton = button("Find all", "FindButton");
		QPushButton* replaceButton = button("Replace all", "ReplaceButton");
		buttons->addWidget(findButton);
		buttons->addWidget(replaceButton);
		grid->addLayout(buttons, 2, 0, 1, 3);
		QCheckBox* showAdvanced = checkBox("Show advanced options", "ShowAdvancedOptionsCheckBox");
		grid->addWidget(showAdvanced, 3, 0, 1, 3);
		auto* advanced = new QGroupBox(this);
		advanced->setObjectName(QStringLiteral("AdvancedGroupBox"));
		advanced->setVisible(false);
		grid->addWidget(advanced, 4, 0, 1, 3);
		keysValsBoth = comboBox("KeysValsBothBox", {QStringLiteral("Keys"), QStringLiteral("Values"), QStringLiteral("Keys and values")});
		keysValsBoth->setCurrentIndex(2);
		recursive = checkBox("Recursive &search?", "RecursiveSearchBox", true);
		regex = checkBox("Use re&gular expressions?", "RegexBox", true);
		ignoreCase = checkBox("Ignore &case?", "IgnoreCaseCheckBox");
		matchExactly = checkBox("Match &exactly?", "MatchExactlyBox");
		matchExactly->setEnabled(false);
		math = checkBox("&Math expression", "MathBox");
		auto* form = new QFormLayout(advanced);
		form->addRow(QStringLiteral("Root"), root);
		form->addRow(QStringLiteral("Search in keys or values?"), keysValsBoth);
		for (QCheckBox* c : {recursive, regex, ignoreCase, matchExactly, math})
			form->addRow(c);
		connect(swap, &QPushButton::clicked, this, [this] {
			const QString text = find->text();
			find->setText(replace->text());
			replace->setText(text);
		});
		connect(showAdvanced, &QCheckBox::toggled, this, [this, showAdvanced, advanced](bool on) {
			showAdvanced->setText(on ? QStringLiteral("Hide advanced options") : QStringLiteral("Show advanced options"));
			advanced->setVisible(on);
			adjustSize();
		});
		connect(matchExactly, &QCheckBox::toggled, this, [this](bool on) {
			if (on)
				regex->setChecked(false);
			regex->setEnabled(!on);
		});
		connect(regex, &QCheckBox::toggled, this, [this](bool on) {
			if (on)
				matchExactly->setChecked(false);
			matchExactly->setEnabled(!on);
		});
		connect(math, &QCheckBox::toggled, this, [this](bool on) {
			if (on)
				previousKeysValsBoth = keysValsBoth->currentIndex();
			keysValsBoth->setCurrentIndex(on ? 1 : previousKeysValsBoth);
			keysValsBoth->setEnabled(!on);
		});
		connect(findButton, &QPushButton::clicked, this, [this] {
			tv->refresh();
			assignQueries(keysValsBoth->currentIndex());
			submit(findQuery);
		});
		connect(replaceButton, &QPushButton::clicked, this, [this] {
			assignQueries(1);
			const QString path = recursive->isChecked() ? QStringLiteral("(@%1)..*").arg(root->text()) : QLatin1Char('@') + root->text();
			submit((math->isChecked() ? QStringLiteral("var x = ") + findQuery : QStringLiteral("var x = %1[is_str(@)]").arg(path)) + QStringLiteral(";\nx = ")
				+ replaceQuery + QStringLiteral(";\nx"));
		});
		applyStyle(this);
	}

private:
	void submit(const QString& query)
	{
		tv->queryBox->setPlainText(query);
		tv->submitQueryButton->click();
		if (QTreeWidgetItem* top = tv->tree->topLevelItem(0))
			top->setExpanded(true);
	}

	// AssignFindReplaceQueries; keysOrValues: 0 keys, 1 values, 2 both
	void assignQueries(int keysOrValues)
	{
		const QString path = QLatin1Char('@') + root->text();
		const QString toFind = find->text();
		if (math->isChecked()) // an expression like "> 2" or "% 2 == 1"
		{
			static const QRegularExpression binop(QStringLiteral("[\\+\\-\\|&^%\\*/]|\\*\\*|//|[<>]=?|[=!]="));
			replaceQuery = binop.match(replace->text()).hasMatch() ? QStringLiteral("@ ") + replace->text() : replace->text();
			findQuery = QLatin1Char('(') + path + (recursive->isChecked() ? QStringLiteral(")..*[is_num(@)][@ ") : QStringLiteral(").*[is_num(@)][@ ")) + toFind + QLatin1Char(']');
			return;
		}
		auto backticks = [](QString s) { return s.replace(QLatin1Char('`'), QLatin1String("\\`")); };
		const QString escaped = backticks(regexEscape(toFind).replace(QLatin1Char('\\'), QLatin1String("\\\\")));
		const QString flags = ignoreCase->isChecked() ? QStringLiteral("g`(?i)") : QStringLiteral("g`");
		QString keys, op = QStringLiteral("=~");
		if (regex->isChecked())
			keys = flags + backticks(toFind) + QLatin1Char('`');
		else if (!matchExactly->isChecked())
			keys = flags + escaped + QLatin1Char('`');
		else if (ignoreCase->isChecked())
			keys = flags + QStringLiteral("\\A") + escaped + QStringLiteral("\\z`");
		else
		{
			keys = QLatin1Char('`') + backticks(toFind) + QLatin1Char('`');
			op = QStringLiteral("==");
		}
		const QString values = QStringLiteral("[str(@) ") + op + QLatin1Char(' ') + keys + QLatin1Char(']');
		replaceQuery = QStringLiteral("s_sub(@, ") + keys + QStringLiteral(", `") + backticks(replace->text()) + QStringLiteral("`)");
		const bool deep = recursive->isChecked();
		const QString inKeys = QLatin1Char('(') + path + (deep ? QStringLiteral(")..") : QStringLiteral(").")) + keys;
		const QString inValues = (deep ? QLatin1Char('(') + path + QStringLiteral(")..*") : path) + values;
		findQuery = keysOrValues == 0 ? inKeys : keysOrValues == 1 ? inValues : QStringLiteral("concat(\n    ") + inKeys + QStringLiteral(",\n    ") + inValues + QStringLiteral("\n)");
	}

	TreeViewer* tv;
	QLineEdit *find, *replace, *root;
	QComboBox* keysValsBoth;
	QCheckBox *recursive, *regex, *ignoreCase, *matchExactly, *math;
	int previousKeysValsBoth = 2;
	QString findQuery, replaceQuery;
};

void TreeViewer::openFindReplaceForm()
{
	if (!findReplaceForm)
		findReplaceForm = new FindReplaceForm(this);
	present(findReplaceForm);
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/SortForm.cs

class SortForm : public ToolForm
{
public:
	SortForm() : ToolForm("SortForm", "Sort JSON arrays")
	{
		auto* layout = new QFormLayout(this);
		path = lineEdit("PathTextBox");
		method = comboBox("SortMethodBox",
			{QStringLiteral("Default"), QStringLiteral("As strings (ignoring case)"), QStringLiteral("By index/key of each child"), QStringLiteral("By query on each child"),
				QStringLiteral("Shuffle")});
		query = lineEdit("QueryKeyIndexTextBox");
		query->setEnabled(false);
		multiple = checkBox("Path goes to &multiple arrays; sort each subarray", "IsMultipleArraysCheckBox");
		reverse = checkBox("&Biggest to smallest?", "ReverseOrderCheckBox");
		QPushButton* sort = button("Sort", "SortButton");
		layout->addRow(QStringLiteral("Path to array(s)"), path);
		layout->addRow(multiple);
		layout->addRow(reverse);
		layout->addRow(QStringLiteral("Sort method"), method);
		layout->addRow(QStringLiteral("Key/index/query"), query);
		layout->addRow(sort);
		connect(method, &QComboBox::currentIndexChanged, this, [this](int i) {
			query->setEnabled(i == 2 || i == 3);
			reverse->setEnabled(i != 4);
		});
		connect(sort, &QPushButton::clicked, this, [this] { sortClicked(); });
		applyStyle(this);
	}
	QLineEdit* path;

private:
	void sortClicked()
	{
		ParseResult r = tryParseJson(DocumentType::JSON, false, true);
		if (r.state == ParserState::FATAL || !r.json)
			return;
		const QString pathQuery = QLatin1Char('@') + path->text();
		JNodePtr at;
		try
		{
			at = remesParser.search(pathQuery, r.json);
		}
		catch (const std::exception& ex)
		{
			showMessage(QStringLiteral("Could not find json at the specified path (%1).\nGot the following error:\n%2").arg(pathQuery, prettifyException(ex)),
				QStringLiteral("Could not find json at that path"), true);
			return;
		}
		JFunc keyOf;
		if (const int m = method->currentIndex(); m == 2 || m == 3)
		{
			const QString text = m == 2 ? QStringLiteral("@[%1]").arg(query->text()) : query->text();
			try
			{
				const JNodePtr compiled = remesParser.compile(text);
				if (!RemesParser::canOperate(compiled))
					throw RemesPathError(QStringLiteral("the query must be a function of its input"));
				keyOf = [compiled](const JNodePtr& n) { return RemesParser::operate(compiled, n); };
			}
			catch (const std::exception& ex)
			{
				showMessage(QStringLiteral("Based on selected sort method, attempted to compile query \"%1\",\nbut got the following error:\n%2").arg(text, prettifyException(ex)),
					QStringLiteral("Failed to compile query for sorting"), true);
				return;
			}
		}
		if (!multiple->isChecked())
		{
			if (!sortOne(*at, keyOf))
				return;
		}
		else if (at->isIterable())
		{
			for (const JNodePtr& child : at->arr)
				if (!sortOne(*child, keyOf))
					return;
			for (const auto& kv : at->obj)
				if (!sortOne(*kv.second, keyOf))
					return;
		}
		else
		{
			showMessage(QStringLiteral("JSON at the specified path must be object or array, got type %1").arg(formatDtype(typeOf(at))),
				QStringLiteral("JSON at specified path must be object or array"), true);
			return;
		}
		reformatFileWithJson(r.json, r.documentType == DocumentType::JSONL ? Formatter(toJsonLinesFromSettings) : Formatter(prettyPrintFromSettings), r.usesSelections);
	}

	// SortSingleJson
	bool sortOne(JNode& json, const JFunc& keyOf)
	{
		if (!json.isArray())
		{
			showMessage(QStringLiteral("Can only sort arrays, got JSON of type %1").arg(formatDtype(static_cast<int>(json.type))), QStringLiteral("Can only sort arrays"), true);
			return false;
		}
		try
		{
			std::vector<JNodePtr>& arr = json.arr;
			switch (method->currentIndex())
			{
			case 0:
				sortNodes(arr);
				break;
			case 1:
			{
				QCollator collator;
				collator.setCaseSensitivity(Qt::CaseInsensitive);
				std::vector<std::pair<QString, JNodePtr>> keyed;
				for (const JNodePtr& n : arr)
					keyed.emplace_back(n->toString(), n);
				std::stable_sort(keyed.begin(), keyed.end(), [&](const auto& a, const auto& b) { return collator.compare(a.first, b.first) < 0; });
				for (size_t i = 0; i < arr.size(); i++)
					arr[i] = keyed[i].second;
				break;
			}
			case 4:
				std::shuffle(arr.begin(), arr.end(), *QRandomGenerator::global());
				break;
			default:
			{
				std::vector<std::pair<JNodePtr, JNodePtr>> keyed;
				for (const JNodePtr& n : arr)
					keyed.emplace_back(keyOf(n), n);
				std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return compareNodes(*a.first, *b.first) < 0; });
				for (size_t i = 0; i < arr.size(); i++)
					arr[i] = keyed[i].second;
				break;
			}
			}
			if (reverse->isChecked() && reverse->isEnabled())
				std::reverse(arr.begin(), arr.end());
		}
		catch (const std::exception& ex)
		{
			showMessage(QStringLiteral("While sorting an array, got the following error:\n%1").arg(prettifyException(ex)), QStringLiteral("Error while sorting array"), true);
			return false;
		}
		return true;
	}

	QComboBox* method;
	QLineEdit* query;
	QCheckBox *multiple, *reverse;
	RemesParser remesParser;
};

QPointer<SortForm> g_sortForm;

void openSortForm(const QString& path)
{
	if (!g_sortForm)
		g_sortForm = new SortForm();
	g_sortForm->path->setText(path);
	present(g_sortForm);
}

// ---------------------------------------------------------------------------------------------------------------
// Main.cs: JSON schemas

struct CachedSchema
{
	QDateTime modified;
	ValidationFunc validate;
};
QHash<QString, CachedSchema> g_schemaCache;
std::vector<std::pair<QString, std::vector<Regex>>> g_schemaPatterns; // schemasToFnamePatterns

// SchemaCache.Get and TryAdd; null when the schema cannot be used
ValidationFunc schemaValidator(const QString& path)
{
	const QDateTime modified = QFileInfo(path).lastModified();
	if (const auto it = g_schemaCache.constFind(path); it != g_schemaCache.constEnd() && it->modified == modified)
		return it->validate;
	QString text;
	if (!readConfigFile(path, &text))
	{
		showMessage(QStringLiteral("No schema exists at path %1.").arg(path), QStringLiteral("No schema exists at path %1.").arg(path), true);
		return nullptr;
	}
	JNodePtr schema;
	try
	{
		schema = JsonParser(LoggerLevel::JSON5).parse(text);
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("While trying to parse the schema at path %1, the following error occurred:\n%2").arg(path, prettifyException(ex)),
			QStringLiteral("Error while trying to parse schema"), true);
		return nullptr;
	}
	try
	{
		ValidationFunc f = compileValidationFunc(schema, settings().integer("max_schema_validation_problems"));
		g_schemaCache[path] = {modified, f};
		return f;
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("While compiling schema for file \"%1\", got exception:\n%2").arg(path, prettifyException(ex)),
			QStringLiteral("Error while compiling JSON schema"), true);
		return nullptr;
	}
}

// ValidateJson
void validateJson(const QString& schemaPath, bool messageOnSuccess, bool ignoreSelections, bool wasAutotriggered)
{
	ParseResult r = tryParseJson(DocumentType::JSON, wasAutotriggered, true, false, ignoreSelections);
	const QString fname = currentFname();
	if (r.state == ParserState::FATAL || !r.json)
	{
		reloadErrorFormIfOpen(fname, wasAutotriggered);
		return;
	}
	QString path = schemaPath;
	if (path.isEmpty())
	{
		QFileDialog dlg(mainWindow(), QStringLiteral("Select JSON schema file to validate against"), QFileInfo(fname).absolutePath(),
			QStringLiteral("JSON files (*.json);;All files (*)"));
		dlg.setObjectName(QStringLiteral("JsonToolsSchemaFile"));
		dlg.setFileMode(QFileDialog::ExistingFile);
		if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty())
			return;
		path = dlg.selectedFiles().constFirst();
	}
	const ValidationFunc validator = schemaValidator(path);
	if (!validator)
		return;
	std::vector<JsonLint> problems;
	bool validates;
	try
	{
		validates = validator(r.json, problems);
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("While validating JSON against the schema at path %1, the following error occurred:\n%2").arg(path, prettifyException(ex)),
			QStringLiteral("Error while validating JSON against schema"), true);
		return;
	}
	JsonFileInfo* info = infoFor(fname);
	if (!info)
		info = &addJsonForFile(fname, r.json);
	info->validatingSchema = path;
	info->lints.insert(info->lints.end(), problems.begin(), problems.end());
	info->hasLints = true;
	reloadErrorFormIfOpen(fname, wasAutotriggered);
	setStatusBarSection(r.state, fname, *info, r.documentType, static_cast<int>(info->lints.size()));
	if (!validates && !problems.empty())
	{
		if (!wasAutotriggered)
			goToLegalPos(problems[0].pos);
		showMessage(QStringLiteral("The JSON in file %1 DOES NOT validate against the schema at path %2. Problem 1 of %3:\n%4")
						.arg(fname, path, QString::number(problems.size()), problems[0].toString()),
			QStringLiteral("Validation failed..."), true);
		return;
	}
	if (messageOnSuccess)
		showMessage(QStringLiteral("The JSON in file %1 validates against the schema at path %2.").arg(fname, path), QStringLiteral("Validation succeeded!"));
}

void cmdValidate()
{
	validateJson(QString(), true, false, false);
}

void generateJsonSchema()
{
	ParseResult r = tryParseJson(DocumentType::JSON, false, true);
	if (r.state == ParserState::FATAL || !r.json)
		return;
	JNodePtr schema;
	try
	{
		schema = getSchema(*r.json);
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("Could not generate a JSON schema. Got the following error:\n%1").arg(prettifyException(ex)), QStringLiteral("JSON schema generation error"), true);
		return;
	}
	prettyPrintJsonInNewFile(schema);
}

bool g_warnAboutPatterns = true;

// GenerateRandomJson: from the document as a schema, or from the schema of the document
void generateRandomJson()
{
	ParseResult r = tryParseJson(DocumentType::JSON, false, true);
	if (r.state == ParserState::FATAL || !r.json)
		return;
	auto random = [](const JNodePtr& schema) {
		return randomJson(schema, settings().integer("minArrayLength"), settings().integer("maxArrayLength"), settings().flag("extended_ascii_strings"),
			settings().flag("generate_random_patterns"));
	};
	JNodePtr json;
	try
	{
		json = random(r.json);
		if (settings().flag("generate_random_patterns") && g_warnAboutPatterns)
		{
			QStringList errors;
			for (const auto& [regex, message] : incompatiblePatterns(r.json))
				errors << QStringLiteral("Regex: %1\nError message:\n%2").arg(regex, message);
			if (!errors.isEmpty()
				&& !askYesNo(QStringLiteral("Select \"No\" to stop seeing these messages.\nSome regular expressions (\"patternProperties\" keys or \"pattern\" values) in this schema could not be used to generate random strings from regex.\nBelow are the (regex, error message) pairs:\n%1")
								 .arg(errors.join(QStringLiteral("\n------------\n"))),
					QStringLiteral("Schema contained regular expressions that can't be used to generate random strings")))
				g_warnAboutPatterns = false;
		}
	}
	catch (const std::exception&)
	{
		try
		{
			json = random(getSchema(*r.json));
		}
		catch (const std::exception& ex)
		{
			showMessage(QStringLiteral("While trying to generate random JSON from this schema, got an error:\n%1").arg(prettifyException(ex)),
				QStringLiteral("Error while generating random JSON from schema"), true);
			return;
		}
	}
	prettyPrintJsonInNewFile(json);
}

// WriteSchemasToFnamePatternsFile
void writeSchemasToFnamePatternsFile()
{
	const QString path = configFile("schemasToFnamePatterns.json");
	if (QFileInfo(path).size() > 0)
		return;
	writeConfigFile(path,
		QStringLiteral("// this file determines when automatic JSON validation should be performed\n"
					   "// each key must be the filename of a JSON schema file\n"
					   "// each value must be a non-empty list of valid regular expressions (e.g., [\"blah.*\\\\.txt\"])\n"
					   "// thus, if this file contained {\"/path/to/foo_schema.json\": [\"blah.*\\\\.txt\"]}\n"
					   "// it would automatically perform validation using \"/path/to/foo_schema.json\" whenever a \".txt\" file with the substring \"blah\" in its name was opened.\n"
					   "{\n}\n"));
}

// ParseSchemasToFnamePatternsFile
void parseSchemasToFnamePatternsFile()
{
	writeSchemasToFnamePatternsFile();
	g_schemaPatterns.clear();
	QString text;
	if (!readConfigFile(configFile("schemasToFnamePatterns.json"), &text))
		return;
	JNodePtr json;
	try
	{
		json = JsonParser(LoggerLevel::JSON5).parse(text);
	}
	catch (const std::exception& ex)
	{
		showMessage(QStringLiteral("Failed to parse schemasToFnamePatterns.json. Got error\n%1").arg(prettifyException(ex)),
			QStringLiteral("Couldn't parse schemasToFnamePatterns.json"), true);
		return;
	}
	static const ValidationFunc validate = compileValidationFunc(
		JsonParser(LoggerLevel::JSON5).parse(QStringLiteral("{\"type\":\"object\",\"patternProperties\":{\".+\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"minItems\":1}}}")), 10);
	std::vector<JsonLint> lints;
	if (!validate(json, lints) && !lints.empty())
	{
		QStringList messages;
		for (const JsonLint& l : lints)
			messages << l.toString();
		showMessage(QStringLiteral("schemasToFnamePatterns.json must be an object mapping filenames to non-empty arrays of valid regexes (strings).\nThere were the following validation problem(s):\n%1")
						.arg(messages.join(QLatin1Char('\n'))),
			QStringLiteral("schemasToFnamePatterns.json badly formatted"), true);
		return;
	}
	for (const auto& [schemaFile, patterns] : json->obj)
	{
		if (!schemaValidator(schemaFile))
			continue;
		std::vector<Regex> regexes;
		for (const JNodePtr& p : patterns->arr)
		{
			try
			{
				regexes.push_back(makeRegex(p->strValue));
			}
			catch (const std::exception& ex)
			{
				showMessage(QStringLiteral("While testing all the regexes associated with file %1,\nregular expression %2 failed to compile due to an error:\n%3")
								.arg(schemaFile, p->strValue, prettifyException(ex)),
					QStringLiteral("Regex did not compile (in schemasToFnamePatterns.json)"), true);
			}
		}
		if (!regexes.empty())
			g_schemaPatterns.emplace_back(schemaFile, std::move(regexes));
	}
}

void mapSchemasToFnamePatterns()
{
	writeSchemasToFnamePatternsFile();
	openDocument(configFile("schemasToFnamePatterns.json"));
}

// ValidateIfFilenameMatches
bool validateIfFilenameMatches(const QString& fname, bool wasAutotriggered)
{
	if (wasAutotriggered && docLength() > settings().number("max_file_size_MB_slow_actions") * 1e6)
		return false;
	for (const auto& [schemaFile, patterns] : g_schemaPatterns)
		for (const Regex& re : patterns)
			if (regexIsMatch(re, fname))
			{
				const QString schema = schemaFile; // validating may show messages, and the patterns change under it
				validateJson(schema, false, true, wasAutotriggered);
				return true;
			}
	return false;
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/RegexSearchForm.cs

class RegexSearchForm : public ToolForm
{
public:
	RegexSearchForm() : ToolForm("RegexSearchForm", "Regex search to JSON")
	{
		auto* layout = new QFormLayout(this);
		regex = lineEdit("RegexTextBox");
		ignoreCase = checkBox("Ignore case?", "IgnoreCaseCheckBox", true);
		fullMatch = checkBox("Include full match text as first item?", "IncludeFullMatchAsFirstItemCheckBox");
		numberColumns = lineEdit("ColumnsToParseAsNumberTextBox");
		parseAsCsv = checkBox("Parse as CSV?", "ParseAsCsvCheckBox");
		delimiter = lineEdit("DelimiterTextBox", ",");
		delimiter->setMaxLength(2);
		quote = lineEdit("QuoteCharTextBox", "\"");
		quote->setMaxLength(1);
		newline = comboBox("NewlineComboBox", {QStringLiteral("CR LF"), QStringLiteral("LF"), QStringLiteral("CR")});
		nColumns = lineEdit("NColumnsTextBox");
		header = comboBox("HeaderHandlingComboBox", {QStringLiteral("Skip header"), QStringLiteral("Include header"), QStringLiteral("Use header as keys")});
		QPushButton* search = button("Search", "SearchButton");
		layout->addRow(QStringLiteral("Enter a regex"), regex);
		layout->addRow(ignoreCase);
		layout->addRow(fullMatch);
		layout->addRow(QStringLiteral("Groups to parse as number (int array)"), numberColumns);
		layout->addRow(parseAsCsv);
		layout->addRow(QStringLiteral("Delimiter"), delimiter);
		layout->addRow(QStringLiteral("Quote character"), quote);
		layout->addRow(QStringLiteral("Newline"), newline);
		layout->addRow(QStringLiteral("Number of columns"), nColumns);
		layout->addRow(QStringLiteral("Header handling"), header);
		layout->addRow(search);
		connect(parseAsCsv, &QCheckBox::toggled, this, [this](bool on) {
			showCsvRows(on);
			if (!setting && on && settings().flag("auto_try_guess_csv_delim_newline"))
				guess(true);
		});
		connect(search, &QPushButton::clicked, this, [this] { searchClicked(); });
		connect(regex, &QLineEdit::returnPressed, this, [this] { searchClicked(); });
		showCsvRows(false);
		applyStyle(this);
	}

	// GrabFocus
	void grab()
	{
		present(this);
		treeInRegexMode();
		regex->setFocus();
	}

	// TrySniffCommonDelimsAndEols and SetCsvSettingsFromEolNColumnsDelim
	void guess(bool onlyWhenFound)
	{
		const QString text = sliceOf(0, std::min(docLength(), CSV_MAX_CHARS_TO_SNIFF * 12 / 10));
		const qsizetype crlf = text.count(QStringLiteral("\r\n"));
		const qsizetype cr = text.count(QLatin1Char('\r')) - crlf, lf = text.count(QLatin1Char('\n')) - crlf;
		const int eol = cr > crlf && cr > lf ? 2 : lf > cr && lf > crlf ? 1 : 0;
		static const char* const eols[] = {"\r\n", "\n", "\r"};
		int columns = -1;
		QChar found;
		for (const QChar d : {QLatin1Char(','), QLatin1Char('\t')})
		{
			columns = sniffCsv(text, QString::fromLatin1(eols[eol]), d, QLatin1Char('"'));
			if (columns >= 2)
			{
				found = d;
				break;
			}
		}
		if (columns < 2 && onlyWhenFound)
			return;
		setting = true;
		parseAsCsv->setChecked(columns >= 2);
		setting = false;
		if (columns < 2)
			return;
		nColumns->setText(QString::number(columns));
		delimiter->setText(csvCleanChar(found));
		quote->setText(QStringLiteral("\""));
		newline->setCurrentIndex(eol);
	}

private:
	void showCsvRows(bool on)
	{
		auto* layout = static_cast<QFormLayout*>(this->layout());
		for (QWidget* w : std::initializer_list<QWidget*>{delimiter, quote, newline, nColumns, header})
			layout->setRowVisible(w, on);
		for (QWidget* w : std::initializer_list<QWidget*>{regex, ignoreCase, fullMatch})
			w->setEnabled(!on);
		adjustSize();
	}

	// GetTreeViewInRegexMode
	static bool treeInRegexMode()
	{
		if (!g_tree || !treeVisible() || g_tree->fname != currentFname())
			openJsonTree(DocumentType::REGEX);
		else
			g_tree->documentTypeComboBox->setCurrentIndex(3);
		return g_tree && g_tree->fname == currentFname() && treeVisible();
	}

	// SearchButton_Click
	void searchClicked()
	{
		if (!treeInRegexMode())
			return;
		QString numbers;
		if (!numberColumns->text().trimmed().isEmpty())
		{
			JsonParser parser(LoggerLevel::JSON5, false, false);
			const JNodePtr arr = parser.parse(numberColumns->text());
			if (parser.fatal() || !arr->isArray() || arr->arr.empty()
				|| std::any_of(arr->arr.begin(), arr->arr.end(), [](const JNodePtr& n) { return n->type != Dtype::INT; }))
				showMessage(QStringLiteral("Columns to parse as number must be a nonempty JSON array of integers"),
					QStringLiteral("Columns to parse as number must be array of integers"), true);
			else
			{
				const QString text = arr->toString();
				numbers = QStringLiteral(", ") + text.mid(1, text.size() - 2);
			}
		}
		if (parseAsCsv->isChecked())
		{
			static const char* const eols[] = {"`\\r\\n`", "`\\n`", "`\\r`"};
			static const char headers[] = {'n', 'h', 'd'};
			const QString delim = delimiter->text() == QLatin1String("\\t") ? QStringLiteral("`\\t`") : stringToBacktickString(delimiter->text());
			g_tree->queryBox->setPlainText(QStringLiteral("s_csv(@, ") + nColumns->text() + QStringLiteral(", ") + delim + QStringLiteral(", ")
				+ QString::fromLatin1(eols[newline->currentIndex()]) + QStringLiteral(", ") + stringToBacktickString(quote->text()) + QStringLiteral(", ")
				+ QLatin1Char(headers[header->currentIndex()]) + numbers + QLatin1Char(')'));
		}
		else
			g_tree->queryBox->setPlainText(QStringLiteral("s_fa(@, ")
				+ stringToBacktickString((ignoreCase->isChecked() ? QStringLiteral("(?i)") : QStringLiteral("(?-i)")) + regex->text()) + QStringLiteral(", ")
				+ (fullMatch->isChecked() ? QStringLiteral("true") : QStringLiteral("false")) + numbers + QLatin1Char(')'));
		g_tree->submitQueryButton->click();
	}

	QLineEdit *regex, *numberColumns, *delimiter, *quote, *nColumns;
	QCheckBox *ignoreCase, *fullMatch, *parseAsCsv;
	QComboBox *newline, *header;
	bool setting = false;
};

QPointer<RegexSearchForm> g_regexSearchForm;

// RegexSearchToJson
void regexSearchToJson()
{
	if (g_regexSearchForm && g_regexSearchForm->isActiveWindow())
	{
		host().sci(SCI_GRABFOCUS);
		return;
	}
	if (!g_regexSearchForm)
		g_regexSearchForm = new RegexSearchForm();
	g_regexSearchForm->grab();
	if (settings().flag("auto_try_guess_csv_delim_newline"))
		g_regexSearchForm->guess(false);
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/GrepperForm.cs

QString g_grepperFname; // the document with the results: grepperForm.tv.fname

bool isGrepperFile(const QString& fname)
{
	return !g_grepperFname.isEmpty() && fname == g_grepperFname;
}

class GrepperForm : public ToolForm
{
public:
	GrepperForm()
		: ToolForm("GrepperForm", "JSON from files and APIs"),
		  grepper(jsonParserFromSettings(), QByteArray("JsonTools NotePadLX plugin v") + NPLX_PORT_INFO.version)
	{
		auto* columns = new QHBoxLayout(this);
		auto* apis = new QGroupBox(QStringLiteral("Get JSON from APIs"), this);
		auto* apiLayout = new QVBoxLayout(apis);
		auto* urlsLabel = new QLabel(QStringLiteral("Enter URLs of APIs you want to request JSON from (one per line or as JSON array)"), apis);
		urlsLabel->setWordWrap(true);
		urls = new QPlainTextEdit(apis);
		urls->setObjectName(QStringLiteral("UrlsBox"));
		urls->setTabChangesFocus(true);
		urls->setLineWrapMode(QPlainTextEdit::NoWrap);
		QPushButton* send = button("Send &API requests", "SendRequestsButton");
		apiLayout->addWidget(urlsLabel);
		apiLayout->addWidget(urls, 1);
		apiLayout->addWidget(send);
		auto* files = new QGroupBox(QStringLiteral("Get JSON from local files"), this);
		auto* fileLayout = new QVBoxLayout(files);
		patterns = new QPlainTextEdit(QStringLiteral("*.json"), files);
		patterns->setObjectName(QStringLiteral("SearchPatternsBox"));
		patterns->setTabChangesFocus(true);
		recursive = checkBox("&Search in subdirectories?", "RecursiveSearchCheckBox");
		QPushButton* choose = button("&Choose directory...", "ChooseDirectoriesButton");
		directories = comboBox("DirectoriesVisitedBox", {QStringLiteral("Previously visited directories...")});
		directories->setEditable(true);
		directories->setInsertPolicy(QComboBox::NoInsert);
		directories->setMinimumContentsLength(28);
		directories->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		QPushButton* search = button("Search directories", "SearchDirectoriesButton");
		fileLayout->addWidget(new QLabel(QStringLiteral("Enter search pattern(s)\n(one per line)"), files));
		fileLayout->addWidget(patterns, 1);
		fileLayout->addWidget(recursive);
		fileLayout->addWidget(choose);
		fileLayout->addWidget(directories);
		fileLayout->addWidget(search);
		auto* found = new QGroupBox(QStringLiteral("Choose files and URLs"), this);
		auto* foundLayout = new QVBoxLayout(found);
		filesFound = new QListWidget(found);
		filesFound->setObjectName(QStringLiteral("FilesFoundBox"));
		filesFound->setSelectionMode(QAbstractItemView::ExtendedSelection);
		QPushButton* remove = button("&Remove selected files", "RemoveSelectedFilesButton");
		QPushButton* view = button("View results in &buffer", "ViewResultsButton");
		QPushButton* errors = button("View &errors", "ViewErrorsButton");
		QPushButton* docsButton = button("&Documentation", "DocsButton");
		foundLayout->addWidget(filesFound, 1);
		for (QPushButton* b : {remove, view, errors, docsButton})
			foundLayout->addWidget(b);
		columns->addWidget(apis, 1);
		columns->addWidget(files, 1);
		columns->addWidget(found, 1);
		resize(820, 420);

		QString text;
		if (readConfigFile(configFile("JsonTools directories visited.txt"), &text))
			for (const QString& d : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
				addDirectory(d);
		if (readConfigFile(configFile("JsonTools urls queried.txt"), &text))
		{
			urlsQueried = text.remove(QLatin1Char('\r')).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
			urls->setPlainText(urlsQueried.join(QLatin1Char('\n')));
		}
		connect(send, &QPushButton::clicked, this, [this] { sendRequests(); });
		connect(choose, &QPushButton::clicked, this, [this] {
			const QString last = directories->count() > 1 ? directories->itemText(directories->count() - 1) : QDir::homePath();
			const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Choose folder to find JSON files in"), last);
			if (dir.isEmpty())
				return;
			addDirectory(dir);
			directories->setEditText(dir);
		});
		connect(search, &QPushButton::clicked, this, [this] { searchDirectory(); });
		connect(directories->lineEdit(), &QLineEdit::returnPressed, this, [this] {
			if (QFileInfo(directories->currentText()).isDir())
				searchDirectory();
		});
		connect(remove, &QPushButton::clicked, this, [this] { removeSelected(); });
		connect(view, &QPushButton::clicked, this, [this] { viewResults(); });
		connect(errors, &QPushButton::clicked, this, [this] {
			if (grepper.exceptions->length() == 0)
				showMessage(QStringLiteral("No exceptions! \U0001f600"), QStringLiteral("No errors while searching documents"));
			else
				prettyPrintJsonInNewFile(grepper.exceptions->copy());
		});
		connect(docsButton, &QPushButton::clicked, this,
			[] { nplx::openUrl("https://github.com/molsonkiko/JsonToolsNppPlugin/blob/main/docs/README.md#get-json-from-files-and-apis"); });
		grepper.progress = [this](const JsonGrepper::Progress& p) { showProgress(p); };
		grepper.finished = [this] {
			delete progressDialog;
			unsetCursor();
			addFilesToFilesFound();
		};
		grepper.tooMuchText = [](qint64 length, qint64 max) {
			showMessage(QStringLiteral("The total length of text (%1) to be parsed exceeded the maximum length (%2)").arg(length).arg(max), QStringLiteral("Too much text to parse"), true);
		};
		applyStyle(this);
		search->setFocus();
	}

	~GrepperForm() override
	{
		grepper.finished = nullptr;
		if (directories->count() > 1)
		{
			QString text;
			for (int i = 1; i < directories->count(); i++)
				text += directories->itemText(i) + QLatin1Char('\n');
			writeConfigFile(configFile("JsonTools directories visited.txt"), text);
		}
		if (!urlsQueried.isEmpty())
			writeConfigFile(configFile("JsonTools urls queried.txt"), urlsQueried.join(QLatin1Char('\n')) + QLatin1Char('\n'));
	}

private:
	void addDirectory(const QString& dir)
	{
		if (!QFileInfo(dir).isDir() || directories->findText(dir, Qt::MatchExactly | Qt::MatchCaseSensitive) >= 0)
			return;
		directories->addItem(dir);
		if (directories->count() > 11)
			directories->removeItem(1);
	}

	void sendRequests()
	{
		if (grepper.isBusy())
			return;
		QStringList list;
		try
		{
			for (const JNodePtr& n : asArray(JsonParser(LoggerLevel::JSON5).parse(urls->toPlainText())).arr)
				list << asString(n);
		}
		catch (const std::exception&)
		{
			list = urls->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
		}
		grepper.getJsonFromApis(list);
	}

	void searchDirectory()
	{
		const QString dir = directories->currentText();
		if (grepper.isBusy() || !QFileInfo(dir).isDir())
			return;
		addDirectory(dir);
		setCursor(Qt::BusyCursor);
		grepper.grep(QDir::cleanPath(dir), recursive->isChecked(), patterns->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts));
	}

	void showProgress(const JsonGrepper::Progress& p)
	{
		if (!progressDialog)
		{
			progressDialog = new QProgressDialog(this);
			progressDialog->setObjectName(QStringLiteral("GrepperFormProgressBar"));
			progressDialog->setAutoClose(false);
			progressDialog->setAutoReset(false);
			progressDialog->setMinimumDuration(0);
			progressDialog->setRange(0, 1000);
			connect(progressDialog, &QProgressDialog::canceled, this, [this] { grepper.cancel(); });
		}
		auto mb = [](qint64 n) { return QString::number(n / 1e6, 'f', 3); };
		progressDialog->setWindowTitle(p.parsing ? QStringLiteral("JSON parsing in progress") : QStringLiteral("File reading in progress"));
		progressDialog->setLabelText(p.parsing
				? QStringLiteral("File reading complete.\nNow parsing %1 documents with combined length of about %2 MB\n\n%3 MB of %2 MB parsed").arg(QString::number(p.files), mb(p.total), mb(p.done))
				: QStringLiteral("Now reading %1 files with a combined length of about %2 MB\n\n%3 of %1 files read").arg(QString::number(p.files), mb(p.bytes), QString::number(p.done)));
		progressDialog->setValue(p.total ? static_cast<int>(p.done * 1000 / p.total) : 0);
	}

	// AddFilesToFilesFound
	void addFilesToFilesFound()
	{
		QSet<QString> listed;
		for (int i = 0; i < filesFound->count(); i++)
			listed << filesFound->item(i)->text();
		for (const auto& kv : grepper.fnameJsons->obj)
		{
			if (!listed.contains(kv.first))
				filesFound->addItem(kv.first);
			if ((kv.first.startsWith(QLatin1String("http://")) || kv.first.startsWith(QLatin1String("https://"))) && !urlsQueried.contains(kv.first))
			{
				urlsQueried << kv.first;
				if (urlsQueried.size() > 10)
					urlsQueried.removeFirst();
			}
		}
	}

	void viewResults()
	{
		if (grepper.isBusy())
			return;
		const JNodePtr json = grepper.fnameJsons;
		prettyPrintJsonInNewFile(json);
		g_grepperFname = currentFname();
		ensureTree();
		JsonFileInfo& info = addJsonForFile(g_grepperFname, json);
		info.documentType = DocumentType::JSON;
		info.hasTree = true;
		g_tree->display(g_grepperFname, json, DocumentType::JSON);
	}

	void removeSelected()
	{
		if (grepper.isBusy())
			return;
		for (QListWidgetItem* item : filesFound->selectedItems())
		{
			grepper.fnameJsons->remove(item->text());
			delete item;
		}
		JsonFileInfo* info = g_grepperFname.isEmpty() ? nullptr : infoFor(g_grepperFname);
		if (!info)
			return;
		// the document with the results follows
		const std::wstring open = currentFname().toStdWString(), results = g_grepperFname.toStdWString();
		host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(results.c_str()));
		if (currentFname() != g_grepperFname)
			return;
		reformatFileWithJson(grepper.fnameJsons, prettyPrintFromSettings, false);
		if (g_tree && g_tree->fname == g_grepperFname)
			g_tree->submitQuery();
		host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(open.c_str()));
	}

	QPlainTextEdit *urls, *patterns;
	QCheckBox* recursive;
	QComboBox* directories;
	QListWidget* filesFound;
	QStringList urlsQueried;
	QPointer<QProgressDialog> progressDialog;
	JsonGrepper grepper;
};

QPointer<GrepperForm> g_grepperForm;

void openGrepperForm()
{
	if (!g_grepperForm)
		g_grepperForm = new GrepperForm();
	present(g_grepperForm);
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
		for (QDialog* d : openForms())
			applyStyle(d);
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
	CmdGrepper,
	CmdSort,
	CmdSettings,
	CmdSep2,
	CmdValidate,
	CmdSchemaPatterns,
	CmdGenerateSchema,
	CmdRandomJson,
	CmdSepTests,
	CmdRunTests,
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
	CmdSep6,
	CmdRegexSearch,
	CmdSep7,
	CmdRecentQueries,
	CmdCount
};

FuncItem g_funcs[CmdCount];
ShortcutKey g_keys[6];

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
		"A JSON parser, linter, pretty-printer, compressor and tree viewer, with RemesPath queries,\n"
		"JSON Lines, JSON5, INI and YAML, JSON schemas, random JSON, CSV, and JSON from files and APIs.",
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

void cmdSort()
{
	openSortForm(pathToPosition(KeyStyle::RemesPath, DEFAULT_PATH_SEPARATOR, -1));
}

// Tests/TestRunner.cs
void cmdRunTests()
{
	newFile();
	const QString header = QStringLiteral("Test results for JsonTools v%1 on NotePadLX\nTests started at %2\n")
							   .arg(QString::fromLatin1(NPLX_PORT_INFO.version), QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
	setDocumentText(header + runTests(pluginDir() + QStringLiteral("/tests/cases.json")));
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
	setCommand(CmdGrepper, "&Get JSON from files and APIs", guarded<openGrepperForm>, key(5, 'G'));
	setCommand(CmdSort, "Sort arra&ys", guarded<cmdSort>);
	setCommand(CmdSettings, "&Settings", openSettings, key(4, 'S'));
	setCommand(CmdSep2, "---", nullptr);
	setCommand(CmdValidate, "&Validate JSON against JSON schema", guarded<cmdValidate>);
	setCommand(CmdSchemaPatterns, "Validate &files with JSON schema if name matches pattern", guarded<mapSchemasToFnamePatterns>);
	setCommand(CmdGenerateSchema, "Generate sc&hema from JSON", guarded<generateJsonSchema>);
	setCommand(CmdRandomJson, "Generate &random JSON from schema", guarded<generateRandomJson>);
	setCommand(CmdSepTests, "---", nullptr);
	setCommand(CmdRunTests, "Run &tests", guarded<cmdRunTests>);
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
	setCommand(CmdSep6, "---", nullptr);
	setCommand(CmdRegexSearch, "Rege&x search to JSON", guarded<regexSearchToJson>);
	setCommand(CmdSep7, "---", nullptr);
	setCommand(CmdRecentQueries, "Get recent RemesPath queries", guarded<getRecentRemesPathQueries>);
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
	if (const JsonFileInfo* info = infoFor(fname);
		info && (info->documentType == DocumentType::INI || info->documentType == DocumentType::REGEX || info->usesSelections))
		return;
	if (validateIfFilenameMatches(fname, true))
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
	parseSchemasToFnamePatternsFile();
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
	if (!settings().flag("auto_validate") && !g_schemaPatterns.empty())
		QTimer::singleShot(0, mainWindow(), [newFname] { // not while the document is being shown: it may show a message
			if (currentFname() == newFname)
				validateIfFilenameMatches(newFname, false);
		});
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
		if (closed == g_grepperFname)
			g_grepperFname.clear();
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
		if (newName == configFile("schemasToFnamePatterns.json"))
			QTimer::singleShot(0, mainWindow(), [] { parseSchemasToFnamePatternsFile(); });
		if (oldName == newName)
			break;
		if (g_grepperFname == oldName)
			g_grepperFname = newName;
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
		for (QDialog* d : openForms())
			applyStyle(d);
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
		delete g_grepperForm; // ends its search
		for (QDialog* d : openForms())
			d->close();
		if (g_recentQueriesLoaded)
			storeRecentQueries();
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
