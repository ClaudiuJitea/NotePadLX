// Datamodder File Tools (https://github.com/dm-utils/filetools), Copyright (c) 2026 Datamodder. MIT License (LICENSE).
//
// NPLX: File Tools for NotePadLX (Linux): upstream's data layer (upstream/yaml_tidy.*, yaml_convert.*, json_tools.*,
// csv_tools.*) unchanged on libyaml 0.2.5 (vendor/libyaml, MIT, built in as upstream does), and its dllmain.cpp,
// parquet_tools.cpp, settings_io.cpp and settings_dialog.cpp rewritten on the plugin kit and Qt: the same 38 menu items,
// regrouped at start-up into the YAML / JSON / CSV / Parquet / Format on Save submenus as upstream does, the same
// messages (upstream's Dutch ones included), Ctrl+Alt+Y, settings (<config>/FileTools.ini, profiles in
// <config>/FileTools_profiles/*.json) and Format on Save (session only). Parquet goes through the duckdb command-line
// tool (QProcess) found in Settings, on the PATH or beside this plugin. The console program filetools.exe is not part
// of this port.

#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryFile>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "upstream/csv_tools.h"
#include "upstream/json_tools.h"
#include "upstream/yaml_convert.h"
#include "upstream/yaml_tidy.h"

namespace
{
	const char* const TITLE = "Datamodder File Tools";

	// ---- settings.h / settings_io.cpp
	enum class JsonIndent { Two, Four };
	enum class CsvQuoteMode { OnlyIfNeeded, Always };
	struct YamlSettings
	{
		TidyOptions tidy;
		bool format_on_save = false; // session only, never persisted
		JsonIndent json_indent = JsonIndent::Two;
		bool json_sort_keys = false;
		CsvQuoteMode csv_quote_mode = CsvQuoteMode::OnlyIfNeeded;
		std::string duckdb_path;
	} g_settings;

	nplx::Settings& ini()
	{
		static nplx::Settings s("FileTools.ini");
		return s;
	}

	void loadSettings()
	{
		nplx::Settings& f = ini();
		f.load();
		YamlSettings s;
		s.tidy.indent_step = f.getInt("YAML", "IndentStep", 2);
		s.tidy.tab_width = f.getInt("YAML", "TabWidth", 2);
		s.tidy.max_blank = f.getInt("YAML", "MaxBlank", 1);
		s.tidy.strip_trailing_ws = f.getInt("YAML", "StripTrailingWs", 1) != 0;
		s.tidy.final_newline = f.getInt("YAML", "FinalNewline", 1) != 0;
		s.json_indent = f.get("JSON", "Indent", "2") == "4" ? JsonIndent::Four : JsonIndent::Two;
		s.json_sort_keys = f.getInt("JSON", "SortKeys", 0) != 0;
		s.csv_quote_mode = f.get("CSV", "QuoteMode", "ifneeded") == "always" ? CsvQuoteMode::Always : CsvQuoteMode::OnlyIfNeeded;
		s.duckdb_path = f.get("Parquet", "DuckdbPath");
		s.format_on_save = g_settings.format_on_save;
		g_settings = s;
	}

	void saveSettings()
	{
		nplx::Settings& f = ini();
		f.setInt("YAML", "IndentStep", g_settings.tidy.indent_step);
		f.setInt("YAML", "TabWidth", g_settings.tidy.tab_width);
		f.setInt("YAML", "MaxBlank", g_settings.tidy.max_blank);
		f.setBool("YAML", "StripTrailingWs", g_settings.tidy.strip_trailing_ws);
		f.setBool("YAML", "FinalNewline", g_settings.tidy.final_newline);
		f.set("JSON", "Indent", g_settings.json_indent == JsonIndent::Four ? "4" : "2");
		f.setBool("JSON", "SortKeys", g_settings.json_sort_keys);
		f.set("CSV", "QuoteMode", g_settings.csv_quote_mode == CsvQuoteMode::Always ? "always" : "ifneeded");
		f.set("Parquet", "DuckdbPath", g_settings.duckdb_path);
		f.save();
	}

