/*
  GedcomLexer: GEDCOM lexer plugin for Notepad++
  Copyright (C) 2014-2022 Stanley Mitchell <http://www.genapps.net>

  This program is free software; you can redistribute it and/or
  modify it under the terms of the GNU General Public License
  as published by the Free Software Foundation; either version 2
  of the License, or (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.
*/
// GEDCOM Lexer 0.5.0 (https://sourceforge.net/projects/gedcomlexer/), ported to NotePadLX (Linux).
// NPLX: the lexer is upstream src/Lexer.cpp (upstream/, on NotePadLX's Lexilla); this file is the glue of
// PluginExports.cpp, LexerExports.cpp, NppNotifications.cpp and AboutDlg.cpp:
//  - GedcomLexer.xml is installed next to the .so and NotePadLX copies it to the plugins config folder on first use,
//    which is what upstream's configLoad() did by writing the embedded copy; the embedded copy is still written by
//    setInfo when that file is missing (a read-only install).
//  - NPPN_SHUTDOWN copies GedcomLexer.xml to GedcomLexer.last (upstream configSave); the upgrade merge of the
//    .last file was disabled upstream (#if 0), so it is not ported, and neither is LexerConfig/tinyxml that only it
//    used.
//  - the About dialog is a Qt dialog with upstream's texts; the version comes from this file (there is no Win32
//    VERSIONINFO resource), and the links open in the desktop's browser/mail client when clicked.
//  - GetLexerStatusText (deprecated since Notepad++ 8.4) is not exported: NotePadLX does not ask for it.

#include <cstring>

#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "NplxPluginKit.h"
#include "Lexer.h"
#include "Lexilla.h"

namespace GedcomLexer
{
	Lexilla::LexerFactoryFunction GetLexerFactoryByIndex(int index);
}

namespace
{
	using nplx::host;

	const char* const pluginName = "GedcomLexer";
	const char* const pluginVersion = "0.5.0.170";

	// upstream NppNotifications.cpp xmlContent
	const char* const xmlContent =
		"<NotepadPlus version=\"2\"><Languages><Language name=\"GEDCOM\" ext=\"ged\" commentLine=\"\" commentStart=\"\" commentEnd=\"\">"
		"<Keywords name = \"0\"/><Keywords name =\"1\"/><Keywords name =\"2\"/><Keywords name =\"3\"/></Language></Languages>"
		"<LexerStyles><LexerType name =\"GEDCOM\" desc =\"GEDCOM\" ext =\"\" excluded =\"no\">"
		"<WordsStyle name =\"DEFAULT\" styleID =\"0\" fgColor =\"000000\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"0\" fontSize =\"\"/>"
		"<WordsStyle name =\"LEVEL\" styleID =\"1\" fgColor =\"008040\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"2\" fontSize =\"\"/>"
		"<WordsStyle name =\"TAG\" styleID =\"2\" fgColor =\"0000FF\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"1\" fontSize =\"\"/>"
		"<WordsStyle name =\"ID\" styleID =\"3\" fgColor =\"800000\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"0\" fontSize =\"\"/>"
		"<WordsStyle name =\"POINTER\" styleID =\"4\" fgColor =\"FF8000\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"4\" fontSize =\"\"/>"
		"<WordsStyle name =\"INVALID\" styleID =\"5\" fgColor =\"FF0000\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"0\" fontSize =\"\"/>"
		"<WordsStyle name =\"VALUE\" styleID =\"6\" fgColor =\"808080\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"0\" fontSize =\"\"/>"
		"<WordsStyle name =\"ESCAPE\" styleID =\"7\" fgColor =\"0080C1\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"0\" fontSize =\"\"/>"
		"<WordsStyle name =\"USER_TAG\" styleID =\"8\" fgColor =\"A800A8\" bgColor =\"FFFFFF\" fontName =\"\" fontStyle =\"1\" fontSize =\"\"/>"
		"</LexerType></LexerStyles></NotepadPlus>";

	QString activePluginConfig() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/GedcomLexer.xml"); }
	QString backupPluginConfig() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/GedcomLexer.last"); }

	// upstream configLoad
	void configLoad()
	{
		const QString path = activePluginConfig();
		if (QFile::exists(path))
			return;
		QDir().mkpath(QString::fromStdString(host().pluginsConfigDir()));
		QFile f(path);
		const qint64 length = static_cast<qint64>(std::strlen(xmlContent));
		if (!f.open(QIODevice::WriteOnly) || f.write(xmlContent, length) != length)
			nplx::messageBox("GedcomLexer Plugin",
				"GedcomLexer.xml is missing.\n\nRepair installation by copying GedcomLexer.xml from the plugin's folder to:\n\n\""
					+ path.toStdString() + "\"\n\nthen close and restart NotePadLX.", true);
	}

	// upstream configSave: GedcomLexer.last keeps the user's last customizations
	void configSave()
	{
		const QString backup = backupPluginConfig();
		QFile::remove(backup);
		QFile::copy(activePluginConfig(), backup);
	}

	// the LangType NotePadLX gave GEDCOM (upstream: the NPPM_GETLANGUAGENAME scan of the About dialog)
	int gedcomLangId()
	{
		for (int langId = L_EXTERNAL; langId < L_EXTERNAL + 30; ++langId)
		{
			char name[64] = {};
			host().npp(NPPM_GETLANGUAGENAME_UTF8, static_cast<WPARAM>(langId), reinterpret_cast<LPARAM>(name));
			if (std::strcmp(name, "GEDCOM") == 0)
				return langId;
		}
		return -1;
	}

	// upstream AboutDlg.cpp (IDD_DIALOG_ABOUT)
	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, (QStringLiteral("A GEDCOM lexer.\nlangID: ") + (gedcomLangId() < 0 ? QStringLiteral("--") : QString::number(gedcomLangId()))).toStdString(), static_cast<QWidget*>(host().data()._nppHandle));
	}

	FuncItem g_funcItems[1];
}

// ---- the plugin exports (upstream PluginExports.cpp)
extern "C" NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }

extern "C" NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	host().setInfo(data);
	configLoad();
}

extern "C" NPLX_PLUGIN_EXPORT const char* getName() { return pluginName; }

extern "C" NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* count)
{
	nplx::setItemName(g_funcItems[0], "&About...");
	g_funcItems[0]._pFunc = about;
	*count = 1;
	return g_funcItems;
}

extern "C" NPLX_PLUGIN_EXPORT void beNotified(SCNotification* notifyCode)
{
	if (notifyCode && notifyCode->nmhdr.code == NPPN_SHUTDOWN)
		configSave();
}

extern "C" NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }

// ---- the Lexilla exports (upstream LexerExports.cpp)
extern "C" {

NPLX_PLUGIN_EXPORT int LEXILLA_CALL GetLexerCount(void) { return 1; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL GetLexerName(unsigned int index, char* name, int buflength)
{
	if (!name || buflength <= 0)
		return;
	name[0] = '\0';
	if (index == 0)
	{
		std::strncpy(name, "GEDCOM", static_cast<size_t>(buflength) - 1);
		name[buflength - 1] = '\0';
	}
}

NPLX_PLUGIN_EXPORT Lexilla::LexerFactoryFunction LEXILLA_CALL GetLexerFactory(unsigned int index)
{
	return GedcomLexer::GetLexerFactoryByIndex(static_cast<int>(index));
}

NPLX_PLUGIN_EXPORT Scintilla::ILexer5* LEXILLA_CALL CreateLexer(const char* name)
{
	if (name && std::strcmp(name, "GEDCOM") == 0)
		if (Lexilla::LexerFactoryFunction lff = GedcomLexer::GetLexerFactoryByIndex(0))
			return lff();
	return nullptr;
}

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetNameSpace(void) { return ""; }

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetLibraryPropertyNames(void) { return ""; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL SetLibraryProperty(const char*, const char*) {}

} /* extern "C" */
