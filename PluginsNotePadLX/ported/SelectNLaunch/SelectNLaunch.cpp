//this file is part of Select 'N' Launch (https://github.com/npp-plugins/selectnlaunch)
//Copyright (C)2010 Don HO <don.h@free.fr>
//
//This program is free software; you can redistribute it and/or
//modify it under the terms of the GNU General Public License
//as published by the Free Software Foundation; either
//version 2 of the License, or (at your option) any later version.
//
// NPLX: ported to NotePadLX (Linux). The selection is written to <temp dir>/<timestamp>.<ext> and opened with the
// program the desktop associates with the extension (QDesktopServices; upstream ShellExecute "open"). The commands are
// read from <plugins config>/SelectNLaunch.ini in the file's order, as upstream; base 64 is decoded with QByteArray.

#include <QByteArray>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTextStream>
#include <QUrl>

#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	const char confContent[] =
		"; Select 'N' Launch plugin allows you to convert the selected text to whatever you want, launch it on the fly\n"
		"; You should define the document type (by extension) you want to launch and voila.\n"
		";\n"
		"; What Select 'N' Launch plugin does is writing the selected text into a temporary file with the extension you defined,\n"
		"; then open it with the program associated with that extension.\n"
		";\n"
		"; Example: if you need to check a certificate in a XAdES signature document,\n"
		"; or a PDF document encoded in base 64 in your text file, you just need to define your command name, the extension (crt or pdf in our context),\n"
		"; and buildin convertion function (optional, \"b64decode\" is needed for launching a PDF document if your pdf is encoded in base64).\n"
		";\n"
		"; built-in convertion function :\n"
		"; 1. b64decode\n"
		"\n"
		"[Selection to PDF]\n"
		"ext=pdf\n"
		"\n"
		"[Base64 to PDF]\n"
		"ext=pdf\n"
		"convertFunc=b64decode\n"
		"\n"
		"[Selection to Certificate]\n"
		"ext=crt\n"
		"\n"
		"[Selection to CRL]\n"
		"ext=crl\n"
		"\n";

	constexpr int maxNbCmd = 20;
	constexpr int NB_BASE_CMD = 2; // "Edit User Commands" & "About"
	enum { NONE = -1, BASE64DECODE = 0 };

	struct CmdParam
	{
		std::string _cmdName;
		std::string _ext;
		int _convertFuncType = NONE;
	};
	std::vector<CmdParam> cmdParam;
	std::vector<FuncItem> funcItem;
	std::string confPath;

	// upstream getCmdsFromConf: every section with an "ext" is a command, in the order of the file
	std::vector<CmdParam> readCommands(const std::string& path)
	{
		std::vector<CmdParam> cmds;
		QFile f(QString::fromStdString(path));
		if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
			return cmds;
		QTextStream in(&f);
		CmdParam current;
		bool inSection = false;
		auto flush = [&]() {
			if (inSection && !current._ext.empty() && static_cast<int>(cmds.size()) < maxNbCmd)
				cmds.push_back(current);
		};
		while (!in.atEnd())
		{
			const QString line = in.readLine().trimmed();
			if (line.isEmpty() || line.startsWith(QLatin1Char(';')) || line.startsWith(QLatin1Char('#')))
				continue;
			if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
			{
				flush();
				current = CmdParam();
				current._cmdName = line.mid(1, line.size() - 2).trimmed().toStdString();
				inSection = true;
				continue;
			}
			const int eq = line.indexOf(QLatin1Char('='));
			if (eq < 0 || !inSection)
				continue;
			const QString key = line.left(eq).trimmed();
			const QString value = line.mid(eq + 1).trimmed();
			if (key.compare(QStringLiteral("ext"), Qt::CaseInsensitive) == 0)
				current._ext = value.toStdString();
			else if (key.compare(QStringLiteral("convertFunc"), Qt::CaseInsensitive) == 0 && value == QStringLiteral("b64decode"))
				current._convertFuncType = BASE64DECODE;
		}
		flush();
		return cmds;
	}

	bool b64decode(std::string& text)
	{
		QByteArray base64;
		for (char c : text)
			if (c != '\n' && c != '\r')
				base64 += c;
		if (base64.isEmpty() || base64.size() % 4 != 0)
		{
			nplx::messageBox("Base64", "Length of selected text (not including EOL) to be decoded is invalid.\nIt should be mod 4.");
			return false;
		}
		const QByteArray::FromBase64Result r = QByteArray::fromBase64Encoding(base64, QByteArray::AbortOnBase64DecodingErrors);
		if (!r)
		{
			nplx::messageBox("Base64", "Problem!");
			return false;
		}
		text.assign(r.decoded.constData(), static_cast<size_t>(r.decoded.size()));
		return true;
	}

	void selectNlaunch(int index)
	{
		if (index < 0 || index >= static_cast<int>(cmdParam.size()) || cmdParam[index]._ext.empty())
			return;
		std::string text = nplx::host().selectedText();
		if (text.empty())
			return;
		if (cmdParam[index]._convertFuncType == BASE64DECODE && !b64decode(text))
			return;
		const QString fileName = QDir::tempPath() + QLatin1Char('/')
			+ QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddHHmmss")) + QLatin1Char('.')
			+ QString::fromStdString(cmdParam[index]._ext);
		QFile f(fileName);
		if (!f.open(QIODevice::WriteOnly))
			return;
		f.write(text.data(), static_cast<qint64>(text.size()));
		f.close();
		QDesktopServices::openUrl(QUrl::fromLocalFile(fileName));
	}

	template <int N> void launch() { selectNlaunch(N); }
	const PFUNCPLUGINCMD launchers[maxNbCmd] = { launch<0>, launch<1>, launch<2>, launch<3>, launch<4>, launch<5>,
		launch<6>, launch<7>, launch<8>, launch<9>, launch<10>, launch<11>, launch<12>, launch<13>, launch<14>,
		launch<15>, launch<16>, launch<17>, launch<18>, launch<19> };

	void editCommands()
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
		nplx::showAbout(NPLX_PORT_INFO, "Licence : GPL\nSelect 'N' Launch plugin allows you to convert the selected text to whatever you want, launch it on the fly. You only need to define the document type (by extension) you want to launch, and voila.");
	}

	void addItem(const std::string& name, PFUNCPLUGINCMD fn)
	{
		FuncItem item{};
		nplx::setItemName(item, name.c_str());
		item._pFunc = fn;
		funcItem.push_back(item);
	}
}

NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	nplx::host().setInfo(data);
	std::string dir = nplx::host().pluginsConfigDir();
	if (dir.empty())
		dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation).toStdString();
	QDir().mkpath(QString::fromStdString(dir));
	confPath = dir + "/SelectNLaunch.ini";
	if (!QFile::exists(QString::fromStdString(confPath)))
	{
		QFile f(QString::fromStdString(confPath));
		if (f.open(QIODevice::WriteOnly))
			f.write(confContent);
		else
			nplx::messageBox("Not present", confPath + " is absent, and this file cannot be created.");
	}
	cmdParam = readCommands(confPath);
}
NPLX_PLUGIN_EXPORT const char* getName() { return "Select 'N' Launch"; }
NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	funcItem.clear();
	for (size_t i = 0; i < cmdParam.size(); ++i)
		addItem(cmdParam[i]._cmdName, launchers[i]);
	if (!cmdParam.empty())
		funcItem.push_back(FuncItem{}); // separator
	addItem("Edit User Commands", editCommands);
	addItem("About", about);
	*nb = static_cast<int>(funcItem.size());
	return funcItem.data();
}
NPLX_PLUGIN_EXPORT void beNotified(SCNotification*) {}
NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }
