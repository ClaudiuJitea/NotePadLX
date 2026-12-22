// NPLX: the conversions of the LuaScript port's GUI.h (upstream SciTE/GUIWin.cpp, Win32). GPL v2 or later.

#include "GUI.h"

#include <QString>

namespace GUI {

gui_string StringFromUTF8(const char *s) {
	return QString::fromUtf8(s ? s : "").toStdWString();
}

gui_string StringFromUTF8(const std::string &s) {
	return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())).toStdWString();
}

std::string UTF8FromString(const gui_string &s) {
	return QString::fromStdWString(s).toStdString();
}

// the lead bytes of the double-byte code pages (as Scintilla's DBCSIsLeadByte)
bool IsDBCSLeadByte(int codePage, char ch) {
	const unsigned char uch = static_cast<unsigned char>(ch);
	switch (codePage) {
		case 932: // Shift_jis
			return ((uch >= 0x81) && (uch <= 0x9F)) || ((uch >= 0xE0) && (uch <= 0xFC));
		case 936: // GBK
			return (uch >= 0x81) && (uch <= 0xFE);
		case 949: // Korean Wansung KS C-5601-1987
			return (uch >= 0x81) && (uch <= 0xFE);
		case 950: // Big5
			return (uch >= 0x81) && (uch <= 0xFE);
		case 1361: // Korean Johab KS C-5601-1992
			return ((uch >= 0x84) && (uch <= 0xD3)) || ((uch >= 0xD8) && (uch <= 0xDE)) || ((uch >= 0xE0) && (uch <= 0xF9));
	}
	return false;
}

}
