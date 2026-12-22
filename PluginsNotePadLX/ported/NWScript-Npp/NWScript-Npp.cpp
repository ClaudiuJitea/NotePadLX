/** @file NWScript-Npp.cpp
 * NWScript Tools 1.2.0 (https://github.com/Leonard-The-Wise/NWScript-Npp), ported to NotePadLX (Linux).
 *
 * Copyright (C) 2022 - Leonardo Silva (original author)
 * The License.txt file describes the conditions under which this software may be distributed (GPLv3).
 *
 * NPLX: upstream's lexer (Lexers/), both compilers (NativeCompiler/ is Beamdog's, NscLib/ the legacy one), the
 * nwscript.nss parser, the logger and tinyxml2 are kept in upstream/ (see the NPLX notes there). This file is the
 * rest of upstream (PluginMain.cpp, Plugin Controls/), in Qt:
 *  - the menu, its shortcuts and order are upstream's. Items upstream removed from the menu (by state) are hidden.
 *  - "Use auto-identation" is hidden: NotePadLX does C-like auto-indentation for the NWScript language once the
 *    plugin sets it (NPPM_SETEXTERNALLEXERAUTOINDENTMODE, as upstream on Notepad++ 8.3.3 and later), so upstream's
 *    own indentor (LineIndentor) is not used.
 *  - the compiler console is a Qt dock (tabs "Errors List" and "Console Output", the same counters, filters and
 *    click-to-navigate); compilations run on a thread as upstream, the messages are passed to the GUI thread.
 *  - the dialogs (compiler settings, batch processing, processing files, user's preferences, parsing results,
 *    "What is this?", about) are Qt dialogs with upstream's texts and checks. The about box shows upstream's
 *    information (files, statistics, auto-indent, Dark Theme) in place of the RTF help text, with a link to the
 *    online help.
 *  - restarting: where upstream asked "Notepad++ needs to be restarted... Do it now?", NotePadLX asks the same and
 *    on Yes closes and starts again (upstream wrote a batch file run at shutdown). Upstream's restart in
 *    Administrator mode (UAC) for files without write permission has no Linux equivalent: the plugin names the files
 *    and asks for the permission to be given (upstream's "provide the permissions manually" choice). After a
 *    NotePadLX upgrade, the Dark Theme auto-reinstall patches the file and asks before restarting.
 *  - paths: the Dark Theme is the user's themes/DarkModeDefault.xml (first copied from the installed theme), the
 *    function list and overrideMap.xml the user's functionList/ folder (a missing overrideMap.xml is first copied
 *    from the installed one), the auto completion NotePadLX's data folder autoCompletion/ (where NotePadLX reads it).
 *  - NotePadLX installs NWScript-Npp.xml (the full lexer configuration) in the plugins config folder itself, so
 *    upstream's first-start offer to install it (and the other files) is not made; "Install Plugin's XML Config
 *    Files" installs them.
 *  - the dialogs follow NotePadLX's theme (upstream drew its own dark mode); the three toolbar icons are upstream's
 *    SVGs (a light copy for dark mode).
 */

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <filesystem>
#include <fnmatch.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QStyle>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVersionNumber>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include "Common.h"
#include "Settings.h"
#include "NWScriptParser.h"
#include "tinyxml2.h"
#include "xmlgenstrings.h"
#include "Lexers/LexerCatalogue.h"
#include "NWScriptBridge.h"

#include "ILexer.h"
#include "Lexilla.h"

using nplx::host;
using LexerInterface::LexerCatalogue;
using nwsbridge::LogType;
using CompilerMessage = nwsbridge::Message;

namespace {

	const char* const pluginName = "NWScript Tools";
	const char* const homePath = "https://github.com/Leonard-The-Wise/NWScript-Npp";
	const char* const onlineHelp = "https://github.com/Leonard-The-Wise/NWScript-Npp/blob/master/OnlineHelp.md";

	// Menu functions order (upstream PLUGINMENU_*)
	enum Menu {
		SWITCHAUTOINDENT, DASH1, COMPILESCRIPT, DISASSEMBLESCRIPT, BATCHPROCESSING, RUNLASTBATCH, DASH2,
		FETCHPREPROCESSORTEXT, VIEWSCRIPTDEPENDENCIES, DASH3, SHOWCONSOLE, DASH4, SETTINGS, USERPREFERENCES, DASH5,
		INSTALLDARKTHEME, IMPORTDEFINITIONS, IMPORTUSERTOKENS, RESETUSERTOKENS, RESETEDITORCOLORS, REPAIRXMLASSOCIATION,
		DASH6, INSTALLCOMPLEMENTFILES, DASH7, ABOUTME, MENU_COUNT
	};

	FuncItem g_funcs[MENU_COUNT] {};

	ShortcutKey compileScriptKey = { false, false, false, VK_F9 };
	ShortcutKey disassembleScriptKey = { true, false, false, VK_F9 };
	ShortcutKey batchScriptKey = { true, false, true, VK_F9 };
	ShortcutKey runLastBatchKey = { false, false, true, VK_F9 };
	ShortcutKey toggleConsoleKey = { true, false, false, VK_OEM_COMMA };

