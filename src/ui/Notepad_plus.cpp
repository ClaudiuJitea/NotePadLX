// This file is part of NotePadLX, a Linux port of Notepad++.
// Copyright (C)2021 Don HO <don.h@free.fr>
// Modified for NotePadLX (Linux port).
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "Notepad_plus.h"

#include "LocalizationQt.h"
#include "VerticalFileSwitcher.h"
#include "TaskListInfo.h"

#include <cassert>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <set>
#include <stack>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QKeyEvent>
#include <QGuiApplication>
#include <QStyleHints>
#include <QMenuBar>
#include <QMessageBox>
#include <QSplitter>
#include <QSystemTrayIcon>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>

#include "DocTabView.h"
#include "EncodingMapper.h"
#include "FindReplaceDlg.h"
#include "AnsiCharPanel.h"
#include "DocumentMap.h"
#include "FunctionListPanel.h"
#include "GoToLineDlg.h"
#include "NplxStyle.h"
#include "PluginsManager.h"
#include "NppDarkModeOptions.h"
#include "shortcut.h"
#include "preferenceDlg.h"
#include "UserDefineDialog.h"
#include "WordStyleDlg.h"
#include "AutoCompletion.h"
#include "QtNppMenu.h"
#include "RunDlg.h"
#include "RunMacroDlg.h"
#include "SmartHighlighter.h"
#include "xmlMatchedTagsHighlighter.h"
#include "KeyMap.h"
#include "Parameters.h"
#include "ParametersCompat.h"
#include "ScintillaEditView.h"
#include "menuCmdID.h"
#include "resource.h"

using std::wstring;

namespace
{
	std::mutex command_mutex;

	// NPLX: on the menus of the menu bar, the upstream MenuPosition (a list of 1-3 ints) and the .rc text; on their
	// actions the .rc text, so that a language can be applied again (reloadLang)
	constexpr const char* menuPosProperty = "nplxMenuPos";
	constexpr const char* rcTextProperty = "nplxRcText";

	// Generated from upstream Notepad_plus.rc (tools/gen_mainmenu.py)
	const NppMenuDef g_mainMenuDef[] = {
#include "MainMenuDef.inc"
	};

	// NPLX: the Windows-only commands that NotePadLX removes from the menu (no Linux equivalent).
	// Upstream also deletes the updater items at init when there is no updater.
	bool isRemovedOnLinuxImpl(int id)
	{
		switch (id)
		{
			case IDM_FILE_OPEN_POWERSHELL: // "Open Containing Folder > PowerShell": the Terminal item covers it
			case IDM_CONFUPDATERPROXY:     // the WinGUp proxy setting: Qt uses the system proxy
			case IDM_ONLINEDOCUMENT:       // the Notepad++ user manual and forum: NotePadLX links to its own repository
			case IDM_FORUM:
				return true;
			default:
				return false;
		}
	}

	// NPLX: Linux and NotePadLX names for menu entries whose upstream text names Windows or Notepad++
	// (a translation from nativeLang.xml still wins)
	const wchar_t* linuxMenuText(int id)
	{
		switch (id)
		{
			case IDM_FILE_OPEN_FOLDER:                     return L"File Manager";           // was "Explorer"
			case IDM_FILE_OPEN_CMD:                        return L"Terminal";               // was "cmd"
			case IDM_FILE_DELETE:                          return L"Move to &Trash";         // was "Move to Recycle Bin"
			case IDM_EDIT_OPENSELECTEDFILEFOLDERINEXPLORER: return L"Open Containing Folder in File Manager";
			case IDM_EDIT_TOGGLESYSTEMREADONLY:            return L"Read-Only Attribute in File System";
			case IDM_HOMESWEETHOME:                        return L"NotePadLX on GitHub";
			case IDM_PROJECTPAGE:                          return L"Report an Issue";
			case IDM_ABOUT:                                return L"About NotePadLX";
			case IDM_UPDATE_NPP:                           return L"Check for &Updates..."; // was "Update Notepad++" (WinGUp)
			default:                                       return nullptr;
		}
	}

	const wchar_t* linuxPopupText(const wchar_t* text)
	{
		return std::wcscmp(text, L"Read-&Only in Notepad++") == 0 ? L"Read-&Only in NotePadLX" : text;
	}

}

// Commands handled by Notepad_plus::command. Every other IDM_* is shown disabled ("not yet ported").
bool Notepad_plus::isCommandPorted(int id)
{
	if (id >= IDM_LANG && id < IDM_LANG + 400)
		return true;
	// the plugin commands (upstream: ID_PLUGINS_CMD... and the range of NPPM_ALLOCATECMDID)
	if ((id >= ID_PLUGINS_CMD && id <= ID_PLUGINS_CMD_LIMIT) || (id >= ID_PLUGINS_CMD_DYNAMIC && id <= ID_PLUGINS_CMD_DYNAMIC_LIMIT)
		|| (id >= ID_PLUGINS_CMD_EXTRA && id <= ID_PLUGINS_CMD_EXTRA_LIMIT)) // NPLX: the second block
		return true;
	switch (id)
	{
#include "PortedCommands.inc"
			return true;
		default:
			return false;
	}
}

// ============================================================================
// Construction / init (upstream Notepad_plus::init)
// ============================================================================

Notepad_plus::Notepad_plus()
	: _nativeLangSpeaker(*NppParameters::getInstance().getNativeLangSpeaker())
{
	setWindowIcon(QIcon(QStringLiteral(":/icons/notepadlx-256.png")));
	setAcceptDrops(true);
}

Notepad_plus::~Notepad_plus()
{
	g_menuCommandNameResolver = nullptr;
	// NPLX: ~QWidget closes the window after the members are gone; the focus-out it causes would reach
	// onScintillaNotify and the plugins (freed _pluginsManager). Stop the editor notifications first.
	for (ScintillaEditView* view : { _mainEditView, _subEditView })
	{
		if (view)
			disconnect(view, &ScintillaEditBase::notify, this, &Notepad_plus::onScintillaNotify);
	}
	for (ScintillaEditView* view : _scintillaCtrls4Plugins)
		disconnect(view, &QObject::destroyed, this, nullptr); // likewise: _scintillaCtrls4Plugins is gone by then
	detachPluginHost();
	delete _smartHighlighter;
}

void Notepad_plus::setupEditView(ScintillaEditView* view)
{
	const ScintillaViewParams& svp = NppParameters::getInstance().getSVP();

	view->showMargin(ScintillaEditView::_SC_MARGE_LINENUMBER, svp._lineNumberMarginShow);
	view->showMargin(ScintillaEditView::_SC_MARGE_SYMBOL, svp._bookMarkMarginShow);
	view->showChangeHistoryMargin(svp._isChangeHistoryMarginEnabled); // upstream: NppBigSwitch (otherwise markers draw as line backgrounds)
	view->showIndentGuideLine(svp._indentGuideLineShow);
	view->setMakerStyle(svp._folderStyle);
	view->defineDocType(view->getCurrentBuffer()->getLangType());
	view->setWrapMode(svp._lineWrapMethod);
	view->execute(SCI_SETENDATLASTLINE, !svp._scrollBeyondLastLine);
	view->setBorderEdge(svp._showBorderEdge);
	view->execute(SCI_SETCARETLINEVISIBLEALWAYS, true);
	view->wrap(svp._doWrap);
	view->showEOL(svp._eolShow);
	view->showWSAndTab(svp._whiteSpaceShow);
	view->showWrapSymbol(svp._wrapSymbolShow);
	view->performGlobalStyles();

	view->execute(SCI_SETMULTIPLESELECTION, svp._multiSelection); // upstream NPPM_INTERNAL_SETMULTISELECTION
	view->execute(SCI_SETADDITIONALSELECTIONTYPING, true);
	int virtualSpaceOptions = SCVS_RECTANGULARSELECTION;
	if (svp._virtualSpace)
		virtualSpaceOptions |= SCVS_USERACCESSIBLE | SCVS_NOWRAPLINESTART;
	view->execute(SCI_SETVIRTUALSPACEOPTIONS, virtualSpaceOptions);
	view->execute(SCI_SETMULTIPASTE, SC_MULTIPASTE_EACH);
	view->execute(SCI_AUTOCSETMULTI, SC_MULTIAUTOC_EACH);
	view->execute(SCI_SETMOUSESELECTIONRECTANGULARSWITCH, true);
	view->execute(SCI_SETAUTOMATICFOLD, SC_AUTOMATICFOLD_SHOW | SC_AUTOMATICFOLD_CHANGE);
	view->execute(SCI_SETMARGINLEFT, 0, svp._paddingLeft);
	view->execute(SCI_SETMARGINRIGHT, 0, svp._paddingRight);
	view->execute(SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, true);
	view->execute(SCI_SETUNDOSELECTIONHISTORY, SC_UNDO_SELECTION_HISTORY_ENABLED | SC_UNDO_SELECTION_HISTORY_SCROLL);

	connect(view, &ScintillaEditBase::notify, this, &Notepad_plus::onScintillaNotify);
	// upstream ::SendMessage(_hParent, ...) from the editor (e.g. WM_MOUSEWHEEL with the right button down)
	connect(view, &ScintillaEditView::nppMessage, this, [this](unsigned int message, uptr_t wParam, sptr_t lParam) {
		nppMessage(message, wParam, lParam);
	});
	view->viewport()->installEventFilter(this); // context menu (upstream WM_CONTEXTMENU)
	// Files dropped on the text (upstream WM_DROPFILES); Scintilla's Qt widget reports them as URIs
	connect(view, &ScintillaEditBase::uriDropped, this, [this, view](const QString& uri) {
		const QUrl url(uri);
		if (url.isLocalFile())
			dropFiles({ url.toLocalFile() }, view == _mainEditView ? MAIN_VIEW : SUB_VIEW);
	});
	connect(view, &ScintillaEditBase::focusChanged, this, [this, view](bool focused) {
		if (focused && view != _pEditView)
			switchEditViewTo(view == _mainEditView ? MAIN_VIEW : SUB_VIEW);
	});
}

// upstream Notepad_plus_Window::init: the localization files and the themes (install dir + user dir)
void Notepad_plus::loadLocalizationsAndThemes()
{
	NppParameters& nppParams = NppParameters::getInstance();

	std::vector<std::wstring> fileNames;
	std::vector<std::wstring> patterns;
	patterns.push_back(L"*.xml");

	std::wstring nppDir = nppParams.getNppPath();

	LocalizationSwitcher & localizationSwitcher = nppParams.getLocalizationSwitcher();
	std::wstring localizationDir = nppDir;
	pathAppend(localizationDir, L"localization/"); // NPLX: '/' (upstream '\\')

	getMatchedFileNames(localizationDir.c_str(), 0, patterns, fileNames, false, false);
	for (const auto& fileName : fileNames)
		localizationSwitcher.addLanguageFromXml(fileName);

	fileNames.clear();
	ThemeSwitcher & themeSwitcher = nppParams.getThemeSwitcher();

	//  Get themes from both npp install themes dir and user data themes dir (AppData, settingsDir, or cloud) with the per user
	//  overriding default themes of the same name.

	std::wstring userDataThemeDir = nppParams.getUserPath(); // getUserPath will always pick the right settingsDir/Cloud/AppData location
	if (!userDataThemeDir.empty() && userDataThemeDir != nppDir)
	{
		// append files from userDataThemeDir, unless it matches nppDir (which means the themes are already in the internal structure)
		pathAppend(userDataThemeDir, L"themes/");
		getMatchedFileNames(userDataThemeDir.c_str(), 0, patterns, fileNames, false, false);
		for (const auto& fileName: fileNames)
		{
			themeSwitcher.addThemeFromXml(fileName);
		}
	}

	fileNames.clear();

	std::wstring nppThemeDir = nppDir; // <- should use the pointer to avoid the constructor of copy
	pathAppend(nppThemeDir, L"themes/");

	// Set theme directory to their installation directory
	themeSwitcher.setThemeDirPath(nppThemeDir);

	getMatchedFileNames(nppThemeDir.c_str(), 0, patterns, fileNames, false, false);
	for (const auto& fileName : fileNames)
	{
		std::wstring themeName( themeSwitcher.getThemeFromXmlFileName(fileName.c_str()) );
		if (!themeSwitcher.themeNameExists(themeName.c_str()))
		{
			themeSwitcher.addThemeFromXml(fileName);

			if (!userDataThemeDir.empty() && userDataThemeDir != nppDir)
			{
				std::wstring userDataThemePath = userDataThemeDir;

				if (!doesDirectoryExist(userDataThemePath.c_str()))
				{
					nplx::createDirectories(userDataThemePath); // NPLX: was ::CreateDirectory
				}
				const wchar_t* fn = PathFindFileName(fileName.c_str());
				pathAppend(userDataThemePath, fn);
				themeSwitcher.addThemeStylerSavePath(fileName, userDataThemePath);
			}
		}
	}

	// NPLX: "Follow the system" follows the desktop colour scheme (upstream: the Windows mode)
	if (NppDarkMode::isWindowsModeEnabled())
	{
		std::wstring themePath;
		std::wstring xmlFileName = NppDarkMode::getThemeName();
		if (!xmlFileName.empty())
		{
			if (!nppParams.isLocal() || nppParams.isCloud())
			{
				themePath = nppParams.getUserPath();
				pathAppend(themePath, L"themes");
				pathAppend(themePath, xmlFileName);
			}

			if (themePath.empty() || !doesFileExist(themePath.c_str()))
			{
				themePath = themeSwitcher.getThemeDirPath();
				pathAppend(themePath, xmlFileName);
			}
		}
		else
		{
			const auto& themeInfo = themeSwitcher.getElementFromIndex(0);
			themePath = themeInfo.second;
		}

		if (doesFileExist(themePath.c_str()))
		{
			nppParams.getNppGUI()._themeName.assign(themePath);
			nppParams.reloadStylers(themePath.c_str());
			// NPLX: the views are created after this, with these stylers (upstream WM_UPDATESCINTILLAS)
		}
	}
}

void Notepad_plus::systemColorSchemeChanged()
{
	// upstream WM_SETTINGCHANGE: with "Follow the system", the dark mode, its editor theme and icons follow the
	// desktop. NPLX: nplx::style already switched the window colours (NppDarkMode::isEnabled), so the change is seen
	// on the saved setting
	if (!NppDarkMode::isWindowsModeEnabled())
		return;
	const bool enableDarkMode = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
	NppGUI& nppGUI = NppParameters::getInstance().getNppGUI();
	if (enableDarkMode == nppGUI._darkmode._isEnabled)
		return;

	nppGUI._darkmode._isEnabled = enableDarkMode;
	if (_preference && _preference->darkModeSubDlg())
		_preference->darkModeSubDlg()->followSystemColorScheme(); // the tone controls
	refreshDarkMode(true);
}

std::vector<std::wstring> Notepad_plus::addNppComponents(const wchar_t *destDir, const wchar_t *extFilterName, const wchar_t *extFilter)
{
	// NPLX: QFileDialog (through UiServices) in place of CustomFileDialog
	std::wstring filter = extFilterName;
	filter += L" (*";
	filter += extFilter;
	filter += L")";
	const std::vector<std::wstring> fns = nplx::uiServices()
		? nplx::uiServices()->getOpenFileNames(L"Open", filter, L"") : std::vector<std::wstring>();

	std::vector<std::wstring> copiedFiles;

	if (!fns.empty())
	{
		// NPLX: the user data dir (getUserPath, as the themes found at start-up), not the install dir: on Linux
		// getNppPath() is /usr/share/notepadlx, which the user cannot write
		std::wstring destDirName = (NppParameters::getInstance()).getUserPath();
		pathAppend(destDirName, destDir);

		if (!doesDirectoryExist(destDirName.c_str()))
		{
			nplx::createDirectories(destDirName); // NPLX: was ::CreateDirectory
		}

		destDirName += L"/";

		size_t sz = fns.size();
		for (size_t i = 0 ; i < sz ; ++i)
		{
			if (doesFileExist(fns.at(i).c_str()))
			{
				// copy to plugins directory
				std::wstring destName = destDirName;
				destName += ::PathFindFileName(fns.at(i).c_str());
				if (nplx::copyFile(fns.at(i), destName, false)) // NPLX: was ::CopyFile
					copiedFiles.push_back(destName.c_str());
			}
		}
	}
	return copiedFiles;
}

