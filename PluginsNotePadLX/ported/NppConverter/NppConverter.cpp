// This file is part of Notepad++ project
// Copyright (C)2022 Don HO <don.h@free.fr>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.
//
// NPLX: Npp Converter (https://github.com/npp-plugins/converter) PluginDefinition.cpp and conversionPanel.cpp,
// ported to NotePadLX (Linux) on the plugin kit; the conversion panel is a Qt widget. The ASCII field of the panel
// inserts and copies its character as UTF-8 (upstream: the raw byte, which is not valid UTF-8 above 127).

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpressionValidator>

#include <cstdio>
#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	const char VERSION_VALUE[] = "4.7";
	constexpr int nbFunc = 7;
	constexpr int CONVERSIONPANEL_INDEX = 3;
	FuncItem funcItem[nbFunc];

	struct Param
	{
		bool _isMaj = true;
		bool _insertSpace = false;
		size_t _nbCharPerLine = 0;
	} param;
	std::string confPath;

	const char confContent[] =
		"; This section contains the parameters for command ASCII -> Hex\n"
		"; If you modify directly this file, please restart your NotePadLX to take effect.\n"
		"; * insertSpace: this parameter allows you to insert a white space between the generated hex codes. Set the value to 1 to enable it, 0 otherwise.\n"
		"; * uppercase: this parameter allows you to make a-f in UPPERCASE (ie. A-F). Set the value to 1 to enable it , 0 otherwise.\n"
		"; * nbCharPerLine: this parameter allows you to break line. The value you set is the number of ascii character per line. Set the value from 0 to whatever you want.\n"
		"[ascii2Hex]\n"
		"insertSpace=0\n"
		"uppercase=1\n"
		"nbCharPerLine=16\n"
		"\n";

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }

	void loadConfFile()
	{
		nplx::Settings conf("converter");
		confPath = conf.path();
		if (!QFile::exists(QString::fromStdString(confPath)))
		{
			QFile f(QString::fromStdString(confPath));
			if (f.open(QIODevice::WriteOnly))
				f.write(confContent);
		}
		conf.load();
		param._insertSpace = conf.getInt("ascii2Hex", "insertSpace", 0) != 0;
		param._isMaj = conf.getInt("ascii2Hex", "uppercase", 0) != 0;
		param._nbCharPerLine = static_cast<size_t>(std::max(0, conf.getInt("ascii2Hex", "nbCharPerLine", 0)));
	}

	// upstream SelectedString: the selected bytes
	struct SelectedString
	{
		SelectedString()
		{
			size_t start = static_cast<size_t>(sci(SCI_GETSELECTIONSTART));
			size_t end = static_cast<size_t>(sci(SCI_GETSELECTIONEND));
			if (end < start)
				std::swap(start, end);
			_selStartPos = start;
			_selEndPos = end;
			if (end > start)
				_str = nplx::host().textRange(static_cast<Sci_Position>(start), static_cast<Sci_Position>(end));
		}
		size_t length() const { return _str.empty() ? 0 : _selEndPos - _selStartPos; }
		std::string _str;
		size_t _selStartPos = 0, _selEndPos = 0;
	};

	enum hexStat { st_init, st_c, st_cc };

	int getTrueHexValue(char c)
	{
		if (c >= '0' && c <= '9')
			return c - '0';
		if (c >= 'a' && c <= 'f')
			return c - 'a' + 10;
		if (c >= 'A' && c <= 'F')
			return c - 'A' + 10;
		return -1;
	}

	// upstream HexString::toAscii: "41 42 43", "414243" or lines of them; false if not hex
	bool toAscii(SelectedString& s)
	{
		std::string& str = s._str;
		const size_t l = s.length();
		bool hasWs = false;
		if (!l || l < 2)
			return false;
		if (l >= 5) // 5: "00 00" or "00000"
			hasWs = str[2] == ' ';
		hexStat stat = st_init;
		size_t j = 0;
		for (size_t i = 0; i < str.size(); i++)
		{
			const char c = str[i];
			if (c == ' ')
			{
				if (!hasWs || stat != st_cc)
					return false;
				stat = st_init;
			}
			else if (c == '\n' || c == '\r')
			{
				if (stat != st_cc && stat != st_init)
					return false;
				stat = st_init;
			}
			else if (getTrueHexValue(c) != -1)
			{
				if (stat == st_cc)
				{
					if (hasWs)
						return false;
					stat = st_c;
				}
				else if (stat == st_c)
				{
					str[j++] = static_cast<char>(getTrueHexValue(str[i - 1]) * 16 + getTrueHexValue(c));
					stat = st_cc;
				}
				else
					stat = st_c;
			}
			else
				return false;
		}
		if (stat == st_c)
			return false;
		str.resize(j);
		s._selEndPos = s._selStartPos + j;
		return true;
	}

	void ascii2hex(bool insertSpace, bool isMaj, size_t nbCharPerLine)
	{
		SelectedString selText;
		const size_t textLen = selText.length();
		if (!textLen)
			return;
		const int eolMode = static_cast<int>(sci(SCI_GETEOLMODE));
		std::string dest;
		dest.reserve(textLen * 4);
		char buf[4];
		for (size_t i = 0, k = 1; i < textLen; i++)
		{
			bool isEOL = false;
			if (nbCharPerLine)
			{
				if (k >= nbCharPerLine)
				{
					isEOL = true;
					k = 1;
				}
				else
					k++;
			}
			const unsigned char val = static_cast<unsigned char>(selText._str[i]);
			if (!insertSpace || isEOL)
				std::snprintf(buf, sizeof(buf), isMaj ? "%02X" : "%02x", val);
			else
				std::snprintf(buf, sizeof(buf), isMaj ? "%02X " : "%02x ", val);
			dest += buf;
			if (isEOL)
				dest += eolMode == SC_EOL_CRLF ? "\r\n" : eolMode == SC_EOL_CR ? "\r" : "\n";
		}
		const size_t start = selText._selStartPos;
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(""));
		sci(SCI_ADDTEXT, dest.size(), reinterpret_cast<LPARAM>(dest.data()));
		sci(SCI_SETSEL, start, static_cast<LPARAM>(start + dest.size()));
	}

	void ascii2Hex() { ascii2hex(param._insertSpace, param._isMaj, param._nbCharPerLine); }

	void hex2Ascii()
	{
		SelectedString transformer;
		if (!transformer.length())
			return;
		if (toAscii(transformer))
		{
			const size_t start = transformer._selStartPos;
			const size_t len = transformer.length();
			sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(""));
			sci(SCI_ADDTEXT, len, reinterpret_cast<LPARAM>(transformer._str.data()));
			sci(SCI_SETSEL, start, static_cast<LPARAM>(start + len));
		}
		else
			nplx::messageBox("Converter plugin", "Hex format is not conformed");
	}

	// ---- the conversion panel (upstream ConversionPanel)
	const char* getAsciiInfo(unsigned value)
	{
		static const char* names[] = { "NULL", "SOH", "STX", "ETX", "EOT", "ENQ", "ACK", "BEL", "BS", "TAB", "LF", "VT", "FF", "CR",
			"SO", "SI", "DLE", "DC1", "DC2", "DC3", "DC4", "NAK", "SYN", "ETB", "CAN", "EM", "SUB", "ESC", "FS", "GS", "RS", "US", "Space" };
		if (value <= 32)
			return names[value];
		return value == 127 ? "DEL" : "";
	}

	class ConversionPanel : public QWidget
	{
	public:
		enum Field { ASCII, DEC, HEX, BIN, OCT, COUNT };

		ConversionPanel()
		{
			setObjectName(QStringLiteral("ConverterPanel"));
			setWindowTitle(QStringLiteral("Conversion"));
			auto* grid = new QGridLayout(this);
			const char* labels[COUNT] = { "ASCII:", "Decimal:", "Hexadecimal:", "Binary:", "Octal:" };
			const char* patterns[COUNT] = { ".?", "[0-9]*", "[0-9A-Fa-f]*", "[01]*", "[0-7]*" };
			for (int f = 0; f < COUNT; ++f)
			{
				auto* label = new QLabel(QString::fromLatin1(labels[f]), this);
				label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
				_edit[f] = new QLineEdit(this);
				_edit[f]->setObjectName(QString::fromLatin1(labels[f]).chopped(1));
				_edit[f]->setValidator(new QRegularExpressionValidator(QRegularExpression(QString::fromLatin1(patterns[f])), _edit[f]));
				grid->addWidget(label, f, 0);
				if (f == ASCII)
				{
					_edit[f]->setMaxLength(1);
					_edit[f]->setMaximumWidth(40);
					_info = new QLabel(this);
					auto* row = new QHBoxLayout;
					row->addWidget(_edit[f]);
					row->addWidget(_info, 1);
					grid->addLayout(row, f, 1);
				}
				else
					grid->addWidget(_edit[f], f, 1);
				auto* copy = new QPushButton(QStringLiteral("Copy"), this);
				auto* insert = new QPushButton(QStringLiteral("Insert"), this);
				grid->addWidget(copy, f, 2);
				grid->addWidget(insert, f, 3);
				connect(_edit[f], &QLineEdit::textEdited, this, [this, f] { setValueFrom(f); });
				connect(copy, &QPushButton::clicked, this, [this, f] { QApplication::clipboard()->setText(valueOf(f)); });
				connect(insert, &QPushButton::clicked, this, [this, f] {
					const std::string s = valueOf(f).toStdString();
					sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(s.c_str()));
				});
			}
			grid->setRowStretch(COUNT, 1);
		}

		QLineEdit* edit(Field f) const { return _edit[f]; }

	private:
		// the ASCII field: its character, from the decimal value (upstream getAsciiUcharFromDec), else as typed
		QString valueOf(int f) const
		{
			if (f != ASCII)
				return _edit[f]->text();
			bool ok = false;
			const unsigned v = _edit[DEC]->text().toUInt(&ok);
			return ok && v <= 255 ? QString(QChar(v)) : QString();
		}

		void setValueFrom(int id)
		{
			const QString text = _edit[id]->text();
			for (int f = 0; f < COUNT; ++f)
				if (f != id)
					_edit[f]->clear();
			if (id != ASCII)
				_info->clear();
			if (text.isEmpty())
				return;
			const int bases[COUNT] = { 0, 10, 16, 2, 8 };
			bool ok = true;
			const qulonglong v = id == ASCII ? text[0].unicode() : text.toULongLong(&ok, bases[id]);
			if (!ok)
				return;
			if (id != ASCII && v <= 255)
				_edit[ASCII]->setText(QString(QChar(static_cast<char16_t>(v))));
			_info->setText(v <= 255 ? QString::fromLatin1(getAsciiInfo(static_cast<unsigned>(v))) : QString());
			if (id != DEC)
				_edit[DEC]->setText(QString::number(v));
			if (id != HEX)
				_edit[HEX]->setText(QString::number(v, 16).toUpper());
			if (id != OCT)
				_edit[OCT]->setText(QString::number(v, 8));
			if (id != BIN)
				_edit[BIN]->setText(QString::number(v, 2));
		}

		QLineEdit* _edit[COUNT];
		QLabel* _info;
	};

	QPointer<ConversionPanel> g_panel;

	void conversionPanel()
	{
		if (!g_panel)
		{
			g_panel = new ConversionPanel;
			static DockedWidgetData data;
			data.hClient = g_panel;
			data.pszName = "Conversion";
			data.dlgID = CONVERSIONPANEL_INDEX;
			data.uMask = DWS_DF_FLOATING;
			data.pszModuleName = "NppConverter.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	}

	void editConf()
	{
		if (!QFile::exists(QString::fromStdString(confPath)))
		{
			nplx::messageBox("Configuration file is absent", confPath + " is not present.\nPlease create this file manually.");
			return;
		}
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(confPath.c_str()));
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "ASCII / HEX conversions and the Conversion Panel.\nLicense: GPL.");
	}

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD fn) {
				nplx::setItemName(funcItem[i], name);
				funcItem[i]._pFunc = fn;
			};
			set(0, "ASCII -> HEX", ascii2Hex);
			set(1, "HEX -> ASCII", hex2Ascii);
			set(CONVERSIONPANEL_INDEX, "Conversion Panel", conversionPanel);
			set(5, "Edit Configuration File", editConf);
			set(6, "About", about);
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_READY)
			loadConfFile();
		else if (n->nmhdr.code == NPPN_SHUTDOWN)
			g_panel = nullptr; // NotePadLX owns the panel
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Converter", funcItem, nbFunc, notify, message)

// for the tests: the panel, if made
NPLX_PLUGIN_EXPORT QWidget* nplxConverterPanel() { return g_panel; }
