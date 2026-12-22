# Writing NotePadLX plugins

NotePadLX loads plugins built for Linux: shared libraries with the same entry points as a Notepad++ plugin. A
Windows plugin (`.dll`) cannot load; its source can be rebuilt against the NotePadLX headers, usually with small
changes (strings in UTF-8, no `HWND`/`SendMessage`, Qt in place of Win32 dialogs).

## Where plugins live

```
~/.local/share/notepadlx/plugins/<Name>/<Name>.so     the user's plugins ($XDG_DATA_HOME/notepadlx/plugins)
<prefix>/lib/notepadlx/plugins/<Name>/<Name>.so       system-wide (e.g. /usr/lib/notepadlx/plugins)
```

`NPLX_PLUGIN_PATH=dir1:dir2` adds roots (useful while developing). When two roots have the same `<Name>.so`, the
user's wins. Plugin settings go to `NPPM_GETPLUGINSCONFIGDIR` (`~/.local/share/notepadlx/plugins/Config`).

**Settings › Import › Import plugin(s)…** copies a `.so` into the user folder; **Plugins › Open Plugins Folder…**
opens it. `notepadlx -noPlugin` starts without plugins. **? › Debug Info** lists the loaded plugins.

## The ABI

Include `PluginInterface.h` (installed in `<prefix>/include/notepadlx`, or `src/plugins` in this repository) and
export six functions:

```cpp
#include "PluginInterface.h"

NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void setInfo(NppData data);          // keep data: the handles and the message functions
NPLX_PLUGIN_EXPORT const char* getName();               // UTF-8, the name of the Plugins sub-menu
NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb);    // the menu items
NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n);  // NPPN_* and SCN_* notifications
NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT msg, WPARAM w, LPARAM l);
```

Differences from the Notepad++ ABI:

| Notepad++ | NotePadLX |
|---|---|
| `NppData` holds three `HWND`s | three opaque `NppHandle`s plus `_nppSend` and `_sciSend` |
| `::SendMessage(nppData._nppHandle, NPPM_X, w, l)` | `nppData._nppSend(nppData._nppHandle, NPPM_X, w, l)` |
| `::SendMessage(nppData._scintillaMainHandle, SCI_X, w, l)` | `nppData._sciSend(nppData._scintillaMainHandle, SCI_X, w, l)` (`_nppSend` also accepts a Scintilla handle) |
| `getName()` and `FuncItem::_itemName` are `wchar_t` | UTF-8 `char` |
| `isUnicode()` | `getAbiVersion()` |
| messages with `wchar_t*` strings | still work with the Linux (32-bit) `wchar_t`; each has a `NPPM_*_UTF8` variant (end of `Notepad_plus_msgs.h`) |
| `NPPM_DMMREGASDCKDLG` with an `HWND` dialog | a `QWidget*` (`PluginDockingQt.h`) |
| `NPPM_ADDTOOLBARICON_FORDARKMODE` with `HBITMAP`/`HICON` | image file paths (SVG or PNG) |
| `NPPM_GETMENUHANDLE` returns an `HMENU` | a `QMenu*` (Plugins menu) or the `QMenuBar*` |
| `NPPN_CMDLINEPLUGINMSG`: `idFrom` is a `wchar_t*` | a UTF-8 `char*` |