void Notepad_plus::init()
{
	NppParameters& nppParam = NppParameters::getInstance();
	loadLocalizationsAndThemes();
	connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this]() { systemColorSchemeChanged(); });
	const ScintillaViewParams& svp = nppParam.getSVP();

	// Upstream order: the file edit view and the FileManager first, then the edit views
	_fileEditView = new ScintillaEditView(false, this);
	_fileEditView->hide();
	_fileEditView->init();
	_fileEditView->execute(SCI_SETMODEVENTMASK, MODEVENTMASK_OFF); // Turn off the modification event
	MainFileManager.init(this, _fileEditView); //get it up and running asap.

	_invisibleEditView = new ScintillaEditView(false, this);
	_invisibleEditView->hide();
	_invisibleEditView->init();
	_invisibleEditView->execute(SCI_SETUNDOCOLLECTION);
	_invisibleEditView->execute(SCI_EMPTYUNDOBUFFER);
	_invisibleEditView->execute(SCI_SETMODEVENTMASK, MODEVENTMASK_OFF); // Turn off the modification event
	_invisibleEditView->wrap(false); // Make sure no slow down

	_mainEditView = new ScintillaEditView(true, this);
	_subEditView = new ScintillaEditView(true, this);
	_pEditView = _mainEditView;
	_pNonEditView = _subEditView;
	_mainEditView->init();
	_subEditView->init();

	_mainDocTab = new DocTabView(_mainEditView, this);
	_subDocTab = new DocTabView(_subEditView, this);
	_pDocTab = _mainDocTab;
	_pNonDocTab = _subDocTab;

	auto makeContainer = [this](DocTabView* tab, ScintillaEditView* view) {
		QWidget* w = new QWidget(this);
		auto* layout = new QVBoxLayout(w);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		layout->addWidget(tab);
		layout->addWidget(view, 1);
		return w;
	};
	_mainContainer = makeContainer(_mainDocTab, _mainEditView);
	_subContainer = makeContainer(_subDocTab, _subEditView);

	_splitter = new QSplitter(Qt::Horizontal, this);
	_splitter->addWidget(_mainContainer);
	_splitter->addWidget(_subContainer);
	_splitter->setChildrenCollapsible(false);
	_subContainer->hide();
	setCentralWidget(_splitter);

	// Each view starts with its default ("new 1") document, shown in its tab bar
	_mainDocTab->addBuffer(_mainEditView->getCurrentBufferID());
	_subDocTab->addBuffer(_subEditView->getCurrentBufferID());

	for (ScintillaEditView* view : { _mainEditView, _subEditView })
		setupEditView(view);
	_mainEditView->execute(SCI_SETZOOM, svp._zoom);
	_subEditView->execute(SCI_SETZOOM, svp._zoomSync ? svp._zoom : svp._zoom2);

	for (DocTabView* tab : { _mainDocTab, _subDocTab })
	{
		const int view = (tab == _mainDocTab) ? MAIN_VIEW : SUB_VIEW;
		connect(tab, &DocTabView::bufferSelected, this, [this, view](BufferID id) {
			switchEditViewTo(view);
			activateBuffer(id, view);
		});
		connect(tab, &DocTabView::bufferCloseRequested, this, [this, view](BufferID id) {
			fileClose(id, view);
		});
		tab->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(tab, &QWidget::customContextMenuRequested, this, [this, tab, view](const QPoint& pos) {
			// upstream: a right click activates the tab, then NM_RCLICK shows the tab context menu
			const int index = tab->tabAt(pos);
			if (index < 0)
				return;
			switchEditViewTo(view);
			activateBuffer(tab->getBufferByIndex(static_cast<size_t>(index)), view);
			showTabContextMenu(view, tab->mapToGlobal(pos));
		});
		connect(tab, &DocTabView::tabDroppedOutside, this, [this](const QPoint& globalPos, bool isCtrlDown) {
			tabDroppedOutside(globalPos, isCtrlDown);
		});
		connect(tab, &DocTabView::tabPinClicked, this, [this, tab](int index) {
			tabPinned(tab, index);
		});
		connect(tab, &QTabBar::tabMoved, this, [this](int, int to) {
			// upstream TabBarPlus drag and drop: NPPM_INTERNAL_DOCORDERCHANGED
			if (_pDocumentListPanel)
				_pDocumentListPanel->updateTabOrder();
			notifyPlugins(NPPN_DOCORDERCHANGED, reinterpret_cast<void*>(static_cast<intptr_t>(to)),
				reinterpret_cast<uptr_t>(_pEditView->getCurrentBufferID()));
		});
	}

	// upstream Notepad_plus::init: _findReplaceDlg.init(_pPublicInterface->getHinst(), hwnd, &_pEditView)
	_findReplaceDlg = new FindReplaceDlg();
	_findReplaceDlg->init(this, &_pEditView, [this](unsigned int message, uptr_t wParam, sptr_t lParam) {
		return nppMessage(message, wParam, lParam);
	});
	// upstream Notepad_plus::init: _incrementFindDlg.init(...); placed in the window by placeIncrementalSearchBar
	_incrementFindDlg = new FindIncrementDlg(this);
	_incrementFindDlg->init(_findReplaceDlg, _nativeLangSpeaker.isRTL());
	connect(_incrementFindDlg, &FindIncrementDlg::positionToggled, this, [this]() {
		nppMessage(NPPM_INTERNAL_INCSEARCHBARPOSITION, 0, 0);
	});
	// upstream Notepad_plus::init: _runMacroDlg.init(...), _runDlg.init(...)
	const ParentMessenger sendToNpp = [this](unsigned int message, uptr_t wParam, sptr_t lParam) {
		return nppMessage(message, wParam, lParam);
	};
	_runMacroDlg = new RunMacroDlg(this);
	_runMacroDlg->init(sendToNpp);
	_runDlg = new RunDlg(this);
	_runDlg->init(sendToNpp, [this](const UserCommand& uc) { addUserCommand(uc); },
		[this](const KeyCombo& kc) { return findKeyConflicts(kc); });
	_smartHighlighter = new SmartHighlighter(_findReplaceDlg);
	// upstream constructor: _autoCompleteMain(&_mainEditView), _autoCompleteSub(&_subEditView)
	_autoCompleteMain = std::make_unique<AutoCompletion>(_mainEditView);
	_autoCompleteSub = std::make_unique<AutoCompletion>(_subEditView);
	_goToLineDlg = new GoToLineDlg(this); // upstream _goToLineDlg.init(_pPublicInterface->getHinst(), hwnd, &_pEditView)
	_goToLineDlg->init(&_pEditView);
	_goToLineDlg->setLinkTriggered([this]() {
		// upstream SCN_PAINTED with wParam == LINKTRIGGERED: the next paint re-detects the links
		_linkTriggered = true;
		_pEditView->viewport()->update();
	});
	// upstream ScintillaEditView::_userDefineDlg.init(_hInst, _hParent, this) (the first view created)
	_userDefineDlg = new UserDefineDialog(this);
	UserDefineDialog::MenuHandler udlMenu;
	udlMenu._insert = [this](int cmdID, const wchar_t* name) { addUserDefineLangMenuItem(cmdID, name); };
	udlMenu._rename = [this](int cmdID, const wchar_t* name) { renameUserDefineLangMenuItem(cmdID, name); };
	udlMenu._remove = [this](int cmdID) { removeUserDefineLangMenuItem(cmdID); };
	udlMenu._renamed = [this](const wchar_t* newName, const wchar_t* oldName) {
		nppMessage(WM_RENAME_USERLANG, reinterpret_cast<uptr_t>(newName), reinterpret_cast<sptr_t>(oldName));
	};
	udlMenu._removed = [this](const wchar_t* name) { nppMessage(WM_REMOVE_USERLANG, 0, reinterpret_cast<sptr_t>(name)); };
	udlMenu._closed = [this]() {
		// upstream WM_CLOSE_USERDEFINE_DLG (when docked, the main splitter is hidden too)
		checkMenuItem(IDM_LANG_USER_DLG, false);
		if (_udlDock && _userDefineDlg->isDocked())
			_udlDock->hide();
	};
	udlMenu._dock = [this]() { dockUserDlg(); };     // upstream WM_DOCK_USERDEFINE_DLG
	udlMenu._undock = [this]() { undockUserDlg(); }; // upstream WM_UNDOCK_USERDEFINE_DLG
	_userDefineDlg->init(_mainEditView, std::move(udlMenu));
	_configStyleDlg = new WordStyleDlg(this); // upstream _configStyleDlg.init(_pPublicInterface->getHinst(), hwnd)
	_configStyleDlg->init([this](unsigned int message, uptr_t wParam, sptr_t lParam) {
		return nppMessage(message, wParam, lParam);
	});

	// Status bar: the same parts as upstream
	for (int i = 0; i < STATUSBAR_NB_SECTIONS; ++i)
	{
		_statusBarParts[i] = new QLabel(this);
		_statusBarParts[i]->setContentsMargins(6, 0, 6, 0);
		if (i == STATUSBAR_DOC_TYPE)
			statusBar()->addWidget(_statusBarParts[i], 1);
		else
			statusBar()->addPermanentWidget(_statusBarParts[i]);
	}

	buildMainMenu();
	changeMenuLang(); // the commands are translated as they are added, the menus here
	initPlugins(); // upstream: the plugins are loaded before the menu section, their menu after the Run menu

	// To notify plugins that toolbar icons can be registered
	notifyPluginsFromNpp(NPPN_TBMODIFICATION, 0);
	buildToolBar();
	placeIncrementalSearchBar();
	hideExcludedLanguages();
	setupColorSampleBitmapsOnMainMenuItems();

	// upstream getNameStrFromCmd reads the label of a command from the menu (GetMenuString)
	g_menuCommandNameResolver = [this](unsigned long id) {
		const QAction* action = actionFor(static_cast<int>(id));
		if (!action)
			return std::wstring();
		QString text = action->text();
		const qsizetype tab = text.indexOf(QLatin1Char('\t'));
		return (tab < 0 ? text : text.left(tab)).toStdWString();
	};

	// upstream: the menu bar, the status bar and the tab bars as the settings say (Preferences > General, Tab Bar)
	{
		const NppGUI& gui = nppParam.getNppGUI();
		menuBar()->setVisible(gui._menuBarShow);
		statusBar()->setVisible(gui._statusBarShow);
		_mainDocTab->applyTabStatus();
		_subDocTab->applyTabStatus();
	}
	// upstream: Alt or F10 shows a hidden menu bar until it is used (WM_SYSCOMMAND SC_KEYMENU)
	qApp->installEventFilter(this);
	connect(menuBar(), &QMenuBar::triggered, this, [this]() {
		if (!NppParameters::getInstance().getNppGUI()._menuBarShow)
			menuBar()->hide();
	});

	_mainMenuHandle = std::make_unique<QtNppMenu>(menuBar());

	// Add User Defined Languages Entry (upstream Notepad_plus::init)
	for (int i = 0, len = nppParam.getNbUserLang(); i < len; ++i)
	{
		const UserLangContainer* userLangContainer = nppParam.getULCFromIndex(i);
		addUserDefineLangMenuItem(IDM_LANG_USER + i + 1, userLangContainer->getName());
	}

	// Add external languages to menu (upstream Notepad_plus::init: the languages of the lexer plugins)
	for (int i = 0; i < nppParam.getNbExternalLang(); ++i)
		addExternalLangMenuItem(IDM_LANG_EXTERNAL + i, nppParam.getELCFromIndex(i)->_name.c_str());

	//
	// Initialize the default foreground & background color
	//
	if (const Style* pStyle = nppParam.getGlobalStylers().findByID(STYLE_DEFAULT))
	{
		nppParam.setCurrentDefaultFgColor(pStyle->_fgColor);
		nppParam.setCurrentDefaultBgColor(pStyle->_bgColor);
		drawAutocompleteColoursFromTheme(pStyle->_fgColor, pStyle->_bgColor);
	}

	// upstream Notepad_plus::init: the categories of the Shortcut Mapper, then the Scintilla keys
	// (Notepad_plus_Window::init: _scintaccelerator.updateKeys())
	updateCommandShortcuts();
	updateScintillaKeys();

	// Macro Menu, Run Menu
	initDynamicMenus();
	checkMacroState();

	//Main menu is loaded, now load editor context menu items
	if (_pluginsManager && _pluginsManager->getMenuHandle())
		_pluginsMenuHandle = std::make_unique<QtNppMenu>(_pluginsManager->getMenuHandle());
	nppParam.getContextMenuFromXmlTree(_mainMenuHandle.get(), _pluginsMenuHandle.get());

	//Main menu is loaded, now load tab context menu items
	nppParam.getContextMenuFromXmlTree(_mainMenuHandle.get(), _pluginsMenuHandle.get(), false);

	if (nppParam.hasCustomContextMenu())
	{
		_mainEditView->execute(SCI_USEPOPUP, SC_POPUP_NEVER);
		_subEditView->execute(SCI_USEPOPUP, SC_POPUP_NEVER);
	}

	// Update Scintilla context menu strings (translated)
	for (std::vector<MenuItemUnit>* items : { &nppParam.getContextMenuItems(), &nppParam.getTabContextMenuItems() })
	{
		for (MenuItemUnit& item : *items)
		{
			if (item._itemName.empty())
			{
				if (QAction* mainAction = actionFor(static_cast<int>(item._cmdID)))
					item._itemName = purgeMenuItemString(mainAction->text().toStdWString().c_str());
			}
		}
	}

	//Add recent files (upstream Notepad_plus::init)
	if (QAction* exitAction = actionFor(IDM_FILE_EXIT))
	{
		QMenu* hFileMenu = menuBar()->actions().at(0)->menu();
		_lastRecentFileList.initMenu(hFileMenu, IDM_FILEMENU_LASTONE + 1, exitAction, [this](int id) { command(id); }, nppParam.putRecentFileInSubMenu());
		const NppGUI& nppGUIForLrf = nppParam.getNppGUI();
		for (int i = 0, nbLRFile = nppParam.getNbLRFile(); i < nbLRFile; ++i)
		{
			std::wstring* stdStr = nppParam.getLRFile(i);
			if (!nppGUIForLrf._checkHistoryFiles || doesFileExist(stdStr->c_str()))
			{
				_lastRecentFileList.add(stdStr->c_str());
			}
		}
	}

	// Initial state of the checkable menu items (upstream: Notepad_plus::init, checkMenuItem calls)
	checkMenuItem(IDM_VIEW_WRAP, svp._doWrap);
	checkMenuItem(IDM_VIEW_TAB_SPACE, svp._whiteSpaceShow);
	checkMenuItem(IDM_VIEW_EOL, svp._eolShow);
	checkMenuItem(IDM_VIEW_ALL_CHARACTERS, svp._whiteSpaceShow && svp._eolShow && svp._npcShow && svp._ccUniEolShow);
	checkMenuItem(IDM_VIEW_NPC, svp._npcShow);
	checkMenuItem(IDM_VIEW_NPC_CCUNIEOL, svp._ccUniEolShow);
	checkMenuItem(IDM_VIEW_ZOOM_SYNC, svp._zoomSync);
	checkSyncState(); // upstream Notepad_plus::init
	checkMenuItem(IDM_VIEW_INDENT_GUIDE, svp._indentGuideLineShow);
	checkMenuItem(IDM_VIEW_WRAP_SYMBOL, svp._wrapSymbolShow);

	const NppGUI& nppGUI = nppParam.getNppGUI();
	resize(nppGUI._appPos.right > 200 ? nppGUI._appPos.right : 1100, nppGUI._appPos.bottom > 200 ? nppGUI._appPos.bottom : 750);

	notifyBufferActivated(_mainEditView->getCurrentBufferID(), MAIN_VIEW);
	_mainEditView->setFocus();

	// upstream WM_ACTIVATEAPP -> PostMessage(NPPM_INTERNAL_CHECKDOCSTATUS): check the files changed outside
	connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
		if (state == Qt::ApplicationActive)
			QMetaObject::invokeMethod(this, [this]() { checkDocStatus(); }, Qt::QueuedConnection);
	});

	if (nppGUI.isSnapshotMode())
		launchDocumentBackupTask();
}

void Notepad_plus::launchDocumentBackupTask()
{
	// Snapshot mode: periodic backup of the current document (upstream: backupDocument thread
	// posting NPPM_INTERNAL_SAVEBACKUP every _snapshotBackupTiming ms). NPLX: also restarts the timer after a change
	// of the period, and stops it when the snapshot mode is off (Preferences > Backup)
	const NppGUI& nppGUI = NppParameters::getInstance().getNppGUI();
	if (!_backupTimer)
	{
		_backupTimer = new QTimer(this);
		connect(_backupTimer, &QTimer::timeout, this, []() {
			if (NppParameters::getInstance().getNppGUI().isSnapshotMode())
				MainFileManager.backupCurrentBuffer();
		});
	}
	if (nppGUI.isSnapshotMode())
		_backupTimer->start(static_cast<int>(std::max<size_t>(nppGUI._snapshotBackupTiming, 1000)));
	else
		_backupTimer->stop();
}

// ============================================================================
// Menus (built from the upstream .rc menu: same structure and IDM_* ids)
// ============================================================================

QMenu* Notepad_plus::languageMenu() const
{
	// the menu holding "User Defined Language" (upstream MENUINDEX_LANGUAGE)
	const QAction* udlDlg = actionFor(IDM_LANG_USER_DLG);
	if (!udlDlg)
		return nullptr;
	for (QObject* p = udlDlg->parent(); p; p = p->parent())
	{
		if (auto* menu = qobject_cast<QMenu*>(p))
		{
			if (menu->parent() == menuBar())
				return menu;
		}
	}
	return nullptr;
}

void Notepad_plus::addUserDefineLangMenuItem(int cmdID, const wchar_t* name)
{
	// upstream: ::InsertMenu(hLangMenu, udlpos + i, MF_BYPOSITION, IDM_LANG_USER + i + 1, name) with
	// udlpos = the position of the last item of the Language menu
	QMenu* hLangMenu = languageMenu();
	if (!hLangMenu)
		return;
	QAction* action = new QAction(QString::fromWCharArray(name), hLangMenu);
	action->setData(cmdID);
	action->setCheckable(true);
	const QList<QAction*> actions = hLangMenu->actions();
	hLangMenu->insertAction(actions.isEmpty() ? nullptr : actions.last(), action);
	connect(action, &QAction::triggered, this, [this, cmdID, action]() {
		action->setChecked(!action->isChecked()); // Win32 semantics (see buildMainMenu)
		command(cmdID);
	});
	_actions.emplace(cmdID, action);
	_langActions[cmdID] = action;
}

void Notepad_plus::addExternalLangMenuItem(int cmdID, const char* name)
{
	// upstream: inserted in alphabetical order among the languages (after the first separator, under Normal Text),
	// in the letter's submenu when the language menu is compact
	QMenu* langMenu = languageMenu();
	if (!langMenu || cmdID > IDM_LANG_EXTERNAL_LIMIT)
		return;
	const QString label = QString::fromUtf8(name);
	QAction* action = new QAction(label, langMenu);
	action->setData(cmdID);
	action->setCheckable(true);
	connect(action, &QAction::triggered, this, [this, cmdID, action]() {
		action->setChecked(!action->isChecked()); // Win32 semantics (see buildMainMenu)
		command(cmdID);
	});

	auto plain = [](QString t) { return t.remove(QLatin1Char('&')); };
	QMenu* target = langMenu;
	QAction* before = nullptr;
	const QList<QAction*> actions = langMenu->actions();
	qsizetype i = 0;
	while (i < actions.size() && !actions[i]->isSeparator())
		++i;
	for (++i; i < actions.size(); ++i)
	{
		QAction* a = actions[i];
		if (a->isSeparator())
		{
			before = a;
			break;
		}
		const QString text = plain(a->text());
		if (a->menu() && text.size() == 1) // compact menu: a submenu per letter
		{
			if (text.compare(label.left(1), Qt::CaseInsensitive) == 0)
			{
				target = a->menu();
				before = nullptr;
				for (QAction* sub : target->actions())
				{
					if (plain(sub->text()).compare(label, Qt::CaseInsensitive) > 0)
					{
						before = sub;
						break;
					}
				}
				break;
			}
			if (text.compare(label.left(1), Qt::CaseInsensitive) > 0)
			{
				before = a;
				break;
			}
			continue;
		}
		if (text.compare(label, Qt::CaseInsensitive) > 0)
		{
			before = a;
			break;
		}
	}
	action->setParent(target);
	target->insertAction(before, action);
	_actions.emplace(cmdID, action);
	_langActions[cmdID] = action;
}

void Notepad_plus::renameUserDefineLangMenuItem(int cmdID, const wchar_t* name)
{
	// upstream: ::ModifyMenu(hMenu, IDM_LANG_USER + i, MF_BYCOMMAND, IDM_LANG_USER + i, newName)
	if (QAction* action = actionFor(cmdID))
		action->setText(QString::fromWCharArray(name));
}

void Notepad_plus::removeUserDefineLangMenuItem(int cmdID)
{
	// upstream: ::RemoveMenu(hMenu, IDM_LANG_USER + i, MF_BYCOMMAND); the other items keep their ids
	auto it = _langActions.find(cmdID);
	if (it == _langActions.end())
		return;
	QAction* action = it->second;
	_langActions.erase(it);
	_actions.erase(cmdID);
	delete action;
}

bool Notepad_plus::isMenuItemChecked(int itemID) const
{
	const QAction* action = actionFor(itemID);
	return action && action->isChecked();
}

bool Notepad_plus::isRemovedOnLinux(int id)
{
	return isRemovedOnLinuxImpl(id);
}

QAction* Notepad_plus::actionFor(int id) const
{
	auto it = _actions.find(id);
	return it == _actions.end() ? nullptr : it->second;
}

void Notepad_plus::changeMenuLang()
{
	// upstream NativeLangSpeaker::changeMenuLang: the menus by position (<Entries>, <SubEntries>), the commands by ID;
	// what the language does not translate gets its .rc text back
	const auto folderNames = _nativeLangSpeaker.getMenuFolderNames();
	for (QMenu* menu : menuBar()->findChildren<QMenu*>())
	{
		const QList<QVariant> pos = menu->property(menuPosProperty).toList();
		if (pos.isEmpty())
			continue;
		QString title = menu->property(rcTextProperty).toString();
		for (const auto& [menuPos, name] : folderNames)
		{
			const QList<QVariant> namePos = menuPos._y == -1 ? QList<QVariant>{ menuPos._x }
				: menuPos._z == -1 ? QList<QVariant>{ menuPos._x, menuPos._y }
				: QList<QVariant>{ menuPos._x, menuPos._y, menuPos._z };
			if (namePos == pos)
				title = QString::fromStdWString(name);
		}
		menu->setTitle(title);
	}

	for (const auto& [id, action] : _actions)
	{
		const QVariant rcText = action->property(rcTextProperty);
		if (!rcText.isValid())
			continue; // a macro, a Run command, a user defined language...
		QString text = QString::fromStdWString(_nativeLangSpeaker.getNativeLangMenuString(id, rcText.toString().toStdWString()));
		// a Scintilla command shows its shortcut after a tab (updateScintillaShortcuts)
		const qsizetype tab = action->text().indexOf(QLatin1Char('\t'));
		if (tab >= 0)
			text += action->text().mid(tab);
		action->setText(text);
	}
}

bool Notepad_plus::reloadLang()
{
	NppParameters& nppParam = NppParameters::getInstance();

	if (!nppParam.reloadLang())
		return false;

	NppXml::Document nativeLangDocRoot = nppParam.getNativeLang();
	if (nativeLangDocRoot == nullptr)
		return false;

	_nativeLangSpeaker.init(nativeLangDocRoot, true);

	nppParam.reloadContextMenuFromXmlTree(_mainMenuHandle.get(), _pluginsMenuHandle.get());

	changeMenuLang();

	_nativeLangSpeaker.resetShortcutMenuNameMap();
	updateCommandShortcuts();

	// NPLX: the tab context menu is built with its names (showTabContextMenu), so it is built again when shown
	_tabPopupMenu.destroy();

	// upstream: changePreferenceDlgLang, changeConfigLang, changeFindReplaceDlgLang, changeDlgLang of GoToLine, Run,
	// the hash dialogs, Run Macro, Incremental Search, Find characters in range, Column Editor, Debug Info and
	// changeUserDefineLang, for the dialogs already created
	nplx::retranslateDialogs();

	updateTrayIconMenu();
	return true;
}

void Notepad_plus::buildMainMenu()
{
	const NppGUI& nppGUI = NppParameters::getInstance().getNppGUI();

	// Default shortcuts (upstream winKeyDefs in Parameters.cpp, as modified by shortcuts.xml)
	std::multimap<int, QKeySequence> shortcuts;
	for (const CommandShortcut& csc : NppParameters::getInstance().getUserShortcuts())
	{
		if (csc.isEnabled())
			shortcuts.emplace(static_cast<int>(csc.getID()), nplx::keyComboToKeySequence(csc.getKeyCombo()));
	}

	std::vector<QMenu*> menuStack;
	int languageMenuCount = 0;
	int skipDepth = 0;
	// NPLX: the upstream (Win32) position of each entry, counting the items removed on Linux, so that a menu can be
	// found by its MenuPosition (changeMenuLang)
	std::vector<int> nextPos{ 0 };
	QList<QVariant> menuPos;

	for (const NppMenuDef& def : g_mainMenuDef)
	{
		const bool topLevel = menuStack.empty();

		if (skipDepth > 0)
		{
			if (def._kind == NppMenuDef::PopupBegin)
				++skipDepth;
			else if (def._kind == NppMenuDef::PopupEnd)
				--skipDepth;
			continue;
		}

		switch (def._kind)
		{
			case NppMenuDef::PopupBegin:
			{
				const QString text = QString::fromWCharArray(def._text);
				if (topLevel)
				{
					// The .rc has two Language menus: flat and grouped by letter (upstream removes one at init)
					if (text == QStringLiteral("&Language"))
					{
						++languageMenuCount;
						const bool isCompactMenu = (languageMenuCount == 2);
						if (isCompactMenu != nppGUI._isLangMenuCompact)
						{
							skipDepth = 1;
							continue;
						}
					}
					// The tab-bar shortcut entries right of the menu bar ("+", "▼", "✕") are not used in Qt
					if (text == QStringLiteral("▼"))
					{
						skipDepth = 1;
						continue;
					}
					menuStack.push_back(menuBar()->addMenu(text));
				}
				else
				{
					menuStack.push_back(menuStack.back()->addMenu(QString::fromWCharArray(linuxPopupText(def._text))));
				}
				menuPos.push_back(nextPos.back()++);
				nextPos.push_back(0);
				menuStack.back()->setProperty(menuPosProperty, menuPos);
				menuStack.back()->setProperty(rcTextProperty, menuStack.back()->title());
				break;
			}

			case NppMenuDef::PopupEnd:
				if (!menuStack.empty())
				{
					menuPos.pop_back();
					nextPos.pop_back();
					// NPLX: no trailing separator once Windows-only items are removed
					const QList<QAction*> items = menuStack.back()->actions();
					if (!items.isEmpty() && items.last()->isSeparator())
						menuStack.back()->removeAction(items.last());
					menuStack.pop_back();
				}
				break;

			case NppMenuDef::Separator:
				if (!menuStack.empty())
				{
					++nextPos.back();
					// NPLX: no doubled separator once Windows-only items are removed
					const QList<QAction*> items = menuStack.back()->actions();
					if (!items.isEmpty() && !items.last()->isSeparator())
						menuStack.back()->addSeparator();
				}
				break;

			case NppMenuDef::Item:
			{
				if (topLevel) // right-aligned tab-bar shortcuts, see above
					break;
				++nextPos.back();
				if (isRemovedOnLinuxImpl(def._id))
					break;

				// Localised label (nativeLang.xml), falling back to the .rc text
				const wchar_t* linuxText = linuxMenuText(def._id);
				const wstring rcText = linuxText ? linuxText : def._text;
				const wstring label = _nativeLangSpeaker.getNativeLangMenuString(def._id, rcText);
				QAction* action = menuStack.back()->addAction(QString::fromStdWString(label));
				action->setData(def._id);
				action->setProperty(rcTextProperty, QString::fromStdWString(rcText));

				QList<QKeySequence> keys;
				for (auto [it, end] = shortcuts.equal_range(def._id); it != end; ++it)
					keys.push_back(it->second);
				if (!keys.isEmpty())
					action->setShortcuts(keys);

				if (!isCommandPorted(def._id) || (def._flags & NppMenuDef::Grayed))
				{
					action->setEnabled(false);
					if (!(def._flags & NppMenuDef::Grayed))
						action->setToolTip(tr("Not yet ported to NotePadLX"));
				}

				const int id = def._id;
				connect(action, &QAction::triggered, this, [this, id, action]() {
					// NPLX: a Win32 menu item keeps its check mark until the command sets it (checkMenuItem);
					// QAction toggles it first, so restore the state the command expects to read
					if (action->isCheckable())
						action->setChecked(!action->isChecked());
					command(id);
				});
				_actions.emplace(id, action);
				if (id >= IDM_LANG && id < IDM_LANG + 400)
				{
					action->setCheckable(true);
					_langActions[id] = action;
				}
				break;
			}
		}
	}

	for (QMenu* menu : menuBar()->findChildren<QMenu*>())
		menu->setToolTipsVisible(true);

	// NPLX: the commands without a menu item still have their shortcuts (upstream: the accelerator table built from
	// all the shortcuts, e.g. Ctrl+Tab = IDC_NEXT_DOC); see updateShortcuts
	updateShortcuts();

	// upstream WM_INITMENUPOPUP -> WindowsMenu::initPopupMenu: the document list of the Window menu
	if (const QAction* windowsAction = actionFor(IDM_WINDOW_WINDOWS))
	{
		for (QObject* p = windowsAction->parent(); p; p = p->parent())
		{
			if (auto* windowMenu = qobject_cast<QMenu*>(p))
			{
				connect(windowMenu, &QMenu::aboutToShow, this, [this, windowMenu]() { initWindowsMenu(windowMenu); });
				break;
			}
		}
	}

	// Checkable items
	for (int id : { IDM_VIEW_WRAP, IDM_VIEW_TAB_SPACE, IDM_VIEW_EOL, IDM_VIEW_ALL_CHARACTERS, IDM_VIEW_INDENT_GUIDE,
	                IDM_VIEW_WRAP_SYMBOL, IDM_EDIT_TOGGLEREADONLY,
	                IDM_FORMAT_ANSI, IDM_FORMAT_AS_UTF_8, IDM_FORMAT_UTF_8, IDM_FORMAT_UTF_16BE, IDM_FORMAT_UTF_16LE,
	                IDM_FORMAT_TODOS, IDM_FORMAT_TOUNIX, IDM_FORMAT_TOMAC })
	{
		for (auto [it, end] = _actions.equal_range(id); it != end; ++it)
			it->second->setCheckable(true);
	}
}

void Notepad_plus::buildToolBar()
{
	// Same buttons and order as upstream toolBarIcons[]. NPLX: the icons are the NotePadLX set
	// (resources/nplx-icons, same names as upstream), drawn for the theme; the disabled state is generated.
	struct ToolBarButton { int _cmdID; const char* _icon; bool _hasDisabledIcon; };
	static constexpr ToolBarButton toolBarIcons[] = {
		{ IDM_FILE_NEW, "new", false }, { IDM_FILE_OPEN, "open", false }, { IDM_FILE_SAVE, "save", true },
		{ IDM_FILE_SAVEALL, "saveall", true }, { IDM_FILE_CLOSE, "close", false }, { IDM_FILE_CLOSEALL, "closeall", false },
		{ IDM_FILE_PRINT, "print", false },
		{ 0, nullptr, false },
		{ IDM_EDIT_CUT, "cut", true }, { IDM_EDIT_COPY, "copy", true }, { IDM_EDIT_PASTE, "paste", true },
		{ 0, nullptr, false },
		{ IDM_EDIT_UNDO, "undo", true }, { IDM_EDIT_REDO, "redo", true },
		{ 0, nullptr, false },
		{ IDM_SEARCH_FIND, "find", false }, { IDM_SEARCH_REPLACE, "findrep", false },
		{ 0, nullptr, false },
		{ IDM_VIEW_ZOOMIN, "zoomIn", false }, { IDM_VIEW_ZOOMOUT, "zoomOut", false },
		{ 0, nullptr, false },
		{ IDM_VIEW_SYNSCROLLV, "syncV", true }, { IDM_VIEW_SYNSCROLLH, "syncH", true },
		{ 0, nullptr, false },
		{ IDM_VIEW_WRAP, "wrap", false }, { IDM_VIEW_ALL_CHARACTERS, "allChars", false }, { IDM_VIEW_INDENT_GUIDE, "indentGuide", false },
		{ 0, nullptr, false },
		{ IDM_LANG_USER_DLG, "udl", false }, { IDM_VIEW_DOC_MAP, "docMap", false }, { IDM_VIEW_DOCLIST, "docList", false },
		{ IDM_VIEW_FUNC_LIST, "funcList", false }, { IDM_VIEW_FILEBROWSER, "fileBrowser", false },
		{ 0, nullptr, false },
		{ IDM_VIEW_MONITORING, "monitoring", true },
		{ 0, nullptr, false },
		{ IDM_MACRO_STARTRECORDINGMACRO, "startrecord", true }, { IDM_MACRO_STOPRECORDINGMACRO, "stoprecord", true },
		{ IDM_MACRO_PLAYBACKRECORDEDMACRO, "playrecord", true }, { IDM_MACRO_RUNMULTIMACRODLG, "playrecord_m", true },
		{ IDM_MACRO_SAVECURRENTMACRO, "saverecord", true },
	};

	_toolBar = addToolBar(tr("Tool Bar"));
	_toolBar->setObjectName(QStringLiteral("mainToolBar"));
	_toolBar->setMovable(false);
	// upstream Notepad_plus::init: the icons of the current mode (dark or light)
	NppParameters::getInstance().getNppGUI()._tbIconInfo = NppDarkMode::getToolbarIconInfo();
	applyToolbarIconSet();

	for (const ToolBarButton& b : toolBarIcons)
	{
		if (b._cmdID == 0)
		{
			_toolBar->addSeparator();
			continue;
		}
		QAction* action = actionFor(b._cmdID);
		if (!action)
			continue;

		action->setIcon(nplx::style::toolbarIcon(QString::fromLatin1(b._icon)));
		action->setIconVisibleInMenu(false); // upstream menus have no icons
		_toolBar->addAction(action);
	}

	addPluginToolbarButtons(); // upstream registerDynBtn: the plugin buttons registered on NPPN_TBMODIFICATION

	_toolBar->setVisible(NppParameters::getInstance().getNppGUI()._toolbarShow);
}

void Notepad_plus::placeIncrementalSearchBar()
{
	// upstream addToRebar(nppGUI._incrementalSearchBarAtTop ? &_rebarTop : &_rebarBottom): a row of its own, below the
	// toolbar or above the status bar
	const bool atTop = NppParameters::getInstance().getNppGUI()._incrementalSearchBarAtTop;
	const bool isShown = _incrementFindBar && _incrementFindBar->isVisible();
	if (!_incrementFindBar)
	{
		_incrementFindBar = new QToolBar(tr("Incremental Search"), this);
		_incrementFindBar->setObjectName(QStringLiteral("incrementalSearchBar"));
		_incrementFindBar->setMovable(false);
		_incrementFindBar->setFloatable(false);
		_incrementFindBar->toggleViewAction()->setVisible(false);
		_incrementFindBar->addWidget(_incrementFindDlg);
		_incrementFindDlg->setHost(_incrementFindBar);
	}
	else
	{
		removeToolBar(_incrementFindBar);
		removeToolBarBreak(_incrementFindBar);
	}
	const Qt::ToolBarArea area = atTop ? Qt::TopToolBarArea : Qt::BottomToolBarArea;
	if (atTop)
		addToolBarBreak(area);
	addToolBar(area, _incrementFindBar);
	_incrementFindBar->setVisible(isShown);
	if (isShown)
		_incrementFindDlg->display(true);
}

void Notepad_plus::checkMenuItem(int itemID, bool willBeChecked)
{
	for (auto [it, end] = _actions.equal_range(itemID); it != end; ++it)
	{
		it->second->setCheckable(true);
		it->second->setChecked(willBeChecked);
	}
}

void Notepad_plus::enableCommand(int cmdID, bool doEnable)
{
	for (auto [it, end] = _actions.equal_range(cmdID); it != end; ++it)
		it->second->setEnabled(doEnable && isCommandPorted(cmdID));
}

void Notepad_plus::checkLangsMenu(int id)
{
	Buffer* curBuf = _pEditView->getCurrentBuffer();
	if (id == -1)
	{
		id = NppParameters::getInstance().langTypeToCommandID(curBuf->getLangType());
		if (id == IDM_LANG_USER)
		{
			if (curBuf->isUserDefineLangExt())
			{
				const wchar_t *userLangName = curBuf->getUserDefineLangName();

				for (int i = IDM_LANG_USER + 1 ; i <= IDM_LANG_USER_LIMIT ; ++i)
				{
					const QAction* udlAction = actionFor(i);
					if (udlAction && udlAction->text().toStdWString() == userLangName)
					{
						id = i;
						break;
					}
				}
			}
		}
	}
	for (auto& [langId, action] : _langActions)
		action->setChecked(langId == id);
}

void Notepad_plus::checkUnicodeMenuItems()
{
	Buffer* buf = _pEditView->getCurrentBuffer();
	UniMode um = buf->getUnicodeMode();
	int encoding = buf->getEncoding();

	int id = -1;
	switch (um)
	{
		case uniUTF8: id = IDM_FORMAT_UTF_8; break;
		case uni16BE: id = IDM_FORMAT_UTF_16BE; break;
		case uni16LE: id = IDM_FORMAT_UTF_16LE; break;
		case uniUTF8_NoBOM: id = IDM_FORMAT_AS_UTF_8; break;
		case uni8Bit: id = IDM_FORMAT_ANSI; break;
		default: id = -1;
	}
	if (encoding != -1)
		id = -1;

	for (int formatId : { IDM_FORMAT_ANSI, IDM_FORMAT_AS_UTF_8, IDM_FORMAT_UTF_8, IDM_FORMAT_UTF_16BE, IDM_FORMAT_UTF_16LE })
		checkMenuItem(formatId, formatId == id);

	// upstream: CheckMenuRadioItem(IDM_FORMAT_ENCODE, IDM_FORMAT_ENCODE_END, <the character set's item>)
	const int charsetId = (encoding != -1) ? EncodingMapper::getInstance().getIndexFromEncoding(encoding) : -1;
	for (int formatId = IDM_FORMAT_ENCODE; formatId <= IDM_FORMAT_ENCODE_END; ++formatId)
		checkMenuItem(formatId, charsetId != -1 && formatId == IDM_FORMAT_ENCODE + charsetId);

	// NPLX: ANSI means "the locale code page"; on a UTF-8 system upstream disables it too
	enableCommand(IDM_FORMAT_ANSI, !NppParameters::getInstance().isCurrentSystemCodepageUTF8());
}

void Notepad_plus::checkDocState()
{
	Buffer* curBuf = _pEditView->getCurrentBuffer();

	bool isCurrentDirty = curBuf->isDirty();
	bool isSeveralDirty = isCurrentDirty;
	bool isFileExisting = doesFileExist(curBuf->getFullPathName());
	if (!isCurrentDirty)
	{
		for (size_t i = 0; i < MainFileManager.getNbBuffers(); ++i)
		{
			if (MainFileManager.getBufferByIndex(i)->isDirty())
			{
				isSeveralDirty = true;
				break;
			}
		}
	}

	bool isCurrentUntitled = curBuf->isUntitled();
	enableCommand(IDM_FILE_SAVE, isCurrentDirty);
	enableCommand(IDM_FILE_SAVEALL, isSeveralDirty);
	enableCommand(IDM_FILE_RELOAD, !isCurrentUntitled);
	enableCommand(IDM_FILE_OPEN_FOLDER, isFileExisting);
	enableCommand(IDM_FILE_OPEN_DEFAULT_VIEWER, isFileExisting);

	enableCommand(IDM_VIEW_GOTO_NEW_INSTANCE, !(isCurrentDirty || isCurrentUntitled));
	enableCommand(IDM_VIEW_LOAD_IN_NEW_INSTANCE, !(isCurrentDirty || isCurrentUntitled));

	checkMenuItem(IDM_EDIT_TOGGLEREADONLY, curBuf->getUserReadOnly());
	_pEditView->execute(SCI_SETREADONLY, curBuf->isReadOnly());

	if (_pAnsiCharPanel)
		_pAnsiCharPanel->switchEncoding();
}

void Notepad_plus::checkModifiedDocument(bool bCheckOnlyCurrentBuffer)
{
	//this will trigger buffer updates. If the status changes, Notepad++ will be informed and can do its magic
	MainFileManager.checkFilesystemChanges(bCheckOnlyCurrentBuffer);
}

bool Notepad_plus::checkDocStatus()
{
	const NppGUI& nppgui = NppParameters::getInstance().getNppGUI();
	if (nppgui._fileAutoDetection != cdDisabled)
	{
		bool bCheckOnlyCurrentBuffer = (nppgui._fileAutoDetection & cdEnabled4CurrentFile) ? true : false;
		checkModifiedDocument(bCheckOnlyCurrentBuffer);
		return true;
	}
	return false;
}

// ============================================================================
// Views
// ============================================================================

bool Notepad_plus::viewVisibleConst(int whichOne) const
{
	QWidget* container = (whichOne == MAIN_VIEW) ? _mainContainer : _subContainer;
	return container && !container->isHidden();
}

bool Notepad_plus::viewVisible(int whichOne)
{
	return viewVisibleConst(whichOne);
}

int Notepad_plus::switchEditViewTo(int gid)
{
	if (_activeView == gid)
		return gid;

	if (!viewVisible(gid))
		return _activeView;

	int oldView = _activeView;
	_activeView = gid;
	_pDocTab = (gid == MAIN_VIEW) ? _mainDocTab : _subDocTab;
	_pNonDocTab = (gid == MAIN_VIEW) ? _subDocTab : _mainDocTab;
	_pEditView = (gid == MAIN_VIEW) ? _mainEditView : _subEditView;
	_pNonEditView = (gid == MAIN_VIEW) ? _subEditView : _mainEditView;
	DocTabView::setFocusedTabBar(_pDocTab);

	UserDefineDialog::setScintilla(_pEditView); // upstream _pEditView->beSwitched()

	if (_pDocMap)
	{
		_pDocMap->initWrapMap();
	}

	if (!_pEditView->hasFocus())
		_pEditView->setFocus();

	notifyBufferActivated(_pEditView->getCurrentBufferID(), currentView());
	return oldView;
}

void Notepad_plus::showView(int whichOne)
{
	if (viewVisible(whichOne))
		return;
	(whichOne == MAIN_VIEW ? _mainContainer : _subContainer)->show();
}

bool Notepad_plus::canHideView(int whichOne)
{
	if (!viewVisible(whichOne))
		return false;	//cannot hide hidden view
	if (!bothActive())
		return false;	//cannot hide only window
	DocTabView* tabToCheck = (whichOne == MAIN_VIEW) ? _mainDocTab : _subDocTab;
	Buffer* buf = MainFileManager.getBufferByID(tabToCheck->getBufferByIndex(0));
	bool canHide = ((tabToCheck->nbItem() == 1) && !buf->isDirty() && buf->isUntitled());
	return canHide;
}

void Notepad_plus::hideView(int whichOne)
{
	if (!(bothActive()))	//cannot close if not both views visible
		return;

	(whichOne == MAIN_VIEW ? _mainContainer : _subContainer)->hide();
	switchEditViewTo(otherFromView(whichOne));
}

bool Notepad_plus::isEmpty()
{
	if (bothActive()) return false;

	DocTabView* tabToCheck = viewVisible(MAIN_VIEW) ? _mainDocTab : _subDocTab;

	Buffer* buf = MainFileManager.getBufferByID(tabToCheck->getBufferByIndex(0));
	bool isEmpty = ((tabToCheck->nbItem() == 1) && !buf->isDirty() && buf->isUntitled());
	return isEmpty;
}

Buffer* Notepad_plus::getCurrentBuffer()
{
	return _pEditView->getCurrentBuffer();
}

void Notepad_plus::syncZoom()
{
	const ScintillaViewParams& svp = NppParameters::getInstance().getSVP();
	if (svp._zoomSync)
		_pNonEditView->execute(SCI_SETZOOM, _pEditView->execute(SCI_GETZOOM));
}

bool Notepad_plus::noOpenedDoc() const
{
	if (_mainDocTab->isVisible() && _subDocTab->isVisible())
		return false;
	if (_pDocTab->nbItem() == 1)
	{
		BufferID buffer = _pDocTab->getBufferByIndex(0);
		Buffer * buf = MainFileManager.getBufferByID(buffer);
		if (!buf->isDirty() && buf->isUntitled())
			return true;
	}
	return false;
}

void Notepad_plus::docOpenInNewInstance(FileTransferMode mode, int x, int y)
{
	BufferID bufferID = _pEditView->getCurrentBufferID();
	Buffer * buf = MainFileManager.getBufferByID(bufferID);
	if (buf->isUntitled() || buf->isDirty())
		return;

	// upstream: "<notepad++.exe>" "$(FULL_CURRENT_PATH)" -multiInst -nosession [-x -y] [-l] -n -c, run by Command
	std::vector<wstring> args = { buf->getFullPathName(), L"-multiInst", L"-nosession" };

	// NPLX: Wayland compositors place a new window themselves, the position is only a hint
	if (x)
		args.push_back(L"-x" + std::to_wstring(x));
	if (y)
		args.push_back(L"-y" + std::to_wstring(y));

	LangType lt = buf->getLangType();

	// In case of UDL, "-lLANG" argument part is ignored.
	// We let new instance detect the user lang type via file extension -
	// it works in the most of case, except if user applies an UDL manually.
	// For example,  this workaround won't work under the following situation:
	// user applies Markdown to a file named "myMarkdown.abc".
	if (lt != L_USER)
		args.push_back(wstring(L"-l") + ScintillaEditView::_langNameInfoArray[lt]._langName);
	args.push_back(L"-n" + std::to_wstring(_pEditView->getCurrentLineNumber() + 1));
	args.push_back(L"-c" + std::to_wstring(_pEditView->getCurrentColumnNumber() + 1));

	const wstring nppName = QCoreApplication::applicationFilePath().toStdWString(); // upstream GetModuleFileName
	if (!nplx::uiServices() || !nplx::uiServices()->startDetached(nppName, args))
		return;

	if (mode == TransferMove)
	{
		doClose(bufferID, currentView());
		if (noOpenedDoc())
			close(); // upstream WM_CLOSE
	}
}

void Notepad_plus::tabDroppedOutside(const QPoint& p, bool isInCtrlStat)
{
	// upstream TCN_TABDROPPEDOUTSIDE: on the same view, the Move / Clone to Other View menu; on the other view, the
	// document goes there; outside of the window, a new instance. NPLX: another NotePadLX window cannot be found under
	// the mouse on Wayland, so a drop outside of this window always opens a new instance
	QWidget* hWin = QApplication::widgetAt(p);
	auto isIn = [hWin](QWidget* w) { return hWin && w && (hWin == w || w->isAncestorOf(hWin)); };

	if (isIn(_pEditView)) // In the same view group
	{
		QMenu menu(this);
		menu.addAction(QStringLiteral("Move to Other View"), this, [this]() { command(IDM_VIEW_GOTO_ANOTHER_VIEW); });
		menu.addAction(QStringLiteral("Clone to Other View"), this, [this]() { command(IDM_VIEW_CLONE_TO_ANOTHER_VIEW); });
		menu.exec(p);
	}
	else if (isIn(_pNonDocTab) || isIn(_pNonEditView)) // In the another view group
	{
		docGotoAnotherEditView(isInCtrlStat ? TransferClone : TransferMove);
	}
	else // Drop outside of current NotePadLX
	{
		const QPoint local = mapFromGlobal(p);
		if (rect().contains(local))
			return; // Do nothing

		docOpenInNewInstance(isInCtrlStat ? TransferClone : TransferMove, p.x(), p.y());
	}
}

void Notepad_plus::docGotoAnotherEditView(FileTransferMode mode)
{
	// Test if it's only doc to transfer on the hidden view
	// If so then do nothing
	if (mode == TransferMove)
	{
		if (_pDocTab->nbItem() == 1)
		{
			if (!viewVisible(otherView())) return;
		}
	}

	//First put the doc in the other view if not present (if it is, activate it).
	//Then if needed close in the original tab
	BufferID current = _pEditView->getCurrentBufferID();
	Buffer* buf = MainFileManager.getBufferByID(current);

	int viewToGo = otherView();
	int indexFound = _pNonDocTab->getIndexByBuffer(current);
	if (indexFound != -1)	//activate it
	{
		activateBuffer(current, otherView());
	}
	else	//open the document, also copying the position
	{
		// If both the views are visible then first save the position of non-edit view
		// So that moving document between views does not lose caret position
		if (viewVisible(currentView()) && viewVisible(otherView()))
		{
			_pNonEditView->saveCurrentPos();
		}

		loadBufferIntoView(current, viewToGo);

		_pEditView->saveCurrentPos();	//allow copying of position
		buf->setPosition(buf->getPosition(_pEditView), _pNonEditView);
		_pNonEditView->restoreCurrentPosPreStep();	//set position
		activateBuffer(current, viewToGo);
	}

	//Open the view if it was hidden
	if (!viewVisible(viewToGo))
	{
		showView(viewToGo);
	}

	bool monitoringWasOn = false;

	//Close the document if we transfered the document instead of cloning it
	if (mode == TransferMove)
	{
		monitoringWasOn = buf->isMonitoringOn();

		//just close the activate document, since thats the one we moved (no search)
		doClose(_pEditView->getCurrentBufferID(), currentView());
	} // else it was cone, so leave it

	//Activate the other view since thats where the document went
	switchEditViewTo(viewToGo);

	if (buf->isPinned())
	{
		buf->setPinned(false);
		_pDocTab->tabToStart();
		buf->setPinned(true);
		_pDocTab->updatePinButtons();
	}

	if (monitoringWasOn)
	{
		command(IDM_VIEW_MONITORING);
	}

	if (_pDocumentListPanel != nullptr)
	{
		_pDocumentListPanel->setItemColor(buf);
	}
}

void Notepad_plus::tabPinned(DocTabView* docTab, int index)
{
	// upstream TCN_TABPINNED: a pinned tab goes after the other pinned tabs, an unpinned one before the other
	// unpinned tabs
	BufferID bufferToBePinned = docTab->getBufferByIndex(static_cast<size_t>(index));
	if (bufferToBePinned == BUFFER_INVALID)
		return;
	Buffer * buf = MainFileManager.getBufferByID(bufferToBePinned);

	bool isPinned = buf->isPinned();
	if (!isPinned)
		docTab->tabToStart(index);
	else
		docTab->tabToEnd(index);

	buf->setPinned(!isPinned);
	docTab->updatePinButtons();
}

// ============================================================================
// Buffers in views (Notepad_plus.cpp)
// ============================================================================

void Notepad_plus::loadBufferIntoView(BufferID id, int whichOne, bool dontClose)
{
	DocTabView* tabToOpen = (whichOne == MAIN_VIEW) ? _mainDocTab : _subDocTab;
	ScintillaEditView* viewToOpen = (whichOne == MAIN_VIEW) ? _mainEditView : _subEditView;

	//check if buffer exists
	int index = tabToOpen->getIndexByBuffer(id);
	if (index != -1)	//already open, done
		return;

	BufferID idToClose = BUFFER_INVALID;
	//Check if the tab has a single clean buffer. Close it if so
	if (!dontClose && tabToOpen->nbItem() == 1)
	{
		idToClose = tabToOpen->getBufferByIndex(0);
		Buffer* buf = MainFileManager.getBufferByID(idToClose);
		if (buf->isDirty() || !buf->isUntitled())
		{
			idToClose = BUFFER_INVALID;
		}
	}

	MainFileManager.addBufferReference(id, viewToOpen);

	//close clean doc. Use special logic to prevent flicker of tab showing then hiding
	if (idToClose != BUFFER_INVALID)
	{
		tabToOpen->setBuffer(0, id);	//index 0 since only one open
		activateBuffer(id, whichOne);	//activate. DocTab already activated but not a problem
		MainFileManager.closeBuffer(idToClose, viewToOpen);	//delete the buffer
		if (_pDocumentListPanel)
			_pDocumentListPanel->closeItem(idToClose, whichOne);
	}
	else
	{
		tabToOpen->addBuffer(id);
	}
}

bool Notepad_plus::removeBufferFromView(BufferID id, int whichOne)
{
	DocTabView* tabToClose = (whichOne == MAIN_VIEW) ? _mainDocTab : _subDocTab;
	ScintillaEditView* viewToClose = (whichOne == MAIN_VIEW) ? _mainEditView : _subEditView;

	//check if buffer exists
	int index = tabToClose->getIndexByBuffer(id);
	if (index == -1)        //doesn't exist, done
		return false;

	Buffer* buf = MainFileManager.getBufferByID(id);

	//Cannot close doc if last and clean and not renamed
	if (tabToClose->nbItem() == 1)
	{
		wstring newTitle = ((NppParameters::getInstance()).getNativeLangSpeaker())->getLocalizedStrFromID("tab-untitled-string", UNTITLED_STR);
		wstring bufFileName = buf->getFullPathName();
		if (!buf->isDirty() && buf->isUntitled() && bufFileName.starts_with(newTitle.c_str()))
		{
			return false;
		}
	}

	int active = tabToClose->getCurrentTabIndex();
	if (active == index) //need an alternative (close real doc, put empty one back)
	{
		if (tabToClose->nbItem() == 1)  //need alternative doc, add new one. Use special logic to prevent flicker of adding new tab then closing other
		{
			BufferID newID = MainFileManager.newEmptyDocument();
			MainFileManager.addBufferReference(newID, viewToClose);
			tabToClose->setBuffer(0, newID);        //can safely use id 0, last (only) tab open
			activateBuffer(newID, whichOne);        //activate. DocTab already activated but not a problem
		}
		else
		{
			int toActivate = 0;
			//activate next doc, otherwise prev if not possible
			if (size_t(active) == tabToClose->nbItem() - 1) //prev
			{
				toActivate = active - 1;
			}
			else
			{
				toActivate = active;    //activate the 'active' index. Since we remove the tab first, the indices shift (on the right side)
			}

			if (NppParameters::getInstance().getNppGUI()._styleMRU)
			{
				// After closing a file choose the file to activate based on MRU list and not just last file in the list.
				TaskListInfo taskListInfo;
				this->taskListInfo(&taskListInfo, false); // upstream WM_GETTASKLISTINFO
				size_t i, n = taskListInfo._tlfsLst.size();
				for (i = 0; i < n; i++)
				{
					const TaskLstFnStatus& tfs = taskListInfo._tlfsLst[i];
					if (tfs._iView != whichOne || tfs._bufID == id)
						continue;
					toActivate = tfs._docIndex >= active ? tfs._docIndex - 1 : tfs._docIndex;
					break;
				}
			}

			tabToClose->deletItemAt((size_t)index); //delete first
			_isFolding = true; // So we can ignore events while folding is taking place
			activateBuffer(tabToClose->getBufferByIndex(toActivate), whichOne);     //then activate. The prevent jumpy tab behaviour
			_isFolding = false;
		}
	}
	else
	{
		tabToClose->deletItemAt((size_t)index);
	}

	MainFileManager.closeBuffer(id, viewToClose);
	return true;
}

