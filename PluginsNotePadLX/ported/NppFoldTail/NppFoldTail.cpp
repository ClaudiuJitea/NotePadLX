// NppFoldTail (https://github.com/seantw/NppFoldTail), Copyright (c) 2026 Sean Lin. MIT License (LICENSE).
//
// NPLX: NppFoldTail 0.14.0, ported to NotePadLX (Linux). What a folded block shows after its header (upstream
// upstream/tail.h, unchanged: the closing delimiter with the rest of its line, " … }, 1000);", the closing tag of an
// HTML/XML element, a bare " … " for Python and YAML, per lexer) is upstream's. Upstream paints it over the editor
// from a subclassed window; here it is Scintilla's own fold display text, in the colours of the Brace highlight style,
// and hovering a folded line shows its first 10 hidden lines (dedented, "⋮" when there are more) as a calltip. Options
// kept: Enable, Last Comment, custom line spacing (NppFoldTail.ini). Left out: hiding the header's trailing text and
// the fold lines, First Comment (the header's comment stays visible here), the extra CSS, Markdown and plain-text
// folds.

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "tail.h"

namespace
{
	enum Cmd { CmdEnable, CmdSettings, CmdSep, CmdAbout, CmdCount };
	FuncItem funcItem[CmdCount];

	bool enabled = true;
	bool showLastComment = false;
	bool customLineSpacing = false;
	int extraAscent = 0, extraDescent = 0;
	bool g_applying = false; // our own fold toggles

	nplx::Settings& ini()
	{
		static nplx::Settings s("NppFoldTail.ini");
		return s;
	}

	void loadSettings()
	{
		nplx::Settings& s = ini();
		s.load();
		enabled = s.getInt("Settings", "Enable", 1) != 0;
		showLastComment = s.getInt("Settings", "LastComment", 0) != 0;
		customLineSpacing = s.getInt("Settings", "CustomLineSpacing", 0) != 0;
		extraAscent = std::clamp(s.getInt("Settings", "ExtraAscent", 0), 0, 20);
		extraDescent = std::clamp(s.getInt("Settings", "ExtraDescent", 0), 0, 20);
	}

	void saveSettings()
	{
		nplx::Settings& s = ini();
		s.setInt("Settings", "Enable", enabled ? 1 : 0);
		s.setInt("Settings", "LastComment", showLastComment ? 1 : 0);
		s.setInt("Settings", "CustomLineSpacing", customLineSpacing ? 1 : 0);
		s.setInt("Settings", "ExtraAscent", extraAscent);
		s.setInt("Settings", "ExtraDescent", extraDescent);
		s.save();
	}

	std::string lineText(NppHandle sci, Sci_Position line)
	{
		const nplx::Host& h = nplx::host();
		const Sci_Position a = h.sciOn(sci, SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
		const Sci_Position b = h.sciOn(sci, SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line));
		std::string s(static_cast<size_t>(std::max<Sci_Position>(0, b - a)), '\0');
		if (b > a)
		{
			Sci_TextRangeFull tr{ { a, b }, s.data() };
			std::string buf(s.size() + 1, '\0');
			tr.lpstrText = buf.data();
			h.sciOn(sci, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
			s.assign(buf.data(), s.size());
		}
		return s;
	}

	// the text after a folded header (upstream's rules)
	std::string foldText(NppHandle sci, Sci_Position header)
	{
		const nplx::Host& h = nplx::host();
		const int lexer = static_cast<int>(h.sciOn(sci, SCI_GETLEXER));
		if (!foldtail::supported(lexer))
			return std::string();
		if (foldtail::indentationBased(lexer))
			return "\xE2\x80\xA6";
		Sci_Position last = h.sciOn(sci, SCI_GETLASTCHILD, static_cast<WPARAM>(header), -1);
		// trailing blank lines in the fold: the closing line is the last one with text
		while (last > header && lineText(sci, last).find_first_not_of(" \t") == std::string::npos)
			--last;
		if (last <= header)
			return std::string();
		const std::string text = lineText(sci, last);
		const Sci_Position start = h.sciOn(sci, SCI_POSITIONFROMLINE, static_cast<WPARAM>(last));
		auto styleAt = [&](size_t i) { return static_cast<int>(h.sciOn(sci, SCI_GETSTYLEAT, static_cast<WPARAM>(start + static_cast<Sci_Position>(i)))); };
		std::string suffix;
		if (lexer == foldtail::lexerId::html || lexer == foldtail::lexerId::xml)
		{
			const bool xml = lexer == foldtail::lexerId::xml;
			const std::string head = lineText(sci, header);
			const Sci_Position headStart = h.sciOn(sci, SCI_POSITIONFROMLINE, static_cast<WPARAM>(header));
			const foldtail::HtmlStart open = foldtail::htmlStart(head,
				[&](size_t i) { return static_cast<int>(h.sciOn(sci, SCI_GETSTYLEAT, static_cast<WPARAM>(headStart + static_cast<Sci_Position>(i)))); }, xml);
			if (!open.name.empty())
				suffix = foldtail::htmlTail(text, open.name, styleAt, xml);
			else
			{
				const size_t first = text.find_first_not_of(" \t");
				if (first != std::string::npos && text.compare(first, 3, "-->") == 0)
					suffix = "-->"; // a comment
			}
		}
		if (suffix.empty())
			suffix = foldtail::tail(text, lexer, styleAt);
		if (suffix.empty())
			return "\xE2\x80\xA6";
		if (showLastComment)
		{
			// the comment at the end of the closing line
			size_t i = text.size();
			while (i > 0 && (foldtail::comment(lexer, styleAt(i - 1)) || text[i - 1] == ' ' || text[i - 1] == '\t'))
				--i;
			while (i < text.size() && (text[i] == ' ' || text[i] == '\t'))
				++i;
			if (i < text.size() && foldtail::comment(lexer, styleAt(i)))
				suffix += " " + text.substr(i);
		}
		return foldtail::display(suffix);
	}

	// the display texts of a view's contracted headers, set where they changed
	std::map<NppHandle, std::map<Sci_Position, std::string>> g_shown;

	void applyStyle(NppHandle sci)
	{
		const nplx::Host& h = nplx::host();
		h.sciOn(sci, SCI_FOLDDISPLAYTEXTSETSTYLE, enabled ? SC_FOLDDISPLAYTEXT_STANDARD : SC_FOLDDISPLAYTEXT_HIDDEN);
		if (enabled)
		{
			h.sciOn(sci, SCI_STYLESETFORE, STYLE_FOLDDISPLAYTEXT, h.sciOn(sci, SCI_STYLEGETFORE, STYLE_BRACELIGHT));
			h.sciOn(sci, SCI_STYLESETBACK, STYLE_FOLDDISPLAYTEXT, h.sciOn(sci, SCI_STYLEGETBACK, STYLE_BRACELIGHT));
			h.sciOn(sci, SCI_STYLESETBOLD, STYLE_FOLDDISPLAYTEXT, h.sciOn(sci, SCI_STYLEGETBOLD, STYLE_BRACELIGHT));
		}
		h.sciOn(sci, SCI_SETEXTRAASCENT, enabled && customLineSpacing ? extraAscent : 0);
		h.sciOn(sci, SCI_SETEXTRADESCENT, enabled && customLineSpacing ? extraDescent : 0);
	}

	void refreshView(NppHandle sci, bool all = false)
	{
		if (!enabled || !sci || g_applying)
			return;
		const nplx::Host& h = nplx::host();
		auto& shown = g_shown[sci];
		const Sci_Position lines = h.sciOn(sci, SCI_GETLINECOUNT);
		Sci_Position from = 0, to = lines;
		if (!all)
		{
			from = h.sciOn(sci, SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(h.sciOn(sci, SCI_GETFIRSTVISIBLELINE)));
			to = std::min<Sci_Position>(lines, h.sciOn(sci, SCI_DOCLINEFROMVISIBLE,
				static_cast<WPARAM>(h.sciOn(sci, SCI_GETFIRSTVISIBLELINE) + h.sciOn(sci, SCI_LINESONSCREEN) + 1)) + 1);
		}
		g_applying = true;
		for (Sci_Position line = from; line < to; ++line)
		{
			if (!(h.sciOn(sci, SCI_GETFOLDLEVEL, static_cast<WPARAM>(line)) & SC_FOLDLEVELHEADERFLAG) || h.sciOn(sci, SCI_GETFOLDEXPANDED, static_cast<WPARAM>(line)))
				continue;
			const std::string text = foldText(sci, line);
			auto it = shown.find(line);
			if (it != shown.end() && it->second == text)
				continue;
			shown[line] = text;
			// Scintilla sets a line's text by toggling its fold: twice, it stays folded
			h.sciOn(sci, SCI_TOGGLEFOLDSHOWTEXT, static_cast<WPARAM>(line), reinterpret_cast<LPARAM>(text.c_str()));
			h.sciOn(sci, SCI_TOGGLEFOLDSHOWTEXT, static_cast<WPARAM>(line), reinterpret_cast<LPARAM>(text.c_str()));
		}
		g_applying = false;
	}

	void refreshAll()
	{
		const nplx::Host& h = nplx::host();
		for (NppHandle sci : { h.data()._scintillaMainHandle, h.data()._scintillaSecondHandle })
		{
			applyStyle(sci);
			g_shown[sci].clear();
			refreshView(sci, true);
		}
	}

	QTimer* refreshTimer()
	{
		static QTimer* t = nullptr;
		if (!t)
		{
			t = new QTimer(qApp);
			t->setSingleShot(true);
			t->setInterval(30);
			QObject::connect(t, &QTimer::timeout, t, [] {
				const nplx::Host& h = nplx::host();
				refreshView(h.data()._scintillaMainHandle);
				refreshView(h.data()._scintillaSecondHandle);
			});
		}
		return t;
	}

	// the hidden lines of a folded header, as upstream's preview
	void showPreview(NppHandle sci, Sci_Position header, Sci_Position pos)
	{
		const nplx::Host& h = nplx::host();
		const Sci_Position last = h.sciOn(sci, SCI_GETLASTCHILD, static_cast<WPARAM>(header), -1);
		std::vector<std::wstring> lines;
		for (Sci_Position l = header + 1; l <= last && lines.size() < 11; ++l)
			lines.push_back(QString::fromStdString(lineText(sci, l)).toStdWString());
		if (lines.empty())
			return;
		const bool more = last - header > 10;
		const std::wstring text = foldtail::preview(lines, more, static_cast<size_t>(std::max<LRESULT>(1, h.sciOn(sci, SCI_GETTABWIDTH))));
		const std::string utf8 = QString::fromStdWString(text).replace(QStringLiteral("\r\n"), QStringLiteral("\n")).toStdString();
		h.sciOn(sci, SCI_CALLTIPSHOW, static_cast<WPARAM>(pos), reinterpret_cast<LPARAM>(utf8.c_str()));
	}

	void toggle()
	{
		enabled = !enabled;
		nplx::host().setMenuCheck(funcItem[CmdEnable], enabled);
		saveSettings();
		refreshAll();
	}

	void showSettings()
	{
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("NppFoldTailSettings"));
		dlg.setWindowTitle(QStringLiteral("NppFoldTail Settings"));
		auto* form = new QFormLayout(&dlg);
		auto* enable = new QCheckBox(QStringLiteral("Enable"), &dlg);
		enable->setObjectName(QStringLiteral("enable"));
		auto* last = new QCheckBox(QStringLiteral("Last Comment: append a trailing comment from the closing line"), &dlg);
		last->setObjectName(QStringLiteral("lastComment"));
		auto* spacing = new QCheckBox(QStringLiteral("Custom line spacing"), &dlg);
		spacing->setObjectName(QStringLiteral("spacing"));
		auto* above = new QSpinBox(&dlg);
		auto* below = new QSpinBox(&dlg);
		above->setObjectName(QStringLiteral("above"));
		below->setObjectName(QStringLiteral("below"));
		for (QSpinBox* b : { above, below })
		{
			b->setRange(0, 20);
			b->setSuffix(QStringLiteral(" px"));
		}
		auto fill = [&](bool en, bool lc, bool cs, int a, int b) {
			enable->setChecked(en);
			last->setChecked(lc);
			spacing->setChecked(cs);
			above->setValue(a);
			below->setValue(b);
		};
		fill(enabled, showLastComment, customLineSpacing, extraAscent, extraDescent);
		form->addRow(enable);
		form->addRow(last);
		form->addRow(spacing);
		form->addRow(QStringLiteral("Space above:"), above);
		form->addRow(QStringLiteral("Space below:"), below);
		auto sync = [&] {
			above->setEnabled(spacing->isChecked());
			below->setEnabled(spacing->isChecked());
		};
		QObject::connect(spacing, &QCheckBox::toggled, &dlg, sync);
		sync();
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, &dlg);
		form->addRow(buttons);
		auto apply = [&] {
			enabled = enable->isChecked();
			showLastComment = last->isChecked();
			customLineSpacing = spacing->isChecked();
			extraAscent = above->value();
			extraDescent = below->value();
			nplx::host().setMenuCheck(funcItem[CmdEnable], enabled);
			saveSettings();
			refreshAll();
		};
		QObject::connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dlg, apply);
		QObject::connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, &dlg, [&] { fill(true, false, false, 0, 0); });
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() == QDialog::Accepted)
			apply();
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Cleaner, more readable code folding.");
	}

	struct Init
	{
		Init()
		{
			const char* names[CmdCount] = { "Enable", "Settings...", "", "About NppFoldTail" };
			PFUNCPLUGINCMD actions[CmdCount] = { toggle, showSettings, nullptr, about };
			for (int i = 0; i < CmdCount; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
			}
			funcItem[CmdEnable]._init2Check = true;
		}
	} init;

	void notify(SCNotification* n)
	{
		const nplx::Host& h = nplx::host();
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadSettings();
				h.setMenuCheck(funcItem[CmdEnable], enabled);
				h.sciOn(h.data()._scintillaMainHandle, SCI_SETMOUSEDWELLTIME, 500);
				h.sciOn(h.data()._scintillaSecondHandle, SCI_SETMOUSEDWELLTIME, 500);
				refreshAll();
				break;
			case NPPN_BUFFERACTIVATED:
			case NPPN_LANGCHANGED:
			case NPPN_WORDSTYLESUPDATED:
				for (NppHandle sci : { h.data()._scintillaMainHandle, h.data()._scintillaSecondHandle })
				{
					applyStyle(sci);
					g_shown[sci].clear();
				}
				refreshTimer()->start();
				break;
			case SCN_MODIFIED:
				if (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
					g_shown[n->nmhdr.hwndFrom].clear(); // lines moved
				if (!g_applying && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT | SC_MOD_CHANGEFOLD)))
					refreshTimer()->start();
				break;
			case SCN_UPDATEUI:
				if (!g_applying)
					refreshTimer()->start();
				break;
			case SCN_DWELLSTART:
				if (enabled && n->y >= 0)
				{
					NppHandle sci = n->nmhdr.hwndFrom;
					const Sci_Position pos = h.sciOn(sci, SCI_POSITIONFROMPOINT, static_cast<WPARAM>(n->x), n->y);
					const Sci_Position line = h.sciOn(sci, SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos));
					if ((h.sciOn(sci, SCI_GETFOLDLEVEL, static_cast<WPARAM>(line)) & SC_FOLDLEVELHEADERFLAG) && !h.sciOn(sci, SCI_GETFOLDEXPANDED, static_cast<WPARAM>(line))
						&& !foldText(sci, line).empty())
						showPreview(sci, line, pos);
				}
				break;
			case SCN_DWELLEND:
				h.sciOn(n->nmhdr.hwndFrom, SCI_CALLTIPCANCEL);
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppFoldTail", funcItem, CmdCount, notify, message)

// for the tests: what the current view shows after a folded line
NPLX_PLUGIN_EXPORT void nplxFoldTailText(int line, std::string* text) { *text = foldText(nplx::host().currentView(), line); }
