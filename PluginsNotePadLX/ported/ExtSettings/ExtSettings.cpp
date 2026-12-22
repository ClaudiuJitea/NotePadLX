// NotePadLX rewrite of ExtSettings 1.3.1 by Andreas Heim (Delphi, GNU GPL v3).
//
// Scintilla settings the preferences don't offer: backspace unindents, the indentation guides' and the white space's
// style, white space size, extra line spacing, the wrap mode, wrap markers and their location, the smart highlighting's
// style and alpha, full line selection, the selected text's colour, selection alpha, the caret beyond line ends,
// wrapping the caret at line start, sticky caret, multi paste, EOL conversion on paste, print magnification, the
// folding line, the text after a folded block and its style.
//
// NPLX: a rewrite in Qt of upstream's Main.pas, DataModule.pas and dialog, the settings file kept (ExtSettings.ini,
// [Settings], upstream's keys and values). As upstream: a setting not in the file keeps the editor's current value; the
// settings shown are those of the current view; the View menu's toggles (white space, wrap, wrap symbol, indentation
// guides) are kept in step. Not taken over: the toolbar button.

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "menuCmdID.h"

using nplx::host;

namespace
{
const char* const kSection = "Settings";
constexpr int kSmartIndicator = 29; // SCE_UNIVERSAL_FOUND_STYLE_SMART

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

nplx::Settings& ini()
{
	static nplx::Settings s("ExtSettings");
	return s;
}

NppHandle mainView() { return host().data()._scintillaMainHandle; }
NppHandle subView() { return host().data()._scintillaSecondHandle; }

bool has(const char* key) { return !ini().get(kSection, key).empty(); }
int value(const char* key, int def = 0) { return ini().getInt(kSection, key, def); }
bool flag(const char* key)
{
	const std::string v = ini().get(kSection, key);
	return v == "1" || v == "-1" || v == "True" || v == "true";
}

LRESULT sciOn(NppHandle v, UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sciOn(v, m, w, l); }

// the View menu's toggle kept in step with a Scintilla setting (upstream: PerformMenuCommand on the main view)
void menuToggle(NppHandle v, bool wantOn, bool isOn, int command)
{
	if (v == mainView() && wantOn != isOn)
		host().npp(NPPM_MENUCOMMAND, 0, command);
}

// upstream ApplyPerBufferSettings, ApplyPerBufferSpecialSettings, ApplyVolatileSettings
void applyPerBuffer(NppHandle v)
{
	if (!v)
		return;
	if (has("BackspaceUnindents"))
		sciOn(v, SCI_SETBACKSPACEUNINDENTS, flag("BackspaceUnindents"));
	if (has("IndentationGuideStyle"))
	{
		const int style = value("IndentationGuideStyle");
		menuToggle(v, style != SC_IV_NONE, sciOn(v, SCI_GETINDENTATIONGUIDES) != SC_IV_NONE, IDM_VIEW_INDENT_GUIDE);
		sciOn(v, SCI_SETINDENTATIONGUIDES, static_cast<WPARAM>(style));
	}
	if (has("WhiteSpaceSize"))
		sciOn(v, SCI_SETWHITESPACESIZE, static_cast<WPARAM>(value("WhiteSpaceSize")));
}

// upstream ApplySpecialSettings: virtual space
void applyVirtualSpace(NppHandle v)
{
	if (!v || (!has("CursorBeyondLineEndings") && !has("WrapCursorAtLineStart")))
		return;
	WPARAM vso = static_cast<WPARAM>(sciOn(v, SCI_GETVIRTUALSPACEOPTIONS));
	if (has("CursorBeyondLineEndings"))
		vso = flag("CursorBeyondLineEndings") ? (vso | SCVS_USERACCESSIBLE) : (vso & ~static_cast<WPARAM>(SCVS_USERACCESSIBLE));
	if (has("WrapCursorAtLineStart"))
		vso = flag("WrapCursorAtLineStart") ? (vso & ~static_cast<WPARAM>(SCVS_NOWRAPLINESTART)) : (vso | SCVS_NOWRAPLINESTART);
	sciOn(v, SCI_SETVIRTUALSPACEOPTIONS, vso);
}

// upstream ApplySettings, for one view
void apply(NppHandle v)
{
	if (!v)
		return;
	applyPerBuffer(v);
	applyVirtualSpace(v);
	if (has("WhiteSpaceStyle"))
	{
		const int style = value("WhiteSpaceStyle");
		const bool visible = sciOn(v, SCI_GETVIEWWS) != SCWS_INVISIBLE;
		menuToggle(v, style != SCWS_INVISIBLE, visible, sciOn(v, SCI_GETVIEWEOL) ? (style != SCWS_INVISIBLE ? IDM_VIEW_ALL_CHARACTERS : IDM_VIEW_EOL) : IDM_VIEW_TAB_SPACE);
		sciOn(v, SCI_SETVIEWWS, static_cast<WPARAM>(style));
	}
	if (has("UpperLineSpacing"))
		sciOn(v, SCI_SETEXTRAASCENT, static_cast<WPARAM>(value("UpperLineSpacing")));
	if (has("LowerLineSpacing"))
		sciOn(v, SCI_SETEXTRADESCENT, static_cast<WPARAM>(value("LowerLineSpacing")));
	if (has("LineWrappingMode"))
	{
		const int mode = value("LineWrappingMode");
		const LRESULT current = sciOn(v, SCI_GETWRAPMODE);
		menuToggle(v, mode != SC_WRAP_NONE, current != SC_WRAP_NONE, IDM_VIEW_WRAP);
		// the host's toggle knows SC_WRAP_WORD only: from another mode its first toggle wraps by words (upstream)
		if (mode == SC_WRAP_NONE && current != SC_WRAP_NONE && current != SC_WRAP_WORD)
			menuToggle(v, false, true, IDM_VIEW_WRAP);
		sciOn(v, SCI_SETWRAPMODE, static_cast<WPARAM>(mode));
	}
	if (has("LineWrappingMarkerType"))
	{
		const int type = value("LineWrappingMarkerType");
		menuToggle(v, type != SC_WRAPVISUALFLAG_NONE, sciOn(v, SCI_GETWRAPVISUALFLAGS) != SC_WRAPVISUALFLAG_NONE, IDM_VIEW_WRAP_SYMBOL);
		sciOn(v, SCI_SETWRAPVISUALFLAGS, static_cast<WPARAM>(type));
	}
	if (has("LineWrappingMarkerLocation"))
		sciOn(v, SCI_SETWRAPVISUALFLAGSLOCATION, static_cast<WPARAM>(value("LineWrappingMarkerLocation")));
	if (has("MatchHighlightingStyle"))
		sciOn(v, SCI_INDICSETSTYLE, kSmartIndicator, value("MatchHighlightingStyle"));
	if (has("MatchHighlightingFillAlpha"))
		sciOn(v, SCI_INDICSETALPHA, kSmartIndicator, value("MatchHighlightingFillAlpha"));
	if (has("MatchHighlightingOutlineAlpha"))
		sciOn(v, SCI_INDICSETOUTLINEALPHA, kSmartIndicator, value("MatchHighlightingOutlineAlpha"));
	if (has("SelectFullLine"))
		sciOn(v, SCI_SETSELEOLFILLED, flag("SelectFullLine"));
	if (has("UseSelectionFontColor"))
		sciOn(v, SCI_SETSELFORE, flag("UseSelectionFontColor"), value("SelectionFontColor", 0xFFFF00));
	if (has("SelectionAlpha"))
		sciOn(v, SCI_SETSELALPHA, static_cast<WPARAM>(value("SelectionAlpha")));
	if (has("StickyCursorMode"))
		sciOn(v, SCI_SETCARETSTICKY, static_cast<WPARAM>(value("StickyCursorMode")));
	if (has("MultiPaste"))
		sciOn(v, SCI_SETMULTIPASTE, flag("MultiPaste") ? SC_MULTIPASTE_EACH : SC_MULTIPASTE_ONCE);
	if (has("ConvertEolOnPaste"))
		sciOn(v, SCI_SETPASTECONVERTENDINGS, flag("ConvertEolOnPaste"));
	if (has("PrintingMagnification"))
		sciOn(v, SCI_SETPRINTMAGNIFICATION, static_cast<WPARAM>(value("PrintingMagnification")));
	if (has("FoldingLines"))
		sciOn(v, SCI_SETFOLDFLAGS, flag("FoldingLines") ? SC_FOLDFLAG_LINEAFTER_CONTRACTED : 0);
	if (has("FoldingText"))
	{
		const std::string text = ini().get(kSection, "FoldingText");
		sciOn(v, SCI_SETDEFAULTFOLDDISPLAYTEXT, 0, reinterpret_cast<LPARAM>(text == "\"\"" ? "" : text.c_str()));
	}
	if (has("FoldingTextStyle"))
		sciOn(v, SCI_FOLDDISPLAYTEXTSETSTYLE, static_cast<WPARAM>(value("FoldingTextStyle")));
}

void applyAll()
{
	apply(mainView());
	apply(subView());
}

QComboBox* combo(QWidget* parent, const char* name, const QStringList& items, const QList<int>& values, int current)
{
	auto* c = new QComboBox(parent);
	c->setObjectName(QLatin1String(name));
	for (int i = 0; i < items.size(); ++i)
		c->addItem(items[i], values[i]);
	c->setCurrentIndex(std::max(0, c->findData(current)));
	return c;
}

QSpinBox* spin(QWidget* parent, const char* name, int min, int max, int current)
{
	auto* s = new QSpinBox(parent);
	s->setObjectName(QLatin1String(name));
	s->setRange(min, max);
	s->setValue(current);
	return s;
}

QCheckBox* check(QWidget* parent, const char* name, const QString& text, bool current)
{
	auto* c = new QCheckBox(text, parent);
	c->setObjectName(QLatin1String(name));
	c->setChecked(current);
	return c;
}

// upstream TfrmExtSettings: the current view's values
void settingsDialog()
{
	const NppHandle v = host().currentView();
	auto get = [v](UINT m, WPARAM w = 0) { return static_cast<int>(sciOn(v, m, w)); };
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ExtSettings"));
	dlg.setWindowTitle(QStringLiteral("ExtSettings"));
	auto* grid = new QGridLayout(&dlg);
	auto group = [&dlg](const QString& title) {
		auto* g = new QGroupBox(title, &dlg);
		return std::make_pair(g, new QFormLayout(g));
	};

	auto [editor, editorForm] = group(QStringLiteral("Editor"));
	auto* backspace = check(editor, "BackspaceUnindents", QStringLiteral("Backspace unindents"), get(SCI_GETBACKSPACEUNINDENTS));
	editorForm->addRow(backspace);
	auto* guides = combo(editor, "IndentationGuideStyle", { QStringLiteral("Invisible"), QStringLiteral("Real indentation"), QStringLiteral("Standard style"), QStringLiteral("Python style") },
		{ SC_IV_NONE, SC_IV_REAL, SC_IV_LOOKFORWARD, SC_IV_LOOKBOTH }, get(SCI_GETINDENTATIONGUIDES));
	editorForm->addRow(QStringLiteral("Indentation guide style"), guides);
	auto* wsStyle = combo(editor, "WhiteSpaceStyle", { QStringLiteral("Invisible"), QStringLiteral("Always visible"), QStringLiteral("After indentation"), QStringLiteral("Only indentation") },
		{ SCWS_INVISIBLE, SCWS_VISIBLEALWAYS, SCWS_VISIBLEAFTERINDENT, SCWS_VISIBLEONLYININDENT }, get(SCI_GETVIEWWS));
	editorForm->addRow(QStringLiteral("White space style"), wsStyle);
	auto* wsSize = spin(editor, "WhiteSpaceSize", 1, 20, get(SCI_GETWHITESPACESIZE));
	editorForm->addRow(QStringLiteral("White space size"), wsSize);
	auto* upper = spin(editor, "UpperLineSpacing", 0, 30, get(SCI_GETEXTRAASCENT));
	editorForm->addRow(QStringLiteral("Upper line spacing"), upper);
	auto* lower = spin(editor, "LowerLineSpacing", 0, 30, get(SCI_GETEXTRADESCENT));
	editorForm->addRow(QStringLiteral("Lower line spacing"), lower);
	grid->addWidget(editor, 0, 0);

	auto [wrap, wrapForm] = group(QStringLiteral("Line Wrapping"));
	auto* wrapMode = combo(wrap, "LineWrappingMode", { QStringLiteral("No line wrapping"), QStringLiteral("Word boundaries"), QStringLiteral("Any character"), QStringLiteral("Whitespace characters") },
		{ SC_WRAP_NONE, SC_WRAP_WORD, SC_WRAP_CHAR, SC_WRAP_WHITESPACE }, get(SCI_GETWRAPMODE));
	wrapForm->addRow(QStringLiteral("Wrap mode"), wrapMode);
	const int flags = get(SCI_GETWRAPVISUALFLAGS);
	auto* mtEnd = check(wrap, "markerEnd", QStringLiteral("End of subline"), flags & SC_WRAPVISUALFLAG_END);
	auto* mtStart = check(wrap, "markerStart", QStringLiteral("Start of subline"), flags & SC_WRAPVISUALFLAG_START);
	auto* mtMargin = check(wrap, "markerMargin", QStringLiteral("Line number margin"), flags & SC_WRAPVISUALFLAG_MARGIN);
	wrapForm->addRow(QStringLiteral("Marker type:"), mtEnd);
	wrapForm->addRow(QString(), mtStart);
	wrapForm->addRow(QString(), mtMargin);
	const int location = get(SCI_GETWRAPVISUALFLAGSLOCATION);
	auto* mlEnd = check(wrap, "locationEnd", QStringLiteral("Subline end near text"), location & SC_WRAPVISUALFLAGLOC_END_BY_TEXT);
	auto* mlStart = check(wrap, "locationStart", QStringLiteral("Subline start near text"), location & SC_WRAPVISUALFLAGLOC_START_BY_TEXT);
	wrapForm->addRow(QStringLiteral("Marker location:"), mlEnd);
	wrapForm->addRow(QString(), mlStart);
	grid->addWidget(wrap, 1, 0);

	auto [smart, smartForm] = group(QStringLiteral("Smart Highlighting"));
	QStringList indicNames = { QStringLiteral("Underlined (straight line)"), QStringLiteral("Underlined (squiggly)"), QStringLiteral("Underlined (T shapes)"),
		QStringLiteral("Underlined (diag. hatches)"), QStringLiteral("Strike out"), QStringLiteral("Invisible"), QStringLiteral("Straight box"),
		QStringLiteral("Filled rounded box"), QStringLiteral("Filled straight box (distinct)"), QStringLiteral("Underlined (dashed)"),
		QStringLiteral("Underlined (dotted)"), QStringLiteral("Underlined (squiggly small)"), QStringLiteral("Dotted box"),
		QStringLiteral("Underlined (squiggly, fast)"), QStringLiteral("Underlined (2px, inset)"), QStringLiteral("Underlined (1px, inset)"),
		QStringLiteral("Filled straight box (full)"), QStringLiteral("Colorized text"), QStringLiteral("Triangle at start"),
		QStringLiteral("Triangle at first character"), QStringLiteral("Gradient top/down"), QStringLiteral("Gradient center/borders") };
	QList<int> indicValues;
	for (int i = 0; i < indicNames.size(); ++i)
		indicValues << i;
	auto* hlStyle = combo(smart, "MatchHighlightingStyle", indicNames, indicValues, get(SCI_INDICGETSTYLE, kSmartIndicator));
	smartForm->addRow(QStringLiteral("Highlighting style"), hlStyle);
	auto* hlFill = spin(smart, "MatchHighlightingFillAlpha", 0, 255, get(SCI_INDICGETALPHA, kSmartIndicator));
	smartForm->addRow(QStringLiteral("Filling alpha"), hlFill);
	auto* hlOutline = spin(smart, "MatchHighlightingOutlineAlpha", 0, 255, get(SCI_INDICGETOUTLINEALPHA, kSmartIndicator));
	smartForm->addRow(QStringLiteral("Outline alpha"), hlOutline);
	grid->addWidget(smart, 2, 0);

	auto [selection, selectionForm] = group(QStringLiteral("Selection"));
	auto* fullLine = check(selection, "SelectFullLine", QStringLiteral("Select full line"), get(SCI_GETSELEOLFILLED));
	selectionForm->addRow(fullLine);
	auto* useColor = check(selection, "UseSelectionFontColor", QStringLiteral("Text color"), flag("UseSelectionFontColor"));
	int color = value("SelectionFontColor", 0xFFFF00);
	auto* colorButton = new QPushButton(selection);
	auto toQColor = [](int c) { return QColor(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF); };
	auto paint = [colorButton, &color, toQColor] { colorButton->setStyleSheet(QStringLiteral("background-color: %1").arg(toQColor(color).name())); };
	paint();
	QObject::connect(colorButton, &QPushButton::clicked, &dlg, [&] {
		const QColor q = QColorDialog::getColor(toQColor(color), &dlg);
		if (q.isValid())
		{
			color = q.red() | (q.green() << 8) | (q.blue() << 16);
			paint();
		}
	});
	selectionForm->addRow(useColor, colorButton);
	auto* selAlpha = spin(selection, "SelectionAlpha", 0, 256, get(SCI_GETSELALPHA));
	selectionForm->addRow(QStringLiteral("Selection alpha"), selAlpha);
	grid->addWidget(selection, 0, 1);

	auto [caret, caretForm] = group(QStringLiteral("Caret"));
	const int vso = get(SCI_GETVIRTUALSPACEOPTIONS);
	auto* beyond = check(caret, "CursorBeyondLineEndings", QStringLiteral("Caret beyond line endings"), vso & SCVS_USERACCESSIBLE);
	caretForm->addRow(beyond);
	auto* wrapCaret = check(caret, "WrapCursorAtLineStart", QStringLiteral("Wrap caret at line start"), !(vso & SCVS_NOWRAPLINESTART));
	caretForm->addRow(wrapCaret);
	auto* sticky = combo(caret, "StickyCursorMode", { QStringLiteral("Off"), QStringLiteral("Always on"), QStringLiteral("On after white space") },
		{ SC_CARETSTICKY_OFF, SC_CARETSTICKY_ON, SC_CARETSTICKY_WHITESPACE }, get(SCI_GETCARETSTICKY));
	caretForm->addRow(QStringLiteral("Sticky caret mode"), sticky);
	grid->addWidget(caret, 1, 1);

	auto [paste, pasteForm] = group(QStringLiteral("Copy && Paste"));
	auto* multiPaste = check(paste, "MultiPaste", QStringLiteral("Multi paste"), get(SCI_GETMULTIPASTE) == SC_MULTIPASTE_EACH);
	pasteForm->addRow(multiPaste);
	auto* convertEol = check(paste, "ConvertEolOnPaste", QStringLiteral("Convert EOL on paste"), get(SCI_GETPASTECONVERTENDINGS));
	pasteForm->addRow(convertEol);
	auto* magnification = spin(paste, "PrintingMagnification", -10, 20, get(SCI_GETPRINTMAGNIFICATION));
	pasteForm->addRow(QStringLiteral("Printing magnification"), magnification);
	grid->addWidget(paste, 2, 1);

	auto [folding, foldingForm] = group(QStringLiteral("Code Folding"));
	auto* foldLines = check(folding, "FoldingLines", QStringLiteral("Folding lines"), has("FoldingLines") ? flag("FoldingLines") : true);
	foldingForm->addRow(foldLines);
	char foldText[256] = {};
	if (sciOn(v, SCI_GETDEFAULTFOLDDISPLAYTEXT) < static_cast<LRESULT>(sizeof(foldText)))
		sciOn(v, SCI_GETDEFAULTFOLDDISPLAYTEXT, 0, reinterpret_cast<LPARAM>(foldText));
	auto* foldTextEdit = new QLineEdit(QString::fromUtf8(foldText), folding);
	foldTextEdit->setObjectName(QStringLiteral("FoldingText"));
	foldingForm->addRow(QStringLiteral("Folding text"), foldTextEdit);
	auto* foldStyle = combo(folding, "FoldingTextStyle", { QStringLiteral("Hidden"), QStringLiteral("Standard"), QStringLiteral("Boxed") },
		{ SC_FOLDDISPLAYTEXT_HIDDEN, SC_FOLDDISPLAYTEXT_STANDARD, SC_FOLDDISPLAYTEXT_BOXED }, get(SCI_FOLDDISPLAYTEXTGETSTYLE));
	foldingForm->addRow(QStringLiteral("Folding text style"), foldStyle);
	grid->addWidget(folding, 3, 0, 1, 2);

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	grid->addWidget(buttons, 4, 0, 1, 2);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;

	auto& s = ini();
	auto b = [](bool on) { return std::string(on ? "1" : "0"); };
	auto data = [](QComboBox* c) { return c->currentData().toInt(); };
	s.set("Header", "Version", "1.4");
	s.set(kSection, "BackspaceUnindents", b(backspace->isChecked()));
	s.setInt(kSection, "IndentationGuideStyle", data(guides));
	s.setInt(kSection, "WhiteSpaceStyle", data(wsStyle));
	s.setInt(kSection, "WhiteSpaceSize", wsSize->value());
	s.setInt(kSection, "UpperLineSpacing", upper->value());
	s.setInt(kSection, "LowerLineSpacing", lower->value());
	s.setInt(kSection, "LineWrappingMode", data(wrapMode));
	s.setInt(kSection, "LineWrappingMarkerType", (mtEnd->isChecked() ? SC_WRAPVISUALFLAG_END : 0) | (mtStart->isChecked() ? SC_WRAPVISUALFLAG_START : 0)
		| (mtMargin->isChecked() ? SC_WRAPVISUALFLAG_MARGIN : 0));
	s.setInt(kSection, "LineWrappingMarkerLocation", (mlEnd->isChecked() ? SC_WRAPVISUALFLAGLOC_END_BY_TEXT : 0)
		| (mlStart->isChecked() ? SC_WRAPVISUALFLAGLOC_START_BY_TEXT : 0));
	s.setInt(kSection, "MatchHighlightingStyle", data(hlStyle));
	s.setInt(kSection, "MatchHighlightingFillAlpha", hlFill->value());
	s.setInt(kSection, "MatchHighlightingOutlineAlpha", hlOutline->value());
	s.set(kSection, "SelectFullLine", b(fullLine->isChecked()));
	s.set(kSection, "UseSelectionFontColor", b(useColor->isChecked()));
	s.setInt(kSection, "SelectionFontColor", color);
	s.setInt(kSection, "SelectionAlpha", selAlpha->value());
	s.set(kSection, "CursorBeyondLineEndings", b(beyond->isChecked()));
	s.set(kSection, "WrapCursorAtLineStart", b(wrapCaret->isChecked()));
	s.setInt(kSection, "StickyCursorMode", data(sticky));
	s.set(kSection, "MultiPaste", b(multiPaste->isChecked()));
	s.set(kSection, "ConvertEolOnPaste", b(convertEol->isChecked()));
	s.setInt(kSection, "PrintingMagnification", magnification->value());
	s.set(kSection, "FoldingLines", b(foldLines->isChecked()));
	// an empty text kept as "" (an empty value is a setting not made)
	s.set(kSection, "FoldingText", foldTextEdit->text().isEmpty() ? std::string("\"\"") : foldTextEdit->text().toStdString());
	s.setInt(kSection, "FoldingTextStyle", data(foldStyle));
	s.save();
	applyAll();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Scintilla settings the preferences don't offer.\nGNU GPL v3.");
}

FuncItem g_menu[2];
bool g_ready = false;

FuncItem* menuItems()
{
	nplx::setItemName(g_menu[0], "Settings...");
	g_menu[0]._pFunc = settingsDialog;
	nplx::setItemName(g_menu[1], "About");
	g_menu[1]._pFunc = about;
	return g_menu;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
		return;
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			g_ready = true;
			applyAll();
			break;
		case NPPN_BUFFERACTIVATED:
			if (g_ready)
			{
				applyPerBuffer(host().currentView());
				applyVirtualSpace(host().currentView());
			}
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_EXPORT void nplxExtSettingsApply() { ini().load(); applyAll(); }

NPLX_PLUGIN_ENTRY_POINTS("ExtSettings", menuItems(), 2, onNotify, onMessage)
