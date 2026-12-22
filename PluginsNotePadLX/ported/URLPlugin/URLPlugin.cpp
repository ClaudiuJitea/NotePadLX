// URL Encode/Decode plugin for Notepad++ by Rajendra Singh (https://github.com/SinghRajenM/nppURLPlugin) - GPL v2
//
// NPLX: nppURLPlugin 1.2.2, ported to NotePadLX (Linux) on the plugin kit. The encoder and decoder are upstream's
// (src/urlPlugin/URL.h), with two fixes: a URL with a query keeps its base once (upstream encoded the whole URL again
// after it), and bytes above 127 (UTF-8) are encoded as %XX (upstream wrote %FFFFFFXX). The settings are upstream's
// URLPlugin.ini keys, edited in a Qt dialog; the "context menu" setting, which upstream stores but never uses, is left
// out.

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	enum CallBackID { SHOW_SETTING = 0, ENCODE_URL, DECODE_URL, SEP_1, ABOUT, COUNT };
	FuncItem funcItems[COUNT];
	ShortcutKey keySettings{ true, true, true, 'S' };
	ShortcutKey keyEncode{ true, true, true, 'E' };
	ShortcutKey keyDecode{ true, true, true, 'D' };

	nplx::Settings& profile()
	{
		static nplx::Settings s("URLPlugin");
		return s;
	}

	struct EncodeInfo
	{
		bool bCopyInSameFile = false;
		bool bRetainLineFeed = false;
	};
	struct DecodeInfo
	{
		bool bCopyInSameFile = false;
		bool bBreakLine = false;
		std::string strLineBreakDelimiter;
	};

	EncodeInfo encodeInfo()
	{
		nplx::Settings& p = profile();
		p.load();
		return { p.get("ENCODE", "REPLACE_IN_SAME_FILE") == "1", p.get("ENCODE", "RETAIN_FEED") == "1" };
	}

	DecodeInfo decodeInfo()
	{
		nplx::Settings& p = profile();
		p.load();
		return { p.get("DECODE", "REPLACE_IN_SAME_FILE") == "1", p.get("DECODE", "BREAKLINES") == "1", p.get("DECODE", "LINE_BREAK_DELIMITER") };
	}

	// ---- upstream URL.h
	std::string encode(const std::string& aString, bool bRetainLineFeed)
	{
		std::string aEncodedString;
		std::string toEncode = aString;
		for (const std::string& h : { std::string("http://"), std::string("https://") })
		{
			if (aString.rfind(h, 0) == 0)
			{
				const auto posOfQMark = aString.find_first_of('?');
				if (posOfQMark != std::string::npos)
				{
					aEncodedString = aString.substr(0, posOfQMark + 1);
					toEncode = aString.substr(posOfQMark + 1); // NPLX: only the query
				}
				break;
			}
		}
		static const char allowedChars[] = { '-', '_', '.', '~', '&', '=', '+' };
		for (char aChar : toEncode)
		{
			const unsigned char u = static_cast<unsigned char>(aChar);
			// '\n', '\t', '\v', '\r', '\f' are dropped unless kept
			if (std::isspace(u) && aChar != ' ' && !bRetainLineFeed)
				continue;
			if (!std::isalnum(u) && std::none_of(std::begin(allowedChars), std::end(allowedChars), [aChar](char c) { return aChar == c; }))
			{
				char hex[4];
				std::snprintf(hex, sizeof hex, "%%%02X", u);
				aEncodedString += hex;
			}
			else
				aEncodedString += aChar;
		}
		return aEncodedString;
	}

	std::string decode(const std::string& encodedUrl)
	{
		const auto posOfQMark = encodedUrl.find_first_of('?');
		const bool baseUrlAvailable = posOfQMark != std::string::npos;
		std::string url = encodedUrl.substr(0, baseUrlAvailable ? posOfQMark + 1 : 0);
		std::string parameters;
		for (size_t pos = baseUrlAvailable ? posOfQMark + 1 : 0; pos < encodedUrl.size(); ++pos)
		{
			if (encodedUrl[pos] == '%')
			{
				if (pos + 2 >= encodedUrl.size())
				{
					parameters += encodedUrl.substr(pos); // NPLX: a trailing % is kept (upstream dropped the rest)
					break;
				}
				const std::string hex = encodedUrl.substr(pos + 1, 2);
				if (!std::isxdigit(static_cast<unsigned char>(hex[0])) || !std::isxdigit(static_cast<unsigned char>(hex[1])))
				{
					parameters += '%';
					continue;
				}
				parameters += static_cast<char>(std::stoi(hex, nullptr, 16));
				pos += 2;
			}
			else
				parameters += encodedUrl[pos];
		}
		return url + parameters;
	}

	std::vector<std::string> split(const std::string& s, const std::string& delim)
	{
		std::vector<std::string> out;
		size_t start = 0, p;
		while ((p = s.find(delim, start)) != std::string::npos)
		{
			out.push_back(s.substr(start, p - start));
			start = p + delim.size();
		}
		out.push_back(s.substr(start));
		return out;
	}

	// ---- upstream PluginHelper
	void showError(const std::string& title, const std::string& msg) { nplx::messageBox(title, msg); }

	void postOperation(const std::string& orgTxt, const std::string& converted, bool bCopyInSameFile, bool bEncode)
	{
		if (converted.empty())
		{
			showError("Internal Error", bEncode ? "Failed to encode URL in the selected text. Please try again."
												: "Failed to decode the URL in the selected text. Please try again.");
			return;
		}
		if (orgTxt == converted)
		{
			showError("Nothing to Convert", bEncode
				? "There is nothing to encode for selected URL text or selected text appears to be already encoded."
				: "There is nothing to decode from the selected URL text or selected text appears to be already decoded.");
			return;
		}
		const nplx::Host& h = nplx::host();
		if (!bCopyInSameFile)
			h.npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		h.sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(converted.c_str()));
	}

	std::string preOperation()
	{
		const std::string selected = nplx::host().selectedText();
		if (selected.empty())
			showError("Internal Error", "Failed to copy the selected text.\nPlease ensure that you've selected the required text and try again.");
		return selected;
	}

	void encodeURL()
	{
		const std::string selected = preOperation();
		if (selected.empty())
			return;
		const EncodeInfo info = encodeInfo();
		postOperation(selected, encode(selected, info.bRetainLineFeed), info.bCopyInSameFile, true);
	}

	void decodeURL()
	{
		const std::string selected = preOperation();
		if (selected.empty())
			return;
		const DecodeInfo info = decodeInfo();
		const std::string converted = decode(selected);
		std::string finalText = converted;
		if (info.bBreakLine && !info.strLineBreakDelimiter.empty())
		{
			const std::vector<std::string> lines = split(converted, info.strLineBreakDelimiter);
			finalText.clear();
			for (size_t i = 0; i < lines.size(); ++i)
				finalText += i + 1 < lines.size() ? lines[i] + "\r\n" + info.strLineBreakDelimiter : lines[i];
		}
		postOperation(selected, finalText, info.bCopyInSameFile, false);
	}

	void showSettingDlg()
	{
		EncodeInfo enc = encodeInfo();
		DecodeInfo dec = decodeInfo();
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("URLPluginSettings"));
		dlg.setWindowTitle(QStringLiteral("URL Plugin Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* sameFile = new QCheckBox(QStringLiteral("After conversion replace the encoded or decoded URL in same file?"), &dlg);
		sameFile->setObjectName(QStringLiteral("sameFile"));
		sameFile->setChecked(enc.bCopyInSameFile || dec.bCopyInSameFile);
		layout->addWidget(sameFile);
		auto* row = new QHBoxLayout;
		auto* decBox = new QGroupBox(QStringLiteral("Setting for URL Decoding:"), &dlg);
		auto* decLayout = new QGridLayout(decBox);
		auto* breakLines = new QCheckBox(QStringLiteral("Break into multiple lines?"), decBox);
		breakLines->setObjectName(QStringLiteral("breakLines"));
		breakLines->setChecked(dec.bBreakLine);
		auto* delimiter = new QLineEdit(QString::fromStdString(dec.strLineBreakDelimiter), decBox);
		delimiter->setObjectName(QStringLiteral("delimiter"));
		delimiter->setEnabled(dec.bBreakLine);
		QObject::connect(breakLines, &QCheckBox::toggled, delimiter, &QLineEdit::setEnabled);
		decLayout->addWidget(breakLines, 0, 0, 1, 2);
		decLayout->addWidget(new QLabel(QStringLiteral("Delimiter:"), decBox), 1, 0);
		decLayout->addWidget(delimiter, 1, 1);
		decLayout->setRowStretch(2, 1);
		auto* encBox = new QGroupBox(QStringLiteral("Setting for URL Encoding:"), &dlg);
		auto* encLayout = new QVBoxLayout(encBox);
		auto* retain = new QCheckBox(QStringLiteral("Retain line feed, but encoded? e.g. \\r, \\n, \\t, \\v, \\f etc."), encBox);
		retain->setObjectName(QStringLiteral("retainFeed"));
		retain->setChecked(enc.bRetainLineFeed);
		encLayout->addWidget(retain);
		encLayout->addStretch();
		row->addWidget(decBox);
		row->addWidget(encBox);
		layout->addLayout(row);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return;
		nplx::Settings& p = profile();
		p.set("ENCODE", "REPLACE_IN_SAME_FILE", sameFile->isChecked() ? "1" : "0");
		p.set("ENCODE", "RETAIN_FEED", retain->isChecked() ? "1" : "0");
		p.set("DECODE", "REPLACE_IN_SAME_FILE", sameFile->isChecked() ? "1" : "0");
		p.set("DECODE", "BREAKLINES", breakLines->isChecked() ? "1" : "0");
		p.set("DECODE", "LINE_BREAK_DELIMITER", delimiter->text().toStdString());
		p.save();
	}

	void showAboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Hopefully a decent URL Encoder and Decoder plug-in which helps to make developer's life easier by providing facility to encode/decode the URL within the editor.\nDeveloped by: Rajendra Singh [singh.rajen15@gmail.com]\nLicense: GPL");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItems[SHOW_SETTING], "URL Plugin &Settings");
			funcItems[SHOW_SETTING]._pFunc = showSettingDlg;
			funcItems[SHOW_SETTING]._pShKey = &keySettings;
			nplx::setItemName(funcItems[ENCODE_URL], "&Encode URL");
			funcItems[ENCODE_URL]._pFunc = encodeURL;
			funcItems[ENCODE_URL]._pShKey = &keyEncode;
			nplx::setItemName(funcItems[DECODE_URL], "&Decode URL");
			funcItems[DECODE_URL]._pFunc = decodeURL;
			funcItems[DECODE_URL]._pShKey = &keyDecode;
			nplx::setItemName(funcItems[ABOUT], "&About");
			funcItems[ABOUT]._pFunc = showAboutDlg;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("URL Plugin", funcItems, COUNT, notify, message)
