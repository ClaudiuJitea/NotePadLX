// NotePadLX plugin porting kit: what most Notepad++ plugins need from Win32, in Linux/Qt terms.
// Linked statically into each ported plugin (see PluginsNotePadLX/CMakeLists.txt). GPL v3 or later.
//
//   nplx::host().setInfo(data);              in setInfo()
//   nplx::host().npp(NPPM_X, w, l);          ::SendMessage(nppData._nppHandle, NPPM_X, w, l)
//   nplx::host().sci(SCI_X, w, l);           ::SendMessage(<current Scintilla>, SCI_X, w, l)
//   nplx::post([]{ ... });                   ::PostMessage: runs after the current notification returns
//   nplx::Settings s("MyPlugin");            a GetPrivateProfileString-style <plugins config>/MyPlugin.ini

#pragma once

#include <cstring>
#include <functional>
#include <map>
#include <string>

#include "PluginInterface.h"
#include "menuCmdID.h"

namespace nplx
{

class Host
{
public:
	void setInfo(const NppData& data) { _data = data; }
	const NppData& data() const { return _data; }

	LRESULT npp(UINT msg, WPARAM w = 0, LPARAM l = 0) const;
	NppHandle currentView() const;                           // the Scintilla view of the current document
	NppHandle otherView() const;
	LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) const; // on currentView()
	LRESULT sciOn(NppHandle view, UINT msg, WPARAM w = 0, LPARAM l = 0) const;

	// UTF-8 strings from the NPPM_*_UTF8 messages
	std::string currentPath() const;
	std::string pathOfBuffer(UINT_PTR bufferId) const;
	std::string pluginsConfigDir() const;

	// Scintilla text helpers on the current view
	std::string text() const;
	std::string selectedText() const;
	std::string textRange(Sci_Position start, Sci_Position end) const;
	std::string lineText(Sci_Position line) const; // without the end of line

	void setMenuCheck(const FuncItem& item, bool checked) const;
	void setStatus(const std::string& text) const; // the status bar, document type field

private:
	NppData _data;
};

Host& host();

// the next turn of the GUI event loop (QTimer::singleShot(0))
void post(std::function<void()> fn);

// a URL or a local file with the desktop's handler
void openUrl(const std::string& url);

// a modal message on top of NotePadLX
void messageBox(const std::string& title, const std::string& text, bool warning = false);
// yes/no question; true for yes
bool askYesNo(const std::string& title, const std::string& text);

// copies a UTF-8 menu name into FuncItem::_itemName
inline void setItemName(FuncItem& item, const char* name)
{
	std::strncpy(item._itemName, name, menuItemSize - 1);
	item._itemName[menuItemSize - 1] = '\0';
}

// key=value settings in sections, kept in <plugins config dir>/<name>.ini (the format of WritePrivateProfileString)
class Settings
{
public:
	explicit Settings(const std::string& name);
	std::string path() const { return _path; }
	void load();
	bool save() const;
	std::string get(const std::string& section, const std::string& key, const std::string& def = {}) const;
	int getInt(const std::string& section, const std::string& key, int def) const;
	bool getBool(const std::string& section, const std::string& key, bool def) const;
	void set(const std::string& section, const std::string& key, const std::string& value);
	void setInt(const std::string& section, const std::string& key, int value) { set(section, key, std::to_string(value)); }
	void setBool(const std::string& section, const std::string& key, bool value) { setInt(section, key, value ? 1 : 0); }

private:
	std::string _name;
	std::string _path;
	std::map<std::string, std::map<std::string, std::string>> _values;
};

// UTF-8 <-> wchar_t (UTF-32 on Linux), for code that keeps wide strings
std::wstring widen(const std::string& utf8);
std::string narrow(const std::wstring& wide);

} // namespace nplx

// the six exports of a NotePadLX plugin, around a FuncItem array; put it once in the plugin
#define NPLX_PLUGIN_ENTRY_POINTS(NAME, FUNCS, COUNT, NOTIFY, MESSAGE)                         \
	NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }               \
	NPLX_PLUGIN_EXPORT void setInfo(NppData data) { nplx::host().setInfo(data); }             \
	NPLX_PLUGIN_EXPORT const char* getName() { return NAME; }                                 \
	NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb) { *nb = (COUNT); return (FUNCS); }    \
	NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n) { NOTIFY(n); }                      \
	NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT m, WPARAM w, LPARAM l) { return MESSAGE(m, w, l); }