	// profiles (settings_dialog.cpp)
	std::string jstr(const char* k, const std::string& v) { return std::string("  \"") + k + "\": \"" + v + "\""; }
	std::string jbool(const char* k, bool v) { return std::string("  \"") + k + "\": " + (v ? "true" : "false"); }
	std::string jint(const char* k, int v) { return std::string("  \"") + k + "\": " + std::to_string(v); }
	std::string jsonGetStr(const std::string& j, const char* key)
	{
		const std::string pat = std::string("\"") + key + "\": \"";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return "";
		p += pat.size();
		auto e = j.find('"', p);
		return e == std::string::npos ? "" : j.substr(p, e - p);
	}
	bool jsonGetBool(const std::string& j, const char* key, bool def)
	{
		const std::string pat = std::string("\"") + key + "\": ";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return def;
		p += pat.size();
		if (j.compare(p, 4, "true") == 0)
			return true;
		if (j.compare(p, 5, "false") == 0)
			return false;
		return def;
	}
	int jsonGetInt(const std::string& j, const char* key, int def)
	{
		const std::string pat = std::string("\"") + key + "\": ";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return def;
		p += pat.size();
		if (p < j.size() && (std::isdigit(static_cast<unsigned char>(j[p])) || j[p] == '-'))
			return std::atoi(j.c_str() + p);
		return def;
	}
	std::string settingsToJson(const YamlSettings& s)
	{
		const std::vector<std::string> lines = { jint("indent_step", s.tidy.indent_step), jint("tab_width", s.tidy.tab_width),
			jint("max_blank", s.tidy.max_blank), jbool("strip_trailing_ws", s.tidy.strip_trailing_ws),
			jbool("final_newline", s.tidy.final_newline), jstr("json_indent", s.json_indent == JsonIndent::Four ? "4" : "2"),
			jbool("json_sort_keys", s.json_sort_keys), jstr("csv_quote_mode", s.csv_quote_mode == CsvQuoteMode::Always ? "always" : "ifneeded"),
			jstr("duckdb_path", s.duckdb_path) };
		std::string j = "{\n";
		for (size_t i = 0; i < lines.size(); ++i)
			j += lines[i] + (i + 1 < lines.size() ? ",\n" : "\n");
		return j + "}\n";
	}
	YamlSettings settingsFromJson(const std::string& j)
	{
		YamlSettings s;
		s.tidy.indent_step = jsonGetInt(j, "indent_step", 2);
		s.tidy.tab_width = jsonGetInt(j, "tab_width", 2);
		s.tidy.max_blank = jsonGetInt(j, "max_blank", 1);
		s.tidy.strip_trailing_ws = jsonGetBool(j, "strip_trailing_ws", true);
		s.tidy.final_newline = jsonGetBool(j, "final_newline", true);
		s.json_indent = jsonGetStr(j, "json_indent") == "4" ? JsonIndent::Four : JsonIndent::Two;
		s.json_sort_keys = jsonGetBool(j, "json_sort_keys", false);
		s.csv_quote_mode = jsonGetStr(j, "csv_quote_mode") == "always" ? CsvQuoteMode::Always : CsvQuoteMode::OnlyIfNeeded;
		s.duckdb_path = jsonGetStr(j, "duckdb_path");
		s.format_on_save = g_settings.format_on_save; // not part of a profile
		return s;
	}

	QString profilesDir() { return QString::fromStdString(nplx::host().pluginsConfigDir()) + QStringLiteral("/FileTools_profiles"); }

	QString moduleDir()
	{
		Dl_info info{};
		if (dladdr(reinterpret_cast<void*>(&moduleDir), &info) && info.dli_fname)
			return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
		return {};
	}

	QWidget* nppWidget() { return static_cast<QWidget*>(nplx::host().data()._nppHandle); }
	void msg(const std::string& m, bool warning) { nplx::messageBox(TITLE, m, warning); }

