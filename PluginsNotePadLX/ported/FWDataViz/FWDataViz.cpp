// NotePadLX port of Fixed Width Data Visualizer (FWDataViz) 2.6.7 by Shriprem. GNU GPL v3.
//
// Fixed-width data files shown with a colour per field: file types (record types and their field widths) and themes
// defined in ini files, the record and field under the caret on a panel, jumping and hopping between fields, field copy
// and paste with padding, foldable record blocks, the file type detected from the first lines.
//
// NPLX: a rewrite in Qt of upstream's Win32 plugin (VisualizerPanel, ConfigIO, PreferencesDialog, JumpToField), its
// configuration files kept (FWDataViz/Visualizer.ini, Themes.ini, FieldTypes.ini, FoldStructs.ini, Preferences.ini
// in the plugins' configuration folder, copied from the defaults at the first start):
//   - the metadata editors (file types, themes, fold structures, field types) are not taken over: their menu items
//     open the ini files in the editor; saved, they are read again
//   - not taken over: the data extraction dialog, the export and import of definitions, the caret flash
//   - the sample files: the small ones (the "real data" ones of upstream's package are 17 MB)
//   - the visualization is drawn in the active view (upstream: in both views)

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <map>
#include <regex>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "menuCmdID.h"

using nplx::host;
using std::string;
using std::vector;

namespace
{
const char* const kPluginName = "Fixed-width Data Visualizer";
const char* const kVersion = "2.6.7";
constexpr int FW_LINE_MAX_LENGTH = 32767;
constexpr int FW_STYLE_THEMES_START_INDEX = STYLE_LASTPREDEFINED + 1;
constexpr int FW_STYLE_THEMES_MAX_ITEMS = 200;
constexpr int FW_STYLE_FIELDS_MIN_INDEX = FW_STYLE_THEMES_START_INDEX + 36;
constexpr int ADFT_MAX = 3;
constexpr int FOLDING_MARGIN = 3;

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

QString pluginDir()
{
	Dl_info info;
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
}

LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) { return host().sci(msg, w, l); }

// ---- ini files (upstream: GetPrivateProfileString), UTF-8

class Ini
{
public:
	void load(const QString& path)
	{
		_path = path;
		_values.clear();
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			return;
		QByteArray bytes = f.readAll();
		if (bytes.startsWith("\xEF\xBB\xBF"))
			bytes.remove(0, 3);
		string section;
		for (QByteArray line : bytes.split('\n'))
		{
			line = line.trimmed();
			if (line.isEmpty() || line.startsWith(';'))
				continue;
			if (line.startsWith('[') && line.endsWith(']'))
			{
				section = line.mid(1, line.size() - 2).toStdString();
				_order.push_back(section);
				continue;
			}
			const int eq = line.indexOf('=');
			if (eq <= 0)
				continue;
			QByteArray value = line.mid(eq + 1).trimmed();
			if (value.size() >= 2 && ((value.startsWith('"') && value.endsWith('"')) || (value.startsWith('\'') && value.endsWith('\''))))
				value = value.mid(1, value.size() - 2);
			_values[section][line.left(eq).trimmed().toStdString()] = value.toStdString();
		}
	}
	bool hasSection(const string& s) const { return _values.count(s) > 0; }
	string get(const string& section, const string& key, const string& def = {}) const
	{
		const auto s = _values.find(section);
		if (s == _values.end())
			return def;
		const auto k = s->second.find(key);
		return k == s->second.end() ? def : k->second;
	}
	int getInt(const string& section, const string& key, int def = 0) const
	{
		try
		{
			return std::stoi(get(section, key, std::to_string(def)));
		}
		catch (...)
		{
			return def;
		}
	}
	void set(const string& section, const string& key, const string& value) { _values[section][key] = value; }
	bool save() const
	{
		QFile f(_path);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		for (const auto& [section, keys] : _values)
		{
			f.write(("[" + section + "]\n").c_str());
			for (const auto& [k, v] : keys)
				f.write((k + "=" + v + "\n").c_str());
			f.write("\n");
		}
		return true;
	}
	QString path() const { return _path; }

private:
	QString _path;
	std::map<string, std::map<string, string>> _values;
	vector<string> _order;
};

vector<string> tokenize(const string& text, char delim = ',')
{
	vector<string> out;
	size_t start = 0, end;
	while ((end = text.find(delim, start)) != string::npos)
	{
		if (end > start)
			out.push_back(text.substr(start, end - start));
		start = end + 1;
	}
	if (start < text.length())
		out.push_back(text.substr(start));
	return out;
}

int toInt(const string& s, int base = 10)
{
	try
	{
		return std::stoi(s, nullptr, base);
	}
	catch (...)
	{
		return 0;
	}
}

bool validRegex(const string& re)
{
	try
	{
		std::regex r(re);
		return true;
	}
	catch (...)
	{
		return false;
	}
}

// ---- the configuration (upstream ConfigIO)

enum ConfigFile { CONFIG_VIZ, CONFIG_THEMES, CONFIG_PREFS, CONFIG_FIELD_TYPES, CONFIG_FOLDSTRUCTS, CONFIG_FILE_COUNT };
const char* const kConfigFiles[] = { "Visualizer.ini", "Themes.ini", "Preferences.ini", "FieldTypes.ini", "FoldStructs.ini" };

struct Config
{
	Ini user[CONFIG_FILE_COUNT];
	Ini defaults[CONFIG_FILE_COUNT];
	bool loaded = false;

	static QString configDir() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/FWDataViz"); }
	static QString defaultFile(int i) { return pluginDir() + QStringLiteral("/defaults/default_") + QLatin1String(kConfigFiles[i]); }
	static QString userFile(int i) { return configDir() + QLatin1Char('/') + QLatin1String(kConfigFiles[i]); }

	void load()
	{
		QDir().mkpath(configDir());
		for (int i = 0; i < CONFIG_FILE_COUNT; ++i)
		{
			if (!QFileInfo::exists(userFile(i)))
				QFile::copy(defaultFile(i), userFile(i));
			QFile(userFile(i)).setPermissions(QFile(userFile(i)).permissions() | QFileDevice::WriteOwner);
			user[i].load(userFile(i));
			defaults[i].load(defaultFile(i));
		}
		loaded = true;
	}
	void ensure()
	{
		if (!loaded)
			load();
	}

	// the file type's definition: the user's, else the default one (upstream setVizConfig)
	const Ini& viz(const string& fileType) const
	{
		if (!fileType.empty() && !user[CONFIG_VIZ].hasSection(fileType) && defaults[CONFIG_VIZ].hasSection(fileType))
			return defaults[CONFIG_VIZ];
		return user[CONFIG_VIZ];
	}
	const Ini& themes(const string& theme) const
	{
		if (!user[CONFIG_THEMES].hasSection(theme) && defaults[CONFIG_THEMES].hasSection(theme))
			return defaults[CONFIG_THEMES];
		return user[CONFIG_THEMES];
	}
	const Ini& folds() const { return user[CONFIG_FOLDSTRUCTS]; }
	string pref(const string& key, const string& def = {}) const { return user[CONFIG_PREFS].get("Preferences", key, def); }
	bool prefBool(const string& key, bool def = false) const { return pref(key, def ? "Y" : "N") == "Y"; }
	void setPref(const string& key, const string& value)
	{
		user[CONFIG_PREFS].set("Preferences", key, value);
		user[CONFIG_PREFS].save();
	}
	bool multiByte(const string& fileType) const
	{
		const string state = pref("PanelMBCharState", "FT");
		if (state == "FT")
			return viz(fileType).get(fileType, "MultiByteChars", "N") == "Y";
		return state == "Y";
	}
	vector<string> fileTypes() const { return tokenize(user[CONFIG_VIZ].get("Base", "FileTypes")); }
	vector<string> themeNames() const { return tokenize(user[CONFIG_THEMES].get("Base", "Themes")); }
} g_config;

struct StyleInfo
{
	int backColor = 0, foreColor = 0, bold = 0, italics = 0;
};

// "BBGGRR BBGGRR BI" (upstream getFullStyle, parseFieldStyle)
bool parseStyle(const string& text, StyleInfo& s)
{
	if (text.length() < 16)
		return false;
	s.backColor = toInt(text.substr(0, 6), 16);
	s.foreColor = toInt(text.substr(7, 6), 16);
	s.bold = toInt(text.substr(14, 1));
	s.italics = toInt(text.substr(15, 1));
	return true;
}

// ---- the documents' state (upstream DocInfo)

struct DocInfo
{
	string fileType, theme, foldStructType;
	bool folded = false;
};
std::map<QString, DocInfo> g_docs;

QString currentFile() { return QString::fromStdString(host().currentPath()); }
DocInfo& doc() { return g_docs[currentFile()]; }

// ---- the visualizer (upstream VisualizerPanel's lexer part)

struct RecordInfo
{
	QString label;
	string marker;
	std::regex regExpr;
	QString theme;
	vector<int> fieldStarts, fieldWidths;
	QStringList fieldLabels;
	vector<int> fieldStyles;
};

struct ThemeInfo
{
	QString name;
	int styleCount = 0;
	int rangeStartIndex = 0;
};

vector<RecordInfo> g_recInfo;
string g_lexedFileType;
vector<ThemeInfo> g_themes;
int g_loadedStyleCount = 0;
int g_caretRecordRegIndex = -1;
intptr_t g_caretRecordStartPos = 0, g_caretRecordEndPos = 0, g_caretEolMarkerPos = 0;
int g_caretFieldIndex = -1;
bool g_leftAlign = true;

void clearLexer()
{
	g_recInfo.clear();
	g_lexedFileType.clear();
}

int loadTheme(const QString& theme)
{
	const string t = theme.toStdString();
	const Ini& ini = g_config.themes(t);
	const bool useDefaultBack = g_config.prefBool("DefaultBackground");
	const int defaultBack = static_cast<int>(host().npp(NPPM_GETEDITORDEFAULTBACKGROUNDCOLOR));
	int styleCount = ini.getInt(t, "Count");
	if (g_loadedStyleCount + styleCount >= FW_STYLE_THEMES_MAX_ITEMS)
		styleCount = FW_STYLE_THEMES_MAX_ITEMS - g_loadedStyleCount - 1;
	if (styleCount < 1)
		return 0;
	int styleIndex = FW_STYLE_THEMES_START_INDEX + g_loadedStyleCount;
	g_themes.push_back({ theme, styleCount, styleIndex + 1 });
	auto apply = [&](const string& key) {
		StyleInfo s;
		if (!parseStyle(ini.get(t, key), s))
		{
			s.backColor = defaultBack;
			s.foreColor = static_cast<int>(host().npp(NPPM_GETEDITORDEFAULTFOREGROUNDCOLOR));
			s.bold = s.italics = 1;
		}
		sci(SCI_STYLESETBACK, static_cast<WPARAM>(styleIndex), useDefaultBack ? defaultBack : s.backColor);
		sci(SCI_STYLESETFORE, static_cast<WPARAM>(styleIndex), s.foreColor);
		sci(SCI_STYLESETBOLD, static_cast<WPARAM>(styleIndex), s.bold);
		sci(SCI_STYLESETITALIC, static_cast<WPARAM>(styleIndex), s.italics);
		++styleIndex;
	};
	apply("EOL");
	char key[16];
	for (int i = 0; i < styleCount; ++i)
	{
		std::snprintf(key, sizeof(key), "BFBI_%02i", i);
		apply(key);
	}
	return styleCount + 1;
}

int loadUsedThemes()
{
	g_loadedStyleCount = 0;
	g_themes.clear();
	const DocInfo& d = doc();
	if (d.fileType.empty() || d.theme.empty())
		return 0;
	g_loadedStyleCount += loadTheme(QString::fromStdString(d.theme));
	const Ini& viz = g_config.viz(d.fileType);
	for (const string& rec : tokenize(viz.get(d.fileType, "RecordTypes")))
	{
		const QString recTheme = QString::fromStdString(viz.get(d.fileType, rec + "_Theme"));
		if (recTheme.isEmpty())
			continue;
		bool loaded = false;
		for (const ThemeInfo& ti : g_themes)
			loaded = loaded || ti.name == recTheme;
		if (!loaded)
			g_loadedStyleCount += loadTheme(recTheme);
	}
	return static_cast<int>(g_themes.size());
}

int loadLexer()
{
	const string fileType = doc().fileType;
	if (fileType.empty())
	{
		clearLexer();
		return 0;
	}
	if (g_lexedFileType != fileType)
		clearLexer();
	if (!g_recInfo.empty())
		return static_cast<int>(g_recInfo.size());
	const Ini& viz = g_config.viz(fileType);
	const Ini& fieldTypes = g_config.user[CONFIG_FIELD_TYPES];
	int styleIndex = FW_STYLE_THEMES_START_INDEX + FW_STYLE_THEMES_MAX_ITEMS;
	std::map<string, int> loadedStyles;
	for (const string& rec : tokenize(viz.get(fileType, "RecordTypes")))
	{
		RecordInfo rt;
		rt.label = QString::fromStdString(viz.get(fileType, rec + "_Label", rec));
		rt.marker = viz.get(fileType, rec + "_Marker", ".");
		if (!validRegex(rt.marker))
			rt.marker.clear();
		rt.regExpr = std::regex(rt.marker + ".*");
		rt.theme = QString::fromStdString(viz.get(fileType, rec + "_Theme"));
		int start = 0;
		for (const string& w : tokenize(viz.get(fileType, rec + "_FieldWidths")))
		{
			rt.fieldStarts.push_back(start);
			rt.fieldWidths.push_back(toInt(w));
			start += rt.fieldWidths.back();
		}
		for (const string& label : tokenize(viz.get(fileType, rec + "_FieldLabels")))
		{
			QString field = QString::fromStdString(label);
			int style = -1;
			const int colon = field.indexOf(QLatin1Char(':'));
			if (colon >= 0)
			{
				const string type = field.mid(colon + 1).trimmed().toStdString();
				const string styleText = fieldTypes.get("Styles", type);
				if (styleText.length() != 16)
					style = STYLE_DEFAULT;
				else if (loadedStyles.count(styleText))
					style = loadedStyles[styleText];
				else if (styleIndex >= FW_STYLE_FIELDS_MIN_INDEX)
				{
					StyleInfo s;
					parseStyle(styleText, s);
					sci(SCI_STYLESETBACK, static_cast<WPARAM>(styleIndex), s.backColor);
					sci(SCI_STYLESETFORE, static_cast<WPARAM>(styleIndex), s.foreColor);
					sci(SCI_STYLESETBOLD, static_cast<WPARAM>(styleIndex), s.bold);
					sci(SCI_STYLESETITALIC, static_cast<WPARAM>(styleIndex), s.italics);
					style = styleIndex;
					loadedStyles[styleText] = styleIndex--;
				}
			}
			rt.fieldLabels << field;
			rt.fieldStyles.push_back(style);
		}
		g_recInfo.push_back(std::move(rt));
	}
	g_lexedFileType = fileType;
	return static_cast<int>(g_recInfo.size());
}

string lineText(intptr_t line, intptr_t& startPos, intptr_t& endPos)
{
	startPos = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
	endPos = sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line));
	if (endPos - startPos > FW_LINE_MAX_LENGTH)
		return string();
	return host().textRange(startPos, endPos);
}

