// Color Picker for NotePadLX (Linux): an independent implementation of the Notepad++ "Color Picker" plugin by dasu88
// (https://github.com/dasu88/NPPColorPicker), whose source has no license. No upstream code is used: this follows
// the documented behaviour only.
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later (LICENSE).
//
// Hover over an HTML hex color code (#RGB, #RGBA, #RRGGBB, #RRGGBBAA) and a swatch shows its color; click the swatch
// to pick another color, which replaces the code (same length and letter case; Shift+click always offers the alpha
// channel). "Insert Color" picks a color and inserts its code at the caret.

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QTimer>
#include <QVBoxLayout>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[5];
	bool g_enabled = true;
	bool g_selectOnHover = false;
	const char section[] = "Settings";

	nplx::Settings& settings()
	{
		static nplx::Settings s("ColorPicker");
		return s;
	}

	bool isHex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }
	bool isWordChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-'; }
	int hexVal(char c) { return std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : (std::tolower(static_cast<unsigned char>(c)) - 'a' + 10); }

	// "#rgb", "#rgba", "#rrggbb" or "#rrggbbaa" -> RGBA
	bool parseColor(const std::string& code, int& r, int& g, int& b, int& a)
	{
		const size_t n = code.size() - 1;
		if (code.empty() || code[0] != '#' || (n != 3 && n != 4 && n != 6 && n != 8))
			return false;
		for (size_t i = 1; i < code.size(); ++i)
			if (!isHex(code[i]))
				return false;
		int v[4] = { 0, 0, 0, 255 };
		if (n <= 4)
			for (size_t i = 0; i < n; ++i)
				v[i] = hexVal(code[i + 1]) * 17;
		else
			for (size_t i = 0; i < n / 2; ++i)
				v[i] = hexVal(code[1 + 2 * i]) * 16 + hexVal(code[2 + 2 * i]);
		r = v[0], g = v[1], b = v[2], a = v[3];
		return true;
	}

	// the code of a color in the format of `like`: its length (alpha kept if it had one, or added if alpha != 255
	// and withAlpha) and its letter case
	std::string formatColor(int r, int g, int b, int a, const std::string& like, bool withAlpha)
	{
		size_t n = like.size() > 1 ? like.size() - 1 : 6;
		const bool lower = [&]() {
			for (char c : like)
				if (std::isalpha(static_cast<unsigned char>(c)))
					return std::islower(static_cast<unsigned char>(c)) != 0;
			return false;
		}();
		const int v[4] = { r, g, b, a };
		bool shortForm = (n == 3 || n == 4);
		const bool alpha = (n == 4 || n == 8) || (withAlpha && a != 255);
		if (shortForm)
			for (int i = 0; i < (alpha ? 4 : 3); ++i)
				if (v[i] % 17 != 0)
					shortForm = false; // the color has no short form
		char buf[16];
		std::string out = "#";
		for (int i = 0; i < (alpha ? 4 : 3); ++i)
		{
			if (shortForm)
				std::snprintf(buf, sizeof(buf), lower ? "%x" : "%X", v[i] / 17);
			else
				std::snprintf(buf, sizeof(buf), lower ? "%02x" : "%02X", v[i]);
			out += buf;
		}
		return out;
	}

	// the color code containing pos in the current view, if any
	bool codeAt(NppHandle view, Sci_Position pos, Sci_Position& start, Sci_Position& end, std::string& code)
	{
		const nplx::Host& h = nplx::host();
		const Sci_Position len = h.sciOn(view, SCI_GETLENGTH);
		if (pos < 0 || pos > len)
			return false;
		const Sci_Position from = pos > 9 ? pos - 9 : 0;
		const Sci_Position to = pos + 9 < len ? pos + 9 : len;
		std::string text(static_cast<size_t>(to - from), '\0');
		Sci_TextRangeFull tr = { { from, to }, text.data() };
		std::string buf(text.size() + 1, '\0');
		tr.lpstrText = buf.data();
		h.sciOn(view, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
		text.assign(buf.c_str(), text.size());
		const Sci_Position rel = pos - from;
		for (Sci_Position i = rel; i >= 0 && rel - i <= 9; --i)
		{
			if (i >= static_cast<Sci_Position>(text.size()) || text[static_cast<size_t>(i)] != '#')
				continue;
			if (i > 0 && isWordChar(text[static_cast<size_t>(i - 1)]) && text[static_cast<size_t>(i - 1)] != '-')
				return false; // "a#fff"
			size_t j = static_cast<size_t>(i) + 1;
			while (j < text.size() && isHex(text[j]))
				++j;
			if (j < text.size() && isWordChar(text[j]))
				return false; // "#fffz"
			const size_t n = j - static_cast<size_t>(i) - 1;
			if ((n != 3 && n != 4 && n != 6 && n != 8) || rel > static_cast<Sci_Position>(j))
				return false;
			start = from + i;
			end = from + static_cast<Sci_Position>(j);
			code = text.substr(static_cast<size_t>(i), n + 1);
			return true;
		}
		return false;
	}

	QColor toQColor(const std::string& code)
	{
		int r, g, b, a;
		return parseColor(code, r, g, b, a) ? QColor(r, g, b, a) : QColor();
	}

	// pick a color for `code`; empty if cancelled
	std::string pickColor(const std::string& code, bool alpha)
	{
		const std::string like = code.empty() ? std::string("#FFFFFF") : code;
		QColorDialog::ColorDialogOptions options;
		if (alpha)
			options |= QColorDialog::ShowAlphaChannel;
		const QColor initial = code.empty() ? QColor(Qt::white) : toQColor(code);
		const QColor c = QColorDialog::getColor(initial, QApplication::activeWindow(), QStringLiteral("Color Picker"), options);
		if (!c.isValid())
			return {};
		return formatColor(c.red(), c.green(), c.blue(), alpha ? c.alpha() : 255, like, alpha);
	}

	// the swatch shown over a color code
	class Swatch : public QFrame
	{
	public:
		Swatch() : QFrame(nullptr, Qt::ToolTip | Qt::FramelessWindowHint)
		{
			setObjectName(QStringLiteral("ColorPickerSwatch"));
			setFixedSize(30, 30);
			setCursor(Qt::PointingHandCursor);
			setToolTip(QStringLiteral("Click to pick a color (Shift+click: with alpha)"));
			_hide.setSingleShot(true);
			_hide.setInterval(600);
			QObject::connect(&_hide, &QTimer::timeout, this, [this]() {
				if (!underMouse())
					hide();
			});
		}

		void showFor(NppHandle view, Sci_Position start, Sci_Position end, const std::string& code)
		{
			_view = view;
			_start = start;
			_end = end;
			_code = code;
			_color = toQColor(code);
			move(QCursor::pos() + QPoint(12, 16));
			show();
			raise();
			update();
			_hide.stop();
		}
		void hideSoon() { _hide.start(); }

	protected:
		void paintEvent(QPaintEvent*) override
		{
			QPainter p(this);
			const int s = 5; // a checkerboard under translucent colors
			for (int y = 0; y < height(); y += s)
				for (int x = 0; x < width(); x += s)
					p.fillRect(x, y, s, s, ((x + y) / s) % 2 ? QColor(204, 204, 204) : Qt::white);
			p.fillRect(rect(), _color);
			p.setPen(palette().color(QPalette::WindowText));
			p.drawRect(rect().adjusted(0, 0, -1, -1));
		}
		void leaveEvent(QEvent*) override { _hide.start(); }
		void mousePressEvent(QMouseEvent* e) override
		{
			if (e->button() != Qt::LeftButton)
				return;
			const bool alpha = (e->modifiers() & Qt::ShiftModifier) || _code.size() == 5 || _code.size() == 9;
			hide();
			const NppHandle view = _view;
			const Sci_Position start = _start, end = _end;
			const std::string code = _code;
			QTimer::singleShot(0, qApp, [view, start, end, code, alpha]() {
				const std::string picked = pickColor(code, alpha);
				if (picked.empty() || picked == code)
					return;
				// the document may have changed while the dialog was open: the code must still be there
				Sci_Position s, e2;
				std::string now;
				if (!codeAt(view, start, s, e2, now) || s != start || e2 != end || now != code)
					return;
				const nplx::Host& h = nplx::host();
				h.sciOn(view, SCI_SETTARGETRANGE, static_cast<WPARAM>(start), end);
				h.sciOn(view, SCI_REPLACETARGET, picked.size(), reinterpret_cast<LPARAM>(picked.c_str()));
				h.sciOn(view, SCI_SETSEL, static_cast<WPARAM>(start), start + static_cast<Sci_Position>(picked.size()));
			});
		}

	private:
		NppHandle _view = nullptr;
		Sci_Position _start = 0, _end = 0;
		std::string _code;
		QColor _color;
		QTimer _hide;
	};

	QPointer<Swatch> g_swatch;

	Swatch* swatch()
	{
		if (!g_swatch)
			g_swatch = new Swatch;
		return g_swatch;
	}

	void setDwell()
	{
		const nplx::Host& h = nplx::host();
		for (NppHandle v : { h.data()._scintillaMainHandle, h.data()._scintillaSecondHandle })
			if (v && h.sciOn(v, SCI_GETMOUSEDWELLTIME) == SC_TIME_FOREVER)
				h.sciOn(v, SCI_SETMOUSEDWELLTIME, 400);
	}

	void ToggleEnabled()
	{
		g_enabled = !g_enabled;
		nplx::host().setMenuCheck(funcItem[0], g_enabled);
		settings().setBool(section, "Enabled", g_enabled);
		settings().save();
		if (!g_enabled && g_swatch)
			g_swatch->hide();
	}

	void InsertColor()
	{
		const nplx::Host& h = nplx::host();
		NppHandle view = h.currentView();
		// the selection, when it is a color code, is the starting color and is replaced
		std::string sel = h.selectedText();
		int r, g, b, a;
		const bool replacing = parseColor(sel, r, g, b, a);
		const std::string picked = pickColor(replacing ? sel : std::string(), replacing && (sel.size() == 5 || sel.size() == 9));
		if (picked.empty())
			return;
		h.sciOn(view, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(picked.c_str()));
	}

	void Settings()
	{
		QDialog dlg(QApplication::activeWindow());
		dlg.setWindowTitle(QStringLiteral("Color Picker - Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* enabled = new QCheckBox(QStringLiteral("Show a swatch when the mouse rests on a color code"));
		enabled->setChecked(g_enabled);
		auto* select = new QCheckBox(QStringLiteral("Select the color code under the swatch"));
		select->setChecked(g_selectOnHover);
		layout->addWidget(enabled);
		layout->addWidget(select);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		layout->addWidget(buttons);
		if (dlg.exec() != QDialog::Accepted)
			return;
		if (enabled->isChecked() != g_enabled)
			ToggleEnabled();
		g_selectOnHover = select->isChecked();
		settings().setBool(section, "SelectOnHover", g_selectOnHover);
		settings().save();
	}

	void About()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Rest the mouse on an HTML hex color code (#RGB, #RGBA, #RRGGBB, #RRGGBBAA) to see its color, and click the swatch to pick another one (Shift+click: with alpha).\nAn independent implementation of the Notepad++ Color Picker plugin. License: GPL v3.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Color Picker - Enabled");
			funcItem[0]._pFunc = ToggleEnabled;
			funcItem[0]._init2Check = true;
			nplx::setItemName(funcItem[1], "Color Picker - Insert Color");
			funcItem[1]._pFunc = InsertColor;
			nplx::setItemName(funcItem[2], "Color Picker - Settings");
			funcItem[2]._pFunc = Settings;
			// 3: separator
			nplx::setItemName(funcItem[4], "Color Picker - About");
			funcItem[4]._pFunc = About;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				g_enabled = settings().getBool(section, "Enabled", true);
				g_selectOnHover = settings().getBool(section, "SelectOnHover", false);
				nplx::host().setMenuCheck(funcItem[0], g_enabled);
				setDwell();
				break;
			case NPPN_BUFFERACTIVATED:
				setDwell();
				break;
			case SCN_DWELLSTART:
			{
				if (!g_enabled || n->position < 0)
					break;
				Sci_Position start, end;
				std::string code;
				NppHandle view = n->nmhdr.hwndFrom;
				if (codeAt(view, n->position, start, end, code))
				{
					swatch()->showFor(view, start, end, code);
					if (g_selectOnHover)
						nplx::host().sciOn(view, SCI_SETSEL, static_cast<WPARAM>(start), end);
				}
				break;
			}
			case SCN_DWELLEND:
				if (g_swatch && g_swatch->isVisible())
					g_swatch->hideSoon();
				break;
			case NPPN_SHUTDOWN:
				delete g_swatch;
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Color Picker", funcItem, 5, notify, message)

// for the tests: parsing a code, and a color written in the format of another code
NPLX_PLUGIN_EXPORT int nplxColorPickerReformat(const char* code, int r, int g, int b, int a, int withAlpha, char* out, int outSize)
{
	int r0, g0, b0, a0;
	if (!parseColor(code, r0, g0, b0, a0))
		return 0;
	const std::string s = formatColor(r, g, b, a, code, withAlpha != 0);
	std::snprintf(out, static_cast<size_t>(outSize), "%s", s.c_str());
	return 1;
}
NPLX_PLUGIN_EXPORT unsigned nplxColorPickerParse(const char* code)
{
	int r, g, b, a;
	return parseColor(code, r, g, b, a) ? (static_cast<unsigned>(r) << 24 | static_cast<unsigned>(g) << 16 | static_cast<unsigned>(b) << 8 | static_cast<unsigned>(a)) : 0;
}
