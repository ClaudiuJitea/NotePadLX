// Comment Toggler (https://github.com/ScienceDiscoverer/CommentToggler), ported to NotePadLX (Linux).
// GPL v3 (see LICENSE).
//
// NPLX: the toggling (doToggleComment, togSingSelLineComm, togMultiSelLineComm, togBlockComm and their helpers) is
// upstream's, with std::string in place of VirtualAlloc buffers. The comment markers came from a hand parser of
// %APPDATA%\Notepad++\langs.xml on a thread; here QXmlStreamReader reads NotePadLX's langs.xml (or langs.model.xml)
// and its user defined languages on first use. The language table covers the NotePadLX LangType enum (upstream
// stops at TypeScript). No default shortcut: Ctrl+Q is NotePadLX's own "Toggle Single Line Comment", and two
// actions on one key would both stop working; assign one in Settings > Shortcut Mapper > Plugin commands.

#include <QDir>
#include <QFile>
#include <QString>
#include <QXmlStreamReader>

#include <dlfcn.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

typedef unsigned long long int ui64;
typedef signed long long int i64;

#define NPOS 0xFFFFFFFFFFFFFFFFull
#define FIND_BEFORE 0x0
#define FIND_AFTER  0x1
#define CLOSING     0x0
#define OPENING     0x2

namespace
{
	struct Selection
	{
		ui64 beg;
		ui64 end;
		ui64 idx;
	};

	struct Markers
	{
		std::string c;   // line comment
		std::string bcb; // block comment begin
		std::string bce; // block comment end
	};

	struct UserLang
	{
		std::string name;
		std::string ext; // space separated
		Markers m;
	};

	// langs.xml names, indexed by LangType (upstream table, extended to the end of the NotePadLX enum)
	const char* const langNames[] = {
		"normal", "php", "c", "cpp", "cs", "objc", "java", "rc", "html", "xml", "makefile", "pascal", "batch", "ini",
		"nfo", "L_USER", "asp", "sql", "vb", "L_JS", "css", "perl", "python", "lua", "tex", "fortran", "bash",
		"actionscript", "nsis", "tcl", "lisp", "scheme", "asm", "diff", "props", "postscript", "ruby", "smalltalk",
		"vhdl", "kix", "autoit", "caml", "ada", "verilog", "matlab", "haskell", "inno", "searchResult", "cmake", "yaml",
		"cobol", "gui4cli", "d", "powershell", "r", "jsp", "coffeescript", "json", "javascript.js", "fortran77",
		"baanc", "srec", "ihex", "tehex", "swift", "asn1", "avs", "blitzbasic", "purebasic", "freebasic", "csound",
		"erlang", "escript", "forth", "latex", "mmixal", "nim", "nncrontab", "oscript", "rebol", "registry", "rust",
		"spice", "txt2tags", "visualprolog", "typescript", "json5", "mssql", "gdscript", "hollywood", "go", "raku",
		"toml", "sas", "errorlist", "escseq", "fcST",
	};
	constexpr int langCount = sizeof(langNames) / sizeof(langNames[0]);
	static_assert(langCount == L_EXTERNAL, "langNames must follow enum LangType");

	std::vector<Markers> langs(langCount);
	std::vector<UserLang> userLangs;
	bool dbLoaded = false;

	NppHandle scintilla = nullptr;
	std::string line_comm, block_beg, block_end;
	ui64 line_comm_s = 0, block_beg_s = 0, block_end_s = 0;
	std::vector<Selection> selects;

	i64 m2scintilla(UINT id, ui64 wp = 0, ui64 lp = 0)
	{
		return nplx::host().sciOn(scintilla, id, static_cast<WPARAM>(wp), static_cast<LPARAM>(lp));
	}

	// ---- the comment marker database (NPLX: replaces commDbLoadingThread / extractUserLangInfo)

	std::string npp8(UINT msg)
	{
		const LRESULT len = nplx::host().npp(msg, 0, 0);
		if (len <= 0)
			return {};
		std::string s(static_cast<size_t>(len) + 1, '\0');
		nplx::host().npp(msg, s.size(), reinterpret_cast<LPARAM>(s.data()));
		s.resize(std::strlen(s.c_str()));
		return s;
	}

