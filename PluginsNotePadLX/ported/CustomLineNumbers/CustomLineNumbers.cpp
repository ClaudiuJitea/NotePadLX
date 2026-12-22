// NotePadLX rewrite of CustomLineNumbers 1.1.10 by Andreas Heim (Delphi, GNU GPL v3).
//
// The line numbers of the margin as hex numbers, or relative to the current line, starting at a number of choice;
// the current line's number in a font size, style and colours of its own.
//
// NPLX: a rewrite in Qt of upstream's Main.pas, DataModule.pas and settings dialog, the settings file kept
// (CustomLineNumbers.ini, [Settings]); not taken over: the line and column numbers of the status bar (NotePadLX's
// status bar is not open to plugins), so neither the column offset.

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>
#include <string>

#include "NplxPluginKit.h"

using nplx::host;

namespace
{
const char* const kSection = "Settings";
constexpr int kCurLineStyle = STYLE_MAX; // upstream CurLineNumberStyleNo

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

nplx::Settings& ini()
{
	static nplx::Settings s("CustomLineNumbers");
	return s;
}

struct Options
{
	bool enabled = true;
	int lineOffset = 0;
	bool hex = true;
	bool relative = false;
	bool useSize = false, useStyle = false, useFg = false, useBg = false;
	int size = 9;
	int style = 0; // 0 standard, 1 bold, 2 italic, 3 bold italic
	int fg = 0x808080, bg = 0xFFFFFF;
} g_opt;

const char* const kStyles[] = { "Standard", "Bold", "Italic", "BoldItalic" };

bool toBool(const std::string& s, bool def)
{
	if (s.empty())
		return def;
	return s == "1" || s == "-1" || s == "True" || s == "true" || s == "TRUE";
}

void load()
{
	auto& s = ini();
	s.load();
	g_opt.enabled = toBool(s.get(kSection, "enabled"), true);
	g_opt.lineOffset = s.getInt(kSection, "lineOffset", 0);
	g_opt.hex = toBool(s.get(kSection, "hexNumbers"), true);
	g_opt.relative = toBool(s.get(kSection, "relativeNumbers"), false);
	g_opt.useSize = toBool(s.get(kSection, "useCurLineFontSize"), false);
	g_opt.size = s.getInt(kSection, "curLineFontSize", 9);
	g_opt.useStyle = toBool(s.get(kSection, "useCurLineFontStyle"), false);
	g_opt.style = 0;
	for (int i = 0; i < 4; ++i)
		if (s.get(kSection, "curLineFontStyle") == kStyles[i])
			g_opt.style = i;
	g_opt.useFg = toBool(s.get(kSection, "useCurLineFontFgColor"), false);
	g_opt.fg = s.getInt(kSection, "curLineFontFgColor", 0x808080);
	g_opt.useBg = toBool(s.get(kSection, "useCurLineFontBgColor"), false);
	g_opt.bg = s.getInt(kSection, "curLineFontBgColor", 0xFFFFFF);
}

void save()
{
	auto& s = ini();
	auto b = [](bool v) { return std::string(v ? "1" : "0"); };
	s.set("Header", "Version", "1.3");
	s.set(kSection, "enabled", b(g_opt.enabled));
	s.setInt(kSection, "lineOffset", g_opt.lineOffset);
	s.set(kSection, "hexNumbers", b(g_opt.hex));
	s.set(kSection, "relativeNumbers", b(g_opt.relative));
	s.set(kSection, "useCurLineFontSize", b(g_opt.useSize));
	s.setInt(kSection, "curLineFontSize", g_opt.size);
	s.set(kSection, "useCurLineFontStyle", b(g_opt.useStyle));
	s.set(kSection, "curLineFontStyle", kStyles[g_opt.style]);
	s.set(kSection, "useCurLineFontFgColor", b(g_opt.useFg));
	s.setInt(kSection, "curLineFontFgColor", g_opt.fg);
	s.set(kSection, "useCurLineFontBgColor", b(g_opt.useBg));
	s.setInt(kSection, "curLineFontBgColor", g_opt.bg);
	s.save();
}

NppHandle views[2];
FuncItem g_menu[3];
bool g_ready = false;

// upstream ConfigCustomLineNumbersMarginStyle: the current line's style, the margin's with the settings' changes
void configStyle(NppHandle v)
{
	auto sci = [v](UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sciOn(v, m, w, l); };
	char font[256] = {};
	sci(SCI_STYLEGETFONT, STYLE_LINENUMBER, reinterpret_cast<LPARAM>(font));
	sci(SCI_STYLESETFONT, kCurLineStyle, reinterpret_cast<LPARAM>(font));
	sci(SCI_STYLESETCHARACTERSET, kCurLineStyle, sci(SCI_STYLEGETCHARACTERSET, STYLE_LINENUMBER));
	sci(SCI_STYLESETUNDERLINE, kCurLineStyle, sci(SCI_STYLEGETUNDERLINE, STYLE_LINENUMBER));
	sci(SCI_STYLESETSIZE, kCurLineStyle, g_opt.useSize ? g_opt.size : sci(SCI_STYLEGETSIZE, STYLE_LINENUMBER));
	sci(SCI_STYLESETBOLD, kCurLineStyle, g_opt.useStyle ? (g_opt.style & 1) : sci(SCI_STYLEGETBOLD, STYLE_LINENUMBER));
	sci(SCI_STYLESETITALIC, kCurLineStyle, g_opt.useStyle ? ((g_opt.style & 2) != 0) : sci(SCI_STYLEGETITALIC, STYLE_LINENUMBER));
	sci(SCI_STYLESETFORE, kCurLineStyle, g_opt.useFg ? g_opt.fg : sci(SCI_STYLEGETFORE, STYLE_LINENUMBER));
	sci(SCI_STYLESETBACK, kCurLineStyle, g_opt.useBg ? g_opt.bg : sci(SCI_STYLEGETBACK, STYLE_LINENUMBER));
}

// upstream UpdateLineNumbers: the visible lines' numbers
void updateLineNumbers(NppHandle v)
{
	auto sci = [v](UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sciOn(v, m, w, l); };
	if (sci(SCI_GETMARGINTYPEN, 0) != SC_MARGIN_RTEXT)
		sci(SCI_SETMARGINTYPEN, 0, SC_MARGIN_RTEXT);
	const Sci_Position lineCount = sci(SCI_GETLINECOUNT);
	const Sci_Position firstVisible = sci(SCI_GETFIRSTVISIBLELINE);
	const Sci_Position onScreen = sci(SCI_LINESONSCREEN);
	const Sci_Position current = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS)));
	Sci_Position last = -1;
	for (Sci_Position visual = firstVisible; visual <= firstVisible + onScreen; ++visual)
	{
		const Sci_Position line = sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(visual));
		if (line >= lineCount || line == last)
			continue;
		last = line;
		char number[32];
		if (g_opt.relative && line != current)
			std::snprintf(number, sizeof(number), "%lld", static_cast<long long>(std::llabs(static_cast<long long>(line - current))));
		else if (!g_opt.relative && g_opt.hex)
			std::snprintf(number, sizeof(number), "%.2llx", static_cast<long long>(line + g_opt.lineOffset));
		else
			std::snprintf(number, sizeof(number), "%lld", static_cast<long long>(line + g_opt.lineOffset));
		const bool currentStyle = g_opt.relative && line == current;
		sci(SCI_MARGINSETSTYLE, static_cast<WPARAM>(line), currentStyle ? kCurLineStyle : STYLE_LINENUMBER);
		sci(SCI_MARGINSETTEXT, static_cast<WPARAM>(line), reinterpret_cast<LPARAM>(number));
	}
}

void updateAll()
{
	for (NppHandle v : views)
		if (v)
			updateLineNumbers(v);
}

// upstream Activate
void activate()
{
	for (NppHandle v : views)
	{
		if (!v)
			continue;
		if (g_opt.enabled)
		{
			configStyle(v);
			host().sciOn(v, SCI_SETMARGINTYPEN, 0, SC_MARGIN_RTEXT);
		}
		else
		{
			host().sciOn(v, SCI_MARGINTEXTCLEARALL);
			host().sciOn(v, SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
		}
	}
	if (g_opt.enabled)
		updateAll();
	host().setMenuCheck(g_menu[0], g_opt.enabled);
}

void toggleActive()
{
	g_opt.enabled = !g_opt.enabled;
	save();
	activate();
}

void settingsDialog()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("CustomLineNumbersSettings"));
	dlg.setWindowTitle(QStringLiteral("CustomLineNumbers"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* form = new QFormLayout;
	auto* offset = new QSpinBox(&dlg);
	offset->setObjectName(QStringLiteral("lineOffset"));
	offset->setRange(-1000000, 1000000);
	offset->setValue(g_opt.lineOffset);
	form->addRow(QStringLiteral("Line numbers start at"), offset);
	auto* hex = new QCheckBox(QStringLiteral("Line numbers as hex"), &dlg);
	hex->setObjectName(QStringLiteral("hexNumbers"));
	hex->setChecked(g_opt.hex);
	form->addRow(hex);
	auto* relative = new QCheckBox(QStringLiteral("Relative line numbers"), &dlg);
	relative->setObjectName(QStringLiteral("relativeNumbers"));
	relative->setChecked(g_opt.relative);
	form->addRow(relative);
	layout->addLayout(form);
	auto* font = new QGroupBox(QStringLiteral("Font settings of current line's number"), &dlg);
	auto* fontForm = new QFormLayout(font);
	auto* useSize = new QCheckBox(QStringLiteral("Size"), font);
	useSize->setChecked(g_opt.useSize);
	auto* size = new QSpinBox(font);
	size->setRange(4, 72);
	size->setValue(g_opt.size);
	fontForm->addRow(useSize, size);
	auto* useStyle = new QCheckBox(QStringLiteral("Style"), font);
	useStyle->setChecked(g_opt.useStyle);
	auto* style = new QComboBox(font);
	style->addItems({ QStringLiteral("Standard"), QStringLiteral("Bold"), QStringLiteral("Italic"), QStringLiteral("Bold italic") });
	style->setCurrentIndex(g_opt.style);
	fontForm->addRow(useStyle, style);
	int fg = g_opt.fg, bg = g_opt.bg;
	// COLORREF: 0x00BBGGRR
	auto toQColor = [](int c) { return QColor(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF); };
	auto colorButton = [&](int& c) {
		auto* b = new QPushButton(font);
		auto paint = [b, &c, toQColor] { b->setStyleSheet(QStringLiteral("background-color: %1").arg(toQColor(c).name())); };
		paint();
		QObject::connect(b, &QPushButton::clicked, b, [b, &c, paint, toQColor] {
			const QColor q = QColorDialog::getColor(toQColor(c), b);
			if (q.isValid())
			{
				c = q.red() | (q.green() << 8) | (q.blue() << 16);
				paint();
			}
		});
		return b;
	};
	auto* useFg = new QCheckBox(QStringLiteral("Color"), font);
	useFg->setChecked(g_opt.useFg);
	fontForm->addRow(useFg, colorButton(fg));
	auto* useBg = new QCheckBox(QStringLiteral("Background color"), font);
	useBg->setChecked(g_opt.useBg);
	fontForm->addRow(useBg, colorButton(bg));
	layout->addWidget(font);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_opt.lineOffset = offset->value();
	g_opt.hex = hex->isChecked();
	g_opt.relative = relative->isChecked();
	g_opt.useSize = useSize->isChecked();
	g_opt.size = size->value();
	g_opt.useStyle = useStyle->isChecked();
	g_opt.style = style->currentIndex();
	g_opt.useFg = useFg->isChecked();
	g_opt.fg = fg;
	g_opt.useBg = useBg->isChecked();
	g_opt.bg = bg;
	save();
	activate();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Line numbers as hex numbers or relative to the current line, starting at a number of choice.\nGNU GPL v3.");
}

FuncItem* menuItems()
{
	nplx::setItemName(g_menu[0], "Active");
	g_menu[0]._pFunc = toggleActive;
	nplx::setItemName(g_menu[1], "Settings");
	g_menu[1]._pFunc = settingsDialog;
	nplx::setItemName(g_menu[2], "About");
	g_menu[2]._pFunc = about;
	return g_menu;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom == host().data()._nppHandle)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				views[0] = host().data()._scintillaMainHandle;
				views[1] = host().data()._scintillaSecondHandle;
				load();
				g_ready = true;
				activate();
				break;
			case NPPN_BUFFERACTIVATED:
			case NPPN_LANGCHANGED:
			case NPPN_DARKMODECHANGED:
				if (g_ready && g_opt.enabled)
				{
					for (NppHandle v : views)
						configStyle(v);
					updateAll();
				}
				break;
			default: break;
		}
		return;
	}
	if (!g_ready || !g_opt.enabled)
		return;
	if (n->nmhdr.code == SCN_UPDATEUI || n->nmhdr.code == SCN_PAINTED
		|| (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->linesAdded))
	{
		for (NppHandle v : views)
			if (n->nmhdr.hwndFrom == v)
			{
				// SCN_PAINTED: only when the lines on screen changed (upstream)
				static Sci_Position onScreen[2] = { -1, -1 };
				const int i = v == views[0] ? 0 : 1;
				const Sci_Position now = host().sciOn(v, SCI_LINESONSCREEN) * 1000000 + host().sciOn(v, SCI_GETFIRSTVISIBLELINE);
				if (n->nmhdr.code == SCN_PAINTED && onScreen[i] == now)
					return;
				onScreen[i] = now;
				updateLineNumbers(v);
			}
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS("CustomLineNumbers", menuItems(), 3, onNotify, onMessage)
