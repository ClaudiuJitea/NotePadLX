//this file is part of notepad++
//Copyright (C)2011 Austin Young <pattazl@gmail.com>
//
//This program is free software; you can redistribute it and/or
//modify it under the terms of the GNU General Public License
//as published by the Free Software Foundation; either
//version 2 of the License, or (at your option) any later version.
//
// NPLX: NewFileBrowser 0.1.5 (Newfile&Browser) PluginDefinition.cpp, NewFileBrowser.cpp, ConfigDialog.cpp and
// BrowserDlg.cpp, ported to NotePadLX (Linux) on the plugin kit. The templates (template<N>.dat in the plugin config
// folder, ^! marking the caret), the 2 to 20 "Create ... file" commands, NewfileBrowser.ini and the auto show on save
// are upstream's. Upstream's browser pane embeds Internet Explorer; here it is a docked Qt text browser (HTML and CSS,
// no scripts) with an "Open in system browser" button for the full page. A new file is a temporary file with the
// marker already taken out (upstream removed it after opening, with the undo history off), deleted on exit.

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QTemporaryFile>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	constexpr int TemplateMaxCount = 20;
	constexpr int TemplateMinCount = 2;
	constexpr int ExtraItems = 6; // Show in Browser, Only show Browser, separator, Option, Check for update, About
	const char sectionName[] = "Setting";

	const char* const LangTypeStr[] = { "TXT", "PHP", "C", "CPP", "CS", "OBJC", "JAVA", "RC", "HTML", "XML",
		"MAKEFILE", "PASCAL", "BATCH", "INI", "NFO", "USER", "ASP", "SQL", "VB", "JS(obsolete)", "CSS",
		"PERL", "PYTHON", "LUA", "TEX", "FORTRAN", "BASH", "FLASH", "NSIS", "TCL", "LISP",
		"SCHEME", "ASM", "DIFF", "PROPS", "PS", "RUBY", "SMALLTALK", "VHDL", "KIX", "AU3", "CAML",
		"ADA", "VERILOG", "MATLAB", "HASKELL", "INNO", "SEARCHRESULT", "CMAKE", "YAML",
		"COBOL", "GUI4CLI", "D", "POWERSHELL", "R", "JSP", "COFFEESCRIPT", "JSON", "JAVASCRIPT", "FORTRAN_77",
		"BAANC", "SREC", "IHEX", "TEHEX", "SWIFT",
		"ASN1", "AVS", "BLITZBASIC", "PUREBASIC", "FREEBASIC",
		"CSOUND", "ERLANG", "ESCRIPT", "FORTH", "LATEX",
		"MMIXAL", "NIMROD", "NNCRONTAB", "OSCRIPT", "REBOL",
		"REGISTRY", "RUST", "SPICE", "TXT2TAGS", "VISUALPROLOG" };
	constexpr int LangTypeCount = static_cast<int>(sizeof(LangTypeStr) / sizeof(LangTypeStr[0]));

	const char HTMLDefault[] = "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.01 Transitional//EN\" \"http://www.w3.org/TR/html4/loose.dtd\">\n<html>\n <head>\n  <title> New Document </title>\n  <meta name=\"Generator\" content=\"NPP-Plugin\">\n  <meta name=\"Author\" content=\"\">\n  <meta name=\"Keywords\" content=\"\">\n  <meta name=\"Description\" content=\"\">\n  <meta charset=\"utf-8\"/>\n </head>\n <body>\n  <script type=\"text/javascript\">\n    ^!\n  </script>\n </body>\n</html>";
	const char JAVADefault[] = "class ^! \n{\n\tpublic static void main(String[] args) \n\t{\n\t\tSystem.out.println(\"Hello World!\");\n\t}\n}\n";

	struct FileInfo
	{
		int FileType = 0;
		std::string FileName;
	};

	FuncItem funcItem[TemplateMaxCount + ExtraItems];
	int ID_CountNum = 0;
	int ID_ShowBrowser = 0;
	FileInfo NewFileType[TemplateMaxCount];
	int TemplateCount = TemplateMinCount; // the menu's, read once at start
	int TemplateCountSetting = TemplateMinCount; // the Option dialog's, used from the next start
	bool AutoShow = true;
	bool DoBrowser = false;
	std::vector<std::string> ArrTempfile;
	ShortcutKey keyNew1{ true, false, true, 'N' };
	ShortcutKey keyNew2{ true, true, true, 'N' };
	ShortcutKey keyBrowser{ true, false, false, 'E' };

	std::string configDir() { return nplx::host().pluginsConfigDir(); }
	std::string templatePath(int n) { return configDir() + "/template" + std::to_string(n) + ".dat"; }

	nplx::Settings& ini()
	{
		static nplx::Settings s("NewfileBrowser");
		return s;
	}

	void saveSettings()
	{
		nplx::Settings& s = ini();
		s.setInt(sectionName, "TemplateCount", TemplateCountSetting);
		for (int i = 0; i < std::max(TemplateCount, TemplateCountSetting); i++)
		{
			s.setInt(sectionName, "NewFile" + std::to_string(i + 1) + "Type", NewFileType[i].FileType);
			s.set(sectionName, "NewFile" + std::to_string(i + 1) + "Name", NewFileType[i].FileName);
		}
		s.setInt(sectionName, "AutoShow", AutoShow ? 1 : 0);
		s.save();
	}

	// ---- the browser pane (upstream CBrowserDlg)
	class BrowserPane : public QWidget
	{
	public:
		BrowserPane()
		{
			setObjectName(QStringLiteral("NewFileBrowserPane"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(2, 2, 2, 2);
			auto* bar = new QHBoxLayout;
			bar->addWidget(new QLabel(QStringLiteral("Address"), this));
			_address = new QLineEdit(this);
			_address->setObjectName(QStringLiteral("address"));
			bar->addWidget(_address, 1);
			auto* go = new QPushButton(QStringLiteral("&Go"), this);
			auto* clear = new QPushButton(QStringLiteral("Clear"), this);
			auto* external = new QPushButton(QStringLiteral("Open in system browser"), this);
			bar->addWidget(go);
			bar->addWidget(clear);
			bar->addWidget(external);
			layout->addLayout(bar);
			_view = new QTextBrowser(this);
			_view->setObjectName(QStringLiteral("view"));
			_view->setOpenLinks(true);
			_view->setOpenExternalLinks(true);
			layout->addWidget(_view, 1);
			connect(go, &QPushButton::clicked, this, [this] { gotoURL(_address->text()); });
			connect(_address, &QLineEdit::returnPressed, this, [this] { gotoURL(_address->text()); });
			connect(clear, &QPushButton::clicked, this, [this] { _address->clear(); });
			connect(external, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(urlOf(_address->text())); });
		}

		static QUrl urlOf(const QString& s)
		{
			return QFileInfo::exists(s) ? QUrl::fromLocalFile(s) : QUrl::fromUserInput(s);
		}

		void gotoURL(const QString& s)
		{
			_address->setText(s);
			const QUrl url = urlOf(s);
			if (url.isLocalFile())
			{
				_view->setSearchPaths({ QFileInfo(url.toLocalFile()).absolutePath() });
				_view->setSource(QUrl(), QTextDocument::UnknownResource); // reload even when the address is the same
				_view->setSource(url);
			}
			else
				QDesktopServices::openUrl(url); // a web page: the system browser
		}

		QString address() const { return _address->text(); }

	private:
		QLineEdit* _address;
		QTextBrowser* _view;
	};

	QPointer<BrowserPane> g_browser;

	void OnlyShowBrowser()
	{
		if (!g_browser)
		{
			g_browser = new BrowserPane;
			static DockedWidgetData data;
			data.hClient = g_browser;
			data.pszName = "Inner WebBrowser";
			data.dlgID = ID_ShowBrowser;
			data.uMask = DWS_DF_CONT_BOTTOM;
			data.pszModuleName = "NewFileBrowser.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_browser.data()));
	}

	void ShowBrowser()
	{
		OnlyShowBrowser();
		const std::string path = nplx::host().currentPath();
		if (!QFileInfo::exists(QString::fromStdString(path)))
			return;
		DoBrowser = true;
		nplx::host().npp(NPPM_SAVECURRENTFILE);
		g_browser->gotoURL(QString::fromStdString(path));
		DoBrowser = false;
	}

	std::string extensionOf(int langType)
	{
		std::string ext;
		for (const char* p = LangTypeStr[std::clamp(langType, 0, LangTypeCount - 1)]; *p && *p != '('; ++p)
			ext += static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
		return ext;
	}

	void CreateNewFile(int flag)
	{
		if (flag < 1 || flag > TemplateMaxCount)
			return;
		QFile tpl(QString::fromStdString(templatePath(flag)));
		if (!tpl.open(QIODevice::ReadOnly))
		{
			nplx::messageBox("No Template", "No template file, please set first in option!");
			return;
		}
		QByteArray content = tpl.readAll();
		const qsizetype caret = content.indexOf("^!");
		if (caret >= 0)
			content.remove(caret, 2);

		const int toSetLangType = NewFileType[flag - 1].FileType;
		const QString dir = QDir::tempPath() + QStringLiteral("/NPPPlugin");
		QDir().mkpath(dir);
		QTemporaryFile tmp(dir + QStringLiteral("/NFBXXXXXX.") + QString::fromStdString(extensionOf(toSetLangType)));
		tmp.setAutoRemove(false);
		if (!tmp.open() || tmp.write(content) != content.size())
		{
			nplx::messageBox("NewFileBrowser", "Create Temp file fail!");
			return;
		}
		const std::string path = QFileInfo(tmp.fileName()).absoluteFilePath().toStdString();
		tmp.close();
		ArrTempfile.push_back(path);
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
		nplx::host().npp(NPPM_SETCURRENTLANGTYPE, 0, toSetLangType);
		if (caret >= 0)
			nplx::host().sci(SCI_GOTOPOS, static_cast<WPARAM>(caret));
	}

	template <int N> void CreateNewFileN() { CreateNewFile(N); }
	template <int... I> constexpr std::array<PFUNCPLUGINCMD, sizeof...(I)> makeFuns(std::integer_sequence<int, I...>)
	{
		return { &CreateNewFileN<I + 1>... };
	}
	constexpr auto CreateNewFileFuns = makeFuns(std::make_integer_sequence<int, TemplateMaxCount>{});

	// ---- the Option dialog (upstream ConfigDialog)
	void SetConfig()
	{
		FileInfo temp[TemplateMaxCount];
		std::copy(std::begin(NewFileType), std::end(NewFileType), std::begin(temp));
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("NewFileBrowserOption"));
		dlg.setWindowTitle(QStringLiteral("Option"));
		auto* grid = new QGridLayout(&dlg);
		auto* count = new QComboBox(&dlg);
		count->setObjectName(QStringLiteral("count"));
		for (int i = TemplateMinCount; i <= TemplateMaxCount; i++)
			count->addItem(QString::number(i));
		count->setCurrentIndex(TemplateCountSetting - TemplateMinCount);
		auto* no = new QComboBox(&dlg);
		no->setObjectName(QStringLiteral("no"));
		auto* type = new QComboBox(&dlg);
		type->setObjectName(QStringLiteral("type"));
		for (const char* t : LangTypeStr)
			type->addItem(QString::fromLatin1(t));
		auto* name = new QLineEdit(&dlg);
		name->setObjectName(QStringLiteral("name"));
		auto* edit = new QPushButton(QStringLiteral("Edit Initial Text"), &dlg);
		edit->setObjectName(QStringLiteral("edit"));
		auto* autoShow = new QCheckBox(QStringLiteral("Auto show in browser when saved (HTML file)"), &dlg);
		autoShow->setChecked(AutoShow);
		grid->addWidget(new QLabel(QStringLiteral("Total Count:"), &dlg), 0, 0);
		grid->addWidget(count, 0, 1);
		grid->addWidget(new QLabel(QStringLiteral("New file No."), &dlg), 0, 2);
		grid->addWidget(no, 0, 3);
		grid->addWidget(new QLabel(QStringLiteral("File Type:"), &dlg), 1, 0);
		grid->addWidget(type, 1, 1);
		grid->addWidget(new QLabel(QStringLiteral("File Name:"), &dlg), 1, 2);
		grid->addWidget(name, 1, 3);
		grid->addWidget(edit, 2, 1);
		grid->addWidget(autoShow, 3, 0, 1, 4);
		auto* note = new QLabel(QStringLiteral("File name and type will be showed in menu.\nThe initial cursor position is defined by ^! text in the content.\n"
											   "Menu will be effective after re-run NotePadLX when increase total count."), &dlg);
		grid->addWidget(note, 4, 0, 1, 4);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
		grid->addWidget(buttons, 5, 0, 1, 4);

		int current = -1;
		auto store = [&] {
			if (current >= 0)
			{
				temp[current].FileType = type->currentIndex();
				temp[current].FileName = name->text().toStdString();
			}
		};
		auto fillNo = [&] {
			const QSignalBlocker b(no);
			no->clear();
			for (int i = 0; i < count->currentIndex() + TemplateMinCount; i++)
				no->addItem(QStringLiteral("File %1").arg(i + 1));
			no->setCurrentIndex(-1);
			current = -1;
		};
		QObject::connect(count, &QComboBox::currentIndexChanged, &dlg, [&] {
			store();
			fillNo();
		});
		QObject::connect(no, &QComboBox::currentIndexChanged, &dlg, [&](int i) {
			store();
			current = i;
			if (i >= 0)
			{
				type->setCurrentIndex(temp[i].FileType);
				name->setText(QString::fromStdString(temp[i].FileName));
			}
		});
		QObject::connect(edit, &QPushButton::clicked, &dlg, [&] {
			if (type->currentIndex() < 0 || no->currentIndex() < 0)
			{
				QMessageBox::warning(&dlg, QStringLiteral("Warning"), QStringLiteral("Please select file type!"));
				return;
			}
			const std::string path = templatePath(no->currentIndex() + 1);
			if (!QFileInfo::exists(QString::fromStdString(path)))
			{
				QFile f(QString::fromStdString(path));
				if (!f.open(QIODevice::WriteOnly))
					return;
			}
			const int lang = type->currentIndex();
			nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
			nplx::host().npp(NPPM_SETCURRENTLANGTYPE, 0, lang);
		});
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		fillNo();
		if (dlg.exec() != QDialog::Accepted)
			return;
		store();
		TemplateCountSetting = count->currentIndex() + TemplateMinCount;
		AutoShow = autoShow->isChecked();
		std::copy(std::begin(temp), std::end(temp), std::begin(NewFileType));
		saveSettings();
	}

	void checkUpdate() { nplx::openUrl("http://sourceforge.net/projects/locationnav/files"); }

	void AboutThis()
	{
		nplx::showAbout(NPLX_PORT_INFO, "You can use Ctrl+Shift+N or Ctrl+Shift+Alt+N to open a new file with default text which is defined yourself in template.\nIn template ^! means the default cursor position.\nIt has an inner browser, use Ctrl+E to show the current file in it.\nCan auto show in browser when saved (HTML file)\nThe file's encoding is defined by the template\nCan define and name 20 templates for new files.");
	}

	void commandMenuInit()
	{
		if (!configDir().empty())
			QDir().mkpath(QString::fromStdString(configDir()));
		auto writeDefault = [](int n, const char* text) {
			QFile f(QString::fromStdString(templatePath(n)));
			if (!configDir().empty() && !f.exists() && f.open(QIODevice::WriteOnly))
				f.write(text);
		};
		writeDefault(1, HTMLDefault);
		writeDefault(2, JAVADefault);

		nplx::Settings& s = ini();
		s.load();
		TemplateCount = s.getInt(sectionName, "TemplateCount", TemplateMinCount);
		if (TemplateCount < TemplateMinCount || TemplateCount > TemplateMaxCount)
			TemplateCount = TemplateMinCount;
		TemplateCountSetting = TemplateCount;
		for (int i = 0; i < TemplateMaxCount; i++)
		{
			const int def = i == 0 ? L_HTML : (i == 1 ? L_JAVA : L_TEXT);
			NewFileType[i].FileName = s.get(sectionName, "NewFile" + std::to_string(i + 1) + "Name");
			NewFileType[i].FileType = std::clamp(s.getInt(sectionName, "NewFile" + std::to_string(i + 1) + "Type", def), 0, LangTypeCount - 1);
		}
		AutoShow = s.getInt(sectionName, "AutoShow", 1) == 1;

		for (int i = 0; i < TemplateCount; i++)
		{
			const std::string menu = std::string("Create ") + LangTypeStr[NewFileType[i].FileType] + " file " + std::to_string(i + 1) + ", "
				+ NewFileType[i].FileName;
			nplx::setItemName(funcItem[i], menu.c_str());
			funcItem[i]._pFunc = CreateNewFileFuns[static_cast<size_t>(i)];
			funcItem[i]._pShKey = i == 0 ? &keyNew1 : (i == 1 ? &keyNew2 : nullptr);
		}
		ID_ShowBrowser = TemplateCount;
		nplx::setItemName(funcItem[TemplateCount], "Show in Browser");
		funcItem[TemplateCount]._pFunc = ShowBrowser;
		funcItem[TemplateCount]._pShKey = &keyBrowser;
		nplx::setItemName(funcItem[TemplateCount + 1], "Only show Browser");
		funcItem[TemplateCount + 1]._pFunc = OnlyShowBrowser;
		// TemplateCount + 2: a separator
		nplx::setItemName(funcItem[TemplateCount + 3], "Option");
		funcItem[TemplateCount + 3]._pFunc = SetConfig;
		nplx::setItemName(funcItem[TemplateCount + 4], "Check for update");
		funcItem[TemplateCount + 4]._pFunc = checkUpdate;
		nplx::setItemName(funcItem[TemplateCount + 5], "About Newfile&&Browser");
		funcItem[TemplateCount + 5]._pFunc = AboutThis;
		ID_CountNum = TemplateCount + ExtraItems;
	}

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_FILESAVED:
			{
				const std::string path = nplx::host().currentPath();
				if (!DoBrowser && std::find(ArrTempfile.begin(), ArrTempfile.end(), path) != ArrTempfile.end())
					nplx::messageBox("Warning", "File is saved to temporary path, it will be removed when exit, pls save as to another!");
				if (g_browser && !DoBrowser && AutoShow && g_browser->address() == QString::fromStdString(path))
					g_browser->gotoURL(QString::fromStdString(path));
				break;
			}
			case NPPN_SHUTDOWN:
				saveSettings();
				for (const std::string& f : ArrTempfile)
					QFile::remove(QString::fromStdString(f));
				ArrTempfile.clear();
				g_browser = nullptr;
				break;
			default:
				break;
		}
	}
}

// the menu has 2 to 20 "Create" commands, from the settings: the exports are written here
NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	nplx::host().setInfo(data);
	commandMenuInit();
}
NPLX_PLUGIN_EXPORT const char* getName() { return "Newfile&&Browser"; }
NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = ID_CountNum;
	return funcItem;
}
NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n) { notify(n); }
NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }
