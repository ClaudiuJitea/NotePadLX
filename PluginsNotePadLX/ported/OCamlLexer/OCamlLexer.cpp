// OCaml Lexer (https://github.com/Zaneham/ocaml-npp), ported to NotePadLX (Linux). Apache License 2.0.
// NPLX: the plugin glue of upstream src/ocaml_ilexer.cpp on the NotePadLX plugin kit. The lexer (upstream/) is loaded
// by NotePadLX through its Lexilla exports, its styles from OCamlLexer.xml (installed next to the .so). olint runs
// with QProcess (beside the .so, else on PATH); upstream's JSON reading and indicators are kept.

#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

#include <dlfcn.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <strings.h>

#include "NplxPluginKit.h"

namespace
{
	constexpr int IND_ERR = 20;
	constexpr int IND_WARN = 21;
	constexpr int IND_INFO = 22;

	bool CurrentIsOCaml(NppHandle sci)
	{
		char name[32] = { 0 };
		nplx::host().sciOn(sci, SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(name));
		return strcasecmp(name, "OCaml") == 0;
	}

	// ---- olint diagnostics (upstream)
	struct Diag
	{
		int line, col, eline, ecol;
		int startPos, endPos;
		char sev;
		char msg[320];
	};
	constexpr int MAX_DIAGS = 512;
	Diag g_diags[MAX_DIAGS];
	int g_nDiags = 0;

	bool objInt(const char* s, int len, const char* key, int* out)
	{
		const int kl = static_cast<int>(strlen(key));
		for (int i = 0; i + kl + 3 < len; i++)
		{
			if (s[i] == '"' && strncmp(s + i + 1, key, static_cast<size_t>(kl)) == 0 && s[i + 1 + kl] == '"' && s[i + 2 + kl] == ':')
			{
				int j = i + 3 + kl;
				while (j < len && s[j] == ' ')
					j++;
				int sign = 1;
				if (j < len && s[j] == '-')
				{
					sign = -1;
					j++;
				}
				int v = 0;
				bool any = false;
				while (j < len && s[j] >= '0' && s[j] <= '9')
				{
					v = v * 10 + (s[j] - '0');
					j++;
					any = true;
				}
				if (any)
				{
					*out = v * sign;
					return true;
				}
			}
		}
		return false;
	}

	bool objStr(const char* s, int len, const char* key, char* out, int cap)
	{
		const int kl = static_cast<int>(strlen(key));
		for (int i = 0; i + kl + 3 < len; i++)
		{
			if (s[i] == '"' && strncmp(s + i + 1, key, static_cast<size_t>(kl)) == 0 && s[i + 1 + kl] == '"' && s[i + 2 + kl] == ':')
			{
				int j = i + 3 + kl;
				while (j < len && s[j] == ' ')
					j++;
				if (j >= len || s[j] != '"')
					return false;
				j++;
				int o = 0;
				while (j < len && s[j] != '"' && o < cap - 1)
				{
					if (s[j] == '\\' && j + 1 < len)
					{
						const char c = s[j + 1];
						out[o++] = (c == 'n') ? '\n' : (c == 't') ? '\t' : c;
						j += 2;
					}
					else
						out[o++] = s[j++];
				}
				out[o] = '\0';
				return true;
			}
		}
		return false;
	}

	void parseDiagnostics(const char* json, int n)
	{
		g_nDiags = 0;
		bool inStr = false;
		int depth = 0, objStart = -1;
		for (int i = 0; i < n; i++)
		{
			const char c = json[i];
			if (inStr)
			{
				if (c == '\\')
					i++;
				else if (c == '"')
					inStr = false;
				continue;
			}
			if (c == '"')
			{
				inStr = true;
				continue;
			}
			if (c == '{')
			{
				if (depth == 0)
					objStart = i;
				depth++;
			}
			else if (c == '}')
			{
				depth--;
				if (depth == 0 && objStart >= 0 && g_nDiags < MAX_DIAGS)
				{
					const char* s = json + objStart;
					const int len = i - objStart + 1;
					Diag* d = &g_diags[g_nDiags];
					std::memset(d, 0, sizeof(*d));
					int v;
					if (objInt(s, len, "line", &v))
						d->line = v;
					if (objInt(s, len, "col", &v))
						d->col = v;
					d->eline = d->line;
					d->ecol = d->col + 1;
					if (objInt(s, len, "endline", &v))
						d->eline = v;
					if (objInt(s, len, "endcol", &v))
						d->ecol = v;
					char sevb[8] = "";
					objStr(s, len, "severity", sevb, sizeof(sevb));
					d->sev = sevb[0] ? sevb[0] : 'W';
					char rule[16] = "", msg[256] = "", hint[200] = "";
					objStr(s, len, "rule", rule, sizeof(rule));
					objStr(s, len, "message", msg, sizeof(msg));
					const bool hasHint = objStr(s, len, "hint", hint, sizeof(hint));
					std::snprintf(d->msg, sizeof(d->msg), "[%s] %s%s%s", rule, msg, hasHint ? "\n  hint: " : "", hasHint ? hint : "");
					g_nDiags++;
				}
				objStart = -1;
			}
		}
	}