// upstream applyLexer: the records of the lines styled, a colour per field
void applyLexer(intptr_t startLine, intptr_t endLine)
{
	const DocInfo& d = doc();
	if (d.fileType.empty() || d.theme.empty() || g_themes.empty())
		return;
	int shiftPerRec = g_themes[0].styleCount;
	if (shiftPerRec < 1)
		return;
	const intptr_t lineCount = sci(SCI_GETLINECOUNT);
	if (endLine > lineCount)
		endLine = lineCount;
	shiftPerRec = (shiftPerRec < 5) ? 1 : ((shiftPerRec + 1) >> 1) - 1;
	const Ini& viz = g_config.viz(d.fileType);
	const string eolMarker = viz.get(d.fileType, "RecordTerminator");
	const size_t eolMarkerLen = eolMarker.length();
	const bool byteCols = !g_config.multiByte(d.fileType);
	const intptr_t caretLine = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS)));
	g_caretRecordRegIndex = -1;
	g_caretRecordStartPos = g_caretRecordEndPos = 0;
	string recStartText;
	intptr_t recStartLine = 0, recStartPos = 0, eolMarkerPos = 0;
	bool newRec = true;
	for (intptr_t line = startLine; line < endLine; ++line)
	{
		if (sci(SCI_LINELENGTH, static_cast<WPARAM>(line)) > FW_LINE_MAX_LENGTH)
			continue;
		intptr_t startPos, endPos;
		const string text = lineText(line, startPos, endPos);
		if (newRec)
		{
			recStartLine = line;
			recStartPos = startPos;
			recStartText = text;
		}
		if (newRec && text.empty())
			continue;
		if (eolMarkerLen == 0)
		{
			newRec = true;
			eolMarkerPos = endPos;
		}
		else if (text.length() > eolMarkerLen && text.compare(text.length() - eolMarkerLen, eolMarkerLen, eolMarker) == 0)
		{
			newRec = true;
			eolMarkerPos = endPos - static_cast<intptr_t>(eolMarkerLen);
		}
		else if (line < endLine - 1)
		{
			newRec = false;
			continue;
		}
		else
			eolMarkerPos = endPos;
		intptr_t currentPos = recStartPos;
		int colorOffset = 0;
		size_t regexIndex = 0;
		for (; regexIndex < g_recInfo.size(); ++regexIndex, colorOffset += shiftPerRec)
			if (std::regex_match(recStartText, g_recInfo[regexIndex].regExpr))
			{
				if (caretLine >= recStartLine && caretLine <= line)
				{
					g_caretRecordRegIndex = static_cast<int>(regexIndex);
					g_caretRecordStartPos = recStartPos;
					g_caretRecordEndPos = endPos;
					g_caretEolMarkerPos = eolMarkerPos;
				}
				break;
			}
		if (regexIndex >= g_recInfo.size())
			continue;
		const RecordInfo& rec = g_recInfo[regexIndex];
		size_t themeIndex = 0;
		if (!rec.theme.isEmpty() && rec.theme.toStdString() != d.theme)
			for (size_t i = 0; i < g_themes.size(); ++i)
				if (g_themes[i].name == rec.theme)
				{
					themeIndex = i;
					colorOffset = 0;
					break;
				}
		const int styleRangeStart = g_themes[themeIndex].rangeStartIndex;
		const int styleCount = g_themes[themeIndex].styleCount;
		if (styleCount < 1)
			continue;
		const size_t fieldCount = rec.fieldWidths.size();
		auto styleOf = [&](size_t i) {
			return static_cast<int>(i < rec.fieldStyles.size() && rec.fieldStyles[i] >= 0 ? rec.fieldStyles[i]
																						  : styleRangeStart + static_cast<int>((i + colorOffset) % styleCount));
		};
		bool done = false;
		for (size_t i = 0; i < fieldCount; ++i)
		{
			const intptr_t nextPos = byteCols ? currentPos + rec.fieldWidths[i]
											  : sci(SCI_POSITIONRELATIVE, static_cast<WPARAM>(currentPos), rec.fieldWidths[i]);
			sci(SCI_STARTSTYLING, static_cast<WPARAM>(currentPos));
			if (nextPos > 0 && nextPos < eolMarkerPos + (byteCols ? 0 : 1) && nextPos <= eolMarkerPos)
			{
				sci(SCI_SETSTYLING, static_cast<WPARAM>(nextPos - currentPos), styleOf(i));
				currentPos = nextPos;
			}
			else
			{
				sci(SCI_SETSTYLING, static_cast<WPARAM>(eolMarkerPos - currentPos), styleOf(i));
				sci(SCI_STARTSTYLING, static_cast<WPARAM>(eolMarkerPos));
				sci(SCI_SETSTYLING, eolMarkerLen, styleRangeStart - 1);
				done = true;
				break;
			}
		}
		if (fieldCount > 0 && !done && currentPos < endPos)
		{
			sci(SCI_STARTSTYLING, static_cast<WPARAM>(currentPos));
			sci(SCI_SETSTYLING, static_cast<WPARAM>(endPos - currentPos), styleRangeStart - 1);
		}
	}
}

void clearVisualize();

// ---- the panel

class Panel;
QPointer<Panel> g_panel;
bool g_panelMounted = false;

// upstream detectFileTypeByVizConfig: the lines ADFT_Line_nn of a file type match ADFT_Regex_nn
bool detectFileTypeIn(const Ini& viz, string& fileType)
{
	const intptr_t lineCount = sci(SCI_GETLINECOUNT);
	for (const string& ft : tokenize(viz.get("Base", "FileTypes")))
	{
		bool matched = false;
		for (int i = 0; i < ADFT_MAX; ++i)
		{
			char idx[16];
			std::snprintf(idx, sizeof(idx), "%02d", i + 1);
			intptr_t line = viz.getInt(ft, string("ADFT_Line_") + idx);
			if (line == 0)
				continue;
			string re = viz.get(ft, string("ADFT_Regex_") + idx);
			if (re.empty() || !validRegex(re))
				continue;
			line += (line < 0) ? lineCount : -1;
			if (line < 0 || line >= lineCount)
				continue;
			if (re.back() != '$')
				re += ".*";
			intptr_t s, e;
			if (std::regex_match(lineText(line, s, e), std::regex(re)))
				matched = true;
			else
			{
				matched = false;
				break;
			}
		}
		if (matched)
		{
			fileType = ft;
			return true;
		}
	}
	return false;
}

bool detectFileType(string& fileType)
{
	return detectFileTypeIn(g_config.user[CONFIG_VIZ], fileType) || detectFileTypeIn(g_config.defaults[CONFIG_VIZ], fileType);
}

string detectFoldStructType(const string& fileType)
{
	if (fileType.empty())
		return string();
	const Ini& fs = g_config.folds();
	const int count = fs.getInt("Base", "FoldStructCount");
	char type[16];
	for (int i = 0; i < count; ++i)
	{
		std::snprintf(type, sizeof(type), "FS%03d", i + 1);
		if (fs.get(type, "FileType") == fileType)
			return type;
	}
	return string();
}

class Panel : public QWidget
{
public:
	QComboBox* fileTypes = nullptr;
	QComboBox* themes = nullptr;
	QCheckBox* autoDetect = nullptr;
	QLabel* fieldInfo = nullptr;
	QPushButton* foldApply = nullptr;
	QPushButton* foldRemove = nullptr;
	QWidget* fieldButtons = nullptr;
	vector<string> fileTypeIds;

