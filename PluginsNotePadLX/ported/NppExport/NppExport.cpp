// NppExport for NotePadLX (Linux): an independent implementation of the Notepad++ plugin "NppExport"
// (https://github.com/chcg/NPP_ExportPlugin), whose source has no license. No upstream code is used: the exporters
// below are written for NotePadLX from Scintilla's style API.
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later (LICENSE).
//
// The commands are upstream's: export the document (or the selection) with its syntax colours to an RTF or HTML
// file, or put it on the clipboard as RTF, HTML or all formats (RTF, HTML and plain text), for pasting into a word
// processor, a mail or a web page.

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMimeData>

#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 5;
	FuncItem funcItems[nbFunc];

	struct Style
	{
		std::string font;
		int size = 10;
		bool bold = false, italic = false, underline = false;
		unsigned fore = 0, back = 0xFFFFFF; // BGR, as Scintilla gives them
	};

	// the styled text of the selection, or of the document when nothing is selected
	struct Styled
	{
		std::string text;            // UTF-8
		std::vector<unsigned char> styles; // the style of each byte
		std::vector<Style> table;    // all the styles
		std::vector<bool> used;
		int tabWidth = 4;
		std::string title;
	};

	Styled collect()
	{
		const nplx::Host& h = nplx::host();
		Styled s;
		Sci_Position from = h.sci(SCI_GETSELECTIONSTART), to = h.sci(SCI_GETSELECTIONEND);
		if (from == to)
		{
			from = 0;
			to = h.sci(SCI_GETLENGTH);
		}
		h.sci(SCI_COLOURISE, 0, -1);
		s.text = h.textRange(from, to);
		s.styles.resize(s.text.size());
		s.table.resize(STYLE_MAX + 1);
		s.used.assign(STYLE_MAX + 1, false);
		for (size_t i = 0; i < s.text.size(); ++i)
		{
			const int st = static_cast<int>(h.sci(SCI_GETSTYLEINDEXAT, static_cast<WPARAM>(from) + i)) & 0xFF;
			s.styles[i] = static_cast<unsigned char>(st);
			s.used[static_cast<size_t>(st)] = true;
		}
		s.used[STYLE_DEFAULT] = true;
		for (int st = 0; st <= STYLE_MAX; ++st)
		{
			if (!s.used[static_cast<size_t>(st)])
				continue;
			Style& t = s.table[static_cast<size_t>(st)];
			char font[256] = {};
			h.sci(SCI_STYLEGETFONT, static_cast<WPARAM>(st), reinterpret_cast<LPARAM>(font));
			t.font = font;
			t.size = static_cast<int>(h.sci(SCI_STYLEGETSIZE, static_cast<WPARAM>(st)));
			t.bold = h.sci(SCI_STYLEGETBOLD, static_cast<WPARAM>(st)) != 0;
			t.italic = h.sci(SCI_STYLEGETITALIC, static_cast<WPARAM>(st)) != 0;
			t.underline = h.sci(SCI_STYLEGETUNDERLINE, static_cast<WPARAM>(st)) != 0;
			t.fore = static_cast<unsigned>(h.sci(SCI_STYLEGETFORE, static_cast<WPARAM>(st))) & 0xFFFFFF;
			t.back = static_cast<unsigned>(h.sci(SCI_STYLEGETBACK, static_cast<WPARAM>(st))) & 0xFFFFFF;
		}
		s.tabWidth = static_cast<int>(h.sci(SCI_GETTABWIDTH));
		s.title = QFileInfo(QString::fromStdString(h.currentPath())).fileName().toStdString();
		return s;
	}

	std::string cssColor(unsigned bgr)
	{
		char buf[8];
		std::snprintf(buf, sizeof buf, "#%02X%02X%02X", bgr & 0xFF, (bgr >> 8) & 0xFF, (bgr >> 16) & 0xFF);
		return buf;
	}

	std::string htmlEscape(const std::string& in)
	{
		std::string out;
		for (char c : in)
			switch (c)
			{
				case '&': out += "&amp;"; break;
				case '<': out += "&lt;"; break;
				case '>': out += "&gt;"; break;
				case '"': out += "&quot;"; break;
				case '\r': break; // the line ends become \n
				default: out += c; break;
			}
		return out;
	}

	// one class per style used; the runs of text in spans
	std::string toHtml(const Styled& s)
	{
		const Style& def = s.table[STYLE_DEFAULT];
		std::string css = "pre.nplx-export {\n\tfont-family: '" + def.font + "', monospace;\n\tfont-size: " + std::to_string(def.size)
			+ "pt;\n\tcolor: " + cssColor(def.fore) + ";\n\tbackground: " + cssColor(def.back) + ";\n\ttab-size: " + std::to_string(s.tabWidth)
			+ ";\n\tpadding: 4px;\n}\n";
		for (int st = 0; st <= STYLE_MAX; ++st)
		{
			if (!s.used[static_cast<size_t>(st)] || st == STYLE_DEFAULT)
				continue;
			const Style& t = s.table[static_cast<size_t>(st)];
			css += ".sc" + std::to_string(st) + " {";
			if (t.font != def.font)
				css += " font-family: '" + t.font + "', monospace;";
			if (t.size != def.size)
				css += " font-size: " + std::to_string(t.size) + "pt;";
			css += t.bold ? " font-weight: bold;" : "";
			css += t.italic ? " font-style: italic;" : "";
			css += t.underline ? " text-decoration: underline;" : "";
			css += " color: " + cssColor(t.fore) + ";";
			if (t.back != def.back)
				css += " background: " + cssColor(t.back) + ";";
			css += " }\n";
		}
		std::string body;
		size_t i = 0;
		while (i < s.text.size())
		{
			const unsigned char st = s.styles[i];
			size_t j = i;
			while (j < s.text.size() && s.styles[j] == st)
				++j;
			const std::string run = htmlEscape(s.text.substr(i, j - i));
			if (st == STYLE_DEFAULT)
				body += run;
			else
				body += "<span class=\"sc" + std::to_string(st) + "\">" + run + "</span>";
			i = j;
		}
		return "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"UTF-8\">\n<title>" + htmlEscape(s.title.empty() ? std::string("Exported from NotePadLX") : s.title)
			+ "</title>\n<style>\n" + css + "</style>\n</head>\n<body>\n<pre class=\"nplx-export\">" + body + "</pre>\n</body>\n</html>\n";
	}

	std::string toRtf(const Styled& s)
	{
		// the font and colour tables
		std::vector<std::string> fonts;
		std::vector<unsigned> colors;
		auto fontIndex = [&](const std::string& f) {
			for (size_t i = 0; i < fonts.size(); ++i)
				if (fonts[i] == f)
					return static_cast<int>(i);
			fonts.push_back(f);
			return static_cast<int>(fonts.size() - 1);
		};
		auto colorIndex = [&](unsigned c) {
			for (size_t i = 0; i < colors.size(); ++i)
				if (colors[i] == c)
					return static_cast<int>(i) + 1; // \cf0 is the automatic colour
			colors.push_back(c);
			return static_cast<int>(colors.size());
		};
		std::vector<std::string> formats(STYLE_MAX + 1);
		for (int st = 0; st <= STYLE_MAX; ++st)
		{
			if (!s.used[static_cast<size_t>(st)])
				continue;
			const Style& t = s.table[static_cast<size_t>(st)];
			const int back = colorIndex(t.back);
			formats[static_cast<size_t>(st)] = "\\f" + std::to_string(fontIndex(t.font)) + "\\fs" + std::to_string(t.size * 2) + "\\cf"
				+ std::to_string(colorIndex(t.fore)) + "\\cb" + std::to_string(back) + "\\chcbpat" + std::to_string(back)
				+ (t.bold ? "\\b" : "\\b0") + (t.italic ? "\\i" : "\\i0") + (t.underline ? "\\ul" : "\\ul0") + " ";
		}
		std::string rtf = "{\\rtf1\\ansi\\ansicpg1252\\deff0\\deftab" + std::to_string(s.tabWidth * 120) + "\n{\\fonttbl";
		for (size_t i = 0; i < fonts.size(); ++i)
			rtf += "{\\f" + std::to_string(i) + "\\fmodern " + fonts[i] + ";}";
		rtf += "}\n{\\colortbl;";
		for (unsigned c : colors)
			rtf += "\\red" + std::to_string(c & 0xFF) + "\\green" + std::to_string((c >> 8) & 0xFF) + "\\blue" + std::to_string((c >> 16) & 0xFF) + ";";
		rtf += "}\n" + formats[STYLE_DEFAULT];

		// the text: \uN? for what is not ASCII (UTF-16 units, signed), line ends as \par
		const QString text = QString::fromStdString(s.text);
		// a byte offset for each UTF-16 unit, to find its style
		std::vector<size_t> byteOf;
		byteOf.reserve(static_cast<size_t>(text.size()));
		size_t b = 0;
		for (qsizetype k = 0; k < text.size(); ++k)
		{
			byteOf.push_back(b);
			const char16_t u = text[k].unicode();
			if (QChar::isHighSurrogate(u))
				continue; // the low half adds the 4 bytes
			b += QChar::isLowSurrogate(u) ? 4 : (u < 0x80 ? 1 : (u < 0x800 ? 2 : 3));
		}
		int current = STYLE_DEFAULT;
		for (qsizetype k = 0; k < text.size(); ++k)
		{
			const int st = byteOf[static_cast<size_t>(k)] < s.styles.size() ? s.styles[byteOf[static_cast<size_t>(k)]] : STYLE_DEFAULT;
			if (st != current)
			{
				rtf += formats[static_cast<size_t>(st)];
				current = st;
			}
			const char16_t u = text[k].unicode();
			switch (u)
			{
				case '\\': rtf += "\\\\"; break;
				case '{': rtf += "\\{"; break;
				case '}': rtf += "\\}"; break;
				case '\t': rtf += "\\tab "; break;
				case '\r':
					if (k + 1 < text.size() && text[k + 1] == '\n')
						break;
					rtf += "\\par\n";
					break;
				case '\n': rtf += "\\par\n"; break;
				default:
					if (u < 0x80)
						rtf += static_cast<char>(u);
					else
						rtf += "\\u" + std::to_string(static_cast<int16_t>(u)) + "?";
					break;
			}
		}
		return rtf + "\n}\n";
	}

	void exportToFile(bool html)
	{
		const Styled s = collect();
		const QString suffix = html ? QStringLiteral(".html") : QStringLiteral(".rtf");
		const QString base = QString::fromStdString(nplx::host().currentPath());
		const QString name = QFileDialog::getSaveFileName(static_cast<QWidget*>(nplx::host().data()._nppHandle),
			html ? QStringLiteral("Export to HTML") : QStringLiteral("Export to RTF"), base + suffix,
			html ? QStringLiteral("HTML file (*.html);;All files (*)") : QStringLiteral("RTF file (*.rtf);;All files (*)"));
		if (name.isEmpty())
			return;
		QFile f(name);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		{
			nplx::messageBox("NppExport", "Unable to write " + name.toStdString(), true);
			return;
		}
		const std::string out = html ? toHtml(s) : toRtf(s);
		f.write(out.data(), static_cast<qint64>(out.size()));
	}

	void toClipboard(bool rtf, bool html, bool text)
	{
		const Styled s = collect();
		auto* mime = new QMimeData;
		if (rtf)
		{
			const QByteArray r = QByteArray::fromStdString(toRtf(s));
			mime->setData(QStringLiteral("text/rtf"), r);
			mime->setData(QStringLiteral("application/rtf"), r);
		}
		if (html)
			mime->setHtml(QString::fromStdString(toHtml(s)));
		if (text)
			mime->setText(QString::fromStdString(s.text));
		QGuiApplication::clipboard()->setMimeData(mime);
	}

	void doExportRTF() { exportToFile(false); }
	void doExportHTML() { exportToFile(true); }
	void doClipboardRTF() { toClipboard(true, false, false); }
	void doClipboardHTML() { toClipboard(false, true, false); }
	void doClipboardAll() { toClipboard(true, true, true); }

	struct Init
	{
		Init()
		{
			const char* names[nbFunc] = { "&Export to RTF", "&Export to HTML", "&Copy RTF to clipboard", "&Copy HTML to clipboard",
				"&Copy all formats to clipboard" };
			PFUNCPLUGINCMD fns[nbFunc] = { doExportRTF, doExportHTML, doClipboardRTF, doClipboardHTML, doClipboardAll };
			for (int i = 0; i < nbFunc; ++i)
			{
				nplx::setItemName(funcItems[i], names[i]);
				funcItems[i]._pFunc = fns[i];
			}
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// for the tests: the current document or selection as HTML (html true) or RTF
NPLX_PLUGIN_EXPORT void nplxNppExportRender(bool html, std::string* out)
{
	const Styled s = collect();
	*out = html ? toHtml(s) : toRtf(s);
}

NPLX_PLUGIN_ENTRY_POINTS("NppExport", funcItems, nbFunc, notify, message)