The `NPPM_*` message numbers and meanings are those of Notepad++ (the API of the version in
`NPPM_GETNPPVERSION`, 8.9.8). The notifications `NPPN_READY`, `NPPN_TBMODIFICATION`, `NPPN_FILE*` (open, save,
close, rename, delete), `NPPN_BUFFERACTIVATED`, `NPPN_LANGCHANGED`, `NPPN_READONLYCHANGED`, `NPPN_DOCORDERCHANGED`,
`NPPN_WORDSTYLESUPDATED`, `NPPN_SHORTCUTREMAPPED`, `NPPN_DARKMODECHANGED`, `NPPN_GLOBALMODIFIED`,
`NPPN_NATIVELANGCHANGED`, `NPPN_TOOLBARICONSETCHANGED`, `NPPN_BEFORESHUTDOWN`, `NPPN_CANCELSHUTDOWN`,
`NPPN_SHUTDOWN` and every Scintilla notification of the two views (`hwndFrom` is the view's `NppHandle`) are sent.
All calls happen on the GUI thread.

A compatibility shim for code that calls `SendMessage`:

```cpp
#define SendMessage(h, m, w, l) nppData._nppSend((h), (m), (WPARAM)(w), (LPARAM)(l))
```

Not supported: lexer plugins (the Lexilla exports of a plugin are ignored), `NPPM_DARKMODESUBCLASSANDTHEME` (Qt widgets follow the NotePadLX palette by themselves). A plugin that
crashes (SIGSEGV) takes NotePadLX down: there is no structured exception handling on Linux; a C++ exception thrown
by a plugin is caught and reported, as in Notepad++.

## Docking panels

```cpp
#include "PluginDockingQt.h"

static DockedWidgetData data;
data.hClient = new MyPanel();          // a QWidget without a parent
data.pszName = "My panel";
data.dlgID = 0;                        // index in the FuncItem array of the command that shows it
data.uMask = DWS_DF_CONT_RIGHT;        // or LEFT / TOP / BOTTOM, DWS_DF_FLOATING, | DWS_ADDINFO, | DWS_ICONTAB
data.pszModuleName = "MyPlugin.so";
nppData._nppSend(nppData._nppHandle, NPPM_DMMREGASDCKDLG, 0, (LPARAM)&data);
nppData._nppSend(nppData._nppHandle, NPPM_DMMSHOW, 0, (LPARAM)data.hClient);
```

The plugin links Qt 6 Widgets, the same major version NotePadLX runs with (the AppImage bundles its own Qt: build
against Qt 6.5 or later and install the plugin for the distribution package, or match the AppImage's Qt). When the
user closes the dock, the widget is hidden and the check mark of the `dlgID` menu item is removed. The side, the
floating state and the visibility are saved; at the next start NotePadLX runs the `dlgID` command again if the
panel was open.

## Building

CMake, out of the NotePadLX tree:

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyPlugin CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(Qt6 REQUIRED COMPONENTS Widgets)   # only for a docking panel
add_library(MyPlugin MODULE MyPlugin.cpp)
set_target_properties(MyPlugin PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden)
target_include_directories(MyPlugin PRIVATE /usr/include/notepadlx)
target_link_libraries(MyPlugin PRIVATE Qt6::Widgets)
```

Then copy `MyPlugin.so` to `~/.local/share/notepadlx/plugins/MyPlugin/`. In this repository the samples are built
with the rest (`-DNPLX_BUILD_SAMPLE_PLUGINS=ON`, the default) into `build/sample-plugins`:

```sh
NPLX_PLUGIN_PATH=$PWD/build/sample-plugins ./build/src/notepadlx
```

## The samples

- `plugins/samples/HelloWorld`: menu items with a default shortcut (Ctrl+Alt+Shift+H), a toolbar button with light
  and dark SVG icons, text editing through Scintilla, the UTF-8 messages, notification counters it reports to other
  plugins with `NPPM_MSGTOPLUGIN`. No Qt.
- `plugins/samples/DockingSample`: a Qt docking panel that shows the current file and its size, follows the
  document (`NPPN_BUFFERACTIVATED`, `SCN_UPDATEUI`) and converts the selection to upper case.

`tests/tst_plugins.cpp` loads both and checks the menus, shortcuts, toolbar, notifications, messages and the panel.

## Plugins Admin

**Plugins > Plugins Admin...** lists the Linux plugins published from `PluginsNotePadLX/` in three tabs: *Available*,
*Updates* (a newer version than the installed one) and *Installed* (also plugins put in the folder by hand). Tick
plugins and press Install / Update / Reinstall / Remove; the change takes effect at the next start. "Show plugins
not available for Linux" also lists the Notepad++ plugins not ported yet, with the reason.

- The list is `PluginsNotePadLX/pluginlist.json` on GitHub (`"version": 1`, one entry per plugin, each file with
  its URL and SHA-256). Settings... changes its URL (saved in `<plugins config>/PluginsAdmin.json`); the environment
  variable `NPLX_PLUGIN_LIST_URL` overrides it.
- Plugins go to `~/.local/share/notepadlx/plugins/<Folder>/` with a `plugin.json` (folder, name, version).
  Every file is checked against its SHA-256 before anything is written, then written atomically (a loaded `.so`
  keeps its mapping). Names and paths from the list are checked: nothing is written outside the plugin folder.

## The ported plugins (`PluginsNotePadLX/`)

- `plugins/`: the upstream sources of the 225 plugins of the Notepad++ x64 list (not in git: `.gitignore`).
- `ported/<Folder>/`: one Linux port each: the sources, `CMakeLists.txt`, `LICENSE` (the upstream licence) and
  `port.json` (name, version, author, category, description). `ported/common/NplxPluginKit.h` covers what ports
  share: `nplx::host()` (editor/app messages in UTF-8), `nplx::post` (for `PostMessage`), `nplx::Settings` (an INI
  file in the plugins config folder), message boxes, and `NPLX_PLUGIN_ENTRY_POINTS`.
- `status.json`: the state of every plugin of the list (ported / planned / unsupported, with the reason);
  `tools/gen_status.py` writes it.
- Build needs, besides those of NotePadLX: `zlib1g-dev libbrotli-dev libbz2-dev liblzma-dev libzstd-dev`
  (CompressedFileViewer; the libraries themselves are loaded when used).
- Build: `cmake -S PluginsNotePadLX -B build-plugins && cmake --build build-plugins -j2` puts each plugin in
  `build-plugins/plugins/<Folder>/`; `build-plugins/tests/tst_load` loads them all. Configure the main build with
  `-DNPLX_PORTS_DIR=$PWD/build-plugins/plugins` to build `tst_ports`, which runs the ports inside NotePadLX.
  `NPLX_PLUGIN_PATH=build-plugins/plugins notepadlx` runs NotePadLX with them.
- Publishing: the `plugins` workflow (manual run, `publish` ticked) builds and tests the ports, uploads the files
  to a `plugins-<date>` GitHub release and commits the new `pluginlist.json` (`tools/make_pluginlist.py`).

171 plugins are ported. Each `ported/<Folder>/README.md` or the head of its main source file describes the port; lines
starting with `NPLX:` there list what differs from the Windows plugin.

| Plugin | Folder | Version | Category |
|---|---|---|---|
| ActivityWatch | [`ActivityWatch`](../PluginsNotePadLX/ported/ActivityWatch) | 1.0.0 | Tools |
| AnalysePlugin | [`AnalysePlugin`](../PluginsNotePadLX/ported/AnalysePlugin) | 1.14.0 | Search |
| AndroidLogger | [`AndroidLogger`](../PluginsNotePadLX/ported/AndroidLogger) | 1.4.4.0 | Development |
| AnotherMarkdown | [`AnotherMarkdown`](../PluginsNotePadLX/ported/AnotherMarkdown) | 0.1.12 | Viewers |
| Auto Detect Indention | [`AutoDetectIndent`](../PluginsNotePadLX/ported/AutoDetectIndent) | 2.3 | Editing |
| AutoCodepage | [`AutoCodepage`](../PluginsNotePadLX/ported/AutoCodepage) | 1.2.7 | Editing |
| AutoEolFormat | [`AutoEolFormat`](../PluginsNotePadLX/ported/AutoEolFormat) | 1.0.4 | Editing |
| BetterMultiSelection | [`BetterMultiSelection`](../PluginsNotePadLX/ported/BetterMultiSelection) | 1.5 | Editing |
| BigFiles | [`BigFiles`](../PluginsNotePadLX/ported/BigFiles) | 0.1.3 | Tools |
| BracketsCheck | [`BracketsCheck`](../PluginsNotePadLX/ported/BracketsCheck) | 1.2.2 | Editing |
| Bunyan Log Viewer | [`BunyanLogViewer`](../PluginsNotePadLX/ported/BunyanLogViewer) | 1.0 | Viewers |
| CADdyTools | [`CADdyTools`](../PluginsNotePadLX/ported/CADdyTools) | 1.1.3.7 | Tools |
| CalcStudio for Oracle EPM | [`CalcStudioEPM`](../PluginsNotePadLX/ported/CalcStudioEPM) | 0.15.5 | Tools |
| Chinese Converter | [`ChineseConverter`](../PluginsNotePadLX/ported/ChineseConverter) | 1.0.3 | Language |
| Code::Stats | [`CodeStats`](../PluginsNotePadLX/ported/CodeStats) | 1.1.1 | Tools |
| CollectionInterface | [`CollectionInterface`](../PluginsNotePadLX/ported/CollectionInterface) | 1.3.0 | Network |
| Color Picker | [`ColorPicker`](../PluginsNotePadLX/ported/ColorPicker) | 1.0.1 | Editing |
| Column Tools | [`ColumnTools`](../PluginsNotePadLX/ported/ColumnTools) | 1.4.5.1 | Editing |
| Columns++ | [`ColumnsPlusPlus`](../PluginsNotePadLX/ported/ColumnsPlusPlus) | 1.3.4 | Editing |
| Comment Toggler | [`CommentToggler`](../PluginsNotePadLX/ported/CommentToggler) | 1.0.0.0 | Editing |
| Comment Wrap | [`CommentWrap`](../PluginsNotePadLX/ported/CommentWrap) | 1.0.0.7 | Editing |
| ComparePlus | [`ComparePlus`](../PluginsNotePadLX/ported/ComparePlus) | 3.0.0 | Development |
| Compose | [`Compose`](../PluginsNotePadLX/ported/Compose) | 1.1.1 | Editing |
| CompressedFileViewer | [`CompressedFileViewer`](../PluginsNotePadLX/ported/CompressedFileViewer) | 5.1.1 | Tools |
| Converter | [`NppConverter`](../PluginsNotePadLX/ported/NppConverter) | 4.7 | Tools |
| CSV Lint | [`CSVLint`](../PluginsNotePadLX/ported/CSVLint) | 0.4.9.1 | Formatting |
| CSV Query | [`CsvQuery`](../PluginsNotePadLX/ported/CsvQuery) | 1.2.1 | Formatting |
| CSV Visual Editor | [`CsvVisualEditor`](../PluginsNotePadLX/ported/CsvVisualEditor) | 1.0.1 | Formatting |
| CustomLineNumbers | [`CustomLineNumbers`](../PluginsNotePadLX/ported/CustomLineNumbers) | 1.1.10 | Appearance |
| Datamodder File Tools | [`FileTools`](../PluginsNotePadLX/ported/FileTools) | 1.3.1.7 | Tools |
| Datamodder Query Files | [`QueryFiles`](../PluginsNotePadLX/ported/QueryFiles) | 1.3.1.4 | Tools |
| Datamodder Regex Viewer | [`RegexViewer`](../PluginsNotePadLX/ported/RegexViewer) | 1.3.1.1 | Tools |
| Datamodder SQL Formatter | [`SqlFormatter`](../PluginsNotePadLX/ported/SqlFormatter) | 1.3.2.18 | Development |
| DBGp | [`DBGp`](../PluginsNotePadLX/ported/DBGp) | 0.14.2.1 | Development |
| Discord Rich Presence | [`DiscordRPC`](../PluginsNotePadLX/ported/DiscordRPC) | 2.1.711.1 | Collaboration |
| DoxyIt | [`DoxyIt`](../PluginsNotePadLX/ported/DoxyIt) | 0.4.4 | Development |
| DraftSync | [`DraftSync`](../PluginsNotePadLX/ported/DraftSync) | 0.1.0.0 | Tools |
| DSpellCheck | [`DSpellCheck`](../PluginsNotePadLX/ported/DSpellCheck) | 1.5.0 | Editing |
| Dual Scrollbars | [`DualScrollbars`](../PluginsNotePadLX/ported/DualScrollbars) | 1.1.0 | Interface |
| EditorConfig | [`EditorConfig`](../PluginsNotePadLX/ported/EditorConfig) | 0.4.0 | Formatting |
| ElasticTabstops | [`ElasticTabstops`](../PluginsNotePadLX/ported/ElasticTabstops) | 1.5.0 | Formatting |
| Emoji Description | [`EmojiDescription`](../PluginsNotePadLX/ported/EmojiDescription) | 0.4.17 | Viewers |
| ERP Helper | [`ERPHelper`](../PluginsNotePadLX/ported/ERPHelper) | 1.2.0 | Development |
| Explorer | [`Explorer`](../PluginsNotePadLX/ported/Explorer) | 1.9.9 | Navigation |
| ExtSettings | [`ExtSettings`](../PluginsNotePadLX/ported/ExtSettings) | 1.3.1 | Appearance |
| F# Interactive | [`NppFSIPlugin`](../PluginsNotePadLX/ported/NppFSIPlugin) | 0.2.3.4 | Development |
| FingerText2 | [`FingerText2`](../PluginsNotePadLX/ported/FingerText2) | 26.6.15 | Editing |
| Fixed-width Data Visualizer | [`FWDataViz`](../PluginsNotePadLX/ported/FWDataViz) | 2.6.7 | Formatting |
| FixParser | [`FixParser`](../PluginsNotePadLX/ported/FixParser) | 0.1.3 | Development |
| folderpad++ | [`folderpad++`](../PluginsNotePadLX/ported/folderpad++) | 1.3.4 | Navigation |
| Folding Line Hider | [`FoldingLineHider`](../PluginsNotePadLX/ported/FoldingLineHider) | 1.1 | Appearance |
| GEDCOM Lexer | [`GedcomLexer`](../PluginsNotePadLX/ported/GedcomLexer) | 0.5.0 | Lexers |
| Graph Builder | [`GraphBuilder`](../PluginsNotePadLX/ported/GraphBuilder) | 1.3.9 | Tools |
| Git SCM | [`GitSCM`](../PluginsNotePadLX/ported/GitSCM) | 1.4.10.1 | Development |
| GitHub Repo Viewer | [`GitHubRepoViewer`](../PluginsNotePadLX/ported/GitHubRepoViewer) | 1.1 | Network |
| GotoLineCol | [`GotoLineCol`](../PluginsNotePadLX/ported/GotoLineCol) | 2.4.5.1 | Navigation |
| HEX-Editor | [`HexEditor`](../PluginsNotePadLX/ported/HexEditor) | 0.9.14 | Development |
| HiddenLexers | [`HiddenLexers`](../PluginsNotePadLX/ported/HiddenLexers) | 1.0.0.0 | Lexers |
| HLASM Lexer | [`HLASMLexer`](../PluginsNotePadLX/ported/HLASMLexer) | 1.1.1 | Language |
| HTML Tag | [`HTMLTag`](../PluginsNotePadLX/ported/HTMLTag) | 1.6.1.0 | Editing |
| HugeFiles | [`HugeFiles`](../PluginsNotePadLX/ported/HugeFiles) | 0.4.1 | Viewers |
| Image Preview | [`NppImagePreview`](../PluginsNotePadLX/ported/NppImagePreview) | 1.0.0 | Viewers |
| ImgTag | [`ImgTag`](../PluginsNotePadLX/ported/ImgTag) | 2.0.1 | Editing |
| Indent By Fold | [`IndentByFold`](../PluginsNotePadLX/ported/IndentByFold) | 0.7.3 | Editing |
| Input Sequence | [`InputSequence`](../PluginsNotePadLX/ported/InputSequence) | 1.5.2.0 | Editing |
| Java Plugin | [`JavaPlugin`](../PluginsNotePadLX/ported/JavaPlugin) | 0.4.1 | Development |
| JavaScript Map Parser | [`JsMapParser`](../PluginsNotePadLX/ported/JsMapParser) | 4.2 | Development |
| JSFunctionViewer | [`JSFunctionViewer`](../PluginsNotePadLX/ported/JSFunctionViewer) | 1.1.0 | Development |
| JSON Tools | [`JsonTools`](../PluginsNotePadLX/ported/JsonTools) | 8.6.0.6 | Development |
| JSON Viewer | [`JSONViewer`](../PluginsNotePadLX/ported/JSONViewer) | 2.2.1.0 | Formatting |
| JSTool | [`JSTool`](../PluginsNotePadLX/ported/JSTool) | 25.11.16 | Formatting |
| Language Selector | [`LanguageSelector`](../PluginsNotePadLX/ported/LanguageSelector) | 1.2 | Editing |
| LDAP Formatter | [`LDAPFormatter`](../PluginsNotePadLX/ported/LDAPFormatter) | 1.0.0 | Formatting |
| Linter | [`Linter`](../PluginsNotePadLX/ported/Linter) | 0.1.0.0 | Development |
| Linter++ | [`LinterPP`](../PluginsNotePadLX/ported/LinterPP) | 1.0.4 | Development |
| LLM Assistant | [`LLMAssistant`](../PluginsNotePadLX/ported/LLMAssistant) | 1.2 | Editing |
| Location Navigate | [`LocationNavigate`](../PluginsNotePadLX/ported/LocationNavigate) | 0.4.8.1 | Navigation |
| LogRAM | [`LogRAM`](../PluginsNotePadLX/ported/LogRAM) | 1.6.3 | Logs |
| LuaScript | [`LuaScript`](../PluginsNotePadLX/ported/LuaScript) | 0.12 | Scripting |
| Markdown Features | [`MarkdownFeatures`](../PluginsNotePadLX/ported/MarkdownFeatures) | 1.0.1 | Viewers |
| Markdown Panel | [`NppMarkdownPanel`](../PluginsNotePadLX/ported/NppMarkdownPanel) | 0.9.3 | Viewers |
| Markdown Table Editor | [`MarkdownTableEditor`](../PluginsNotePadLX/ported/MarkdownTableEditor) | 11.2.2 | Editing |
| Markdown with Mermaid | [`MarkdownWithMermaid`](../PluginsNotePadLX/ported/MarkdownWithMermaid) | 1.4.1 | Viewers |
| MarkdownReader | [`MarkdownReader`](../PluginsNotePadLX/ported/MarkdownReader) | 0.1.0 | Viewers |
| MarkdownViewer++ | [`MarkdownViewerPlusPlus`](../PluginsNotePadLX/ported/MarkdownViewerPlusPlus) | 0.8.2 | Viewers |
| MarkLens | [`MarkLens`](../PluginsNotePadLX/ported/MarkLens) | 0.1.2 | Viewers |
| MIME Tools | [`MimeTools`](../PluginsNotePadLX/ported/MimeTools) | 3.2 | Tools |
| Multi-Search | [`MultiSearch`](../PluginsNotePadLX/ported/MultiSearch) | 0.1.0.0 | Tools |
| MultiReplace | [`MultiReplace`](../PluginsNotePadLX/ported/MultiReplace) | 6.3.0.39 | Search |
| NavigateTo | [`NavigateTo`](../PluginsNotePadLX/ported/NavigateTo) | 2.7.1.0 | Navigation |
| NestedDSV Data Visualizer | [`NestedDSV`](../PluginsNotePadLX/ported/NestedDSV) | 1.1.0.1 | Formatting |
| Newfile&Browser | [`NewFileBrowser`](../PluginsNotePadLX/ported/NewFileBrowser) | 0.1.5 | Editing |
| NMD - Markdown Preview | [`ModernMarkdownViewer`](../PluginsNotePadLX/ported/ModernMarkdownViewer) | 1.0.0 | Viewers |
| Notepad++ bplist plugin | [`NppBplistPlugin`](../PluginsNotePadLX/ported/NppBplistPlugin) | 3.0.0.0 | Viewers |
| Notepad++ Plugin Demo | [`NppPluginDemo`](../PluginsNotePadLX/ported/NppPluginDemo) | 4.5 | Development |
| Notepad++ Plugin Template | [`NppPluginTemplate`](../PluginsNotePadLX/ported/NppPluginTemplate) | 4.4 | Development |
| Npp Highlighter | [`NppHighlighter`](../PluginsNotePadLX/ported/NppHighlighter) | 1.0.0.1 | Appearance |
| Npp Xml Treeview | [`NppXmlTreeview`](../PluginsNotePadLX/ported/NppXmlTreeview) | 2.0.0 | Viewers |
| NppAIAssistant | [`NppAIAssistant`](../PluginsNotePadLX/ported/NppAIAssistant) | 0.3.0.0 | Development |
| NppCrossCheck | [`NppCrossCheck`](../PluginsNotePadLX/ported/NppCrossCheck) | 1.3 | Tools |
| NppCrypt | [`NppCrypt`](../PluginsNotePadLX/ported/NppCrypt) | 1.0.1.6 | Tools |
| NppESPHome | [`NppESPHome`](../PluginsNotePadLX/ported/NppESPHome) | 1.0.26 | Development |
| NppEventExec | [`NppEventExec`](../PluginsNotePadLX/ported/NppEventExec) | 0.9.0 | Development |
| NppExec | [`NppExec`](../PluginsNotePadLX/ported/NppExec) | 0.8.12.1 | Development |
| NppExport | [`NppExport`](../PluginsNotePadLX/ported/NppExport) | 0.4.0 | Tools |
| NppFavorites | [`NppFavorites`](../PluginsNotePadLX/ported/NppFavorites) | 1.0.0.1 | Tools |
| NppFoldTail | [`NppFoldTail`](../PluginsNotePadLX/ported/NppFoldTail) | 0.14.0 | Editing |
| NppFTP | [`NppFTP`](../PluginsNotePadLX/ported/NppFTP) | 0.30.23 | Tools |
| NppGist | [`NppGist`](../PluginsNotePadLX/ported/NppGist) | 1.0.0 | Network |
| NppGTags | [`NppGTags`](../PluginsNotePadLX/ported/NppGTags) | 5.2.0 | Navigation |
| NppMarkdownNext | [`NppMarkdownNext`](../PluginsNotePadLX/ported/NppMarkdownNext) | 1.6.0 | Viewers |
| NppMenuScripts | [`NppMenuScripts`](../PluginsNotePadLX/ported/NppMenuScripts) | 1.2.1 | Scripting |
| NppMenuSearch | [`NppMenuSearch`](../PluginsNotePadLX/ported/NppMenuSearch) | 0.9.7 | Navigation |
| NppNetNote | [`NppNetNote`](../PluginsNotePadLX/ported/NppNetNote) | 0.1 | Collaboration |
| NppOpenAI | [`NppOpenAI`](../PluginsNotePadLX/ported/NppOpenAI) | 0.5.0 | Tools |
| NppPluginOpenHost | [`NppPluginOpenHost`](../PluginsNotePadLX/ported/NppPluginOpenHost) | 1.1.0.0 | Tools |
| NppQrCode | [`NppQrCode`](../PluginsNotePadLX/ported/NppQrCode) | 0.0.0.4 | Tools |
| NppRestoreCursorPosition | [`NppRestoreCursorPosition`](../PluginsNotePadLX/ported/NppRestoreCursorPosition) | 1.0.0 | Navigation |
| NppS3 | [`NppS3`](../PluginsNotePadLX/ported/NppS3) | 1.0.0 | Tools |
| NppStripIpAndHost | [`NppStripIpAndHost`](../PluginsNotePadLX/ported/NppStripIpAndHost) | 1.0.0 | Tools |
| NppTags | [`NppTags`](../PluginsNotePadLX/ported/NppTags) | 0.9.1 | Navigation |
| NppTextFX2 | [`NppTextFX2`](../PluginsNotePadLX/ported/NppTextFX2) | 3.0.0 | Editing |
| NppTranslatePanel | [`NppTranslatePanel`](../PluginsNotePadLX/ported/NppTranslatePanel) | 0.3.5 | Editing |
| NppTranslator | [`NppTranslator`](../PluginsNotePadLX/ported/NppTranslator) | 1.0.0.0 | Tools |
| NppVim | [`NppVim`](../PluginsNotePadLX/ported/NppVim) | 1.15.0 | Editing |
| NWScript Tools | [`NWScript-Npp`](../PluginsNotePadLX/ported/NWScript-Npp) | 1.2.0 | Lexers |
| OCaml Lexer | [`OCamlLexer`](../PluginsNotePadLX/ported/OCamlLexer) | 1.0.0 | Language |
| Papyrus Script Lexer | [`Papyrus`](../PluginsNotePadLX/ported/Papyrus) | 1.2.2 | Lexers |
| PlantUML Viewer | [`PlantUmlViewer`](../PluginsNotePadLX/ported/PlantUmlViewer) | 1.9.0.13 | Viewers |
| Poor Man's T-Sql Formatter | [`PoorMansTSqlFormatter`](../PluginsNotePadLX/ported/PoorMansTSqlFormatter) | 1.6.16 | Formatting |
| Pork to Sausage | [`Pork2Sausage`](../PluginsNotePadLX/ported/Pork2Sausage) | 2.6 | Tools |
| Preview HTML | [`PreviewHTML`](../PluginsNotePadLX/ported/PreviewHTML) | 1.4.9.0 | Viewers |
| pycalc | [`pycalc`](../PluginsNotePadLX/ported/pycalc) | 1.0.0 | Development |
| Python Indent | [`PythonIndent`](../PluginsNotePadLX/ported/PythonIndent) | 1.0.0.5 | Editing |
| Python Script | [`PythonScript`](../PluginsNotePadLX/ported/PythonScript) | 3.0.27.0 | Scripting |
| QuickText | [`QuickText`](../PluginsNotePadLX/ported/QuickText) | 0.2.5.1 | Editing |
| Random String Generator | [`RandomStringGenerator`](../PluginsNotePadLX/ported/RandomStringGenerator) | 1.9.11 | Editing |
| RAScript | [`RAScript`](../PluginsNotePadLX/ported/RAScript) | 0.5.0 | Language |
| RDMD for Notepad++ | [`RDMD`](../PluginsNotePadLX/ported/RDMD) | 0.1.0.2 | Development |
| RDMD for Notepad++ (Japanese) | [`RDMD_ja`](../PluginsNotePadLX/ported/RDMD_ja) | 0.1.0.2 | Development |
| REST API To Text | [`RestApiToText`](../PluginsNotePadLX/ported/RestApiToText) | 1.4.0.1 | Development |
| Reverse Lines | [`ReverseLines`](../PluginsNotePadLX/ported/ReverseLines) | 1.0.0.0 | Editing |
| ScrollMarks | [`ScrollMarks`](../PluginsNotePadLX/ported/ScrollMarks) | 1.1.0 | Viewers |
| SecurePad | [`SecurePad`](../PluginsNotePadLX/ported/SecurePad) | 2.4 | Tools |
| Select 'N' Launch | [`SelectNLaunch`](../PluginsNotePadLX/ported/SelectNLaunch) | 2.2 | Tools |
| Select to Clipboard | [`SelectToClipboard`](../PluginsNotePadLX/ported/SelectToClipboard) | 1.0.3 | Tools |
| SelectQuotedText | [`SelectQuotedText`](../PluginsNotePadLX/ported/SelectQuotedText) | 1.1.0 | Editing |
| Session Manager | [`SessionMgr`](../PluginsNotePadLX/ported/SessionMgr) | 1.4.2 | Sessions |
| Simplify JSON | [`SimplifyJson`](../PluginsNotePadLX/ported/SimplifyJson) | 1.0.1 | Formatting |
| Snippets | [`Snippets`](../PluginsNotePadLX/ported/Snippets) | 1.7.1 | Editing |
| Speech | [`SpeechPlugin`](../PluginsNotePadLX/ported/SpeechPlugin) | 0.4.0.0 | Tools |
| SQL Column Highlighter | [`SQLColumnHighlighter`](../PluginsNotePadLX/ported/SQLColumnHighlighter) | 1.0.4 | Editing |
| SurroundSelection | [`SurroundSelection`](../PluginsNotePadLX/ported/SurroundSelection) | 1.4.1 | Editing |
| Task List | [`NppTaskList`](../PluginsNotePadLX/ported/NppTaskList) | 2.7 | Navigation |
| TC Syslog Finder | [`TCSyslogFinder`](../PluginsNotePadLX/ported/TCSyslogFinder) | 1.2.0 | Tools |
| TextViz | [`NppTextViz`](../PluginsNotePadLX/ported/NppTextViz) | 0.4.2 | Viewers |
| TidyText | [`TidyText`](../PluginsNotePadLX/ported/TidyText) | 1.2.0 | Editing |
| ToolBucket | [`ToolBucket`](../PluginsNotePadLX/ported/ToolBucket) | 1.10 | Editing |
| TreeSitter | [`TreeSitter`](../PluginsNotePadLX/ported/TreeSitter) | 1.4.3 | Lexers |
| TroiaLens | [`TroiaLens`](../PluginsNotePadLX/ported/TroiaLens) | 0.1.4.3 | Development |
| URL Plugin | [`URLPlugin`](../PluginsNotePadLX/ported/URLPlugin) | 1.2.2 | Tools |
| Virtual Folders | [`VirtualFolders`](../PluginsNotePadLX/ported/VirtualFolders) | 1.0.4 | Navigation |
| Virtual Tab Groups | [`VirtualTabGroups`](../PluginsNotePadLX/ported/VirtualTabGroups) | 1.0.0 | Navigation |
| Visual Studio Line Copy | [`VisualStudioLineCopy`](../PluginsNotePadLX/ported/VisualStudioLineCopy) | 1.0.0.2 | Editing |
| VSCode Keymap NPP | [`VSCodeKeymap`](../PluginsNotePadLX/ported/VSCodeKeymap) | 0.2.0 | Keyboard |
| WakaTime | [`WakaTime`](../PluginsNotePadLX/ported/WakaTime) | 5.1.2 | Tools |
| WebEdit | [`WebEdit`](../PluginsNotePadLX/ported/WebEdit) | 2.9.0.1 | Development |
| XBrackets Lite | [`XBracketsLite`](../PluginsNotePadLX/ported/XBracketsLite) | 2.0.4 | Editing |
| XML Tools | [`XMLTools`](../PluginsNotePadLX/ported/XMLTools) | 3.1.1.14 | Formatting |
| xsvViewer++ | [`xsvViewer`](../PluginsNotePadLX/ported/xsvViewer) | 1.0.1 | Viewers |
| 全角半角変換 | [`NppZenHankaku`](../PluginsNotePadLX/ported/NppZenHankaku) | 1.0.0 | Editing |

Some plugins ask for the same default shortcut, or for one NotePadLX uses. The first one keeps it; set another in
Settings > Shortcut Mapper:

- JSTool vs Multi-Search vs LocationNavigate: Ctrl+Alt+M;
- xsvViewer / NppTranslator: Ctrl+Alt+T;
- Explorer: Ctrl+Alt+Shift+E/V;
- FWDataViz / NestedDSV / HugeFiles: Alt+Left/Right (taken by the host); FWDataViz Ctrl+F8, NestedDSV Ctrl+F9,
  NppESPHome Ctrl+F9/F9/Shift+F9;
- DBGp: F7/F8/Shift+F8/Shift+F9/Ctrl+F7/Ctrl+F9;
- Preview HTML: Ctrl+Shift+H;
- F# Interactive "Send text" vs WebEdit "Replace Tag": Alt+Enter;
- Virtual Tab Groups vs Markdown Features vs NppTranslator: Ctrl+Shift+T;
- TroiaLens: Ctrl+Alt+Shift+T/E/V/S taken by earlier plugins;
- ImgTag: Alt+U/R/N/S taken by the host;
- MarkdownViewer++ vs MarkLens: Ctrl+Shift+M (MarkLens Show in Preview: Ctrl+Alt+Shift+M);
- LocationNavigate: Ctrl+Alt+Y.

## Porting popular plugins

Most plugins are a thin Win32 shell around portable C++:

- **JSON Viewer** (`ported/JSONViewer`): upstream's engine is kept as it is; the tree view dialog became a Qt
  docking panel with a `QTreeWidget`, the settings dialog a `QDialog`.
- **Compare** (`pnedev/comparePlus`): the diff engine is portable; it drives two Scintilla views with markers and
  indicators (`NPPM_ALLOCATEMARKER`, `NPPM_ALLOCATEINDICATOR` work), the navigation bar becomes a `QWidget`, its
  settings dialog a `QDialog`.
- **NppExec**: the console needs `QProcess` in place of the Windows pipes; the script engine is portable.

In each case: replace `wchar_t` plugin strings by UTF-8 (`getName`, `_itemName`), `SendMessage` by `_nppSend`, the
`.rc` dialogs by Qt widgets, `LoadImage` icons by image files, and export `getAbiVersion`.