	Panel()
	{
		setObjectName(QStringLiteral("FWDataVizPanel"));
		auto* layout = new QVBoxLayout(this);
		auto* form = new QFormLayout;
		fileTypes = new QComboBox(this);
		fileTypes->setObjectName(QStringLiteral("fileType"));
		form->addRow(QStringLiteral("&File Type:"), fileTypes);
		themes = new QComboBox(this);
		themes->setObjectName(QStringLiteral("theme"));
		form->addRow(QStringLiteral("&Visualizer Theme:"), themes);
		layout->addLayout(form);
		auto* row = new QHBoxLayout;
		auto* viz = new QPushButton(QStringLiteral("&Visualize"), this);
		viz->setObjectName(QStringLiteral("visualize"));
		auto* clear = new QPushButton(QStringLiteral("&Clear"), this);
		clear->setObjectName(QStringLiteral("clear"));
		row->addWidget(viz);
		row->addWidget(clear);
		layout->addLayout(row);
		autoDetect = new QCheckBox(QStringLiteral("&Auto-detect File Type"), this);
		autoDetect->setObjectName(QStringLiteral("autoDetect"));
		autoDetect->setChecked(g_config.prefBool("AutoDetectFileType", true));
		layout->addWidget(autoDetect);
		auto* cfgRow = new QHBoxLayout;
		auto tool = [this, cfgRow](const QString& text, const char* name) {
			auto* b = new QToolButton(this);
			b->setText(text);
			b->setObjectName(QLatin1String(name));
			b->setToolButtonStyle(Qt::ToolButtonTextOnly);
			cfgRow->addWidget(b);
			return b;
		};
		QToolButton* samples = tool(QStringLiteral("Samples"), "samples");
		samples->setPopupMode(QToolButton::InstantPopup);
		auto* samplesMenu = new QMenu(samples);
		samples->setMenu(samplesMenu);
		fillSamples(samplesMenu);
		QToolButton* cfgFiles = tool(QStringLiteral("Configuration"), "configuration");
		cfgFiles->setPopupMode(QToolButton::InstantPopup);
		auto* cfgMenu = new QMenu(cfgFiles);
		cfgFiles->setMenu(cfgMenu);
		const char* labels[] = { "File Types (Visualizer.ini)", "Themes (Themes.ini)", "Preferences (Preferences.ini)", "Field Types (FieldTypes.ini)", "Fold Structures (FoldStructs.ini)" };
		for (int i = 0; i < CONFIG_FILE_COUNT; ++i)
			cfgMenu->addAction(QLatin1String(labels[i]), this, [i] { openConfigFile(i); });
		QToolButton* prefs = tool(QStringLiteral("Preferences..."), "preferences");
		connect(prefs, &QToolButton::clicked, this, [] { preferencesDialog(); });
		cfgRow->addStretch();
		layout->addLayout(cfgRow);

		fieldInfo = new QLabel(this);
		fieldInfo->setObjectName(QStringLiteral("fieldInfo"));
		fieldInfo->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
		fieldInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
		fieldInfo->setAlignment(Qt::AlignLeft | Qt::AlignTop);
		fieldInfo->setMinimumHeight(fieldInfo->fontMetrics().height() * 9);
		fieldInfo->setFrameShape(QFrame::StyledPanel);
		layout->addWidget(fieldInfo);
		fieldButtons = new QWidget(this);
		auto* grid = new QGridLayout(fieldButtons);
		grid->setContentsMargins(0, 0, 0, 0);
		auto button = [this, grid](const QString& text, const char* name, int r, int c, std::function<void()> fn) {
			auto* b = new QPushButton(text, fieldButtons);
			b->setObjectName(QLatin1String(name));
			connect(b, &QPushButton::clicked, this, std::move(fn));
			grid->addWidget(b, r, c);
		};
		button(QStringLiteral("&Jump to Field"), "jump", 0, 0, [] { jumpDialog(); });
		button(QStringLiteral("◀ Hop"), "hopLeft", 0, 1, [] { fieldLeft(); });
		button(QStringLiteral("Hop ▶"), "hopRight", 0, 2, [] { fieldRight(); });
		button(QStringLiteral("Field Copy"), "fieldCopy", 1, 0, [] { fieldCopy(); });
		button(QStringLiteral("Field Paste"), "fieldPaste", 1, 1, [] { fieldPaste(); });
		layout->addWidget(fieldButtons);
		auto* foldBox = new QGroupBox(QStringLiteral("Foldable Record Blocks"), this);
		auto* foldGrid = new QGridLayout(foldBox);
		foldApply = new QPushButton(QStringLiteral("Apply"), foldBox);
		foldApply->setObjectName(QStringLiteral("foldApply"));
		foldRemove = new QPushButton(QStringLiteral("Remove"), foldBox);
		foldRemove->setObjectName(QStringLiteral("foldRemove"));
		auto* foldToggle = new QPushButton(QStringLiteral("Toggle"), foldBox);
		foldToggle->setObjectName(QStringLiteral("foldToggle"));
		auto* foldLevel = new QToolButton(foldBox);
		foldLevel->setText(QStringLiteral("Fold Level"));
		foldLevel->setPopupMode(QToolButton::InstantPopup);
		foldLevel->setMenu(levelMenu(foldLevel, false));
		auto* unfoldLevel = new QToolButton(foldBox);
		unfoldLevel->setText(QStringLiteral("Unfold Level"));
		unfoldLevel->setPopupMode(QToolButton::InstantPopup);
		unfoldLevel->setMenu(levelMenu(unfoldLevel, true));
		foldGrid->addWidget(foldApply, 0, 0);
		foldGrid->addWidget(foldRemove, 0, 1);
		foldGrid->addWidget(foldToggle, 0, 2);
		foldGrid->addWidget(foldLevel, 1, 0);
		foldGrid->addWidget(unfoldLevel, 1, 1);
		layout->addWidget(foldBox);
		layout->addStretch();

		connect(viz, &QPushButton::clicked, this, [this] { visualizeFile(selectedFileType(), false); });
		connect(clear, &QPushButton::clicked, this, [] { clearVisualize(); });
		connect(fileTypes, &QComboBox::activated, this, [this] { visualizeFile(selectedFileType(), false); });
		connect(themes, &QComboBox::activated, this, [this](int i) { visualizeTheme(i > 0 ? themes->itemText(i) : QString()); });
		connect(autoDetect, &QCheckBox::toggled, this, [](bool on) { g_config.setPref("AutoDetectFileType", on ? "Y" : "N"); });
		connect(foldApply, &QPushButton::clicked, this, [] { applyFolding(string()); });
		connect(foldRemove, &QPushButton::clicked, this, [] { removeFolding(); });
		connect(foldToggle, &QPushButton::clicked, this, [] { toggleFolding(); });
		loadLists();
		enableFieldControls(false);
		enableFoldControls(false, false);
	}

	QMenu* levelMenu(QWidget* parent, bool expand)
	{
		auto* menu = new QMenu(parent);
		menu->addAction(QStringLiteral("All Levels"), this, [expand] { expandFoldLevel(expand, 255); });
		menu->addSeparator();
		for (int i = 1; i <= 10; ++i)
			menu->addAction(QStringLiteral("Level %1").arg(i), this, [expand, i] { expandFoldLevel(expand, i - 1); });
		return menu;
	}

	void fillSamples(QMenu* menu)
	{
		struct Sample { const char* label; const char* file; const char* fileType; };
		static const Sample samples[] = {
			{ "[Demo Data - Foldable] Ŧ Treasury IPAC (ANSI) File", "IPAC_ANSI.txt", "FT010_TREASURY_IPAC_FILE" },
			{ "[Mixed Data] ☀ Multiple GSN Daily Weather", "MultiGSN.txt", "FT007_MULTIPLE_GSN_DAILY_WEATHER" },
			{ "[Demo Data - Foldable] § Ouroboros Fold Levels", "Ouroboros.txt", "FT012_OUROBOROS_FOLD_LEVELS" },
			{ "[Demo Data] Ŧ Multi-Line Multi-Byte ĪƤĂĊ File", "IPAC_Unicode.txt", "FT011_MULTI-LINE_MULTI-BYTE_FILE" },
			{ "[Mixed Data] ☀ Multi-Line GSN Daily Weather", "MultiLineGSN.txt", "FT009_MULTI-LINE_GSN_DAILY_WEATHER" },
		};
		for (const Sample& s : samples)
			menu->addAction(QString::fromUtf8(s.label), this, [this, s] {
				const QString path = pluginDir() + QStringLiteral("/samples/") + QLatin1String(s.file);
				host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.toStdWString().c_str()));
				visualizeFile(s.fileType, false);
			});
	}

	void loadLists()
	{
		g_config.ensure();
		const QSignalBlocker b1(fileTypes), b2(themes);
		fileTypes->clear();
		fileTypeIds.clear();
		fileTypes->addItem(QStringLiteral("-"));
		for (const string& ft : g_config.fileTypes())
		{
			fileTypes->addItem(QString::fromStdString(g_config.user[CONFIG_VIZ].get(ft, "FileLabel", ft)));
			fileTypeIds.push_back(ft);
		}
		themes->clear();
		themes->addItem(QStringLiteral("-"));
		for (const string& t : g_config.themeNames())
			themes->addItem(QString::fromStdString(t));
	}

	string selectedFileType() const
	{
		const int i = fileTypes->currentIndex();
		return i > 0 ? fileTypeIds[static_cast<size_t>(i - 1)] : string();
	}

	void syncLists()
	{
		const DocInfo& d = doc();
		const QSignalBlocker b1(fileTypes), b2(themes);
		int index = 0;
		for (size_t i = 0; i < fileTypeIds.size(); ++i)
			if (fileTypeIds[i] == d.fileType)
				index = static_cast<int>(i) + 1;
		fileTypes->setCurrentIndex(index);
		const int t = themes->findText(QString::fromStdString(d.theme));
		themes->setCurrentIndex(t > 0 ? t : 0);
		themes->setEnabled(!d.fileType.empty());
	}

	void enableFieldControls(bool on)
	{
		fieldButtons->setEnabled(on);
		if (!on)
			fieldInfo->clear();
	}

	void enableFoldControls(bool foldable, bool folded)
	{
		foldApply->setEnabled(foldable);
		foldApply->setText(folded ? QStringLiteral("Reapply") : QStringLiteral("Apply"));
		foldRemove->setEnabled(folded);
	}

	static void openConfigFile(int i)
	{
		g_config.ensure();
		host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(Config::userFile(i).toStdWString().c_str()));
	}

	static void visualizeFile(string fileType, bool cached, bool autoFT = false);
	static void visualizeTheme(const QString& theme);
	static void jumpDialog();
	static void fieldLeft();
	static void fieldRight();
	static void fieldCopy();
	static void fieldPaste();
	static void applyFolding(string fsType);
	static void removeFolding();
	static void toggleFolding();
	static void expandFoldLevel(bool expand, int level);
	static void preferencesDialog();
};