	void configureIndicators(NppHandle sci)
	{
		const nplx::Host& h = nplx::host();
		h.sciOn(sci, SCI_INDICSETSTYLE, IND_ERR, INDIC_SQUIGGLE);
		h.sciOn(sci, SCI_INDICSETFORE, IND_ERR, 0x0000FF);
		h.sciOn(sci, SCI_INDICSETSTYLE, IND_WARN, INDIC_SQUIGGLE);
		h.sciOn(sci, SCI_INDICSETFORE, IND_WARN, 0x0080FF);
		h.sciOn(sci, SCI_INDICSETSTYLE, IND_INFO, INDIC_SQUIGGLE);
		h.sciOn(sci, SCI_INDICSETFORE, IND_INFO, 0xC08030);
		h.sciOn(sci, SCI_SETMOUSEDWELLTIME, 400);
	}

	int docPos(NppHandle sci, int line, int col)
	{
		const int lsp = static_cast<int>(nplx::host().sciOn(sci, SCI_POSITIONFROMLINE, line - 1));
		return lsp + (col - 1);
	}

	void applyDiagnostics(NppHandle sci)
	{
		const nplx::Host& h = nplx::host();
		const LRESULT len = h.sciOn(sci, SCI_GETLENGTH);
		for (int ind : { IND_ERR, IND_WARN, IND_INFO })
		{
			h.sciOn(sci, SCI_SETINDICATORCURRENT, ind);
			h.sciOn(sci, SCI_INDICATORCLEARRANGE, 0, len);
		}
		for (int k = 0; k < g_nDiags; k++)
		{
			Diag* d = &g_diags[k];
			d->startPos = docPos(sci, d->line, d->col);
			d->endPos = docPos(sci, d->eline, d->ecol);
			if (d->endPos <= d->startPos)
				d->endPos = d->startPos + 1;
			const int ind = (d->sev == 'E') ? IND_ERR : (d->sev == 'I') ? IND_INFO : IND_WARN;
			h.sciOn(sci, SCI_SETINDICATORCURRENT, ind);
			h.sciOn(sci, SCI_INDICATORFILLRANGE, d->startPos, d->endPos - d->startPos);
		}
	}

	// Prefer an olint beside the .so, so a release is one folder and no PATH setup. Otherwise `olint` on PATH.
	QString olintExe()
	{
		Dl_info info{};
		if (::dladdr(reinterpret_cast<void*>(&olintExe), &info) && info.dli_fname)
		{
			const QString cand = QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath() + QStringLiteral("/olint");
			if (QFileInfo(cand).isExecutable())
				return cand;
		}
		return QStandardPaths::findExecutable(QStringLiteral("olint"));
	}

	void lintWithOlint(NppHandle sci)
	{
		const std::string path = nplx::host().currentPath();
		if (path.empty() || path.find('/') == std::string::npos)
			return;
		const QString exe = olintExe();
		if (exe.isEmpty())
			return; // No olint, no problem: the linting stays quiet
		QProcess p;
		p.setProcessChannelMode(QProcess::MergedChannels);
		p.start(exe, { QStringLiteral("-f"), QStringLiteral("json"), QString::fromStdString(path) });
		if (!p.waitForFinished(5000))
		{
			p.kill();
			p.waitForFinished(1000);
			return;
		}
		const QByteArray json = p.readAll().left(262143);
		parseDiagnostics(json.constData(), static_cast<int>(json.size()));
		configureIndicators(sci);
		applyDiagnostics(sci);
	}

	void onDwell(NppHandle sci, Sci_Position pos)
	{
		for (int k = 0; k < g_nDiags; k++)
		{
			const Diag* d = &g_diags[k];
			if (pos >= d->startPos && pos < d->endPos)
			{
				nplx::host().sciOn(sci, SCI_CALLTIPSHOW, static_cast<WPARAM>(pos), reinterpret_cast<LPARAM>(d->msg));
				return;
			}
		}
	}

	FuncItem g_funcItems[1];

	void cmdLintNow()
	{
		NppHandle sci = nplx::host().currentView();
		if (sci && CurrentIsOCaml(sci))
			lintWithOlint(sci);
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(g_funcItems[0], "Lint now (olint)");
			g_funcItems[0]._pFunc = cmdLintNow;
		}
	} init;

	void notify(SCNotification* nt)
	{
		const unsigned code = nt->nmhdr.code;
		if (code == NPPN_BUFFERACTIVATED || code == NPPN_FILEOPENED || code == NPPN_FILESAVED)
		{
			nplx::post([]() {
				NppHandle sci = nplx::host().currentView();
				if (sci && CurrentIsOCaml(sci))
					lintWithOlint(sci);
			});
		}
		else if (code == SCN_DWELLSTART)
		{
			NppHandle sci = nt->nmhdr.hwndFrom;
			if (sci && CurrentIsOCaml(sci))
				onDwell(sci, nt->position);
		}
		else if (code == SCN_DWELLEND)
		{
			if (nt->nmhdr.hwndFrom && CurrentIsOCaml(nt->nmhdr.hwndFrom))
				nplx::host().sciOn(nt->nmhdr.hwndFrom, SCI_CALLTIPCANCEL);
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("OCaml Lexer", g_funcItems, 1, notify, message)
