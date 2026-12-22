// FoldingLineHider (https://github.com/leonardchai/FoldingLineHider), ported to NotePadLX (Linux).
// by leonardchai@gmail.com. GPL v3 (see LICENSE).
// NPLX: the INI is nplx::Settings (<plugins config>/FoldingLineHider.ini, same section and key); the fold line
// colour is applied again after a theme change (NPPN_WORDSTYLESUPDATED resets the element colours).

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[4];
	ShortcutKey shortcutCollapse = { false, true, false, VK_LEFT };
	ShortcutKey shortcutUncollapse = { false, true, false, VK_RIGHT };
	int isFoldingLineHidden = 1;

	nplx::Settings& settings()
	{
		static nplx::Settings s("FoldingLineHider");
		return s;
	}

	void setFoldingStyle(NppHandle view, bool shouldBeHidden)
	{
		if (!view)
			return;
		if (shouldBeHidden)
			nplx::host().sciOn(view, SCI_SETELEMENTCOLOUR, SC_ELEMENT_FOLD_LINE, 0); // RGBA(0,0,0,0)
		else
			nplx::host().sciOn(view, SCI_RESETELEMENTCOLOUR, SC_ELEMENT_FOLD_LINE, 0);
	}

	void apply()
	{
		const NppData& d = nplx::host().data();
		setFoldingStyle(d._scintillaMainHandle, isFoldingLineHidden);
		setFoldingStyle(d._scintillaSecondHandle, isFoldingLineHidden);
	}

	void toggleFoldingLineVisibility()
	{
		isFoldingLineHidden = isFoldingLineHidden ? 0 : 1;
		settings().set("FoldingLineHider", "FoldingLineHidden", isFoldingLineHidden ? "1" : "0");
		settings().save();
		nplx::host().setMenuCheck(funcItem[0], isFoldingLineHidden);
		apply();
	}

	void collapseCurrentLevel() { nplx::host().npp(NPPM_MENUCOMMAND, 0, IDM_VIEW_FOLD_CURRENT); }
	void uncollapseCurrentLevel() { nplx::host().npp(NPPM_MENUCOMMAND, 0, IDM_VIEW_UNFOLD_CURRENT); }

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Hides the lines of a fold.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Hide Folding Line (Toggle)");
			funcItem[0]._pFunc = toggleFoldingLineVisibility;
			nplx::setItemName(funcItem[1], "Collapse Current Level");
			funcItem[1]._pFunc = collapseCurrentLevel;
			funcItem[1]._pShKey = &shortcutCollapse;
			nplx::setItemName(funcItem[2], "Uncollapse Current Level");
			funcItem[2]._pFunc = uncollapseCurrentLevel;
			funcItem[2]._pShKey = &shortcutUncollapse;
			nplx::setItemName(funcItem[3], "About...");
			funcItem[3]._pFunc = about;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				isFoldingLineHidden = settings().getInt("FoldingLineHider", "FoldingLineHidden", 1) ? 1 : 0;
				nplx::host().setMenuCheck(funcItem[0], isFoldingLineHidden);
				apply();
				break;
			case NPPN_WORDSTYLESUPDATED:
				nplx::post(apply);
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Folding Line Hider", funcItem, 4, notify, message)
