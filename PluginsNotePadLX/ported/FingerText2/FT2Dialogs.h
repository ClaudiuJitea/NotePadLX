// FingerText2 for NotePadLX (Linux): upstream's SnippetDock, InsertionDialog and AboutDialog in Qt, with the
// methods upstream's engine calls, and the Linux side of its Windows calls (processes, HTTP, dates, keys, windows).
// MIT (upstream FingerText2, Jimmy Pautz).
#pragma once

#include <string>

#include "FT2Win.h"
#include "PluginDockingQt.h"

class QWidget;

// the control ids upstream's engine passes to setDlgText (upstream Dialogs/Dialog.h)
enum
{
	IDC_PREVIEW_EDIT = 1003,
	ID_SNIPSHOW_EDIT = 1004,
	IDC_INSERTION_EDIT = 1101,
	IDC_INSERTION_HINT = 1102,
	IDC_INSERTION_PREVIEW = 1104,
	IDC_INSERTION_DES = 1105,
	IDC_INSERTION_HINT_POST = 1107,
	IDC_INSERTION_HINT_HIGHLIGHT = 1108,
};

class DockingDlg
{
public:
	void display(bool toShow = true);
	bool isVisible() const;
	bool isCreated() const;
	void create(tTbData* data);
	const char* getPluginFileName() const { return "FingerText2.so"; }
	void setParent(HWND) {}
	void addDockItem(const wchar_t* dockItem);
	void resizeListBox(int = -1, int = -1) {}
	void clearDock();
	void setDlgText(int dlg, const TCHAR* showText);
	void toggleSave(bool buttonOn);
	int getSelection();
	void setupHotspotCombo() {}
	void switchInsertMode(int insert = 1);
	void updateSnippetCount(const wchar_t* count);
	void insertHotspot();
	void switchDock(bool toNormal = true);
	void selectSnippetList(int selection);
	int searchSnippetList(const wchar_t* key);
	int getTopIndex();
	void setTopIndex(int index);
	void getSelectText(TCHAR*& buffer, int index = -1);
};

class InsertionDlg
{
public:
	void doDialog(int initialState = 1);
	void display(bool toShow = true);
	bool isVisible() const;
	TCHAR* getEditText();
	void addDockItem(const wchar_t* dockItem);
	void clearList();
	bool insertSnippet();
	void clearText();
	void setTextTarget(bool fromTab);
	void setListTarget();
	bool completeSnippets();
	int getEditPos();
	void getSelectText(TCHAR*& buffer, int index = -1);
	void setDlgText(int dlg, const TCHAR* showText);
	void changeMode(bool) {}
	void changeExpand();
	void updateInsertionHint();
	void adjustTextHintPosition() {}
};

class AboutDlg
{
public:
	void doDialog();
};

// the Linux side of upstream's Win32 calls (FT2Dialogs.cpp)
bool ft2ReadPluginFile(const char* relativePath, std::string& out);
std::string ft2RunCommand(const char* command, bool silent);
std::string ft2DateTime(const char* format, bool date, bool longDate);
bool ft2FileDialog(bool save, wchar_t* fileName, size_t size);
bool ft2HttpToFile(const std::string& server, const std::string& request, const std::string& type, const std::string& path, std::string& error);
HWND ft2MainWindow();
HWND ft2FindWindow(const std::string& key, HWND parent);
void ft2FocusWindow(HWND window);
void ft2SendKey(HWND window, int vk, bool down);
void ft2SetTabHook(bool on);
void ft2GuardTab(bool on); // the Tab shortcut in the editors only
void ft2ResendTab(); // a Tab key press to the editor, past the Tab shortcut (restoreTab)
void ft2PassTab(); // Tab outside the editors when the Tab shortcut is FingerText2's
