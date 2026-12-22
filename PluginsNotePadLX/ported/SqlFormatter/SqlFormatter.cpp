// Datamodder SQL Formatter (FormatSQL) - Copyright (c) 2026 Datamodder, MIT License (see LICENSE)
//
// NPLX: Datamodder SQL Formatter 1.3.2.18 for NotePadLX (Linux). The formatter, the dialect converter and the INI
// settings vocabulary are upstream's (upstream/formatter.*, dialects.*, settings_io.*, settings_core.h), unchanged.
// dllmain.cpp and settings_dialog.cpp are rewritten on the plugin kit and Qt: the same 42 menu items, regrouped at
// start-up into the Format on Save / Paste List / Number Format / Quotes / Boolean / Change Casing / Comment Style /
// Dialects submenus as upstream does, the same text transforms, Ctrl+Alt+Shift+F, Format on Save (session only),
// the settings dialog with its pages, profiles (<config>/FormatSQL_profiles/*.json), JSON and INI export/import,
// and the settings in <config>/FormatSQL.ini (read and written through upstream's settings_io).

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "upstream/dialects.h"
#include "upstream/formatter.h"
#include "upstream/settings_core.h"
#include "upstream/settings_io.h"

FormatSettings g_settings;

namespace
{
	using nplx::host;
	constexpr char TITLE[] = "Datamodder SQL Formatter";
	constexpr char VERSION[] = "1.3.2.18";

	QWidget* nppWidget() { return static_cast<QWidget*>(host().data()._nppHandle); }

	QString moduleDir()
	{
		Dl_info info{};
		if (dladdr(reinterpret_cast<void*>(&moduleDir), &info) && info.dli_fname)
			return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
		return {};
	}

	// ---- files
	QString configDir() { return QString::fromStdString(host().pluginsConfigDir()); }
	QString iniPath() { return configDir() + QStringLiteral("/FormatSQL.ini"); }
	QString profilesDir()
	{
		const QString d = configDir() + QStringLiteral("/FormatSQL_profiles");
		QDir().mkpath(d);
		return d;
	}
	std::string readTextFile(const QString& path)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly) || f.size() == 0 || f.size() > 512 * 1024)
			return {};
		return f.readAll().toStdString();
	}
	bool writeTextFile(const QString& path, const std::string& content)
	{
		QSaveFile f(path);
		if (!f.open(QIODevice::WriteOnly))
			return false;
		f.write(content.data(), static_cast<qint64>(content.size()));
		return f.commit();
	}

	// upstream save_settings/load_settings: the same sections and keys, here through settings_io (its FormatOnSave
	// is session only and never stored)
	void loadSettings()
	{
		const std::string ini = readTextFile(iniPath());
		const bool fos = g_settings.format_on_save;
		g_settings = ini.empty() ? FormatSettings() : settings_from_ini(ini);
		g_settings.format_on_save = fos;
	}
	void saveSettings()
	{
		QDir().mkpath(configDir());
		writeTextFile(iniPath(), settings_to_ini(g_settings));
	}

	// ---- JSON profiles (upstream settings_to_json / settings_from_json, the same keys)
	std::string jstr(const char* key, const std::string& val) { return std::string("  \"") + key + "\": \"" + val + "\""; }
	std::string jbool(const char* key, bool val) { return std::string("  \"") + key + "\": " + (val ? "true" : "false"); }
	std::string jint(const char* key, int val) { return std::string("  \"") + key + "\": " + std::to_string(val); }
	std::string jsonGetStr(const std::string& j, const char* key)
	{
		const std::string pat = std::string("\"") + key + "\": \"";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return "";
		p += pat.size();
		const auto e = j.find('"', p);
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
	const char* dialectKey(Dialect d)
	{
		switch (d)
		{
			case Dialect::Snowflake: return "snowflake";
			case Dialect::PostgreSQL: return "postgresql";
			case Dialect::MSSQL: return "mssql";
			case Dialect::MySQL: return "mysql";
			case Dialect::SQLite: return "sqlite";
			case Dialect::Databricks: return "databricks";
			default: return "ansi";
		}
	}
	Dialect dialectFromKey(const std::string& s)
	{
		if (s == "snowflake")
			return Dialect::Snowflake;
		if (s == "postgresql")
			return Dialect::PostgreSQL;
		if (s == "mssql")
			return Dialect::MSSQL;
		if (s == "mysql")
			return Dialect::MySQL;
		if (s == "sqlite")
			return Dialect::SQLite;
		if (s == "databricks")
			return Dialect::Databricks;
		return Dialect::ANSI;
	}

	std::string settingsToJson(const FormatSettings& s)
	{
		std::vector<std::string> lines;
		lines.push_back(jstr("dialect", dialectKey(s.dialect)));
		lines.push_back(jstr("kw_case", s.kw_case == KeywordCase::Upper ? "upper" : s.kw_case == KeywordCase::Preserve ? "preserve" : "lower"));
		lines.push_back(jstr("fn_case", s.fn_case == KeywordCase::Upper ? "upper" : s.fn_case == KeywordCase::Preserve ? "preserve" : "lower"));
		lines.push_back(jstr("id_case", s.id_case == IdentCase::Upper ? "upper" : s.id_case == IdentCase::Preserve ? "preserve" : "lower"));
		lines.push_back(jbool("split_cols", s.split_cols));
		lines.push_back(jstr("comma_pos", s.comma_pos == CommaPos::After ? "after" : "before"));
		lines.push_back(jstr("alias_op", s.alias_op == AliasOp::Remove ? "remove" : s.alias_op == AliasOp::LeaveAsIs ? "leave" : "add"));
		lines.push_back(jstr("alias_case", s.alias_case == AliasCase::Upper ? "upper" : "lower"));
		lines.push_back(jbool("align_keywords", s.align_keywords));
		lines.push_back(jbool("align_join_on", s.align_join_on));
		lines.push_back(jstr("case_stmt", s.case_stmt == CaseStmt::ExpandJoined ? "expand_joined" : s.case_stmt == CaseStmt::Inline ? "inline"
					: s.case_stmt == CaseStmt::LeaveAsIs ? "leave" : "expand"));
		lines.push_back(jbool("cte_nl", s.cte_nl));
		lines.push_back(jbool("cte_indent", s.cte_indent));
		lines.push_back(jbool("sub_indent", s.sub_indent));
		lines.push_back(jbool("semi_add", s.semi_add));
		lines.push_back(jstr("semi_pos", s.semi_pos == SemicolonPos::Preserve ? "preserve" : s.semi_pos == SemicolonPos::OwnLine ? "own"
					: s.semi_pos == SemicolonPos::Remove ? "remove" : "same"));
		lines.push_back(jstr("spc_operators", s.spc_operators == SpacesOpt::Add ? "add" : s.spc_operators == SpacesOpt::Remove ? "remove" : "leave"));
		lines.push_back(jstr("spc_functions", s.spc_functions == SpacesOpt::Add ? "add" : s.spc_functions == SpacesOpt::Remove ? "remove" : "leave"));
		lines.push_back(jbool("blank_between", s.blank_between));
		lines.push_back(jstr("blank_lines", s.blank_lines == BlankLines::Preserve ? "preserve" : s.blank_lines == BlankLines::Remove ? "remove" : "merge"));
		lines.push_back(jint("max_length", s.max_length));
		lines.push_back(jbool("strip_inner_outer", s.strip_inner_outer));
		lines.push_back(jstr("fqdn_db", s.fqdn_db));
		lines.push_back(jstr("fqdn_schema", s.fqdn_schema));
		lines.push_back(jbool("align_aliases", s.align_aliases));
		lines.push_back(jbool("align_case_when", s.align_case_when));
		lines.push_back(jint("in_list_wrap", s.in_list_wrap));
		std::string j = "{\n";
		for (size_t i = 0; i < lines.size(); ++i)
			j += lines[i] + (i + 1 < lines.size() ? ",\n" : "\n");
		return j + "}\n";
	}

	FormatSettings settingsFromJson(const std::string& j)
	{
		FormatSettings s;
		auto gs = [&](const char* k) { return jsonGetStr(j, k); };
		auto gb = [&](const char* k, bool d) { return jsonGetBool(j, k, d); };
		auto gi = [&](const char* k, int d) { return jsonGetInt(j, k, d); };
		s.dialect = dialectFromKey(gs("dialect"));
		auto kw = gs("kw_case");
		s.kw_case = kw == "upper" ? KeywordCase::Upper : kw == "preserve" ? KeywordCase::Preserve : KeywordCase::Lower;
		auto fn = gs("fn_case");
		s.fn_case = fn == "upper" ? KeywordCase::Upper : fn == "preserve" ? KeywordCase::Preserve : KeywordCase::Lower;
		auto id = gs("id_case");
		s.id_case = id == "upper" ? IdentCase::Upper : id == "preserve" ? IdentCase::Preserve : IdentCase::Lower;
		s.split_cols = gb("split_cols", true);
		s.comma_pos = gs("comma_pos") == "after" ? CommaPos::After : CommaPos::Before;
		auto ao = gs("alias_op");
		s.alias_op = ao == "remove" ? AliasOp::Remove : ao == "leave" ? AliasOp::LeaveAsIs : AliasOp::Add;
		s.alias_case = gs("alias_case") == "upper" ? AliasCase::Upper : AliasCase::Lower;
		s.align_keywords = gb("align_keywords", true);
		s.align_join_on = gb("align_join_on", true);
		auto cs = gs("case_stmt");
		s.case_stmt = cs == "expand_joined" ? CaseStmt::ExpandJoined : cs == "inline" ? CaseStmt::Inline : cs == "leave" ? CaseStmt::LeaveAsIs : CaseStmt::Expand;
		s.cte_nl = gb("cte_nl", true);
		s.cte_indent = gb("cte_indent", true);
		s.sub_indent = gb("sub_indent", true);
		s.semi_add = gb("semi_add", false);
		auto sp = gs("semi_pos");
		s.semi_pos = sp == "preserve" ? SemicolonPos::Preserve : sp == "own" ? SemicolonPos::OwnLine : sp == "remove" ? SemicolonPos::Remove : SemicolonPos::SameLine;
		auto sop = gs("spc_operators");
		s.spc_operators = sop == "add" ? SpacesOpt::Add : sop == "remove" ? SpacesOpt::Remove : SpacesOpt::LeaveAsIs;
		auto sfn = gs("spc_functions");
		s.spc_functions = sfn == "add" ? SpacesOpt::Add : sfn == "remove" ? SpacesOpt::Remove : SpacesOpt::LeaveAsIs;
		s.blank_between = gb("blank_between", false);
		auto bl = gs("blank_lines");
		s.blank_lines = bl == "preserve" ? BlankLines::Preserve : bl == "remove" ? BlankLines::Remove : BlankLines::Merge;
		s.max_length = gi("max_length", 0);
		s.strip_inner_outer = gb("strip_inner_outer", true);
		s.fqdn_db = gs("fqdn_db");
		s.fqdn_schema = gs("fqdn_schema");
		s.align_aliases = gb("align_aliases", false);
		s.align_case_when = gb("align_case_when", false);
		s.in_list_wrap = gi("in_list_wrap", 0);
		return s;
	}

	QStringList listProfiles()
	{
		QStringList names;
		for (const QFileInfo& fi : QDir(profilesDir()).entryInfoList({ QStringLiteral("*.json") }, QDir::Files, QDir::Name))
			names << fi.completeBaseName();
		return names;
	}

	// ---- the editor
	std::string getText() { return host().text(); }
	void setText(const std::string& text)
	{
		host().sci(SCI_BEGINUNDOACTION);
		host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
		host().sci(SCI_ENDUNDOACTION);
	}
	void replaceSel(const std::string& text)
	{
		host().sci(SCI_BEGINUNDOACTION);
		host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(text.c_str()));
		host().sci(SCI_ENDUNDOACTION);
	}

	// the selection, or the whole document
	template <typename Fn>
	void applyTransform(Fn fn)
	{
		const auto ss = static_cast<size_t>(host().sci(SCI_GETSELECTIONSTART));
		const auto se = static_cast<size_t>(host().sci(SCI_GETSELECTIONEND));
		const std::string buf = getText();
		if (ss != se)
		{
			if (se > buf.size())
				return;
			replaceSel(fn(buf.substr(ss, se - ss)));
		}
		else
		{
			if (buf.empty())
				return;
			setText(fn(buf));
		}
	}

	// ---- Format SQL
	void cmdFormatSql() { applyTransform(format_sql); }
	void cmdMinifySql() { applyTransform(minify_sql); }
	void cmdFormatCopy()
	{
		const auto ss = static_cast<size_t>(host().sci(SCI_GETSELECTIONSTART));
		const auto se = static_cast<size_t>(host().sci(SCI_GETSELECTIONEND));
		const std::string all = getText();
		const std::string src = (ss != se && se <= all.size()) ? all.substr(ss, se - ss) : all;
		if (src.empty())
			return;
		QApplication::clipboard()->setText(QString::fromStdString(format_sql(src)));
	}

	// ---- Format on Save: session only, never written to the .ini
	FuncItem* fosItems();
	void updateFosChecks()
	{
		host().setMenuCheck(fosItems()[0], g_settings.format_on_save);
		host().setMenuCheck(fosItems()[1], !g_settings.format_on_save);
	}
	void cmdFosOn()
	{
		if (!g_settings.format_on_save
			&& QMessageBox::warning(nppWidget(), QStringLiteral("Datamodder SQL Formatter - Format on Save"),
				   QStringLiteral("Format on Save reformats a file every time you save it.\n\nOnly files with the extension .sql, or with the "
								  "language set to SQL, are formatted. All other files are left untouched.\n\nThis option switches itself "
								  "off again when NotePadLX restarts.\n\nTurn Format on Save on?"),
				   QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel)
				!= QMessageBox::Ok)
		{
			updateFosChecks();
			return;
		}
		g_settings.format_on_save = true;
		updateFosChecks();
	}
	void cmdFosOff()
	{
		g_settings.format_on_save = false;
		updateFosChecks();
	}

	// only the buffer being saved, and only when it is SQL
	bool isSqlBuffer(UINT_PTR buf)
	{
		if (static_cast<int>(host().npp(NPPM_GETBUFFERLANGTYPE, buf, 0)) == L_SQL)
			return true;
		return QFileInfo(QString::fromStdString(host().pathOfBuffer(buf))).suffix().compare(QLatin1String("sql"), Qt::CaseInsensitive) == 0;
	}

	// ---- Strip comments
	void cmdStripComments()
	{
		const std::string buf = getText();
		if (buf.empty())
			return;
		std::string out;
		bool inStr = false;
		char strD = 0;
		size_t i = 0;
		while (i <= buf.size())
		{
			const size_t ls = i;
			while (i < buf.size() && buf[i] != '\n')
				++i;
			const size_t le = i;
			const bool hasNl = i < buf.size();
			if (hasNl)
				++i;
			std::string chunk;
			bool hadContent = false, hitComment = false;
			for (size_t j = ls; j < le; ++j)
			{
				const char c = buf[j];
				if (inStr)
				{
					chunk += c;
					hadContent = true;
					if (c == strD && (j + 1 >= le || buf[j + 1] != strD))
						inStr = false;
					continue;
				}
				if (c == '\'' || c == '"')
				{
					inStr = true;
					strD = c;
					chunk += c;
					hadContent = true;
					continue;
				}
				if (c == '-' && j + 1 < le && buf[j + 1] == '-')
				{
					hitComment = true;
					break;
				}
				if (c == '\r')
					continue;
				chunk += c;
				if (c != ' ' && c != '\t')
					hadContent = true;
			}
			if (hadContent)
			{
				while (!chunk.empty() && (chunk.back() == ' ' || chunk.back() == '\t'))
					chunk.pop_back();
				out += chunk;
				if (hasNl)
					out += '\n';
			}
			else if (!hitComment && hasNl)
				out += '\n';
			if (i >= buf.size() && !hasNl)
				break;
		}
		setText(out);
	}

	// ---- Paste List: splits on newlines, tabs, commas and semicolons, so Excel columns and rows both work
	void doPasteList(const std::wstring& sep, bool newlines)
	{
		const std::wstring wtext = QApplication::clipboard()->text().toStdWString();
		if (wtext.empty())
			return;
		std::vector<std::wstring> items;
		std::wstring cur;
		bool inQ = false;
		wchar_t qChar = 0;
		for (size_t j = 0; j <= wtext.size(); ++j)
		{
			const wchar_t c = j < wtext.size() ? wtext[j] : L'\n';
			if (inQ)
			{
				if (c == qChar)
				{
					inQ = false;
					continue;
				}
				cur += c;
				continue;
			}
			if (c == L'\'' || c == L'"')
			{
				inQ = true;
				qChar = c;
				continue;
			}
			if (c == L'\r')
				continue;
			if (c == L'\n' || c == L'\t' || c == L',' || c == L';')
			{
				const size_t s = cur.find_first_not_of(L" \t");
				const size_t e = cur.find_last_not_of(L" \t");
				if (s != std::wstring::npos)
					items.push_back(cur.substr(s, e - s + 1));
				cur.clear();
			}
			else
				cur += c;
		}
		if (items.empty())
			return;
		auto isNumeric = [](const std::wstring& s) {
			if (s.empty())
				return false;
			size_t k = 0;
			if (s[k] == L'-' || s[k] == L'+')
				++k;
			bool hasDigit = false, hasDot = false;
			for (; k < s.size(); ++k)
			{
				if (s[k] >= L'0' && s[k] <= L'9')
					hasDigit = true;
				else if (s[k] == L'.' && !hasDot)
					hasDot = true;
				else
					return false;
			}
			return hasDigit;
		};
		std::wstring result;
		for (size_t k = 0; k < items.size(); ++k)
		{
			if (k > 0)
			{
				result += sep;
				if (newlines)
					result += L'\n';
			}
			if (isNumeric(items[k]))
				result += items[k];
			else
			{
				result += L'\'';
				for (wchar_t c : items[k])
				{
					if (c == L'\'')
						result += L'\'';
					result += c;
				}
				result += L'\'';
			}
		}
		replaceSel(QString::fromStdWString(result).toStdString());
	}
	void cmdPasteLines() { doPasteList(L",", true); }
	void cmdPasteComma() { doPasteList(L",", false); }
	void cmdPasteCommaSp() { doPasteList(L", ", false); }
	void cmdPasteSpace() { doPasteList(L" ", false); }

	// ---- Number format
	void swapTwoChars(char a, char b)
	{
		std::string s = getText();
		if (s.empty())
			return;
		for (char& c : s)
			if (c == a)
				c = '\x01';
		for (char& c : s)
			if (c == b)
				c = a;
		for (char& c : s)
			if (c == '\x01')
				c = b;
		setText(s);
	}
	void cmdNumNlToEn() { swapTwoChars('.', ','); }
	void cmdNumEnToNl() { swapTwoChars(',', '.'); }
	bool digit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }
	std::string fnFrToEn(const std::string& sql)
	{
		std::string tmp;
		for (size_t i = 0; i < sql.size(); ++i)
		{
			if (sql[i] == ' ' && i > 0 && i + 1 < sql.size() && digit(sql[i - 1]) && digit(sql[i + 1]))
				continue;
			tmp += sql[i];
		}
		std::string out;
		for (size_t i = 0; i < tmp.size(); ++i)
			out += (tmp[i] == ',' && i > 0 && i + 1 < tmp.size() && digit(tmp[i - 1]) && digit(tmp[i + 1])) ? '.' : tmp[i];
		return out;
	}
	std::string fnEnToFr(const std::string& sql)
	{
		std::string tmp;
		for (size_t i = 0; i < sql.size(); ++i)
		{
			const char c = sql[i];
			if (c == ',' && i > 0 && i + 3 < sql.size() && digit(sql[i - 1]) && digit(sql[i + 1]) && digit(sql[i + 2]) && digit(sql[i + 3])
				&& (i + 4 >= sql.size() || !digit(sql[i + 4])))
				tmp += ' ';
			else
				tmp += c;
		}
		std::string out;
		for (size_t i = 0; i < tmp.size(); ++i)
			out += (tmp[i] == '.' && i > 0 && i + 1 < tmp.size() && digit(tmp[i - 1]) && digit(tmp[i + 1])) ? ',' : tmp[i];
		return out;
	}
	std::string fnRemoveThousands(const std::string& sql)
	{
		std::string out;
		for (size_t i = 0; i < sql.size(); ++i)
		{
			const char c = sql[i];
			if ((c == ',' || c == '.') && i > 0 && i + 3 < sql.size() && digit(sql[i - 1]) && digit(sql[i + 1]) && digit(sql[i + 2]) && digit(sql[i + 3])
				&& (i + 4 >= sql.size() || !digit(sql[i + 4])))
				continue;
			out += c;
		}
		return out;
	}
	void cmdFrToEn() { applyTransform(fnFrToEn); }
	void cmdEnToFr() { applyTransform(fnEnToFr); }
	void cmdRemoveThousands() { applyTransform(fnRemoveThousands); }

	// ---- Quotes
	void replaceAllChars(char from, char to)
	{
		std::string s = getText();
		if (s.empty())
			return;
		std::replace(s.begin(), s.end(), from, to);
		setText(s);
	}
	void cmdQuoteDqToSq() { replaceAllChars('"', '\''); }
	void cmdQuoteSqToDq() { replaceAllChars('\'', '"'); }
	void cmdQuoteBtToSq() { replaceAllChars('`', '\''); }
	void cmdQuoteSqToBt() { replaceAllChars('\'', '`'); }
	void cmdQuoteDqToBt() { replaceAllChars('"', '`'); }
	void cmdQuoteBtToDq() { replaceAllChars('`', '"'); }

	// ---- string-literal aware scanning, shared by the transforms below
	struct LiteralScan
	{
		bool inStr = false;
		char strD = 0;
		// true when sql[i] is inside a string literal (or opens/closes one); the character is then copied as is
		bool step(const std::string& sql, size_t i)
		{
			const char c = sql[i];
			if (inStr)
			{
				if (c == strD && !(i + 1 < sql.size() && sql[i + 1] == strD))
					inStr = false;
				return true;
			}
			if (c == '\'' || c == '"')
			{
				inStr = true;
				strD = c;
				return true;
			}
			return false;
		}
	};
	bool wordChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
	bool matchWordCi(const std::string& sql, size_t i, const char* word)
	{
		const size_t n = std::strlen(word);
		if (i + n > sql.size())
			return false;
		for (size_t k = 0; k < n; ++k)
			if (std::toupper(static_cast<unsigned char>(sql[i + k])) != word[k])
				return false;
		return i + n >= sql.size() || !wordChar(sql[i + n]);
	}

	// ---- Boolean
	std::string fnBoolToInt(const std::string& sql)
	{
		std::string out;
		LiteralScan scan;
		size_t i = 0;
		while (i < sql.size())
		{
			const char c = sql[i];
			if (scan.step(sql, i))
			{
				out += c;
				++i;
				continue;
			}
			const bool wb = i == 0 || !wordChar(sql[i - 1]);
			if (wb && matchWordCi(sql, i, "TRUE"))
			{
				out += '1';
				i += 4;
				continue;
			}
			if (wb && matchWordCi(sql, i, "FALSE"))
			{
				out += '0';
				i += 5;
				continue;
			}
			out += c;
			++i;
		}
		return out;
	}
	std::string fnIntToBool(const std::string& sql)
	{
		std::string out;
		LiteralScan scan;
		for (size_t i = 0; i < sql.size(); ++i)
		{
			const char c = sql[i];
			if (scan.step(sql, i))
			{
				out += c;
				continue;
			}
			if ((c == '1' || c == '0') && (i == 0 || !wordChar(sql[i - 1])) && (i + 1 >= sql.size() || (!wordChar(sql[i + 1]) && sql[i + 1] != '.')))
			{
				out += c == '1' ? "TRUE" : "FALSE";
				continue;
			}
			out += c;
		}
		return out;
	}
	void cmdBoolToInt() { applyTransform(fnBoolToInt); }
	void cmdIntToBool() { applyTransform(fnIntToBool); }

	// ---- Change Casing (excl. string literals)
	std::string fnCase(const std::string& buf, bool upper)
	{
		std::string out;
		LiteralScan scan;
		for (size_t i = 0; i < buf.size(); ++i)
		{
			const char c = buf[i];
			if (scan.step(buf, i))
				out += c;
			else
				out += static_cast<char>(upper ? std::toupper(static_cast<unsigned char>(c)) : std::tolower(static_cast<unsigned char>(c)));
		}
		return out;
	}
	void cmdLowercaseAll() { applyTransform([](const std::string& s) { return fnCase(s, false); }); }
	void cmdUppercaseAll() { applyTransform([](const std::string& s) { return fnCase(s, true); }); }

	// ---- Comment style
	std::string fnDashToBlock(const std::string& sql)
	{
		std::string out;
		LiteralScan scan;
		size_t i = 0;
		while (i < sql.size())
		{
			const char c = sql[i];
			if (scan.step(sql, i))
			{
				out += c;
				++i;
				continue;
			}
			if (c == '-' && i + 1 < sql.size() && sql[i + 1] == '-')
			{
				size_t j = i + 2;
				while (j < sql.size() && sql[j] != '\n')
					++j;
				std::string comment = sql.substr(i + 2, j - (i + 2));
				while (!comment.empty() && (comment.back() == ' ' || comment.back() == '\r'))
					comment.pop_back();
				out += "/*" + comment + " */";
				i = j;
				continue;
			}
			out += c;
			++i;
		}
		return out;
	}
	std::string fnBlockToDash(const std::string& sql)
	{
		std::string out;
		LiteralScan scan;
		size_t i = 0;
		while (i < sql.size())
		{
			const char c = sql[i];
			if (scan.step(sql, i))
			{
				out += c;
				++i;
				continue;
			}
			if (c == '/' && i + 1 < sql.size() && sql[i + 1] == '*')
			{
				const size_t end = sql.find("*/", i + 2);
				if (end == std::string::npos)
				{
					out += c;
					++i;
					continue;
				}
				const std::string body = sql.substr(i + 2, end - (i + 2));
				if (body.find('\n') == std::string::npos)
				{
					const size_t s = body.find_first_not_of(" \t\r");
					const size_t e = body.find_last_not_of(" \t\r");
					out += "--";
					if (s != std::string::npos)
						out += ' ' + body.substr(s, e - s + 1);
				}
				else
				{
					size_t j = 0;
					while (j < body.size())
					{
						const size_t ls = j;
						while (j < body.size() && body[j] != '\n')
							++j;
						std::string line = body.substr(ls, j - ls);
						while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
							line.pop_back();
						const size_t fs = line.find_first_not_of(" \t*");
						if (fs != std::string::npos)
							out += "-- " + line.substr(fs) + '\n';
						if (j < body.size())
							++j;
					}
					if (!out.empty() && out.back() == '\n')
						out.pop_back();
				}
				i = end + 2;
				continue;
			}
			out += c;
			++i;
		}
		return out;
	}
	std::string fnHashToDash(const std::string& sql)
	{
		std::string out;
		LiteralScan scan;
		for (size_t i = 0; i < sql.size(); ++i)
		{
			const char c = sql[i];
			if (!scan.step(sql, i) && c == '#')
				out += "--";
			else
				out += c;
		}
		return out;
	}
	std::string fnDashToHash(const std::string& sql)
	{
		std::string out;
		LiteralScan scan;
		for (size_t i = 0; i < sql.size(); ++i)
		{
			const char c = sql[i];
			if (!scan.step(sql, i) && c == '-' && i + 1 < sql.size() && sql[i + 1] == '-')
			{
				out += '#';
				++i;
				continue;
			}
			out += c;
		}
		return out;
	}
	void cmdDashToBlock() { applyTransform(fnDashToBlock); }
	void cmdBlockToDash() { applyTransform(fnBlockToDash); }
	void cmdHashToDash() { applyTransform(fnHashToDash); }
	void cmdDashToHash() { applyTransform(fnDashToHash); }

	// ---- Dialects: the source dialect is the menu item's, the target the one set in Settings
	template <Dialect From>
	void cmdConvFrom()
	{
		applyTransform([](const std::string& s) { return convert_dialect(s, From, g_settings.dialect); });
	}

	// ---- Settings dialog (upstream's pages: Dialect, Structure, Casing, Columns, Alignment, Spacing, JOINs, FQDN, Profiles)
	const char* const kDialectDescs[] = {
		"Standard SQL — generic and cross-platform. Good starting point for any database.",
		"Snowflake — uppercase convention, QUALIFY, FLATTEN, LATERAL, semi-structured (:field) syntax.",
		"PostgreSQL — lowercase convention, ::cast, RETURNING, ON CONFLICT, $n parameters.",
		"MS SQL (T-SQL) — uppercase convention, TOP, NOLOCK hints, [bracket] identifiers.",
		"MySQL / MariaDB — uppercase convention, LIMIT, backtick identifiers, MySQL functions.",
		"SQLite — lowercase convention, lightweight single-file database, no stored procedures.",
		"Databricks (Spark SQL) — uppercase convention, Delta Lake, OPTIMIZE, VACUUM, MERGE INTO.",
	};

	void applyDialectPreset(FormatSettings& s, Dialect d)
	{
		s.dialect = d;
		switch (d)
		{
			case Dialect::ANSI: s.kw_case = KeywordCase::Upper; s.fn_case = KeywordCase::Upper; s.id_case = IdentCase::Lower; break;
			case Dialect::Snowflake: s.kw_case = KeywordCase::Upper; s.fn_case = KeywordCase::Upper; s.id_case = IdentCase::Preserve; break;
			case Dialect::PostgreSQL: s.kw_case = KeywordCase::Lower; s.fn_case = KeywordCase::Lower; s.id_case = IdentCase::Lower; break;
			case Dialect::MSSQL: s.kw_case = KeywordCase::Upper; s.fn_case = KeywordCase::Preserve; s.id_case = IdentCase::Preserve; break;
			case Dialect::MySQL: s.kw_case = KeywordCase::Upper; s.fn_case = KeywordCase::Upper; s.id_case = IdentCase::Preserve; break;
			case Dialect::SQLite: s.kw_case = KeywordCase::Lower; s.fn_case = KeywordCase::Lower; s.id_case = IdentCase::Lower; break;
			case Dialect::Databricks: s.kw_case = KeywordCase::Upper; s.fn_case = KeywordCase::Upper; s.id_case = IdentCase::Preserve; break;
		}
	}

	// a group of radio buttons whose ids are the enum values
	class Radios
	{
	public:
		Radios(QWidget* owner, QLayout* layout, std::initializer_list<std::pair<int, const char*>> items, const QString& objectName)
		{
			m_group = new QButtonGroup(owner);
			for (const auto& [id, text] : items)
			{
				auto* b = new QRadioButton(QString::fromUtf8(text));
				b->setObjectName(objectName + QString::number(id));
				m_group->addButton(b, id);
				layout->addWidget(b);
			}
		}
		void set(int id)
		{
			if (QAbstractButton* b = m_group->button(id))
				b->setChecked(true);
		}
		int get() const { return m_group->checkedId(); }
		QButtonGroup* group() const { return m_group; }

	private:
		QButtonGroup* m_group;
	};

	class SettingsDialog : public QDialog
	{
	public:
		explicit SettingsDialog(QWidget* parent)
			: QDialog(parent)
		{
			setObjectName(QStringLiteral("SqlFormatterSettings"));
			setWindowTitle(QStringLiteral("Datamodder SQL Formatter - Settings"));
			auto* root = new QVBoxLayout(this);
			auto* body = new QHBoxLayout;
			root->addLayout(body);
			m_nav = new QListWidget;
			m_nav->setObjectName(QStringLiteral("nav"));
			m_nav->setFixedWidth(130);
			m_pages = new QStackedWidget;
			body->addWidget(m_nav);
			body->addWidget(m_pages, 1);
			connect(m_nav, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);

			buildDialect();
			buildStructure();
			buildCasing();
			buildColumns();
			buildAlignment();
			buildSpacing();
			buildJoins();
			buildFqdn();
			buildProfiles();

			auto* buttons = new QDialogButtonBox;
			buttons->addButton(QStringLiteral("Save"), QDialogButtonBox::AcceptRole)->setObjectName(QStringLiteral("save"));
			buttons->addButton(QDialogButtonBox::Cancel);
			root->addWidget(buttons);
			connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::onSave);
			connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

			m_work = g_settings;
			toUi(m_work);
			m_nav->setCurrentRow(0);
		}

	private:
		QWidget* page(const char* label)
		{
			auto* w = new QWidget;
			m_nav->addItem(QString::fromUtf8(label));
			m_pages->addWidget(w);
			auto* v = new QVBoxLayout(w);
			v->setContentsMargins(4, 0, 0, 0);
			return w;
		}
		static QVBoxLayout* vbox(QWidget* w) { return static_cast<QVBoxLayout*>(w->layout()); }
		QGroupBox* group(QWidget* p, const char* title, bool horizontal = false)
		{
			auto* g = new QGroupBox(QString::fromUtf8(title));
			if (horizontal)
				new QHBoxLayout(g);
			else
				new QVBoxLayout(g);
			vbox(p)->addWidget(g);
			return g;
		}
		QCheckBox* check(QLayout* l, const char* text, const char* name)
		{
			auto* c = new QCheckBox(QString::fromUtf8(text));
			c->setObjectName(QString::fromUtf8(name));
			l->addWidget(c);
			return c;
		}

		void buildDialect()
		{
			QWidget* p = page("Dialect");
			QGroupBox* g = group(p, "SQL Dialect");
			m_dialect = new Radios(this, g->layout(),
				{ { int(Dialect::ANSI), "ANSI  (generic)" }, { int(Dialect::Snowflake), "Snowflake" }, { int(Dialect::PostgreSQL), "PostgreSQL" },
					{ int(Dialect::MSSQL), "MS SQL  (T-SQL)" }, { int(Dialect::MySQL), "MySQL  /  MariaDB" }, { int(Dialect::SQLite), "SQLite" },
					{ int(Dialect::Databricks), "Databricks  (Spark SQL)" } },
				QStringLiteral("dialect"));
			m_dialectDesc = new QLabel;
			m_dialectDesc->setWordWrap(true);
			g->layout()->addWidget(m_dialectDesc);
			auto* apply = new QPushButton(QStringLiteral("Apply dialect defaults"));
			apply->setObjectName(QStringLiteral("applyDialect"));
			g->layout()->addWidget(apply);
			g->layout()->addWidget(new QLabel(QStringLiteral("Adjusts keyword casing and other defaults for the selected dialect.")));
			vbox(p)->addStretch();
			connect(m_dialect->group(), &QButtonGroup::idClicked, this, [this](int) { updateDialectDesc(); });
			connect(apply, &QPushButton::clicked, this, [this] {
				m_work = fromUi();
				applyDialectPreset(m_work, static_cast<Dialect>(m_dialect->get()));
				toUi(m_work);
			});
		}
		void updateDialectDesc()
		{
			const int d = std::clamp(m_dialect->get(), 0, 6);
			m_dialectDesc->setText(QString::fromUtf8(kDialectDescs[d]));
		}

		void buildStructure()
		{
			QWidget* p = page("Structure");
			QGroupBox* g = group(p, "CASE statements");
			m_caseStmt = new Radios(this, g->layout(),
				{ { int(CaseStmt::LeaveAsIs), "Preserve" }, { int(CaseStmt::Expand), "Expand  (each keyword on own line)" },
					{ int(CaseStmt::ExpandJoined), "Expand joined  (WHEN ... THEN on one line)" }, { int(CaseStmt::Inline), "Inline  (all on one line)" } },
				QStringLiteral("case"));
			m_alignCaseWhen = check(g->layout(), "Align THEN columns  (Expand joined only)", "alignCaseWhen");
			m_alignCaseWhen->setContentsMargins(20, 0, 0, 0);
			connect(m_caseStmt->group(), &QButtonGroup::idClicked, this, [this](int) { updateAlignCaseWhen(); });
			g = group(p, "CTEs  (WITH clauses)");
			m_cteNl = check(g->layout(), "Each CTE on a new line", "cteNl");
			m_cteIndent = check(g->layout(), "Indent CTE body", "cteIndent");
			g = group(p, "Subqueries");
			m_subIndent = check(g->layout(), "Indent subqueries relative to parent", "subIndent");
			g = group(p, "Semicolons  (for execution)");
			m_semiAdd = check(g->layout(), "Add if missing", "semiAdd");
			m_semiPos = new Radios(this, g->layout(),
				{ { int(SemicolonPos::Preserve), "Preserve" }, { int(SemicolonPos::SameLine), "Same line as last clause" },
					{ int(SemicolonPos::OwnLine), "Own line" }, { int(SemicolonPos::Remove), "Remove semicolons" } },
				QStringLiteral("semi"));
			vbox(p)->addStretch();
		}
		void updateAlignCaseWhen()
		{
			const bool joined = m_caseStmt->get() == int(CaseStmt::ExpandJoined);
			m_alignCaseWhen->setEnabled(joined);
			if (!joined)
				m_alignCaseWhen->setChecked(false);
		}

		Radios* casing(QWidget* p, const char* title, const QString& name)
		{
			QGroupBox* g = group(p, title, true);
			auto* r = new Radios(this, g->layout(), { { 0, "Preserve" }, { 1, "Lowercase" }, { 2, "Uppercase" } }, name);
			static_cast<QHBoxLayout*>(g->layout())->addStretch();
			return r;
		}
		void buildCasing()
		{
			QWidget* p = page("Casing");
			m_kwCase = casing(p, "Keywords", QStringLiteral("kw"));
			m_fnCase = casing(p, "Functions", QStringLiteral("fn"));
			m_idCase = casing(p, "Identifiers  (table and column names)", QStringLiteral("id"));
			vbox(p)->addStretch();
		}

		void buildColumns()
		{
			QWidget* p = page("Columns");
			QGroupBox* g = group(p, "Columns");
			m_splitCols = check(g->layout(), "Split columns onto separate lines", "splitCols");
			auto* row = new QHBoxLayout;
			row->addWidget(new QLabel(QStringLiteral("Comma position:")));
			auto* commas = new QVBoxLayout;
			m_commaPos = new Radios(this, commas, { { int(CommaPos::Before), "Before column  (, col)" }, { int(CommaPos::After), "After column  (col ,)" } },
				QStringLiteral("comma"));
			row->addLayout(commas);
			row->addStretch();
			static_cast<QVBoxLayout*>(g->layout())->addLayout(row);
			m_alignAliases = check(g->layout(), "Align AS keywords in SELECT lists (comma-before only)", "alignAliases");
			g = group(p, "Column aliases");
			auto* grid = new QHBoxLayout;
			auto* ops = new QVBoxLayout;
			m_aliasOp = new Radios(this, ops,
				{ { int(AliasOp::LeaveAsIs), "Preserve" }, { int(AliasOp::Add), "Add AS keyword" }, { int(AliasOp::Remove), "Remove AS keyword" } },
				QStringLiteral("alias"));
			auto* cases = new QVBoxLayout;
			m_aliasCaseBox = new QWidget;
			auto* caseRow = new QHBoxLayout(m_aliasCaseBox);
			caseRow->setContentsMargins(0, 0, 0, 0);
			m_aliasCase = new Radios(this, caseRow, { { int(AliasCase::Lower), "lowercase" }, { int(AliasCase::Upper), "UPPERCASE" } }, QStringLiteral("aliasCase"));
			cases->addSpacing(20);
			cases->addWidget(m_aliasCaseBox);
			cases->addStretch();
			grid->addLayout(ops);
			grid->addLayout(cases);
			grid->addStretch();
			static_cast<QVBoxLayout*>(g->layout())->addLayout(grid);
			// the AS keyword's case only matters when it is added
			connect(m_aliasOp->group(), &QButtonGroup::idClicked, this, [this](int) { m_aliasCaseBox->setVisible(m_aliasOp->get() == int(AliasOp::Add)); });
			vbox(p)->addStretch();
		}

		void buildAlignment()
		{
			QWidget* p = page("Alignment");
			m_alignKeywords = check(vbox(p), "Right-align keywords to SELECT width", "alignKeywords");
			m_alignJoinOn = check(vbox(p), "Align ON / AND / OR to end of JOIN", "alignJoinOn");
			vbox(p)->addStretch();
		}

		Radios* spaces(QWidget* p, const char* title, const QString& name)
		{
			QGroupBox* g = group(p, title, true);
			auto* r = new Radios(this, g->layout(),
				{ { int(SpacesOpt::LeaveAsIs), "Preserve" }, { int(SpacesOpt::Add), "Add" }, { int(SpacesOpt::Remove), "Remove" } }, name);
			static_cast<QHBoxLayout*>(g->layout())->addStretch();
			return r;
		}
		void buildSpacing()
		{
			QWidget* p = page("Spacing");
			m_spcOps = spaces(p, "Spaces around operators  (a = b)", QStringLiteral("spcOps"));
			m_spcFn = spaces(p, "Spaces inside function calls  (count( * ))", QStringLiteral("spcFn"));
			m_blankBetween = check(vbox(p), "Blank line between clauses", "blankBetween");
			QGroupBox* g = group(p, "Blank lines between statements", true);
			m_blankLines = new Radios(this, g->layout(),
				{ { int(BlankLines::Preserve), "Preserve" }, { int(BlankLines::Merge), "Merge to 1" }, { int(BlankLines::Remove), "Remove all" } },
				QStringLiteral("blank"));
			static_cast<QHBoxLayout*>(g->layout())->addStretch();
			auto* form = new QFormLayout;
			m_maxLength = new QSpinBox;
			m_maxLength->setObjectName(QStringLiteral("maxLength"));
			m_maxLength->setRange(0, 100000);
			m_inListWrap = new QSpinBox;
			m_inListWrap->setObjectName(QStringLiteral("inListWrap"));
			m_inListWrap->setRange(0, 100000);
			form->addRow(QStringLiteral("Max line length  (0 = no limit):"), m_maxLength);
			form->addRow(QStringLiteral("Wrap IN (...) lists when line > N chars  (0 = off):"), m_inListWrap);
			vbox(p)->addLayout(form);
			vbox(p)->addStretch();
		}

		void buildJoins()
		{
			QWidget* p = page("JOINs");
			QGroupBox* g = group(p, "JOINs");
			m_stripIo = check(g->layout(), "Remove INNER / OUTER  (LEFT OUTER JOIN -> LEFT JOIN)", "stripInnerOuter");
			vbox(p)->addStretch();
		}

		void buildFqdn()
		{
			QWidget* p = page("FQDN");
			QGroupBox* g = group(p, "Fully Qualified Object Names");
			auto* form = new QFormLayout;
			m_fqdnDb = new QLineEdit;
			m_fqdnDb->setObjectName(QStringLiteral("fqdnDb"));
			m_fqdnSchema = new QLineEdit;
			m_fqdnSchema->setObjectName(QStringLiteral("fqdnSchema"));
			form->addRow(QStringLiteral("Database (optional):"), m_fqdnDb);
			form->addRow(QStringLiteral("Schema:"), m_fqdnSchema);
			static_cast<QVBoxLayout*>(g->layout())->addLayout(form);
			auto* note = new QLabel(QStringLiteral("Fill in at least a schema. Unqualified tables in FROM / JOIN are automatically prefixed."));
			note->setWordWrap(true);
			g->layout()->addWidget(note);
			vbox(p)->addStretch();
		}

		void buildProfiles()
		{
			QWidget* p = page("Profiles");
			QGroupBox* g = group(p, "Saved profiles", true);
			m_profiles = new QListWidget;
			m_profiles->setObjectName(QStringLiteral("profiles"));
			g->layout()->addWidget(m_profiles);
			auto* side = new QVBoxLayout;
			auto* load = new QPushButton(QStringLiteral("Load"));
			auto* del = new QPushButton(QStringLiteral("Delete"));
			load->setObjectName(QStringLiteral("profileLoad"));
			del->setObjectName(QStringLiteral("profileDelete"));
			side->addWidget(load);
			side->addWidget(del);
			side->addStretch();
			static_cast<QHBoxLayout*>(g->layout())->addLayout(side);
			g = group(p, "Save current settings as profile", true);
			g->layout()->addWidget(new QLabel(QStringLiteral("Name:")));
			m_profileName = new QLineEdit;
			m_profileName->setObjectName(QStringLiteral("profileName"));
			g->layout()->addWidget(m_profileName);
			auto* save = new QPushButton(QStringLiteral("Save"));
			save->setObjectName(QStringLiteral("profileSave"));
			g->layout()->addWidget(save);
			auto* json = new QHBoxLayout;
			auto* exportJson = new QPushButton(QStringLiteral("Export to JSON..."));
			auto* importJson = new QPushButton(QStringLiteral("Import from JSON..."));
			json->addWidget(exportJson);
			json->addWidget(importJson);
			vbox(p)->addLayout(json);
			g = group(p, "Export / import settings as .ini  (for CLI & web playground)", true);
			auto* exportIni = new QPushButton(QStringLiteral("Export as INI..."));
			auto* importIni = new QPushButton(QStringLiteral("Import from INI..."));
			g->layout()->addWidget(exportIni);
			g->layout()->addWidget(importIni);
			vbox(p)->addStretch();
			refreshProfiles();

			auto loadSelected = [this] {
				QListWidgetItem* it = m_profiles->currentItem();
				if (!it)
					return;
				const std::string json = readTextFile(profilesDir() + QLatin1Char('/') + it->text() + QStringLiteral(".json"));
				if (json.empty())
					return;
				m_work = settingsFromJson(json);
				toUi(m_work);
				QMessageBox::information(this, QString::fromUtf8(TITLE), QStringLiteral("Profile '%1' loaded.").arg(it->text()));
			};
			connect(load, &QPushButton::clicked, this, loadSelected);
			connect(m_profiles, &QListWidget::itemDoubleClicked, this, loadSelected);
			connect(save, &QPushButton::clicked, this, [this] {
				const QString name = m_profileName->text().trimmed();
				if (name.isEmpty() || name.contains(QLatin1Char('/')))
					return;
				writeTextFile(profilesDir() + QLatin1Char('/') + name + QStringLiteral(".json"), settingsToJson(fromUi()));
				refreshProfiles();
			});
			connect(del, &QPushButton::clicked, this, [this] {
				QListWidgetItem* it = m_profiles->currentItem();
				if (!it)
					return;
				if (QMessageBox::question(this, QString::fromUtf8(TITLE), QStringLiteral("Delete profile \"%1\"?").arg(it->text())) != QMessageBox::Yes)
					return;
				QFile::remove(profilesDir() + QLatin1Char('/') + it->text() + QStringLiteral(".json"));
				refreshProfiles();
			});
			connect(exportJson, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getSaveFileName(this, QString(), QStringLiteral("settings.json"), QStringLiteral("JSON files (*.json);;All files (*)"));
				if (!f.isEmpty())
					writeTextFile(f, settingsToJson(fromUi()));
			});
			connect(importJson, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getOpenFileName(this, QString(), QString(), QStringLiteral("JSON files (*.json);;All files (*)"));
				const std::string json = f.isEmpty() ? std::string() : readTextFile(f);
				if (!json.empty())
				{
					m_work = settingsFromJson(json);
					toUi(m_work);
				}
			});
			connect(exportIni, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getSaveFileName(this, QString(), QStringLiteral("formatsql-settings.ini"), QStringLiteral("INI files (*.ini);;All files (*)"));
				if (!f.isEmpty())
					writeTextFile(f, settings_to_ini(fromUi()));
			});
			connect(importIni, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getOpenFileName(this, QString(), QString(), QStringLiteral("INI files (*.ini);;All files (*)"));
				const std::string ini = f.isEmpty() ? std::string() : readTextFile(f);
				if (!ini.empty())
				{
					m_work = settings_from_ini(ini);
					toUi(m_work);
				}
			});
		}
		void refreshProfiles()
		{
			m_profiles->clear();
			m_profiles->addItems(listProfiles());
		}

		void toUi(const FormatSettings& s)
		{
			m_dialect->set(int(s.dialect));
			updateDialectDesc();
			m_kwCase->set(int(s.kw_case));
			m_fnCase->set(int(s.fn_case));
			m_idCase->set(int(s.id_case));
			m_splitCols->setChecked(s.split_cols);
			m_alignAliases->setChecked(s.align_aliases);
			m_commaPos->set(int(s.comma_pos));
			m_aliasOp->set(int(s.alias_op));
			m_aliasCase->set(int(s.alias_case));
			m_aliasCaseBox->setVisible(s.alias_op == AliasOp::Add);
			m_alignKeywords->setChecked(s.align_keywords);
			m_alignJoinOn->setChecked(s.align_join_on);
			m_caseStmt->set(int(s.case_stmt));
			m_alignCaseWhen->setChecked(s.case_stmt == CaseStmt::ExpandJoined && s.align_case_when);
			m_alignCaseWhen->setEnabled(s.case_stmt == CaseStmt::ExpandJoined);
			m_cteNl->setChecked(s.cte_nl);
			m_cteIndent->setChecked(s.cte_indent);
			m_subIndent->setChecked(s.sub_indent);
			m_semiAdd->setChecked(s.semi_add);
			m_semiPos->set(int(s.semi_pos));
			m_spcOps->set(int(s.spc_operators));
			m_spcFn->set(int(s.spc_functions));
			m_blankBetween->setChecked(s.blank_between);
			m_blankLines->set(int(s.blank_lines));
			m_maxLength->setValue(s.max_length);
			m_inListWrap->setValue(s.in_list_wrap);
			m_stripIo->setChecked(s.strip_inner_outer);
			m_fqdnDb->setText(QString::fromStdString(s.fqdn_db));
			m_fqdnSchema->setText(QString::fromStdString(s.fqdn_schema));
		}

		FormatSettings fromUi() const
		{
			FormatSettings s = m_work;
			s.dialect = static_cast<Dialect>(m_dialect->get());
			s.kw_case = static_cast<KeywordCase>(m_kwCase->get());
			s.fn_case = static_cast<KeywordCase>(m_fnCase->get());
			s.id_case = static_cast<IdentCase>(m_idCase->get());
			s.split_cols = m_splitCols->isChecked();
			s.align_aliases = m_alignAliases->isChecked();
			s.comma_pos = static_cast<CommaPos>(m_commaPos->get());
			s.alias_op = static_cast<AliasOp>(m_aliasOp->get());
			s.alias_case = static_cast<AliasCase>(m_aliasCase->get());
			s.align_keywords = m_alignKeywords->isChecked();
			s.align_join_on = m_alignJoinOn->isChecked();
			s.case_stmt = static_cast<CaseStmt>(m_caseStmt->get());
			s.align_case_when = s.case_stmt == CaseStmt::ExpandJoined && m_alignCaseWhen->isChecked();
			s.cte_nl = m_cteNl->isChecked();
			s.cte_indent = m_cteIndent->isChecked();
			s.sub_indent = m_subIndent->isChecked();
			s.semi_add = m_semiAdd->isChecked();
			s.semi_pos = static_cast<SemicolonPos>(m_semiPos->get());
			s.spc_operators = static_cast<SpacesOpt>(m_spcOps->get());
			s.spc_functions = static_cast<SpacesOpt>(m_spcFn->get());
			s.blank_between = m_blankBetween->isChecked();
			s.blank_lines = static_cast<BlankLines>(m_blankLines->get());
			s.max_length = m_maxLength->value();
			s.in_list_wrap = m_inListWrap->value();
			s.strip_inner_outer = m_stripIo->isChecked();
			s.fqdn_db = m_fqdnDb->text().trimmed().toStdString();
			s.fqdn_schema = m_fqdnSchema->text().trimmed().toStdString();
			return s;
		}

		void onSave()
		{
			const FormatSettings s = fromUi();
			// a database without a schema is probably a mistake
			if (!s.fqdn_db.empty() && s.fqdn_schema.empty())
			{
				QMessageBox::warning(this, QStringLiteral("Datamodder SQL Formatter – Invalid setting"),
					QStringLiteral("If a database name is filled in, a schema name must also be provided.\n\n"
								   "Use only the Schema field if you want to prefix without a database name."));
				m_nav->setCurrentRow(7);
				return;
			}
			const bool fos = g_settings.format_on_save;
			g_settings = s;
			g_settings.format_on_save = fos;
			saveSettings();
			accept();
		}

		QListWidget* m_nav;
		QStackedWidget* m_pages;
		FormatSettings m_work;
		Radios *m_dialect, *m_caseStmt, *m_semiPos, *m_kwCase, *m_fnCase, *m_idCase, *m_commaPos, *m_aliasOp, *m_aliasCase, *m_spcOps, *m_spcFn, *m_blankLines;
		QLabel* m_dialectDesc;
		QCheckBox *m_alignCaseWhen, *m_cteNl, *m_cteIndent, *m_subIndent, *m_semiAdd, *m_splitCols, *m_alignAliases, *m_alignKeywords, *m_alignJoinOn,
			*m_blankBetween, *m_stripIo;
		QWidget* m_aliasCaseBox;
		QSpinBox *m_maxLength, *m_inListWrap;
		QLineEdit *m_fqdnDb, *m_fqdnSchema, *m_profileName;
		QListWidget* m_profiles;
	};

	void cmdSettings()
	{
		SettingsDialog dlg(nppWidget());
		dlg.exec();
	}

	void cmdAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "A powerful SQL formatter and converter.\nFeatures:\n- Format and minify SQL\n- Multi-dialect support: Snowflake, MS SQL, PostgreSQL, MySQL, Databricks\n- Convert Lists (paste clipboard content as a quoted SQL list)\n- Quote and comment style conversion\n- Number format conversion\nThis plugin is distributed under the MIT license.", nppWidget());
	}

	void cmdHelp()
	{
		const std::string p = (moduleDir() + QStringLiteral("/help.txt")).toStdString();
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
	}

	// ---- the menu: upstream's 42 slots
	constexpr int NFUNCS = 42;
	FuncItem g_funcs[NFUNCS];
	ShortcutKey g_skFormat{ true, true, true, 'F' };
	FuncItem* fosItems() { return &g_funcs[3]; }

	struct Init
	{
		Init()
		{
			const struct
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			} items[NFUNCS] = {
				{ "Format SQL", cmdFormatSql }, { "Minify SQL", cmdMinifySql }, { "Format and Copy", cmdFormatCopy },
				{ "Format on Save: On", cmdFosOn }, { "Format on Save: Off", cmdFosOff }, { "", nullptr },
				{ "Paste List: each value on its own line", cmdPasteLines }, { "Paste List: comma", cmdPasteComma },
				{ "Paste List: comma + space", cmdPasteCommaSp }, { "Paste List: space", cmdPasteSpace }, { "", nullptr },
				{ "NL → EN", cmdNumNlToEn }, { "EN → NL", cmdNumEnToNl }, { "FR/BE → EN", cmdFrToEn }, { "EN → FR/BE", cmdEnToFr },
				{ "Remove thousands", cmdRemoveThousands },
				{ "Double → single", cmdQuoteDqToSq }, { "Single → double", cmdQuoteSqToDq }, { "Backtick → single", cmdQuoteBtToSq },
				{ "Single → backtick", cmdQuoteSqToBt }, { "Double → backtick", cmdQuoteDqToBt }, { "Backtick → double", cmdQuoteBtToDq },
				{ "TRUE/FALSE → 1/0", cmdBoolToInt }, { "1/0 → TRUE/FALSE", cmdIntToBool },
				{ "lowercase", cmdLowercaseAll }, { "UPPERCASE", cmdUppercaseAll },
				{ "-- → /* */", cmdDashToBlock }, { "/* */ → --", cmdBlockToDash }, { "Strip comments", cmdStripComments },
				{ "# → --", cmdHashToDash }, { "-- → #", cmdDashToHash },
				{ "Dialect: from ANSI", cmdConvFrom<Dialect::ANSI> }, { "Dialect: from Snowflake", cmdConvFrom<Dialect::Snowflake> },
				{ "Dialect: from PostgreSQL", cmdConvFrom<Dialect::PostgreSQL> }, { "Dialect: from MS SQL", cmdConvFrom<Dialect::MSSQL> },
				{ "Dialect: from MySQL", cmdConvFrom<Dialect::MySQL> }, { "Dialect: from SQLite", cmdConvFrom<Dialect::SQLite> },
				{ "Dialect: from Databricks", cmdConvFrom<Dialect::Databricks> }, { "", nullptr },
				{ "Settings...", cmdSettings }, { "About", cmdAbout }, { "Help", cmdHelp },
			};
			for (int i = 0; i < NFUNCS; ++i)
			{
				nplx::setItemName(g_funcs[i], items[i].name);
				g_funcs[i]._pFunc = items[i].fn;
			}
			g_funcs[0]._pShKey = &g_skFormat;
			g_funcs[4]._init2Check = true; // Format on Save starts off
		}
	} init;

	// upstream's build_all_submenus: the flat items regrouped into submenus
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
		auto named = [](QAction* a, const QString& text) {
			a->setText(text);
			return a;
		};
		for (int i = 3; i <= 37; ++i)
			mine->removeAction(act(i));
		QAction* before = act(38); // the separator above Settings...

		auto* fos = new QMenu(QStringLiteral("Format on Save"), mine);
		fos->addActions({ named(act(3), QStringLiteral("On")), named(act(4), QStringLiteral("Off")) });
		auto* paste = new QMenu(QStringLiteral("Paste List"), mine);
		paste->addAction(named(act(6), QStringLiteral("Each value on its own line  (a,\nb,\nc)").replace(QLatin1Char('\n'), QStringLiteral("⏎"))));
		paste->addSeparator();
		paste->addActions({ named(act(7), QStringLiteral("Comma  (a,b,c)")), named(act(8), QStringLiteral("Comma + space  (a, b, c)")),
			named(act(9), QStringLiteral("Space  (a b c)")) });
		auto* num = new QMenu(QStringLiteral("Number Format"), mine);
		num->addActions({ named(act(11), QStringLiteral("NL → EN  (1.234,56 → 1,234.56)")), named(act(12), QStringLiteral("EN → NL  (1,234.56 → 1.234,56)")) });
		num->addSeparator();
		num->addActions({ named(act(13), QStringLiteral("FR/BE → EN  (1 234,56 → 1,234.56)")), named(act(14), QStringLiteral("EN → FR/BE  (1,234.56 → 1 234,56)")) });
		num->addSeparator();
		num->addAction(named(act(15), QStringLiteral("Remove thousands  (1.234 / 1,234 → 1234)")));
		auto* quotes = new QMenu(QStringLiteral("Quotes"), mine);
		quotes->addActions({ named(act(16), QStringLiteral("Double → single  (\" → ')")), named(act(17), QStringLiteral("Single → double  (' → \")")) });
		quotes->addSeparator();
		quotes->addActions({ named(act(18), QStringLiteral("Backtick → single  (` → ')")), named(act(19), QStringLiteral("Single → backtick  (' → `)")) });
		quotes->addSeparator();
		quotes->addActions({ named(act(20), QStringLiteral("Double → backtick  (\" → `)")), named(act(21), QStringLiteral("Backtick → double  (` → \")")) });
		auto* boolean = new QMenu(QStringLiteral("Boolean"), mine);
		boolean->addActions({ act(22), act(23) });
		auto* casing = new QMenu(QStringLiteral("Change Casing (excl. string literals)"), mine);
		casing->addActions({ act(24), act(25) });
		auto* comments = new QMenu(QStringLiteral("Comment Style"), mine);
		comments->addActions({ act(26), act(27) });
		comments->addSeparator();
		comments->addActions({ named(act(29), QStringLiteral("# → --  (MySQL → standard)")), named(act(30), QStringLiteral("-- → #  (standard → MySQL)")) });
		comments->addSeparator();
		comments->addAction(act(28));
		auto* dialects = new QMenu(QStringLiteral("Dialects"), mine);
		dialects->addAction(QStringLiteral("Convert to the dialect set in Settings, from:"))->setEnabled(false);
		dialects->addSeparator();
		dialects->addActions({ named(act(31), QStringLiteral("ANSI  (generic)")), named(act(32), QStringLiteral("Snowflake")),
			named(act(33), QStringLiteral("PostgreSQL")), named(act(34), QStringLiteral("MS SQL  (T-SQL)")), named(act(35), QStringLiteral("MySQL / MariaDB")),
			named(act(36), QStringLiteral("SQLite")), named(act(37), QStringLiteral("Databricks  (Spark SQL)")) });

		mine->insertMenu(before, fos);
		mine->insertSeparator(before);
		mine->insertMenu(before, paste);
		mine->insertSeparator(before);
		for (QMenu* m : { num, quotes, boolean, casing, comments, dialects })
			mine->insertMenu(before, m);
	}

	unsigned long long g_saveTick = 0;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadSettings();
				buildSubmenus();
				updateFosChecks();
				break;
			case NPPN_FILEBEFORESAVE:
			{
				if (!g_settings.format_on_save)
					break;
				const UINT_PTR saved = static_cast<UINT_PTR>(n->nmhdr.idFrom);
				const UINT_PTR current = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
				if (saved != current || !isSqlBuffer(saved))
					break;
				const auto now = static_cast<unsigned long long>(QDateTime::currentMSecsSinceEpoch());
				if (now - g_saveTick > 1000)
				{
					g_saveTick = now;
					cmdFormatSql();
				}
				break;
			}
			default: break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

extern "C" NPLX_PLUGIN_EXPORT const char* nplxSqlFormatterFormat(const char* sql)
{
	static std::string out;
	out = format_sql(sql);
	return out.c_str();
}

NPLX_PLUGIN_ENTRY_POINTS("Datamodder SQL Formatter", g_funcs, NFUNCS, notify, message)