	QString q(const std::string& s) { return QString::fromStdString(s); }
	QString q(const std::wstring& s) { return QString::fromStdWString(s); }
	QString q(const fs::path& p) { return QString::fromStdString(p.string()); }
	std::string s8(const QString& s) { return s.toStdString(); }

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	// the folder of NWScript-Npp.so (upstream: <plugins home>/NWScript-Npp)
	std::string pluginDir()
	{
		Dl_info info {};
		if (!dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return std::string();
		return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath().toStdString();
	}

	std::string nppUtf8Path(UINT message)
	{
		char buffer[4096] {};
		host().npp(message, sizeof(buffer), reinterpret_cast<LPARAM>(buffer));
		return buffer;
	}

	// NotePadLX's data folder (themes/, autoCompletion/, functionList/...): NPLX_DATA_DIR, <exe>/data or
	// <exe>/../share/notepadlx, the first with langs.model.xml
	std::string dataDir()
	{
		QStringList candidates;
		if (!qEnvironmentVariable("NPLX_DATA_DIR").isEmpty())
			candidates << qEnvironmentVariable("NPLX_DATA_DIR");
		const QString exeDir = q(nppUtf8Path(NPPM_GETNPPDIRECTORY_UTF8));
		candidates << exeDir + QStringLiteral("/data") << exeDir + QStringLiteral("/../share/notepadlx");
		for (const QString& candidate : candidates)
			if (QFileInfo::exists(candidate + QStringLiteral("/langs.model.xml")))
				return QDir(candidate).absolutePath().toStdString();
		return std::string();
	}

	bool fileExists(const std::string& path) { return !path.empty() && QFileInfo::exists(q(path)); }

	std::string timestampHeader()
	{
		char timestamp[128] {};
		time_t currTime = time(nullptr);
		struct tm currTimeP {};
		localtime_r(&currTime, &currTimeP);
		strftime(timestamp, 64, "Creation timestamp is: %B %d, %Y - %R", &currTimeP);
		std::string xmlHeaderComment = XMLDOCHEADER;
		xmlHeaderComment.append(timestamp).append(".\r\n");
		return xmlHeaderComment;
	}

	std::string thousandSeparator(int number)
	{
		std::string digits = std::to_string(number < 0 ? -number : number);
		for (int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
			digits.insert(static_cast<size_t>(i), ",");
		return number < 0 ? "-" + digits : digits;
	}

	// upstream Common.cpp stripXMLInfo: removes comments and declarations (recursively)
	void stripXMLInfo(tinyxml2::XMLNode* node)
	{
		while (node)
		{
			if (node->FirstChild())
				stripXMLInfo(node->FirstChild());
			tinyxml2::XMLNode* next = node->NextSibling();
			if (node->ToComment() || node->ToDeclaration())
				node->Parent()->DeleteChild(node);
			node = next;
		}
	}

	// upstream Common.cpp searchElement
	tinyxml2::XMLElement* searchElement(tinyxml2::XMLElement* const from, const std::string& toName,
		const std::string& checkAttribute = "", const std::string& checkAttributeValue = "")
	{
		tinyxml2::XMLElement* current = from;
		tinyxml2::XMLElement* found = nullptr;
		while (current && !found)
		{
			if (current->Name() == toName && (checkAttribute.empty() || current->Attribute(checkAttribute.c_str(), checkAttributeValue.c_str())))
				return current;
			if (current->FirstChildElement())
				found = searchElement(current->FirstChildElement(), toName, checkAttribute, checkAttributeValue);
			if (!found)
				current = current->NextSiblingElement();
		}
		return found;
	}

	// upstream Common.cpp createFilesList (FindFirstFile masks are case-insensitive)
	void createFilesList(std::vector<fs::path>& filesList, const fs::path& startingDir, const std::string& fileMask, bool recurse,
		const std::atomic<bool>& cancel)
	{
		std::error_code ec;
		std::vector<fs::path> subDirs;
		std::vector<fs::path> files;
		for (const auto& entry : fs::directory_iterator(startingDir, ec))
		{
			if (cancel)
				return;
			if (entry.is_directory(ec))
				subDirs.push_back(entry.path());
			else if (fnmatch(fileMask.c_str(), entry.path().filename().c_str(), FNM_CASEFOLD) == 0)
				files.push_back(entry.path());
		}
		std::sort(files.begin(), files.end());
		std::sort(subDirs.begin(), subDirs.end());
		filesList.insert(filesList.end(), files.begin(), files.end());
		if (recurse)
			for (const fs::path& dir : subDirs)
				createFilesList(filesList, dir, fileMask, true, cancel);
	}

	QLineEdit* pathEdit(const QString& objectName)
	{
		auto* edit = new QLineEdit;
		edit->setObjectName(objectName);
		return edit;
	}

	QPushButton* browseButton(QWidget* parent, QLineEdit* target, const QString& objectName)
	{
		auto* button = new QPushButton(QStringLiteral("..."));
		button->setObjectName(objectName);
		button->setFixedWidth(32);
		QObject::connect(button, &QPushButton::clicked, parent, [parent, target]() {
			const QString dir = QFileDialog::getExistingDirectory(parent, QStringLiteral("Select a folder"), target->text());
			if (!dir.isEmpty())
				target->setText(dir);
		});
		return button;
	}

	bool validDir(const QString& path) { return !path.isEmpty() && QFileInfo(path).isDir(); }

	// ---------------------------------------------------------------- the compiler console (upstream LoggerDialog)
	class LoggerWindow : public QWidget {
	public:
		explicit LoggerWindow(Settings& settings) : QWidget(nullptr), _settings(settings)
		{
			setObjectName(QStringLiteral("NWScriptLogger"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			_tabs = new QTabWidget;
			_tabs->setObjectName(QStringLiteral("loggerTabs"));
			_tabs->setTabPosition(QTabWidget::South);
			layout->addWidget(_tabs);

			// Errors List
			auto* errorsPage = new QWidget;
			auto* errorsLayout = new QVBoxLayout(errorsPage);
			auto* toolbar = new QHBoxLayout;
			_errorToggle = toggleButton(QStringLiteral("errorsToggle"), _settings.compilerWindowShowErrors, QStyle::SP_MessageBoxCritical);
			_warningToggle = toggleButton(QStringLiteral("warningsToggle"), _settings.compilerWindowShowWarnings, QStyle::SP_MessageBoxWarning);
			_messageToggle = toggleButton(QStringLiteral("messagesToggle"), _settings.compilerWindowShowInfos, QStyle::SP_MessageBoxInformation);
			for (QToolButton* button : { _errorToggle, _warningToggle, _messageToggle })
			{
				toolbar->addWidget(button);
				connect(button, &QToolButton::toggled, this, [this]() {
					_settings.compilerWindowShowErrors = _errorToggle->isChecked();
					_settings.compilerWindowShowWarnings = _warningToggle->isChecked();
					_settings.compilerWindowShowInfos = _messageToggle->isChecked();
					rebuildErrorsList();
				});
			}
			toolbar->addStretch();
			errorsLayout->addLayout(toolbar);
			_errorsList = new QTreeWidget;
			_errorsList->setObjectName(QStringLiteral("errorsList"));
			_errorsList->setRootIsDecorated(false);
			_errorsList->setHeaderLabels({ QStringLiteral("Code"), QStringLiteral("Description"), QStringLiteral("File"), QStringLiteral("Line") });
			_errorsList->header()->setStretchLastSection(false);
			_errorsList->header()->setSectionResizeMode(1, QHeaderView::Stretch);
			_errorsList->setColumnWidth(0, 110);
			_errorsList->setColumnWidth(2, 160);
			_errorsList->setColumnWidth(3, 55);
			connect(_errorsList, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) { activate(item); });
			connect(_errorsList, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) { activate(item); });
			errorsLayout->addWidget(_errorsList);
			_tabs->addTab(errorsPage, QStringLiteral("Errors List"));

			// Console Output
			auto* consolePage = new QWidget;
			auto* consoleLayout = new QVBoxLayout(consolePage);
			auto* consoleBar = new QHBoxLayout;
			consoleBar->addWidget(new QLabel(QStringLiteral("Console Output")));
			_clearConsole = new QToolButton;
			_clearConsole->setObjectName(QStringLiteral("clearConsole"));
			_clearConsole->setText(QStringLiteral("Clear"));
			_clearConsole->setToolTip(QStringLiteral("Clear the console window"));
			connect(_clearConsole, &QToolButton::clicked, this, [this]() { _console->clear(); });
			consoleBar->addWidget(_clearConsole);
			_wordWrap = new QToolButton;
			_wordWrap->setObjectName(QStringLiteral("consoleWordWrap"));
			_wordWrap->setText(QStringLiteral("Word wrap"));
			_wordWrap->setCheckable(true);
			_wordWrap->setChecked(_settings.compilerWindowConsoleWordWrap);
			_wordWrap->setToolTip(QStringLiteral("Toggle console word wrap"));
			consoleBar->addWidget(_wordWrap);
			consoleBar->addStretch();
			_consoleErrors = consoleFilter(QStringLiteral("consoleShowErrors"), QStringLiteral("Errors"), _settings.compilerWindowConsoleShowErrors,
				QStringLiteral("Output error messages to the console"));
			_consoleWarnings = consoleFilter(QStringLiteral("consoleShowWarnings"), QStringLiteral("Warnings"), _settings.compilerWindowConsoleShowWarnings,
				QStringLiteral("Output warning messages to the console"));
			_consoleInfos = consoleFilter(QStringLiteral("consoleShowInfos"), QStringLiteral("Infos"), _settings.compilerWindowConsoleShowInfos,
				QStringLiteral("Output info messages to the console"));
			for (QToolButton* button : { _consoleErrors, _consoleWarnings, _consoleInfos })
			{
				consoleBar->addWidget(button);
				connect(button, &QToolButton::toggled, this, [this]() {
					_settings.compilerWindowConsoleShowErrors = _consoleErrors->isChecked();
					_settings.compilerWindowConsoleShowWarnings = _consoleWarnings->isChecked();
					_settings.compilerWindowConsoleShowInfos = _consoleInfos->isChecked();
				});
			}
			consoleLayout->addLayout(consoleBar);
			_console = new QPlainTextEdit;
			_console->setObjectName(QStringLiteral("consoleText"));
			_console->setReadOnly(true);
			_console->setLineWrapMode(_settings.compilerWindowConsoleWordWrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
			connect(_wordWrap, &QToolButton::toggled, this, [this](bool on) {
				_settings.compilerWindowConsoleWordWrap = on;
				_console->setLineWrapMode(on ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
			});
			consoleLayout->addWidget(_console);
			_tabs->addTab(consolePage, QStringLiteral("Console Output"));

			_tabs->setCurrentIndex(_settings.compilerWindowSelectedTab == 0 ? 0 : 1);
			connect(_tabs, &QTabWidget::currentChanged, this, [this](int index) { _settings.compilerWindowSelectedTab = index; });
			updateToolButtonLabels();

			_dock.hClient = this;
			_dock.pszName = "NWScript Tools Compiler Console";
			_dock.dlgID = 0;
			_dock.uMask = DWS_DF_CONT_BOTTOM;
			_dock.pszModuleName = "NWScript-Npp.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&_dock));
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(this)));
		}

		std::function<void(const std::wstring& fileName, int lineNum, const std::wstring& rawMessage, const fs::path& filePath)> navigate;

		void display(bool toShow)
		{
			host().npp(toShow ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(this)));
			_settings.compilerWindowVisible = toShow;
		}

		void reset()
		{
			_console->clear();
			_errors.clear();
			_errorsList->clear();
			_errorCount = _warningCount = _infoCount = 0;
			updateToolButtonLabels();
			_tabs->setCurrentIndex(1);
		}

		void checkSwitchToErrors()
		{
			if (_errorCount > 0)
				_tabs->setCurrentIndex(0);
		}

		void logMessage(const CompilerMessage& message, const fs::path& filePath)
		{
			CompilerMessage fullMessage = message;
			fullMessage.filePath = filePath;
			if (message.messageType != LogType::ConsoleMessage)
				_errors.push_back(fullMessage);

			writeToErrorsList(fullMessage, false);

			if (message.messageType == LogType::Critical || message.messageType == LogType::Error)
				_errorCount++;
			if (message.messageType == LogType::Warning)
				_warningCount++;
			if (message.messageType == LogType::Info)
				_infoCount++;
			updateToolButtonLabels();
		}

		void lockControls(bool toLock)
		{
			_locked = toLock;
			for (QToolButton* button : { _errorToggle, _warningToggle, _messageToggle, _clearConsole, _wordWrap, _consoleErrors, _consoleWarnings, _consoleInfos })
				button->setEnabled(!toLock);
		}

		int currentNavigationLine() const { return _currentLine; }

	private:
		QToolButton* toggleButton(const QString& objectName, bool checked, QStyle::StandardPixmap icon)
		{
			auto* button = new QToolButton;
			button->setObjectName(objectName);
			button->setCheckable(true);
			button->setChecked(checked);
			button->setIcon(style()->standardIcon(icon));
			button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
			return button;
		}

		QToolButton* consoleFilter(const QString& objectName, const QString& text, bool checked, const QString& tip)
		{
			auto* button = new QToolButton;
			button->setObjectName(objectName);
			button->setText(text);
			button->setCheckable(true);
			button->setChecked(checked);
			button->setToolTip(tip);
			return button;
		}

		static bool isError(const CompilerMessage& m) { return m.messageType == LogType::Critical || m.messageType == LogType::Error; }

		void appendConsoleText(const std::wstring& text)
		{
			_console->appendPlainText(q(text));
		}

		void writeToErrorsList(const CompilerMessage& message, bool ignoreConsole)
		{
			if (!ignoreConsole && message.messageType == LogType::ConsoleMessage)
			{
				appendConsoleText(message.messageText);
				return;
			}

			const std::wstring messageType = message.messageType == LogType::Error ? L"Error" :
				message.messageType == LogType::Warning ? L"Warning" : L"Info";
			std::wstring output = message.fileName + L"." + message.fileExt + L"(" + message.lineNumber + L"): "
				+ messageType + L": " + message.messageCode + L": " + message.messageText;
			if (message.messageType == LogType::Critical)
				output = L"Critical Error [" + message.messageCode + L"]: " + message.messageText;
			if (message.messageType == LogType::Info && message.fileName.empty())
				output = L"Info: " + message.messageText;

			if (!ignoreConsole)
			{
				if ((isError(message) && _settings.compilerWindowConsoleShowErrors)
					|| (message.messageType == LogType::Warning && _settings.compilerWindowConsoleShowWarnings)
					|| (message.messageType == LogType::Info && _settings.compilerWindowConsoleShowInfos))
					appendConsoleText(output);
			}

			if ((isError(message) && !_settings.compilerWindowShowErrors)
				|| (message.messageType == LogType::Warning && !_settings.compilerWindowShowWarnings)
				|| (message.messageType == LogType::Info && !_settings.compilerWindowShowInfos))
				return;

			size_t itemIndex = 0;
			for (; itemIndex < _errors.size(); itemIndex++)
				if (_errors[itemIndex] == message)
					break;

			auto* item = new QTreeWidgetItem(_errorsList);
			item->setData(0, Qt::UserRole, static_cast<qulonglong>(itemIndex));
			item->setIcon(0, style()->standardIcon(isError(message) ? QStyle::SP_MessageBoxCritical
				: message.messageType == LogType::Warning ? QStyle::SP_MessageBoxWarning : QStyle::SP_MessageBoxInformation));
			item->setText(0, q(message.messageCode.empty() ? messageType : message.messageCode));
			item->setText(1, q(message.messageText));
			item->setText(2, message.fileName.empty() ? QStringLiteral("-") : q(message.fileName + L"." + message.fileExt));
			item->setText(3, message.lineNumber.empty() ? QStringLiteral("-") : q(message.lineNumber));
		}

		void rebuildErrorsList()
		{
			_errorsList->clear();
			for (const CompilerMessage& m : _errors)
				writeToErrorsList(m, true);
			updateToolButtonLabels();
		}

		void updateToolButtonLabels()
		{
			auto label = [](bool shown, int count, const QString& name) {
				return (shown || count == 0 ? QStringLiteral("(%1) ").arg(count) : QStringLiteral("(0 of %1) ").arg(count)) + name;
			};
			_errorToggle->setText(label(_settings.compilerWindowShowErrors, _errorCount, QStringLiteral("Errors")));
			_warningToggle->setText(label(_settings.compilerWindowShowWarnings, _warningCount, QStringLiteral("Warnings")));
			_messageToggle->setText(label(_settings.compilerWindowShowInfos, _infoCount, QStringLiteral("Messages")));
		}

		void activate(QTreeWidgetItem* item)
		{
			if (!item || _locked)
				return;
			const size_t index = static_cast<size_t>(item->data(0, Qt::UserRole).toULongLong());
			if (index >= _errors.size())
				return;
			const CompilerMessage r = _errors[index];
			const std::wstring fileName = r.fileName.empty() ? std::wstring() : r.fileName + L"." + r.fileExt;
			int lineNumber = -1;
			if (!r.lineNumber.empty() && r.lineNumber[0] != L'-')
			{
				try { lineNumber = std::stoi(r.lineNumber); }
				catch (...) { lineNumber = -1; }
			}
			if (navigate && (lineNumber > -1 || !fileName.empty()))
			{
				_currentLine = lineNumber;
				navigate(fileName, lineNumber, r.messageText, r.filePath);
			}
		}

		Settings& _settings;
		DockedWidgetData _dock {};
		QTabWidget* _tabs {};
		QToolButton* _errorToggle {};
		QToolButton* _warningToggle {};
		QToolButton* _messageToggle {};
		QToolButton* _clearConsole {};
		QToolButton* _wordWrap {};
		QToolButton* _consoleErrors {};
		QToolButton* _consoleWarnings {};
		QToolButton* _consoleInfos {};
		QTreeWidget* _errorsList {};
		QPlainTextEdit* _console {};
		std::vector<CompilerMessage> _errors;
		int _errorCount = 0;
		int _warningCount = 0;
		int _infoCount = 0;
		int _currentLine = -1;
		bool _locked = false;
	};

	// ---------------------------------------------------------------- "What is this?" (upstream WhatIsThisDialog)
	void showWhatIsThis(QWidget* parent)
	{
		QDialog dialog(parent);
		dialog.setObjectName(QStringLiteral("NWScriptWhatIsThis"));
		dialog.setWindowTitle(QStringLiteral("What is this?"));
		auto* layout = new QVBoxLayout(&dialog);
		auto* text = new QTextBrowser;
		text->setObjectName(QStringLiteral("helpText"));
		text->setOpenExternalLinks(true);
		text->setHtml(QStringLiteral(
			"<h2>What are these engines?</h2>"
			"<h3>Beamdog's Native Compiler</h3>"
			"<p>This is the new version of the engine, provided by Beamdog as an Open-Source compiler library. It is most likely that this "
			"engine will keep up with the latest changes on the language from now on, so it is recommended that if you don't know what to do, "
			"just use it.</p>"
			"<p>There are some (small) brawbacks though. Since this engine was intended as a solely compiler, it won't have some of the more "
			"fancy options the Legacy Compiler has - like the Strict Mode or Generating Makefile Dependencies for scripts. But also, those "
			"options won't work with all script files, depending if you are using the latest extended syntax that is coming out since "
			"Neverwinter Nights: Enhanced Edition patch 8193.35. For more information on the latest syntax extensions, please check into "
			"<a href=\"https://nwnlexicon.com/index.php?title=Patches\">https://nwnlexicon.com/index.php?title=Patches</a>.</p>"
			"<h3>Legacy NscLib Compiler</h3>"
			"<p>This is the library that was being used up to now. It was being used by NWNSC, the command-line compiler. Although it is older "
			"and I don't think it will be updated much longer, as of now, it still good for most of the scripts - so I'm leaving this here because "
			"of the extra set of features it provides. Also, this is the engine doing all the Disassemblies, including for newer scripts.</p>"));
		layout->addWidget(text);
		auto* ok = new QPushButton(QStringLiteral("&OK"));
		ok->setObjectName(QStringLiteral("okButton"));
		ok->setDefault(true);
		QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
		layout->addWidget(ok, 0, Qt::AlignCenter);
		dialog.resize(620, 420);
		dialog.exec();
	}

	// ---------------------------------------------------------------- Compiler Settings (upstream CompilerSettingsDialog)
	class CompilerSettingsDialog : public QDialog {
	public:
		CompilerSettingsDialog(QWidget* parent, Settings& settings) : QDialog(parent), _settings(settings)
		{
			setObjectName(QStringLiteral("NWScriptCompilerSettings"));
			setWindowTitle(QStringLiteral("Compiler Settings"));
			auto* grid = new QGridLayout(this);

			// Neverwinter Nights Installation Folders
			auto* installBox = new QGroupBox(QStringLiteral("Neverwinter Nights Installation Folders"));
			auto* installGrid = new QGridLayout(installBox);
			_useNwn1 = new QRadioButton(QStringLiteral("Use this"));
			_useNwn1->setObjectName(QStringLiteral("useNwn1"));
			_useNwn2 = new QRadioButton(QStringLiteral("Use this"));
			_useNwn2->setObjectName(QStringLiteral("useNwn2"));
			_nwn1Dir = pathEdit(QStringLiteral("nwn1InstallDir"));
			_nwn2Dir = pathEdit(QStringLiteral("nwn2InstallDir"));
			_nwn1Browse = browseButton(this, _nwn1Dir, QStringLiteral("nwn1Browse"));
			_nwn2Browse = browseButton(this, _nwn2Dir, QStringLiteral("nwn2Browse"));
			installGrid->addWidget(new QLabel(QStringLiteral("Neverwinter Nights 1 (or Enhanced Edition)")), 0, 1, 1, 2);
			installGrid->addWidget(_useNwn1, 1, 0);
			installGrid->addWidget(_nwn1Dir, 1, 1);
			installGrid->addWidget(_nwn1Browse, 1, 2);
			installGrid->addWidget(new QLabel(QStringLiteral("Neverwinter Nights 2")), 2, 1, 1, 2);
			installGrid->addWidget(_useNwn2, 3, 0);
			installGrid->addWidget(_nwn2Dir, 3, 1);
			installGrid->addWidget(_nwn2Browse, 3, 2);
			_ignoreInstallPaths = new QCheckBox(QStringLiteral("Ignore installation paths."));
			_ignoreInstallPaths->setObjectName(QStringLiteral("ignoreInstallPaths"));
			installGrid->addWidget(_ignoreInstallPaths, 4, 1, 1, 2);
			grid->addWidget(installBox, 0, 0, 1, 2);

			// Compiler Engine
			auto* engineBox = new QGroupBox(QStringLiteral("Compiler Engine"));
			auto* engineLayout = new QVBoxLayout(engineBox);
			_useNative = new QRadioButton(QStringLiteral("Beamdog's Native Compiler"));
			_useNative->setObjectName(QStringLiteral("useBeamdogCompiler"));
			_useLegacy = new QRadioButton(QStringLiteral("Legacy NscLib Compiler"));
			_useLegacy->setObjectName(QStringLiteral("useLegacyCompiler"));
			auto* whatIsThis = new QLabel(QStringLiteral("<a href=\"#\">What is this?</a>"));
			whatIsThis->setObjectName(QStringLiteral("whatIsThis"));
			connect(whatIsThis, &QLabel::linkActivated, this, [this]() { showWhatIsThis(this); });
			engineLayout->addWidget(_useNative);
			engineLayout->addWidget(_useLegacy);
			engineLayout->addWidget(whatIsThis, 0, Qt::AlignCenter);
			engineLayout->addStretch();
			grid->addWidget(engineBox, 0, 2);

			// Additional Include Paths
			auto* includeBox = new QGroupBox(QStringLiteral("Additional Include Paths"));
			auto* includeGrid = new QGridLayout(includeBox);
			_addPath = pathEdit(QStringLiteral("addIncludePath"));
			includeGrid->addWidget(_addPath, 0, 0);
			includeGrid->addWidget(browseButton(this, _addPath, QStringLiteral("searchIncludePath")), 0, 1);
			_includePaths = new QListWidget;
			_includePaths->setObjectName(QStringLiteral("includePaths"));
			_includePaths->setSortingEnabled(true);
			includeGrid->addWidget(_includePaths, 1, 0, 3, 1);
			auto* addButton = new QPushButton(QStringLiteral("+"));
			addButton->setObjectName(QStringLiteral("addPathButton"));
			addButton->setFixedWidth(32);
			auto* delButton = new QPushButton(QStringLiteral("-"));
			delButton->setObjectName(QStringLiteral("delPathButton"));
			delButton->setFixedWidth(32);
			includeGrid->addWidget(addButton, 1, 1);
			includeGrid->addWidget(delButton, 2, 1);
			connect(addButton, &QPushButton::clicked, this, [this]() { addIncludePath(); });
			connect(delButton, &QPushButton::clicked, this, [this]() { delete _includePaths->currentItem(); });
			grid->addWidget(includeBox, 1, 0);

			// Compiler Options
			auto* optionsBox = new QGroupBox(QStringLiteral("Compiler Options"));
			auto* optionsLayout = new QVBoxLayout(optionsBox);
			_optimize = check(QStringLiteral("optimizeScript"), QStringLiteral("Optimize script"));
			_symbols = check(QStringLiteral("generateSymbols"), QStringLiteral("Generate (.ndb) debug symbols files"));
			_makefile = check(QStringLiteral("makefileDependencies"), QStringLiteral("Create makefile (.d) dependencies files"));
			_nonBioware = check(QStringLiteral("nonBiowareExtensions"), QStringLiteral("Enable non-Bioware's extensions"));
			_strict = check(QStringLiteral("strictMode"), QStringLiteral("Enable strict mode"));
			_disableSlash = check(QStringLiteral("disableSlashParse"), QStringLiteral("Disable parsing of \\\" and \\\\ tokens"));
			for (QCheckBox* box : { _optimize, _symbols, _makefile, _nonBioware, _strict, _disableSlash })
				optionsLayout->addWidget(box);
			auto* versionRow = new QHBoxLayout;
			_targetVersion = new QComboBox;
			_targetVersion->setObjectName(QStringLiteral("targetVersion"));
			_targetVersion->addItems({ QStringLiteral("174+"), QStringLiteral("169") });
			_targetVersionLabel = new QLabel(QStringLiteral("Target game version"));
			versionRow->addWidget(_targetVersion);
			versionRow->addWidget(_targetVersionLabel);
			versionRow->addStretch();
			optionsLayout->addLayout(versionRow);
			grid->addWidget(optionsBox, 1, 1, 1, 2);

			// Output Directory
			auto* outputBox = new QGroupBox(QStringLiteral("Output Directory"));
			auto* outputLayout = new QHBoxLayout(outputBox);
			_sameAsScript = check(QStringLiteral("sameOutputDir"), QStringLiteral("Same of the script file"));
			_outputDir = pathEdit(QStringLiteral("outputDir"));
			_outputBrowse = browseButton(this, _outputDir, QStringLiteral("outputBrowse"));
			outputLayout->addWidget(_sameAsScript);
			outputLayout->addWidget(_outputDir);
			outputLayout->addWidget(_outputBrowse);
			grid->addWidget(outputBox, 2, 0, 1, 3);

			auto* buttons = new QHBoxLayout;
			auto* ok = new QPushButton(QStringLiteral("&OK"));
			ok->setObjectName(QStringLiteral("okButton"));
			ok->setDefault(true);
			auto* cancel = new QPushButton(QStringLiteral("&Cancel"));
			cancel->setObjectName(QStringLiteral("cancelButton"));
			buttons->addStretch();
			buttons->addWidget(ok);
			buttons->addWidget(cancel);
			buttons->addStretch();
			grid->addLayout(buttons, 3, 0, 1, 3);
			connect(ok, &QPushButton::clicked, this, [this]() { if (keepSettings()) accept(); });
			connect(cancel, &QPushButton::clicked, this, &QDialog::reject);

			// Initial values (upstream WM_INITDIALOG)
			_useNwn1->setChecked(settings.neverwinterInstallChoice == 0);
			_useNwn2->setChecked(settings.neverwinterInstallChoice != 0);
			_nwn1Dir->setText(q(settings.neverwinterOneInstallDir));
			_nwn2Dir->setText(q(settings.neverwinterTwoInstallDir));
			_ignoreInstallPaths->setChecked(settings.ignoreInstallPaths);
			for (const generic_string& s : settings.getIncludeDirsV())
				_includePaths->addItem(q(s));
			_useNative->setChecked(settings.compilerEngine == 0);
			_useLegacy->setChecked(settings.compilerEngine != 0);
			_optimize->setChecked(settings.optimizeScript);
			_symbols->setChecked(settings.generateSymbols);
			_strict->setChecked(settings.compilerFlags & nwsbridge::flagStrictMode);
			_nonBioware->setChecked(settings.useNonBiowareExtenstions);
			_makefile->setChecked(settings.compilerFlags & nwsbridge::flagGenerateMakeDeps);
			_disableSlash->setChecked(settings.compilerFlags & nwsbridge::flagDisableDoubleQuote);
			_targetVersion->setCurrentIndex(settings.compileVersion == 174 ? 0 : 1);
			_outputDir->setText(q(settings.outputCompileDir));
			_sameAsScript->setChecked(settings.useScriptPathToCompile);

			connect(_useNwn1, &QRadioButton::toggled, this, [this]() { updateEnabled(); });
			connect(_ignoreInstallPaths, &QCheckBox::toggled, this, [this]() { updateEnabled(); });
			connect(_useNative, &QRadioButton::toggled, this, [this]() { updateEnabled(); });
			connect(_sameAsScript, &QCheckBox::toggled, this, [this]() { updateEnabled(); });
			updateEnabled();
		}

	private:
		QCheckBox* check(const QString& objectName, const QString& text)
		{
			auto* box = new QCheckBox(text);
			box->setObjectName(objectName);
			return box;
		}

		void updateEnabled()
		{
			const bool paths = !_ignoreInstallPaths->isChecked();
			_useNwn1->setEnabled(paths);
			_useNwn2->setEnabled(paths);
			_nwn1Dir->setEnabled(paths && _useNwn1->isChecked());
			_nwn1Browse->setEnabled(paths && _useNwn1->isChecked());
			_nwn2Dir->setEnabled(paths && _useNwn2->isChecked());
			_nwn2Browse->setEnabled(paths && _useNwn2->isChecked());
			const bool legacy = _useLegacy->isChecked();
			for (QWidget* w : std::initializer_list<QWidget*> { _strict, _nonBioware, _makefile, _disableSlash, _targetVersion, _targetVersionLabel })
				w->setEnabled(legacy);
			_outputDir->setEnabled(!_sameAsScript->isChecked());
			_outputBrowse->setEnabled(!_sameAsScript->isChecked());
		}

		bool addIncludePath()
		{
			const QString newPath = q(properDirNameW(_addPath->text().toStdWString()));
			if (newPath.isEmpty())
				return true;
			if (!validDir(newPath))
			{
				QMessageBox::warning(this, QStringLiteral("Parameter validation"), QStringLiteral("Invalid or Inexistent Directory Name: ") + newPath);
				_addPath->setFocus();
				return false;
			}
			if (_includePaths->findItems(newPath, Qt::MatchExactly).isEmpty())
				_includePaths->addItem(newPath);
			_addPath->clear();
			return true;
		}

		bool invalid(QLineEdit* edit)
		{
			QMessageBox::warning(this, QStringLiteral("Parameter validation"), QStringLiteral("Invalid or Inexistent Directory Name: \"") + edit->text() + QStringLiteral("\""));
			edit->setFocus();
			return false;
		}

		bool keepSettings()
		{
			if (!_ignoreInstallPaths->isChecked())
			{
				QLineEdit* edit = _useNwn1->isChecked() ? _nwn1Dir : _nwn2Dir;
				if (!validDir(edit->text()))
					return invalid(edit);
			}
			if (!_sameAsScript->isChecked() && !validDir(_outputDir->text()))
				return invalid(_outputDir);

			// If user has unsaved input in additional folders, save for him.
			if (!_addPath->text().isEmpty() && !addIncludePath())
				return false;

			Settings& myset = _settings;
			myset.neverwinterInstallChoice = _useNwn1->isChecked() ? 0 : 1;
			myset.neverwinterOneInstallDir = properDirNameW(_nwn1Dir->text().toStdWString());
			myset.neverwinterTwoInstallDir = properDirNameW(_nwn2Dir->text().toStdWString());
			myset.ignoreInstallPaths = _ignoreInstallPaths->isChecked();
			myset.compilerEngine = _useNative->isChecked() ? 0 : 1;
			std::vector<generic_string> vData;
			for (int i = 0; i < _includePaths->count(); i++)
				vData.push_back(properDirNameW(_includePaths->item(i)->text().toStdWString()) + L";");
			myset.setIncludeDirs(vData);
			myset.optimizeScript = _optimize->isChecked();
			myset.useNonBiowareExtenstions = _nonBioware->isChecked();
			myset.generateSymbols = _symbols->isChecked();
			myset.compilerFlags = 0;
			myset.compilerFlags |= _strict->isChecked() ? nwsbridge::flagStrictMode : 0;
			myset.compilerFlags |= _makefile->isChecked() ? nwsbridge::flagGenerateMakeDeps : 0;
			myset.compilerFlags |= _disableSlash->isChecked() ? nwsbridge::flagDisableDoubleQuote : 0;
			myset.compileVersion = _targetVersion->currentIndex() == 0 ? 174 : 169;
			myset.useScriptPathToCompile = _sameAsScript->isChecked();
			myset.outputCompileDir = properDirNameW(_outputDir->text().toStdWString());
			myset.compilerSettingsCreated = true;
			return true;
		}

		Settings& _settings;
		QRadioButton* _useNwn1 {};
		QRadioButton* _useNwn2 {};
		QLineEdit* _nwn1Dir {};
		QLineEdit* _nwn2Dir {};
		QPushButton* _nwn1Browse {};
		QPushButton* _nwn2Browse {};
		QCheckBox* _ignoreInstallPaths {};
		QRadioButton* _useNative {};
		QRadioButton* _useLegacy {};
		QLineEdit* _addPath {};
		QListWidget* _includePaths {};
		QCheckBox* _optimize {};
		QCheckBox* _symbols {};
		QCheckBox* _makefile {};
		QCheckBox* _nonBioware {};
		QCheckBox* _strict {};
		QCheckBox* _disableSlash {};
		QComboBox* _targetVersion {};
		QLabel* _targetVersionLabel {};
		QCheckBox* _sameAsScript {};
		QLineEdit* _outputDir {};
		QPushButton* _outputBrowse {};
	};

	// ---------------------------------------------------------------- Batch Process Scripts (upstream BatchProcessingDialog)
	class BatchProcessingDialog : public QDialog {
	public:
		BatchProcessingDialog(QWidget* parent, Settings& settings) : QDialog(parent), _settings(settings)
		{
			setObjectName(QStringLiteral("NWScriptBatchProcess"));
			setWindowTitle(QStringLiteral("Batch Process Scripts"));
			auto* layout = new QVBoxLayout(this);

			auto* filesBox = new QGroupBox(QStringLiteral("Files Selection"));
			auto* filesGrid = new QGridLayout(filesBox);
			_startDir = pathEdit(QStringLiteral("batchStartDir"));
			filesGrid->addWidget(new QLabel(QStringLiteral("Starting Folder:")), 0, 0);
			filesGrid->addWidget(_startDir, 0, 1, 1, 3);
			filesGrid->addWidget(browseButton(this, _startDir, QStringLiteral("batchStartBrowse")), 0, 4);
			_filters = new QLineEdit;
			_filters->setObjectName(QStringLiteral("batchFilters"));
			filesGrid->addWidget(new QLabel(QStringLiteral("File filters:")), 1, 0);
			filesGrid->addWidget(_filters, 1, 1);
			filesGrid->addWidget(new QLabel(QStringLiteral("(comma-separated values \",\")")), 1, 2);
			_recursive = new QCheckBox(QStringLiteral("Recurse into subfolders"));
			_recursive->setObjectName(QStringLiteral("batchRecursive"));
			filesGrid->addWidget(_recursive, 2, 1, 1, 2);
			_continueOnFail = new QCheckBox(QStringLiteral("Continue to the next file upon a failed compilation"));
			_continueOnFail->setObjectName(QStringLiteral("batchContinueOnFail"));
			filesGrid->addWidget(_continueOnFail, 3, 1, 1, 2);
			auto* modeBox = new QGroupBox(QStringLiteral("Mode"));
			auto* modeLayout = new QVBoxLayout(modeBox);
			_compile = new QRadioButton(QStringLiteral("Compile"));
			_compile->setObjectName(QStringLiteral("batchCompile"));
			_disasm = new QRadioButton(QStringLiteral("Disassemble"));
			_disasm->setObjectName(QStringLiteral("batchDisassemble"));
			modeLayout->addWidget(_compile);
			modeLayout->addWidget(_disasm);
			filesGrid->addWidget(modeBox, 1, 3, 3, 2);
			layout->addWidget(filesBox);

			auto* outputBox = new QGroupBox(QStringLiteral("Output Directory"));
			auto* outputLayout = new QHBoxLayout(outputBox);
			_sameAsScript = new QCheckBox(QStringLiteral("Same of the script file"));
			_sameAsScript->setObjectName(QStringLiteral("batchSameOutputDir"));
			_outputDir = pathEdit(QStringLiteral("batchOutputDir"));
			_outputBrowse = browseButton(this, _outputDir, QStringLiteral("batchOutputBrowse"));
			outputLayout->addWidget(_sameAsScript);
			outputLayout->addWidget(_outputDir);
			outputLayout->addWidget(_outputBrowse);
			layout->addWidget(outputBox);

			auto* buttons = new QHBoxLayout;
			auto* start = new QPushButton(QStringLiteral("&Start"));
			start->setObjectName(QStringLiteral("startButton"));
			auto* close = new QPushButton(QStringLiteral("&Close"));
			close->setObjectName(QStringLiteral("closeButton"));
			close->setDefault(true);
			buttons->addStretch();
			buttons->addWidget(start);
			buttons->addWidget(close);
			buttons->addStretch();
			layout->addLayout(buttons);
			connect(start, &QPushButton::clicked, this, [this]() { if (keepSettings()) accept(); });
			connect(close, &QPushButton::clicked, this, &QDialog::reject);

			_startDir->setText(q(settings.startingBatchFolder));
			_compile->setChecked(settings.batchCompileMode == 0);
			_disasm->setChecked(settings.batchCompileMode != 0);
			_filters->setText(q(settings.batchCompileMode == 0 ? settings.getFileFiltersCompile() : settings.getFileFiltersDisasm()));
			_recursive->setChecked(settings.recurseSubFolders);
			_continueOnFail->setChecked(settings.continueCompileOnFail);
			_sameAsScript->setChecked(settings.useScriptPathToBatchCompile);
			_outputDir->setText(q(settings.batchOutputCompileDir));
			connect(_compile, &QRadioButton::toggled, this, [this](bool compile) {
				// upstream keeps one filter per mode
				if (compile) { _settings.setFileFiltersDisasm(_filters->text().toStdWString()); _filters->setText(q(_settings.getFileFiltersCompile())); }
				else { _settings.setFileFiltersCompile(_filters->text().toStdWString()); _filters->setText(q(_settings.getFileFiltersDisasm())); }
				_continueOnFail->setEnabled(compile);
			});
			connect(_sameAsScript, &QCheckBox::toggled, this, [this](bool same) { _outputDir->setEnabled(!same); _outputBrowse->setEnabled(!same); });
			_outputDir->setEnabled(!settings.useScriptPathToBatchCompile);
			_outputBrowse->setEnabled(!settings.useScriptPathToBatchCompile);
			_continueOnFail->setEnabled(settings.batchCompileMode == 0);
		}

	private:
		bool keepSettings()
		{
			const QString errorString = QStringLiteral("Invalid or Inexistent Directory: \"");
			if (!validDir(_startDir->text()))
			{
				QMessageBox::warning(this, QStringLiteral("Parameter validation"), errorString + _startDir->text() + QStringLiteral("\""));
				_startDir->setFocus();
				return false;
			}
			if (!_sameAsScript->isChecked() && !validDir(_outputDir->text()))
			{
				QMessageBox::warning(this, QStringLiteral("Parameter validation"), errorString + _outputDir->text() + QStringLiteral("\""));
				_outputDir->setFocus();
				return false;
			}
			Settings& myset = _settings;
			myset.startingBatchFolder = properDirNameW(_startDir->text().toStdWString());
			myset.batchCompileMode = _compile->isChecked() ? 0 : 1;
			if (myset.batchCompileMode == 0)
				myset.setFileFiltersCompile(_filters->text().toStdWString());
			else
				myset.setFileFiltersDisasm(_filters->text().toStdWString());
			myset.recurseSubFolders = _recursive->isChecked();
			myset.continueCompileOnFail = _continueOnFail->isChecked();
			myset.useScriptPathToBatchCompile = _sameAsScript->isChecked();
			myset.batchOutputCompileDir = properDirNameW(_outputDir->text().toStdWString());
			return true;
		}

		Settings& _settings;
		QLineEdit* _startDir {};
		QLineEdit* _filters {};
		QCheckBox* _recursive {};
		QCheckBox* _continueOnFail {};
		QRadioButton* _compile {};
		QRadioButton* _disasm {};
		QCheckBox* _sameAsScript {};
		QLineEdit* _outputDir {};
		QPushButton* _outputBrowse {};
	};

	// ---------------------------------------------------------------- Processing file(s) (upstream ProcessFilesDialog)
	class ProcessFilesDialog : public QDialog {
	public:
		ProcessFilesDialog(QWidget* parent, std::atomic<bool>& interrupt) : QDialog(parent)
		{
			setObjectName(QStringLiteral("NWScriptProcessFiles"));
			setWindowTitle(QStringLiteral("Batch processing"));
			auto* layout = new QVBoxLayout(this);
			auto* box = new QGroupBox(QStringLiteral("Processing file(s)..."));
			auto* boxLayout = new QVBoxLayout(box);
			_status = new QLabel(QStringLiteral("Preparing file list..."));
			_status->setObjectName(QStringLiteral("processStatus"));
			_status->setAlignment(Qt::AlignCenter);
			_status->setMinimumWidth(480);
			boxLayout->addWidget(_status);
			layout->addWidget(box);
			auto* cancel = new QPushButton(QStringLiteral("&Cancel"));
			cancel->setObjectName(QStringLiteral("cancelButton"));
			connect(cancel, &QPushButton::clicked, this, [&interrupt]() { interrupt = true; });
			layout->addWidget(cancel, 0, Qt::AlignCenter);
		}

		void setStatus(const QString& text)
		{
			_status->setText(_status->fontMetrics().elidedText(text, Qt::ElideMiddle, _status->width()));
		}

	private:
		QLabel* _status {};
	};

	// ---------------------------------------------------------------- User's Preferences (upstream UsersPreferencesDialog)
	bool showUserPreferences(QWidget* parent, Settings& settings, bool darkThemeInstalled)
	{
		QDialog dialog(parent);
		dialog.setObjectName(QStringLiteral("NWScriptUserPreferences"));
		dialog.setWindowTitle(QStringLiteral("User's Preferences"));
		auto* layout = new QVBoxLayout(&dialog);
		auto* box = new QGroupBox(QStringLiteral("Preferences"));
		auto* boxLayout = new QVBoxLayout(box);
		auto* disassembled = new QCheckBox(QStringLiteral("Auto-open disassembled (.ncs.pcode) binaries."));
		disassembled->setObjectName(QStringLiteral("autoOpenDisassembled"));
		auto* symbols = new QCheckBox(QStringLiteral("Auto-open debug symbols (.ndb) generated files on successfull compilations."));
		symbols->setObjectName(QStringLiteral("autoOpenDebugSymbols"));
		auto* darkTheme = new QCheckBox(QStringLiteral("Auto-reinstall Dark Theme support on NotePadLX upgrades."));
		darkTheme->setObjectName(QStringLiteral("autoInstallDarkTheme"));
		auto* explain = new QLabel(darkThemeInstalled
			? QStringLiteral("(asks for the permission if \"DarkModeDefault.xml\" isn't writable. Also asks for one extra NotePadLX restart after upgrading versions).")
			: QStringLiteral("(To use this option, first install Dark Theme on menu options)"));
		explain->setObjectName(QStringLiteral("darkModeExplain"));
		explain->setWordWrap(true);
		for (QWidget* w : std::initializer_list<QWidget*> { disassembled, symbols, darkTheme, explain })
			boxLayout->addWidget(w);
		layout->addWidget(box);
		disassembled->setChecked(settings.autoDisplayDisassembled);
		symbols->setChecked(settings.autoDisplayDebugSymbols);
		darkTheme->setChecked(settings.autoInstallDarkTheme);
		darkTheme->setEnabled(darkThemeInstalled);
		auto* buttons = new QHBoxLayout;
		auto* ok = new QPushButton(QStringLiteral("&OK"));
		ok->setObjectName(QStringLiteral("okButton"));
		ok->setDefault(true);
		auto* cancel = new QPushButton(QStringLiteral("&Cancel"));
		cancel->setObjectName(QStringLiteral("cancelButton"));
		buttons->addStretch();
		buttons->addWidget(ok);
		buttons->addWidget(cancel);
		buttons->addStretch();
		layout->addLayout(buttons);
		QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
		QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
		if (dialog.exec() != QDialog::Accepted)
			return false;
		settings.autoDisplayDisassembled = disassembled->isChecked();
		settings.autoDisplayDebugSymbols = symbols->isChecked();
		settings.autoInstallDarkTheme = darkTheme->isChecked();
		return true;
	}

	// ---------------------------------------------------------------- parsing results (upstream FileParseSummaryDialog)
	bool showParseSummary(QWidget* parent, int engineStructs, int functions, int constants)
	{
		QDialog dialog(parent);
		dialog.setObjectName(QStringLiteral("NWScriptParseResults"));
		dialog.setWindowTitle(QStringLiteral("NWScript Tools - parsing results"));
		auto* layout = new QHBoxLayout(&dialog);
		auto* right = new QVBoxLayout;
		auto* title = new QLabel(QStringLiteral("<b>File Analisys Summary</b>"));
		right->addWidget(title);
		right->addWidget(new QLabel(QStringLiteral("The following results were obtained by our analisys...")));
		auto* counts = new QGridLayout;
		const std::pair<const char*, int> rows[] = { { "Engine Structures:", engineStructs }, { "Function Definitions:", functions }, { "Global Constants:", constants } };
		int row = 0;
		for (const auto& [label, value] : rows)
		{
			counts->addWidget(new QLabel(QString::fromLatin1(label)), row, 0);
			auto* number = new QLabel(QString::number(value));
			number->setObjectName(row == 0 ? QStringLiteral("engineStructsCount") : row == 1 ? QStringLiteral("functionsCount") : QStringLiteral("constantsCount"));
			number->setAlignment(Qt::AlignRight);
			counts->addWidget(number, row, 1);
			row++;
		}
		right->addLayout(counts);
		right->addWidget(new QLabel(QStringLiteral("Do you want to keep these results?")));
		auto* buttons = new QHBoxLayout;
		auto* yes = new QPushButton(QStringLiteral("&Yes"));
		yes->setObjectName(QStringLiteral("yesButton"));
		yes->setDefault(true);
		auto* no = new QPushButton(QStringLiteral("&No"));
		no->setObjectName(QStringLiteral("noButton"));
		buttons->addWidget(yes);
		buttons->addWidget(no);
		right->addLayout(buttons);
		layout->addLayout(right);
		QObject::connect(yes, &QPushButton::clicked, &dialog, &QDialog::accept);
		QObject::connect(no, &QPushButton::clicked, &dialog, &QDialog::reject);
		return dialog.exec() == QDialog::Accepted;
	}

	// ---------------------------------------------------------------- the plugin (upstream Plugin)
	enum class DarkThemeStatus { Uninstalled, Installed, Unsupported };
	enum class EndKind { None, Compile, Disassemble, Batch, FetchPreprocessed, ViewDependencies };

	class Plugin {
	public:
		Settings settings;

		~Plugin()
		{
			// NPPN_SHUTDOWN joined it; a compilation still running at exit (no shutdown) is left to end with the process
			if (_worker.joinable())
				_worker.detach();
		}

		void setInfo(const NppData& data)
		{
			host().setInfo(data);
			makePluginFilePaths();
			settings.InitSettings(nplxs::widen(_settingsFile));
			settings.Load();

			// The Dark Theme auto-reinstall is retried after a NotePadLX upgrade (upstream: Notepad++ version)
			const LRESULT version = host().npp(NPPM_GETNPPVERSION, 0, 0);
			const std::wstring current = std::to_wstring(HIWORD(version)) + L"." + std::to_wstring(LOWORD(version));
			if (settings.notepadVersion.empty())
				settings.notepadVersion = current;
			if (QVersionNumber::fromString(q(settings.notepadVersion)) < QVersionNumber::fromString(q(current)))
			{
				settings.darkThemeInstallAttempt = false;
				settings.notepadVersion = current;
			}

			nwsbridge::appendSettings(&settings);
			nwsbridge::setCallbacks(&Plugin::loggerCallback, &Plugin::processingEndCallback);
			checkupPluginObjectFiles();
		}

		void onNotify(SCNotification* n)
		{
			if (n->nmhdr.hwndFrom != host().data()._nppHandle)
				return;
			switch (n->nmhdr.code)
			{
			case NPPN_READY:
				onReady();
				break;
			case NPPN_TBMODIFICATION:
			{
				static const std::string dir = pluginDir() + "/icons/";
				static const std::string files[3][2] = {
					{ dir + "CompilableFile.svg", dir + "dark/CompilableFile.svg" },
					{ dir + "CompileBatch.svg", dir + "dark/CompileBatch.svg" },
					{ dir + "NeverwinterApp.svg", dir + "dark/NeverwinterApp.svg" } };
				const int commands[3] = { COMPILESCRIPT, BATCHPROCESSING, SHOWCONSOLE };
				for (int i = 0; i < 3; i++)
				{
					toolbarIconsWithDarkMode tb { nullptr, files[i][0].c_str(), files[i][1].c_str() };
					host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[commands[i]]._cmdID), reinterpret_cast<LPARAM>(&tb));
				}
				break;
			}
			case NPPN_BEFORESHUTDOWN:
				if (_logger)
					settings.compilerWindowVisible = _logger->isVisible();
				break;
			case NPPN_CANCELSHUTDOWN:
				_restartOnShutdown = false;
				break;
			case NPPN_SHUTDOWN:
				_isReady = false;
				_batchInterrupt = true;
				if (_worker.joinable())
					_worker.join();
				settings.Save();
				if (_restartOnShutdown)
					QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
				break;
			default:
				break;
			}
		}

