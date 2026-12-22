// Emoji Description for Notepad++ (https://github.com/Ruberoid/npp_emoji_description) - GPL v2
//
// NPLX: Emoji Description 0.4.17 PluginDefinition.cpp and CharDetailsDialog.cpp, ported to NotePadLX (Linux) on the
// plugin kit; the Unicode name table and its lookup (upstream/UnicodeNames.*, generated from UnicodeData.txt) are
// upstream's, the table linked into the .so. The status bar's document type field shows the language, then the
// character at the caret (code point, HTML entity, UTF-8 bytes, Unicode name), each field toggled from the menu; the
// details dialog is a Qt dialog with the same content.

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <cstdint>
#include <cstdio>
#include <string>

#include "NplxPluginKit.h"
#include "UnicodeNames.h"

namespace
{
	constexpr int nbFunc = 11;
	FuncItem funcItem[nbFunc];

	struct DisplayFields
	{
		bool codePoint, html, hex, decimal, octal, name;
	};

	bool g_showCharInfo = true;
	// { codePoint, html, hex, decimal, octal, name } -- display order
	DisplayFields g_fields = { true, true, false, false, false, true };

	nplx::Settings& ini()
	{
		static nplx::Settings s("EmojiDescription");
		return s;
	}

	void loadConfig()
	{
		nplx::Settings& s = ini();
		s.load();
		g_showCharInfo = s.getInt("Display", "Enabled", 1) != 0;
		g_fields.codePoint = s.getInt("Fields", "CodePoint", 1) != 0;
		g_fields.html = s.getInt("Fields", "Html", 1) != 0;
		g_fields.hex = s.getInt("Fields", "Hex", 0) != 0;
		g_fields.decimal = s.getInt("Fields", "Decimal", 0) != 0;
		g_fields.octal = s.getInt("Fields", "Octal", 0) != 0;
		g_fields.name = s.getInt("Fields", "Name", 1) != 0;
		if (s.getInt("Fields", "Utf8", 0) != 0) // configs written before "Hex" changed meaning
			g_fields.hex = true;
	}

	void saveConfig()
	{
		nplx::Settings& s = ini();
		s.setInt("Display", "Enabled", g_showCharInfo);
		s.setInt("Fields", "CodePoint", g_fields.codePoint);
		s.setInt("Fields", "Html", g_fields.html);
		s.setInt("Fields", "Hex", g_fields.hex);
		s.setInt("Fields", "Decimal", g_fields.decimal);
		s.setInt("Fields", "Octal", g_fields.octal);
		s.setInt("Fields", "Name", g_fields.name);
		s.save();
	}

	uint32_t decodeUtf8Char(const unsigned char* text)
	{
		if (!text || !text[0])
			return 0;
		const unsigned char b = text[0];
		if ((b & 0x80) == 0)
			return b;
		if ((b & 0xE0) == 0xC0)
			return (text[1] & 0xC0) != 0x80 ? 0 : ((b & 0x1F) << 6) | (text[1] & 0x3F);
		if ((b & 0xF0) == 0xE0)
			return ((text[1] & 0xC0) != 0x80 || (text[2] & 0xC0) != 0x80) ? 0
				: ((b & 0x0F) << 12) | ((text[1] & 0x3F) << 6) | (text[2] & 0x3F);
		if ((b & 0xF8) == 0xF0)
			return ((text[1] & 0xC0) != 0x80 || (text[2] & 0xC0) != 0x80 || (text[3] & 0xC0) != 0x80) ? 0
				: ((b & 0x07) << 18) | ((text[1] & 0x3F) << 12) | ((text[2] & 0x3F) << 6) | (text[3] & 0x3F);
		return 0;
	}

	std::string unicodeName(uint32_t cp)
	{
		wchar_t buf[256];
		if (!lookupUnicodeName(cp, buf, 256))
			return {};
		return QString::fromWCharArray(buf).toStdString();
	}

	std::string utf8Of(uint32_t cp) { return QString::fromUcs4(reinterpret_cast<const char32_t*>(&cp), 1).toStdString(); }

	std::string utf8Hex(uint32_t cp)
	{
		std::string out;
		for (unsigned char b : utf8Of(cp))
		{
			char buf[8];
			std::snprintf(buf, sizeof buf, "%s0x%02X", out.empty() ? "" : " ", b);
			out += buf;
		}
		return out;
	}

	std::string utf8Dec(uint32_t cp)
	{
		std::string out;
		for (unsigned char b : utf8Of(cp))
			out += (out.empty() ? "" : " ") + std::to_string(b);
		return out;
	}

	std::string utf8Oct(uint32_t cp)
	{
		std::string out;
		for (unsigned char b : utf8Of(cp))
		{
			char buf[8];
			std::snprintf(buf, sizeof buf, "\\%03o", b);
			out += buf;
		}
		return out;
	}

	std::string codePoint(uint32_t cp)
	{
		char buf[16];
		std::snprintf(buf, sizeof buf, "U+%04X", cp);
		return buf;
	}