bool Notepad_plus::activateBuffer(BufferID id, int whichOne, bool forceApplyHilite)
{
	const NppGUI& nppGui = NppParameters::getInstance().getNppGUI();
	bool isSnapshotMode = nppGui.isSnapshotMode();
	if (isSnapshotMode)
	{
		// Before switching off, synchronize backup file
		MainFileManager.backupCurrentBuffer();
	}

	Buffer* pBuf = MainFileManager.getBufferByID(id);
	bool reload = pBuf->getNeedReload();
	if (reload)
	{
		MainFileManager.reloadBuffer(id);
		pBuf->setNeedReload(false);
	}

	if (whichOne == MAIN_VIEW)
	{
		if (_mainDocTab->activateBuffer(id))	//only activate if possible
		{
			_isFolding = true;
			_mainEditView->activateBuffer(id, forceApplyHilite);
			_isFolding = false;
		}
		else
			return false;
	}
	else
	{
		if (_subDocTab->activateBuffer(id))
		{
			_isFolding = true;
			_subEditView->activateBuffer(id, forceApplyHilite);
			_isFolding = false;
		}
		else
			return false;
	}

	notifyBufferActivated(id, whichOne);

	return true;
}

bool Notepad_plus::switchToFile(BufferID id)
{
	int i = 0;
	int iView = currentView();
	if (id == BUFFER_INVALID)
		return false;

	if ((i = _pDocTab->getIndexByBuffer(id)) != -1)
	{
		iView = currentView();
	}
	else if ((i = _pNonDocTab->getIndexByBuffer(id)) != -1)
	{
		iView = otherView();
	}

	if (i != -1)
	{
		switchEditViewTo(iView);
		activateBuffer(id, currentView());
		return true;
	}
	return false;
}

void Notepad_plus::notifyBufferActivated(BufferID bufid, int view)
{
	Buffer* buf = MainFileManager.getBufferByID(bufid);
	buf->increaseRecentTag();

	if (view == MAIN_VIEW)
	{
		_autoCompleteMain->setLanguage(buf->getLangType());
		_mainEditView->maintainStateForNpc();
	}
	else if (view == SUB_VIEW)
	{
		_autoCompleteSub->setLanguage(buf->getLangType());
		_subEditView->maintainStateForNpc();
	}

	if (view != currentView())
		return;	//don't care if another view did something

	checkDocState();
	checkLangsMenu(-1);
	setLangStatus(buf->getLangType());
	updateStatusBar();
	checkUnicodeMenuItems();
	setUniModeText();
	setDisplayFormat(buf->getEolFormat());
	setTitle();

	const NppGUI& nppGui = NppParameters::getInstance().getNppGUI();
	bool isCurrBuffDetection = (nppGui._fileAutoDetection & cdEnabled4CurrentFile) ? true : false;
	bool reload = buf->getNeedReload();
	if (!reload && isCurrBuffDetection)
	{
		// Buffer has been activated, now check for file modification
		// If enabled for current buffer
		buf->checkFileState();
	}

	_linkTriggered = true;

	// check if possible IncrementalSearch does not need reset
	if (_incrementFindDlg && _incrementFindDlg->isVisibleBar())
		_incrementFindDlg->reInitCount();

	if (_pDocMap && (!_pDocMap->isClosed()) && _pDocMap->isVisible())
	{
		_pDocMap->reloadMap();
		_pDocMap->setSyntaxHiliting();
	}

	notifyPluginsFromNpp(NPPN_BUFFERACTIVATED, reinterpret_cast<uptr_t>(bufid));

	if (_pDocumentListPanel)
	{
		_pDocumentListPanel->activateItem(bufid, currentView());
	}

	if (_pFuncList && (!_pFuncList->isClosed()) && _pFuncList->isVisible())
	{
		_pFuncList->reload();
	}
}

void Notepad_plus::notifyBufferChanged(Buffer* buffer, int mask)
{
	NppParameters& nppParam = NppParameters::getInstance();
	const NppGUI& nppGUI = nppParam.getNppGUI();

	_mainEditView->bufferUpdated(buffer, mask);
	_subEditView->bufferUpdated(buffer, mask);
	_mainDocTab->bufferUpdated(buffer, mask);
	_subDocTab->bufferUpdated(buffer, mask);

	bool mainActive = (_mainEditView->getCurrentBuffer() == buffer);
	bool subActive = (_subEditView->getCurrentBuffer() == buffer);

	//Only event that applies to non-active Buffers
	if (mask & BufferChangeStatus)
	{	//reload etc
		switch (buffer->getStatus())
		{
			case DOC_UNNAMED: 	//nothing todo
			case DOC_REGULAR: 	//nothing todo
			case DOC_INACCESSIBLE: 	//nothing todo
			{
				break;
			}

			case DOC_MODIFIED:	//ask for reloading
			{
				// check if possible IncrementalSearch does not need reset
				if (_incrementFindDlg && _incrementFindDlg->isVisibleBar())
				{
					if (_pEditView->getCurrentBuffer() == buffer)
						_incrementFindDlg->reInitCount();
				}

				// Since it is being monitored DOC_NEEDRELOAD is going to handle the change.
				if (buffer->isMonitoringOn())
					break;

				bool autoUpdate = (nppGUI._fileAutoDetection & cdAutoUpdate) ? true : false;
				if (!autoUpdate || buffer->isDirty())
				{
					// Then we ask user to update
					if (doReloadOrNot(buffer->getFullPathName(), buffer->isDirty()) == IDYES)
					{
						buffer->setInaccessibility(false); // it's accessible in any way
					}
					else
					{
						// Since the file content has changed but the user doesn't want to reload it, set state to dirty
						buffer->setDirty(true);

						// buffer in Notepad++ is not synchronized anymore with the file on disk
						buffer->setUnsync(true);

						break;	//abort
					}
				}
				// Set _isLoadedDirty false so when the document clean state is reached the icon will be set to blue
				buffer->setLoadedDirty(false);

				// buffer in Notepad++ is synchronized with the file on disk
				buffer->setUnsync(false);

				doReload(buffer->getID(), false);
				break;
			}

			case DOC_NEEDRELOAD: // by log monitoring
			{
				// check if possible IncrementalSearch does not need reset
				if (_incrementFindDlg && _incrementFindDlg->isVisibleBar())
					_incrementFindDlg->reInitCount();

				doReload(buffer->getID(), false);

				// not only test main view
				if (buffer == _mainEditView->getCurrentBuffer())
				{
					_mainEditView->setPositionRestoreNeeded(false);
					_mainEditView->execute(SCI_DOCUMENTEND);
				}
				// but also test sub-view, because the buffer could be cloned
				if (buffer == _subEditView->getCurrentBuffer())
				{
					_subEditView->setPositionRestoreNeeded(false);
					_subEditView->execute(SCI_DOCUMENTEND);
				}

				break;
			}

			case DOC_DELETED: 	//ask for keep
			{
				notifyPluginsFromNpp(NPPN_FILEDELETED, reinterpret_cast<uptr_t>(buffer->getID()));

				if (buffer->isInaccessible() && nppParam.isPlaceHolderEnabled())
				{
					buffer->setUnsync(true);
				}
				else
				{
					int doCloseDoc = doCloseOrNot(buffer->getFullPathName()) == IDNO;
					if (doCloseDoc)
					{
						//close in both views, doing current view last since that has to remain opened
						bool isSnapshotMode = nppGUI.isSnapshotMode();
						doClose(buffer->getID(), otherView(), isSnapshotMode);
						doClose(buffer->getID(), currentView(), isSnapshotMode);
						return;
					}
					else
					{
						// buffer in Notepad++ is not synchronized anymore with the file on disk
						buffer->setUnsync(true);
					}
				}
				break;
			}
		}
	}

	if (mask & (BufferChangeReadonly))
	{
		checkDocState();

		bool isSysReadOnly = buffer->getFileReadOnly();
		bool isUserReadOnly = buffer->getUserReadOnly();
		bool isDirty = buffer->isDirty();

		// To notify plugins ro status is changed
		notifyPlugins(NPPN_READONLYCHANGED, buffer->getID(),
			(uptr_t)((isSysReadOnly || isUserReadOnly ? DOCSTATUS_READONLY : 0) | (isDirty ? DOCSTATUS_BUFFERDIRTY : 0)));
	}

	if (_pDocumentListPanel)
		_pDocumentListPanel->setItemIconStatus(buffer);

	if (!mainActive && !subActive)
	{
		return;
	}

	if ((currentView() == MAIN_VIEW) && !mainActive)
		return;

	if ((currentView() == SUB_VIEW) && !subActive)
		return;

	if (mask & (BufferChangeDirty | BufferChangeFilename))
	{
		checkDocState();
		setTitle();
	}

	if (mask & (BufferChangeLanguage))
	{
		checkLangsMenu(-1);	//let Notepad++ do search for the item
		setLangStatus(buffer->getLangType());
		if (buffer == _mainEditView->getCurrentBuffer())
			_autoCompleteMain->setLanguage(buffer->getLangType());
		else if (buffer == _subEditView->getCurrentBuffer())
			_autoCompleteSub->setLanguage(buffer->getLangType());
		if (_pFuncList && (!_pFuncList->isClosed()) && _pFuncList->isVisible())
			_pFuncList->reload(); // sync FL with the current buffer lang
		if (_pDocMap) // NPLX: upstream calls it after each language command
			_pDocMap->setSyntaxHiliting();
		notifyPluginsFromNpp(NPPN_LANGCHANGED, reinterpret_cast<uptr_t>(_pEditView->getCurrentBufferID()));
	}

	if (mask & (BufferChangeFormat | BufferChangeLanguage | BufferChangeUnicode))
	{
		updateStatusBar();
		checkUnicodeMenuItems();
		setUniModeText();
		setDisplayFormat(buffer->getEolFormat());
	}

	if (mask & (BufferChangeUnicode))
	{
		_mainEditView->maintainStateForNpc();
		_subEditView->maintainStateForNpc();
	}
}

// ============================================================================
// Status bar / title (Notepad_plus.cpp)
// ============================================================================

void Notepad_plus::setTitle()
{
	NppParameters& nppParams = NppParameters::getInstance();
	const NppGUI& nppGUI = nppParams.getNppGUI();
	//Get the buffer
	Buffer* buf = _pEditView->getCurrentBuffer();

	wstring result = L"";
	if (buf->isDirty())
	{
		result += L"*";
	}

	if (nppGUI._shortTitlebar)
	{
		result += buf->getFileName();
	}
	else
	{
		result += buf->getFullPathName();
	}
	result += L" - NotePadLX"; // NPLX: upstream appends the window class name "Notepad++"

	wstring tbAdd = nppParams.getTitleBarAdd();
	if (!tbAdd.empty())
	{
		result += L" - ";
		result += tbAdd;
	}

	setWindowTitle(QString::fromStdWString(result));
}

std::wstring Notepad_plus::getLangDesc(LangType langType, bool getName)
{
	NppParameters& nppParams = NppParameters::getInstance();

	if ((langType >= L_EXTERNAL) && (langType < nppParams.L_END))
	{
		const ExternalLangContainer* elc = nppParams.getELCFromIndex(langType - L_EXTERNAL);
		return string2wstring(elc->_name);
	}

	if (langType < L_TEXT || langType > L_EXTERNAL)
		langType = L_TEXT;

	wstring str2Show;
	if (getName)
		str2Show = ScintillaEditView::_langNameInfoArray[langType]._shortName;
	else
		str2Show = ScintillaEditView::_langNameInfoArray[langType]._longName;

	if (langType == L_USER)
	{
		Buffer* currentBuf = _pEditView->getCurrentBuffer();
		if (currentBuf->isUserDefineLangExt())
		{
			str2Show += L" - ";
			str2Show += currentBuf->getUserDefineLangName();
		}
	}
	return str2Show;
}

void Notepad_plus::setLangStatus(LangType langType)
{
	_statusBarParts[STATUSBAR_DOC_TYPE]->setText(QString::fromStdWString(getLangDesc(langType)));
}

void Notepad_plus::setDisplayFormat(EolType format)
{
	const wchar_t* str = L"??";
	switch (format)
	{
		case EolType::windows: str = L"Windows (CR LF)"; break;
		case EolType::macos:   str = L"Macintosh (CR)"; break;
		case EolType::unix:    str = L"Unix (LF)"; break;
		case EolType::unknown: str = L"Unknown"; break;
	}
	_statusBarParts[STATUSBAR_EOF_FORMAT]->setText(QString::fromWCharArray(str));

	checkMenuItem(IDM_FORMAT_TODOS, format == EolType::windows);
	checkMenuItem(IDM_FORMAT_TOUNIX, format == EolType::unix);
	checkMenuItem(IDM_FORMAT_TOMAC, format == EolType::macos);
}

void Notepad_plus::setUniModeText()
{
	Buffer* buf = _pEditView->getCurrentBuffer();
	int encoding = buf->getEncoding();
	UniMode um = buf->getUnicodeMode();

	wstring uniModeTextString;

	if (encoding == -1)
	{
		switch (um)
		{
			case uniUTF8:
				uniModeTextString = L"UTF-8-BOM"; break;
			case uni16BE:
				uniModeTextString = L"UTF-16 BE BOM"; break;
			case uni16LE:
				uniModeTextString = L"UTF-16 LE BOM"; break;
			case uni16BE_NoBOM:
				uniModeTextString = L"UTF-16 Big Endian"; break;
			case uni16LE_NoBOM:
				uniModeTextString = L"UTF-16 Little Endian"; break;
			case uniUTF8_NoBOM:
				uniModeTextString = L"UTF-8"; break;
			default:
				uniModeTextString = L"ANSI";
		}
	}
	else
	{
		const EncodingMapper& em = EncodingMapper::getInstance();
		int cmdID = em.getIndexFromEncoding(encoding);
		if (cmdID == -1)
		{
			return;
		}
		cmdID += IDM_FORMAT_ENCODE;

		// upstream reads the text of the Encoding menu item
		if (QAction* action = actionFor(cmdID))
			uniModeTextString = action->text().remove(QLatin1Char('&')).toStdWString();
	}
	_statusBarParts[STATUSBAR_UNICODE_TYPE]->setText(QString::fromStdWString(uniModeTextString));
}