		// ------------------------------------------------------------ menu commands
		void switchAutoIndent()
		{
			settings.enableAutoIndentation = !settings.enableAutoIndentation;
			host().npp(NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_funcs[SWITCHAUTOINDENT]._cmdID), settings.enableAutoIndentation);
		}

		void compileScript()
		{
			if (!checkScintillaDocument())
				return;
			startOperation();
			nwsbridge::setMode(0);
			_endKind = EndKind::Compile;
			doCompileOrDisasm(std::string(), true);
		}

		void disassembleFile()
		{
			const QString file = QFileDialog::getOpenFileName(mainWindow(), QStringLiteral("Open"), q(settings.lastOpenedDir),
				QStringLiteral("NWScript Compiled Files (*.ncs);;All Files (*)"));
			if (file.isEmpty())
				return;
			settings.lastOpenedDir = QFileInfo(file).absolutePath().toStdWString();
			startOperation();
			nwsbridge::setMode(1);
			_endKind = EndKind::Disassemble;
			doCompileOrDisasm(s8(file));
		}

		void batchProcessFiles()
		{
			BatchProcessingDialog dialog(mainWindow(), settings);
			if (dialog.exec() != QDialog::Accepted)
			{
				// Disable the last batch option, since it may have changed and the user didn't run to test
				enableItem(RUNLASTBATCH, false);
				return;
			}
			startBatch();
		}

		void runLastBatch() { startBatch(); }

		void toggleLogger()
		{
			const bool show = !_logger->isVisible();
			host().npp(NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_funcs[SHOWCONSOLE]._cmdID), show);
			_logger->display(show);
		}

		void fetchPreprocessorText()
		{
			if (!checkScintillaDocument())
				return;
			startOperation();
			nwsbridge::setFetchPreprocessorOnly();
			_endKind = EndKind::FetchPreprocessed;
			doCompileOrDisasm(std::string(), true);
		}

		void viewScriptDependencies()
		{
			if (!checkScintillaDocument())
				return;
			startOperation();
			nwsbridge::setViewDependencies();
			_endKind = EndKind::ViewDependencies;
			doCompileOrDisasm(std::string(), true);
		}

		void compilerSettings()
		{
			CompilerSettingsDialog dialog(mainWindow(), settings);
			dialog.exec();
			updateLegacyItems();
			settings.Save();
		}

		void userPreferences()
		{
			if (showUserPreferences(mainWindow(), settings, _darkThemeStatus == DarkThemeStatus::Installed))
				settings.Save();
		}

		void installDarkTheme()
		{
			if (!writePermissionCheckup({ darkThemeWritePath() }))
				return;
			doInstallDarkTheme(false);
		}

		void importDefinitions()
		{
			static bool bWarnedUser = false;
			if (!writePermissionCheckup({ _lexerConfigFile, _autoCompleteFile }))
				return;
			if (!bWarnedUser && !nplx::askYesNo("Confirmation",
				"Warning: this action will replace any nwscript.nss engine definitions tags in the plugin configuration file with new ones.\n\n"
				"All user's definitions outside reserved spaces will be preserved (read the \"USAGE\" section in the about box for more details). \n\n"
				"You wish to Continue?"))
				return;
			bWarnedUser = true;

			const QString file = QFileDialog::getOpenFileName(mainWindow(), QStringLiteral("Open"), q(settings.lastOpenedDir),
				QStringLiteral("nwscript.nss (nwscript.nss);;All Files (*)"));
			if (file.isEmpty())
				return;
			settings.lastOpenedDir = QFileInfo(file).absolutePath().toStdWString();

			NWScriptParser parser;
			_parseResults = std::make_unique<NWScriptParser::ScriptParseResults>();
			if (!parser.ParseFile(file.toStdWString(), *_parseResults))
			{
				nplx::messageBox("Error parsing file", "Error while parsing file \"" + s8(file) + "\".\n- File may be inaccessible.", true);
				_parseResults.reset();
				return;
			}
			if (_parseResults->EngineStructuresCount == 0 && _parseResults->FunctionsCount == 0 && _parseResults->ConstantsCount == 0)
			{
				nplx::messageBox(pluginName, "File analysis didn't find anything to import!", true);
				_parseResults.reset();
				return;
			}
			if (!showParseSummary(mainWindow(), _parseResults->EngineStructuresCount, _parseResults->FunctionsCount, _parseResults->ConstantsCount))
			{
				_parseResults.reset();
				return;
			}
			doImportDefinitions();
		}

		void importUserTokens()
		{
			if (!writePermissionCheckup({ _lexerConfigFile, _autoCompleteFile }))
				return;
			const QStringList files = QFileDialog::getOpenFileNames(mainWindow(), QStringLiteral("Open"), q(settings.lastOpenedDir),
				QStringLiteral("NWScript Files (*.nss);;All Files (*)"));
			if (files.isEmpty())
				return;
			settings.lastOpenedDir = QFileInfo(files.first()).absolutePath().toStdWString();

			std::vector<generic_string> fileNames;
			for (const QString& f : files)
				fileNames.push_back(f.toStdWString());
			NWScriptParser parser;
			_parseResults = std::make_unique<NWScriptParser::ScriptParseResults>();
			if (!parser.ParseBatch(fileNames, *_parseResults))
			{
				nplx::messageBox("Error parsing file", "Error while parsing file(s).\nOne or more of the selected files might be inaccessible.", true);
				_parseResults.reset();
				return;
			}
			if (_parseResults->FunctionsCount == 0 && _parseResults->ConstantsCount == 0)
			{
				nplx::messageBox(pluginName, "File analysis didn't find anything to import!", true);
				_parseResults.reset();
				return;
			}
			if (!showParseSummary(mainWindow(), _parseResults->EngineStructuresCount, _parseResults->FunctionsCount, _parseResults->ConstantsCount))
			{
				_parseResults.reset();
				return;
			}
			doImportUserTokens();
		}

		void resetUserTokens()
		{
			if (!nplx::askYesNo("NWScript Tools - Confirmation required", "Warning: this action cannot be undone. Continue?"))
				return;
			if (!writePermissionCheckup({ _lexerConfigFile, _autoCompleteFile }))
				return;
			doResetUserTokens();
		}

		void resetEditorColors()
		{
			if (!writePermissionCheckup({ _lexerConfigFile, darkThemeWritePath() }))
				return;
			if (!patchDarkThemeXMLFile() || !patchDefaultThemeXMLFile())
				return;
			askRestart("Patch successful!");
		}

		void repairFunctionList()
		{
			if (!writePermissionCheckup({ _overrideMapFile, _functionListFile }))
				return;
			doRepairOverrideMap();
		}

		void installAdditionalFiles()
		{
			if (_autoCompleteFile.empty())
			{
				nplx::messageBox("NWScript Error", "Cannot find the NotePadLX data folder (the one with langs.model.xml).", true);
				return;
			}
			for (const std::string& dir : { fs::path(_autoCompleteFile).parent_path().string(), fs::path(_functionListFile).parent_path().string() })
			{
				QDir().mkpath(q(dir));
				if (!QFileInfo(q(dir)).isDir())
				{
					nplx::messageBox("NWScript Error", "Directory inaccessible or inexistent: " + dir, true);
					return;
				}
			}
			if (!writePermissionCheckup({ _autoCompleteFile, _functionListFile, _overrideMapFile }))
				return;
			doInstallAdditionalFiles();
		}

		void aboutMe()
		{
			QDialog dialog(mainWindow());
			dialog.setObjectName(QStringLiteral("NWScriptAbout"));
			dialog.setWindowTitle(QString::fromStdString(nplx::aboutTitle(NPLX_PORT_INFO)));
			auto* layout = new QVBoxLayout(&dialog);
			const nplx::PortInfo info = NPLX_PORT_INFO;
			auto* links = new QLabel(QStringLiteral("<b>%1</b> %2<br>A NotePadLX port: <a href=\"%3\">%3</a><br>Based on %4 by %5<br><a href=\"%6\">%6</a>")
				.arg(QString::fromStdString(nplx::portedName(info.folder)), QStringLiteral(NWSCRIPTNPP_VERSION), QString::fromStdString(nplx::portUrl(info.folder)),
					QString::fromUtf8(info.name), QString::fromUtf8(info.author), QString::fromUtf8(info.upstream)));
			links->setObjectName(QStringLiteral("homepage"));
			links->setOpenExternalLinks(true);
			layout->addWidget(links);

			const char* darkModeLabels[] = { "Uninstalled", "Installed", "Unsupported" };
			const LRESULT autoIndentOn = host().npp(NPPM_ISAUTOINDENTON, 0, 0);
			auto row = [](const QString& name, const QString& value) {
				return QStringLiteral("<tr><td>%1</td><td><b>%2</b></td></tr>").arg(name, value.toHtmlEscaped());
			};
			QString html = QStringLiteral("<p>A NWScript (Neverwinter Nights script) lexer, compiler and disassembler for NotePadLX.</p>"
				"<h3>Usage</h3><p>Use <i>Import NWScript definitions</i> on the game's nwscript.nss to colour all engine structures, functions and "
				"constants, and <i>Import user-defined tokens</i> on your own include files to colour your functions and constants (types 5 and 7 of "
				"the Style Configurator, reserved for them). Compile with F9; the console lists the errors, click one to go to its line.</p>"
				"<h3>Configuration</h3><table>");
			html += row(QStringLiteral("Plugin's XML file:"), q(_lexerConfigFile));
			html += row(QStringLiteral("Auto-complete file:"), q(_autoCompleteFile));
			html += row(QStringLiteral("Auto-complete folder:"), q(fs::path(_autoCompleteFile).parent_path()));
			html += row(QStringLiteral("Auto-indentation:"), QStringLiteral("Automatic. Currently set to [ %1 ]").arg(autoIndentOn ? QStringLiteral("ON") : QStringLiteral("OFF")));
			html += row(QStringLiteral("Dark Theme support:"), QString::fromLatin1(darkModeLabels[static_cast<int>(_darkThemeStatus)]));
			html += QStringLiteral("</table><h3>Statistics</h3><table>");
			html += row(QStringLiteral("Compile attempts:"), q(thousandSeparator(settings.compileAttempts)));
			html += row(QStringLiteral("Successful compilations:"), q(thousandSeparator(settings.compileSuccesses)));
			html += row(QStringLiteral("Failed compilations:"), q(thousandSeparator(settings.compileFails)));
			html += row(QStringLiteral("Disassembled files:"), q(thousandSeparator(settings.disassembledFiles)));
			html += row(QStringLiteral("Engine structures:"), q(thousandSeparator(settings.engineStructs)));
			html += row(QStringLiteral("Engine functions:"), q(thousandSeparator(settings.engineFunctionCount)));
			html += row(QStringLiteral("Engine constants:"), q(thousandSeparator(settings.engineConstants)));
			html += row(QStringLiteral("User functions:"), q(thousandSeparator(settings.userFunctionCount)));
			html += row(QStringLiteral("User constants:"), q(thousandSeparator(settings.userConstants)));
			html += QStringLiteral("</table><p>Copyright (C) 2022 - Leonardo Silva. Distributed under the GNU General Public License v3. "
				"Beamdog's NWScript compiler and Skywing's NscLib are distributed under their own licenses (see the plugin folder).</p>");
			auto* text = new QTextBrowser;
			text->setObjectName(QStringLiteral("aboutText"));
			text->setOpenExternalLinks(true);
			text->setHtml(html);
			layout->addWidget(text);
			auto* ok = new QPushButton(QStringLiteral("&OK"));
			ok->setObjectName(QStringLiteral("okButton"));
			ok->setDefault(true);
			QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
			layout->addWidget(ok, 0, Qt::AlignCenter);
			dialog.resize(640, 560);
			dialog.exec();
		}

	private:
		// ------------------------------------------------------------ initialization
		void makePluginFilePaths()
		{
			const std::string configDir = host().pluginsConfigDir();
			const std::string userDir = nppUtf8Path(NPPM_GETNPPSETTINGSDIRPATH_UTF8);
			const std::string data = dataDir();
			const std::string lexerFile = LexerCatalogue::GetLexerName(0, true) + ".xml";

			_lexerConfigFile = configDir + "/NWScript-Npp.xml";
			_settingsFile = configDir + "/NWScript-Npp.ini";
			_engineObjectsFile = configDir + "/NWScript-Npp-EngineObjects.bin";
			_userObjectsFile = configDir + "/NWScript-Npp-UserObjects.bin";
			_darkThemeFile = userDir + "/themes/DarkModeDefault.xml";
			_installedDarkThemeFile = data.empty() ? std::string() : data + "/themes/DarkModeDefault.xml";
			_autoCompleteFile = data.empty() ? std::string() : data + "/autoCompletion/" + lexerFile;
			_overrideMapFile = userDir + "/functionList/overrideMap.xml";
			_installedOverrideMapFile = data.empty() ? std::string() : data + "/functionList/overrideMap.xml";
			_functionListFile = userDir + "/functionList/" + lexerFile;
		}

		// the Dark Theme as NotePadLX reads it: the user's copy, or else the installed one
		std::string darkThemeReadPath() const { return fileExists(_darkThemeFile) ? _darkThemeFile : _installedDarkThemeFile; }
		const std::string& darkThemeWritePath() const { return _darkThemeFile; }

		void checkupPluginObjectFiles()
		{
			if (fileExists(_engineObjectsFile))
				return;
			if (settings.installedEngineKnownObjects)
				nplx::messageBox("NWScript Tools - Warning", "Could not find file:\n\n" + _engineObjectsFile + ".\n\n"
					"This file is necessary for the NWScript Tools Plugin to know which objects are already imported.\n\n"
					"Please DO NOT delete it or you may lose some of your imported languages keywords.\n\n"
					"The file is going to be rebuilt with the default predefinitions now.", true);

			QDir().mkpath(q(fs::path(_engineObjectsFile).parent_path()));
			QFile::remove(q(_engineObjectsFile));
			if (QFile::copy(q(pluginDir() + "/NWScript-Npp-EngineObjects.bin"), q(_engineObjectsFile)))
				settings.installedEngineKnownObjects = true;
			else
			{
				nplx::messageBox("NWScript Tools - Error creating file", "Could not create file: " + _engineObjectsFile + ".\n"
					"The import definitions may not work properly. Please check for write permission on the folder and if the disk has enough space.", true);
				return;
			}
			NWScriptParser::ScriptParseResults results;
			results.SerializeFromFile(nplxs::widen(_engineObjectsFile));
			settings.engineStructs = results.EngineStructuresCount;
			settings.engineFunctionCount = results.FunctionsCount;
			settings.engineConstants = results.ConstantsCount;
		}

		void onReady()
		{
			_logger = new LoggerWindow(settings);
			_logger->navigate = [this](const std::wstring& fileName, int lineNum, const std::wstring& rawMessage, const fs::path& filePath) {
				navigateToCode(fileName, lineNum, rawMessage, filePath);
			};
			if (settings.compilerWindowVisible)
			{
				_logger->display(true);
				host().npp(NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_funcs[SHOWCONSOLE]._cmdID), true);
			}

			removeUnusedMenuItems();
			setAutoIndentSupport();
			detectDarkThemeInstall();
			if (checkAndPatchOverrideMapXMLFile())
				showItem(REPAIRXMLASSOCIATION, false);
			enableItem(RUNLASTBATCH, false);
			updateLegacyItems();
			_isReady = true;
		}

		QMenu* pluginMenu() const
		{
			auto* menu = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU, 0));
			if (!menu)
				return nullptr;
			for (QMenu* sub : menu->findChildren<QMenu*>())
			{
				const QList<QAction*> actions = sub->actions();
				if (actions.size() >= MENU_COUNT && actions[COMPILESCRIPT]->data().toInt() == g_funcs[COMPILESCRIPT]._cmdID)
					return sub;
			}
			return nullptr;
		}

		QAction* itemAction(int index) const
		{
			QMenu* menu = pluginMenu();
			return menu ? menu->actions().value(index) : nullptr;
		}

		void enableItem(int index, bool enabled) const
		{
			if (QAction* action = itemAction(index))
				action->setEnabled(enabled);
		}

		bool isItemEnabled(int index) const
		{
			QAction* action = itemAction(index);
			return action && action->isEnabled();
		}

		void showItem(int index, bool visible) const
		{
			if (QAction* action = itemAction(index))
				action->setVisible(visible);
		}

		void removeUnusedMenuItems()
		{
			if (!fileExists(_autoCompleteFile) || !fileExists(_functionListFile))
				for (int item : { IMPORTDEFINITIONS, IMPORTUSERTOKENS, RESETUSERTOKENS, RESETEDITORCOLORS })
					showItem(item, false);
			if (!fileExists(_overrideMapFile) || !fileExists(_functionListFile))
				showItem(REPAIRXMLASSOCIATION, false);
			if (fileExists(_autoCompleteFile) && fileExists(_functionListFile) && fileExists(_overrideMapFile))
			{
				showItem(DASH6, false);
				showItem(INSTALLCOMPLEMENTFILES, false);
			}
			// NotePadLX does the auto-indentation (see setAutoIndentSupport)
			showItem(SWITCHAUTOINDENT, false);
			showItem(DASH1, false);
		}

		void setAutoIndentSupport()
		{
			for (int i = 0; i < LexerCatalogue::GetLexerCount(); i++)
			{
				const std::wstring lexerName = nplxs::widen(LexerCatalogue::GetLexerName(static_cast<unsigned int>(i)));
				ExternalLexerAutoIndentMode langIndent = ExternalLexerAutoIndentMode::Standard;
				if (!host().npp(NPPM_GETEXTERNALLEXERAUTOINDENTMODE, reinterpret_cast<WPARAM>(lexerName.c_str()), reinterpret_cast<LPARAM>(&langIndent)))
					continue;
				if (langIndent != ExternalLexerAutoIndentMode::C_Like
					&& !host().npp(NPPM_SETEXTERNALLEXERAUTOINDENTMODE, reinterpret_cast<WPARAM>(lexerName.c_str()), static_cast<LPARAM>(ExternalLexerAutoIndentMode::C_Like)))
				{
					nplx::messageBox(pluginName, "Warning: failed to set Auto-Indentation for language [" + LexerCatalogue::GetLexerName(static_cast<unsigned int>(i)) + "].", true);
					return;
				}
				settings.enableAutoIndentation = false;
			}
		}

		void detectDarkThemeInstall()
		{
			tinyxml2::XMLDocument darkThemeDoc;
			if (darkThemeDoc.LoadFile(darkThemeReadPath().c_str()) != tinyxml2::XML_SUCCESS)
			{
				showItem(INSTALLDARKTHEME, false);
				_darkThemeStatus = DarkThemeStatus::Unsupported;
				return;
			}
			if (!searchElement(darkThemeDoc.RootElement(), "LexerType", "name", LexerCatalogue::GetLexerName(0)))
				_darkThemeStatus = DarkThemeStatus::Uninstalled;
			else
			{
				showItem(INSTALLDARKTHEME, false);
				_darkThemeStatus = DarkThemeStatus::Installed;
			}

			// Auto-reinstall if a previous installation existed and support for it is enabled...
			if (_darkThemeStatus == DarkThemeStatus::Uninstalled && settings.darkThemePreviouslyInstalled && settings.autoInstallDarkTheme)
			{
				if (settings.darkThemeInstallAttempt)
					return;
				settings.darkThemeInstallAttempt = true;
				QPointer<QWidget> window = mainWindow();
				nplx::post([this, window]() {
					if (window && writePermissionCheckup({ darkThemeWritePath() }))
						doInstallDarkTheme(true);
				});
				return;
			}
			if (_darkThemeStatus == DarkThemeStatus::Installed && !settings.darkThemePreviouslyInstalled)
				settings.darkThemePreviouslyInstalled = true;
		}

		void updateLegacyItems()
		{
			const bool legacy = settings.compilerEngine != 0;
			enableItem(FETCHPREPROCESSORTEXT, legacy);
			enableItem(VIEWSCRIPTDEPENDENCIES, legacy);
		}

		void lockPluginMenu(bool toLock)
		{
			if (toLock)
				_runLastBatchWasEnabled = isItemEnabled(RUNLASTBATCH);
			else
			{
				enableItem(RUNLASTBATCH, _runLastBatchWasEnabled);
				_runLastBatchWasEnabled = false;
			}
			for (int item : { SWITCHAUTOINDENT, COMPILESCRIPT, DISASSEMBLESCRIPT, BATCHPROCESSING, SHOWCONSOLE, SETTINGS, USERPREFERENCES,
				INSTALLDARKTHEME, IMPORTDEFINITIONS, IMPORTUSERTOKENS, RESETUSERTOKENS, RESETEDITORCOLORS, ABOUTME })
				enableItem(item, !toLock);
			if (toLock)
			{
				enableItem(FETCHPREPROCESSORTEXT, false);
				enableItem(VIEWSCRIPTDEPENDENCIES, false);
			}
			else
				updateLegacyItems();
		}

		// upstream WritePermissionCheckup, without the Administrator mode restart (see the header)
		bool writePermissionCheckup(const std::vector<std::string>& paths)
		{
			QStringList denied;
			for (const std::string& path : paths)
			{
				if (path.empty())
					continue;
				const QFileInfo info(q(path));
				QString dir = info.absolutePath();
				while (!QFileInfo::exists(dir) && dir != QStringLiteral("/"))
					dir = QFileInfo(dir).absolutePath();
				if (info.exists() ? !info.isWritable() : !QFileInfo(dir).isWritable())
					denied << q(path);
			}
			if (denied.isEmpty())
				return true;
			nplx::messageBox("File or Directory Access Denied", "WARNING - this action requires write permission to the following file(s):\n\n"
				+ s8(denied.join(QLatin1Char('\n'))) + "\n\nTo solve this, give write access permission to the file(s) listed above and try again.", true);
			return false;
		}

		// upstream: "Notepad++ needs to be restarted for the new settings to be reflected. Do it now?"
		void askRestart(const std::string& title)
		{
			if (!nplx::askYesNo(title, "NotePadLX needs to be restarted for the new settings to be reflected. Do it now?"))
				return;
			_restartOnShutdown = true;
			QPointer<QWidget> window = mainWindow();
			nplx::post([window]() { if (window) window->close(); });
		}

		bool isPluginLanguage() const
		{
			int currLang = 0;
			host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&currLang));
			wchar_t lexerName[256] {};
			if (host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(currLang), 0) < 255)
				host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(currLang), reinterpret_cast<LPARAM>(lexerName));
			for (int i = 0; i < LexerCatalogue::GetLexerCount(); i++)
				if (nplxs::widen(LexerCatalogue::GetLexerName(static_cast<unsigned int>(i))) == lexerName)
					return true;
			return false;
		}

		int findPluginLangID() const
		{
			for (int i = L_EXTERNAL; i < L_EXTERNAL + 30; i++)
			{
				wchar_t lexerName[64] {};
				if (host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(i), 0) >= 63)
					continue;
				host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(lexerName));
				for (int j = 0; j < LexerCatalogue::GetLexerCount(); j++)
					if (nplxs::widen(LexerCatalogue::GetLexerName(static_cast<unsigned int>(j))) == lexerName)
						return i;
			}
			return 0;
		}

		void setNotepadToPluginLexer() const
		{
			const int langID = findPluginLangID();
			if (langID >= L_EXTERNAL)
				host().npp(NPPM_MENUCOMMAND, 0, IDM_LANG_EXTERNAL + (langID - L_EXTERNAL));
		}

		bool checkScintillaDocument()
		{
			if (host().sci(SCI_GETLENGTH, 0, 0) == 0)
				return false;
			const fs::path scriptPath = host().currentPath();
			if (!isPluginLanguage() && !nplx::askYesNo("Confirmation required", "This file is not currently set as a NWScript language file. Do you want to proceed anyway?"))
				return false;
			if (scriptPath.extension() == ".pcode")
			{
				nplx::messageBox("Cease and desist!", "Hey pal, are you trying to compile assemble or PCODE? It will NOT compile with this plugin! :)", true);
				return false;
			}
			if (host().sci(SCI_GETMODIFY, 0, 0) && !host().npp(NPPM_SAVECURRENTFILE, 0, 0))
				return false;
			if (!fileExists(host().currentPath()) && !host().npp(NPPM_SAVECURRENTFILE, 0, 0))
				return false;
			return true;
		}

		// ------------------------------------------------------------ compiling
		void startOperation()
		{
			_clock.start();
			_logger->display(true);
			host().npp(NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_funcs[SHOWCONSOLE]._cmdID), true);
			_logger->reset();
			nwsbridge::reset();
		}

		void logConsole(const std::wstring& text)
		{
			CompilerMessage message;
			message.messageText = text;
			_logger->logMessage(message, nwsbridge::sourceFilePath());
		}

		void logTime()
		{
			char buffer[96] {};
			std::snprintf(buffer, sizeof(buffer), "(total execution time: %.2f seconds)\n", static_cast<double>(_clock.elapsed()) / 1000.0);
			logConsole(nplxs::widen(buffer));
		}

		void doCompileOrDisasm(const std::string& filePath, bool fromCurrentScintilla = false, bool batchOperations = false)
		{
			fs::path scriptPath = filePath;
			fs::path outputDir;
			_tempFileContents.clear();

			// If compiler settings not initialized, run command to initialize them
			if (!settings.compilerSettingsCreated)
			{
				compilerSettings();
				_clock.restart();
			}
			if (!settings.compilerSettingsCreated)
			{
				if (batchOperations)
					_batchInterrupt = true, batchStep(true);
				return;
			}

			if (fromCurrentScintilla)
			{
				const size_t size = static_cast<size_t>(host().sci(SCI_GETLENGTH, 0, 0)) + 1;
				_tempFileContents.assign(size, '\0');
				host().sci(SCI_GETTEXT, size, reinterpret_cast<LPARAM>(_tempFileContents.data()));
				scriptPath = host().currentPath();
			}

			if (!batchOperations)
				outputDir = settings.useScriptPathToCompile ? scriptPath.parent_path() : toPath(properDirNameW(settings.outputCompileDir));
			else
				outputDir = settings.useScriptPathToBatchCompile ? scriptPath.parent_path() : toPath(properDirNameW(settings.batchOutputCompileDir));

			if (!fileExists(scriptPath.string()))
			{
				nplx::messageBox("Preprocessor check", "Error: file inexistent or not yet saved!", true);
				if (batchOperations)
					batchStep(false);
				return;
			}
			if (nwsbridge::isOutputDirRequired())
			{
				if (!QFileInfo(q(outputDir)).isDir())
				{
					nplx::messageBox("Preprocessor check", "Error: output directory is invalid or inexistent!", true);
					if (batchOperations)
						batchStep(false);
					return;
				}
				nwsbridge::setDestinationDirectory(outputDir);
			}

			lockPluginMenu(true);
			_logger->lockControls(true);

			if (nwsbridge::mode() == 0 && !nwsbridge::isFetchPreprocessorOnly() && !nwsbridge::isViewDependencies())
				settings.compileAttempts++;
			if (nwsbridge::mode() == 1)
				settings.disassembledFiles++;

			nwsbridge::setSourceFilePath(scriptPath);
			if (_worker.joinable())
				_worker.join();
			_worker = std::thread([this, fromCurrentScintilla]() { nwsbridge::processFile(fromCurrentScintilla, _tempFileContents.data()); });
		}

		// the compiler thread's callbacks: their work is done on the GUI thread
		static void loggerCallback(const CompilerMessage& message);
		static void processingEndCallback(long success);

	public:
		void onLogMessage(const CompilerMessage& message)
		{
			if (_logger)
				_logger->logMessage(message, nwsbridge::sourceFilePath());
		}

		void onProcessingEnd(bool success)
		{
			if (_worker.joinable())
				_worker.join();
			_logger->lockControls(false);
			switch (_endKind)
			{
			case EndKind::Compile: compileEnding(success); break;
			case EndKind::Disassemble: disassembleEnding(success); break;
			case EndKind::Batch: batchStep(success); break;
			case EndKind::FetchPreprocessed: fetchPreprocessedEnding(success, true); break;
			case EndKind::ViewDependencies: fetchPreprocessedEnding(success, false); break;
			case EndKind::None: lockPluginMenu(false); break;
			}
		}

	private:
		void compileEnding(bool success)
		{
			_tempFileContents.clear();
			lockPluginMenu(false);
			_logger->checkSwitchToErrors();
			if (!success)
			{
				settings.compileFails++;
				return;
			}
			settings.compileSuccesses++;
			logConsole(L"");
			logConsole(L"File compiled successfully!");
			if (settings.autoDisplayDebugSymbols && settings.generateSymbols)
			{
				const std::string resultPath = properDirNameA(nwsbridge::destinationDirectory().string()) + "/" + nwsbridge::sourceFilePath().stem().string() + debugSymbolsFileSuffix;
				host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(resultPath.c_str()));
				setNotepadToPluginLexer();
			}
			logTime();
		}

		void disassembleEnding(bool success)
		{
			lockPluginMenu(false);
			_logger->checkSwitchToErrors();
			if (!success)
				return;
			if (settings.autoDisplayDisassembled)
			{
				const std::string resultPath = properDirNameA(nwsbridge::destinationDirectory().string()) + "/" + nwsbridge::sourceFilePath().stem().string() + disassembledScriptSuffix;
				host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(resultPath.c_str()));
				setNotepadToPluginLexer();
			}
			logTime();
		}

		void fetchPreprocessedEnding(bool success, bool setLexer)
		{
			_tempFileContents.clear();
			lockPluginMenu(false);
			_logger->checkSwitchToErrors();
			if (!success)
				return;
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
			if (setLexer)
				setNotepadToPluginLexer();
			const std::string text = nwsbridge::processorString();
			host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
			logTime();
		}

		// ------------------------------------------------------------ batch processing
		void startBatch()
		{
			_clock.start();
			if (!_processing)
				_processing = new ProcessFilesDialog(mainWindow(), _batchInterrupt);
			_batchInterrupt = false;
			_batchFilesToProcess.clear();
			_batchCurrentFileIndex = 0;
			nwsbridge::reset();
			nwsbridge::setMode(settings.batchCompileMode);
			_endKind = EndKind::Batch;
			_logger->reset();
			_logger->display(true);
			host().npp(NPPM_SETMENUITEMCHECK, static_cast<WPARAM>(g_funcs[SHOWCONSOLE]._cmdID), true);
			_processing->setStatus(QStringLiteral("Building files list..."));
			_processing->show();

			const std::vector<generic_string> fileFilters = settings.batchCompileMode == 0 ? settings.getFileFiltersCompileV() : settings.getFileFiltersDisasmV();
			for (const generic_string& entry : fileFilters)
				createFilesList(_batchFilesToProcess, toPath(settings.startingBatchFolder), wstr2str(entry), settings.recurseSubFolders, _batchInterrupt);
			batchStep(true);
		}

		void endBatch()
		{
			_processing->hide();
			_logger->lockControls(false);
			lockPluginMenu(false);
		}

		void batchStep(bool success)
		{
			if (!success && !settings.continueCompileOnFail)
			{
				logConsole(L"");
				logConsole(L"Failed to process file... batch processing stopped.");
				logConsole(L"Done.");
				endBatch();
				_logger->checkSwitchToErrors();
				return;
			}
			if (_batchInterrupt)
			{
				logConsole(L"");
				logConsole(L"Batch processing interrupted by user's request.");
				endBatch();
				return;
			}
			if (_batchCurrentFileIndex < _batchFilesToProcess.size())
			{
				const fs::path nextFile = _batchFilesToProcess[_batchCurrentFileIndex++];
				_processing->setStatus(q(nextFile));
				doCompileOrDisasm(nextFile.string(), false, true);
				return;
			}
			logConsole(L"");
			logConsole(L"Finished processing " + std::to_wstring(_batchFilesToProcess.size()) + L" files successfully.");
			endBatch();
			enableItem(RUNLASTBATCH, true);
			_logger->checkSwitchToErrors();
			_batchFilesToProcess.clear();
			_batchCurrentFileIndex = 0;
			logTime();
		}

		// ------------------------------------------------------------ navigation (upstream NavigateToCode)
		void navigateToCode(const std::wstring& fileName, int lineNum, const std::wstring& /*rawMessage*/, const fs::path& filePath)
		{
			std::string finalPath;
			if (strcasecmp(filePath.filename().string().c_str(), wstr2str(fileName).c_str()) == 0)
				finalPath = filePath.string();
			else
			{
				std::string tempPath = filePath.parent_path().string() + "/" + wstr2str(fileName);
				if (fileExists(tempPath))
					finalPath = tempPath;
				else
				{
					for (const generic_string& s : settings.getIncludeDirsV())
					{
						tempPath = wstr2str(s) + "/" + wstr2str(fileName);
						if (fileExists(tempPath))
						{
							finalPath = tempPath;
							break;
						}
					}
				}
			}
			if (finalPath.empty())
			{
				nplx::messageBox("Inaccessible file.", "Cannot open file: " + wstr2str(fileName) +
					". Maybe it's one of the Neverwinter original #includes that are compressed inside the Neverwinter folder.", true);
				return;
			}
			const bool success = host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(finalPath.c_str()));
			if (success && lineNum > -1)
				QTimer::singleShot(0, mainWindow(), [this]() { runScheduledReposition(); });
		}

		void runScheduledReposition()
		{
			const int lineNum = _logger->currentNavigationLine();
			const nplx::Host& h = host();
			const LRESULT currentPosition = h.sci(SCI_GETCURRENTPOS, 0, 0);
			const LRESULT linePositionStart = h.sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(lineNum - 1), 0);
			const LRESULT linePositionEnd = h.sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(lineNum - 1), 0);
			const bool isDownwards = currentPosition < linePositionEnd;
			const LRESULT target = isDownwards ? linePositionEnd : linePositionStart;

			h.sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(linePositionStart), 0)), 0);
			h.sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(linePositionEnd), 0)), 0);
			h.sci(SCI_SETVISIBLEPOLICY, CARET_JUMPS | CARET_EVEN, 0);
			h.sci(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<WPARAM>(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(target), 0)), 0);
			h.sci(SCI_GOTOPOS, static_cast<WPARAM>(target), 0);
			h.sci(SCI_SETVISIBLEPOLICY, CARET_EVEN, 0);
			h.sci(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<WPARAM>(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(target), 0)), 0);
			h.sci(SCI_SCROLLRANGE, static_cast<WPARAM>(linePositionStart), linePositionEnd);
			h.sci(SCI_GOTOPOS, static_cast<WPARAM>(linePositionEnd), 0);
			h.sci(SCI_GOTOPOS, static_cast<WPARAM>(linePositionStart), 0);
			h.sci(SCI_CHOOSECARETX, 0, 0);
		}

		// ------------------------------------------------------------ XML configuration files (upstream "XML Config Files Management")
		bool xmlError(const std::string& action, const std::string& path, const tinyxml2::XMLDocument* doc = nullptr, const std::string& extra = "File might be corrupted!\n")
		{
			std::string text = action + " \"" + path + "\"! \n" + extra;
			if (doc)
				text += "Error ID: " + std::to_string(static_cast<int>(doc->ErrorID()));
			nplx::messageBox(pluginName, text, true);
			_parseResults.reset();
			return false;
		}

		// Loads the plugin's XML file and finds its nodes (Languages/Language/Keywords and LexerStyles/LexerType/WordsStyle)
		struct LexerConfigNodes {
			tinyxml2::XMLElement* languages = nullptr;
			tinyxml2::XMLElement* language = nullptr;
			tinyxml2::XMLElement* keywords = nullptr;
			tinyxml2::XMLElement* lexerStyles = nullptr;
			tinyxml2::XMLElement* lexerType = nullptr;
			tinyxml2::XMLElement* wordsStyle = nullptr;
		};

		bool loadLexerConfig(tinyxml2::XMLDocument& doc, LexerConfigNodes& nodes, bool checkLexerType)
		{
			if (doc.LoadFile(_lexerConfigFile.c_str()) != tinyxml2::XML_SUCCESS)
				return xmlError("Error while parsing file:", _lexerConfigFile, &doc);
			tinyxml2::XMLElement* notepadPlus = doc.RootElement();
			if (notepadPlus)
			{
				nodes.languages = notepadPlus->FirstChildElement("Languages");
				if (nodes.languages)
					nodes.language = nodes.languages->FirstChildElement("Language");
				if (nodes.language)
					nodes.keywords = nodes.language->FirstChildElement("Keywords");
				nodes.lexerStyles = notepadPlus->FirstChildElement("LexerStyles");
				if (nodes.lexerStyles)
					nodes.lexerType = nodes.lexerStyles->FirstChildElement("LexerType");
				if (nodes.lexerType)
					nodes.wordsStyle = nodes.lexerType->FirstChildElement("WordsStyle");
			}
			if (!notepadPlus || !nodes.languages || !nodes.language || !nodes.keywords || !nodes.lexerStyles || !nodes.lexerType || !nodes.wordsStyle)
				return xmlError("Error while parsing file:", _lexerConfigFile);
			const std::string lexerName = LexerCatalogue::GetLexerName(0);
			if (!checkLexerType && !nodes.language->Attribute("name", lexerName.c_str()))
				return xmlError("Error while parsing file:", _lexerConfigFile, nullptr, "Language name for " + lexerName + " not found!\nFile might be corrupted!\n");
			if (checkLexerType && !nodes.lexerType->Attribute("name", lexerName.c_str()))
				return xmlError("Error while parsing file:", _lexerConfigFile, nullptr, "LexerType name for " + lexerName + " not found!\nFile might be corrupted!\n");
			return true;
		}

		void addLexerConfigHeaders(tinyxml2::XMLDocument& doc, LexerConfigNodes& nodes)
		{
			stripXMLInfo(doc.FirstChild());
			doc.InsertFirstChild(doc.NewDeclaration());
			doc.InsertAfterChild(doc.FirstChild(), doc.NewComment(timestampHeader().c_str()));
			nodes.languages->InsertFirstChild(doc.NewComment(XMLPLUGINLANGUAGECOMMENT));
			nodes.language->InsertFirstChild(doc.NewComment(XMLPLUGINKEYWORDCOMMENT));
			nodes.lexerStyles->InsertFirstChild(doc.NewComment(XMLPLUGINLEXERTYPECOMMENT));
			nodes.lexerType->InsertFirstChild(doc.NewComment(XMLPLUGINWORDSTYLECOMMENT));
		}

		void doImportDefinitions()
		{
			NWScriptParser::ScriptParseResults& myResults = *_parseResults;
			tinyxml2::XMLDocument nwscriptDoc;
			LexerConfigNodes nodes;
			if (!loadLexerConfig(nwscriptDoc, nodes, false))
				return;
			addLexerConfigHeaders(nwscriptDoc, nodes);

			bool bInstre1 = false, bType1 = false, bType2 = false, bType3 = false, bType4 = false, bType6 = false;
			for (tinyxml2::XMLElement* keywords = nodes.language->FirstChildElement("Keywords"); keywords; keywords = keywords->NextSiblingElement("Keywords"))
			{
				if (keywords->Attribute("name", "instre1") && !bInstre1)
				{
					keywords->SetText(fixedInstructionSet);
					bInstre1 = true;
				}
				if (keywords->Attribute("name", "type1") && !bType1)
				{
					keywords->SetText(fixedKeywordSet);
					bType1 = true;
				}
				if (keywords->Attribute("name", "type2") && !bType2)
				{
					keywords->SetText(myResults.MembersAsSpacedString(NWScriptParser::MemberID::EngineStruct).c_str());
					bType2 = true;
				}
				if (keywords->Attribute("name", "type3") && !bType3)
				{
					keywords->SetText(fixedObjKeywordSet);
					bType3 = true;
				}
				if (keywords->Attribute("name", "type4") && !bType4)
				{
					keywords->SetText(myResults.MembersAsSpacedString(NWScriptParser::MemberID::Constant).c_str());
					bType4 = true;
				}
				if (keywords->Attribute("name", "type6") && !bType6)
				{
					keywords->SetText(myResults.MembersAsSpacedString(NWScriptParser::MemberID::Function).c_str());
					bType6 = true;
				}
			}
			if (!bInstre1 || !bType1 || !bType2 || !bType3 || !bType4 || !bType6)
			{
				xmlError("Error while parsing file:", _lexerConfigFile, nullptr, std::string("The following nodes could not be found!\nNodes: [")
					+ (!bType2 ? " type2" : "") + (!bType4 ? " type4" : "") + (!bType6 ? " type6" : "") + " ]File might be corrupted!\n");
				return;
			}
			if (!_parseResults->SerializeToFile(nplxs::widen(_engineObjectsFile)))
			{
				xmlError("Error while saving file:", _engineObjectsFile, nullptr, "");
				return;
			}

			// The fixed keywords go into the results too, sorted, as the auto-complete file needs them sorted
			std::string kw = fixedPreProcInstructionSet;
			kw.append(" ").append(fixedInstructionSet).append(" ").append(fixedKeywordSet).append(" ").append(fixedObjKeywordSet);
			myResults.AddSpacedStringAsKeywords(kw);
			NWScriptParser::ScriptParseResults knownUserObjects;
			knownUserObjects.SerializeFromFile(nplxs::widen(_userObjectsFile));
			_parseResults->Members.merge(knownUserObjects.Members);

			if (!mergeAutoComplete())
				return;
			if (nwscriptDoc.SaveFile(_lexerConfigFile.c_str()) != tinyxml2::XML_SUCCESS)
			{
				xmlError("Error while saving file:", _lexerConfigFile, &nwscriptDoc, "");
				return;
			}
			settings.engineStructs = _parseResults->EngineStructuresCount;
			settings.engineFunctionCount = _parseResults->FunctionsCount;
			settings.engineConstants = _parseResults->ConstantsCount;
			_parseResults.reset();
			settings.Save();
			askRestart("Import successful!");
		}

		void doImportUserTokens()
		{
			NWScriptParser::ScriptParseResults& myResults = *_parseResults;
			NWScriptParser::ScriptParseResults knownUserObjects;
			knownUserObjects.SerializeFromFile(nplxs::widen(_userObjectsFile));
			_parseResults->Members.merge(knownUserObjects.Members);
			_parseResults->RecountStructs();

			tinyxml2::XMLDocument nwscriptDoc;
			LexerConfigNodes nodes;
			if (!loadLexerConfig(nwscriptDoc, nodes, true))
				return;
			addLexerConfigHeaders(nwscriptDoc, nodes);

			bool bType5 = false, bType7 = false;
			for (tinyxml2::XMLElement* wordsStyle = nodes.wordsStyle; wordsStyle; wordsStyle = wordsStyle->NextSiblingElement("WordsStyle"))
			{
				if (wordsStyle->Attribute("keywordClass", "type5") && !bType5)
				{
					wordsStyle->SetText(myResults.MembersAsSpacedString(NWScriptParser::MemberID::Constant).c_str());
					bType5 = true;
				}
				if (wordsStyle->Attribute("keywordClass", "type7") && !bType7)
				{
					wordsStyle->SetText(myResults.MembersAsSpacedString(NWScriptParser::MemberID::Function).c_str());
					bType7 = true;
				}
			}
			if (!bType5 || !bType7)
			{
				xmlError("Error while parsing file:", _lexerConfigFile, nullptr, std::string("The following nodes could not be found!\nNodes: [")
					+ (!bType5 ? " type5" : "") + (!bType7 ? " type7" : "") + " ]File might be corrupted!\n");
				return;
			}
			if (!_parseResults->SerializeToFile(nplxs::widen(_userObjectsFile)))
			{
				xmlError("Error while saving file:", _userObjectsFile, nullptr, "");
				return;
			}

			NWScriptParser::ScriptParseResults knownEngineObjects;
			knownEngineObjects.SerializeFromFile(nplxs::widen(_engineObjectsFile));
			const int userFunctions = _parseResults->FunctionsCount;
			const int userConstants = _parseResults->ConstantsCount;
			_parseResults->Members.merge(knownEngineObjects.Members);

			if (!mergeAutoComplete())
				return;
			if (nwscriptDoc.SaveFile(_lexerConfigFile.c_str()) != tinyxml2::XML_SUCCESS)
			{
				xmlError("Error while saving file:", _lexerConfigFile, &nwscriptDoc, "");
				return;
			}
			settings.userFunctionCount = userFunctions;
			settings.userConstants = userConstants;
			_parseResults.reset();
			settings.Save();
			askRestart("Import successful!");
		}

		void doResetUserTokens()
		{
			tinyxml2::XMLDocument nwscriptDoc;
			LexerConfigNodes nodes;
			if (!loadLexerConfig(nwscriptDoc, nodes, true))
				return;
			addLexerConfigHeaders(nwscriptDoc, nodes);
			for (tinyxml2::XMLElement* wordsStyle = nodes.wordsStyle; wordsStyle; wordsStyle = wordsStyle->NextSiblingElement("WordsStyle"))
				wordsStyle->SetText("");

			_parseResults = std::make_unique<NWScriptParser::ScriptParseResults>();
			_parseResults->SerializeFromFile(nplxs::widen(_engineObjectsFile));
			if (!mergeAutoComplete())
				return;
			if (nwscriptDoc.SaveFile(_lexerConfigFile.c_str()) != tinyxml2::XML_SUCCESS)
			{
				xmlError("Error while saving file:", _lexerConfigFile, &nwscriptDoc, "");
				return;
			}
			QFile::remove(q(_userObjectsFile));
			settings.userFunctionCount = 0;
			settings.userConstants = 0;
			_parseResults.reset();
			settings.Save();
			askRestart("Patch successful!");
		}

		void doInstallDarkTheme(bool autoReinstall)
		{
			if (!patchDarkThemeXMLFile())
				return;
			settings.darkThemeInstallAttempt = false;
			if (!autoReinstall)
				showItem(INSTALLDARKTHEME, false);
			_darkThemeStatus = DarkThemeStatus::Installed;
			settings.darkThemePreviouslyInstalled = true;
			settings.Save();
			askRestart("Patch successful!");
		}

		void doRepairOverrideMap()
		{
			if (!checkAndPatchOverrideMapXMLFile())
			{
				nplx::messageBox("Error patching file", "Error patching \"" + _overrideMapFile + "\"", true);
				return;
			}
			const std::string xmlString = std::string(XMLMANIFEST) + "<!--" + timestampHeader() + "-->\r\n" + XMLFUNCTIONLIST;
			if (!bufferToFile(nplxs::widen(_functionListFile), xmlString))
			{
				nplx::messageBox("Error saving file", "Error writing file \"" + _functionListFile + "\"", true);
				return;
			}
			askRestart("Patch successful!");
		}

		void doInstallAdditionalFiles()
		{
			const std::string pluginHome = pluginDir() + "/";
			const std::string lexerFile = LexerCatalogue::GetLexerName(0, true) + ".xml";
			const std::string file[4] = {
				pluginHome + "NWScript-Npp.xml",
				pluginHome + "autoCompletion/" + lexerFile,
				pluginHome + "functionList/overrideMap.xml",
				pluginHome + "functionList/" + lexerFile };
			bool pExists = true;
			for (const std::string& f : file)
				if (!fileExists(f))
					pExists = false;
			if (!pExists)
			{
				std::string s = "One or more files bellow are missing. Did you install all of the plugin's files properly? \n";
				for (const std::string& f : file)
					s += f + "\n";
				nplx::messageBox("Error while copying NWScript files", s, true);
				return;
			}
			auto copy = [](const std::string& from, const std::string& to, bool overwrite) {
				QDir().mkpath(QFileInfo(q(to)).absolutePath());
				if (QFileInfo::exists(q(to)))
				{
					if (!overwrite)
						return;
					QFile::remove(q(to));
				}
				QFile::copy(q(from), q(to));
			};
			copy(file[0], _lexerConfigFile, true);
			copy(file[1], _autoCompleteFile, true);
			// the override map is not overwritten; a missing one comes from the installed one (it has all the other
			// languages), else the plugin's
			copy(fileExists(_installedOverrideMapFile) ? _installedOverrideMapFile : file[2], _overrideMapFile, false);
			copy(file[3], _functionListFile, true);
			checkAndPatchOverrideMapXMLFile();
			askRestart("Patch successful!");
		}

		bool patchDefaultThemeXMLFile()
		{
			tinyxml2::XMLDocument defaultThemeXML;
			if (defaultThemeXML.LoadFile(_lexerConfigFile.c_str()) != tinyxml2::XML_SUCCESS)
				return xmlError("Error while parsing file:", _lexerConfigFile, &defaultThemeXML);
			tinyxml2::XMLElement* lexerType = searchElement(defaultThemeXML.RootElement(), "LexerType", "name", LexerCatalogue::GetLexerName(0));
			tinyxml2::XMLElement* lexerWordsStyle = lexerType ? lexerType->FirstChildElement("WordsStyle") : nullptr;
			if (!lexerWordsStyle)
				return xmlError("Error while parsing file:", _lexerConfigFile);

			tinyxml2::XMLDocument xmlPatch;
			xmlPatch.Parse(XMLDEFAULTSTYLER);
			tinyxml2::XMLNode* xmlPatchNode = searchElement(xmlPatch.RootElement(), "LexerType")->DeepClone(&defaultThemeXML);
			tinyxml2::XMLElement* patchTypeStart = xmlPatchNode->FirstChildElement("WordsStyle");
			for (; lexerWordsStyle; lexerWordsStyle = lexerWordsStyle->NextSiblingElement("WordsStyle"))
			{
				const char* first = lexerWordsStyle->Attribute("styleID");
				for (tinyxml2::XMLElement* patch = patchTypeStart; patch && first; patch = patch->NextSiblingElement("WordsStyle"))
				{
					const char* second = patch->Attribute("styleID");
					if (second && std::strcmp(first, second) == 0)
					{
						for (const char* attribute : { "fgColor", "bgColor", "fontName", "fontStyle", "fontSize" })
							lexerWordsStyle->SetAttribute(attribute, patch->Attribute(attribute) ? patch->Attribute(attribute) : "");
						break;
					}
				}
			}
			defaultThemeXML.DeleteNode(xmlPatchNode);
			if (defaultThemeXML.SaveFile(_lexerConfigFile.c_str()) != tinyxml2::XML_SUCCESS)
				return xmlError("Error while patching file:", _lexerConfigFile, &defaultThemeXML, "");
			return true;
		}

		bool patchDarkThemeXMLFile()
		{
			const std::string source = darkThemeReadPath();
			tinyxml2::XMLDocument darkThemeXML;
			if (darkThemeXML.LoadFile(source.c_str()) != tinyxml2::XML_SUCCESS)
				return xmlError("Error while parsing file:", source, &darkThemeXML);
			tinyxml2::XMLElement* lexerStyles = searchElement(darkThemeXML.RootElement(), "LexerStyles");
			if (!lexerStyles)
				return xmlError("Error while parsing file:", source);

			// Make sure we are not creating our stylesheet twice (eg: from a reset Editor Colors call).
			if (tinyxml2::XMLElement* oldLexerType = searchElement(darkThemeXML.RootElement(), "LexerType", "name", LexerCatalogue::GetLexerName(0)))
				oldLexerType->Parent()->DeleteChild(oldLexerType);

			// Insert sorted by the lowercase name
			const std::string lexerName = LexerCatalogue::GetLexerName(0, true);
			tinyxml2::XMLElement* lexerType = lexerStyles->FirstChildElement("LexerType");
			while (lexerType)
			{
				const char* name = lexerType->Attribute("name");
				if (name && lexerName > name)
				{
					tinyxml2::XMLElement* nextLexerType = lexerType->NextSiblingElement("LexerType");
					const char* nextName = nextLexerType ? nextLexerType->Attribute("name") : nullptr;
					if (!nextLexerType || (nextName && lexerName < nextName))
						break;
				}
				lexerType = lexerType->NextSiblingElement("LexerType");
			}
			if (!lexerType)
				return xmlError("Error while parsing file:", source);

			tinyxml2::XMLDocument xmlPatch;
			xmlPatch.Parse(XMLDARKMODEDEFAULT);
			tinyxml2::XMLNode* xmlPatchNode = searchElement(xmlPatch.RootElement(), "LexerType")->DeepClone(&darkThemeXML);
			lexerStyles->InsertAfterChild(lexerType, xmlPatchNode);

			// NotePadLX reads the user's copy first (see the header)
			QDir().mkpath(q(fs::path(_darkThemeFile).parent_path()));
			if (darkThemeXML.SaveFile(_darkThemeFile.c_str()) != tinyxml2::XML_SUCCESS)
				return xmlError("Error while patching file:", _darkThemeFile, &darkThemeXML, "");
			return true;
		}

		bool mergeAutoComplete()
		{
			NWScriptParser::ScriptParseResults& myResults = *_parseResults;
			tinyxml2::XMLDocument nwscriptAutoc;
			nwscriptAutoc.InsertFirstChild(nwscriptAutoc.NewDeclaration());
			nwscriptAutoc.InsertEndChild(nwscriptAutoc.NewComment(timestampHeader().c_str()));
			tinyxml2::XMLNode* autocRoot = nwscriptAutoc.NewElement("NotepadPlus");
			nwscriptAutoc.InsertEndChild(autocRoot);
			autocRoot->InsertEndChild(nwscriptAutoc.NewComment(XMLAUTOCLANGCOMMENT));
			tinyxml2::XMLElement* autocNode = nwscriptAutoc.NewElement("AutoComplete");
			autocNode->SetAttribute("language", LexerCatalogue::GetLexerName(0).c_str());
			autocRoot->InsertEndChild(autocNode);
			autocNode->InsertEndChild(nwscriptAutoc.NewComment(XMLAUTOCENVCOMMENT));
			tinyxml2::XMLElement* environmentNode = nwscriptAutoc.NewElement("Environment");
			environmentNode->SetAttribute("ignoreCase", "no");
			environmentNode->SetAttribute("startFunc", "(");
			environmentNode->SetAttribute("stopFunc", ")");
			environmentNode->SetAttribute("paramSeparator", ",");
			environmentNode->SetAttribute("terminal", ";");
			environmentNode->SetAttribute("additionalWordChar", "");
			autocNode->InsertEndChild(environmentNode);
			autocNode->InsertEndChild(nwscriptAutoc.NewComment(XMLAUTOCSORTNOTICE));

			for (const NWScriptParser::ScriptMember& m : myResults.Members)
			{
				tinyxml2::XMLElement* keyword = nwscriptAutoc.NewElement("KeyWord");
				keyword->SetAttribute("name", m.sName.c_str());
				if (m.mID == NWScriptParser::MemberID::Function)
				{
					keyword->SetAttribute("func", "yes");
					tinyxml2::XMLElement* overload = nwscriptAutoc.NewElement("Overload");
					overload->SetAttribute("retVal", m.sType.c_str());
					for (const NWScriptParser::ScriptParamMember& p : m.params)
					{
						tinyxml2::XMLElement* param = nwscriptAutoc.NewElement("Param");
						std::string paramName = p.sType;
						paramName.append(" ").append(p.sName);
						if (!p.sDefaultValue.empty())
							paramName.append("=").append(p.sDefaultValue);
						param->SetAttribute("name", paramName.c_str());
						overload->InsertEndChild(param);
					}
					keyword->InsertEndChild(overload);
				}
				autocNode->InsertEndChild(keyword);
			}

			QDir().mkpath(q(fs::path(_autoCompleteFile).parent_path()));
			if (_autoCompleteFile.empty() || nwscriptAutoc.SaveFile(_autoCompleteFile.c_str()) != tinyxml2::XML_SUCCESS)
				return xmlError("Error while saving file:", _autoCompleteFile, &nwscriptAutoc, "");
			return true;
		}

		bool checkAndPatchOverrideMapXMLFile()
		{
			if (!fileExists(_functionListFile))
				return false;
			const int pluginLangID = findPluginLangID();
			if (pluginLangID == 0)
				return false;
			const std::string xmlAssociationID = LexerCatalogue::GetLexerName(0, true) + ".xml";

			if (!fileExists(_overrideMapFile) && fileExists(_installedOverrideMapFile))
			{
				QDir().mkpath(q(fs::path(_overrideMapFile).parent_path()));
				QFile::copy(q(_installedOverrideMapFile), q(_overrideMapFile));
			}
			tinyxml2::XMLDocument overrideMapXML;
			if (overrideMapXML.LoadFile(_overrideMapFile.c_str()) != tinyxml2::XML_SUCCESS)
				return false;
			const std::string langID = std::to_string(pluginLangID);
			tinyxml2::XMLElement* associationType = searchElement(overrideMapXML.RootElement(), "association", "id", xmlAssociationID);
			if (associationType)
			{
				if (associationType->Attribute("langID", langID.c_str()))
					return true;
				associationType->SetAttribute("langID", langID.c_str());
				return overrideMapXML.SaveFile(_overrideMapFile.c_str()) == tinyxml2::XML_SUCCESS;
			}
			tinyxml2::XMLElement* associationMap = searchElement(overrideMapXML.RootElement(), "associationMap");
			if (!associationMap)
				return false;
			associationType = overrideMapXML.NewElement("association");
			associationType->SetAttribute("id", xmlAssociationID.c_str());
			associationType->SetAttribute("langID", langID.c_str());
			associationMap->InsertEndChild(associationType);
			return overrideMapXML.SaveFile(_overrideMapFile.c_str()) == tinyxml2::XML_SUCCESS;
		}

		std::string _lexerConfigFile;
		std::string _settingsFile;
		std::string _engineObjectsFile;
		std::string _userObjectsFile;
		std::string _darkThemeFile;
		std::string _installedDarkThemeFile;
		std::string _autoCompleteFile;
		std::string _overrideMapFile;
		std::string _installedOverrideMapFile;
		std::string _functionListFile;

		LoggerWindow* _logger = nullptr;
		QPointer<ProcessFilesDialog> _processing;
		std::unique_ptr<NWScriptParser::ScriptParseResults> _parseResults;
		DarkThemeStatus _darkThemeStatus = DarkThemeStatus::Uninstalled;
		EndKind _endKind = EndKind::None;
		std::thread _worker;
		std::string _tempFileContents;
		QElapsedTimer _clock;
		std::vector<fs::path> _batchFilesToProcess;
		size_t _batchCurrentFileIndex = 0;
		std::atomic<bool> _batchInterrupt { false };
		bool _runLastBatchWasEnabled = false;
		bool _restartOnShutdown = false;
		bool _isReady = false;
	};

	Plugin g_plugin;

	void Plugin::loggerCallback(const CompilerMessage& message)
	{
		QMetaObject::invokeMethod(qApp, [message]() { g_plugin.onLogMessage(message); }, Qt::QueuedConnection);
	}

	void Plugin::processingEndCallback(long success)
	{
		QMetaObject::invokeMethod(qApp, [success]() { g_plugin.onProcessingEnd(success != 0); }, Qt::QueuedConnection);
	}

	void cmdSwitchAutoIndent() { g_plugin.switchAutoIndent(); }
	void cmdCompileScript() { g_plugin.compileScript(); }
	void cmdDisassembleFile() { g_plugin.disassembleFile(); }
	void cmdBatchProcessFiles() { g_plugin.batchProcessFiles(); }
	void cmdRunLastBatch() { g_plugin.runLastBatch(); }
	void cmdFetchPreprocessorText() { g_plugin.fetchPreprocessorText(); }
	void cmdViewScriptDependencies() { g_plugin.viewScriptDependencies(); }
	void cmdToggleLogger() { g_plugin.toggleLogger(); }
	void cmdCompilerSettings() { g_plugin.compilerSettings(); }
	void cmdUserPreferences() { g_plugin.userPreferences(); }
	void cmdInstallDarkTheme() { g_plugin.installDarkTheme(); }
	void cmdImportDefinitions() { g_plugin.importDefinitions(); }
	void cmdImportUserTokens() { g_plugin.importUserTokens(); }
	void cmdResetUserTokens() { g_plugin.resetUserTokens(); }
	void cmdResetEditorColors() { g_plugin.resetEditorColors(); }
	void cmdRepairFunctionList() { g_plugin.repairFunctionList(); }
	void cmdInstallAdditionalFiles() { g_plugin.installAdditionalFiles(); }
	void cmdAboutMe() { g_plugin.aboutMe(); }

} // namespace

