//this file is part of notepad++ plugin demo (https://github.com/npp-plugins/plugindemo)
//Copyright (C)2022 Don HO <don.h@free.fr>
//
//This program is free software; you can redistribute it and/or
//modify it under the terms of the GNU General Public License
//as published by the Free Software Foundation; either
//version 2 of the License, or (at your option) any later version.
//
// NPLX: ported to NotePadLX (Linux) on the plugin kit. The Win32 threads (Sleep loops) are QTimer steps, the
// dockable Go To Line dialog is a QWidget docked with NPPM_DMMREGASDCKDLG, the toolbar icons are image files.
// "Current Full Path" has no default shortcut: Alt+F is the File menu's mnemonic in NotePadLX (a shortcut on it would
// make both unusable).

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QRandomGenerator>
#include <QTimer>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <cctype>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	constexpr int nbFunc = 20;
	constexpr int DOCKABLE_DEMO_INDEX = 16;
	FuncItem funcItem[nbFunc];
	ShortcutKey closeTagKey = { false, true, false, 0x51 }; // Alt+Q
	bool doCloseTag = false;
	const char sectionName[] = "Insert Extension";
	const char keyName[] = "doCloseTag";

	nplx::Settings& settings()
	{
		static nplx::Settings s("pluginDemo");
		return s;
	}

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		std::string p = info.dli_fname;
		return p.substr(0, p.find_last_of('/'));
	}

	LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(msg, w, l); }

	void hello()
	{
		// Open a new document
		nplx::host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		// Say hello now
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("Hello, Notepad++!"));
	}

	// upstream threadZoomer: zoom out to -10, in to 20, four times, then back to the current level (30 ms steps)
	void helloFX()
	{
		hello();
		NppHandle view = nplx::host().currentView();
		const int currentZoomLevel = static_cast<int>(nplx::host().sciOn(view, SCI_GETZOOM));
		auto steps = std::make_shared<std::vector<int>>();
		int i = currentZoomLevel;
		for (int j = 0; j < 4; j++)
		{
			for (; i >= -10; i--)
				steps->push_back(i);
			for (; i <= 20; i++)
				steps->push_back(i);
		}
		for (; i >= currentZoomLevel; i--)
			steps->push_back(i);
		auto* timer = new QTimer(qApp);
		auto index = std::make_shared<size_t>(0);
		QObject::connect(timer, &QTimer::timeout, timer, [timer, steps, index, view]() {
			if (*index >= steps->size())
			{
				timer->deleteLater();
				return;
			}
			nplx::host().sciOn(view, SCI_SETZOOM, static_cast<WPARAM>((*steps)[(*index)++]));
		});
		timer->start(30);
	}

	// upstream threadTextPlayer: the text typed in a new document, one character every 30 to 280 ms
	void WhatIsNpp()
	{
		static const char text2display[] =
			"Notepad++ is a free (as in \"free speech\" and also as in \"free beer\") source code editor and Notepad replacement that supports several languages.\n"
			"NotePadLX is its port to Linux, and its use is governed by GPL License.\n"
			"\n"
			"Based on a powerful editing component Scintilla, Notepad++ is written in C++ and uses pure Win32 API and STL which ensures a higher execution speed and smaller program size.\n"
			"By optimizing as many routines as possible without losing user friendliness, Notepad++ is trying to reduce the world carbon dioxide emissions. When using less CPU power, the PC can throttle down and reduce power consumption, resulting in a greener environment.";
		nplx::host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		NppHandle view = nplx::host().currentView();
		auto index = std::make_shared<size_t>(0);
		auto step = std::make_shared<std::function<void()>>();
		*step = [view, index, step]() {
			if (*index >= sizeof(text2display) - 1)
			{
				*step = nullptr;
				return;
			}
			const char charToShow[2] = { text2display[(*index)++], '\0' };
			nplx::host().sciOn(view, SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>(charToShow));
			nplx::host().sciOn(view, SCI_GOTOPOS, static_cast<WPARAM>(nplx::host().sciOn(view, SCI_GETLENGTH)));
			QTimer::singleShot(30 + QRandomGenerator::global()->bounded(250), qApp, [step]() { if (*step) (*step)(); });
		};
		(*step)();
	}


	void insertCurrentPath(int which)
	{
		int msg = NPPM_GETFULLCURRENTPATH_UTF8;
		if (which == FILE_NAME)
			msg = NPPM_GETFILENAME_UTF8;
		else if (which == CURRENT_DIRECTORY)
			msg = NPPM_GETCURRENTDIRECTORY_UTF8;
		char path[4096] = {};
		nplx::host().npp(msg, sizeof(path), reinterpret_cast<LPARAM>(path));
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(path));
	}
	void insertCurrentFullPath() { insertCurrentPath(FULL_CURRENT_PATH); }
	void insertCurrentFileName() { insertCurrentPath(FILE_NAME); }
	void insertCurrentDirectory() { insertCurrentPath(CURRENT_DIRECTORY); }

	// upstream: "<time without seconds> <date>" in the user's locale, short or long date
	void insertDateTime(bool shortDate)
	{
		const QLocale locale = QLocale::system();
		const QDateTime now = QDateTime::currentDateTime();
		const QString dateTime = locale.toString(now.time(), QLocale::ShortFormat) + QLatin1Char(' ')
			+ locale.toString(now.date(), shortDate ? QLocale::ShortFormat : QLocale::LongFormat);
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(dateTime.toUtf8().constData()));
	}
	void insertShortDateTime() { insertDateTime(true); }
	void insertLongDateTime() { insertDateTime(false); }

	void insertHtmlCloseTag()
	{
		doCloseTag = !doCloseTag;
		nplx::host().setMenuCheck(funcItem[9], doCloseTag);
		settings().set(sectionName, keyName, doCloseTag ? "1" : "0");
		settings().save();
	}

	void getFileNamesDemo()
	{
		const nplx::Host& h = nplx::host();
		const int nbMainViewFile = static_cast<int>(h.npp(NPPM_GETNBOPENFILES, 0, PRIMARY_VIEW));
		const int nbSubViewFile = static_cast<int>(h.npp(NPPM_GETNBOPENFILES, 0, SECOND_VIEW));
		nplx::messageBox("nb opened files", std::to_string(nbMainViewFile + nbSubViewFile));
		std::vector<std::string> fileNames;
		for (int i = 0; i < nbMainViewFile; ++i)
			fileNames.push_back(h.pathOfBuffer(static_cast<UINT_PTR>(h.npp(NPPM_GETBUFFERIDFROMPOS, i, MAIN_VIEW))));
		for (int j = 0; j < nbSubViewFile; ++j)
			fileNames.push_back(h.pathOfBuffer(static_cast<UINT_PTR>(h.npp(NPPM_GETBUFFERIDFROMPOS, j, SUB_VIEW))));
		for (const std::string& f : fileNames)
			nplx::messageBox("", f);
	}

	void getSessionFileNamesDemo()
	{
		const std::wstring sessionFullPath = nplx::widen(QDir::homePath().toStdString() + "/test.session");
		const int nbFile = static_cast<int>(nplx::host().npp(NPPM_GETNBSESSIONFILES, 0, reinterpret_cast<LPARAM>(sessionFullPath.c_str())));
		if (!nbFile)
		{
			nplx::messageBox("Error :", "Please save a session as ~/test.session (File > Save Session...) "
				"or modify \"sessionFullPath\" in NppPluginDemo.cpp, in order to point to a valid session file", true);
			return;
		}
		nplx::messageBox("nb session files", std::to_string(nbFile));
		std::vector<std::wstring> buffers(static_cast<size_t>(nbFile), std::wstring(4096, L'\0'));
		std::vector<wchar_t*> fileNames;
		for (auto& b : buffers)
			fileNames.push_back(b.data());
		if (nplx::host().npp(NPPM_GETSESSIONFILES, reinterpret_cast<WPARAM>(fileNames.data()), reinterpret_cast<LPARAM>(sessionFullPath.c_str())))
		{
			for (wchar_t* f : fileNames)
				nplx::messageBox("session file name :", nplx::narrow(f));
		}
	}

	void saveCurrentSessionDemo()
	{
		const wchar_t* sessionPath = reinterpret_cast<const wchar_t*>(nplx::host().npp(NPPM_SAVECURRENTSESSION, 0, 0));
		if (sessionPath)
			nplx::messageBox("Saved Session File :", nplx::narrow(sessionPath));
	}

	void getCommandShortcutDemo()
	{
		ShortcutKey sk{};
		// Get the shortcut of "Current Full Path"
		nplx::host().npp(NPPM_GETSHORTCUTBYCMDID, funcItem[4]._cmdID, reinterpret_cast<LPARAM>(&sk));
		std::string msg = "KEY: ";
		msg += sk._key ? std::string(1, static_cast<char>(sk._key)) : std::string("(none)");
		msg += " Ctrl: ";
		msg += sk._isCtrl ? "Yes" : "No";
		msg += " Alt: ";
		msg += sk._isAlt ? "Yes" : "No";
		msg += " Shift: ";
		msg += sk._isShift ? "Yes" : "No";
		nplx::messageBox("Shortcut", msg);
	}

	// Dockable Dialog Demo: the "Go To Line #" panel (upstream GoToLineDlg)
	class GoToLinePanel : public QWidget
	{
	public:
		GoToLinePanel()
		{
			setObjectName(QStringLiteral("PluginDemoGoToLine"));
			auto* row = new QHBoxLayout;
			row->addWidget(new QLabel(QStringLiteral("Go to line :")));
			_edit = new QLineEdit;
			_edit->setValidator(new QIntValidator(1, 2000000000, _edit));
			_edit->setMaximumWidth(90);
			row->addWidget(_edit);
			auto* go = new QPushButton(QStringLiteral("&Go"));
			go->setDefault(true);
			row->addWidget(go);
			row->addStretch(1);
			auto* layout = new QVBoxLayout(this);
			layout->addLayout(row);
			layout->addStretch(1);
			connect(go, &QPushButton::clicked, this, [this]() { goTo(); });
			connect(_edit, &QLineEdit::returnPressed, this, [this]() { goTo(); });
		}

	private:
		void goTo()
		{
			bool ok = false;
			const int line = _edit->text().toInt(&ok);
			if (!ok || line < 1)
				return;
			sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(line - 1));
			sci(SCI_GOTOLINE, static_cast<WPARAM>(line - 1));
		}
		QLineEdit* _edit = nullptr;
	};

	GoToLinePanel* goToLine = nullptr;

	void DockableDlgDemo()
	{
		if (!goToLine)
		{
			goToLine = new GoToLinePanel;
			DockedWidgetData data;
			data.hClient = goToLine;
			data.pszName = "Go To Line #";
			data.dlgID = DOCKABLE_DEMO_INDEX;
			data.uMask = DWS_DF_CONT_RIGHT;
			data.pszModuleName = "NppPluginDemo.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(goToLine));
	}

	void goToPluginCommunicationGuide() { nplx::openUrl("https://npp-user-manual.org/docs/plugin-communication/"); }
	void goToPluginDemoRepo() { nplx::openUrl("https://github.com/npp-plugins/plugindemo"); }

	void setCommand(int index, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* sk = nullptr)
	{
		nplx::setItemName(funcItem[index], name);
		funcItem[index]._pFunc = fn;
		funcItem[index]._pShKey = sk;
	}

	// upstream SCN_CHARADDED: after '>' in HTML / XML / PHP, the closing tag of the element just opened
	void closeTag(SCNotification* n)
	{
		int docType = 0;
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&docType));
		const bool isDocTypeHTML = (docType == L_HTML || docType == L_XML || docType == L_PHP);
		if (!doCloseTag || !isDocTypeHTML || n->ch != '>')
			return;
		NppHandle view = n->nmhdr.hwndFrom;
		const nplx::Host& h = nplx::host();
		char buf[512];
		const Sci_Position currentPos = h.sciOn(view, SCI_GETCURRENTPOS);
		const Sci_Position beginPos = currentPos - static_cast<Sci_Position>(sizeof(buf) - 1);
		const Sci_Position startPos = (beginPos > 0) ? beginPos : 0;
		const Sci_Position size = currentPos - startPos;
		char insertString[516] = "</";
		if (size < 3)
			return;
		Sci_TextRangeFull tr = { { startPos, currentPos }, buf };
		h.sciOn(view, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
		if (buf[size - 2] == '/')
			return;
		const char* pBegin = &buf[0];
		const char* pCur = &buf[size - 2];
		int insertStringSize = 2;
		for (; pCur > pBegin && *pCur != '<' && *pCur != '>';)
			pCur--;
		if (*pCur == '<')
		{
			pCur++;
			while (*pCur && (std::strchr(":_-.", *pCur) || std::isalnum(static_cast<unsigned char>(*pCur))))
				insertString[insertStringSize++] = *pCur++;
		}
		insertString[insertStringSize++] = '>';
		insertString[insertStringSize] = '\0';
		if (insertStringSize > 3)
		{
			h.sciOn(view, SCI_BEGINUNDOACTION);
			h.sciOn(view, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(insertString));
			h.sciOn(view, SCI_SETSEL, static_cast<WPARAM>(currentPos), currentPos);
			h.sciOn(view, SCI_ENDUNDOACTION);
		}
	}

	struct Init
	{
		Init()
		{
			setCommand(0, "Hello Notepad++", hello);
			setCommand(1, "Hello (with FX)", helloFX);
			setCommand(2, "What is Notepad++?", WhatIsNpp);
			// 3: separator
			setCommand(4, "Current Full Path", insertCurrentFullPath);
			setCommand(5, "Current File Name", insertCurrentFileName);
			setCommand(6, "Current Directory", insertCurrentDirectory);
			setCommand(7, "Date & Time - short format", insertShortDateTime);
			setCommand(8, "Date & Time - long format", insertLongDateTime);
			setCommand(9, "Close HTML/XML tag automatically", insertHtmlCloseTag, &closeTagKey);
			// 10: separator
			setCommand(11, "Get File Names Demo", getFileNamesDemo);
			setCommand(12, "Get Session File Names Demo", getSessionFileNamesDemo);
			setCommand(13, "Save Current Session Demo", saveCurrentSessionDemo);
			setCommand(14, "Get Command Shortcut Demo", getCommandShortcutDemo);
			// 15: separator
			setCommand(DOCKABLE_DEMO_INDEX, "Dockable Dialog Demo", DockableDlgDemo);
			// 17: separator
			setCommand(18, "Plugin Communication Guide", goToPluginCommunicationGuide);
			setCommand(19, "Get Plugin Demo Source Code", goToPluginDemoRepo);
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_TBMODIFICATION:
			{
				static const std::string icon = pluginDir() + "/smiley.png";
				static const std::string iconDark = pluginDir() + "/smiley-dark.png";
				toolbarIconsWithDarkMode tbIcons{ nullptr, icon.c_str(), iconDark.c_str() };
				nplx::host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, funcItem[1]._cmdID, reinterpret_cast<LPARAM>(&tbIcons));
				break;
			}
			case NPPN_READY:
				doCloseTag = settings().getInt(sectionName, keyName, 0) != 0;
				nplx::host().setMenuCheck(funcItem[9], doCloseTag);
				break;
			case NPPN_SHUTDOWN:
				goToLine = nullptr; // NotePadLX owns the docked widget
				break;
			case SCN_CHARADDED:
				closeTag(n);
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Notepad++ Plugin Demo", funcItem, nbFunc, notify, message)