	std::string formatCharacterCodes(uint32_t cp)
	{
		if (!cp)
			return "No character";
		std::string out;
		auto add = [&](const std::string& field) { out += (out.empty() ? "" : " | ") + field; };
		if (g_fields.codePoint)
			add(codePoint(cp));
		if (g_fields.html)
			add("(html) &#" + std::to_string(cp) + ";");
		if (g_fields.hex)
			add("(hex) " + utf8Hex(cp));
		if (g_fields.decimal)
			add("(dec) " + utf8Dec(cp));
		if (g_fields.octal)
			add("(oct) " + utf8Oct(cp));
		if (g_fields.name)
		{
			const std::string name = unicodeName(cp); // always last: the only variable-length field
			if (!name.empty())
				add(name);
		}
		return out.empty() ? "Emoji Description: no fields enabled (see Plugins menu)" : out;
	}

	std::string currentLangDesc()
	{
		int langType = 0;
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&langType));
		char buf[512] = {};
		nplx::host().npp(NPPM_GETLANGUAGEDESC_UTF8, static_cast<WPARAM>(langType), reinterpret_cast<LPARAM>(buf));
		return buf;
	}

	enum class CaretChar { Ok, EndOfDocument };

	CaretChar readCaretCodePoint(uint32_t& cp)
	{
		cp = 0;
		const Sci_Position pos = nplx::host().sci(SCI_GETCURRENTPOS);
		const Sci_Position len = nplx::host().sci(SCI_GETLENGTH);
		if (pos >= len)
			return CaretChar::EndOfDocument;
		const std::string bytes = nplx::host().textRange(pos, std::min(pos + 4, len));
		cp = decodeUtf8Char(reinterpret_cast<const unsigned char*>(bytes.c_str()));
		return CaretChar::Ok;
	}

	void updateCharacterInfo()
	{
		if (!g_showCharInfo)
			return;
		uint32_t cp = 0;
		const CaretChar caret = readCaretCodePoint(cp);
		const std::string lang = currentLangDesc();
		const std::string prefix = lang.empty() ? std::string() : lang + " | ";
		nplx::host().setStatus(prefix + (caret == CaretChar::EndOfDocument ? std::string("End of document") : formatCharacterCodes(cp)));
	}

	void toggleShowCharInfo()
	{
		g_showCharInfo = !g_showCharInfo;
		nplx::host().setMenuCheck(funcItem[0], g_showCharInfo);
		saveConfig();
		if (g_showCharInfo)
			updateCharacterInfo();
		else
			nplx::host().setStatus(currentLangDesc());
	}

	void toggleField(bool& flag, int menuIndex)
	{
		flag = !flag;
		nplx::host().setMenuCheck(funcItem[menuIndex], flag);
		saveConfig();
		if (g_showCharInfo)
			updateCharacterInfo();
	}

	void toggleFieldCodePoint() { toggleField(g_fields.codePoint, 4); }
	void toggleFieldHtml() { toggleField(g_fields.html, 5); }
	void toggleFieldHex() { toggleField(g_fields.hex, 6); }
	void toggleFieldDecimal() { toggleField(g_fields.decimal, 7); }
	void toggleFieldOctal() { toggleField(g_fields.octal, 8); }
	void toggleFieldName() { toggleField(g_fields.name, 9); }

	// control characters come back empty: they would break the layout of the block meant to describe them
	QString codePointToText(uint32_t cp)
	{
		if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F))
			return {};
		return QString::fromStdString(utf8Of(cp));
	}

	std::string buildCharacterDetails(uint32_t cp, const QString& glyph)
	{
		auto row = [](const char* label, const std::string& value) {
			std::string l = label;
			l.resize(19, ' ');
			return l + value + "\n";
		};
		const std::string name = unicodeName(cp);
		return row("Character", glyph.toStdString()) + row("Code point", codePoint(cp)) + row("HTML entity", "&#" + std::to_string(cp) + ";")
			+ row("UTF-8 bytes (hex)", utf8Hex(cp)) + row("UTF-8 bytes (dec)", utf8Dec(cp)) + row("UTF-8 bytes (oct)", utf8Oct(cp))
			+ row("Description", name.empty() ? std::string("(no formal Unicode name)") : name);
	}

	// upstream CharDetailsDialog: the character large, the details preselected, an explicit "Copy to clipboard"
	void showCharDetailsDialog(const QString& glyph, const QString& details, bool canCopy)
	{
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("EmojiDescriptionDetails"));
		dlg.setWindowTitle(QStringLiteral("Character details"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* big = new QLabel(glyph, &dlg);
		QFont f = big->font();
		f.setPointSize(f.pointSize() * 4);
		big->setFont(f);
		big->setAlignment(Qt::AlignCenter);
		big->setTextInteractionFlags(Qt::TextSelectableByMouse);
		big->setFrameShape(QFrame::StyledPanel);
		big->setMinimumHeight(QFontMetrics(f).height() + 16);
		layout->addWidget(big);
		auto* text = new QPlainTextEdit(details, &dlg);
		text->setObjectName(QStringLiteral("details"));
		text->setReadOnly(true);
		text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
		text->setLineWrapMode(QPlainTextEdit::NoWrap);
		text->selectAll();
		text->setMinimumWidth(QFontMetrics(text->font()).horizontalAdvance(QLatin1Char('M')) * 60);
		layout->addWidget(text);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
		QPushButton* copy = buttons->addButton(QStringLiteral("&Copy to clipboard"), QDialogButtonBox::ActionRole);
		copy->setObjectName(QStringLiteral("copy"));
		copy->setEnabled(canCopy);
		QObject::connect(copy, &QPushButton::clicked, &dlg, [details, &dlg] {
			QGuiApplication::clipboard()->setText(details);
			dlg.accept();
		});
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		layout->addWidget(buttons);
		text->setFocus();
		dlg.exec();
	}

	void copyCharacterDetails()
	{
		uint32_t cp = 0;
		if (readCaretCodePoint(cp) != CaretChar::Ok || cp == 0)
		{
			showCharDetailsDialog(QString(), QStringLiteral("No character at the caret."), false);
			return;
		}
		const QString glyph = codePointToText(cp);
		showCharDetailsDialog(glyph, QString::fromStdString(buildCharacterDetails(cp, glyph)), true);
	}

	void aboutDialog()
	{
		nplx::showAbout(NPLX_PORT_INFO,
			"Displays detailed character encoding information in the status bar.\n\n"
			"Shows for any character, e.g. for CYRILLIC CAPITAL LETTER TE:\n"
			"- U+0422 - Unicode code point\n"
			"- (html) &#1058; - HTML entity\n"
			"- (hex) 0xD0 0xA2 - UTF-8 bytes, hexadecimal\n"
			"- (dec) 208 162 - UTF-8 bytes, decimal\n"
			"- (oct) \\320\\242 - UTF-8 bytes, octal (git notation)\n"
			"- CYRILLIC CAPITAL LETTER TE - description\n\n"
			"Each field can be toggled from the Plugins menu.\n"
			"\"Copy character details...\" opens a dialog with every field\n"
			"for the character at the caret, ready to copy.\n"
			"Supports all Unicode characters including emoji!");
	}

	struct Init
	{
		Init()
		{
			struct Item
			{
				int index;
				const char* name;
				PFUNCPLUGINCMD fn;
				bool check;
			};
			const Item items[] = {
				{ 0, "Show Character Info", toggleShowCharInfo, g_showCharInfo },
				{ 2, "Copy character details...", copyCharacterDetails, false },
				{ 4, "Show: code point  (U+0422)", toggleFieldCodePoint, g_fields.codePoint },
				{ 5, "Show: (html) HTML entity  (&&#1058;)", toggleFieldHtml, g_fields.html },
				{ 6, "Show: (hex) UTF-8 bytes  (0xD0 0xA2)", toggleFieldHex, g_fields.hex },
				{ 7, "Show: (dec) UTF-8 bytes  (208 162)", toggleFieldDecimal, g_fields.decimal },
				{ 8, "Show: (oct) UTF-8 bytes, git  (\\320\\242)", toggleFieldOctal, g_fields.octal },
				{ 9, "Show: description  (CYRILLIC CAPITAL ...)", toggleFieldName, g_fields.name },
				{ 10, "About", aboutDialog, false },
			};
			for (const Item& it : items)
			{
				nplx::setItemName(funcItem[it.index], it.name);
				funcItem[it.index]._pFunc = it.fn;
				funcItem[it.index]._init2Check = it.check;
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case SCN_UPDATEUI:
				if ((n->updated & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT)) && n->nmhdr.hwndFrom == nplx::host().currentView())
					updateCharacterInfo();
				break;
			case NPPN_READY:
				// the settings are read once the host is known; the menu checks follow them
				loadConfig();
				nplx::host().setMenuCheck(funcItem[0], g_showCharInfo);
				nplx::host().setMenuCheck(funcItem[4], g_fields.codePoint);
				nplx::host().setMenuCheck(funcItem[5], g_fields.html);
				nplx::host().setMenuCheck(funcItem[6], g_fields.hex);
				nplx::host().setMenuCheck(funcItem[7], g_fields.decimal);
				nplx::host().setMenuCheck(funcItem[8], g_fields.octal);
				nplx::host().setMenuCheck(funcItem[9], g_fields.name);
				updateCharacterInfo();
				break;
			case NPPN_BUFFERACTIVATED:
				updateCharacterInfo();
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// for the tests: the status bar text for a code point with the current fields, and the details block
NPLX_PLUGIN_EXPORT void nplxEmojiDescribe(uint32_t cp, bool details, std::string* out)
{
	*out = details ? buildCharacterDetails(cp, codePointToText(cp)) : formatCharacterCodes(cp);
}

NPLX_PLUGIN_ENTRY_POINTS("Emoji Description", funcItem, nbFunc, notify, message)
