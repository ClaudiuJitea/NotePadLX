// SQL Column Highlighter (https://github.com/zhgao/npp-sql-column-highlighter), Copyright (c) 2026 zhgao.
// MIT License (LICENSE).
//
// NPLX: upstream PluginMain.cpp, ported to NotePadLX (Linux) on the plugin kit; the parser (upstream/Highlighter.*)
// is unchanged. The debug log upstream writes to %TEMP% for its Windows diagnosis is left out.
//
// 行为：
//   * SCN_UPDATEUI（单击/光标移动）：光标落在 INSERT 列名上 → 高亮对应的值
//   * SCN_DOUBLECLICK：双击值 → 高亮对应的列；双击列名 → 高亮对应的值
//   * NPPN_BUFFERACTIVATED：切换文件时清除高亮

#include <string>

#include "Highlighter.h"
#include "NplxPluginKit.h"

LRESULT SendMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	return nplx::host().sciOn(hwnd, msg, wParam, lParam);
}

namespace
{
	const char PLUGIN_NAME[] = "SQL Column Highlighter";
	bool g_enabled = true;
	int g_lastProbe = -1; // 上次成功高亮的探测点；-1 = 无
	bool g_indicAllocated = false;

	enum { CMD_TOGGLE = 0, CMD_HIGHLIGHT_NOW = 1, CMD_ABOUT = 2, NB_FUNCS = 3 };
	FuncItem funcItems[NB_FUNCS];

	HWND curScintilla() { return nplx::host().currentView(); }

	int caretProbe(HWND sci, bool& hasSelection)
	{
		const int pos = static_cast<int>(::SendMessage(sci, SCI_GETCURRENTPOS, 0, 0));
		const int anchor = static_cast<int>(::SendMessage(sci, SCI_GETANCHOR, 0, 0));
		hasSelection = anchor != pos;
		// 有选区时，探测点取选区起点 +1（词内）
		return hasSelection ? ((anchor < pos ? anchor : pos) + 1) : pos;
	}

	// 在指定探测点尝试高亮；返回 true 表示画上了。
	bool tryHighlightAt(HWND sci, int probe)
	{
		sqlhl::HitInfo hit;
		if (sqlhl::analyse(sci, probe, hit))
		{
			sqlhl::highlight(sci, hit);
			g_lastProbe = probe;
			return true;
		}
		sqlhl::clearHighlights(sci);
		g_lastProbe = -1;
		return false;
	}

	void handleCaret(HWND sci)
	{
		if (!g_enabled)
			return;
		bool selection = false;
		const int probe = caretProbe(sci, selection);
		if (!selection && probe == g_lastProbe)
			return; // 同一位置已画过，不重复画
		if (!selection)
		{
			// 单击：只在列名上画
			sqlhl::HitInfo hit;
			if (sqlhl::analyse(sci, probe, hit) && hit.isColumn)
			{
				sqlhl::highlight(sci, hit);
				g_lastProbe = probe;
			}
			else
			{
				sqlhl::clearHighlights(sci);
				g_lastProbe = -1;
			}
			return;
		}
		// 有选区：列和值都可触发（双击列名 / 双击值）。
		tryHighlightAt(sci, probe);
	}

	void handleDoubleClick(HWND sci, int pos)
	{
		if (!g_enabled)
		{
			sqlhl::clearHighlights(sci);
			return;
		}
		g_lastProbe = -1;
		if (tryHighlightAt(sci, pos))
			return;
		bool selection = false;
		const int probe = caretProbe(sci, selection);
		if (selection)
			tryHighlightAt(sci, probe);
	}

	void toggleEnabled()
	{
		g_enabled = !g_enabled;
		g_lastProbe = -1;
		nplx::host().setMenuCheck(funcItems[CMD_TOGGLE], g_enabled);
		HWND sci = curScintilla();
		if (!g_enabled)
			sqlhl::clearHighlights(sci);
		else
			handleCaret(sci);
	}

	void highlightNow()
	{
		HWND sci = curScintilla();
		if (!g_enabled)
		{
			nplx::messageBox(PLUGIN_NAME, "Highlighting is disabled.\nUse \"Enable/Disable highlighting\" to turn it on.", true);
			return;
		}
		bool selection = false;
		const int probe = caretProbe(sci, selection);
		g_lastProbe = -1;
		sqlhl::HitInfo hit;
		if (!sqlhl::analyse(sci, probe, hit))
		{
			sqlhl::clearHighlights(sci);
			nplx::messageBox(PLUGIN_NAME, "No INSERT column/value under the caret (pos " + std::to_string(probe) + ").\n\n"
				"It needs: INSERT INTO t (col, ...) VALUES (...), (...);\nClick a column name, or double-click a value.");
			return;
		}
		sqlhl::highlight(sci, hit);
		g_lastProbe = probe;
		nplx::host().setStatus("SQL Column Highlighter: column " + std::to_string(hit.colIdx)
			+ (hit.isColumn ? " (clicked column)" : " (double-clicked value)"));
	}

	void showAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, std::string("In an INSERT statement:\n  - Click a column name  -> its value(s) are highlighted\n  - Double-click a value -> its column is highlighted\n  - Plugins -> SQL Column Highlighter -> \"Highlight at caret\" forces a highlight now\n在 INSERT 语句中：\n  - 单击列名 → 高亮对应的值\n  - 双击值   → 高亮对应的列\n  - 菜单里的 \"Highlight at caret\" 可手动强制高亮一次\nStatus: ") + (g_enabled ? "enabled" : "disabled"));
	}

	void allocateIndicators()
	{
		if (g_indicAllocated)
			return;
		int base = 0;
		if (nplx::host().npp(NPPM_ALLOCATEINDICATOR, 2, reinterpret_cast<LPARAM>(&base)) && base >= 0)
		{
			sqlhl::setIndicators(base, base + 1);
			g_indicAllocated = true;
		}
		else
			sqlhl::setIndicators(8, 9);
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItems[CMD_TOGGLE], "Enable/Disable highlighting");
			funcItems[CMD_TOGGLE]._pFunc = toggleEnabled;
			funcItems[CMD_TOGGLE]._init2Check = true; // NPLX: the check mark shows the state
			nplx::setItemName(funcItems[CMD_HIGHLIGHT_NOW], "Highlight at caret");
			funcItems[CMD_HIGHLIGHT_NOW]._pFunc = highlightNow;
			nplx::setItemName(funcItems[CMD_ABOUT], "About...");
			funcItems[CMD_ABOUT]._pFunc = showAbout;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				allocateIndicators();
				sqlhl::setupIndicators(nplx::host().data()._scintillaMainHandle);
				sqlhl::setupIndicators(nplx::host().data()._scintillaSecondHandle);
				break;
			case NPPN_BUFFERACTIVATED:
				g_lastProbe = -1;
				sqlhl::clearHighlights(curScintilla());
				break;
			case SCN_UPDATEUI:
				handleCaret(n->nmhdr.hwndFrom);
				break;
			case SCN_DOUBLECLICK:
				handleDoubleClick(n->nmhdr.hwndFrom, static_cast<int>(n->position));
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return 0; }
}

NPLX_PLUGIN_ENTRY_POINTS("SQL Column Highlighter", funcItems, NB_FUNCS, notify, message)
