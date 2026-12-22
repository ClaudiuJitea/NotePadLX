// Markdown Table Editor 11.2.2 - align and edit Markdown pipe tables
// Copyright (c) 2026 krotname, GPL-3.0-or-later (see LICENSE and NOTICE.md)
// https://github.com/krotname/NppMarkdownTableEditor
//
// NotePadLX port. The table core (upstream/MarkdownTableCore.*), the automatic formatting state
// (upstream/AutoFormatCoordinator.*) and the 20 UI languages (upstream/PluginLocalization.*) are upstream's files,
// unchanged. This file is upstream's src/PluginDefinition.cpp and MarkdownTableEditorPlugin.cpp: the editor work is
// kept as it is (Scintilla messages through a ::SendMessage shim); the Win32 parts are replaced by Qt:
//  - the Insert table and Word Wrap warning dialogs: QDialogs with upstream's texts and checks;
//  - menu names: the localized names, the shortcut shown by NotePadLX (upstream writes "\t<shortcut>" itself);
//    the plugin submenu takes the localized title, as upstream;
//  - toolbar icons: upstream's 16x16 pixel drawings, saved as PNG files in the plugin config dir;
//  - the window subclassing: an event filter on the two editors (resize, zoom and Enter) and QTimers in place of
//    WM_TIMER;
//  - MarkdownTableEditor.ini: the same [AutoFormat] AutoFit/AutoAlign and [Warnings] HideWordWrapAutoFitWarning
//    keys (written with nplx::Settings, so comments in the file are not kept).
// NPLX: the plugin's default shortcuts are Ctrl+Alt+Shift+<key>; NotePadLX leaves any that another command already
//       uses off (they can be set in the Shortcut Mapper).
// NPLX: the UI language comes from NPPM_GETNATIVELANGFILENAME only (upstream also reads %APPDATA%\Notepad++\nativeLang.xml
//       when Notepad++ gives no name).

#include "NplxPluginKit.h"

#include "MarkdownTableCore.h"
#include "AutoFormatCoordinator.h"
#include "PluginCommands.h"
#include "PluginLocalization.h"
#include "PluginSettings.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QTimer>
#include <QVBoxLayout>

#include "VirtualKeys.h"

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

// ---- what upstream's PluginDefinition.h and <windows.h> gave this file
using HWND = NppHandle;
#define nppData (nplx::host().data())
const int nbFunc = 20;
const char NPP_PLUGIN_NAME[] = "Markdown Table Editor";
constexpr unsigned nplxKeyDown = 0x0100; // WM_KEYDOWN, for upstream's Enter test

// ::SendMessage(<NotePadLX or an editor>, ...)
static LRESULT SendMessage(HWND h, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (!h)
		return 0;
	return h == nplx::host().data()._nppHandle ? nplx::host().npp(message, wParam, lParam) : nplx::host().sciOn(h, message, wParam, lParam);
}

static QWidget* mainWindow() { return static_cast<QWidget*>(nplx::host().data()._nppHandle); }
static QString wide(const wchar_t* text) { return text ? QString::fromWCharArray(text) : QString(); }

void commandMenuInit();
void refreshUiLanguageFromNotepad();
void registerToolbarIcons();
void refreshAutoFitTableUi();
void refreshAutoAlignTableUi();
void checkWordWrapAutoFitWarning();
void handleScintillaUpdateUi(const SCNotification *notification);
void handleScintillaModified(const SCNotification *notification);
void handleScintillaZoom(const SCNotification *notification);
void handleGlobalModified();
void handleInitialAutoTableFormatForBuffer(const SCNotification *notification);
void handleInitialAutoTableFormatForCurrentBuffer();
void forgetInitialAutoTableFormatForBuffer(const SCNotification *notification);
void loadPendingAutoFormatSettings();
void installFitToWindowResizeHooks();
void removeFitToWindowResizeHooks();
void pluginCleanUp();
void commandMenuCleanUp();
bool setCommand(size_t index, const wchar_t *cmdName, PFUNCPLUGINCMD pFunc, ShortcutKey *sk = NULL, bool check0nInit = false);
void alignTable();
void nextCell();
void previousCell();
void insertRowBelow();
void deleteRow();
void insertColumnRight();
void deleteColumn();
void narrowColumn();
void widenColumn();
void moveRowUp();
void moveRowDown();
void moveColumnLeft();
void moveColumnRight();
void sortRowsAscending();
void sortRowsDescending();
void convertCsvTsvSelectionToTable();
void insertTable();
void wrapLongCells();
void toggleAutoFitTable();
void toggleAutoAlignTable();


//
// The plugin data that Notepad++ needs
//
FuncItem funcItem[nbFunc];


using namespace MarkdownTablePlugin;

namespace
{
struct TableSizeDialogState
{
	std::size_t columns = 3;
	std::size_t dataRows = 3;
	bool accepted = false;
};

struct WordWrapAutoFitWarningDialogState
{
	bool dontShowAgain = false;
};

enum class CaretPlacement
{
	ActionTarget,
	PreserveCellOffset
};

struct InsertText
{
	std::string text;
	std::size_t caretDelta = 0;
};

struct CellBounds
{
	bool found = false;
	std::size_t cellStart = 0;
	std::size_t cellEnd = 0;
	std::size_t contentStart = 0;
	std::size_t contentEnd = 0;
};

struct CellCaretSnapshot
{
	bool valid = false;
	std::size_t row = 0;
	std::size_t logicalRow = 0;
	std::size_t column = 0;
	std::size_t offset = 0;
	std::string prefix;
};

struct CellCaretPosition
{
	bool found = false;
	std::size_t row = 0;
	std::size_t columnOffset = 0;
};

struct LogicalRowMap
{
	std::size_t columns = 0;
	std::vector<std::size_t> baseRowForRow;
	std::vector<std::size_t> logicalRowForRow;
};

struct DocumentTableRange
{
	std::size_t firstLine = 0;
	std::size_t lastLine = 0;
};

struct DocumentTableReplacement
{
	std::size_t firstLine = 0;
	std::size_t lastLine = 0;
	std::string text;
};

const int tableSizeColumnsId = 1001;
const int tableSizeRowsId = 1002;
const int wordWrapAutoFitDontShowAgainId = 1003;
const UINT tableSizeMaxColumns = 50;
const UINT tableSizeMaxRows = 200;


ShortcutKey g_alignShortcut = { true, true, true, '1' };
ShortcutKey g_nextCellShortcut = { true, true, true, '2' };
ShortcutKey g_previousCellShortcut = { true, true, true, '3' };
ShortcutKey g_insertRowShortcut = { true, true, true, '4' };
ShortcutKey g_deleteRowShortcut = { true, true, true, '5' };
ShortcutKey g_insertColumnShortcut = { true, true, true, '6' };
ShortcutKey g_deleteColumnShortcut = { true, true, true, '7' };
ShortcutKey g_narrowColumnShortcut = { true, true, true, VK_OEM_COMMA };
ShortcutKey g_widenColumnShortcut = { true, true, true, VK_OEM_PERIOD };
ShortcutKey g_moveRowUpShortcut = { true, true, true, '8' };
ShortcutKey g_moveRowDownShortcut = { true, true, true, '9' };
ShortcutKey g_moveColumnLeftShortcut = { true, true, true, VK_OEM_4 };
ShortcutKey g_moveColumnRightShortcut = { true, true, true, VK_OEM_6 };
ShortcutKey g_sortRowsAscendingShortcut = { true, true, true, VK_OEM_PLUS };
ShortcutKey g_sortRowsDescendingShortcut = { true, true, true, VK_OEM_MINUS };
ShortcutKey g_convertCsvTsvShortcut = { true, true, true, '0' };
ShortcutKey g_insertTableShortcut = { true, true, true, VK_OEM_5 };
ShortcutKey g_wrapLongCellsShortcut = { true, true, true, 'W' };
ShortcutKey g_autoAlignTableShortcut = { true, true, true, 'A' };
ShortcutKey g_autoFitTableShortcut = { true, true, true, 'F' };

static_assert(nbFunc == commandCount, "Plugin command ABI must match localization");
const UINT fitToWindowResizeDelayMs = 160;
const std::size_t wrapStabilizationPassLimit = 8;

// Win32 resources live for the plugin; coordinator owns buffer/view lifetimes.
struct PluginRuntimeState
{
	AutoFormatCoordinator autoFormat;
	PluginLocalization localization;
	PluginSettings settings;
	bool wordWrapWarningComboActive = false;
	bool autoFormatSettingsLoaded = false;
	bool resizeHooksInstalled = false;
	std::string toolbarImages[nbFunc];
	std::string toolbarDarkImages[nbFunc];
} g_runtime;

uptr_t currentBufferId();
bool selectionEmpty(HWND scintilla);
EditorView editorView(HWND scintilla)
{
	return scintilla == nppData._scintillaSecondHandle ? EditorView::Secondary : EditorView::Main;
}

void cancelFitToWindowResizeTimers();

struct PluginEditGuard
{
	PluginEditGuard()
	{
		g_runtime.autoFormat.beginPluginEdit(currentBufferId());
		cancelFitToWindowResizeTimers();
	}
	~PluginEditGuard()
	{
		g_runtime.autoFormat.endPluginEdit();
		cancelFitToWindowResizeTimers();
	}
	PluginEditGuard(const PluginEditGuard &) = delete;
	PluginEditGuard &operator=(const PluginEditGuard &) = delete;
};

bool shouldPreserveEnterColumn(bool activeEditor, bool emptySelection, bool tableLine, UINT message, WPARAM key);
bool captureEnterColumnToPreserve(HWND hwnd, UINT message, WPARAM key, std::size_t &column);
void restoreEnterColumn(HWND hwnd, std::size_t column);

const UiText &uiText() { return g_runtime.localization.uiText(); }
const wchar_t *commandMenuText(std::size_t index) { return g_runtime.localization.commandMenuText(index); }

// NPLX: the name without upstream's "\t<shortcut>" (NotePadLX shows the shortcut of the command)
std::string commandItemName(std::size_t index)
{
	return wide(g_runtime.localization.commandText(index)).toStdString();
}

void applyCommandNames()
{
	for (int index = 0; index < nbFunc; ++index)
		nplx::setItemName(funcItem[index], commandItemName(static_cast<std::size_t>(index)).c_str());
}

void setUiLanguage(UiLanguage language)
{
	g_runtime.localization.setLanguage(language);
	applyCommandNames();
}

HWND currentScintilla()
{
	int which = -1;
	::SendMessage(nppData._nppHandle, NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&which));
	if (which == -1)
		return NULL;
	return which == 0 ? nppData._scintillaMainHandle : nppData._scintillaSecondHandle;
}

void showMessage(const wchar_t *message)
{
	QMessageBox box(QMessageBox::Information, wide(uiText().pluginMenuName), wide(message), QMessageBox::Ok, mainWindow());
	box.setObjectName(QStringLiteral("MarkdownTableEditorMessage"));
	box.exec();
}

std::wstring pluginConfigFilePath()
{
	if (!nppData._nppHandle)
		return std::wstring();
	const std::string dir = nplx::host().pluginsConfigDir();
	if (dir.empty())
		return std::wstring();
	return (QString::fromStdString(dir) + QStringLiteral("/MarkdownTableEditor.ini")).toStdWString();
}

bool wordWrapAutoFitWarningSuppressed()
{
	return g_runtime.settings.wordWrapAutoFitWarningSuppressed(pluginConfigFilePath());
}

void setWordWrapAutoFitWarningSuppressed(bool suppressed)
{
	g_runtime.settings.setWordWrapAutoFitWarningSuppressed(pluginConfigFilePath(), suppressed);
}

// Power is applied first: enabling it forces Light on, as when the user toggles it.
void applyAutoFormatSettings(const std::wstring &path)
{
	g_runtime.autoFormat.setAutoFitEnabled(g_runtime.settings.autoFitEnabled(path));
	g_runtime.autoFormat.setAutoAlignEnabled(g_runtime.settings.autoAlignEnabled(path));
	g_runtime.autoFormatSettingsLoaded = !path.empty();
}

void saveAutoFormatSettings()
{
	if (!g_runtime.settings.setAutoFormatEnabled(pluginConfigFilePath(), g_runtime.autoFormat.autoFitEnabled(), g_runtime.autoFormat.autoAlignEnabled()) && nppData._nppHandle)
		QMessageBox::warning(mainWindow(), wide(uiText().pluginMenuName),
			QStringLiteral("Could not save automatic formatting settings. The change applies only to this session; previously saved settings may return after restarting Notepad++. Check write access to the plugin configuration directory."));
}

bool standardWordWrapEnabledForMode(LRESULT wrapMode)
{
	return wrapMode != SC_WRAP_NONE;
}

bool standardWordWrapEnabled(HWND scintilla)
{
	if (!scintilla)
		return false;

	const LRESULT wrapMode = ::SendMessage(scintilla, SCI_GETWRAPMODE, 0, 0);
	return standardWordWrapEnabledForMode(wrapMode);
}

bool shouldShowWordWrapAutoFitWarning(bool autoFitEnabled, bool wordWrapEnabled, bool warningSuppressed)
{
	return autoFitEnabled && wordWrapEnabled && !warningSuppressed;
}


bool promptWordWrapAutoFitWarning(WordWrapAutoFitWarningDialogState &state)
{
	if (!nppData._nppHandle)
		return false;

	const UiText &text = uiText();
	QDialog dialog(mainWindow());
	dialog.setObjectName(QStringLiteral("MarkdownTableEditorWordWrapAutoFitWarning"));
	dialog.setWindowTitle(wide(text.wordWrapAutoFitWarningTitle));
	auto *layout = new QVBoxLayout(&dialog);
	auto *message = new QLabel(wide(text.wordWrapAutoFitWarningMessage).replace(QStringLiteral("\r\n"), QStringLiteral("\n")));
	message->setWordWrap(true);
	message->setMinimumWidth(404);
	layout->addWidget(message);
	auto *check = new QCheckBox(wide(text.doNotShowAgain));
	check->setObjectName(QStringLiteral("doNotShowAgain"));
	layout->addWidget(check);
	auto *ok = new QPushButton(wide(text.okButton));
	ok->setObjectName(QStringLiteral("ok"));
	ok->setDefault(true);
	layout->addWidget(ok, 0, Qt::AlignHCenter);
	QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
	ok->setFocus();
	dialog.exec();
	state.dontShowAgain = check->isChecked();
	return true;
}

void checkWordWrapAutoFitWarningInternal()
{
	const bool comboActive = g_runtime.autoFormat.autoFitEnabled() && standardWordWrapEnabled(currentScintilla());
	if (!comboActive)
	{
		g_runtime.wordWrapWarningComboActive = false;
		return;
	}
	if (g_runtime.wordWrapWarningComboActive)
		return;
	if (!nppData._nppHandle || !mainWindow()->isVisible())
		return;

	g_runtime.wordWrapWarningComboActive = true;
	if (!shouldShowWordWrapAutoFitWarning(g_runtime.autoFormat.autoFitEnabled(), true, wordWrapAutoFitWarningSuppressed()))
		return;

	WordWrapAutoFitWarningDialogState state;
	if (promptWordWrapAutoFitWarning(state) && state.dontShowAgain)
		setWordWrapAutoFitWarningSuppressed(true);
}