void Notepad_plus::updateStatusBar()
{
	// these sections of status bar NOT updated by this function:
	// STATUSBAR_DOC_TYPE , STATUSBAR_EOF_FORMAT , STATUSBAR_UNICODE_TYPE

	size_t docLen = _pEditView->getCurrentDocLen();
	intptr_t nbLine = _pEditView->execute(SCI_GETLINECOUNT);

	wstring docLenStr = commafyInt(docLen);
	wstring nbLineStr = commafyInt(nbLine);

	NativeLangSpeaker* pNativeSpeaker = (NppParameters::getInstance()).getNativeLangSpeaker();
	wstring statusbarLengthLinesStr = pNativeSpeaker->getLocalizedStrFromID("statusbar-length-lines", L"length: $STR_REPLACE1$    lines: $STR_REPLACE2$");
	statusbarLengthLinesStr = stringReplace(statusbarLengthLinesStr, L"$STR_REPLACE1$", docLenStr);
	statusbarLengthLinesStr = stringReplace(statusbarLengthLinesStr, L"$STR_REPLACE2$", nbLineStr);

	_statusBarParts[STATUSBAR_DOC_SIZE]->setText(QString::fromStdWString(statusbarLengthLinesStr));

	wstring statusbarSelStr;

	size_t nbSelections = _pEditView->execute(SCI_GETSELECTIONS);
	if (nbSelections == 1)
	{
		if (_pEditView->execute(SCI_GETSELECTIONEMPTY))
		{
			size_t currPos = _pEditView->execute(SCI_GETCURRENTPOS);
			statusbarSelStr = pNativeSpeaker->getLocalizedStrFromID("statusbar-Pos", L"Pos: ");
			statusbarSelStr += commafyInt(currPos + 1);
		}
		else
		{
			const std::pair<size_t, size_t> oneSelCharsAndLines = _pEditView->getSelectedCharsAndLinesCount();
			statusbarSelStr = pNativeSpeaker->getLocalizedStrFromID("statusbar-Sel", L"Sel: ");
			statusbarSelStr += commafyInt(oneSelCharsAndLines.first) + L" | " + commafyInt(oneSelCharsAndLines.second);
		}
	}
	else if (_pEditView->execute(SCI_SELECTIONISRECTANGLE))
	{
		const std::pair<size_t, size_t> rectSelCharsAndLines = _pEditView->getSelectedCharsAndLinesCount();

		bool sameCharCountOnEveryLine = true;
		size_t maxLineCharCount = 0;

		for (size_t sel = 0; sel < nbSelections; ++sel)
		{
			size_t start = _pEditView->execute(SCI_GETSELECTIONNSTART, sel);
			size_t end = _pEditView->execute(SCI_GETSELECTIONNEND, sel);
			size_t lineCharCount = _pEditView->execute(SCI_COUNTCHARACTERS, start, end);

			if (sel == 0)
			{
				maxLineCharCount = lineCharCount;
			}
			else
			{
				if (lineCharCount != maxLineCharCount)
				{
					sameCharCountOnEveryLine = false;
					if (lineCharCount > maxLineCharCount)
					{
						maxLineCharCount = lineCharCount;
					}
				}
			}
		}

		wstring nbSelectionsStr = commafyInt(nbSelections);  // lines (rows) in rectangular selection
		wstring	maxLineCharCountStr = commafyInt(maxLineCharCount);  // show maximum width for columns
		wstring opStr = sameCharCountOnEveryLine ? L" = " : L" -> ";
		wstring rectSelCharsStr = commafyInt(rectSelCharsAndLines.first);

		statusbarSelStr = pNativeSpeaker->getLocalizedStrFromID("statusbar-Sel", L"Sel: ");
		statusbarSelStr += nbSelectionsStr + L"x" + maxLineCharCountStr + opStr + rectSelCharsStr;
	}
	else  // multiple stream selections
	{
		const int maxSelsToProcessLineCount = 99;  // limit the number of selections to process, for performance reasons
		const std::pair<size_t, size_t> multipleSelCharsAndLines = _pEditView->getSelectedCharsAndLinesCount(maxSelsToProcessLineCount);

		wstring nbSelectionsStr = commafyInt(nbSelections);
		wstring multipleSelChars = commafyInt(multipleSelCharsAndLines.first);
		wstring multipleSelLines = (nbSelections <= maxSelsToProcessLineCount) ? commafyInt(multipleSelCharsAndLines.second) : L"...";  // show ellipsis for line count if too many selections are active

		statusbarSelStr = pNativeSpeaker->getLocalizedStrFromID("statusbar-Sel-number", L"Sel");
		statusbarSelStr += L" " + nbSelectionsStr + L" : " + multipleSelChars + L" | " + multipleSelLines;
	}

	wstring lnStr = commafyInt(_pEditView->getCurrentLineNumber() + 1);
	wstring colStr = commafyInt(_pEditView->getCurrentColumnNumber() + 1);
	wstring statusbarLnColStr = pNativeSpeaker->getLocalizedStrFromID("statusbar-Ln-Col", L"Ln: $STR_REPLACE1$    Col: $STR_REPLACE2$");
	statusbarLnColStr = stringReplace(statusbarLnColStr, L"$STR_REPLACE1$", lnStr);
	statusbarLnColStr = stringReplace(statusbarLnColStr, L"$STR_REPLACE2$", colStr);
	wstring statusbarLnColSelStr = statusbarLnColStr + L"    " + statusbarSelStr;

	_statusBarParts[STATUSBAR_CUR_POS]->setText(QString::fromStdWString(statusbarLnColSelStr));

	_statusBarParts[STATUSBAR_TYPING_MODE]->setText(_pEditView->execute(SCI_GETOVERTYPE) ? QStringLiteral("OVR") : QStringLiteral("INS"));
}

void Notepad_plus::setLanguage(LangType langType)
{
	unsigned long MODEVENTMASK_ON = NppParameters::getInstance().getScintillaModEventMask();

	if (bothActive() && (_mainEditView->getCurrentBufferID() == _subEditView->getCurrentBufferID()))
	{
		// Add logic to prevent changing a language when a document is shared between two views
		// If so, release one document

		_subEditView->saveCurrentPos();
		Document subPrev = _subEditView->execute(SCI_GETDOCPOINTER);
		_subEditView->execute(SCI_SETMODEVENTMASK, MODEVENTMASK_OFF);
		_subEditView->execute(SCI_SETDOCPOINTER, 0, 0);
		_subEditView->execute(SCI_SETMODEVENTMASK, MODEVENTMASK_ON);

		(_mainEditView->getCurrentBuffer())->setLangType(langType);

		_subEditView->execute(SCI_SETMODEVENTMASK, MODEVENTMASK_OFF);
		_subEditView->execute(SCI_SETDOCPOINTER, 0, subPrev);
		_subEditView->execute(SCI_SETMODEVENTMASK, MODEVENTMASK_ON);
		_subEditView->maintainStateForNpc();
		_subEditView->setCRLF();
		_subEditView->restoreCurrentPosPreStep();
	}
	else
	{
		(_pEditView->getCurrentBuffer())->setLangType(langType);
	}

	_pEditView->restoreHiddenLines();
}

// ============================================================================
// Scintilla notifications (NppNotification.cpp)
// ============================================================================

void Notepad_plus::onScintillaNotify(Scintilla::NotificationData* scnData)
{
	// Scintilla::NotificationData has the same layout as SCNotification (Scintilla.h)
	SCNotification* notification = reinterpret_cast<SCNotification*>(scnData);
	ScintillaEditView* notifyView = qobject_cast<ScintillaEditView*>(sender());
	if (!notifyView)
		return;

	const bool isFromPrimary = (notifyView == _mainEditView);
	const bool isFromSecondary = (notifyView == _subEditView);

	// upstream WM_NOTIFY: the notification then goes to the plugins (_pluginsManager.notify). NPLX: hwndFrom is the
	// view's handle of NppData (Qt Scintilla puts its own widget there)
	struct PluginRelay
	{
		Notepad_plus* _npp;
		SCNotification _scn;
		~PluginRelay() { _npp->notifyPlugins(&_scn); }
	} relay{ this, *notification };
	relay._scn.nmhdr.hwndFrom = static_cast<void*>(notifyView);

	switch (notification->nmhdr.code)
	{
		case SCN_MACRORECORD:
		{
			recordMacroStep(notification);
			break;
		}

		case SCN_SAVEPOINTREACHED:
		case SCN_SAVEPOINTLEFT:
		{
			Buffer* buf = nullptr;
			if (isFromPrimary)
			{
				buf = _mainEditView->getCurrentBuffer();
			}
			else if (isFromSecondary)
			{
				buf = _subEditView->getCurrentBuffer();
			}
			else
			{
				break;
			}

			bool isDirty = notification->nmhdr.code == SCN_SAVEPOINTLEFT;
			bool isSnapshotMode = NppParameters::getInstance().getNppGUI().isSnapshotMode();
			if (isSnapshotMode && !isDirty)
			{
				bool canUndo = _pEditView->execute(SCI_CANUNDO) == TRUE;
				if (!canUndo && buf->isLoadedDirty() && buf->isDirty())
					isDirty = true;
			}

			if (buf->isUnsync()) // buffer in Notepad++ is not synchronized with the file on disk - in this case the buffer is always dirty
				isDirty = true;

			if (buf->isSavePointDirty())
				isDirty = true;

			buf->setDirty(isDirty);
			break;
		}

		case SCN_MODIFIED:
		{
			if (notification->modificationType & (SC_MOD_DELETETEXT | SC_MOD_INSERTTEXT))  // SC_PERFORMED_UNDO | SC_PERFORMED_REDO are also included in SC_MOD_DELETETEXT and SC_MOD_INSERTTEXT
			{
				// Buffer of the document being modified
				Buffer* buffer = notifyView->getCurrentBuffer();

				// Make temporary tab name automatically by using the 1st line of content for untitled documents
				const NewDocDefaultSettings& ndds = NppParameters::getInstance().getNppGUI().getNewDocDefaultSettings();
				intptr_t curLineIndex = notifyView->execute(SCI_LINEFROMPOSITION, notification->position);
				if (curLineIndex == 0 && ndds._useContentAsTabName && buffer->isUntitled() && !buffer->isUntitledTabRenamed())
				{
					useFirstLineAsTabName(buffer);
				}

				// Hold the correct position for "Begin/End &Select" or "Begin/End Select in Column Mode" commands
				notifyView->updateBeginEndSelectPosition(notification->modificationType & SC_MOD_INSERTTEXT, notification->position, notification->length);

				// While the text modification, we make sure the link beblow the modification will be reprocessed
				_linkTriggered = true;
				notifyView->viewport()->update();

				// for the backup system
				buffer->setModifiedStatus(true);

				// check if possible IncrementalSearch does not need reset
				if (_incrementFindDlg && _incrementFindDlg->isVisibleBar())
				{
					if (_incrementFindDlg->getAssociatedScintillaView() == notifyView)
						_incrementFindDlg->reInitCount();
				}
			}
			break;
		}

		case SCN_MODIFYATTEMPTRO:
		{
			// on fullread only mode, or if the current document is read-only, upstream beeps
			QApplication::beep();
			break;
		}

		case SCN_MARGINCLICK:
		{
			if (isFromPrimary)
				switchEditViewTo(MAIN_VIEW);
			else if (isFromSecondary)
				switchEditViewTo(SUB_VIEW);

			intptr_t lineClick = _pEditView->execute(SCI_LINEFROMPOSITION, notification->position);

			if (notification->margin == ScintillaEditView::_SC_MARGE_FOLDER)
			{
				_pEditView->marginClick(notification->position, notification->modifiers);
				if (_pDocMap)
					_pDocMap->fold(lineClick, _pEditView->isFolded(lineClick));
			}
			else if ((notification->margin == ScintillaEditView::_SC_MARGE_SYMBOL) && !notification->modifiers)
			{
				if (!_pEditView->hidelineMarkerClicked(lineClick))
					bookmarkToggle(lineClick);
			}
			break;
		}

		case SCN_UPDATEUI:
		{
			NppParameters& nppParam = NppParameters::getInstance();
			NppGUI& nppGui = nppParam.getNppGUI();

			Buffer* currentBuf = notifyView->getCurrentBuffer();

			// upstream NppBigSwitch WM_NOTIFY, before the notification is processed
			checkClipboard();
			checkUndoState();

			// replacement for obsolete custom SCN_SCROLLED
			if (notification->updated & SC_UPDATE_V_SCROLL)
			{
				int urlAction = (NppParameters::getInstance()).getNppGUI()._styleURL;
				if (urlAction != urlDisable && currentBuf->allowClickableLink())
				{
					addHotSpot(notifyView);
				}
			}

			// if it's searching/replacing, then do nothing
			if (nppParam._isFindReplacing)
				break;

			if (!isFromPrimary && !isFromSecondary)
				break;

			if (notifyView != _pEditView && currentBuf->allowSmartHilite()) // notification come from unfocus view - both views are visible
			{
				if (nppGui._smartHiliteOnAnotherView)
				{
					auto selectedText = _pEditView->getSelectedTextToWChar(false);
					if (!selectedText.empty())
						_smartHighlighter->highlightViewWithWord(notifyView, selectedText.c_str());
				}
				break;
			}

			braceMatch();

			if (nppGui._enableTagsMatchHilite)
			{
				XmlMatchedTagsHighlighter xmlTagMatchHiliter(_pEditView);
				xmlTagMatchHiliter.tagMatch(nppGui._enableTagAttrsHilite);
			}

			if (nppGui._enableSmartHilite && currentBuf->allowSmartHilite())
			{
				if (nppGui._disableSmartHiliteTmp)
					nppGui._disableSmartHiliteTmp = false;
				else
				{
					ScintillaEditView* anotherView = isFromPrimary ? _subEditView : _mainEditView;
					_smartHighlighter->highlightView(notifyView, anotherView);
				}
			}

			bool selectionIsChanged = (notification->updated & SC_UPDATE_SELECTION) != 0;
			// note: changing insert/overwrite mode will cause Scintilla to notify with SC_UPDATE_SELECTION
			bool contentIsChanged = (notification->updated & SC_UPDATE_CONTENT) != 0;
			if (selectionIsChanged || contentIsChanged)
			{
				updateStatusBar();
			}

			if (_pFuncList && (!_pFuncList->isClosed()) && _pFuncList->isVisible())
				_pFuncList->markEntry();
			AutoCompletion* autoC = isFromPrimary ? _autoCompleteMain.get() : _autoCompleteSub.get();
			autoC->update(0);
			break;
		}

		case SCN_DOUBLECLICK:
		{
			if (!isFromPrimary && !isFromSecondary)
				break;

			NppParameters& nppParam = NppParameters::getInstance();
			NppGUI& nppGUI = nppParam.getNppGUI();

			if (notification->modifiers == SCMOD_CTRL)
			{
				std::string bufstring;

				size_t position_of_click;
				// For some reason Ctrl+DoubleClick on an empty line means that notification->position == 1.
				// In that case we use SCI_GETCURRENTPOS to get the position.
				if (notification->position != -1)
					position_of_click = notification->position;
				else
					position_of_click = _pEditView->execute(SCI_GETCURRENTPOS);

				// Anonymous scope to limit use of the buf pointer (much easier to deal with std::string).
				{
					char* buf;

					if (nppGUI._delimiterSelectionOnEntireDocument)
					{
						// Get entire document.
						auto length = notifyView->execute(SCI_GETLENGTH);
						buf = new char[length + 1];
						notifyView->execute(SCI_GETTEXT, length + 1, reinterpret_cast<LPARAM>(buf));
					}
					else
					{
						// Get single line.
						auto length = notifyView->execute(SCI_GETCURLINE);
						buf = new char[length + 1];
						notifyView->execute(SCI_GETCURLINE, length, reinterpret_cast<LPARAM>(buf));

						// Compute the position of the click (relative to the beginning of the line).
						const auto line_position = notifyView->execute(SCI_POSITIONFROMLINE, notifyView->getCurrentLineNumber());
						position_of_click = position_of_click - line_position;
					}

					bufstring = buf;
					delete[] buf;
				}

				int leftmost_position = -1;
				int rightmost_position = -1;

				if (nppGUI._rightmostDelimiter == nppGUI._leftmostDelimiter)
				{
					// If the delimiters are the same (e.g. they are both a quotation mark), choose the ones
					// which are closest to the clicked position.
					for (int32_t i = static_cast<int32_t>(position_of_click); i >= 0; --i)
					{
						if (i >= static_cast<int32_t>(bufstring.size()))
							return;

						if (bufstring.at(i) == nppGUI._leftmostDelimiter)
						{
							// Respect escaped quotation marks.
							if (nppGUI._leftmostDelimiter == '"')
							{
								if (!(i > 0 && bufstring.at(i - 1) == '\\'))
								{
									leftmost_position = i;
									break;
								}
							}
							else
							{
								leftmost_position = i;
								break;
							}
						}
					}

					if (leftmost_position == -1)
						break;

					// Scan for right delimiter.
					for (size_t i = position_of_click; i < bufstring.length(); ++i)
					{
						if (bufstring.at(i) == nppGUI._rightmostDelimiter)
						{
							// Respect escaped quotation marks.
							if (nppGUI._rightmostDelimiter == '"')
							{
								if (!(i > 0 && bufstring.at(i - 1) == '\\'))
								{
									rightmost_position = static_cast<int32_t>(i);
									break;
								}
							}
							else
							{
								rightmost_position = static_cast<int32_t>(i);
								break;
							}
						}
					}
				}
				else
				{
					// Find matching pairs of delimiters (e.g. parentheses).
					// The pair where the distance from the left delimiter to position_of_click is at a minimum is the one we're looking for.
					// Of course position_of_click must lie between the delimiters.

					// This logic is required to handle cases like this:
					// (size_t i = function(); i < _buffers.size(); i++)

					std::stack<unsigned int> leftmost_delimiter_positions;

					for (unsigned int i = 0; i < bufstring.length(); ++i)
					{
						if (bufstring.at(i) == nppGUI._leftmostDelimiter)
							leftmost_delimiter_positions.push(i);
						else if (bufstring.at(i) == nppGUI._rightmostDelimiter && !leftmost_delimiter_positions.empty())
						{
							unsigned int matching_leftmost = leftmost_delimiter_positions.top();
							leftmost_delimiter_positions.pop();

							// We have either 1) chosen neither the left- or rightmost position, or 2) chosen both left- and rightmost position.
							assert((leftmost_position == -1 && rightmost_position == -1) || (leftmost_position >= 0 && rightmost_position >= 0));

							// Note: cast of leftmost_position to unsigned int is safe, since if leftmost_position is not -1 then it is guaranteed to be positive.
							// If it was possible, leftmost_position and rightmost_position should be of type optional<unsigned int>.
							if (matching_leftmost <= position_of_click && i >= position_of_click && (leftmost_position == -1 || matching_leftmost > static_cast<unsigned int>(leftmost_position)))
							{
								leftmost_position = matching_leftmost;
								rightmost_position = i;
							}
						}
					}
				}

				// Set selection to the position we found (if any).
				if (rightmost_position != -1 && leftmost_position != -1)
				{
					if (nppGUI._delimiterSelectionOnEntireDocument)
					{
						notifyView->execute(SCI_SETCURRENTPOS, rightmost_position);
						notifyView->execute(SCI_SETANCHOR, leftmost_position + 1);
					}
					else
					{
						const auto line_position = notifyView->execute(SCI_POSITIONFROMLINE, notifyView->getCurrentLineNumber());
						notifyView->execute(SCI_SETCURRENTPOS, line_position + rightmost_position);
						notifyView->execute(SCI_SETANCHOR, line_position + leftmost_position + 1);
					}
				}
			}
			else
			{
				// Double click with no modifiers
				// Check whether cursor is within URL
				auto indicMsk = notifyView->execute(SCI_INDICATORALLONFOR, notification->position);
				if (!(indicMsk & (1 << URL_INDIC)))
					break;

				auto startPos = notifyView->execute(SCI_INDICATORSTART, URL_INDIC, notification->position);
				auto endPos = notifyView->execute(SCI_INDICATOREND, URL_INDIC, notification->position);
				if ((notification->position < startPos) || (notification->position > endPos))
					break;

				// Revert selection of current word. Best to this early, otherwise the
				// selected word is visible all the time while the browser is starting
				notifyView->execute(SCI_SETSEL, notification->position, notification->position);

				// Open URL
				wstring url = notifyView->getGenericTextAsString(static_cast<size_t>(startPos), static_cast<size_t>(endPos));

				// NPLX: no UNC paths on Linux (upstream asks the network path warning box for them)
				QDesktopServices::openUrl(QUrl(QString::fromStdWString(url))); // NPLX: was ::ShellExecute
			}
			break;
		}

		case SCN_CHARADDED:
		{
			if (!isFromPrimary && !isFromSecondary)
				break;

			if (_recordingMacro || _playingBackMacro) // No macro recording or playing back
				break;

			const NppGUI& nppGui = NppParameters::getInstance().getNppGUI();
			if (nppGui._maintainIndent != autoIndent_none)
				maintainIndentation(static_cast<wchar_t>(notification->ch));

			Buffer* currentBuf = _pEditView->getCurrentBuffer();
			if (currentBuf->allowAutoCompletion())
			{
				AutoCompletion* autoC = isFromPrimary ? _autoCompleteMain.get() : _autoCompleteSub.get();
				bool isColumnMode = _pEditView->execute(SCI_GETSELECTIONS) > 1; // Multi-Selection || Column mode)
				if (nppGui._matchedPairConf.hasAnyPairsPair() && !isColumnMode)
					autoC->insertMatchedChars(notification->ch, nppGui._matchedPairConf);
				autoC->update(notification->ch);
			}
			break;
		}

		case SCN_CALLTIPCLICK:
		{
			if (!isFromPrimary && !isFromSecondary)
				break;

			AutoCompletion* autoC = isFromPrimary ? _autoCompleteMain.get() : _autoCompleteSub.get();
			autoC->callTipClick(notification->position);
			break;
		}

		case SCN_AUTOCSELECTION:
		{
			if (!isFromPrimary && !isFromSecondary)
				break;

			const NppGUI& nppGui = NppParameters::getInstance().getNppGUI();

			// if autocompletion is disabled and it is triggered manually, then both ENTER & TAB will insert the selection
			if (nppGui._autocStatus == NppGUI::AutocStatus::autoc_none)
			{
				break;
			}

			if (notification->listCompletionMethod == SC_AC_NEWLINE && !nppGui._autocInsertSelectedUseENTER)
			{
				notifyView->execute(SCI_AUTOCCANCEL);
				notifyView->execute(SCI_NEWLINE);
			}

			if (notification->listCompletionMethod == SC_AC_TAB && !nppGui._autocInsertSelectedUseTAB)
			{
				notifyView->execute(SCI_AUTOCCANCEL);
				notifyView->execute(SCI_TAB);
			}
			break;
		}

		case SCN_PAINTED:
		{
			if (!isFromPrimary && !isFromSecondary)
				break;

			if (_syncInfo.doSync())
				doSynScroll(notifyView);

			const NppParameters& nppParam = NppParameters::getInstance();

			// if it's searching/replacing, then do nothing
			if (_linkTriggered && !nppParam._isFindReplacing)
			{
				int urlAction = (NppParameters::getInstance()).getNppGUI()._styleURL;
				Buffer* currentBuf = _pEditView->getCurrentBuffer();
				if (urlAction != urlDisable && currentBuf->allowClickableLink())
				{
					addHotSpot();
				}
				_linkTriggered = false;
			}

			if (_pDocMap && (!_pDocMap->isClosed()) && _pDocMap->isVisible() && !_pDocMap->isTemporarilyShowing())
			{
				_pDocMap->wrapMap();
				_pDocMap->scrollMap();
			}
			break;
		}

		case SCN_ZOOM:
		{
			ScintillaEditView* unfocusView = isFromPrimary ? _subEditView : _mainEditView;
			if (isFromPrimary || isFromSecondary)
				_smartHighlighter->highlightView(notifyView, unfocusView);
			if (notifyView == _pEditView)
				syncZoom();
			break;
		}

		default:
			break;
	}
}

// ============================================================================
// Context menus (upstream NppBigSwitch.cpp WM_CONTEXTMENU, NppNotification.cpp NM_RCLICK)
// ============================================================================

bool Notepad_plus::eventFilter(QObject* watched, QEvent* event)
{
	// upstream SC_KEYMENU with a hidden menu bar (Preferences > General > Menu > Hide): Alt alone or F10 shows it
	// until a command is chosen or the key is pressed again. Only the events of this window's focus widget count
	// (the application filter sees a key event again for each parent it is passed to)
	if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) && !NppParameters::getInstance().getNppGUI()._menuBarShow
		&& watched == QApplication::focusWidget() && QApplication::activeWindow() == this)
	{
		auto* keyEvent = static_cast<QKeyEvent*>(event);
		const bool isAlt = keyEvent->key() == Qt::Key_Alt && !(keyEvent->modifiers() & ~Qt::AltModifier);
		if (event->type() == QEvent::KeyPress)
		{
			_altAloneDown = isAlt && !keyEvent->isAutoRepeat();
			if (keyEvent->key() == Qt::Key_F10 && keyEvent->modifiers() == Qt::NoModifier)
			{
				menuBar()->setVisible(!menuBar()->isVisible());
				return true;
			}
		}
		else if (isAlt && _altAloneDown)
		{
			_altAloneDown = false;
			menuBar()->setVisible(!menuBar()->isVisible());
			if (menuBar()->isVisible() && !menuBar()->actions().isEmpty())
				menuBar()->setActiveAction(menuBar()->actions().first());
		}
	}

	if (event->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(event)->button() == Qt::RightButton
		&& _pendingContextMenuView && watched == _pendingContextMenuView->viewport())
	{
		// upstream WM_CONTEXTMENU: none after the right button + wheel switched documents
		ScintillaEditView* view = _pendingContextMenuView;
		_pendingContextMenuView = nullptr;
		NppParameters& nppParam = NppParameters::getInstance();
		if (nppParam._isTaskListRBUTTONUP_Active)
			nppParam._isTaskListRBUTTONUP_Active = false;
		else
			showEditorContextMenu(view, _pendingContextMenuPos);
	}

	if (event->type() == QEvent::ContextMenu)
	{
		// upstream: Scintilla doesn't show its own popup (SC_POPUP_NEVER), WM_CONTEXTMENU reaches the main window
		ScintillaEditView* view = nullptr;
		if (watched == _mainEditView->viewport())
			view = _mainEditView;
		else if (watched == _subEditView->viewport())
			view = _subEditView;

		if (view && NppParameters::getInstance().hasCustomContextMenu())
		{
			auto* contextEvent = static_cast<QContextMenuEvent*>(event);
			QPoint p = contextEvent->globalPos();
			NppParameters& nppParam = NppParameters::getInstance();
			if (contextEvent->reason() == QContextMenuEvent::Mouse && nppParam._isTaskListRBUTTONUP_Active)
			{
				// upstream WM_CONTEXTMENU after the right button + wheel switched documents (a release-time menu)
				nppParam._isTaskListRBUTTONUP_Active = false;
				return true;
			}
			if (contextEvent->reason() == QContextMenuEvent::Mouse && (QGuiApplication::mouseButtons() & Qt::RightButton))
			{
				// NPLX: Qt sends it on the press on Linux; as on Windows, the menu opens when the button is released,
				// so that the wheel can switch documents meanwhile (WM_MOUSEWHEEL with MK_RBUTTON)
				_pendingContextMenuView = view;
				_pendingContextMenuPos = p;
				return true;
			}
			if (contextEvent->reason() == QContextMenuEvent::Keyboard)
			{
				// context menu activated via keyboard; pop up at text caret position
				auto caretPos = view->execute(SCI_GETCURRENTPOS);
				const QPoint caret(static_cast<int>(view->execute(SCI_POINTXFROMPOSITION, 0, caretPos)),
					static_cast<int>(view->execute(SCI_POINTYFROMPOSITION, 0, caretPos)));
				p = view->viewport()->mapToGlobal(caret);
			}
			showEditorContextMenu(view, p);
			return true;
		}
	}
	return QMainWindow::eventFilter(watched, event);
}

void Notepad_plus::showEditorContextMenu(ScintillaEditView* view, const QPoint& globalPos)
{
	NppParameters& nppParam = NppParameters::getInstance();

	if (view == _mainEditView)
		switchEditViewTo(MAIN_VIEW);
	else
		switchEditViewTo(SUB_VIEW);

	ContextMenu scintillaContextmenu;

	std::vector<MenuItemUnit>& tmp = nppParam.getContextMenuItems();
	bool copyLink = (_pEditView->getSelectedTextCount() == 0) && _pEditView->getIndicatorRange(URL_INDIC);
	scintillaContextmenu.create(this, tmp, [this](int cmdID) { return actionFor(cmdID); }, copyLink);
	scintillaContextmenu.setCommandHandler([this](int cmdID) { command(cmdID); });

	scintillaContextmenu.display(globalPos);
}

void Notepad_plus::showTabContextMenu(int whichOne, const QPoint& globalPos)
{
	(void)whichOne;
	NppParameters& nppParam = NppParameters::getInstance();

	if (!_tabPopupMenu.isCreated())
	{
		std::vector<MenuItemUnit> itemUnitArray;

		if (nppParam.hasCustomTabContextMenu())
		{
			itemUnitArray = nppParam.getTabContextMenuItems();
		}
		else // default tab context menu
		{
			// IMPORTANT: If any submenu entry is added/moved/removed, you have to change the value of tabCmSubMenuEntryPos[] in localization.cpp file

			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_CLOSE, L"Close"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_CLOSEALL_BUT_CURRENT, L"Close All BUT This", L"Close Multiple Tabs"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_CLOSEALL_BUT_PINNED, L"Close All BUT Pinned", L"Close Multiple Tabs"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_CLOSEALL_TOLEFT, L"Close All to the Left", L"Close Multiple Tabs"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_CLOSEALL_TORIGHT, L"Close All to the Right", L"Close Multiple Tabs"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_CLOSEALL_UNCHANGED, L"Close All Unchanged", L"Close Multiple Tabs"));
			itemUnitArray.push_back(MenuItemUnit(IDM_PINTAB, L"Pin Tab"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_SAVE, L"Save"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_SAVEAS, L"Save As..."));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_OPEN_FOLDER, L"Open Containing Folder in File Manager", L"Open into")); // NPLX: was "...in Explorer"
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_OPEN_CMD, L"Open Containing Folder in Terminal", L"Open into")); // NPLX: was "...in cmd"
			// NPLX: no "Open Containing Folder in PowerShell" (Windows only)
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_CONTAININGFOLDERASWORKSPACE, L"Open Containing Folder as Workspace", L"Open into"));
			itemUnitArray.push_back(MenuItemUnit(0, NULL, L"Open into"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_OPEN_DEFAULT_VIEWER, L"Open in Default Viewer", L"Open into"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_RENAME, L"Rename"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_DELETE, L"Move to Trash")); // NPLX: was "Move to Recycle Bin"
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_RELOAD, L"Reload"));
			itemUnitArray.push_back(MenuItemUnit(IDM_FILE_PRINT, L"Print"));
			itemUnitArray.push_back(MenuItemUnit(0, NULL));
			itemUnitArray.push_back(MenuItemUnit(IDM_EDIT_TOGGLEREADONLY, L"Read-Only in NotePadLX"));
			itemUnitArray.push_back(MenuItemUnit(IDM_EDIT_TOGGLESYSTEMREADONLY, L"Read-Only Attribute in File System")); // NPLX: the write permission
			itemUnitArray.push_back(MenuItemUnit(0, NULL));
			itemUnitArray.push_back(MenuItemUnit(IDM_EDIT_FULLPATHTOCLIP, L"Copy Full File Path", L"Copy to Clipboard"));
			itemUnitArray.push_back(MenuItemUnit(IDM_EDIT_FILENAMETOCLIP, L"Copy Filename", L"Copy to Clipboard"));
			itemUnitArray.push_back(MenuItemUnit(IDM_EDIT_CURRENTDIRTOCLIP, L"Copy Current Dir. Path", L"Copy to Clipboard"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_GOTO_START, L"Move to Start", L"Move Document"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_GOTO_END, L"Move to End", L"Move Document"));
			itemUnitArray.push_back(MenuItemUnit(0, NULL, L"Move Document"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_GOTO_ANOTHER_VIEW, L"Move to Other View", L"Move Document"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_CLONE_TO_ANOTHER_VIEW, L"Clone to Other View", L"Move Document"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_GOTO_NEW_INSTANCE, L"Move to New Instance", L"Move Document"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_LOAD_IN_NEW_INSTANCE, L"Open in New Instance", L"Move Document"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_TAB_COLOUR_1, L"Apply Color 1", L"Apply Color to Tab"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_TAB_COLOUR_2, L"Apply Color 2", L"Apply Color to Tab"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_TAB_COLOUR_3, L"Apply Color 3", L"Apply Color to Tab"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_TAB_COLOUR_4, L"Apply Color 4", L"Apply Color to Tab"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_TAB_COLOUR_5, L"Apply Color 5", L"Apply Color to Tab"));
			itemUnitArray.push_back(MenuItemUnit(IDM_VIEW_TAB_COLOUR_NONE, L"Remove Color", L"Apply Color to Tab"));

			// IMPORTANT: If any submenu entry is added/moved/removed, you have to change the value of tabCmSubMenuEntryPos[] in localization.cpp file
		}

		// upstream changeLangTabContextMenu: <Menu><TabBar>, the commands by CMDID and, for the default menu, the
		// submenus by their index (CMDID 0-4)
		static constexpr const wchar_t* subMenuNames[] = {
			L"Close Multiple Tabs", L"Open into", L"Copy to Clipboard", L"Move Document", L"Apply Color to Tab",
		};
		const bool translateFolders = !nppParam.hasCustomTabContextMenu();
		for (MenuItemUnit& item : itemUnitArray)
		{
			if (item._cmdID != 0 && !item._itemName.empty())
				_nativeLangSpeaker.getAlternativeNameFromTabContextMenu(item._itemName, static_cast<int>(item._cmdID), false, std::wstring(item._itemName));
			if (translateFolders && !item._parentFolderName.empty())
			{
				for (int i = 0; i < static_cast<int>(std::size(subMenuNames)); ++i)
				{
					if (item._parentFolderName == subMenuNames[i])
					{
						_nativeLangSpeaker.getAlternativeNameFromTabContextMenu(item._parentFolderName, i, false, subMenuNames[i]);
						break;
					}
				}
			}
		}

		_tabPopupMenu.create(this, itemUnitArray, [this](int cmdID) { return actionFor(cmdID); });
		_tabPopupMenu.setCommandHandler([this](int cmdID) { command(cmdID); });
	}

	setupColorSampleBitmapsOnMainMenuItems(); // the tab colour samples of this menu too

	// NPLX: commands not ported yet stay disabled, like in the main menu
	auto enableItem = [this](int cmdID, bool isEnable) {
		_tabPopupMenu.enableItem(cmdID, isEnable && isCommandPorted(cmdID));
	};

	const QAction* saveAction = actionFor(IDM_FILE_SAVE);
	bool isEnable = saveAction && saveAction->isEnabled();
	_tabPopupMenu.enableItem(IDM_FILE_SAVE, isEnable);

	Buffer* buf = _pEditView->getCurrentBuffer();
	bool isUserReadOnly = buf->getUserReadOnly();
	_tabPopupMenu.checkItem(IDM_EDIT_TOGGLEREADONLY, isUserReadOnly);

	bool isSysReadOnly = buf->getFileReadOnly();
	bool isInaccessible = buf->isInaccessible();
	bool isUntitled = buf->isUntitled();
	enableItem(IDM_EDIT_TOGGLEREADONLY, !isSysReadOnly && !buf->isMonitoringOn() &&
		!(nppParam.getNppGUI()._isFullReadOnlySavingForbidden));
	if (isInaccessible || isUntitled)
	{
		_tabPopupMenu.checkItem(IDM_EDIT_TOGGLESYSTEMREADONLY, false);
		enableItem(IDM_EDIT_TOGGLESYSTEMREADONLY, false);
	}
	else
	{
		enableItem(IDM_EDIT_TOGGLESYSTEMREADONLY, true);
		_tabPopupMenu.checkItem(IDM_EDIT_TOGGLESYSTEMREADONLY, isSysReadOnly);
	}

	bool isFileExisting = doesFileExist(buf->getFullPathName());
	enableItem(IDM_FILE_DELETE, isFileExisting);
	enableItem(IDM_FILE_RELOAD, isFileExisting);
	enableItem(IDM_FILE_OPEN_FOLDER, isFileExisting);
	enableItem(IDM_FILE_OPEN_CMD, isFileExisting);
	enableItem(IDM_FILE_CONTAININGFOLDERASWORKSPACE, isFileExisting);

	enableItem(IDM_FILE_OPEN_DEFAULT_VIEWER, isFileExisting); // NPLX: xdg-open handles any existing file (upstream isAssoCommandExisting)

	bool isDirty = buf->isDirty();
	enableItem(IDM_VIEW_GOTO_ANOTHER_VIEW, !isInaccessible);
	enableItem(IDM_VIEW_CLONE_TO_ANOTHER_VIEW, !isInaccessible);
	enableItem(IDM_VIEW_GOTO_NEW_INSTANCE, !isInaccessible && !isDirty && !isUntitled);
	enableItem(IDM_VIEW_LOAD_IN_NEW_INSTANCE, !isInaccessible && !isDirty && !isUntitled);

	enableItem(IDM_FILE_SAVEAS, !isInaccessible);
	enableItem(IDM_FILE_RENAME, !isInaccessible);

	bool isTabPinEnabled = nppParam.getNppGUI()._tabStatus & TAB_PINBUTTON;
	if (QAction* pinAction = _tabPopupMenu.action(IDM_PINTAB))
	{
		wstring newName;
		if (isTabPinEnabled && buf->isPinned())
			_nativeLangSpeaker.getAlternativeNameFromTabContextMenu(newName, IDM_PINTAB, true, L"Unpin Tab");
		else
			_nativeLangSpeaker.getAlternativeNameFromTabContextMenu(newName, IDM_PINTAB, false, L"Pin Tab");
		pinAction->setText(QString::fromStdWString(newName));
	}
	enableItem(IDM_PINTAB, isTabPinEnabled);

	_tabPopupMenu.display(globalPos);
}