	QStringList dataDirs()
	{
		QStringList dirs;
		const QString settings = QString::fromStdString(npp8(NPPM_GETNPPSETTINGSDIRPATH_UTF8));
		const QString nppDir = QString::fromStdString(npp8(NPPM_GETNPPDIRECTORY_UTF8));
		if (!settings.isEmpty())
			dirs << settings;
		if (qEnvironmentVariableIsSet("NPLX_DATA_DIR"))
			dirs << qEnvironmentVariable("NPLX_DATA_DIR");
		if (!nppDir.isEmpty())
			dirs << nppDir << nppDir + QStringLiteral("/../share/notepadlx");
		dirs << QStringLiteral("/usr/local/share/notepadlx") << QStringLiteral("/usr/share/notepadlx");
		return dirs;
	}

	bool readLangs(const QString& path)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			return false;
		QXmlStreamReader xml(&f);
		while (xml.readNextStartElement() || !xml.atEnd())
		{
			if (xml.isStartElement() && xml.name() == QLatin1String("Language"))
			{
				const auto a = xml.attributes();
				const QString name = a.value(QLatin1String("name")).toString();
				for (int i = 0; i < langCount; ++i)
				{
					if (name == QLatin1String(langNames[i]) || (i == L_JAVASCRIPT && name == QLatin1String("javascript") && langs[i].c.empty()))
					{
						langs[i].c = a.value(QLatin1String("commentLine")).toString().toStdString();
						langs[i].bcb = a.value(QLatin1String("commentStart")).toString().toStdString();
						langs[i].bce = a.value(QLatin1String("commentEnd")).toString().toStdString();
						break;
					}
				}
			}
			if (xml.hasError())
				break;
			xml.readNext();
		}
		return true;
	}

	void readUserLangs(const QString& path)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			return;
		QXmlStreamReader xml(&f);
		UserLang* current = nullptr;
		while (!xml.atEnd() && !xml.hasError())
		{
			xml.readNext();
			if (!xml.isStartElement())
				continue;
			if (xml.name() == QLatin1String("UserLang"))
			{
				userLangs.push_back({ xml.attributes().value(QLatin1String("name")).toString().toStdString(),
					xml.attributes().value(QLatin1String("ext")).toString().toStdString(), {} });
				current = &userLangs.back();
			}
			else if (current && xml.name() == QLatin1String("Keywords") && xml.attributes().value(QLatin1String("name")) == QLatin1String("Comments"))
			{
				// "00// 01 02((EOL)) 03/* 04*/": 00 line comment, 03 block begin, 04 block end
				for (const QString& tok : xml.readElementText().split(QLatin1Char(' '), Qt::SkipEmptyParts))
				{
					const QString v = tok.mid(2);
					if (tok.startsWith(QLatin1String("00")))
						current->m.c = v.toStdString();
					else if (tok.startsWith(QLatin1String("03")))
						current->m.bcb = v.toStdString();
					else if (tok.startsWith(QLatin1String("04")))
						current->m.bce = v.toStdString();
				}
			}
		}
	}

	void loadCommentDb()
	{
		if (dbLoaded)
			return;
		dbLoaded = true;
		const QStringList dirs = dataDirs();
		for (const QString& d : dirs)
		{
			if (readLangs(d + QStringLiteral("/langs.xml")) || readLangs(d + QStringLiteral("/langs.model.xml")))
				break;
		}
		if (langs[L_BATCH].c == "REM") // Fix command line comment
			langs[L_BATCH].c += " ";

		for (const QString& d : dirs)
		{
			readUserLangs(d + QStringLiteral("/userDefineLang.xml"));
			const QDir udl(d + QStringLiteral("/userDefineLangs"));
			for (const QString& fn : udl.entryList({ QStringLiteral("*.xml") }, QDir::Files, QDir::Name))
				readUserLangs(udl.filePath(fn));
		}
	}

	// ---- upstream helpers

	std::string lineBuffer(ui64 line)
	{
		const ui64 line_l = m2scintilla(SCI_LINELENGTH, line); // Including any line end characters
		std::string b(line_l + 1, '\0');
		m2scintilla(SCI_GETLINE, line, reinterpret_cast<ui64>(b.data())); // not NUL terminated
		b.resize(line_l);
		return b;
	}

	ui64 fnd1stNonSp(ui64 line, ui64* h_sp = nullptr) // first non-horizontal space character in line
	{
		const std::string line_b = lineBuffer(line);
		ui64 sp = 0;
		for (ui64 i = 0; i < line_b.size(); ++i)
		{
			if (line_b[i] != '\t' && line_b[i] != ' ')
			{
				if (line_b[i] == '\r' || line_b[i] == '\n')
					break;
				if (h_sp)
					*h_sp = sp;
				return i;
			}
			++sp;
		}
		if (h_sp)
			*h_sp = sp;
		return NPOS;
	}

	std::string range(ui64 beg, ui64 end)
	{
		return nplx::host().sciOn(scintilla, SCI_GETLENGTH) >= 0 && end > beg
			? [&]() {
				std::string s(end - beg + 1, '\0');
				Sci_TextRangeFull tr{ { static_cast<Sci_Position>(beg), static_cast<Sci_Position>(end) }, s.data() };
				m2scintilla(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<ui64>(&tr));
				s.resize(std::strlen(s.c_str()));
				return s;
			}()
			: std::string();
	}

	bool isComment(ui64 pos) // Checks if text at pos is comment start
	{
		if (pos == NPOS)
			return false;
		return range(pos, pos + line_comm_s) == line_comm;
	}

	bool isLineBeg(ui64 pos)
	{
		const ui64 line = m2scintilla(SCI_LINEFROMPOSITION, pos);
		const ui64 line_beg = m2scintilla(SCI_POSITIONFROMLINE, line);
		if (pos == line_beg)
			return true;
		for (char c : range(line_beg, pos))
		{
			if (c != '\t' && c != ' ')
				return false;
		}
		return true;
	}

	bool isLineEnd(ui64 pos)
	{
		const ui64 line = m2scintilla(SCI_LINEFROMPOSITION, pos);
		const ui64 line_end = m2scintilla(SCI_GETLINEENDPOSITION, line);
		const ui64 line_beg = m2scintilla(SCI_POSITIONFROMLINE, line);
		if (line_end == static_cast<ui64>(m2scintilla(SCI_GETTEXTLENGTH)))
			return true;
		if (pos == line_end || pos == line_beg)
			return true;
		for (char c : range(pos, line_end))
		{
			if (c != '\t' && c != ' ')
				return false;
		}
		return true;
	}

	bool isPosBegLine(ui64 pos, ui64 line)
	{
		return pos == static_cast<ui64>(m2scintilla(SCI_POSITIONFROMLINE, line));
	}

	bool isBlockComm(ui64 pos, ui64 mode)
	{
		const std::string& bcomm = (mode & OPENING) ? block_beg : block_end;
		const ui64 bcomm_s = bcomm.size();
		if (mode & FIND_AFTER)
			return range(pos, pos + bcomm_s) == bcomm;
		if (pos < bcomm_s)
			return false;
		return range(pos - bcomm_s, pos) == bcomm;
	}

	void insertTabs(ui64 amount, ui64 pos)
	{
		for (ui64 i = 0; i < amount; ++i)
			m2scintilla(SCI_INSERTTEXT, pos, reinterpret_cast<ui64>("\t"));
	}

	bool fndInSpaceSepArr(const std::string& fnd, const std::string& arr) // in a space separated list
	{
		size_t start = 0;
		while (start <= arr.size())
		{
			size_t end = arr.find(' ', start);
			if (end == std::string::npos)
				end = arr.size();
			if (arr.compare(start, end - start, fnd) == 0 && end - start == fnd.size())
				return true;
			start = end + 1;
		}
		return false;
	}

	// ---- upstream toggling

	i64 togSingSelLineComm(ui64 sel_s, ui64 sel_e, ui64 sel_i)
	{
		const ui64 line = m2scintilla(SCI_LINEFROMPOSITION, sel_s);

		ui64 non_sp = fnd1stNonSp(line);
		ui64 abs_pos = NPOS; // Absolute position
		if (non_sp == NPOS)
		{
			non_sp = sel_s;
			abs_pos = sel_s; // NPLX: upstream inserts at NPOS (an empty line): comment at the caret
		}
		else
		{
			const ui64 line_beg = m2scintilla(SCI_POSITIONFROMLINE, line);
			abs_pos = non_sp + line_beg;
		}

		if (isComment(abs_pos))
		{
			m2scintilla(SCI_DELETERANGE, abs_pos, line_comm_s);
			sel_s -= line_comm_s;
			sel_e -= line_comm_s;

			selects[sel_i].beg = sel_s;
			selects[sel_i].end = sel_e;
			return -static_cast<i64>(line_comm_s);
		}

		m2scintilla(SCI_INSERTTEXT, abs_pos, reinterpret_cast<ui64>(line_comm.c_str()));
		sel_s += line_comm_s;
		sel_e += line_comm_s;

		selects[sel_i].beg = sel_s;
		selects[sel_i].end = sel_e;
		return static_cast<i64>(line_comm_s);
	}

	i64 togMultiSelLineComm(ui64 sel_s, ui64 sel_e, ui64 sel_i)
	{
		i64 ch_changed = 0; // Total amount of characters inserted/removed

		ui64 line0 = m2scintilla(SCI_LINEFROMPOSITION, sel_s);
		ui64 line1 = m2scintilla(SCI_LINEFROMPOSITION, sel_e);

		if (fnd1stNonSp(line0) == NPOS)
			++line0;
		if (isPosBegLine(sel_e, line1))
			--line1;

		ui64 min_indent = NPOS;
		for (ui64 i = line0; i <= line1; ++i)
		{
			const ui64 indent = fnd1stNonSp(i);
			if (indent < min_indent)
				min_indent = indent;
		}

		ui64 h_sp = 0;
		const ui64 line0_beg = m2scintilla(SCI_POSITIONFROMLINE, line0);
		const ui64 line0_abs_indent = fnd1stNonSp(line0, &h_sp) + line0_beg;
		const ui64 line0_abs_pos = line0_beg + min_indent;
		const bool to_uncomment = isComment(line0_abs_indent);
		ui64 tot_l_com = 0, tot_l_uncom = 0; // Total commented/uncommented lines counters

		if (to_uncomment)
		{
			m2scintilla(SCI_DELETERANGE, line0_abs_indent, line_comm_s);
			ch_changed -= line_comm_s;
			++tot_l_uncom;
		}
		else
		{
			m2scintilla(SCI_INSERTTEXT, line0_abs_pos, reinterpret_cast<ui64>(line_comm.c_str()));
			ch_changed += line_comm_s;
			++tot_l_com;
		}

		if (h_sp > 0 && sel_s > line0_abs_pos)
			sel_s = to_uncomment ? line0_abs_indent : line0_abs_pos;

		ui64 addt_ins = 0; // Additional inserts
		for (ui64 i = line0 + 1; i <= line1; ++i)
		{
			const ui64 line_beg = m2scintilla(SCI_POSITIONFROMLINE, i);
			const ui64 abs_pos = min_indent + line_beg; // Absolute position

			const ui64 non_sp = fnd1stNonSp(i, &h_sp);
			if (non_sp == NPOS) // Line contains no non-space characters!
			{
				if (min_indent > h_sp)
				{
					const ui64 tabs_need = min_indent - h_sp;
					addt_ins += tabs_need;
					insertTabs(tabs_need, line_beg);
					ch_changed += tabs_need;
				}
			}

			const ui64 abs_indent = non_sp + line_beg;

			if (to_uncomment)
			{
				if (non_sp == NPOS || !isComment(abs_indent))
					continue;

				m2scintilla(SCI_DELETERANGE, abs_indent, line_comm_s);
				ch_changed -= line_comm_s;
				++tot_l_uncom;
			}
			else
			{
				m2scintilla(SCI_INSERTTEXT, abs_pos, reinterpret_cast<ui64>(line_comm.c_str()));
				ch_changed += line_comm_s;
				++tot_l_com;
			}
		}

		// Account for characters inserted/removed to maintain the same initial selection area
		sel_e = to_uncomment ? sel_e - tot_l_uncom * line_comm_s : sel_e + tot_l_com * line_comm_s;
		sel_e += addt_ins;

		selects[sel_i].beg = sel_s;
		selects[sel_i].end = sel_e;
		return ch_changed;
	}

	i64 togBlockComm(ui64 sel_s, ui64 sel_e, ui64 sel_i)
	{
		i64 ch_changed = 0; // Total amount of characters inserted/removed

		bool to_uncomment_beg = false, to_uncomment_end = false;
		ui64 obc_bpos = sel_s, cbc_bpos = sel_e; // Block comment strings beginning positions

		if (isBlockComm(sel_s, FIND_AFTER | OPENING))
			to_uncomment_beg = true;
		else if (isBlockComm(sel_s, FIND_BEFORE | OPENING))
		{
			obc_bpos -= block_beg_s;
			to_uncomment_beg = true;
		}

		if (isBlockComm(sel_e, FIND_BEFORE | CLOSING))
		{
			cbc_bpos -= block_end_s;
			to_uncomment_end = true;
		}
		else if (isBlockComm(sel_e, FIND_AFTER | CLOSING))
			to_uncomment_end = true;

		if (to_uncomment_beg && to_uncomment_end)
		{
			m2scintilla(SCI_DELETERANGE, obc_bpos, block_beg_s);
			ch_changed -= block_beg_s;
			cbc_bpos -= block_beg_s;
			m2scintilla(SCI_DELETERANGE, cbc_bpos, block_end_s);
			ch_changed -= block_end_s;
			sel_s -= sel_s - obc_bpos;
			sel_e -= block_beg_s;
			sel_e -= sel_e - cbc_bpos;
		}
		else
		{
			m2scintilla(SCI_INSERTTEXT, obc_bpos, reinterpret_cast<ui64>(block_beg.c_str()));
			ch_changed += block_beg_s;
			cbc_bpos += block_beg_s;
			m2scintilla(SCI_INSERTTEXT, cbc_bpos, reinterpret_cast<ui64>(block_end.c_str()));
			ch_changed += block_end_s;
			sel_s += block_beg_s;
			sel_e += block_beg_s;
		}

		selects[sel_i].beg = sel_s;
		selects[sel_i].end = sel_e;
		return ch_changed;
	}

	i64 doToggleComment(ui64 sel_s, ui64 sel_e, ui64 sel_i)
	{
		if (line_comm_s != 0)
		{
			if (sel_s == sel_e) // No selection, single line mode
				return togSingSelLineComm(sel_s, sel_e, sel_i);

			if (block_beg_s != 0 && block_end_s != 0)
			{
				if (!isLineBeg(sel_s) || !isLineEnd(sel_e)) // Block comment mode
					return togBlockComm(sel_s, sel_e, sel_i);
			}
			return togMultiSelLineComm(sel_s, sel_e, sel_i); // Multiline line comment mode
		}

		if (block_beg_s != 0 && block_end_s != 0) // No line comment tag found, try to use block mode
			return togBlockComm(sel_s, sel_e, sel_i);

		return 0;
	}

	bool pickMarkers()
	{
		int lang_t = L_TEXT;
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang_t));

		const Markers* m = nullptr;
		if (lang_t == L_USER)
		{
			// NPLX: the UDL by its name (NPPM_GETLANGUAGENAME gives "udf - <name>"), else by extension as upstream
			const LRESULT len = nplx::host().npp(NPPM_GETLANGUAGENAME_UTF8, lang_t, 0);
			std::string langName(len > 0 ? static_cast<size_t>(len) + 1 : 1, '\0');
			if (len > 0)
				nplx::host().npp(NPPM_GETLANGUAGENAME_UTF8, lang_t, reinterpret_cast<LPARAM>(langName.data()));
			langName.resize(std::strlen(langName.c_str()));

			const std::string path = nplx::host().currentPath();
			const size_t dot = path.find_last_of('.');
			const size_t slash = path.find_last_of('/');
			const std::string ext = (dot != std::string::npos && (slash == std::string::npos || dot > slash)) ? path.substr(dot + 1) : std::string();
			for (const UserLang& u : userLangs)
			{
				if (!u.name.empty() && langName.size() >= u.name.size() && langName.compare(langName.size() - u.name.size(), u.name.size(), u.name) == 0)
				{
					m = &u.m;
					break;
				}
			}
			if (!m && !ext.empty())
			{
				for (const UserLang& u : userLangs)
				{
					if (fndInSpaceSepArr(ext, u.ext))
					{
						m = &u.m;
						break;
					}
				}
			}
		}
		else if (lang_t >= 0 && lang_t < langCount)
			m = &langs[lang_t];

		if (!m)
			return false;
		line_comm = m->c;
		block_beg = m->bcb;
		block_end = m->bce;
		line_comm_s = line_comm.size();
		block_beg_s = block_beg.size();
		block_end_s = block_end.size();
		return true;
	}

	void toggleComment()
	{
		scintilla = nplx::host().currentView();
		loadCommentDb();
		if (!pickMarkers())
			return;

		const ui64 sel_n = m2scintilla(SCI_GETSELECTIONS); // There is always at least one selection
		selects.assign(sel_n, Selection{});
		for (ui64 i = 0; i < sel_n; ++i)
		{
			selects[i].beg = m2scintilla(SCI_GETSELECTIONNSTART, i);
			selects[i].end = m2scintilla(SCI_GETSELECTIONNEND, i);
			selects[i].idx = i;
		}

		for (ui64 i = 0; i < sel_n; ++i) // Insertion sort
		{
			for (ui64 j = i + 1; j < sel_n; ++j)
			{
				if (selects[j].beg < selects[i].beg)
					std::swap(selects[i], selects[j]);
			}
		}

		m2scintilla(SCI_BEGINUNDOACTION);

		i64 ch_ins = 0;
		for (ui64 i = 0; i < sel_n; ++i)
		{
			const ui64 ss = selects[i].beg + ch_ins;
			const ui64 se = selects[i].end + ch_ins;
			ch_ins += doToggleComment(ss, se, i);
		}

		for (ui64 i = 0; i < sel_n; ++i)
		{
			if (selects[i].end < selects[i].beg)
				std::swap(selects[i].beg, selects[i].end);
			if (i == 0)
				m2scintilla(SCI_SETSELECTION, selects[0].end, selects[0].beg); // Good for 1st selection
			else
				m2scintilla(SCI_ADDSELECTION, selects[i].end, selects[i].beg);
		}

		m2scintilla(SCI_ENDUNDOACTION);
	}

	void visitHomepage()
	{
		nplx::openUrl("https://github.com/ScienceDiscoverer/CommentToggler");
	}

	FuncItem funcItem[2];

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Toggle comment");
			funcItem[0]._pFunc = toggleComment;
			nplx::setItemName(funcItem[1], "Plug-in homepage");
			funcItem[1]._pFunc = visitHomepage;
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_TBMODIFICATION)
		{
			// upstream's icons, next to the .so
			static std::string dir;
			Dl_info info{};
			if (dir.empty() && dladdr(reinterpret_cast<void*>(&toggleComment), &info) && info.dli_fname)
			{
				dir = info.dli_fname;
				dir = dir.substr(0, dir.find_last_of('/'));
			}
			static const std::string light = dir + "/CommentToggler.png";
			static const std::string dark = dir + "/CommentToggler-dark.png";
			toolbarIconsWithDarkMode tb{ nullptr, light.c_str(), dark.c_str() };
			nplx::host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, funcItem[0]._cmdID, reinterpret_cast<LPARAM>(&tb));
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM)
	{
		return TRUE;
	}
}

NPLX_PLUGIN_ENTRY_POINTS("Comment Toggler", funcItem, 2, notify, message)