std::string nativeLangFileName()
{
	if (!nppData._nppHandle)
		return std::string();

	const LRESULT required = ::SendMessage(nppData._nppHandle, NPPM_GETNATIVELANGFILENAME, 0, 0);
	if (required <= 0)
		return std::string();

	std::vector<char> buffer(static_cast<std::size_t>(required) + 1, '\0');
	const LRESULT copied = ::SendMessage(nppData._nppHandle, NPPM_GETNATIVELANGFILENAME, static_cast<WPARAM>(buffer.size()), reinterpret_cast<LPARAM>(&buffer[0]));
	if (copied <= 0)
		return std::string();

	return std::string(&buffer[0], static_cast<std::size_t>(copied));
}


std::string resolvedNativeLangFileName()
{
	const std::string fromNotepad = nativeLangFileName();
	if (!fromNotepad.empty())
		return fromNotepad;
	return nativeLangFileNameFromDisk();
}

void refreshUiLanguageState()
{
	setUiLanguage(languageFromNativeLangFileName(resolvedNativeLangFileName()));
}

[[maybe_unused]] bool isPluginCommandId(UINT menuId)
{
	if (menuId == static_cast<UINT>(-1))
		return false;

	for (int index = 0; index < nbFunc; ++index)
	{
		if (funcItem[index]._cmdID != 0 && menuId == static_cast<UINT>(funcItem[index]._cmdID))
			return true;
	}
	return false;
}









// the plugin's actions in the Plugins menu (one QAction is also the toolbar button)
QAction *commandAction(std::size_t index)
{
	if (!nppData._nppHandle || index >= static_cast<std::size_t>(nbFunc) || funcItem[index]._cmdID == 0)
		return nullptr;
	auto *pluginsMenu = reinterpret_cast<QMenu *>(::SendMessage(nppData._nppHandle, NPPM_GETMENUHANDLE, NPPPLUGINMENU, 0));
	if (!pluginsMenu)
		return nullptr;
	for (QAction *action : pluginsMenu->findChildren<QAction *>())
		if (!action->menu() && action->data().toInt() == funcItem[index]._cmdID)
			return action;
	return nullptr;
}

void updateNotepadPluginMenu()
{
	QAction *first = commandAction(0);
	if (!first)
		return;
	for (QObject *parent = first->parent(); parent; parent = parent->parent())
		if (auto *menu = qobject_cast<QMenu *>(parent))
		{
			// the plugin's submenu: its action in the Plugins menu
			if (QAction *menuAction = menu->menuAction())
				menuAction->setText(wide(uiText().pluginMenuName));
			break;
		}
	for (int index = 0; index < nbFunc; ++index)
		if (QAction *action = commandAction(static_cast<std::size_t>(index)))
		{
			const QString text = action->text();
			const qsizetype tab = text.indexOf(QLatin1Char('\t'));
			action->setText(QString::fromStdString(commandItemName(static_cast<std::size_t>(index))) + (tab >= 0 ? text.mid(tab) : QString()));
		}
}

std::uint32_t argb(unsigned char alpha, unsigned char red, unsigned char green, unsigned char blue)
{
	return (static_cast<std::uint32_t>(alpha) << 24) |
		(static_cast<std::uint32_t>(red) << 16) |
		(static_cast<std::uint32_t>(green) << 8) |
		static_cast<std::uint32_t>(blue);
}

void setIconPixel(std::uint32_t *pixels, int x, int y, std::uint32_t color)
{
	if (!pixels || x < 0 || x >= 16 || y < 0 || y >= 16)
		return;
	pixels[y * 16 + x] = color;
}

void drawIconHorizontalLine(std::uint32_t *pixels, int x1, int x2, int y, std::uint32_t color)
{
	for (int x = x1; x <= x2; ++x)
		setIconPixel(pixels, x, y, color);
}

void drawIconVerticalLine(std::uint32_t *pixels, int x, int y1, int y2, std::uint32_t color)
{
	for (int y = y1; y <= y2; ++y)
		setIconPixel(pixels, x, y, color);
}

enum class ToolbarIconKind
{
	TableFitWidth,
	TableAutoFitWidth,
	TableAlign,
	TableAutoAlign,
	TableNextCell,
	TablePreviousCell,
	TableInsertRow,
	TableDeleteRow,
	TableInsertColumn,
	TableDeleteColumn,
	TableNarrowColumn,
	TableWidenColumn,
	TableMoveRowUp,
	TableMoveRowDown,
	TableMoveColumnLeft,
	TableMoveColumnRight,
	TableSortAscending,
	TableSortDescending,
	TableConvertDelimited,
	TableInsertTable
};

void clearIcon(std::uint32_t *pixels)
{
	for (int y = 0; y < 16; ++y)
		for (int x = 0; x < 16; ++x)
			pixels[y * 16 + x] = argb(0, 0, 0, 0);
}

void drawMdBadge(std::uint32_t *pixels, std::uint32_t color)
{
	drawIconVerticalLine(pixels, 1, 1, 5, color);
	drawIconVerticalLine(pixels, 5, 1, 5, color);
	setIconPixel(pixels, 2, 2, color);
	setIconPixel(pixels, 3, 3, color);
	setIconPixel(pixels, 4, 2, color);

	drawIconVerticalLine(pixels, 7, 1, 5, color);
	drawIconHorizontalLine(pixels, 7, 10, 1, color);
	drawIconHorizontalLine(pixels, 7, 10, 5, color);
	drawIconVerticalLine(pixels, 11, 2, 4, color);
}

void drawMiniTable(std::uint32_t *pixels, std::uint32_t grid, std::uint32_t muted)
{
	drawIconHorizontalLine(pixels, 1, 14, 8, grid);
	drawIconHorizontalLine(pixels, 1, 14, 11, muted);
	drawIconHorizontalLine(pixels, 1, 14, 14, grid);
	drawIconVerticalLine(pixels, 1, 8, 14, grid);
	drawIconVerticalLine(pixels, 7, 8, 14, muted);
	drawIconVerticalLine(pixels, 14, 8, 14, grid);
}

void drawAlignRows(std::uint32_t *pixels, std::uint32_t accent)
{
	drawIconHorizontalLine(pixels, 3, 12, 9, accent);
	drawIconHorizontalLine(pixels, 3, 12, 10, accent);
	drawIconHorizontalLine(pixels, 3, 12, 12, accent);
	drawIconHorizontalLine(pixels, 3, 12, 13, accent);
}

void drawFitWidthArrows(std::uint32_t *pixels, std::uint32_t accent)
{
	drawIconHorizontalLine(pixels, 4, 11, 4, accent);
	drawIconHorizontalLine(pixels, 4, 11, 5, accent);
	drawIconVerticalLine(pixels, 2, 3, 5, accent);
	drawIconVerticalLine(pixels, 13, 3, 5, accent);
	setIconPixel(pixels, 3, 4, accent);
	setIconPixel(pixels, 4, 3, accent);
	setIconPixel(pixels, 4, 5, accent);
	setIconPixel(pixels, 12, 4, accent);
	setIconPixel(pixels, 11, 3, accent);
	setIconPixel(pixels, 11, 5, accent);
}

void drawAutoCorner(std::uint32_t *pixels, std::uint32_t accent)
{
	drawIconHorizontalLine(pixels, 10, 13, 1, accent);
	drawIconVerticalLine(pixels, 13, 1, 4, accent);
	setIconPixel(pixels, 12, 5, accent);
	setIconPixel(pixels, 11, 4, accent);
	setIconPixel(pixels, 10, 4, accent);
	setIconPixel(pixels, 10, 5, accent);
}

void drawColumnResizeArrows(std::uint32_t *pixels, std::uint32_t accent, bool widen)
{
	drawIconHorizontalLine(pixels, 2, 6, 4, accent);
	drawIconHorizontalLine(pixels, 9, 13, 4, accent);
	if (widen)
	{
		setIconPixel(pixels, 3, 3, accent);
		setIconPixel(pixels, 3, 5, accent);
		setIconPixel(pixels, 12, 3, accent);
		setIconPixel(pixels, 12, 5, accent);
	}
	else
	{
		setIconPixel(pixels, 5, 3, accent);
		setIconPixel(pixels, 5, 5, accent);
		setIconPixel(pixels, 10, 3, accent);
		setIconPixel(pixels, 10, 5, accent);
	}
}

void drawIconPlus(std::uint32_t *pixels, int x, int y, std::uint32_t color)
{
	drawIconHorizontalLine(pixels, x - 2, x + 2, y, color);
	drawIconVerticalLine(pixels, x, y - 2, y + 2, color);
}

void drawIconMinus(std::uint32_t *pixels, int x, int y, std::uint32_t color)
{
	drawIconHorizontalLine(pixels, x - 2, x + 2, y, color);
}

void drawArrowRight(std::uint32_t *pixels, int x1, int x2, int y, std::uint32_t color)
{
	drawIconHorizontalLine(pixels, x1, x2, y, color);
	setIconPixel(pixels, x2 - 1, y - 1, color);
	setIconPixel(pixels, x2 - 2, y - 2, color);
	setIconPixel(pixels, x2 - 1, y + 1, color);
	setIconPixel(pixels, x2 - 2, y + 2, color);
}

void drawArrowLeft(std::uint32_t *pixels, int x1, int x2, int y, std::uint32_t color)
{
	drawIconHorizontalLine(pixels, x1, x2, y, color);
	setIconPixel(pixels, x1 + 1, y - 1, color);
	setIconPixel(pixels, x1 + 2, y - 2, color);
	setIconPixel(pixels, x1 + 1, y + 1, color);
	setIconPixel(pixels, x1 + 2, y + 2, color);
}

void drawArrowDown(std::uint32_t *pixels, int x, int y1, int y2, std::uint32_t color)
{
	drawIconVerticalLine(pixels, x, y1, y2, color);
	setIconPixel(pixels, x - 1, y2 - 1, color);
	setIconPixel(pixels, x - 2, y2 - 2, color);
	setIconPixel(pixels, x + 1, y2 - 1, color);
	setIconPixel(pixels, x + 2, y2 - 2, color);
}

void drawArrowUp(std::uint32_t *pixels, int x, int y1, int y2, std::uint32_t color)
{
	drawIconVerticalLine(pixels, x, y1, y2, color);
	setIconPixel(pixels, x - 1, y1 + 1, color);
	setIconPixel(pixels, x - 2, y1 + 2, color);
	setIconPixel(pixels, x + 1, y1 + 1, color);
	setIconPixel(pixels, x + 2, y1 + 2, color);
}

void drawHighlightedRow(std::uint32_t *pixels, std::uint32_t color)
{
	drawIconHorizontalLine(pixels, 2, 13, 11, color);
	drawIconHorizontalLine(pixels, 2, 13, 12, color);
}

void drawHighlightedColumn(std::uint32_t *pixels, std::uint32_t color)
{
	drawIconVerticalLine(pixels, 7, 9, 13, color);
	drawIconVerticalLine(pixels, 8, 9, 13, color);
}

void drawSortBars(std::uint32_t *pixels, std::uint32_t color, bool descending)
{
	const int widths[3] = { 4, 6, 8 };
	for (int row = 0; row < 3; ++row)
	{
		const int width = descending ? widths[2 - row] : widths[row];
		const int y = 3 + row * 3;
		drawIconHorizontalLine(pixels, 2, 2 + width, y, color);
		drawIconHorizontalLine(pixels, 2, 2 + width, y + 1, color);
	}
	if (descending)
		drawArrowDown(pixels, 13, 2, 11, color);
	else
		drawArrowUp(pixels, 13, 2, 11, color);
}

void drawDelimitedDots(std::uint32_t *pixels, std::uint32_t color)
{
	for (int y = 2; y <= 5; y += 3)
	{
		setIconPixel(pixels, 2, y, color);
		setIconPixel(pixels, 5, y, color);
		setIconPixel(pixels, 8, y, color);
	}
	drawArrowRight(pixels, 9, 13, 4, color);
}

void drawMarkdownToolbarIcon(std::uint32_t *pixels, bool darkMode, ToolbarIconKind kind)
{
	const std::uint32_t grid = darkMode ? argb(255, 248, 250, 252) : argb(255, 12, 18, 28);
	const std::uint32_t muted = darkMode ? argb(255, 190, 202, 216) : argb(255, 74, 85, 104);
	const std::uint32_t fitAccent = darkMode ? argb(255, 255, 82, 82) : argb(255, 232, 0, 32);
	const std::uint32_t alignAccent = darkMode ? argb(255, 64, 176, 255) : argb(255, 0, 88, 255);
	const std::uint32_t editAccent = darkMode ? argb(255, 74, 222, 128) : argb(255, 22, 163, 74);

	clearIcon(pixels);
	if (kind == ToolbarIconKind::TableFitWidth || kind == ToolbarIconKind::TableAutoFitWidth)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		drawFitWidthArrows(pixels, fitAccent);
		if (kind == ToolbarIconKind::TableAutoFitWidth)
			drawAutoCorner(pixels, alignAccent);
	}
	else if (kind == ToolbarIconKind::TableAlign || kind == ToolbarIconKind::TableAutoAlign)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		drawAlignRows(pixels, alignAccent);
		if (kind == ToolbarIconKind::TableAutoAlign)
			drawAutoCorner(pixels, fitAccent);
	}
	else if (kind == ToolbarIconKind::TableNextCell || kind == ToolbarIconKind::TablePreviousCell)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		if (kind == ToolbarIconKind::TableNextCell)
			drawArrowRight(pixels, 3, 12, 4, editAccent);
		else
			drawArrowLeft(pixels, 3, 12, 4, editAccent);
	}
	else if (kind == ToolbarIconKind::TableInsertRow || kind == ToolbarIconKind::TableDeleteRow)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		drawHighlightedRow(pixels, editAccent);
		if (kind == ToolbarIconKind::TableInsertRow)
			drawIconPlus(pixels, 12, 4, editAccent);
		else
			drawIconMinus(pixels, 12, 4, fitAccent);
	}
	else if (kind == ToolbarIconKind::TableInsertColumn || kind == ToolbarIconKind::TableDeleteColumn)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		drawHighlightedColumn(pixels, editAccent);
		if (kind == ToolbarIconKind::TableInsertColumn)
			drawIconPlus(pixels, 12, 4, editAccent);
		else
			drawIconMinus(pixels, 12, 4, fitAccent);
	}
	else if (kind == ToolbarIconKind::TableNarrowColumn || kind == ToolbarIconKind::TableWidenColumn)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		drawColumnResizeArrows(pixels, fitAccent, kind == ToolbarIconKind::TableWidenColumn);
	}
	else if (kind == ToolbarIconKind::TableMoveRowUp || kind == ToolbarIconKind::TableMoveRowDown)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		drawHighlightedRow(pixels, muted);
		if (kind == ToolbarIconKind::TableMoveRowUp)
			drawArrowUp(pixels, 12, 2, 6, editAccent);
		else
			drawArrowDown(pixels, 12, 2, 6, editAccent);
	}
	else if (kind == ToolbarIconKind::TableMoveColumnLeft || kind == ToolbarIconKind::TableMoveColumnRight)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		drawHighlightedColumn(pixels, muted);
		if (kind == ToolbarIconKind::TableMoveColumnLeft)
			drawArrowLeft(pixels, 3, 12, 4, editAccent);
		else
			drawArrowRight(pixels, 3, 12, 4, editAccent);
	}
	else if (kind == ToolbarIconKind::TableSortAscending || kind == ToolbarIconKind::TableSortDescending)
	{
		drawSortBars(pixels, alignAccent, kind == ToolbarIconKind::TableSortDescending);
	}
	else if (kind == ToolbarIconKind::TableConvertDelimited)
	{
		drawDelimitedDots(pixels, alignAccent);
		drawMiniTable(pixels, grid, muted);
	}
	else if (kind == ToolbarIconKind::TableInsertTable)
	{
		drawMdBadge(pixels, grid);
		drawMiniTable(pixels, grid, muted);
		drawIconPlus(pixels, 12, 4, editAccent);
	}
}

// NPLX: the 16x16 drawing as a PNG file (upstream: a DIB section and icons)
std::string createToolbarImage(ToolbarIconKind kind, bool darkMode, std::size_t commandIndex)
{
	QImage image(16, 16, QImage::Format_ARGB32);
	drawMarkdownToolbarIcon(reinterpret_cast<std::uint32_t *>(image.bits()), darkMode, kind);
	const QString dir = QString::fromStdString(nplx::host().pluginsConfigDir()) + QStringLiteral("/MarkdownTableEditor");
	QDir().mkpath(dir);
	const QString path = dir + QStringLiteral("/toolbar-%1%2.png").arg(commandIndex).arg(darkMode ? QStringLiteral("-dark") : QString());
	if (!image.scaled(32, 32, Qt::IgnoreAspectRatio, Qt::FastTransformation).save(path, "PNG"))
		return std::string();
	return path.toStdString();
}






ToolbarIconKind toolbarIconKindForCommand(std::size_t commandIndex)
{
	switch (commandIndex)
	{
	case alignCommandIndex: return ToolbarIconKind::TableAlign;
	case autoAlignTableCommandIndex: return ToolbarIconKind::TableAutoAlign;
	case wrapLongCellsCommandIndex: return ToolbarIconKind::TableFitWidth;
	case autoFitTableCommandIndex: return ToolbarIconKind::TableAutoFitWidth;
	case nextCellCommandIndex: return ToolbarIconKind::TableNextCell;
	case previousCellCommandIndex: return ToolbarIconKind::TablePreviousCell;
	case insertRowCommandIndex: return ToolbarIconKind::TableInsertRow;
	case deleteRowCommandIndex: return ToolbarIconKind::TableDeleteRow;
	case insertColumnCommandIndex: return ToolbarIconKind::TableInsertColumn;
	case deleteColumnCommandIndex: return ToolbarIconKind::TableDeleteColumn;
	case narrowColumnCommandIndex: return ToolbarIconKind::TableNarrowColumn;
	case widenColumnCommandIndex: return ToolbarIconKind::TableWidenColumn;
	case moveRowUpCommandIndex: return ToolbarIconKind::TableMoveRowUp;
	case moveRowDownCommandIndex: return ToolbarIconKind::TableMoveRowDown;
	case moveColumnLeftCommandIndex: return ToolbarIconKind::TableMoveColumnLeft;
	case moveColumnRightCommandIndex: return ToolbarIconKind::TableMoveColumnRight;
	case sortRowsAscendingCommandIndex: return ToolbarIconKind::TableSortAscending;
	case sortRowsDescendingCommandIndex: return ToolbarIconKind::TableSortDescending;
	case convertCsvTsvCommandIndex: return ToolbarIconKind::TableConvertDelimited;
	case insertTableCommandIndex: return ToolbarIconKind::TableInsertTable;
	default: return ToolbarIconKind::TableAlign;
	}
}

bool commandHasExplicitToolbarIconKind(std::size_t commandIndex)
{
	switch (commandIndex)
	{
	case alignCommandIndex:
	case autoAlignTableCommandIndex:
	case wrapLongCellsCommandIndex:
	case autoFitTableCommandIndex:
	case nextCellCommandIndex:
	case previousCellCommandIndex:
	case insertRowCommandIndex:
	case deleteRowCommandIndex:
	case insertColumnCommandIndex:
	case deleteColumnCommandIndex:
	case narrowColumnCommandIndex:
	case widenColumnCommandIndex:
	case moveRowUpCommandIndex:
	case moveRowDownCommandIndex:
	case moveColumnLeftCommandIndex:
	case moveColumnRightCommandIndex:
	case sortRowsAscendingCommandIndex:
	case sortRowsDescendingCommandIndex:
	case convertCsvTsvCommandIndex:
	case insertTableCommandIndex:
		return true;
	default:
		return false;
	}
}

// Кнопку на панели инструментов получают только четыре основные команды. Остальные
// шестнадцать остаются в меню плагина и на своих горячих клавишах: панель Notepad++ общая
// для всех плагинов, и двадцать кнопок вытесняли с неё всё прочее (issue #11).
bool commandHasToolbarButton(std::size_t commandIndex)
{
	switch (commandIndex)
	{
	case alignCommandIndex:
	case autoAlignTableCommandIndex:
	case wrapLongCellsCommandIndex:
	case autoFitTableCommandIndex:
		return true;
	default:
		return false;
	}
}

bool ensureCommandToolbarIconHandles(std::size_t commandIndex)
{
	if (commandIndex >= static_cast<std::size_t>(nbFunc))
		return false;
	if (!commandHasExplicitToolbarIconKind(commandIndex))
		return false;

	std::string &image = g_runtime.toolbarImages[commandIndex];
	std::string &dark = g_runtime.toolbarDarkImages[commandIndex];
	if (image.empty())
		image = createToolbarImage(toolbarIconKindForCommand(commandIndex), false, commandIndex);
	if (dark.empty())
		dark = createToolbarImage(toolbarIconKindForCommand(commandIndex), true, commandIndex);
	return !image.empty() && !dark.empty();
}

void destroyCommandToolbarIconHandles(std::size_t commandIndex)
{
	if (commandIndex >= static_cast<std::size_t>(nbFunc))
		return;
	g_runtime.toolbarImages[commandIndex].clear();
	g_runtime.toolbarDarkImages[commandIndex].clear();
}

void destroyAllToolbarIconHandles()
{
	for (std::size_t commandIndex = 0; commandIndex < static_cast<std::size_t>(nbFunc); ++commandIndex)
		destroyCommandToolbarIconHandles(commandIndex);
}















// NPLX: the toolbar button is the menu item's QAction, checked by NPPM_SETMENUITEMCHECK
void setToolbarCheckState(std::size_t, bool)
{
}



void setCommandEnabledState(std::size_t commandIndex, bool enabled)
{
	if (QAction *action = commandAction(commandIndex))
		action->setEnabled(enabled);
}

void setAutoFitTableToolbarCheckState()
{
	setToolbarCheckState(autoFitTableCommandIndex, g_runtime.autoFormat.autoFitEnabled());
}

void setAutoAlignTableToolbarCheckState()
{
	setToolbarCheckState(autoAlignTableCommandIndex, g_runtime.autoFormat.autoAlignEnabled());
}

[[maybe_unused]] bool shouldApplyAutoFitAfterAction(MarkdownTable::Action action)
{
	(void)action;
	return false;
}

MarkdownTable::Action coreActionForPluginAction(MarkdownTable::Action action)
{
	return action == MarkdownTable::Action::WrapLongCells
		? MarkdownTable::Action::Align
		: action;
}

bool shouldFitToWindowAfterAction(MarkdownTable::Action action)
{
	return action == MarkdownTable::Action::WrapLongCells;
}

bool fitTableToWindowCommandEnabled()
{
	return !g_runtime.autoFormat.autoFitEnabled();
}

bool alignTableCommandEnabled()
{
	return !g_runtime.autoFormat.autoAlignEnabled();
}

bool autoAlignTableToggleEnabled()
{
	return !g_runtime.autoFormat.autoFitEnabled();
}




bool scintillaModificationShouldRunAutoTableFormat(int modificationType)
{
	return (modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT | SC_PERFORMED_UNDO | SC_PERFORMED_REDO)) != 0;
}







bool shouldTryQueuedInitialAutoTableFormatForNotification(UINT notificationCode)
{
	return notificationCode != NPPN_FILEOPENED;
}

bool shouldDeferInitialAutoTableFormatForDocumentLength(LRESULT textLength)
{
	return textLength <= 0;
}

// Automatic work runs on the editor thread. Bound it before reading text;
// explicit table commands remain available regardless of document size.
const LRESULT automaticDocumentByteLimit = 1024 * 1024;
const LRESULT automaticDocumentLineLimit = 10000;
const std::size_t automaticDocumentOutputByteLimit = 1024 * 1024;
const Sci_Position automaticTableByteLimit = 128 * 1024;
const std::size_t automaticTableLineLimit = 500;
const std::size_t automaticTableColumnLimit = 64;
const std::size_t automaticTableCellLimit = 8192;
const std::size_t automaticTableOutputByteLimit = 256 * 1024;

int availableTextPixelWidth(HWND scintilla)
{
	if (!scintilla)
		return 0;

	// the client area: the view without its scroll bars
	auto *widget = static_cast<QWidget *>(scintilla);
	auto *area = qobject_cast<QAbstractScrollArea *>(widget);
	const int clientWidth = area ? area->viewport()->width() : widget->width();

	int textLeft = 0;
	const LRESULT currentPos = ::SendMessage(scintilla, SCI_GETCURRENTPOS, 0, 0);
	const LRESULT currentLine = ::SendMessage(scintilla, SCI_LINEFROMPOSITION, static_cast<WPARAM>(currentPos), 0);
	if (currentLine >= 0)
	{
		const LRESULT lineStart = ::SendMessage(scintilla, SCI_POSITIONFROMLINE, static_cast<WPARAM>(currentLine), 0);
		const LRESULT lineStartX = ::SendMessage(scintilla, SCI_POINTXFROMPOSITION, 0, static_cast<LPARAM>(lineStart));
		if (lineStartX > 0 && lineStartX < clientWidth)
			textLeft = static_cast<int>(lineStartX);
	}

	const int safeMargin = 10;
	const int availableWidth = clientWidth - textLeft - safeMargin;
	return availableWidth > 0 ? availableWidth : 0;
}

std::size_t availableDisplayColumns(HWND scintilla)
{
	const int availableWidth = availableTextPixelWidth(scintilla);
	if (availableWidth <= 0)
		return 120;

	const std::string sample(120, '0');
	const LRESULT sampleWidth = ::SendMessage(scintilla, SCI_TEXTWIDTH, 0, reinterpret_cast<LPARAM>(sample.c_str()));
	if (sampleWidth <= 0)
		return 120;

	const std::size_t columns = static_cast<std::size_t>((static_cast<long long>(availableWidth) * static_cast<long long>(sample.size())) / sampleWidth);
	return (std::max)(columns, static_cast<std::size_t>(1));
}

bool tableFitsAvailableWidth(HWND scintilla, const std::vector<std::string> &lines)
{
	const int availableWidth = availableTextPixelWidth(scintilla);
	if (availableWidth <= 0)
		return true;

	for (std::size_t i = 0; i < lines.size(); ++i)
	{
		const LRESULT width = ::SendMessage(scintilla, SCI_TEXTWIDTH, 0, reinterpret_cast<LPARAM>(lines[i].c_str()));
		if (width > availableWidth)
			return false;
	}
	return true;
}

int coreIndex(std::size_t value);
bool runTableAction(MarkdownTable::Action action, bool quiet, CaretPlacement caretPlacement = CaretPlacement::ActionTarget);
bool runAutoTableFormatForDocument(MarkdownTable::Action action);

MarkdownTable::EditResult applyWrappedToWidthUntilStable(const std::vector<std::string> &lines, int row, int column, std::size_t maxTableWidth)
{
	MarkdownTable::EditResult current = MarkdownTable::applyWrappedToWidth(lines, row, column, maxTableWidth);
	if (!current.ok)
		return current;

	for (std::size_t pass = 1; pass < wrapStabilizationPassLimit; ++pass)
	{
		MarkdownTable::EditResult next = MarkdownTable::applyWrappedToWidth(
			current.lines,
			coreIndex(current.targetRow),
			coreIndex(current.targetColumn),
			maxTableWidth);
		if (!next.ok)
			break;

		const bool stable = next.lines == current.lines;
		current = next;
		if (stable)
			break;
	}

	return current;
}

MarkdownTable::EditResult applyWrappedToVisibleWidth(HWND scintilla, const MarkdownTable::EditResult &edit)
{
	std::size_t columns = availableDisplayColumns(scintilla);
	MarkdownTable::EditResult best;
	for (std::size_t attempt = 0; attempt < 32; ++attempt)
	{
		MarkdownTable::EditResult wrapped = applyWrappedToWidthUntilStable(
			edit.lines,
			coreIndex(edit.targetRow),
			coreIndex(edit.targetColumn),
			columns);
		if (!wrapped.ok)
			break;

		best = wrapped;
		if (tableFitsAvailableWidth(scintilla, best.lines) || columns <= 1)
			break;

		const std::size_t step = (std::max)(static_cast<std::size_t>(1), columns / 8);
		columns = columns > step ? columns - step : 1;
	}
	return best.ok ? best : edit;
}

int coreIndex(std::size_t value)
{
	const std::size_t maxInt = static_cast<std::size_t>((std::numeric_limits<int>::max)());
	return value > maxInt ? (std::numeric_limits<int>::max)() : static_cast<int>(value);
}

void rememberCurrentFitToWindowWidth()
{
	HWND scintilla = currentScintilla();
	if (scintilla)
		g_runtime.autoFormat.rememberWidth(editorView(scintilla), currentBufferId(), availableDisplayColumns(scintilla));
}

bool fitCurrentTableToWindow(bool quiet = true, CaretPlacement caretPlacement = CaretPlacement::ActionTarget)
{
	AutoFormatOperation operation(g_runtime.autoFormat, FormatMode::Fit);
	return operation && runTableAction(MarkdownTable::Action::WrapLongCells, quiet, caretPlacement);
}

bool autoAlignCurrentTable(bool quiet = true, CaretPlacement caretPlacement = CaretPlacement::ActionTarget)
{
	AutoFormatOperation operation(g_runtime.autoFormat, FormatMode::Align);
	return operation && runTableAction(MarkdownTable::Action::Align, quiet, caretPlacement);
}

bool executeDocumentAutoFormat(FormatMode mode)
{
	AutoFormatOperation operation(g_runtime.autoFormat, mode);
	if (!operation)
		return false;
	const bool changed = runAutoTableFormatForDocument(mode == FormatMode::Fit ? MarkdownTable::Action::WrapLongCells : MarkdownTable::Action::Align);
	if (mode == FormatMode::Fit)
		rememberCurrentFitToWindowWidth();
	return changed;
}

bool autoFormatCurrentDocumentAfterGlobalEdit()
{
	HWND scintilla = currentScintilla();
	const FormatMode mode = g_runtime.autoFormat.onGlobalModified(editorView(scintilla), currentBufferId(), scintilla != NULL, selectionEmpty(scintilla));
	return executeDocumentAutoFormat(mode);
}

void fitToWindowAfterResize(HWND resizedScintilla)
{
	HWND scintilla = currentScintilla();
	const bool active = scintilla && scintilla == resizedScintilla;
	const FormatMode mode = g_runtime.autoFormat.takeResize(editorView(resizedScintilla), currentBufferId(), active,
		active ? availableDisplayColumns(scintilla) : 0, active && selectionEmpty(scintilla));
	if (mode == FormatMode::Fit)
		fitCurrentTableToWindow(true, CaretPlacement::PreserveCellOffset);
}

bool selectionEmpty(HWND scintilla)
{
	if (!scintilla)
		return false;

	const LRESULT start = ::SendMessage(scintilla, SCI_GETSELECTIONSTART, 0, 0);
	const LRESULT end = ::SendMessage(scintilla, SCI_GETSELECTIONEND, 0, 0);
	return start == end;
}

QTimer *resizeTimer(HWND scintilla);

void scheduleFitToWindowAfterResize(HWND resizedScintilla)
{
	if (!resizedScintilla || resizedScintilla != currentScintilla())
		return;
	const EditorView view = editorView(resizedScintilla);
	if (!g_runtime.autoFormat.scheduleResize(view, currentBufferId()))
		return;
	if (QTimer *timer = resizeTimer(resizedScintilla))
		timer->start(static_cast<int>(fitToWindowResizeDelayMs));
	else
		g_runtime.autoFormat.cancelResize(view);
}



void runAutoTableFormatAfterUpdate(HWND updatedScintilla, bool contentUpdated)
{
	HWND scintilla = currentScintilla();
	const bool active = scintilla && scintilla == updatedScintilla;
	const FormatMode mode = g_runtime.autoFormat.onContentUpdate(editorView(updatedScintilla), currentBufferId(), active,
		contentUpdated, active && selectionEmpty(scintilla));
	if (mode == FormatMode::Fit)
		fitCurrentTableToWindow(true, CaretPlacement::PreserveCellOffset);
	else if (mode == FormatMode::Align)
		autoAlignCurrentTable(true, CaretPlacement::PreserveCellOffset);
}

uptr_t currentBufferId()
{
	if (!nppData._nppHandle)
		return 0;
	return static_cast<uptr_t>(::SendMessage(nppData._nppHandle, NPPM_GETCURRENTBUFFERID, 0, 0));
}

void runInitialAutoTableFormatForBuffer(const SCNotification *notification)
{
	const uptr_t activeBuffer = currentBufferId();
	const uptr_t buffer = notification && notification->nmhdr.idFrom ? notification->nmhdr.idFrom : activeBuffer;
	if (notification && (notification->nmhdr.code == NPPN_FILEOPENED || notification->nmhdr.code == NPPN_BUFFERACTIVATED))
		g_runtime.autoFormat.queueInitial(buffer);
	if (notification && !shouldTryQueuedInitialAutoTableFormatForNotification(notification->nmhdr.code))
		return;
	HWND scintilla = currentScintilla();
	const bool active = scintilla && activeBuffer == buffer;
	const bool hasText = active && !shouldDeferInitialAutoTableFormatForDocumentLength(::SendMessage(scintilla, SCI_GETLENGTH, 0, 0));
	const FormatMode mode = g_runtime.autoFormat.takeInitial(editorView(scintilla), buffer, active, hasText, active && selectionEmpty(scintilla));
	executeDocumentAutoFormat(mode);
}

void runPendingInitialAutoTableFormatForCurrentBuffer()
{
	if (g_runtime.autoFormat.initialPending(currentBufferId()))
		runInitialAutoTableFormatForBuffer(NULL);
}

void runInitialAutoTableFormatForCurrentBuffer()
{
	g_runtime.autoFormat.queueInitial(currentBufferId());
	runInitialAutoTableFormatForBuffer(NULL);
}

void handleScintillaUpdateUiInternal(const SCNotification *notification)
{
	if (!notification)
		return;

	const bool contentUpdated = (notification->updated & SC_UPDATE_CONTENT) != 0;
	if (contentUpdated && currentScintilla() == reinterpret_cast<HWND>(notification->nmhdr.hwndFrom))
		runPendingInitialAutoTableFormatForCurrentBuffer();
	runAutoTableFormatAfterUpdate(reinterpret_cast<HWND>(notification->nmhdr.hwndFrom), contentUpdated);
	checkWordWrapAutoFitWarningInternal();
}

void handleScintillaModifiedInternal(const SCNotification *notification)
{
	if (!notification || !scintillaModificationShouldRunAutoTableFormat(notification->modificationType))
		return;

	runAutoTableFormatAfterUpdate(reinterpret_cast<HWND>(notification->nmhdr.hwndFrom), true);
}

void handleScintillaZoomInternal(const SCNotification *notification)
{
	HWND scintilla = currentScintilla();
	const bool activeEditor = notification && scintilla && scintilla == reinterpret_cast<HWND>(notification->nmhdr.hwndFrom);
	if (!shouldScheduleFitToWindowAfterZoom(g_runtime.autoFormat.autoFitEnabled(), g_runtime.autoFormat.fitInProgress(), activeEditor))
		return;
	if (!selectionEmpty(scintilla))
		return;

	scheduleFitToWindowAfterResize(scintilla);
}

void handleGlobalModifiedInternal()
{
	autoFormatCurrentDocumentAfterGlobalEdit();
}

void cancelFitToWindowResizeTimer(HWND scintilla)
{
	if (scintilla)
	{
		if (QTimer *timer = resizeTimer(scintilla))
			timer->stop();
		g_runtime.autoFormat.cancelResize(editorView(scintilla));
	}
}

void cancelFitToWindowResizeTimers()
{
	cancelFitToWindowResizeTimer(nppData._scintillaMainHandle);
	cancelFitToWindowResizeTimer(nppData._scintillaSecondHandle);
}

// NPLX: upstream subclasses the editors and the main window (WM_SIZE, WM_WINDOWPOSCHANGED, WM_EXITSIZEMOVE,
// WM_DPICHANGED, WM_TIMER and WM_KEYDOWN Enter); here an event filter on the two editors does the same.
QTimer *resizeTimer(HWND scintilla)
{
	static QTimer *timers[2] = {};
	if (!scintilla || !mainWindow())
		return nullptr;
	const std::size_t index = static_cast<std::size_t>(editorView(scintilla));
	if (!timers[index])
	{
		timers[index] = new QTimer(mainWindow());
		timers[index]->setSingleShot(true);
		QObject::connect(timers[index], &QTimer::timeout, [scintilla] { fitToWindowAfterResize(scintilla); });
	}
	return timers[index];
}

class ResizeHooks : public QObject
{
public:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		HWND hwnd = static_cast<HWND>(static_cast<QWidget *>(watched));
		if (inKey_)
			return false;
		if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Return)
		{
			std::size_t preservedEnterColumn = 0;
			if (captureEnterColumnToPreserve(hwnd, nplxKeyDown, VK_RETURN, preservedEnterColumn))
			{
				// the editor handles the key first, then the column is restored (upstream: around DefSubclassProc)
				inKey_ = true;
				QApplication::sendEvent(watched, event);
				inKey_ = false;
				restoreEnterColumn(hwnd, preservedEnterColumn);
				return true;
			}
		}
		if (event->type() == QEvent::Resize)
			scheduleFitToWindowAfterResize(hwnd);
		return false;
	}

private:
	bool inKey_ = false;
};

ResizeHooks *g_resizeHooks = nullptr;

std::string getRangeText(HWND scintilla, Sci_Position start, Sci_Position end)
{
	if (end <= start)
		return std::string();

	const std::size_t length = static_cast<std::size_t>(end - start);
	std::vector<char> buffer(length + 1, '\0');
	Sci_TextRangeFull range;
	range.chrg.cpMin = start;
	range.chrg.cpMax = end;
	range.lpstrText = &buffer[0];
	LRESULT copied = ::SendMessage(scintilla, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
	if (copied <= 0)
		return std::string();
	return std::string(&buffer[0], static_cast<std::size_t>(copied));
}

Sci_Position lineStartPosition(HWND scintilla, std::size_t line)
{
	const LRESULT position = ::SendMessage(scintilla, SCI_POSITIONFROMLINE, static_cast<WPARAM>(line), 0);
	return position < 0 ? 0 : static_cast<Sci_Position>(position);
}

Sci_Position lineEndPosition(HWND scintilla, std::size_t line)
{
	const LRESULT position = ::SendMessage(scintilla, SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line), 0);
	return position < 0 ? lineStartPosition(scintilla, line) : static_cast<Sci_Position>(position);
}

std::string getLineText(HWND scintilla, std::size_t line)
{
	return getRangeText(scintilla, lineStartPosition(scintilla, line), lineEndPosition(scintilla, line));
}

bool shouldPreserveEnterColumn(bool activeEditor, bool emptySelection, bool tableLine, UINT message, WPARAM key)
{
	return activeEditor && emptySelection && tableLine && message == nplxKeyDown && key == VK_RETURN;
}

bool captureEnterColumnToPreserve(HWND hwnd, UINT message, WPARAM key, std::size_t &column)
{
	if (message != nplxKeyDown || key != VK_RETURN)
		return false;
	if (!hwnd || hwnd != currentScintilla() || !selectionEmpty(hwnd))
		return false;

	const LRESULT currentPos = ::SendMessage(hwnd, SCI_GETCURRENTPOS, 0, 0);
	if (currentPos < 0)
		return false;

	const LRESULT line = ::SendMessage(hwnd, SCI_LINEFROMPOSITION, static_cast<WPARAM>(currentPos), 0);
	if (line < 0)
		return false;
	if (lineEndPosition(hwnd, static_cast<std::size_t>(line)) - lineStartPosition(hwnd, static_cast<std::size_t>(line)) > automaticTableByteLimit)
		return false;

	const bool tableLine = MarkdownTable::isPotentialTableLine(getLineText(hwnd, static_cast<std::size_t>(line)));
	if (!shouldPreserveEnterColumn(true, true, tableLine, message, key))
		return false;

	const LRESULT currentColumn = ::SendMessage(hwnd, SCI_GETCOLUMN, static_cast<WPARAM>(currentPos), 0);
	if (currentColumn < 0)
		return false;

	column = static_cast<std::size_t>(currentColumn);
	return true;
}

void restoreEnterColumn(HWND hwnd, std::size_t column)
{
	if (!hwnd)
		return;

	const LRESULT currentPos = ::SendMessage(hwnd, SCI_GETCURRENTPOS, 0, 0);
	if (currentPos < 0)
		return;

	const LRESULT line = ::SendMessage(hwnd, SCI_LINEFROMPOSITION, static_cast<WPARAM>(currentPos), 0);
	if (line < 0)
		return;

	const LRESULT target = ::SendMessage(hwnd, SCI_FINDCOLUMN, static_cast<WPARAM>(line), static_cast<LPARAM>(column));
	if (target >= 0 && target != currentPos)
		::SendMessage(hwnd, SCI_GOTOPOS, static_cast<WPARAM>(target), 0);
}

std::string getSelectedText(HWND scintilla)
{
	const LRESULT lengthResult = ::SendMessage(scintilla, SCI_GETSELTEXT, 0, 0);
	if (lengthResult <= 0)
		return std::string();

	const std::size_t length = static_cast<std::size_t>(lengthResult);
	std::vector<char> buffer(length + 1, '\0');
	::SendMessage(scintilla, SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(&buffer[0]));
	return std::string(&buffer[0]);
}

std::string currentEol(HWND scintilla)
{
	const LRESULT mode = ::SendMessage(scintilla, SCI_GETEOLMODE, 0, 0);
	if (mode == SC_EOL_LF)
		return "\n";
	if (mode == SC_EOL_CR)
		return "\r";
	return "\r\n";
}

std::string chooseEol(const std::string &text, const std::string &fallback)
{
	if (text.find("\r\n") != std::string::npos)
		return "\r\n";
	if (text.find('\r') != std::string::npos)
		return "\r";
	if (text.find('\n') != std::string::npos)
		return "\n";
	return fallback;
}

class ScintillaUndoAction
{
public:
	explicit ScintillaUndoAction(HWND scintilla) : scintilla_(scintilla)
	{
		if (scintilla_)
			::SendMessage(scintilla_, SCI_BEGINUNDOACTION, 0, 0);
	}

	~ScintillaUndoAction()
	{
		if (scintilla_)
			::SendMessage(scintilla_, SCI_ENDUNDOACTION, 0, 0);
	}

	ScintillaUndoAction(const ScintillaUndoAction &) = delete;
	ScintillaUndoAction &operator=(const ScintillaUndoAction &) = delete;

private:
	HWND scintilla_;
};

std::string separatorAfterLine(HWND scintilla, std::size_t line, std::size_t lineCount)
{
	if (line + 1 >= lineCount)
		return std::string();

	const Sci_Position end = lineEndPosition(scintilla, line);
	const Sci_Position nextStart = lineStartPosition(scintilla, line + 1);
	return getRangeText(scintilla, end, nextStart);
}

std::string chooseEol(HWND scintilla, std::size_t first, std::size_t last, std::size_t lineCount)
{
	for (std::size_t i = first; i <= last && i < lineCount; ++i)
	{
		const std::string separator = separatorAfterLine(scintilla, i, lineCount);
		if (!separator.empty())
			return separator;
	}
	return currentEol(scintilla);
}

std::string joinLines(const std::vector<std::string> &lines, const std::string &eol)
{
	std::string result;
	for (std::size_t i = 0; i < lines.size(); ++i)
	{
		if (i != 0)
			result += eol;
		result += lines[i];
	}
	return result;
}

std::vector<std::string> readDocumentLines(HWND scintilla, std::size_t lineCount)
{
	std::vector<std::string> lines;
	lines.reserve(lineCount);
	for (std::size_t i = 0; i < lineCount; ++i)
		lines.push_back(getLineText(scintilla, i));
	return lines;
}

std::vector<DocumentTableRange> findDocumentTableRanges(const std::vector<std::string> &lines)
{
	std::vector<DocumentTableRange> ranges;
	const std::vector<MarkdownTable::TableRange> coreRanges = MarkdownTable::findTableRanges(lines);
	for (std::size_t i = 0; i < coreRanges.size(); ++i)
	{
		DocumentTableRange range;
		range.firstLine = coreRanges[i].firstRow;
		range.lastLine = coreRanges[i].lastRow;
		ranges.push_back(range);
	}
	return ranges;
}

bool automaticTableWorkAllowed(const std::vector<std::string> &lines)
{
	if (lines.empty())
		return false;
	std::size_t estimatedColumns = 1;
	std::size_t maximumLineBytes = 0;
	for (std::size_t i = 0; i < lines.size(); ++i)
	{
		// Counting every pipe intentionally overestimates escaped/outer delimiters.
		estimatedColumns = (std::max)(estimatedColumns, 1 + static_cast<std::size_t>(std::count(lines[i].begin(), lines[i].end(), '|')));
		maximumLineBytes = (std::max)(maximumLineBytes, lines[i].size());
	}
	if (estimatedColumns > automaticTableColumnLimit || lines.size() > automaticTableCellLimit / estimatedColumns)
		return false;
	// Each cell is no wider than its source line; allow delimiters, padding and EOL.
	return maximumLineBytes + 4 <= automaticTableOutputByteLimit / (estimatedColumns * lines.size());
}

bool collectDocumentTableReplacement(HWND scintilla, const std::vector<std::string> &documentLines, std::size_t lineCount, MarkdownTable::Action action, const DocumentTableRange &range, DocumentTableReplacement &replacement)
{
	if (range.firstLine >= documentLines.size() || range.lastLine >= documentLines.size() || range.firstLine > range.lastLine)
		return false;

	std::vector<std::string> tableLines;
	for (std::size_t i = range.firstLine; i <= range.lastLine; ++i)
		tableLines.push_back(documentLines[i]);
	if (!automaticTableWorkAllowed(tableLines))
		return false;

	MarkdownTable::EditResult edit = MarkdownTable::apply(tableLines, 0, 0, coreActionForPluginAction(action));
	if (!edit.ok)
		return false;
	if (shouldFitToWindowAfterAction(action))
		edit = applyWrappedToVisibleWidth(scintilla, edit);
	if (!edit.ok)
		return false;

	const std::string eol = chooseEol(scintilla, range.firstLine, range.lastLine, lineCount);
	const std::string source = joinLines(tableLines, eol);
	const std::string target = joinLines(edit.lines, eol);
	if (source == target)
		return false;

	replacement.firstLine = range.firstLine;
	replacement.lastLine = range.lastLine;
	replacement.text = target;
	return true;
}

bool runAutoTableFormatForDocument(MarkdownTable::Action action)
{
	HWND scintilla = currentScintilla();
	if (!scintilla || ::SendMessage(scintilla, SCI_GETREADONLY, 0, 0))
		return false;
	const LRESULT textLength = ::SendMessage(scintilla, SCI_GETLENGTH, 0, 0);
	if (textLength <= 0 || textLength > automaticDocumentByteLimit)
		return false;

	const LRESULT lineCountResult = ::SendMessage(scintilla, SCI_GETLINECOUNT, 0, 0);
	if (lineCountResult <= 0 || lineCountResult > automaticDocumentLineLimit)
		return false;
	const std::size_t lineCount = static_cast<std::size_t>(lineCountResult);
	const std::vector<std::string> documentLines = readDocumentLines(scintilla, lineCount);
	const std::vector<DocumentTableRange> ranges = findDocumentTableRanges(documentLines);
	if (ranges.empty())
		return false;

	std::vector<DocumentTableReplacement> replacements;
	std::size_t replacementBytes = 0;
	for (std::size_t i = 0; i < ranges.size(); ++i)
	{
		if (ranges[i].lastLine - ranges[i].firstLine + 1 > automaticTableLineLimit ||
			lineEndPosition(scintilla, ranges[i].lastLine) - lineStartPosition(scintilla, ranges[i].firstLine) > automaticTableByteLimit)
			continue;
		DocumentTableReplacement replacement;
		if (collectDocumentTableReplacement(scintilla, documentLines, lineCount, action, ranges[i], replacement))
		{
			if (replacement.text.size() > automaticDocumentOutputByteLimit - replacementBytes)
				return false;
			replacementBytes += replacement.text.size();
			replacements.push_back(replacement);
		}
	}
	if (replacements.empty())
		return false;

	const LRESULT currentPosResult = ::SendMessage(scintilla, SCI_GETCURRENTPOS, 0, 0);
	ScintillaUndoAction undo(scintilla);
	PluginEditGuard pluginEdit;
	for (std::size_t i = replacements.size(); i > 0; --i)
	{
		const DocumentTableReplacement &replacement = replacements[i - 1];
		const Sci_Position replaceStart = lineStartPosition(scintilla, replacement.firstLine);
		const Sci_Position replaceEnd = lineEndPosition(scintilla, replacement.lastLine);
		::SendMessage(scintilla, SCI_SETTARGETRANGE, static_cast<WPARAM>(replaceStart), static_cast<LPARAM>(replaceEnd));
		::SendMessage(scintilla, SCI_REPLACETARGET, static_cast<WPARAM>(replacement.text.size()), reinterpret_cast<LPARAM>(replacement.text.c_str()));
	}

	if (currentPosResult >= 0)
	{
		const LRESULT lengthResult = ::SendMessage(scintilla, SCI_GETLENGTH, 0, 0);
		const Sci_Position targetPosition = static_cast<Sci_Position>((std::min)(currentPosResult, (std::max)(static_cast<LRESULT>(0), lengthResult)));
		::SendMessage(scintilla, SCI_GOTOPOS, static_cast<WPARAM>(targetPosition), 0);
	}
	return true;
}

std::size_t offsetForLineColumn(const std::vector<std::string> &lines, const std::string &eol, std::size_t row, std::size_t columnOffset)
{
	std::size_t offset = 0;
	for (std::size_t i = 0; i < row && i < lines.size(); ++i)
		offset += lines[i].size() + eol.size();
	return offset + columnOffset;
}

bool markdownSpace(char ch)
{
	return ch == ' ' || ch == '\t';
}

bool escapedAt(const std::string &line, std::size_t index)
{
	std::size_t backslashes = 0;
	while (index > 0 && line[index - 1] == '\\')
	{
		++backslashes;
		--index;
	}
	return (backslashes % 2) == 1;
}

std::string trimMarkdownSpaces(const std::string &text)
{
	std::size_t first = 0;
	while (first < text.size() && markdownSpace(text[first]))
		++first;

	std::size_t last = text.size();
	while (last > first && markdownSpace(text[last - 1]))
		--last;

	return text.substr(first, last - first);
}

std::string trimLeadingMarkdownSpaces(const std::string &text)
{
	std::size_t first = 0;
	while (first < text.size() && markdownSpace(text[first]))
		++first;
	return text.substr(first);
}

std::string withoutMarkdownSpaces(const std::string &text)
{
	std::string compact;
	compact.reserve(text.size());
	for (std::size_t i = 0; i < text.size(); ++i)
	{
		if (!markdownSpace(text[i]))
			compact.push_back(text[i]);
	}
	return compact;
}

std::size_t trailingMarkdownSpaceCount(const std::string &text)
{
	std::size_t count = 0;
	for (std::size_t i = text.size(); i > 0 && markdownSpace(text[i - 1]); --i)
		++count;
	return count;
}

std::string withoutTrailingMarkdownSpaces(const std::string &text)
{
	const std::size_t trailing = trailingMarkdownSpaceCount(text);
	return trailing == 0 ? text : text.substr(0, text.size() - trailing);
}

std::size_t nextUtf8ByteOffset(const std::string &text, std::size_t offset)
{
	if (offset >= text.size())
		return text.size();

	const unsigned char ch = static_cast<unsigned char>(text[offset]);
	std::size_t width = 1;
	if ((ch & 0x80) == 0)
		width = 1;
	else if ((ch & 0xE0) == 0xC0)
		width = 2;
	else if ((ch & 0xF0) == 0xE0)
		width = 3;
	else if ((ch & 0xF8) == 0xF0)
		width = 4;

	if (offset + width > text.size())
		return text.size();
	return offset + width;
}

std::size_t originalOffsetForCompactPrefix(const std::string &text, std::size_t compactBytes)
{
	std::size_t offset = 0;
	std::size_t seen = 0;
	while (offset < text.size() && seen < compactBytes)
	{
		if (markdownSpace(text[offset]))
		{
			++offset;
			continue;
		}

		const std::size_t next = nextUtf8ByteOffset(text, offset);
		seen += next - offset;
		offset = next;
	}
	return offset;
}

std::size_t simpleDisplayWidth(const std::string &text)
{
	std::size_t width = 0;
	for (std::size_t offset = 0; offset < text.size(); offset = nextUtf8ByteOffset(text, offset))
		++width;
	return width;
}

bool isPluginSeparatorCell(const std::string &cell)
{
	const std::string value = trimMarkdownSpaces(cell);
	bool hasDash = false;
	for (std::size_t i = 0; i < value.size(); ++i)
	{
		if (value[i] == '-')
			hasDash = true;
		else if (value[i] != ':')
			return false;
	}
	return hasDash;
}

bool isPluginSeparatorRow(const std::vector<std::string> &cells)
{
	if (cells.empty())
		return false;
	for (std::size_t i = 0; i < cells.size(); ++i)
	{
		if (!isPluginSeparatorCell(cells[i]))
			return false;
	}
	return true;
}

bool pluginCellHasText(const std::string &cell)
{
	return !trimMarkdownSpaces(cell).empty();
}

std::size_t pluginNonEmptyCellCount(const std::vector<std::string> &cells)
{
	std::size_t count = 0;
	for (std::size_t i = 0; i < cells.size(); ++i)
	{
		if (pluginCellHasText(cells[i]))
			++count;
	}
	return count;
}

bool isPluginAsciiAlphaNumeric(unsigned char ch)
{
	return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
}

bool isPluginWordContinuationStart(const std::string &value)
{
	if (value.empty())
		return false;
	const unsigned char ch = static_cast<unsigned char>(value[0]);
	return isPluginAsciiAlphaNumeric(ch) || ch == '_' || ch >= 0x80;
}

bool isPluginWordContinuationEnd(const std::string &value)
{
	const std::string trimmed = trimMarkdownSpaces(value);
	if (trimmed.empty())
		return false;
	const unsigned char ch = static_cast<unsigned char>(trimmed[trimmed.size() - 1]);
	return isPluginAsciiAlphaNumeric(ch) || ch == '_' || ch == '-' || ch >= 0x80;
}

std::string pluginFirstToken(const std::string &value)
{
	std::size_t end = 0;
	while (end < value.size() && !markdownSpace(value[end]))
		end = nextUtf8ByteOffset(value, end);
	return value.substr(0, end);
}

bool pluginLooksLikeSplitWordRemainder(const std::string &token)
{
	if (token.empty())
		return false;

	const std::size_t width = simpleDisplayWidth(token);
	const unsigned char first = static_cast<unsigned char>(token[0]);
	if (first >= 0x80)
		return width <= 4;
	return width <= 2;
}

bool shouldJoinPluginContinuationWithoutSpace(const std::string &target, const std::string &continuation)
{
	const std::string targetValue = trimMarkdownSpaces(target);
	const std::string continuationValue = trimMarkdownSpaces(continuation);
	if (targetValue.empty() || continuationValue.empty())
		return false;
	if (!isPluginWordContinuationEnd(targetValue) || !isPluginWordContinuationStart(continuationValue))
		return false;

	const unsigned char targetEnd = static_cast<unsigned char>(targetValue[targetValue.size() - 1]);
	const unsigned char continuationStart = static_cast<unsigned char>(continuationValue[0]);
	if (targetEnd == '-' && (isPluginAsciiAlphaNumeric(continuationStart) || continuationStart >= 0x80))
		return true;

	return pluginLooksLikeSplitWordRemainder(pluginFirstToken(continuationValue));
}

void appendPluginContinuationCell(std::string &target, const std::string &continuation, bool preserveTrailingSpaces)
{
	const std::string value = preserveTrailingSpaces
		? trimLeadingMarkdownSpaces(continuation)
		: trimMarkdownSpaces(continuation);
	if (value.empty())
		return;
	if (!trimMarkdownSpaces(target).empty() && !shouldJoinPluginContinuationWithoutSpace(target, value))
		target += " ";
	target += value;
}

CellBounds cellBoundsForColumn(const std::string &line, std::size_t column)
{
	CellBounds bounds;
	std::size_t first = 0;
	while (first < line.size() && markdownSpace(line[first]))
		++first;

	std::size_t last = line.size();
	while (last > first && markdownSpace(line[last - 1]))
		--last;

	if (first < last && line[first] == '|' && !escapedAt(line, first))
		++first;
	if (last > first && line[last - 1] == '|' && !escapedAt(line, last - 1))
		--last;

	std::size_t cellStart = first;
	std::size_t currentColumn = 0;
	for (std::size_t i = first; i <= last; ++i)
	{
		const bool atCellEnd = i == last || (line[i] == '|' && !escapedAt(line, i));
		if (!atCellEnd)
			continue;

		if (currentColumn == column)
		{
			std::size_t contentStart = cellStart;
			while (contentStart < i && markdownSpace(line[contentStart]))
				++contentStart;

			std::size_t contentEnd = i;
			while (contentEnd > contentStart && markdownSpace(line[contentEnd - 1]))
				--contentEnd;

			bounds.found = true;
			bounds.cellStart = cellStart;
			bounds.cellEnd = i;
			bounds.contentStart = contentStart;
			bounds.contentEnd = contentEnd;
			return bounds;
		}

		++currentColumn;
		cellStart = i + 1;
	}

	return bounds;
}

std::string fullCellValueForColumn(const std::string &line, std::size_t column)
{
	const CellBounds bounds = cellBoundsForColumn(line, column);
	if (!bounds.found)
		return std::string();
	return line.substr(bounds.contentStart, bounds.contentEnd - bounds.contentStart);
}

std::string cellPrefixForColumn(const std::string &line, std::size_t column, std::size_t byteColumn)
{
	const CellBounds bounds = cellBoundsForColumn(line, column);
	if (!bounds.found)
		return std::string();

	const std::size_t clampedColumn = (std::min)(byteColumn, line.size());
	if (clampedColumn <= bounds.contentStart)
		return std::string();

	return line.substr(bounds.contentStart, (std::min)(clampedColumn, bounds.cellEnd) - bounds.contentStart);
}

std::size_t tableColumnCount(const std::vector<std::string> &lines)
{
	std::size_t columns = 0;
	for (std::size_t row = 0; row < lines.size(); ++row)
	{
		for (std::size_t column = 0;; ++column)
		{
			if (!cellBoundsForColumn(lines[row], column).found)
				break;
			columns = (std::max)(columns, column + 1);
		}
	}
	return columns;
}

std::vector<std::string> rowCellsForColumns(const std::string &line, std::size_t columns)
{
	std::vector<std::string> cells;
	cells.reserve(columns);
	for (std::size_t column = 0; column < columns; ++column)
		cells.push_back(fullCellValueForColumn(line, column));
	return cells;
}

bool isLikelyPluginContinuationRow(const std::vector<std::string> &row, const std::vector<std::string> &baseRow, std::size_t columns)
{
	if (columns < 2 || row.size() < columns || baseRow.size() < columns)
		return false;

	const std::size_t nonEmpty = pluginNonEmptyCellCount(row);
	if (nonEmpty == 0 || nonEmpty == columns)
		return false;

	std::size_t emptyWhereBaseHasText = 0;
	for (std::size_t column = 0; column < columns; ++column)
	{
		if (!pluginCellHasText(row[column]) && pluginCellHasText(baseRow[column]))
			++emptyWhereBaseHasText;
	}

	const std::size_t requiredAnchors = (std::max)(static_cast<std::size_t>(1), columns / 3);
	return emptyWhereBaseHasText >= requiredAnchors;
}

void appendPluginContinuationCells(std::vector<std::string> &target, const std::vector<std::string> &continuation, std::size_t columns)
{
	if (target.size() < columns)
		target.resize(columns);

	for (std::size_t column = 0; column < columns && column < continuation.size(); ++column)
		appendPluginContinuationCell(target[column], continuation[column], false);
}

LogicalRowMap buildLogicalRowMap(const std::vector<std::string> &lines)
{
	LogicalRowMap map;
	map.columns = tableColumnCount(lines);
	map.baseRowForRow.assign(lines.size(), static_cast<std::size_t>(-1));
	map.logicalRowForRow.assign(lines.size(), static_cast<std::size_t>(-1));
	if (map.columns == 0)
		return map;

	std::size_t separatorRow = static_cast<std::size_t>(-1);
	std::vector<std::vector<std::string>> cellsByRow;
	cellsByRow.reserve(lines.size());
	for (std::size_t row = 0; row < lines.size(); ++row)
	{
		cellsByRow.push_back(rowCellsForColumns(lines[row], map.columns));
		if (separatorRow == static_cast<std::size_t>(-1) && isPluginSeparatorRow(cellsByRow.back()))
			separatorRow = row;
	}

	std::size_t baseRow = static_cast<std::size_t>(-1);
	std::size_t baseLogicalRow = static_cast<std::size_t>(-1);
	std::size_t nextLogicalRow = 0;
	std::vector<std::string> baseCells;
	for (std::size_t row = 0; row < lines.size(); ++row)
	{
		const bool separator = row == separatorRow;
		const bool canBeContinuation = separatorRow != static_cast<std::size_t>(-1)
			&& row > separatorRow
			&& baseRow != static_cast<std::size_t>(-1)
			&& !separator;
		const bool continuation = canBeContinuation && isLikelyPluginContinuationRow(cellsByRow[row], baseCells, map.columns);
		if (continuation)
		{
			map.baseRowForRow[row] = baseRow;
			map.logicalRowForRow[row] = baseLogicalRow;
			appendPluginContinuationCells(baseCells, cellsByRow[row], map.columns);
			continue;
		}

		baseRow = row;
		baseLogicalRow = nextLogicalRow++;
		baseCells = cellsByRow[row];
		map.baseRowForRow[row] = baseRow;
		map.logicalRowForRow[row] = baseLogicalRow;
	}

	return map;
}

CellCaretSnapshot captureCellCaret(const std::string &line, std::size_t row, std::size_t column, std::size_t byteColumn)
{
	CellCaretSnapshot snapshot;
	const CellBounds bounds = cellBoundsForColumn(line, column);
	if (!bounds.found)
		return snapshot;

	const std::size_t clampedColumn = (std::min)(byteColumn, line.size());
	std::size_t offset = 0;
	if (clampedColumn > bounds.contentStart)
		offset = (std::min)(clampedColumn, bounds.cellEnd) - bounds.contentStart;

	snapshot.valid = true;
	snapshot.row = row;
	snapshot.column = column;
	snapshot.offset = offset;
	snapshot.prefix = line.substr(bounds.contentStart, offset);
	return snapshot;
}

CellCaretSnapshot captureLogicalCellCaret(const std::vector<std::string> &lines, std::size_t row, std::size_t column, std::size_t byteColumn)
{
	if (row >= lines.size())
		return CellCaretSnapshot();

	CellCaretSnapshot snapshot = captureCellCaret(lines[row], row, column, byteColumn);
	if (!snapshot.valid)
		return snapshot;

	const LogicalRowMap map = buildLogicalRowMap(lines);
	if (row >= map.baseRowForRow.size() || map.baseRowForRow[row] == static_cast<std::size_t>(-1))
		return snapshot;

	const std::size_t baseRow = map.baseRowForRow[row];
	snapshot.logicalRow = map.logicalRowForRow[row];
	snapshot.prefix.clear();
	for (std::size_t physicalRow = baseRow; physicalRow <= row && physicalRow < lines.size(); ++physicalRow)
	{
		if (map.baseRowForRow[physicalRow] != baseRow)
			continue;
		const bool current = physicalRow == row;
		const std::string fragment = current
			? cellPrefixForColumn(lines[physicalRow], column, byteColumn)
			: fullCellValueForColumn(lines[physicalRow], column);
		appendPluginContinuationCell(snapshot.prefix, fragment, current);
	}
	snapshot.offset = snapshot.prefix.size();
	return snapshot;
}

CellCaretPosition cellCaretPositionInLines(const std::vector<std::string> &lines, const CellCaretSnapshot &snapshot)
{
	CellCaretPosition position;
	if (!snapshot.valid || lines.empty())
		return position;

	const std::size_t trailingSpaces = trailingMarkdownSpaceCount(snapshot.prefix);
	if (trailingSpaces > 0)
	{
		CellCaretSnapshot visibleSnapshot = snapshot;
		visibleSnapshot.prefix = withoutTrailingMarkdownSpaces(snapshot.prefix);
		visibleSnapshot.offset = visibleSnapshot.prefix.size();
		position = cellCaretPositionInLines(lines, visibleSnapshot);
		if (position.found && position.row < lines.size())
		{
			const CellBounds bounds = cellBoundsForColumn(lines[position.row], snapshot.column);
			if (bounds.found)
				position.columnOffset = (std::min)(position.columnOffset + trailingSpaces, bounds.cellEnd);
		}
		return position;
	}

	const LogicalRowMap map = buildLogicalRowMap(lines);
	if (map.logicalRowForRow.empty())
		return position;

	std::size_t baseRow = static_cast<std::size_t>(-1);
	for (std::size_t row = 0; row < map.logicalRowForRow.size(); ++row)
	{
		if (map.logicalRowForRow[row] == snapshot.logicalRow && map.baseRowForRow[row] == row)
		{
			baseRow = row;
			break;
		}
	}

	if (baseRow == static_cast<std::size_t>(-1))
	{
		if (snapshot.row >= lines.size())
			return position;
		baseRow = snapshot.row;
	}

	std::string logicalPrefix;
	for (std::size_t row = baseRow; row < lines.size(); ++row)
	{
		if (row >= map.baseRowForRow.size() || map.baseRowForRow[row] != baseRow)
			break;

		const std::string value = fullCellValueForColumn(lines[row], snapshot.column);
		if (value.empty())
			continue;

		const bool joinWithoutSpace = trimMarkdownSpaces(logicalPrefix).empty()
			|| shouldJoinPluginContinuationWithoutSpace(logicalPrefix, value);
		const std::string separator = joinWithoutSpace ? std::string() : std::string(" ");
		const std::string candidate = logicalPrefix + separator + value;
		const std::string compactSnapshotPrefix = withoutMarkdownSpaces(snapshot.prefix);
		const std::string compactCandidate = withoutMarkdownSpaces(candidate);
		const bool compactMatch = !compactSnapshotPrefix.empty()
			&& compactSnapshotPrefix.size() <= compactCandidate.size()
			&& compactCandidate.compare(0, compactSnapshotPrefix.size(), compactSnapshotPrefix) == 0;
		if (snapshot.prefix.size() <= candidate.size()
			&& candidate.compare(0, snapshot.prefix.size(), snapshot.prefix) == 0)
		{
			const std::size_t offsetInAddedText = snapshot.prefix.size() - logicalPrefix.size();
			const std::size_t offsetInValue = offsetInAddedText > separator.size()
				? offsetInAddedText - separator.size()
				: 0;
			const CellBounds bounds = cellBoundsForColumn(lines[row], snapshot.column);
			if (!bounds.found)
				break;

			position.found = true;
			position.row = row;
			position.columnOffset = (std::min)(bounds.contentStart + offsetInValue, bounds.contentEnd);
			return position;
		}
		if (compactMatch)
		{
			const std::size_t offsetInCandidate = originalOffsetForCompactPrefix(candidate, compactSnapshotPrefix.size());
			if (offsetInCandidate >= logicalPrefix.size())
			{
				const std::size_t offsetInAddedText = offsetInCandidate - logicalPrefix.size();
				const std::size_t offsetInValue = offsetInAddedText > separator.size()
					? offsetInAddedText - separator.size()
					: 0;
				const CellBounds bounds = cellBoundsForColumn(lines[row], snapshot.column);
				if (!bounds.found)
					break;

				position.found = true;
				position.row = row;
				position.columnOffset = (std::min)(bounds.contentStart + offsetInValue, bounds.contentEnd);
				return position;
			}
		}

		if (snapshot.prefix.size() >= candidate.size()
			&& snapshot.prefix.compare(0, candidate.size(), candidate) == 0)
		{
			logicalPrefix = candidate;
			continue;
		}
		if (compactSnapshotPrefix.size() >= compactCandidate.size()
			&& compactSnapshotPrefix.compare(0, compactCandidate.size(), compactCandidate) == 0)
		{
			logicalPrefix = candidate;
			continue;
		}

		break;
	}

	const std::size_t fallbackRow = (std::min)(baseRow, lines.size() - 1);
	const CellBounds bounds = cellBoundsForColumn(lines[fallbackRow], snapshot.column);
	if (!bounds.found)
		return position;

	position.found = true;
	position.row = fallbackRow;
	position.columnOffset = (std::min)(bounds.contentStart + snapshot.offset, bounds.contentEnd);
	return position;
}

void ensureTrailingCellCaretSpaces(std::vector<std::string> &lines, const CellCaretSnapshot &snapshot)
{
	const std::size_t trailingSpaces = trailingMarkdownSpaceCount(snapshot.prefix);
	if (trailingSpaces == 0)
		return;

	CellCaretSnapshot visibleSnapshot = snapshot;
	visibleSnapshot.prefix = withoutTrailingMarkdownSpaces(snapshot.prefix);
	visibleSnapshot.offset = visibleSnapshot.prefix.size();
	const CellCaretPosition position = cellCaretPositionInLines(lines, visibleSnapshot);
	if (!position.found || position.row >= lines.size())
		return;

	const CellBounds bounds = cellBoundsForColumn(lines[position.row], snapshot.column);
	if (!bounds.found)
		return;

	const std::size_t insertAt = (std::min)((std::max)(position.columnOffset, bounds.contentStart), bounds.cellEnd);
	lines[position.row].insert(insertAt, trailingSpaces, ' ');
}

[[maybe_unused]] std::size_t columnOffsetForCellCaret(const std::vector<std::string> &lines, const CellCaretSnapshot &snapshot, std::size_t fallback)
{
	const CellCaretPosition position = cellCaretPositionInLines(lines, snapshot);
	return position.found ? position.columnOffset : fallback;
}

bool shouldMoveCaretToTarget(Sci_Position currentPosition, std::size_t targetPosition)
{
	const std::size_t current = currentPosition > 0 ? static_cast<std::size_t>(currentPosition) : 0;
	return current != targetPosition;
}

std::size_t positionForLineColumn(HWND scintilla, std::size_t firstLine, const std::vector<std::string> &replacementLines, const std::string &eol, std::size_t row, std::size_t columnOffset)
{
	return static_cast<std::size_t>(lineStartPosition(scintilla, firstLine)) + offsetForLineColumn(replacementLines, eol, row, columnOffset);
}

Sci_Position documentLength(HWND scintilla)
{
	const LRESULT length = ::SendMessage(scintilla, SCI_GETLENGTH, 0, 0);
	return length < 0 ? 0 : static_cast<Sci_Position>(length);
}

Sci_Position safeLinePosition(HWND scintilla, Sci_Position position)
{
	const Sci_Position length = documentLength(scintilla);
	if (length <= 0 || position < 0)
		return 0;
	if (position > length)
		return length;
	return position;
}

bool isLineStart(HWND scintilla, Sci_Position position)
{
	if (position <= 0)
		return true;

	const LRESULT line = ::SendMessage(scintilla, SCI_LINEFROMPOSITION, static_cast<WPARAM>(safeLinePosition(scintilla, position)), 0);
	if (line < 0)
		return true;
	return lineStartPosition(scintilla, static_cast<std::size_t>(line)) == position;
}

bool isLineEnd(HWND scintilla, Sci_Position position)
{
	const Sci_Position length = documentLength(scintilla);
	if (position >= length)
		return true;

	const LRESULT line = ::SendMessage(scintilla, SCI_LINEFROMPOSITION, static_cast<WPARAM>(safeLinePosition(scintilla, position)), 0);
	if (line < 0)
		return true;
	return lineEndPosition(scintilla, static_cast<std::size_t>(line)) == position;
}

std::string chooseEolForInsertion(HWND scintilla, Sci_Position start, Sci_Position end)
{
	const LRESULT lineCountResult = ::SendMessage(scintilla, SCI_GETLINECOUNT, 0, 0);
	if (lineCountResult <= 0)
		return currentEol(scintilla);

	const std::size_t lineCount = static_cast<std::size_t>(lineCountResult);
	const LRESULT startLineResult = ::SendMessage(scintilla, SCI_LINEFROMPOSITION, static_cast<WPARAM>(safeLinePosition(scintilla, start)), 0);
	const LRESULT endLineResult = ::SendMessage(scintilla, SCI_LINEFROMPOSITION, static_cast<WPARAM>(safeLinePosition(scintilla, end)), 0);
	if (startLineResult < 0 || endLineResult < 0)
		return currentEol(scintilla);

	std::size_t firstLine = static_cast<std::size_t>((std::min)(startLineResult, endLineResult));
	std::size_t lastLine = static_cast<std::size_t>((std::max)(startLineResult, endLineResult));
	if (firstLine >= lineCount)
		firstLine = lineCount - 1;
	if (lastLine >= lineCount)
		lastLine = lineCount - 1;
	if (start != end && lastLine > firstLine && end == lineStartPosition(scintilla, lastLine))
		--lastLine;
	return chooseEol(scintilla, firstLine, lastLine, lineCount);
}

InsertText tableInsertText(HWND scintilla, Sci_Position start, Sci_Position end, const std::string &table, const std::string &eol)
{
	InsertText insertText;
	if (start > 0 && !isLineStart(scintilla, start))
	{
		insertText.text += eol;
		insertText.caretDelta += eol.size();
	}
	insertText.text += table;
	if (end < documentLength(scintilla) && !isLineEnd(scintilla, end))
		insertText.text += eol;
	return insertText;
}

std::string delimitedReplacementText(const std::string &source, const MarkdownTable::EditResult &edit, const std::string &eol)
{
	std::string replacement = joinLines(edit.lines, eol);
	std::size_t end = source.size();
	while (end > 0 && (source[end - 1] == '\r' || source[end - 1] == '\n'))
	{
		const char last = source[--end];
		if (last == '\n' && end > 0 && source[end - 1] == '\r')
			--end;
		replacement += eol;
	}
	return replacement;
}

void replaceRangeWithEdit(HWND scintilla, Sci_Position start, Sci_Position end, const std::string &source, const MarkdownTable::EditResult &edit)
{
	const std::string eol = chooseEol(source, currentEol(scintilla));
	const std::string replacement = delimitedReplacementText(source, edit, eol);
	const std::size_t targetOffset = offsetForLineColumn(edit.lines, eol, edit.targetRow, edit.targetColumnOffset);

	ScintillaUndoAction undo(scintilla);
	PluginEditGuard pluginEdit;
	::SendMessage(scintilla, SCI_SETTARGETRANGE, static_cast<WPARAM>(start), static_cast<LPARAM>(end));
	::SendMessage(scintilla, SCI_REPLACETARGET, static_cast<WPARAM>(replacement.size()), reinterpret_cast<LPARAM>(replacement.c_str()));
	::SendMessage(scintilla, SCI_GOTOPOS, static_cast<WPARAM>(start + static_cast<Sci_Position>(targetOffset)), 0);
}

void replaceSelectionWithInsertedTable(HWND scintilla, const MarkdownTable::EditResult &edit)
{
	const LRESULT selectionStartResult = ::SendMessage(scintilla, SCI_GETSELECTIONSTART, 0, 0);
	const LRESULT selectionEndResult = ::SendMessage(scintilla, SCI_GETSELECTIONEND, 0, 0);
	if (selectionStartResult < 0 || selectionEndResult < 0)
		return;

	const Sci_Position selectionStart = static_cast<Sci_Position>((std::min)(selectionStartResult, selectionEndResult));
	const Sci_Position selectionEnd = static_cast<Sci_Position>((std::max)(selectionStartResult, selectionEndResult));
	const std::string eol = chooseEolForInsertion(scintilla, selectionStart, selectionEnd);
	const std::string table = joinLines(edit.lines, eol);
	const InsertText insertText = tableInsertText(scintilla, selectionStart, selectionEnd, table, eol);
	const std::size_t targetOffset = insertText.caretDelta + offsetForLineColumn(edit.lines, eol, edit.targetRow, edit.targetColumnOffset);

	ScintillaUndoAction undo(scintilla);
	PluginEditGuard pluginEdit;
	::SendMessage(scintilla, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(insertText.text.c_str()));
	::SendMessage(scintilla, SCI_GOTOPOS, static_cast<WPARAM>(selectionStart + static_cast<LRESULT>(targetOffset)), 0);
}


bool promptTableSize(TableSizeDialogState &state)
{
	if (!nppData._nppHandle)
		return false;

	const UiText &text = uiText();
	QDialog dialog(mainWindow());
	dialog.setObjectName(QStringLiteral("MarkdownTableEditorTableSize"));
	dialog.setWindowTitle(wide(text.tableSizeTitle));
	auto *layout = new QVBoxLayout(&dialog);
	auto *grid = new QGridLayout;
	auto *validator = new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9]{0,9}")), &dialog);
	auto *columns = new QLineEdit(QString::number(state.columns));
	columns->setObjectName(QStringLiteral("columns"));
	columns->setValidator(validator);
	auto *rows = new QLineEdit(QString::number(state.dataRows));
	rows->setObjectName(QStringLiteral("dataRows"));
	rows->setValidator(validator);
	grid->addWidget(new QLabel(wide(text.tableSizeColumnsLabel)), 0, 0);
	grid->addWidget(columns, 0, 1);
	grid->addWidget(new QLabel(wide(text.tableSizeRowsLabel)), 1, 0);
	grid->addWidget(rows, 1, 1);
	layout->addLayout(grid);
	auto *buttons = new QHBoxLayout;
	auto *ok = new QPushButton(wide(text.okButton));
	ok->setObjectName(QStringLiteral("ok"));
	ok->setDefault(true);
	auto *cancel = new QPushButton(wide(text.cancelButton));
	cancel->setObjectName(QStringLiteral("cancel"));
	buttons->addStretch();
	buttons->addWidget(ok);
	buttons->addWidget(cancel);
	buttons->addStretch();
	layout->addLayout(buttons);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(ok, &QPushButton::clicked, &dialog, [&] {
		bool columnsOk = false;
		bool rowsOk = false;
		const unsigned columnCount = columns->text().toUInt(&columnsOk);
		const unsigned dataRows = rows->text().toUInt(&rowsOk);
		if (!columnsOk || !rowsOk || columnCount < 1 || columnCount > tableSizeMaxColumns || dataRows > tableSizeMaxRows)
		{
			QMessageBox box(QMessageBox::Warning, wide(uiText().pluginMenuName), wide(uiText().tableSizeRangeError), QMessageBox::Ok, &dialog);
			box.setObjectName(QStringLiteral("MarkdownTableEditorMessage"));
			box.exec();
			return;
		}
		state.columns = columnCount;
		state.dataRows = dataRows;
		state.accepted = true;
		dialog.accept();
	});
	columns->setFocus();
	columns->selectAll();
	dialog.exec();
	return state.accepted;
}

bool startsWithTablePipe(const std::string &line)
{
	const std::size_t first = line.find_first_not_of(" \t\r\n\f\v");
	return first != std::string::npos && line[first] == '|';
}

bool oversizedNeighborMayBelongToTable(HWND scintilla, std::size_t line, const std::vector<std::string> &lines, const MarkdownTable::TableRange &range)
{
	if (!startsWithTablePipe(lines[range.firstRow]) || !startsWithTablePipe(lines[range.firstRow + 1]))
		return true; // An optional-leading-pipe table can continue anywhere in the oversized line.
	const Sci_Position start = lineStartPosition(scintilla, line);
	const std::string prefix = getRangeText(scintilla, start, start + 64);
	const std::size_t first = prefix.find_first_not_of(" \t\r\n\f\v");
	// Unknown (long indentation) must not turn an incomplete table into an editable prefix.
	return first == std::string::npos || prefix[first] == '|';
}

bool runTableAction(MarkdownTable::Action action, bool quiet, CaretPlacement caretPlacement)
{
	HWND scintilla = currentScintilla();
	if (!scintilla || (quiet && ::SendMessage(scintilla, SCI_GETREADONLY, 0, 0)))
		return false;

	const LRESULT lineCountResult = ::SendMessage(scintilla, SCI_GETLINECOUNT, 0, 0);
	if (lineCountResult <= 0)
		return false;
	const std::size_t lineCount = static_cast<std::size_t>(lineCountResult);

	const LRESULT currentPosResult = ::SendMessage(scintilla, SCI_GETCURRENTPOS, 0, 0);
	const LRESULT currentLineResult = ::SendMessage(scintilla, SCI_LINEFROMPOSITION, static_cast<WPARAM>(currentPosResult), 0);
	if (currentLineResult < 0)
		return false;

	std::size_t currentLine = static_cast<std::size_t>(currentLineResult);
	if (currentLine >= lineCount)
		currentLine = lineCount - 1;

	const Sci_Position currentLineStart = lineStartPosition(scintilla, currentLine);
	const Sci_Position currentLineEnd = lineEndPosition(scintilla, currentLine);
	if (quiet && currentLineEnd - currentLineStart > automaticTableByteLimit)
		return false;
	const std::string currentLineText = getLineText(scintilla, currentLine);
	if (!MarkdownTable::isPotentialTableLine(currentLineText))
	{
		if (!quiet)
			showMessage(uiText().putCaretInsideTable);
		return false;
	}

	std::size_t potentialFirstLine = currentLine;
	bool truncatedBefore = false;
	bool oversizedBefore = false;
	while (potentialFirstLine > 0)
	{
		if (quiet && lineEndPosition(scintilla, potentialFirstLine - 1) - lineStartPosition(scintilla, potentialFirstLine - 1) > automaticTableByteLimit)
		{
			oversizedBefore = true;
			break;
		}
		if (!MarkdownTable::isPotentialTableLine(getLineText(scintilla, potentialFirstLine - 1)))
			break;
		if (quiet && (currentLine - potentialFirstLine + 1 >= automaticTableLineLimit ||
			currentLineEnd - lineStartPosition(scintilla, potentialFirstLine - 1) > automaticTableByteLimit))
		{
			--potentialFirstLine;
			truncatedBefore = true;
			break;
		}
		--potentialFirstLine;
	}

	std::size_t potentialLastLine = currentLine;
	bool oversizedAfter = false;
	while (potentialLastLine + 1 < lineCount)
	{
		if (quiet && lineEndPosition(scintilla, potentialLastLine + 1) - lineStartPosition(scintilla, potentialLastLine + 1) > automaticTableByteLimit)
		{
			oversizedAfter = true;
			break;
		}
		if (!MarkdownTable::isPotentialTableLine(getLineText(scintilla, potentialLastLine + 1)))
			break;
		if (quiet && (potentialLastLine - currentLine + 1 >= automaticTableLineLimit ||
			lineEndPosition(scintilla, potentialLastLine + 1) - currentLineStart > automaticTableByteLimit))
		{
			// Keep one lookahead row so the core can distinguish a table continuation
			// from pipe-containing prose before applying limits to the actual table.
			++potentialLastLine;
			break;
		}
		++potentialLastLine;
	}

	std::vector<std::string> candidateLines;
	for (std::size_t i = potentialFirstLine; i <= potentialLastLine; ++i)
		candidateLines.push_back(getLineText(scintilla, i));

	const MarkdownTable::TableRange tableRange = MarkdownTable::findTableRange(candidateLines, coreIndex(currentLine - potentialFirstLine));
	if (quiet && truncatedBefore && tableRange.found && tableRange.firstRow == 0)
		return false;
	if (!tableRange.found)
	{
		if (!quiet)
			showMessage(uiText().couldNotEditTable);
		return false;
	}

	const std::size_t firstLine = potentialFirstLine + tableRange.firstRow;
	const std::size_t lastLine = potentialFirstLine + tableRange.lastRow;
	if (quiet && ((oversizedBefore && tableRange.firstRow == 0 &&
		oversizedNeighborMayBelongToTable(scintilla, potentialFirstLine - 1, candidateLines, tableRange)) ||
		(oversizedAfter && tableRange.lastRow + 1 == candidateLines.size() &&
		oversizedNeighborMayBelongToTable(scintilla, potentialLastLine + 1, candidateLines, tableRange))))
		return false;
	if (quiet && (lastLine - firstLine + 1 > automaticTableLineLimit ||
		lineEndPosition(scintilla, lastLine) - lineStartPosition(scintilla, firstLine) > automaticTableByteLimit))
		return false;
	std::vector<std::string> tableLines;
	for (std::size_t i = tableRange.firstRow; i <= tableRange.lastRow; ++i)
		tableLines.push_back(candidateLines[i]);
	if (quiet && !automaticTableWorkAllowed(tableLines))
		return false;

	const std::size_t row = currentLine - firstLine;
	const std::size_t byteColumn = static_cast<std::size_t>((std::max)(static_cast<LRESULT>(0), currentPosResult - static_cast<LRESULT>(currentLineStart)));
	const std::size_t column = MarkdownTable::columnFromCursor(currentLineText, byteColumn);
	const CellCaretSnapshot preservedCaret = caretPlacement == CaretPlacement::PreserveCellOffset
		? captureLogicalCellCaret(tableLines, row, column, byteColumn)
		: CellCaretSnapshot();
	const MarkdownTable::Action coreAction = coreActionForPluginAction(action);
	MarkdownTable::EditResult edit = MarkdownTable::apply(tableLines, coreIndex(row), coreIndex(column), coreAction);
	if (!edit.ok)
	{
		if (!quiet)
			showMessage(uiText().couldNotEditTable);
		return false;
	}
	if (shouldFitToWindowAfterAction(action))
	{
		edit = applyWrappedToVisibleWidth(scintilla, edit);
	}
	if (caretPlacement == CaretPlacement::PreserveCellOffset && preservedCaret.valid)
		ensureTrailingCellCaretSpaces(edit.lines, preservedCaret);
	const std::string eol = chooseEol(scintilla, firstLine, lastLine, lineCount);
	const std::string replacement = joinLines(edit.lines, eol);
	std::size_t targetRow = edit.targetRow;
	std::size_t targetColumnOffset = edit.targetColumnOffset;
	if (caretPlacement == CaretPlacement::PreserveCellOffset && preservedCaret.valid)
	{
		const CellCaretPosition preservedPosition = cellCaretPositionInLines(edit.lines, preservedCaret);
		if (preservedPosition.found)
		{
			targetRow = preservedPosition.row;
			targetColumnOffset = preservedPosition.columnOffset;
		}
	}
	const std::size_t targetPosition = positionForLineColumn(scintilla, firstLine, edit.lines, eol, targetRow, targetColumnOffset);
	const Sci_Position replaceStart = lineStartPosition(scintilla, firstLine);
	const Sci_Position replaceEnd = lineEndPosition(scintilla, lastLine);
	const std::string source = getRangeText(scintilla, replaceStart, replaceEnd);
	if (source == replacement)
	{
		if (shouldMoveCaretToTarget(currentPosResult, targetPosition))
			::SendMessage(scintilla, SCI_GOTOPOS, static_cast<WPARAM>(targetPosition), 0);
		return true;
	}
	if (::SendMessage(scintilla, SCI_GETREADONLY, 0, 0))
		return false;

	ScintillaUndoAction undo(scintilla);
	PluginEditGuard pluginEdit;
	::SendMessage(scintilla, SCI_SETTARGETRANGE, static_cast<WPARAM>(replaceStart), static_cast<LPARAM>(replaceEnd));
	::SendMessage(scintilla, SCI_REPLACETARGET, static_cast<WPARAM>(replacement.size()), reinterpret_cast<LPARAM>(replacement.c_str()));
	::SendMessage(scintilla, SCI_GOTOPOS, static_cast<WPARAM>(targetPosition), 0);
	return true;
}

bool isDelimitedLine(const std::string &line)
{
	bool inQuotes = false;
	for (std::size_t i = 0; i < line.size(); ++i)
	{
		const char ch = line[i];
		if (inQuotes)
		{
			if (ch == '"' && i + 1 < line.size() && line[i + 1] == '"')
				++i;
			else if (ch == '"')
				inQuotes = false;
		}
		else if (ch == '"')
		{
			inQuotes = true;
		}
		else if (ch == ',' || ch == '\t')
		{
			return true;
		}
	}
	return false;
}

bool findCurrentDelimitedBlock(HWND scintilla, Sci_Position currentPos, Sci_Position &start, Sci_Position &end)
{
	const LRESULT lineCountResult = ::SendMessage(scintilla, SCI_GETLINECOUNT, 0, 0);
	if (lineCountResult <= 0)
		return false;

	const std::size_t lineCount = static_cast<std::size_t>(lineCountResult);
	LRESULT currentLineResult = ::SendMessage(scintilla, SCI_LINEFROMPOSITION, static_cast<WPARAM>(safeLinePosition(scintilla, currentPos)), 0);
	if (currentLineResult < 0)
		return false;

	std::size_t currentLine = static_cast<std::size_t>(currentLineResult);
	if (currentLine >= lineCount)
		currentLine = lineCount - 1;
	if (!isDelimitedLine(getLineText(scintilla, currentLine)))
		return false;

	std::size_t firstLine = currentLine;
	while (firstLine > 0 && isDelimitedLine(getLineText(scintilla, firstLine - 1)))
		--firstLine;

	std::size_t lastLine = currentLine;
	while (lastLine + 1 < lineCount && isDelimitedLine(getLineText(scintilla, lastLine + 1)))
		++lastLine;

	if (firstLine == lastLine)
		return false;

	start = lineStartPosition(scintilla, firstLine);
	end = lineEndPosition(scintilla, lastLine);
	return true;
}

bool runConvertDelimitedSelection()
{
	HWND scintilla = currentScintilla();
	if (!scintilla)
		return false;

	LRESULT selectionStartResult = ::SendMessage(scintilla, SCI_GETSELECTIONSTART, 0, 0);
	LRESULT selectionEndResult = ::SendMessage(scintilla, SCI_GETSELECTIONEND, 0, 0);
	if (selectionStartResult < 0 || selectionEndResult < 0)
		return false;

	Sci_Position rangeStart = static_cast<Sci_Position>((std::min)(selectionStartResult, selectionEndResult));
	Sci_Position rangeEnd = static_cast<Sci_Position>((std::max)(selectionStartResult, selectionEndResult));
	std::string source;
	if (rangeStart == rangeEnd)
	{
		const LRESULT currentPosResult = ::SendMessage(scintilla, SCI_GETCURRENTPOS, 0, 0);
		if (currentPosResult < 0 || !findCurrentDelimitedBlock(scintilla, static_cast<Sci_Position>(currentPosResult), rangeStart, rangeEnd))
		{
			showMessage(uiText().selectCsvTsv);
			return false;
		}
		source = getRangeText(scintilla, rangeStart, rangeEnd);
	}
	else
	{
		source = getSelectedText(scintilla);
	}

	MarkdownTable::EditResult edit = MarkdownTable::convertDelimitedToTable(source);
	if (!edit.ok)
	{
		showMessage(uiText().couldNotConvertCsvTsv);
		return false;
	}

	replaceRangeWithEdit(scintilla, rangeStart, rangeEnd, source, edit);
	return true;
}

bool runInsertTable()
{
	HWND scintilla = currentScintilla();
	if (!scintilla)
		return false;

	TableSizeDialogState state;
	if (!promptTableSize(state))
		return false;

	MarkdownTable::EditResult edit = MarkdownTable::createTable(coreIndex(state.columns), coreIndex(state.dataRows));
	if (!edit.ok)
		return false;

	replaceSelectionWithInsertedTable(scintilla, edit);
	return true;
}

}

void checkWordWrapAutoFitWarning()
{
	checkWordWrapAutoFitWarningInternal();
}

void handleScintillaUpdateUi(const SCNotification *notification)
{
	handleScintillaUpdateUiInternal(notification);
}

void handleScintillaModified(const SCNotification *notification)
{
	handleScintillaModifiedInternal(notification);
}

void handleScintillaZoom(const SCNotification *notification)
{
	handleScintillaZoomInternal(notification);
}

void handleGlobalModified()
{
	handleGlobalModifiedInternal();
}

void handleInitialAutoTableFormatForBuffer(const SCNotification *notification)
{
	runInitialAutoTableFormatForBuffer(notification);
}

void handleInitialAutoTableFormatForCurrentBuffer()
{
	runInitialAutoTableFormatForCurrentBuffer();
}

void forgetInitialAutoTableFormatForBuffer(const SCNotification *notification)
{
	g_runtime.autoFormat.forgetBuffer(notification ? notification->nmhdr.idFrom : 0);
}

// Retry when Notepad++ did not report its plugin config directory during setInfo.
void loadPendingAutoFormatSettings()
{
	if (g_runtime.autoFormatSettingsLoaded)
		return;
	applyAutoFormatSettings(pluginConfigFilePath());
	refreshAutoFitTableUi();
	refreshAutoAlignTableUi();
}

// Initialize your plugin data here
// It will be called while plugin loading   

//
// Here you can do the clean up, save the parameters (if any) for the next session
//
void pluginCleanUp()
{
	removeFitToWindowResizeHooks();
	destroyAllToolbarIconHandles();
	g_runtime.autoFormat = AutoFormatCoordinator();
}

//
// Initialization of your plugin commands
// You should fill your plugins commands here
void commandMenuInit()
{

    //--------------------------------------------//
    //-- STEP 3. CUSTOMIZE YOUR PLUGIN COMMANDS --//
    //--------------------------------------------//
    // with function :
    // setCommand(int index,                      // zero based number to indicate the order of command
    //            TCHAR *commandName,             // the command name that you want to see in plugin menu
    //            PFUNCPLUGINCMD functionPointer, // the symbol of function (function pointer) associated with this command. The body should be defined below. See Step 4.
    //            ShortcutKey *shortcut,          // optional. Define a shortcut to trigger this command
	//            bool check0nInit                // optional. Make this menu item be checked visually
	//            );
	refreshUiLanguageState();
	applyAutoFormatSettings(pluginConfigFilePath());
	setCommand(alignCommandIndex, commandMenuText(alignCommandIndex), alignTable, &g_alignShortcut, false);
	setCommand(autoAlignTableCommandIndex, commandMenuText(autoAlignTableCommandIndex), toggleAutoAlignTable, &g_autoAlignTableShortcut, g_runtime.autoFormat.autoAlignEnabled());
	setCommand(wrapLongCellsCommandIndex, commandMenuText(wrapLongCellsCommandIndex), wrapLongCells, &g_wrapLongCellsShortcut, false);
	setCommand(autoFitTableCommandIndex, commandMenuText(autoFitTableCommandIndex), toggleAutoFitTable, &g_autoFitTableShortcut, g_runtime.autoFormat.autoFitEnabled());
	setCommand(nextCellCommandIndex, commandMenuText(nextCellCommandIndex), nextCell, &g_nextCellShortcut, false);
	setCommand(previousCellCommandIndex, commandMenuText(previousCellCommandIndex), previousCell, &g_previousCellShortcut, false);
	setCommand(insertRowCommandIndex, commandMenuText(insertRowCommandIndex), insertRowBelow, &g_insertRowShortcut, false);
	setCommand(deleteRowCommandIndex, commandMenuText(deleteRowCommandIndex), deleteRow, &g_deleteRowShortcut, false);
	setCommand(insertColumnCommandIndex, commandMenuText(insertColumnCommandIndex), insertColumnRight, &g_insertColumnShortcut, false);
	setCommand(deleteColumnCommandIndex, commandMenuText(deleteColumnCommandIndex), deleteColumn, &g_deleteColumnShortcut, false);
	setCommand(narrowColumnCommandIndex, commandMenuText(narrowColumnCommandIndex), narrowColumn, &g_narrowColumnShortcut, false);
	setCommand(widenColumnCommandIndex, commandMenuText(widenColumnCommandIndex), widenColumn, &g_widenColumnShortcut, false);
	setCommand(moveRowUpCommandIndex, commandMenuText(moveRowUpCommandIndex), moveRowUp, &g_moveRowUpShortcut, false);
	setCommand(moveRowDownCommandIndex, commandMenuText(moveRowDownCommandIndex), moveRowDown, &g_moveRowDownShortcut, false);
	setCommand(moveColumnLeftCommandIndex, commandMenuText(moveColumnLeftCommandIndex), moveColumnLeft, &g_moveColumnLeftShortcut, false);
	setCommand(moveColumnRightCommandIndex, commandMenuText(moveColumnRightCommandIndex), moveColumnRight, &g_moveColumnRightShortcut, false);
	setCommand(sortRowsAscendingCommandIndex, commandMenuText(sortRowsAscendingCommandIndex), sortRowsAscending, &g_sortRowsAscendingShortcut, false);
	setCommand(sortRowsDescendingCommandIndex, commandMenuText(sortRowsDescendingCommandIndex), sortRowsDescending, &g_sortRowsDescendingShortcut, false);
	setCommand(convertCsvTsvCommandIndex, commandMenuText(convertCsvTsvCommandIndex), convertCsvTsvSelectionToTable, &g_convertCsvTsvShortcut, false);
	setCommand(insertTableCommandIndex, commandMenuText(insertTableCommandIndex), insertTable, &g_insertTableShortcut, false);
	refreshAutoFitTableUi();
	refreshAutoAlignTableUi();
}

void refreshUiLanguageFromNotepad()
{
	refreshUiLanguageState();
	updateNotepadPluginMenu();
	refreshAutoFitTableUi();
	refreshAutoAlignTableUi();
}

void refreshAutoFitTableUi()
{
	if (!nppData._nppHandle || funcItem[autoFitTableCommandIndex]._cmdID == 0)
		return;

	::SendMessage(
		nppData._nppHandle,
		NPPM_SETMENUITEMCHECK,
		static_cast<WPARAM>(funcItem[autoFitTableCommandIndex]._cmdID),
		static_cast<LPARAM>(g_runtime.autoFormat.autoFitEnabled() ? TRUE : FALSE));
	setAutoFitTableToolbarCheckState();
	setCommandEnabledState(wrapLongCellsCommandIndex, fitTableToWindowCommandEnabled());
}

void refreshAutoAlignTableUi()
{
	if (!nppData._nppHandle || funcItem[autoAlignTableCommandIndex]._cmdID == 0)
		return;

	setCommandEnabledState(autoAlignTableCommandIndex, autoAlignTableToggleEnabled());
	setCommandEnabledState(alignCommandIndex, alignTableCommandEnabled());
	::SendMessage(
		nppData._nppHandle,
		NPPM_SETMENUITEMCHECK,
		static_cast<WPARAM>(funcItem[autoAlignTableCommandIndex]._cmdID),
		static_cast<LPARAM>(g_runtime.autoFormat.autoAlignEnabled() ? TRUE : FALSE));
	setAutoAlignTableToolbarCheckState();
}

void registerToolbarIcon(std::size_t commandIndex)
{
	if (!nppData._nppHandle || funcItem[commandIndex]._cmdID == 0)
		return;

	toolbarIconsWithDarkMode icons{g_runtime.toolbarImages[commandIndex].c_str(), nullptr, g_runtime.toolbarDarkImages[commandIndex].c_str()};
	::SendMessage(
		nppData._nppHandle,
		NPPM_ADDTOOLBARICON_FORDARKMODE,
		static_cast<WPARAM>(funcItem[commandIndex]._cmdID),
		reinterpret_cast<LPARAM>(&icons));
}

void registerToolbarIcons()
{
	if (!nppData._nppHandle)
		return;

	refreshUiLanguageState();
	for (std::size_t commandIndex = 0; commandIndex < static_cast<std::size_t>(nbFunc); ++commandIndex)
	{
		if (!commandHasToolbarButton(commandIndex))
			continue;
		if (funcItem[commandIndex]._cmdID != 0 && ensureCommandToolbarIconHandles(commandIndex))
		{
			registerToolbarIcon(commandIndex);
		}
	}

	refreshAutoFitTableUi();
	refreshAutoAlignTableUi();
}

//
// Here you can do the clean up (especially for the shortcut)
//
void commandMenuCleanUp()
{
	// Don't forget to deallocate your shortcut here
}


//
// This function help you to initialize your plugin commands
//
bool setCommand(size_t index, const wchar_t *cmdName, PFUNCPLUGINCMD pFunc, ShortcutKey *sk, bool check0nInit)
{
    if (index >= nbFunc)
        return false;

    if (!pFunc)
        return false;

    (void)cmdName; // the menu text with "\t<shortcut>"
    nplx::setItemName(funcItem[index], commandItemName(index).c_str());
    funcItem[index]._pFunc = pFunc;
    funcItem[index]._init2Check = check0nInit;
    funcItem[index]._pShKey = sk;

    return true;
}

//----------------------------------------------//
//-- STEP 4. DEFINE YOUR ASSOCIATED FUNCTIONS --//
//----------------------------------------------//
void alignTable()
{
	if (!alignTableCommandEnabled())
		return;
	runTableAction(MarkdownTable::Action::Align, false);
}

void nextCell()
{
	runTableAction(MarkdownTable::Action::NextCell, false);
}

void previousCell()
{
	runTableAction(MarkdownTable::Action::PreviousCell, false);
}

void insertRowBelow()
{
	runTableAction(MarkdownTable::Action::InsertRowBelow, false);
}

void deleteRow()
{
	runTableAction(MarkdownTable::Action::DeleteRow, false);
}

void insertColumnRight()
{
	runTableAction(MarkdownTable::Action::InsertColumnRight, false);
}

void deleteColumn()
{
	runTableAction(MarkdownTable::Action::DeleteColumn, false);
}

void narrowColumn()
{
	runTableAction(MarkdownTable::Action::NarrowColumn, false);
}

void widenColumn()
{
	runTableAction(MarkdownTable::Action::WidenColumn, false);
}

void moveRowUp()
{
	runTableAction(MarkdownTable::Action::MoveRowUp, false);
}

void moveRowDown()
{
	runTableAction(MarkdownTable::Action::MoveRowDown, false);
}

void moveColumnLeft()
{
	runTableAction(MarkdownTable::Action::MoveColumnLeft, false);
}

void moveColumnRight()
{
	runTableAction(MarkdownTable::Action::MoveColumnRight, false);
}

void sortRowsAscending()
{
	runTableAction(MarkdownTable::Action::SortRowsAscending, false);
}

void sortRowsDescending()
{
	runTableAction(MarkdownTable::Action::SortRowsDescending, false);
}

void convertCsvTsvSelectionToTable()
{
	runConvertDelimitedSelection();
}

void insertTable()
{
	runInsertTable();
}

void wrapLongCells()
{
	if (!fitTableToWindowCommandEnabled())
		return;
	fitCurrentTableToWindow(false);
}

void toggleAutoFitTable()
{
	const bool enabling = !g_runtime.autoFormat.autoFitEnabled();
	if (enabling)
		fitCurrentTableToWindow(true);
	g_runtime.autoFormat.setAutoFitEnabled(enabling);
	if (enabling)
		rememberCurrentFitToWindowWidth();
	else
	{
		cancelFitToWindowResizeTimers();
		g_runtime.wordWrapWarningComboActive = false;
	}
	refreshAutoFitTableUi();
	refreshAutoAlignTableUi();
	saveAutoFormatSettings();
	if (enabling)
		checkWordWrapAutoFitWarningInternal();
}

void toggleAutoAlignTable()
{
	if (!autoAlignTableToggleEnabled())
		return;
	const bool enabling = !g_runtime.autoFormat.autoAlignEnabled();
	if (enabling)
		autoAlignCurrentTable(true);
	g_runtime.autoFormat.setAutoAlignEnabled(enabling);
	refreshAutoAlignTableUi();
	saveAutoFormatSettings();
}

void installFitToWindowResizeHooks()
{
	if (!g_runtime.resizeHooksInstalled && nppData._scintillaMainHandle)
	{
		if (!g_resizeHooks)
			g_resizeHooks = new ResizeHooks;
		static_cast<QWidget *>(nppData._scintillaMainHandle)->installEventFilter(g_resizeHooks);
		if (nppData._scintillaSecondHandle)
			static_cast<QWidget *>(nppData._scintillaSecondHandle)->installEventFilter(g_resizeHooks);
		g_runtime.resizeHooksInstalled = true;
	}
	rememberCurrentFitToWindowWidth();
}

void removeFitToWindowResizeHooks()
{
	cancelFitToWindowResizeTimers();
	if (g_runtime.resizeHooksInstalled && g_resizeHooks)
	{
		static_cast<QWidget *>(nppData._scintillaMainHandle)->removeEventFilter(g_resizeHooks);
		if (nppData._scintillaSecondHandle)
			static_cast<QWidget *>(nppData._scintillaSecondHandle)->removeEventFilter(g_resizeHooks);
	}
	g_runtime.resizeHooksInstalled = false;
}

// ---- MarkdownTableEditorPlugin.cpp: the plugin entry points
extern "C" NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }

extern "C" NPLX_PLUGIN_EXPORT void setInfo(NppData notpadPlusData)
{
	nplx::host().setInfo(notpadPlusData);
	commandMenuInit();
}

extern "C" NPLX_PLUGIN_EXPORT const char *getName()
{
	return NPP_PLUGIN_NAME;
}

extern "C" NPLX_PLUGIN_EXPORT FuncItem *getFuncsArray(int *nbF)
{
	if (nbF)
		*nbF = nbFunc;
	return funcItem;
}

extern "C" NPLX_PLUGIN_EXPORT void beNotified(SCNotification *notifyCode)
{
	if (!notifyCode)
		return;
	switch (notifyCode->nmhdr.code)
	{
		case NPPN_READY:
		case NPPN_NATIVELANGCHANGED:
		{
			if (notifyCode->nmhdr.code == NPPN_READY && nppData._nppHandle)
				::SendMessage(nppData._nppHandle, NPPM_ADDSCNMODIFIEDFLAGS, 0, SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT | SC_PERFORMED_UNDO | SC_PERFORMED_REDO);
			installFitToWindowResizeHooks();
			refreshUiLanguageFromNotepad();
			if (notifyCode->nmhdr.code == NPPN_READY)
			{
				loadPendingAutoFormatSettings();
				handleInitialAutoTableFormatForCurrentBuffer();
			}
			checkWordWrapAutoFitWarning();
		}
		break;

		case NPPN_FILEOPENED:
		case NPPN_BUFFERACTIVATED:
		{
			refreshAutoFitTableUi();
			refreshAutoAlignTableUi();
			handleInitialAutoTableFormatForBuffer(notifyCode);
			checkWordWrapAutoFitWarning();
		}
		break;

		case NPPN_FILECLOSED:
			forgetInitialAutoTableFormatForBuffer(notifyCode);
			break;

		case SCN_UPDATEUI:
			handleScintillaUpdateUi(notifyCode);
			break;

		case SCN_MODIFIED:
			handleScintillaModified(notifyCode);
			break;

		case SCN_ZOOM:
			handleScintillaZoom(notifyCode);
			break;

		case NPPN_GLOBALMODIFIED:
			handleGlobalModified();
			break;

		case NPPN_TBMODIFICATION:
		case NPPN_TOOLBARICONSETCHANGED:
		case NPPN_DARKMODECHANGED:
			registerToolbarIcons();
			break;

		case NPPN_SHUTDOWN:
			pluginCleanUp();
			commandMenuCleanUp();
			break;

		default:
			return;
	}
}

extern "C" NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM)
{
	return TRUE;
}