	// ---- editor helpers (dllmain.cpp)
	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }
	std::string getText() { return nplx::host().text(); }
	void setText(const std::string& t)
	{
		sci(SCI_BEGINUNDOACTION);
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(t.c_str()));
		sci(SCI_ENDUNDOACTION);
	}
	void replaceSel(const std::string& t)
	{
		sci(SCI_BEGINUNDOACTION);
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(t.c_str()));
		sci(SCI_ENDUNDOACTION);
	}
	void applyTransform(std::string (*fn)(const std::string&))
	{
		const Sci_Position ss = sci(SCI_GETSELECTIONSTART), se = sci(SCI_GETSELECTIONEND);
		const std::string buf = getText();
		if (ss != se)
		{
			if (se > static_cast<Sci_Position>(buf.size()))
				return;
			replaceSel(fn(buf.substr(static_cast<size_t>(ss), static_cast<size_t>(se - ss))));
		}
		else if (!buf.empty())
			setText(fn(buf));
	}

	std::string tidyFn(const std::string& s) { return yaml_tidy(s, g_settings.tidy); }
	void cmdTidy() { applyTransform(tidyFn); }

	std::string currentSrc()
	{
		const Sci_Position ss = sci(SCI_GETSELECTIONSTART), se = sci(SCI_GETSELECTIONEND);
		const std::string buf = getText();
		if (ss != se && se <= static_cast<Sci_Position>(buf.size()))
			return buf.substr(static_cast<size_t>(ss), static_cast<size_t>(se - ss));
		return buf;
	}

	void cmdValidate()
	{
		if (!yaml_convert_available())
		{
			msg(yaml_validate(""), true);
			return;
		}
		const std::string src = currentSrc();
		if (src.empty())
			return;
		const std::string problem = yaml_validate(src);
		if (problem.empty())
			msg("Geldige YAML.", false);
		else
			msg("Ongeldige YAML:\n\n" + problem, true);
	}

	// the selection or the buffer replaced by fn(src), unless fn returned an error (leading SOH)
	void runStringOp(std::string (*fn)(const std::string&))
	{
		const Sci_Position ss = sci(SCI_GETSELECTIONSTART), se = sci(SCI_GETSELECTIONEND);
		const std::string buf = getText();
		const bool sel = ss != se && se <= static_cast<Sci_Position>(buf.size());
		const std::string src = sel ? buf.substr(static_cast<size_t>(ss), static_cast<size_t>(se - ss)) : buf;
		if (src.empty())
			return;
		const std::string r = fn(src);
		if (!r.empty() && r[0] == '\001')
		{
			msg(r.substr(1), true);
			return;
		}
		if (sel)
			replaceSel(r);
		else
			setText(r);
	}
	void runConvert(std::string (*fn)(const std::string&))
	{
		if (!yaml_convert_available())
		{
			const std::string note = fn("");
			msg(note.empty() || note[0] != '\001' ? note : note.substr(1), true);
			return;
		}
		runStringOp(fn);
	}

	void cmdYamlToJson() { runConvert(yaml_to_json); }
	void cmdJsonToYaml() { runConvert(json_to_yaml); }
	int jsonIndentSetting() { return g_settings.json_indent == JsonIndent::Four ? 4 : 2; }
	std::string jsonPrettyEx(const std::string& s) { return jsontools::reserialize(s, jsonIndentSetting(), g_settings.json_sort_keys); }
	std::string jsonSortEx(const std::string& s) { return jsontools::reserialize(s, jsonIndentSetting(), true); }
	void cmdJsonPretty() { runConvert(jsonPrettyEx); }
	void cmdJsonMinify() { runConvert(json_minify); }
	void cmdJsonSort() { runConvert(jsonSortEx); }
	void cmdJsonEscape() { runStringOp(json_escape); }
	void cmdJsonUnescape() { runStringOp(json_unescape); }
	std::string csvAlignEx(const std::string& s) { return csv_align(s, g_settings.csv_quote_mode == CsvQuoteMode::Always); }
	void cmdCsvAlign() { runStringOp(csvAlignEx); }
	void cmdCsvCompact() { runStringOp(csv_compact); }
	void cmdCsvComma() { runStringOp(csv_to_comma); }
	void cmdCsvSemicolon() { runStringOp(csv_to_semicolon); }
	void cmdCsvAddQuotes() { runStringOp(csv_add_quotes); }
	void cmdCsvRemoveQuotes() { runStringOp(csv_remove_quotes); }
	void cmdCsvTranspose() { runStringOp(csv_transpose); }
	void cmdCsvToJson() { runStringOp(csv_to_json); }
	void cmdJsonToCsv() { runConvert(json_to_csv); }
	bool isConvErr(const std::string& s) { return !s.empty() && s[0] == '\001'; }
	std::string yamlToCsvConv(const std::string& src)
	{
		const std::string j = yaml_to_json(src);
		return isConvErr(j) ? j : jsontools::to_csv(j);
	}
	std::string csvToYamlConv(const std::string& src)
	{
		const std::string j = csv_to_json(src);
		return isConvErr(j) ? j : json_to_yaml(j);
	}
	void cmdYamlToCsv() { runConvert(yamlToCsvConv); }
	void cmdCsvToYaml() { runConvert(csvToYamlConv); }

	// the CSV field the caret is in (delimiter sniffed from the first line, quote-aware)
	int cursorCsvCol()
	{
		const Sci_Position pos = sci(SCI_GETCURRENTPOS);
		const Sci_Position line = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos));
		const Sci_Position lstart = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
		const std::string buf = getText();
		if (lstart < 0 || pos < lstart || pos > static_cast<Sci_Position>(buf.size()))
			return 0;
		char d = ',';
		{
			const size_t e = buf.find('\n');
			const std::string f = buf.substr(0, e == std::string::npos ? buf.size() : e);
			int best = -1;
			for (char cd : { ',', ';', '\t', '|' })
			{
				int n = 0;
				bool q = false;
				for (char c : f)
				{
					if (q)
					{
						if (c == '"')
							q = false;
					}
					else if (c == '"')
						q = true;
					else if (c == cd)
						++n;
				}
				if (n > best)
				{
					best = n;
					d = cd;
				}
			}
		}
		int col = 0;
		bool q = false;
		for (Sci_Position i = lstart; i < pos; ++i)
		{
			const char c = buf[static_cast<size_t>(i)];
			if (q)
			{
				if (c == '"')
					q = false;
			}
			else if (c == '"')
				q = true;
			else if (c == d)
				++col;
		}
		return col;
	}

	void cmdCsvSort()
	{
		const int col = cursorCsvCol();
		const Sci_Position ss = sci(SCI_GETSELECTIONSTART), se = sci(SCI_GETSELECTIONEND);
		const std::string buf = getText();
		const bool sel = ss != se && se <= static_cast<Sci_Position>(buf.size());
		const std::string src = sel ? buf.substr(static_cast<size_t>(ss), static_cast<size_t>(se - ss)) : buf;
		if (src.empty())
			return;
		const std::string r = csv_sort_by_column(src, col);
		if (!r.empty() && r[0] == '\001')
		{
			msg(r.substr(1), true);
			return;
		}
		if (sel)
			replaceSel(r);
		else
			setText(r);
	}

	// ---- Parquet (parquet_tools.cpp): the duckdb command-line tool
	enum class Fmt { Csv, Json, Yaml };

	QString findDuckdb(const std::string& hint)
	{
		const QString h = QString::fromStdString(hint);
		if (!h.isEmpty() && QFileInfo(h).isFile())
			return h;
		const QString onPath = QStandardPaths::findExecutable(QStringLiteral("duckdb"));
		if (!onPath.isEmpty())
			return onPath;
		const QString beside = moduleDir() + QStringLiteral("/duckdb");
		if (QFileInfo(beside).isFile() && QFileInfo(beside).isExecutable())
			return beside;
		return {};
	}

	int runCapture(const QString& exe, const QStringList& args, std::string& out)
	{
		QProcess p;
		p.setProcessChannelMode(QProcess::MergedChannels);
		p.setStandardInputFile(QProcess::nullDevice());
		p.start(exe, args);
		if (!p.waitForStarted(10000))
			return -1;
		p.waitForFinished(-1);
		out += p.readAll().toStdString();
		return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : 1;
	}

	// a SQL string literal
	QString sqlQuote(const QString& s) { return QLatin1Char('\'') + QString(s).replace(QLatin1Char('\''), QStringLiteral("''")) + QLatin1Char('\''); }

	std::string readParquet(const QString& duck, const QString& path, Fmt fmt, long limit, std::string& out)
	{
		if (!QFileInfo(path).isFile())
			return "parquet file not found";
		QString sql = QStringLiteral("SELECT * FROM read_parquet(") + sqlQuote(path) + QLatin1Char(')');
		if (limit > 0)
			sql += QStringLiteral(" LIMIT ") + QString::number(limit);
		out.clear();
		const int code = runCapture(duck, { fmt == Fmt::Csv ? QStringLiteral("-csv") : QStringLiteral("-json"), QStringLiteral("-c"), sql }, out);
		if (code != 0)
		{
			const std::string m = out.empty() ? "duckdb could not be started" : out.substr(0, 2000);
			out.clear();
			return m;
		}
		if (fmt == Fmt::Yaml)
		{
			std::string y = json_to_yaml(out);
			if (isConvErr(y))
			{
				out.clear();
				return "JSON -> YAML failed: " + y.substr(1);
			}
			out.swap(y);
		}
		return "";
	}

	std::string writeParquet(const QString& duck, const std::string& payloadIn, Fmt from, const QString& outPath)
	{
		std::string payload = payloadIn;
		if (from == Fmt::Yaml)
		{
			if (!yaml_convert_available())
				return yaml_validate("");
			std::string j = yaml_to_json(payload);
			if (isConvErr(j))
				return "YAML -> JSON failed: " + j.substr(1);
			payload.swap(j);
		}
		// DuckDB reads files, not pipes
		QTemporaryFile tmp(QDir::tempPath() + QStringLiteral("/ft_XXXXXX") + (from == Fmt::Csv ? QStringLiteral(".csv") : QStringLiteral(".json")));
		if (!tmp.open())
			return "could not write a temporary file";
		tmp.write(payload.data(), static_cast<qint64>(payload.size()));
		tmp.close();
		const QString reader = from == Fmt::Csv ? QStringLiteral("read_csv_auto") : QStringLiteral("read_json_auto");
		const QString sql = QStringLiteral("COPY (SELECT * FROM ") + reader + QLatin1Char('(') + sqlQuote(tmp.fileName()) + QStringLiteral(")) TO ")
			+ sqlQuote(outPath) + QStringLiteral(" (FORMAT PARQUET)");
		std::string res;
		const int code = runCapture(duck, { QStringLiteral("-c"), sql }, res);
		if (code != 0)
			return res.empty() ? "duckdb could not be started" : res.substr(0, 2000);
		return "";
	}

	QString duckdbOrWarn()
	{
		const QString duck = findDuckdb(g_settings.duckdb_path);
		if (duck.isEmpty())
			msg("duckdb niet gevonden. Zet 'm op je PATH of naast de plugin (plugins/FileTools/duckdb). Download: https://duckdb.org/", true);
		return duck;
	}

	QString currentDocPath() { return QString::fromStdString(nplx::host().currentPath()); }
	QString lowerExt(const QString& p)
	{
		const QString name = QFileInfo(p).fileName();
		const int dot = name.lastIndexOf(QLatin1Char('.'));
		return dot < 0 ? QString() : name.mid(dot).toLower();
	}

	void previewParquet(Fmt to)
	{
		const QString p = currentDocPath();
		if (p.isEmpty() || !QFileInfo(p).isFile() || lowerExt(p) != QLatin1String(".parquet"))
		{
			msg("Open eerst een opgeslagen .parquet-bestand.", true);
			return;
		}
		const QString duck = duckdbOrWarn();
		if (duck.isEmpty())
			return;
		std::string out;
		const std::string err = readParquet(duck, p, to, 100000, out);
		if (!err.empty())
		{
			msg("Parquet preview mislukt:\n\n" + err, true);
			return;
		}
		nplx::host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		setText(out);
	}
	void cmdParquetCsv() { previewParquet(Fmt::Csv); }
	void cmdParquetJson() { previewParquet(Fmt::Json); }
	void cmdParquetYaml() { previewParquet(Fmt::Yaml); }

	void exportParquet(Fmt from)
	{
		const QString p = currentDocPath();
		const QString ext = lowerExt(p);
		const bool okExt = (from == Fmt::Csv && ext == QLatin1String(".csv")) || (from == Fmt::Json && ext == QLatin1String(".json"))
			|| (from == Fmt::Yaml && (ext == QLatin1String(".yaml") || ext == QLatin1String(".yml")));
		if (!okExt)
		{
			msg(from == Fmt::Csv ? "Dit werkt op een CSV-document." : from == Fmt::Json ? "Dit werkt op een JSON-document (array van objecten)." : "Dit werkt op een YAML-document.",
				true);
			return;
		}
		const QString duck = duckdbOrWarn();
		if (duck.isEmpty())
			return;
		// <same folder>/<same stem>.parquet, or the temp folder if unsaved
		const QFileInfo fi(p);
		const QString out = fi.isAbsolute() && QFileInfo(fi.absolutePath()).isDir() ? fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".parquet")
																				  : QDir::tempPath() + QStringLiteral("/export.parquet");
		const std::string err = writeParquet(duck, getText(), from, out);
		if (!err.empty())
		{
			msg("Omzetten naar Parquet mislukt:\n\n" + err, true);
			return;
		}
		msg("Parquet geschreven:\n\n" + out.toStdString(), false);
	}
	void cmdCsvToParquet() { exportParquet(Fmt::Csv); }
	void cmdJsonToParquet() { exportParquet(Fmt::Json); }
	void cmdYamlToParquet() { exportParquet(Fmt::Yaml); }

	// ---- Format on Save: session only
	bool confirmFormatOnSave()
	{
		return QMessageBox::question(nppWidget(), QStringLiteral("Datamodder File Tools - Format on Save"),
				   QStringLiteral("Format on Save reindents a file every time you save it.\n\nOnly files with the extension .yaml or .yml are "
								  "reindented. All other files are left untouched.\n\nThis option switches itself off again when NotePadLX "
								  "restarts.\n\nTurn Format on Save on?"))
			== QMessageBox::Yes;
	}
	void cmdFosOn()
	{
		if (g_settings.format_on_save || confirmFormatOnSave())
			g_settings.format_on_save = true;
	}
	void cmdFosOff() { g_settings.format_on_save = false; }

	bool isYamlBuffer(UINT_PTR buf)
	{
		const QString e = lowerExt(QString::fromStdString(nplx::host().pathOfBuffer(buf)));
		return e == QLatin1String(".yaml") || e == QLatin1String(".yml");
	}

	// ---- Settings dialog
	class SettingsDialog : public QDialog
	{
	public:
		explicit SettingsDialog(QWidget* parent) : QDialog(parent)
		{
			setObjectName(QStringLiteral("FileToolsSettings"));
			setWindowTitle(QStringLiteral("Datamodder File Tools - Settings"));
			auto* layout = new QVBoxLayout(this);
			auto* tabs = new QTabWidget(this);
			layout->addWidget(tabs);

			auto* yaml = new QWidget(tabs);
			auto* yf = new QFormLayout(yaml);
			_indent = new QSpinBox(yaml);
			_indent->setRange(1, 16);
			_tabWidth = new QSpinBox(yaml);
			_tabWidth->setRange(1, 16);
			_maxBlank = new QSpinBox(yaml);
			_maxBlank->setRange(0, 99);
			_strip = new QCheckBox(QStringLiteral("Strip trailing whitespace"), yaml);
			_finalNl = new QCheckBox(QStringLiteral("Ensure a final newline"), yaml);
			yf->addRow(QStringLiteral("Indent step (spaces per level):"), _indent);
			yf->addRow(QStringLiteral("Tab width (spaces per tab):"), _tabWidth);
			yf->addRow(QStringLiteral("Max. consecutive blank lines:"), _maxBlank);
			yf->addRow(_strip);
			yf->addRow(_finalNl);
			tabs->addTab(yaml, QStringLiteral("YAML"));

			auto* json = new QWidget(tabs);
			auto* jl = new QVBoxLayout(json);
			auto* jrow = new QHBoxLayout;
			_json2 = new QRadioButton(QStringLiteral("2 spaces"), json);
			_json4 = new QRadioButton(QStringLiteral("4 spaces"), json);
			jrow->addWidget(_json2);
			jrow->addWidget(_json4);
			jrow->addStretch(1);
			jl->addLayout(jrow);
			_sortKeys = new QCheckBox(QStringLiteral("Sort keys by default when pretty-printing"), json);
			jl->addWidget(_sortKeys);
			jl->addStretch(1);
			tabs->addTab(json, QStringLiteral("JSON"));

			auto* csv = new QWidget(tabs);
			auto* cl = new QVBoxLayout(csv);
			_quoteNeeded = new QRadioButton(QStringLiteral("Only when needed  (value contains the delimiter, a quote or a newline)"), csv);
			_quoteAlways = new QRadioButton(QStringLiteral("Always"), csv);
			auto* hint = new QLabel(QStringLiteral("Applies to Align columns. Use CSV -> Add quotes / Remove quotes from the menu for a one-off pass over a file."), csv);
			hint->setWordWrap(true);
			cl->addWidget(_quoteNeeded);
			cl->addWidget(_quoteAlways);
			cl->addWidget(hint);
			cl->addStretch(1);
			tabs->addTab(csv, QStringLiteral("CSV"));

			auto* pq = new QWidget(tabs);
			auto* pl = new QVBoxLayout(pq);
			pl->addWidget(new QLabel(QStringLiteral("Leave empty to search PATH, then next to the plugin:"), pq));
			auto* prow = new QHBoxLayout;
			_duck = new QLineEdit(pq);
			_duck->setObjectName(QStringLiteral("duckdbPath"));
			auto* browse = new QPushButton(QStringLiteral("Browse..."), pq);
			prow->addWidget(_duck, 1);
			prow->addWidget(browse);
			pl->addLayout(prow);
			pl->addStretch(1);
			tabs->addTab(pq, QStringLiteral("Parquet"));
			connect(browse, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("duckdb"));
				if (!f.isEmpty())
					_duck->setText(f);
			});

			auto* beh = new QWidget(tabs);
			auto* bl = new QVBoxLayout(beh);
			_fos = new QCheckBox(QStringLiteral("Format on Save  (reindent .yaml/.yml files on save; off after restart)"), beh);
			bl->addWidget(_fos);
			bl->addWidget(new QLabel(QStringLiteral("Profiles:"), beh));
			auto* profRow = new QHBoxLayout;
			_profiles = new QListWidget(beh);
			_profiles->setObjectName(QStringLiteral("profiles"));
			profRow->addWidget(_profiles, 1);
			auto* profButtons = new QVBoxLayout;
			auto* load = new QPushButton(QStringLiteral("Load"), beh);
			auto* del = new QPushButton(QStringLiteral("Delete"), beh);
			profButtons->addWidget(load);
			profButtons->addWidget(del);
			profButtons->addStretch(1);
			profRow->addLayout(profButtons);
			bl->addLayout(profRow);
			auto* saveRow = new QHBoxLayout;
			_profileName = new QLineEdit(beh);
			auto* saveProfile = new QPushButton(QStringLiteral("Save"), beh);
			saveRow->addWidget(new QLabel(QStringLiteral("Name:"), beh));
			saveRow->addWidget(_profileName, 1);
			saveRow->addWidget(saveProfile);
			bl->addLayout(saveRow);
			auto* ioRow = new QHBoxLayout;
			auto* exportBtn = new QPushButton(QStringLiteral("Export to JSON..."), beh);
			auto* importBtn = new QPushButton(QStringLiteral("Import from JSON..."), beh);
			ioRow->addWidget(exportBtn);
			ioRow->addWidget(importBtn);
			bl->addLayout(ioRow);
			tabs->addTab(beh, QStringLiteral("Behavior"));

			connect(load, &QPushButton::clicked, this, [this] {
				QListWidgetItem* it = _profiles->currentItem();
				if (!it)
					return;
				QFile f(profilesDir() + QLatin1Char('/') + it->text() + QStringLiteral(".json"));
				if (!f.open(QIODevice::ReadOnly))
					return;
				YamlSettings s = settingsFromJson(f.readAll().toStdString());
				s.format_on_save = _fos->isChecked();
				toUi(s);
				QMessageBox::information(this, QString::fromUtf8(TITLE), QStringLiteral("Profile '%1' loaded.").arg(it->text()));
			});
			connect(del, &QPushButton::clicked, this, [this] {
				QListWidgetItem* it = _profiles->currentItem();
				if (!it || QMessageBox::question(this, QString::fromUtf8(TITLE), QStringLiteral("Delete profile \"%1\"?").arg(it->text())) != QMessageBox::Yes)
					return;
				QFile::remove(profilesDir() + QLatin1Char('/') + it->text() + QStringLiteral(".json"));
				refreshProfiles();
			});
			connect(saveProfile, &QPushButton::clicked, this, [this] {
				const QString name = _profileName->text().trimmed();
				if (name.isEmpty() || name.contains(QLatin1Char('/')))
					return;
				QDir().mkpath(profilesDir());
				writeText(profilesDir() + QLatin1Char('/') + name + QStringLiteral(".json"), settingsToJson(fromUi()));
				refreshProfiles();
			});
			connect(exportBtn, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getSaveFileName(this, QStringLiteral("Export settings"), QStringLiteral("settings.json"), QStringLiteral("JSON files (*.json);;All files (*)"));
				if (!f.isEmpty())
					writeText(f, settingsToJson(fromUi()));
			});
			connect(importBtn, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Import settings"), QString(), QStringLiteral("JSON files (*.json);;All files (*)"));
				QFile file(f);
				if (f.isEmpty() || !file.open(QIODevice::ReadOnly))
					return;
				YamlSettings s = settingsFromJson(file.readAll().toStdString());
				s.format_on_save = _fos->isChecked();
				toUi(s);
			});

			auto* buttons = new QDialogButtonBox(this);
			buttons->addButton(QStringLiteral("Save"), QDialogButtonBox::AcceptRole);
			buttons->addButton(QDialogButtonBox::Cancel);
			layout->addWidget(buttons);
			connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
			connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
			toUi(g_settings);
			refreshProfiles();
		}

		void toUi(const YamlSettings& s)
		{
			_indent->setValue(s.tidy.indent_step);
			_tabWidth->setValue(s.tidy.tab_width);
			_maxBlank->setValue(s.tidy.max_blank);
			_strip->setChecked(s.tidy.strip_trailing_ws);
			_finalNl->setChecked(s.tidy.final_newline);
			(s.json_indent == JsonIndent::Four ? _json4 : _json2)->setChecked(true);
			_sortKeys->setChecked(s.json_sort_keys);
			(s.csv_quote_mode == CsvQuoteMode::Always ? _quoteAlways : _quoteNeeded)->setChecked(true);
			_duck->setText(QString::fromStdString(s.duckdb_path));
			_fos->setChecked(s.format_on_save);
		}

		YamlSettings fromUi() const
		{
			YamlSettings s;
			s.tidy.indent_step = _indent->value();
			s.tidy.tab_width = _tabWidth->value();
			s.tidy.max_blank = _maxBlank->value();
			s.tidy.strip_trailing_ws = _strip->isChecked();
			s.tidy.final_newline = _finalNl->isChecked();
			s.json_indent = _json4->isChecked() ? JsonIndent::Four : JsonIndent::Two;
			s.json_sort_keys = _sortKeys->isChecked();
			s.csv_quote_mode = _quoteAlways->isChecked() ? CsvQuoteMode::Always : CsvQuoteMode::OnlyIfNeeded;
			s.duckdb_path = _duck->text().trimmed().toStdString();
			s.format_on_save = _fos->isChecked();
			return s;
		}

		bool fosChecked() const { return _fos->isChecked(); }

	private:
		static void writeText(const QString& path, const std::string& text)
		{
			QFile f(path);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				f.write(text.data(), static_cast<qint64>(text.size()));
		}
		void refreshProfiles()
		{
			_profiles->clear();
			for (const QString& f : QDir(profilesDir()).entryList({ QStringLiteral("*.json") }, QDir::Files, QDir::Name))
				_profiles->addItem(f.chopped(5));
		}

		QSpinBox *_indent, *_tabWidth, *_maxBlank;
		QCheckBox *_strip, *_finalNl, *_sortKeys, *_fos;
		QRadioButton *_json2, *_json4, *_quoteNeeded, *_quoteAlways;
		QLineEdit *_duck, *_profileName;
		QListWidget* _profiles;
	};

	void cmdSettings()
	{
		SettingsDialog dlg(nppWidget());
		if (dlg.exec() != QDialog::Accepted)
			return;
		const bool wasOn = g_settings.format_on_save;
		YamlSettings s = dlg.fromUi();
		if (s.format_on_save && !wasOn && !confirmFormatOnSave())
			s.format_on_save = false;
		g_settings = s;
		saveSettings();
	}

	void cmdAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Tidy, validate and convert YAML, JSON and CSV directly in NotePadLX.\nFeatures:\n- Reindent / tidy YAML (Ctrl+Alt+Y)\n- JSON: pretty-print, minify, sort keys, escape/unescape\n- CSV: align columns, compact, delimiter convert, sort, transpose, add/remove quotes\n- Convert between YAML, JSON, CSV and Parquet (via duckdb)\n- Format on Save, with a Settings dialog and saved profiles\nDistributed under the MIT license.");
	}

	void cmdHelp()
	{
		const std::string p = (moduleDir() + QStringLiteral("/help.txt")).toStdString();
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
	}

	// ---- the menu
	constexpr int NFUNCS = 38;
	FuncItem g_funcs[NFUNCS];
	ShortcutKey g_skTidy{ true, true, false, 'Y' };

	struct Init
	{
		Init()
		{
			struct Item
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			};
			const Item items[NFUNCS] = { { "Reindent / tidy", cmdTidy }, { "", nullptr }, { "Validate", cmdValidate },
				{ "YAML \u2192 JSON", cmdYamlToJson }, { "YAML \u2192 CSV", cmdYamlToCsv }, { "YAML \u2192 Parquet  (file)", cmdYamlToParquet },
				{ "", nullptr }, { "JSON: Pretty-print", cmdJsonPretty }, { "JSON: Minify", cmdJsonMinify }, { "JSON: Sort keys", cmdJsonSort },
				{ "JSON: Escape as string", cmdJsonEscape }, { "JSON: Unescape string", cmdJsonUnescape }, { "JSON \u2192 YAML", cmdJsonToYaml },
				{ "JSON \u2192 CSV", cmdJsonToCsv }, { "JSON \u2192 Parquet  (file)", cmdJsonToParquet }, { "", nullptr },
				{ "CSV: Align columns", cmdCsvAlign }, { "CSV: Compact", cmdCsvCompact }, { "CSV: To comma delimiter", cmdCsvComma },
				{ "CSV: To semicolon delimiter", cmdCsvSemicolon }, { "CSV: Sort by column at cursor", cmdCsvSort }, { "CSV: Transpose", cmdCsvTranspose },
				{ "CSV: Add quotes", cmdCsvAddQuotes }, { "CSV: Remove quotes", cmdCsvRemoveQuotes }, { "CSV \u2192 JSON", cmdCsvToJson },
				{ "CSV \u2192 YAML", cmdCsvToYaml }, { "CSV \u2192 Parquet  (file)", cmdCsvToParquet }, { "", nullptr },
				{ "Parquet \u2192 CSV  (preview)", cmdParquetCsv }, { "Parquet \u2192 JSON  (preview)", cmdParquetJson },
				{ "Parquet \u2192 YAML  (preview)", cmdParquetYaml }, { "", nullptr }, { "Format on Save: On", cmdFosOn },
				{ "Format on Save: Off", cmdFosOff }, { "", nullptr }, { "Settings...", cmdSettings }, { "About", cmdAbout }, { "Help", cmdHelp } };
			for (int i = 0; i < NFUNCS; i++)
			{
				nplx::setItemName(g_funcs[i], items[i].name);
				g_funcs[i]._pFunc = items[i].fn;
			}
			g_funcs[0]._pShKey = &g_skTidy;
		}
	} init;

	// upstream's build_all_submenus: the flat items regrouped into YAML / JSON / CSV / Parquet / Format on Save
	QMenu* findMyMenu()
	{
		auto* win = qobject_cast<QMainWindow*>(nppWidget());
		if (!win || !win->menuBar())
			return nullptr;
		for (QAction* top : win->menuBar()->actions())
			if (QMenu* m = top->menu())
				for (QAction* a : m->actions())
					if (a->menu() && a->menu()->title() == QString::fromUtf8(TITLE))
						return a->menu();
		return nullptr;
	}

	void buildSubmenus()
	{
		QMenu* mine = findMyMenu();
		if (!mine)
			return;
		const QList<QAction*> flat = mine->actions();
		if (flat.size() < NFUNCS)
			return;
		auto act = [&](int i) { return flat[i]; };
		auto named = [](QAction* a, const char* text) {
			a->setText(QString::fromUtf8(text));
			return a;
		};
		for (int i = 2; i <= 33; ++i)
			mine->removeAction(act(i));
		auto* y = new QMenu(QStringLiteral("YAML"), mine);
		y->addAction(act(2));
		y->addSeparator();
		y->addActions({ act(3), act(4), act(5) });
		auto* j = new QMenu(QStringLiteral("JSON"), mine);
		j->addActions({ named(act(7), "Pretty-print"), named(act(8), "Minify"), named(act(9), "Sort keys") });
		j->addSeparator();
		j->addActions({ named(act(10), "Escape as string"), named(act(11), "Unescape string") });
		j->addSeparator();
		j->addActions({ act(12), act(13), act(14) });
		auto* c = new QMenu(QStringLiteral("CSV"), mine);
		c->addActions({ named(act(16), "Align columns"), named(act(17), "Compact") });
		c->addSeparator();
		c->addActions({ named(act(18), "To comma delimiter"), named(act(19), "To semicolon delimiter"), named(act(20), "Sort by column at cursor"),
			named(act(21), "Transpose") });
		c->addSeparator();
		c->addActions({ named(act(22), "Add quotes"), named(act(23), "Remove quotes") });
		c->addSeparator();
		c->addActions({ act(24), act(25), act(26) });
		auto* p = new QMenu(QStringLiteral("Parquet"), mine);
		p->addActions({ act(28), act(29), act(30) });
		p->addSeparator();
		p->addActions({ act(26), act(14), act(5) });
		auto* f = new QMenu(QStringLiteral("Format on Save"), mine);
		f->addActions({ named(act(32), "On"), named(act(33), "Off") });
		QAction* before = act(34);
		mine->insertMenu(before, y);
		mine->insertMenu(before, j);
		mine->insertMenu(before, c);
		mine->insertMenu(before, p);
		mine->insertSeparator(before);
		mine->insertMenu(before, f);
	}

	unsigned long long g_saveTick = 0;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadSettings();
				buildSubmenus();
				break;
			case NPPN_FILEBEFORESAVE:
			{
				if (!g_settings.format_on_save)
					break;
				const UINT_PTR saved = static_cast<UINT_PTR>(n->nmhdr.idFrom);
				const UINT_PTR current = static_cast<UINT_PTR>(nplx::host().npp(NPPM_GETCURRENTBUFFERID));
				if (saved != current || !isYamlBuffer(saved))
					break;
				const unsigned long long now = static_cast<unsigned long long>(QDateTime::currentMSecsSinceEpoch());
				if (now - g_saveTick > 1000)
				{
					g_saveTick = now;
					cmdTidy();
				}
				break;
			}
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Datamodder File Tools", g_funcs, NFUNCS, notify, message)