void renderCurrentPage();

void clearVisualize()
{
	if (!g_lexedFileType.empty() || !doc().fileType.empty())
	{
		sci(SCI_STARTSTYLING, 0);
		sci(SCI_SETSTYLING, static_cast<WPARAM>(sci(SCI_GETLENGTH)), STYLE_DEFAULT);
		// the document's lexer styles it again
		sci(SCI_COLOURISE, 0, -1);
	}
	DocInfo& d = doc();
	d.fileType.clear();
	d.theme.clear();
	clearLexer();
	if (g_panel)
	{
		g_panel->syncLists();
		g_panel->enableFieldControls(false);
		g_panel->enableFoldControls(false, d.folded);
	}
}

void Panel::visualizeFile(string fileType, bool cached, bool autoFT)
{
	g_config.ensure();
	DocInfo& d = doc();
	if (cached)
		fileType = d.fileType;
	if (fileType.empty() && autoFT && g_config.prefBool("AutoDetectFileType", true))
		detectFileType(fileType);
	if (fileType.empty())
	{
		if (g_panel)
			g_panel->syncLists();
		return;
	}
	const string theme = d.fileType == fileType ? d.theme : string();
	if (!cached)
		clearVisualize();
	d.fileType = fileType;
	d.theme = theme.empty() ? g_config.viz(fileType).get(fileType, "FileTheme") : theme;
	if (g_panel)
		g_panel->syncLists();
	clearLexer();
	loadUsedThemes();
	loadLexer();
	renderCurrentPage();
	const string fsType = detectFoldStructType(fileType);
	d.foldStructType = fsType;
	if (!fsType.empty() && g_config.folds().get(fsType, "FoldLevelAuto") == "Y")
		applyFolding(fsType);
	if (g_panel)
		g_panel->enableFoldControls(!fsType.empty(), d.folded);
}

void Panel::visualizeTheme(const QString& theme)
{
	if (theme.isEmpty())
	{
		clearVisualize();
		return;
	}
	doc().theme = theme.toStdString();
	loadUsedThemes();
	renderCurrentPage();
}

// the caret's record and field (upstream displayCaretFieldInfo)
void displayCaretFieldInfo(intptr_t startLine, intptr_t endLine)
{
	if (!g_panel || !g_panel->isVisible())
		return;
	const DocInfo& d = doc();
	if (d.fileType.empty())
		return;
	const bool byteCols = !g_config.multiByte(d.fileType);
	g_caretFieldIndex = -1;
	const intptr_t caretPos = sci(SCI_GETCURRENTPOS);
	const intptr_t caretLine = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(caretPos));
	if (caretLine < startLine || caretLine > endLine)
	{
		g_panel->enableFieldControls(false);
		return;
	}
	QStringList info;
	if (g_caretRecordRegIndex < 0)
		info << (sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(caretLine)) == sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(caretLine))
				? QStringLiteral("<Blank Line>") : QStringLiteral("<Unknown Record Type>"));
	else if (caretPos == g_caretRecordEndPos)
		info << QStringLiteral("<Record End>");
	else if (caretPos >= g_caretEolMarkerPos)
		info << QStringLiteral("<Record Terminator>");
	else
	{
		const RecordInfo& rec = g_recInfo[static_cast<size_t>(g_caretRecordRegIndex)];
		intptr_t caretColumn, recLength;
		if (byteCols)
		{
			caretColumn = caretPos - g_caretRecordStartPos;
			recLength = g_caretEolMarkerPos - g_caretRecordStartPos;
		}
		else
		{
			caretColumn = sci(SCI_COUNTCHARACTERS, static_cast<WPARAM>(g_caretRecordStartPos), caretPos);
			recLength = sci(SCI_COUNTCHARACTERS, static_cast<WPARAM>(g_caretRecordStartPos), g_caretEolMarkerPos);
		}
		int cumulative = 0, matched = -1;
		for (size_t i = 0; i < rec.fieldWidths.size(); ++i)
		{
			cumulative += rec.fieldWidths[i];
			if (caretColumn >= rec.fieldStarts[i] && caretColumn < cumulative)
				matched = static_cast<int>(i);
		}
		info << QStringLiteral("  Record Type: ") + rec.label;
		info << QStringLiteral("Record Length: %1/%2 [Current/Defined]").arg(recLength).arg(cumulative);
		if (matched < 0)
			info << QStringLiteral("    Overflow!");
		else
		{
			g_caretFieldIndex = matched;
			info << QStringLiteral("  Field Label: ") + (matched < rec.fieldLabels.size() ? rec.fieldLabels[matched] : QStringLiteral("Field #%1").arg(matched + 1));
			const int begin = rec.fieldStarts[static_cast<size_t>(matched)];
			const int length = rec.fieldWidths[static_cast<size_t>(matched)];
			info << QStringLiteral("  Field Start: %1").arg(begin + 1);
			info << QStringLiteral("  Field Width: %1").arg(length);
			info << QStringLiteral(" Field Column: %1").arg(caretColumn - begin + 1);
			g_leftAlign = (caretColumn - begin) < (begin + length - caretColumn);
		}
	}
	const auto c0 = static_cast<unsigned char>(sci(SCI_GETCHARAT, static_cast<WPARAM>(caretPos)));
	if (!(c0 & 0x80))
		info << QStringLiteral("    ANSI Byte: 0x%1 [%2]").arg(c0, 0, 16).arg(c0).toUpper().replace(QStringLiteral("ANSI BYTE"), QStringLiteral("ANSI Byte")).replace(QStringLiteral("0X"), QStringLiteral("0x"));
	else
	{
		QString bytes = QString::number(c0, 16).toUpper();
		const int n = (c0 & 0xF0) == 0xF0 ? 4 : ((c0 & 0xE0) == 0xE0 ? 3 : 2);
		for (int i = 1; i < n; ++i)
			bytes += QLatin1Char(' ') + QString::number(static_cast<unsigned char>(sci(SCI_GETCHARAT, static_cast<WPARAM>(caretPos + i))), 16).toUpper();
		const QString ch = QString::fromStdString(host().textRange(caretPos, sci(SCI_POSITIONAFTER, static_cast<WPARAM>(caretPos))));
		info << QStringLiteral("  UTF-8 Bytes: %1  (U+%2)").arg(bytes).arg(ch.isEmpty() ? 0 : ch.toUcs4().value(0), 0, 16).toUpper().replace(QStringLiteral("  UTF-8 BYTES"), QStringLiteral("  UTF-8 Bytes"));
	}
	g_panel->fieldInfo->setText(info.join(QLatin1Char('\n')));
	g_panel->enableFieldControls(true);
	if (g_config.prefBool("ShowCalltip"))
	{
		static std::string tip;
		tip = info.join(QLatin1Char('\n')).toStdString();
		sci(SCI_CALLTIPSHOW, static_cast<WPARAM>(caretPos), reinterpret_cast<LPARAM>(tip.c_str()));
	}
}