// ============================================================================
// Bookmarks (Notepad_plus.h / Notepad_plus.cpp)
// ============================================================================

void Notepad_plus::bookmarkAdd(intptr_t lineno) const
{
	if (lineno == -1)
		lineno = _pEditView->getCurrentLineNumber();
	if (!bookmarkPresent(lineno))
		_pEditView->execute(SCI_MARKERADD, lineno, MARK_BOOKMARK);
}

void Notepad_plus::bookmarkDelete(size_t lineno) const
{
	if (lineno == static_cast<size_t>(-1))
		lineno = _pEditView->getCurrentLineNumber();
	while (bookmarkPresent(lineno))
		_pEditView->execute(SCI_MARKERDELETE, lineno, MARK_BOOKMARK);
}

bool Notepad_plus::bookmarkPresent(intptr_t lineno) const
{
	if (lineno == -1)
		lineno = _pEditView->getCurrentLineNumber();
	LRESULT state = _pEditView->execute(SCI_MARKERGET, lineno);
	return ((state & (1 << MARK_BOOKMARK)) != 0);
}

void Notepad_plus::bookmarkToggle(intptr_t lineno) const
{
	if (lineno == -1)
		lineno = _pEditView->getCurrentLineNumber();

	if (bookmarkPresent(lineno))
		bookmarkDelete(lineno);
	else
		bookmarkAdd(lineno);
}

void Notepad_plus::bookmarkNext(bool forwardScan)
{
	size_t lineno = _pEditView->getCurrentLineNumber();
	int sci_marker = SCI_MARKERNEXT;
	size_t lineStart = lineno + 1;	//Scan starting from next line
	int lineRetry = 0;				//If not found, try from the beginning
	if (!forwardScan)
	{
		lineStart = lineno - 1;		//Scan starting from previous line
		lineRetry = int(_pEditView->execute(SCI_GETLINECOUNT));	//If not found, try from the end
		sci_marker = SCI_MARKERPREVIOUS;
	}
	intptr_t nextLine = _pEditView->execute(sci_marker, lineStart, 1 << MARK_BOOKMARK);
	if (nextLine < 0)
		nextLine = _pEditView->execute(sci_marker, lineRetry, 1 << MARK_BOOKMARK);

	if (nextLine < 0)
		return;

	_pEditView->execute(SCI_ENSUREVISIBLEENFORCEPOLICY, nextLine);
	_pEditView->execute(SCI_GOTOLINE, nextLine);
}

void Notepad_plus::bookmarkClearAll() const
{
	_pEditView->execute(SCI_MARKERDELETEALL, MARK_BOOKMARK);
}

// ============================================================================
// Window events
// ============================================================================

bool Notepad_plus::isInTray() const
{
	return _pTrayIco && _pTrayIco->isVisible();
}

void Notepad_plus::updateTrayIconMenu()
{
	// upstream reloadLang: changeLangTrayIconContexMenu
	if (!_pTrayIco || !_pTrayIco->contextMenu())
		return;
	for (QAction* action : _pTrayIco->contextMenu()->actions())
	{
		const QVariant rcText = action->property(rcTextProperty);
		if (rcText.isValid())
			action->setText(QString::fromStdWString(_nativeLangSpeaker.getTrayIconMenuString(action->data().toInt(), rcText.toString().toStdWString())));
	}
}

void Notepad_plus::minimizeToTray()
{
	// upstream WM_SYSCOMMAND: trayIconControler ADD, showFloatingContainers(false), minimizeDialogs(), SW_HIDE
	if (!_pTrayIco)
	{
		_pTrayIco = new QSystemTrayIcon(QApplication::windowIcon(), this);
		_pTrayIco->setToolTip(QStringLiteral("NotePadLX"));

		// upstream IDR_SYSTRAYPOPUP_MENU, translated by changeLangTrayIconContexMenu
		auto* trayMenu = new QMenu(this);
		auto addItem = [this, trayMenu](int id, const wchar_t* text) {
			const wstring label = _nativeLangSpeaker.getTrayIconMenuString(id, text);
			QAction* action = trayMenu->addAction(QString::fromStdWString(label), this, [this, id]() { command(id); });
			action->setData(id);
			action->setProperty(rcTextProperty, QString::fromWCharArray(text));
		};
		addItem(IDM_SYSTRAYPOPUP_ACTIVATE, L"Activate");
		trayMenu->addSeparator();
		addItem(IDM_SYSTRAYPOPUP_NEWDOC, L"New");
		addItem(IDM_SYSTRAYPOPUP_NEW_AND_PASTE, L"New and Paste");
		addItem(IDM_SYSTRAYPOPUP_OPENFILE, L"Open...");
		trayMenu->addSeparator();
		addItem(IDM_SYSTRAYPOPUP_CLOSE, L"Close Tray Icon");
		_pTrayIco->setContextMenu(trayMenu);

		connect(_pTrayIco, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
			if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
				restoreFromTray();
			else if (reason == QSystemTrayIcon::MiddleClick)
				command(IDM_SYSTRAYPOPUP_NEW_AND_PASTE);
		});
	}
	_pTrayIco->show();

	_hiddenInTray.clear();
	for (QWidget* w : QApplication::topLevelWidgets())
	{
		// a top-level window of this one (isAncestorOf stops at window boundaries)
		QWidget* owner = w->parentWidget();
		while (owner && owner != this)
			owner = owner->parentWidget();
		if (w != this && owner == this && w->isVisible())
		{
			_hiddenInTray.push_back(w);
			w->hide();
		}
	}
	hide();
}

void Notepad_plus::showFromTray()
{
	if (isMinimized())
		setWindowState(windowState() & ~Qt::WindowMinimized);
	show();
	raise();
	activateWindow();
	for (const QPointer<QWidget>& w : _hiddenInTray)
	{
		if (w)
			w->show();
	}
	_hiddenInTray.clear();
}

void Notepad_plus::restoreFromTray()
{
	showFromTray();
	_pEditView->setFocus(); // upstream grabFocus
	if (_pTrayIco)
		_pTrayIco->hide();
}

void Notepad_plus::changeEvent(QEvent* event)
{
	QMainWindow::changeEvent(event);

	// upstream WM_SYSCOMMAND SC_MINIMIZE with "Minimize to" or "Minimize / Close to" the system tray. NPLX: on
	// Wayland a window is only told it is minimized when the compositor says so (KDE does, GNOME has no tray)
	if (event->type() != QEvent::WindowStateChange || !isMinimized())
		return;
	const int toTray = NppParameters::getInstance().getNppGUI()._isMinimizedToTray;
	if ((toTray == sta_minimize || toTray == sta_minimize_close) && QSystemTrayIcon::isSystemTrayAvailable())
		QTimer::singleShot(0, this, [this]() { minimizeToTray(); });
}

void Notepad_plus::closeEvent(QCloseEvent* event)
{
	// upstream WM_SYSCOMMAND SC_CLOSE with "Close to" or "Minimize / Close to" the system tray: the close button of the
	// window (a spontaneous close event), not File > Exit
	NppParameters& nppParam = NppParameters::getInstance();
	const NppGUI& nppgui = nppParam.getNppGUI();
	if (event->spontaneous() && (nppgui._isMinimizedToTray == sta_close || nppgui._isMinimizedToTray == sta_minimize_close)
		&& QSystemTrayIcon::isSystemTrayAvailable())
	{
		event->ignore();
		minimizeToTray();
		return;
	}

	// upstream WM_CLOSE (NppBigSwitch.cpp)
	notifyPluginsFromNpp(NPPN_BEFORESHUTDOWN, 0);

	bool isSnapshotMode = nppgui.isSnapshotMode();
	if (isSnapshotMode)
	{
		MainFileManager.backupCurrentBuffer();
	}

	Session currentSession;
	if (!((nppgui._multiInstSetting == monoInst) && !nppgui._rememberLastSession))
		getCurrentOpenedFiles(currentSession, true);

	if (nppgui._rememberLastSession)
	{
		//Lock the recent file list so it isn't populated with opened files
		//Causing them to show on restart even though they are loaded by session
		_lastRecentFileList.setLock(true);	//only lock when the session is remembered
	}

	_isAttemptingCloseOnQuit = true;
	bool allClosed = fileCloseAll(false, isSnapshotMode);	//try closing files before doing anything else
	_isAttemptingCloseOnQuit = false;

	if (nppgui._rememberLastSession)
		_lastRecentFileList.setLock(false);	//only unlock when the session is remembered

	if (!saveProjectPanelsParams()) allClosed = false; //writeProjectPanelsSettings
	saveFileBrowserParam();

	if (!allClosed && !nppParam.isEndSessionCritical())
	{
		// cancelled by user
		notifyPluginsFromNpp(NPPN_CANCELSHUTDOWN, 0);
		event->ignore();
		return; // abort quitting
	}

	// from this point on the Notepad++ exit is inevitable
	g_bNppExitFlag.store(true); // thread-safe op
	if (_backupTimer)
		_backupTimer->stop();

	notifyPluginsFromNpp(NPPN_SHUTDOWN, 0);

	// saveScintillasZoom + saveGUIParams (the parts ported so far)
	NppGUI& nppGUI = nppParam.getNppGUI();
	if (!isMaximized())
	{
		nppGUI._appPos.right = width();
		nppGUI._appPos.bottom = height();
	}
	nppGUI._isMaximized = isMaximized();
	nppGUI._userDefineDlgStatus = (_userDefineDlg->isDocked() ? UDD_DOCKED : 0) | (_userDefineDlg->isVisible() ? UDD_SHOW : 0);
	ScintillaViewParams& svp = const_cast<ScintillaViewParams&>(nppParam.getSVP());
	svp._zoom = static_cast<int>(_mainEditView->execute(SCI_GETZOOM));
	svp._zoom2 = static_cast<int>(_subEditView->execute(SCI_GETZOOM));

	saveDockingParams();
	//
	// saving shortcuts.xml: it should be done before "saveGUIParams" for recalculeting its HMAC to save in config.xml
	//
	saveShortcuts();
	saveUserDefineLangs();
	nppParam.createXmlTreeFromGUIParams();
	_findReplaceDlg->saveFindHistory(); // upstream saveFindHistory()
	nppParam.writeFindHistory();
	_lastRecentFileList.saveLRFL(); //writeRecentFileHistorySettings, writeHistory
	nppParam.saveConfig_xml();

	if (!_isNppSessionSavedAtExit)
	{
		_isNppSessionSavedAtExit = true; // prevents emptying of the session.xml file on another WM_ENDSESSION or WM_CLOSE
		//
		// saving session.xml
		//
		if (nppgui._rememberLastSession && !nppgui._isCmdlineNosessionActivated)
			saveSession(currentSession);
	}

	event->accept();
}


// upstream Notepad_plus::menuID2LangType (verbatim)
LangType Notepad_plus::menuID2LangType(int cmdID)
{
	switch (cmdID)
	{
        case IDM_LANG_C	:
            return L_C;
        case IDM_LANG_CPP :
            return L_CPP;
        case IDM_LANG_JAVA :
            return L_JAVA;
        case IDM_LANG_CS :
            return L_CS;
        case IDM_LANG_HTML :
            return L_HTML;
        case IDM_LANG_XML :
            return L_XML;
        case IDM_LANG_JS :
			return L_JAVASCRIPT;
		case IDM_LANG_JSON:
			return L_JSON;
		case IDM_LANG_JSON5:
			return L_JSON5;
        case IDM_LANG_PHP :
            return L_PHP;
        case IDM_LANG_ASP :
            return L_ASP;
        case IDM_LANG_JSP :
            return L_JSP;
        case IDM_LANG_CSS :
            return L_CSS;
        case IDM_LANG_LUA :
            return L_LUA;
        case IDM_LANG_PERL :
            return L_PERL;
        case IDM_LANG_PYTHON :
            return L_PYTHON;
        case IDM_LANG_PASCAL :
            return L_PASCAL;
        case IDM_LANG_BATCH :
            return L_BATCH;
        case IDM_LANG_OBJC :
            return L_OBJC;
        case IDM_LANG_VB :
            return L_VB;
        case IDM_LANG_SQL :
            return L_SQL;
        case IDM_LANG_MSSQL :
            return L_MSSQL;
        case IDM_LANG_ASCII :
            return L_ASCII;
        case IDM_LANG_TEXT :
            return L_TEXT;
        case IDM_LANG_RC :
            return L_RC;
        case IDM_LANG_MAKEFILE :
            return L_MAKEFILE;
        case IDM_LANG_INI :
            return L_INI;
        case IDM_LANG_TEX :
            return L_TEX;
        case IDM_LANG_FORTRAN :
            return L_FORTRAN;
		case IDM_LANG_FORTRAN_77 :
			return L_FORTRAN_77;
        case IDM_LANG_BASH :
            return L_BASH;
        case IDM_LANG_FLASH :
            return L_FLASH;
		case IDM_LANG_NSIS :
            return L_NSIS;
		case IDM_LANG_TCL :
            return L_TCL;
		case IDM_LANG_LISP :
			return L_LISP;
		case IDM_LANG_SCHEME :
			return L_SCHEME;
		case IDM_LANG_ASM :
            return L_ASM;
		case IDM_LANG_DIFF :
            return L_DIFF;
		case IDM_LANG_PROPS :
            return L_PROPS;
		case IDM_LANG_PS:
            return L_PS;
		case IDM_LANG_RUBY:
            return L_RUBY;
		case IDM_LANG_SMALLTALK:
            return L_SMALLTALK;
		case IDM_LANG_VHDL :
            return L_VHDL;
        case IDM_LANG_KIX :
            return L_KIX;
        case IDM_LANG_CAML :
            return L_CAML;
        case IDM_LANG_ADA :
            return L_ADA;
        case IDM_LANG_VERILOG :
            return L_VERILOG;
		case IDM_LANG_MATLAB :
            return L_MATLAB;
		case IDM_LANG_HASKELL :
            return L_HASKELL;
        case IDM_LANG_AU3 :
            return L_AU3;
		case IDM_LANG_INNO :
            return L_INNO;
		case IDM_LANG_CMAKE :
            return L_CMAKE;
		case IDM_LANG_YAML :
			return L_YAML;
        case IDM_LANG_COBOL :
            return L_COBOL;
        case IDM_LANG_D :
            return L_D;
        case IDM_LANG_GUI4CLI :
            return L_GUI4CLI;
        case IDM_LANG_POWERSHELL :
            return L_POWERSHELL;
        case IDM_LANG_R :
            return L_R;
		case IDM_LANG_COFFEESCRIPT :
            return L_COFFEESCRIPT;
		case IDM_LANG_BAANC:
			return L_BAANC;
		case IDM_LANG_SREC :
            return L_SREC;
		case IDM_LANG_IHEX :
            return L_IHEX;
		case IDM_LANG_TEHEX :
            return L_TEHEX;
		case IDM_LANG_SWIFT:
			return L_SWIFT;
        case IDM_LANG_ASN1 :
            return L_ASN1;
        case IDM_LANG_AVS :
            return L_AVS;
        case IDM_LANG_BLITZBASIC :
            return L_BLITZBASIC;
        case IDM_LANG_PUREBASIC :
            return L_PUREBASIC;
        case IDM_LANG_FREEBASIC :
            return L_FREEBASIC;
        case IDM_LANG_CSOUND :
            return L_CSOUND;
        case IDM_LANG_ERLANG :
            return L_ERLANG;
        case IDM_LANG_ESCRIPT :
            return L_ESCRIPT;
        case IDM_LANG_FORTH :
            return L_FORTH;
        case IDM_LANG_LATEX :
            return L_LATEX;
        case IDM_LANG_MMIXAL :
            return L_MMIXAL;
        case IDM_LANG_NIM :
            return L_NIM;
        case IDM_LANG_NNCRONTAB :
            return L_NNCRONTAB;
        case IDM_LANG_OSCRIPT :
            return L_OSCRIPT;
        case IDM_LANG_REBOL :
            return L_REBOL;
        case IDM_LANG_REGISTRY :
            return L_REGISTRY;
        case IDM_LANG_RUST :
            return L_RUST;
        case IDM_LANG_SPICE :
            return L_SPICE;
        case IDM_LANG_TXT2TAGS :
            return L_TXT2TAGS;
        case IDM_LANG_VISUALPROLOG:
            return L_VISUALPROLOG;
        case IDM_LANG_TYPESCRIPT:
            return L_TYPESCRIPT;
        case IDM_LANG_GDSCRIPT:
            return L_GDSCRIPT;
        case IDM_LANG_HOLLYWOOD:
            return L_HOLLYWOOD;	    
        case IDM_LANG_GOLANG:
            return L_GOLANG;
        case IDM_LANG_RAKU:
            return L_RAKU;
        case IDM_LANG_TOML:
            return L_TOML;
        case IDM_LANG_SAS:
            return L_SAS;
        case IDM_LANG_ERRORLIST:
            return L_ERRORLIST;
        case IDM_LANG_ESCSEQ:
            return L_ESCSEQ;
        case IDM_LANG_STTXT:
            return L_STTXT;
        case IDM_LANG_USER:
            return L_USER;
		default:
		{
			if (cmdID >= IDM_LANG_USER && cmdID <= IDM_LANG_USER_LIMIT)
			{
				return L_USER;
			}
			break; 
		}
	}
	return L_EXTERNAL;
}