extern "C" NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }

extern "C" NPLX_PLUGIN_EXPORT void setInfo(NppData data) { g_plugin.setInfo(data); }

extern "C" NPLX_PLUGIN_EXPORT const char* getName() { return pluginName; }

extern "C" NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* count)
{
	auto set = [](int item, const char* name, PFUNCPLUGINCMD func, ShortcutKey* key = nullptr, bool check = false) {
		nplx::setItemName(g_funcs[item], name);
		g_funcs[item]._pFunc = func;
		g_funcs[item]._pShKey = key;
		g_funcs[item]._init2Check = check;
	};
	set(SWITCHAUTOINDENT, "Use auto-identation", cmdSwitchAutoIndent, nullptr, g_plugin.settings.enableAutoIndentation);
	set(DASH1, "---", nullptr);
	set(COMPILESCRIPT, "Compile NWScript", cmdCompileScript, &compileScriptKey);
	set(DISASSEMBLESCRIPT, "Disassemble NWScript file...", cmdDisassembleFile, &disassembleScriptKey);
	set(BATCHPROCESSING, "Batch Process NWScript Files...", cmdBatchProcessFiles, &batchScriptKey);
	set(RUNLASTBATCH, "Run last batch", cmdRunLastBatch, &runLastBatchKey);
	set(DASH2, "---", nullptr);
	set(FETCHPREPROCESSORTEXT, "Fetch preprocessed output", cmdFetchPreprocessorText);
	set(VIEWSCRIPTDEPENDENCIES, "View NWScript dependencies", cmdViewScriptDependencies);
	set(DASH3, "---", nullptr);
	set(SHOWCONSOLE, "Toggle NWScript Compiler Console", cmdToggleLogger, &toggleConsoleKey);
	set(DASH4, "---", nullptr);
	set(SETTINGS, "Compiler settings...", cmdCompilerSettings);
	set(USERPREFERENCES, "User's preferences...", cmdUserPreferences);
	set(DASH5, "---", nullptr);
	set(INSTALLDARKTHEME, "Install Dark Theme", cmdInstallDarkTheme);
	set(IMPORTDEFINITIONS, "Import NWScript definitions", cmdImportDefinitions);
	set(IMPORTUSERTOKENS, "Import user-defined tokens", cmdImportUserTokens);
	set(RESETUSERTOKENS, "Reset user-defined tokens", cmdResetUserTokens);
	set(RESETEDITORCOLORS, "Reset editor colors", cmdResetEditorColors);
	set(REPAIRXMLASSOCIATION, "Repair Function List", cmdRepairFunctionList);
	set(DASH6, "---", nullptr);
	set(INSTALLCOMPLEMENTFILES, "Install Plugin's XML Config Files", cmdInstallAdditionalFiles);
	set(DASH7, "---", nullptr);
	set(ABOUTME, "About me", cmdAboutMe);
	*count = MENU_COUNT;
	return g_funcs;
}

extern "C" NPLX_PLUGIN_EXPORT void beNotified(SCNotification* notification) { g_plugin.onNotify(notification); }

extern "C" NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }

// ---- the Lexilla exports (upstream LexerCatalogue / PluginInterface.cpp)
extern "C" {

NPLX_PLUGIN_EXPORT int LEXILLA_CALL GetLexerCount(void) { return LexerCatalogue::GetLexerCount(); }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL GetLexerName(unsigned int index, char* name, int length)
{
	if (!name || length <= 0)
		return;
	name[0] = '\0';
	LexerCatalogue::GetLexerName(index, name, length);
	name[length - 1] = '\0';
}

NPLX_PLUGIN_EXPORT LexerFactoryFunction LEXILLA_CALL GetLexerFactory(unsigned int index)
{
	return reinterpret_cast<LexerFactoryFunction>(LexerCatalogue::GetLexerFactory(index));
}

NPLX_PLUGIN_EXPORT Scintilla::ILexer5* LEXILLA_CALL CreateLexer(const char* name) { return LexerCatalogue::CreateLexer(name); }

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetNameSpace(void) { return ""; }

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetLibraryPropertyNames(void) { return ""; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL SetLibraryProperty(const char*, const char*) {}

} /* extern "C" */