void renderCurrentPage()
{
	if (loadLexer() < 1)
	{
		if (g_panel)
			g_panel->enableFieldControls(false);
		return;
	}
	const intptr_t linesOnScreen = sci(SCI_LINESONSCREEN);
	const intptr_t firstVisible = sci(SCI_GETFIRSTVISIBLELINE);
	const intptr_t startLine = sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(firstVisible));
	const intptr_t endLine = sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(firstVisible + linesOnScreen));
	// the record of the caret may start above the page (multi-line records): from its first line
	applyLexer(startLine, endLine + 1);
	displayCaretFieldInfo(startLine, endLine);
}

// ---- the fields (upstream getFieldEdges, moveToFieldEdge, fieldCopy, fieldPaste)

int getFieldEdges(int fieldIdx, int rightPullback, intptr_t& leftPos, intptr_t& rightPos)
{
	if (g_caretRecordRegIndex < 0)
		return -1;
	const RecordInfo& rec = g_recInfo[static_cast<size_t>(g_caretRecordRegIndex)];
	if (fieldIdx < 0 || fieldIdx >= static_cast<int>(rec.fieldStarts.size()))
		return -1;
	const int leftOffset = rec.fieldStarts[static_cast<size_t>(fieldIdx)];
	const int rightOffset = leftOffset + rec.fieldWidths[static_cast<size_t>(fieldIdx)] - rightPullback;
	if (!g_config.multiByte(doc().fileType))
	{
		leftPos = g_caretRecordStartPos + leftOffset;
		rightPos = g_caretRecordStartPos + rightOffset;
	}
	else
	{
		leftPos = sci(SCI_POSITIONRELATIVE, static_cast<WPARAM>(g_caretRecordStartPos), leftOffset);
		rightPos = sci(SCI_POSITIONRELATIVE, static_cast<WPARAM>(g_caretRecordStartPos), rightOffset);
	}
	if (leftPos >= g_caretEolMarkerPos)
		leftPos = g_caretEolMarkerPos - 1;
	if (rightPos >= g_caretEolMarkerPos)
		rightPos = g_caretEolMarkerPos - 1;
	return 0;
}

void focusEditor() { sci(SCI_GRABFOCUS); }

void moveToFieldEdge(int fieldIdx, bool jumpTo, bool rightEdge)
{
	intptr_t caretPos = sci(SCI_GETCURRENTPOS);
	if (fieldIdx < 0)
	{
		if (g_caretRecordRegIndex >= 0 && caretPos >= g_caretEolMarkerPos)
			sci(SCI_GOTOPOS, static_cast<WPARAM>(g_caretEolMarkerPos - 1));
		return;
	}
	intptr_t leftPos = 0, rightPos = 0;
	if (getFieldEdges(fieldIdx, 1, leftPos, rightPos) < 0)
		return;
	if (!jumpTo)
	{
		if (rightEdge)
		{
			if (caretPos == rightPos && caretPos < g_caretEolMarkerPos - 1 && getFieldEdges(fieldIdx + 1, 1, leftPos, rightPos) < 0)
				return;
		}
		else if (caretPos == leftPos && caretPos > g_caretRecordStartPos && getFieldEdges(fieldIdx - 1, 1, leftPos, rightPos) < 0)
			return;
	}
	sci(SCI_SETXCARETPOLICY, CARET_JUMPS | CARET_EVEN, 0);
	sci(SCI_GOTOPOS, static_cast<WPARAM>(rightEdge ? rightPos : leftPos));
	focusEditor();
}

// the caret's field known: the page drawn (upstream: on SCN_UPDATEUI before the command)
void refreshCaret()
{
	if (!doc().fileType.empty())
		renderCurrentPage();
}

void Panel::fieldLeft()
{
	refreshCaret();
	moveToFieldEdge(g_caretFieldIndex, false, false);
}

void Panel::fieldRight()
{
	refreshCaret();
	const bool leftEdge = g_config.prefBool("HopRightLeftEdge");
	moveToFieldEdge(g_caretFieldIndex + (leftEdge ? 1 : 0), false, !leftEdge);
}

void Panel::jumpDialog()
{
	refreshCaret();
	if (doc().fileType.empty() || g_caretRecordRegIndex < 0)
		return;
	const RecordInfo& rec = g_recInfo[static_cast<size_t>(g_caretRecordRegIndex)];
	QStringList labels;
	const bool seq = g_config.prefBool("ShowJumpFieldSeqNo");
	for (size_t i = 0; i < rec.fieldStarts.size(); ++i)
	{
		const QString label = static_cast<int>(i) < rec.fieldLabels.size() ? rec.fieldLabels[static_cast<int>(i)] : QStringLiteral("Field #%1").arg(i + 1);
		labels << (seq ? QStringLiteral("%1. %2").arg(i + 1).arg(label) : label);
	}
	bool ok = false;
	const QString chosen = QInputDialog::getItem(mainWindow(), QStringLiteral("Jump to Field"), QStringLiteral("Field:"), labels,
		std::max(0, g_caretFieldIndex), false, &ok);
	if (!ok)
		return;
	moveToFieldEdge(static_cast<int>(labels.indexOf(chosen)), true, false);
}

void Panel::fieldCopy()
{
	refreshCaret();
	if (g_caretFieldIndex < 0)
		return;
	intptr_t leftPos = 0, rightPos = 0;
	if (getFieldEdges(g_caretFieldIndex, 0, leftPos, rightPos) < 0)
		return;
	const intptr_t fieldLen = rightPos - leftPos;
	if (fieldLen < 1)
		return;
	if (!g_config.prefBool("CopyFieldTrim"))
	{
		sci(SCI_COPYRANGE, static_cast<WPARAM>(leftPos), rightPos);
		return;
	}
	string pad = g_config.pref(g_leftAlign ? "PasteFieldRPAD" : "PasteFieldLPAD");
	if (pad.empty())
		pad = " ";
	const string text = host().textRange(leftPos, rightPos);
	intptr_t leftTrim = 0, rightTrim = 0;
	const auto padLen = static_cast<intptr_t>(pad.length());
	if (g_leftAlign)
	{
		while (fieldLen >= rightTrim + padLen && text.compare(static_cast<size_t>(fieldLen - rightTrim - padLen), static_cast<size_t>(padLen), pad) == 0)
			rightTrim += padLen;
	}
	else
	{
		while (leftTrim + padLen <= fieldLen && text.compare(static_cast<size_t>(leftTrim), static_cast<size_t>(padLen), pad) == 0)
			leftTrim += padLen;
	}
	if (leftPos + leftTrim < rightPos - rightTrim)
		sci(SCI_COPYRANGE, static_cast<WPARAM>(leftPos + leftTrim), rightPos - rightTrim);
}

void Panel::fieldPaste()
{
	refreshCaret();
	if (g_caretFieldIndex < 0)
		return;
	intptr_t leftPos = 0, rightPos = 0;
	if (getFieldEdges(g_caretFieldIndex, 0, leftPos, rightPos) < 0)
		return;
	const intptr_t currentLen = rightPos - leftPos;
	if (currentLen < 1)
		return;
	const int fieldLength = g_recInfo[static_cast<size_t>(g_caretRecordRegIndex)].fieldWidths[static_cast<size_t>(g_caretFieldIndex)];
	QString clip = QApplication::clipboard()->text();
	const int clipLength = static_cast<int>(clip.length());
	if (clipLength < 1)
		return;
	if (clipLength > fieldLength)
		clip = clip.mid(g_leftAlign ? 0 : clipLength - fieldLength, fieldLength);
	else if (clipLength < fieldLength)
	{
		QString pad = QString::fromStdString(g_config.pref(g_leftAlign ? "PasteFieldRPAD" : "PasteFieldLPAD"));
		if (pad.isEmpty())
			pad = QStringLiteral(" ");
		QString fill;
		while (fill.length() < fieldLength - clipLength)
			fill += pad;
		fill = fill.left(fieldLength - clipLength);
		clip = g_leftAlign ? clip + fill : fill + clip;
	}
	sci(SCI_DELETERANGE, static_cast<WPARAM>(leftPos), currentLen);
	const QByteArray bytes = clip.toUtf8();
	sci(SCI_INSERTTEXT, static_cast<WPARAM>(leftPos), reinterpret_cast<LPARAM>(bytes.constData()));
}

// ---- folding (upstream applyFolding, removeFolding, expandFoldLevel)

struct FoldingInfo
{
	int recTypeIndex = 0;
	int priority = 0;
	bool recursive = false;
	string endRecords;
};

void setupFoldMargin()
{
	sci(SCI_SETMARGINTYPEN, FOLDING_MARGIN, SC_MARGIN_SYMBOL);
	sci(SCI_SETMARGINMASKN, FOLDING_MARGIN, static_cast<LPARAM>(SC_MASK_FOLDERS));
	sci(SCI_SETMARGINSENSITIVEN, FOLDING_MARGIN, 1);
	if (sci(SCI_GETMARGINWIDTHN, FOLDING_MARGIN) < 10)
		sci(SCI_SETMARGINWIDTHN, FOLDING_MARGIN, 14);
	sci(SCI_SETFOLDFLAGS, SC_FOLDFLAG_LINEBEFORE_CONTRACTED | SC_FOLDFLAG_LINEAFTER_CONTRACTED);
	if (sci(SCI_MARKERSYMBOLDEFINED, SC_MARKNUM_FOLDEROPEN) < SC_MARK_ARROWDOWN)
	{
		sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDEROPEN, SC_MARK_BOXMINUS);
		sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDER, SC_MARK_BOXPLUS);
		sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDERSUB, SC_MARK_VLINE);
		sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDERTAIL, SC_MARK_LCORNER);
		sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDERMIDTAIL, SC_MARK_TCORNER);
		sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDEROPENMID, SC_MARK_BOXMINUSCONNECTED);
		sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDEREND, SC_MARK_BOXPLUSCONNECTED);
	}
}

void Panel::applyFolding(string fsType)
{
	DocInfo& d = doc();
	if (d.fileType.empty())
		return;
	if (fsType.empty())
		fsType = d.foldStructType;
	if (fsType.empty())
		return;
	if (loadLexer() < 1)
		return;
	const Ini& fs = g_config.folds();
	vector<FoldingInfo> foldInfo;
	for (const string& hdr : tokenize(fs.get(fsType, "HeaderRecords")))
	{
		FoldingInfo fi;
		fi.recTypeIndex = toInt(hdr.substr(3));
		fi.priority = fs.getInt(fsType, hdr + "_Priority");
		fi.recursive = fs.get(fsType, hdr + "_Recursive", "N") == "Y";
		fi.endRecords = fs.get(fsType, hdr + "_EndRecords");
		foldInfo.push_back(fi);
	}
	const string eolMarker = g_config.viz(d.fileType).get(d.fileType, "RecordTerminator");
	const size_t eolMarkerLen = eolMarker.length();
	vector<FoldingInfo> stack{ FoldingInfo{} };
	int level = 0;
	bool foldExists = false;
	string recStartText;
	bool newRec = true;
	QApplication::setOverrideCursor(Qt::WaitCursor);
	const intptr_t lineCount = sci(SCI_GETLINECOUNT);
	for (intptr_t line = 0; line < lineCount; ++line)
	{
		if (sci(SCI_LINELENGTH, static_cast<WPARAM>(line)) > FW_LINE_MAX_LENGTH)
			continue;
		intptr_t s, e;
		const string text = lineText(line, s, e);
		if (newRec)
			recStartText = text;
		if (newRec && text.empty())
			continue;
		if (eolMarkerLen == 0)
			newRec = true;
		else if (text.length() > eolMarkerLen && text.compare(text.length() - eolMarkerLen, eolMarkerLen, eolMarker) == 0)
			newRec = true;
		else if (line < lineCount - 1)
		{
			newRec = false;
			continue;
		}
		size_t regexIndex = 0;
		while (regexIndex < g_recInfo.size() && !std::regex_match(recStartText, g_recInfo[regexIndex].regExpr))
			++regexIndex;
		if (regexIndex >= g_recInfo.size())
		{
			sci(SCI_SETFOLDLEVEL, static_cast<WPARAM>(line), SC_FOLDLEVELBASE | level);
			continue;
		}
		char recCode[16];
		std::snprintf(recCode, sizeof(recCode), "REC%03d", static_cast<int>(regexIndex + 1));
		const FoldingInfo* lineFI = nullptr;
		for (const FoldingInfo& fi : foldInfo)
			if (static_cast<int>(regexIndex + 1) == fi.recTypeIndex)
			{
				lineFI = &fi;
				break;
			}
		if (lineFI)
		{
			while (level > 0)
			{
				const FoldingInfo& top = stack.back();
				if (!(top.priority > lineFI->priority || (top.priority == lineFI->priority && !lineFI->recursive)
						|| (!top.endRecords.empty() && top.endRecords.find(recCode) != string::npos)))
					break;
				stack.pop_back();
				--level;
				if (stack.back().recursive && stack.back().priority <= lineFI->priority)
					break;
			}
			sci(SCI_SETFOLDLEVEL, static_cast<WPARAM>(line), SC_FOLDLEVELHEADERFLAG | SC_FOLDLEVELBASE | level);
			stack.push_back(*lineFI);
			++level;
			foldExists = true;
		}
		else if (level > 0 && !stack.back().endRecords.empty() && stack.back().endRecords.find(recCode) != string::npos)
		{
			stack.pop_back();
			sci(SCI_SETFOLDLEVEL, static_cast<WPARAM>(line), SC_FOLDLEVELBASE | level--);
		}
		else
			sci(SCI_SETFOLDLEVEL, static_cast<WPARAM>(line), SC_FOLDLEVELBASE | level);
	}
	QApplication::restoreOverrideCursor();
	if (foldExists)
		setupFoldMargin();
	d.folded = foldExists;
	if (g_panel)
		g_panel->enableFoldControls(true, foldExists);
}

void Panel::expandFoldLevel(bool expand, int foldLevel)
{
	const intptr_t lineCount = sci(SCI_GETLINECOUNT);
	for (intptr_t line = 0; line < lineCount; ++line)
	{
		int level = static_cast<int>(sci(SCI_GETFOLDLEVEL, static_cast<WPARAM>(line)));
		if (!(level & SC_FOLDLEVELHEADERFLAG))
			continue;
		level -= SC_FOLDLEVELBASE;
		if (foldLevel < 255 && foldLevel != (level & SC_FOLDLEVELNUMBERMASK))
			continue;
		if ((sci(SCI_GETFOLDEXPANDED, static_cast<WPARAM>(line)) != 0) != expand)
			sci(SCI_TOGGLEFOLD, static_cast<WPARAM>(line));
	}
	renderCurrentPage();
}

void Panel::removeFolding()
{
	expandFoldLevel(true, 255);
	const intptr_t lineCount = sci(SCI_GETLINECOUNT);
	for (intptr_t line = 0; line < lineCount; ++line)
		sci(SCI_SETFOLDLEVEL, static_cast<WPARAM>(line), SC_FOLDLEVELBASE);
	DocInfo& d = doc();
	d.folded = false;
	if (g_panel)
		g_panel->enableFoldControls(!d.foldStructType.empty(), false);
}

void Panel::toggleFolding()
{
	const intptr_t line = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS)));
	intptr_t header = line;
	if (!(sci(SCI_GETFOLDLEVEL, static_cast<WPARAM>(line)) & SC_FOLDLEVELHEADERFLAG))
	{
		header = sci(SCI_GETFOLDPARENT, static_cast<WPARAM>(line));
		if (header == -1)
			return;
	}
	sci(SCI_TOGGLEFOLD, static_cast<WPARAM>(header));
	renderCurrentPage();
}

// ---- preferences (upstream PreferencesDialog)

void Panel::preferencesDialog()
{
	g_config.ensure();
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("FWDataVizPreferences"));
	dlg.setWindowTitle(QStringLiteral("FWDataViz Preferences"));
	auto* form = new QFormLayout(&dlg);
	struct Check { const char* key; const char* text; };
	const Check checks[] = {
		{ "DefaultBackground", "Use the default background color" },
		{ "ShowCalltip", "Show the cursor position data in a calltip" },
		{ "CopyFieldTrim", "Field Copy: trim the padding" },
		{ "HopRightLeftEdge", "Hop Right: to the left edge of the next field" },
		{ "ShowJumpFieldSeqNo", "Jump to Field: show the sequence numbers" },
		{ "ShowMBCharsOnPanel", "Show the multi-byte characters state on the panel" },
	};
	vector<QCheckBox*> boxes;
	for (const Check& c : checks)
	{
		auto* box = new QCheckBox(QLatin1String(c.text), &dlg);
		box->setObjectName(QLatin1String(c.key));
		box->setChecked(g_config.prefBool(c.key));
		form->addRow(box);
		boxes.push_back(box);
	}
	auto* mb = new QComboBox(&dlg);
	mb->setObjectName(QStringLiteral("PanelMBCharState"));
	mb->addItems({ QStringLiteral("As the file type says"), QStringLiteral("Multi-byte characters"), QStringLiteral("Single bytes") });
	const string mbState = g_config.pref("PanelMBCharState", "FT");
	mb->setCurrentIndex(mbState == "Y" ? 1 : (mbState == "N" ? 2 : 0));
	form->addRow(QStringLiteral("Character data:"), mb);
	auto* lpad = new QLineEdit(QString::fromStdString(g_config.pref("PasteFieldLPAD")), &dlg);
	lpad->setObjectName(QStringLiteral("PasteFieldLPAD"));
	form->addRow(QStringLiteral("Field Paste LPAD:"), lpad);
	auto* rpad = new QLineEdit(QString::fromStdString(g_config.pref("PasteFieldRPAD")), &dlg);
	rpad->setObjectName(QStringLiteral("PasteFieldRPAD"));
	form->addRow(QStringLiteral("Field Paste RPAD:"), rpad);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	form->addRow(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	Ini& prefs = g_config.user[CONFIG_PREFS];
	for (size_t i = 0; i < boxes.size(); ++i)
		prefs.set("Preferences", checks[i].key, boxes[i]->isChecked() ? "Y" : "N");
	prefs.set("Preferences", "PanelMBCharState", mb->currentIndex() == 1 ? "Y" : (mb->currentIndex() == 2 ? "N" : "FT"));
	prefs.set("Preferences", "PasteFieldLPAD", lpad->text().toStdString());
	prefs.set("Preferences", "PasteFieldRPAD", rpad->text().toStdString());
	prefs.save();
	if (!doc().fileType.empty())
		visualizeFile(string(), true);
}

// ---- the menu, the panel's docking

enum Menu { MI_PANEL, MI_CONFIG_FILE_TYPES, MI_CONFIG_THEMES, MI_SEP1, MI_FIELD_JUMP, MI_FIELD_LEFT, MI_FIELD_RIGHT, MI_FIELD_COPY,
	MI_FIELD_PASTE, MI_SEP2, MI_PREFERENCES, MI_FOLD_STRUCTS, MI_SEP3, MI_ABOUT, MI_COUNT };
FuncItem g_menu[MI_COUNT];
DockedWidgetData g_dock;

void showPanel(bool show)
{
	if (show && !g_panel)
	{
		g_config.ensure();
		g_panel = new Panel;
		g_dock.hClient = g_panel.data();
		g_dock.pszName = kPluginName;
		g_dock.dlgID = MI_PANEL;
		g_dock.uMask = DWS_DF_CONT_RIGHT;
		g_dock.pszModuleName = "FWDataViz.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_dock));
	}
	if (!g_panel)
		return;
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	host().setMenuCheck(g_menu[MI_PANEL], show);
	if (show)
	{
		g_panelMounted = true;
		g_panel->syncLists();
		Panel::visualizeFile(string(), !doc().fileType.empty(), true);
	}
	else if (g_config.prefBool("ClearVizOnPanelClose"))
		clearVisualize();
}

void togglePanel() { showPanel(!g_panel || !g_panel->isVisible()); }

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, std::string("Fixed Width Data Visualizer. GNU GPL v3.\nThe file types, themes and fold structures are defined in the ini files of ") + Config::configDir().toStdString() + " (Configuration on the panel).");
}

ShortcutKey g_keyPanel{ true, false, false, 0x77 }; // Ctrl+F8
ShortcutKey g_keyJump{ true, true, false, 0x25 };   // Ctrl+Alt+Left
ShortcutKey g_keyLeft{ false, true, false, 0x25 };  // Alt+Left
ShortcutKey g_keyRight{ false, true, false, 0x27 }; // Alt+Right
ShortcutKey g_keyCopy{ false, true, false, 0xBC };  // Alt+,
ShortcutKey g_keyPaste{ false, true, false, 0xBE }; // Alt+.

FuncItem* menuItems()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		auto set = [](int i, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* key = nullptr) {
			nplx::setItemName(g_menu[i], name);
			g_menu[i]._pFunc = fn;
			g_menu[i]._pShKey = key;
		};
		set(MI_PANEL, "Show FWData&Viz Panel", togglePanel, &g_keyPanel);
		set(MI_CONFIG_FILE_TYPES, "Configure &File Types", [] { Panel::openConfigFile(CONFIG_VIZ); });
		set(MI_CONFIG_THEMES, "Configure Color &Themes", [] { Panel::openConfigFile(CONFIG_THEMES); });
		set(MI_FIELD_JUMP, "&Jump to Field", [] { Panel::jumpDialog(); }, &g_keyJump);
		set(MI_FIELD_LEFT, "Hop to &Left edge of the Field", [] { Panel::fieldLeft(); }, &g_keyLeft);
		set(MI_FIELD_RIGHT, "Hop to &Right edge of the Field", [] { Panel::fieldRight(); }, &g_keyRight);
		set(MI_FIELD_COPY, "Field &Copy", [] { Panel::fieldCopy(); }, &g_keyCopy);
		set(MI_FIELD_PASTE, "Field &Paste", [] { Panel::fieldPaste(); }, &g_keyPaste);
		set(MI_PREFERENCES, "Pr&eferences...", [] { Panel::preferencesDialog(); });
		set(MI_FOLD_STRUCTS, "Configure F&old Structures", [] { Panel::openConfigFile(CONFIG_FOLDSTRUCTS); });
		set(MI_ABOUT, "A&bout", about);
	}
	return g_menu;
}

std::string g_iconLight, g_iconDark;
toolbarIconsWithDarkMode g_tbIcon;

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom == host().data()._nppHandle)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_TBMODIFICATION:
				g_iconLight = (pluginDir() + QStringLiteral("/fields.png")).toStdString();
				g_iconDark = (pluginDir() + QStringLiteral("/fields_dark.png")).toStdString();
				g_tbIcon = toolbarIconsWithDarkMode{ nullptr, g_iconLight.c_str(), g_iconDark.c_str() };
				host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_menu[MI_PANEL]._cmdID), reinterpret_cast<LPARAM>(&g_tbIcon));
				break;
			case NPPN_BUFFERACTIVATED:
				clearLexer();
				if (g_panelMounted)
				{
					Panel::visualizeFile(string(), !doc().fileType.empty(), true);
					if (g_panel)
						g_panel->enableFoldControls(!doc().foldStructType.empty(), doc().folded);
				}
				break;
			case NPPN_FILESAVED:
			{
				// a configuration file saved: read again
				const QString path = QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom)));
				if (g_config.loaded && path.startsWith(Config::configDir() + QLatin1Char('/')))
				{
					g_config.load();
					clearLexer();
					if (g_panel)
						g_panel->loadLists();
				}
				break;
			}
			case NPPN_FILEBEFORECLOSE:
				g_docs.erase(QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom))));
				break;
			default: break;
		}
		return;
	}
	if (n->nmhdr.code == SCN_UPDATEUI && g_panelMounted && n->nmhdr.hwndFrom == host().currentView() && !doc().fileType.empty())
		renderCurrentPage();
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests
NPLX_PLUGIN_EXPORT void* nplxFWVizPanel() { return g_panel.data(); }
NPLX_PLUGIN_EXPORT void nplxFWVizVisualize(const char* fileType) { Panel::visualizeFile(fileType ? fileType : "", false); }
NPLX_PLUGIN_EXPORT int nplxFWVizCaretField() { return g_caretFieldIndex; }

NPLX_PLUGIN_ENTRY_POINTS(kPluginName, menuItems(), MI_COUNT, onNotify, onMessage)
