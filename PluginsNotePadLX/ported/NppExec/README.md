# NppExec for NotePadLX

A port of [NppExec](https://github.com/d0vgan/nppexec) 0.8.12.1 by Vitaliy Dovgan (GPL-3.0-or-later). It adds a
Console dock that runs programs and NppExec scripts. Scripts have variables, conditions, editor and Scintilla
messages, output filters and highlighting. Saved scripts can be added to the Macros menu.

The script engine, the Console's logic, the options and the plugin messages are upstream's code, unchanged except
where Linux needs it. The Win32 calls go through a small shim (`upstream/nplx_win32.*`). The dialogs and the
Console's widgets are Qt (`upstream/NplxDialogs.cpp`, `upstream/NplxConsole.cpp`).

## Menu

- **Execute NppExec Script...** (an editor for scripts, which can be saved by name), **Execute Previous NppExec
  Script**, **Execute Selected Text**, **Execute Clipboard Text**.
- **Show NppExec Console**, **Toggle NppExec Console** (between the Console and the editor), **Go to next error**,
  **Go to previous error**.
- **Console Commands History**, **Console Output...** (the encodings), **No internal messages**, **Save all files on
  execute**, **Follow $(CURRENT_DIRECTORY)**.
- **Console Output Filters...** (filter, replace and highlight), **Advanced Options...** (options and the saved
  scripts added to the menu), **Change Console Font...**, **Change Execute Script Font...**.
- **Help/Manual**, **Help/Docs...**, **Help/About...**.

The toolbar button uses NotePadLX's line icon, which follows the theme of the app.

## Settings

The files are kept in `<plugins config dir>`, with upstream's names and formats:

- `NppExec.ini`: the options, with upstream's sections and keys.
- `npes_saved.txt`: the saved scripts.
- `npec_cmdhistory.txt`: the command history.

The text files are written as UTF-16LE with a BOM, like upstream does. UTF-8 and ANSI files can be read too.

## Linux differences

- Programs are started with `fork`/`exec`, with their output read through pipes. The **pseudo console** option
  (`ChildProcess_PseudoConsole`) runs them in a pty instead, with echo off and the input ending in `\r`.
- A command line is split into arguments as a shell would: blanks separate them, and `"..."` and `'...'` group them.
  With `ChildProcess_RunPolicy=2`, the line runs through the shell: `%COMSPEC%` when it is set, otherwise
  `/bin/sh -c`. Upstream's `/C` switch becomes `-c`. Policy 1 (try `%PATHEXT%`) works like 0, since Linux has no
  `%PATHEXT%`.
- Each program starts in its own process group. Ctrl-Break and Ctrl-C send it SIGINT, and "WM_CLOSE" sends SIGTERM.
  `TerminateProcess` becomes SIGKILL. **Kill process tree** sends SIGKILL to the whole group when the program
  ends.
- The console encodings are called "System locale (ANSI)", "System locale (OEM)" and "UTF-8". The default is UTF-8.
- Paths that NppExec builds with `\` are read as `/` paths. This applies to its file functions and to the Notepad++
  messages that take a file name.
- The Console is a Qt widget in a dock. Its find bar, check boxes, keys, colours, fonts and word wrap work as
  upstream's. "Hide toggled Console" sets the floating Console's opacity.
- **$(CURRENT_WORKSPACE_ITEM)** and **$(WORKSPACE_ITEM_ROOT)** are empty: NotePadLX has no "Folder as Workspace"
  panel to ask.
- Help files open with the desktop's application for them. Upstream opens `.chm` files with HtmlHelp. The text docs
  are in `doc/NppExec/`, next to the plugin.
- Script files are watched with inotify.
- The constants of `set ~` math (`NPPM_*`, `SCI_*`, `IDM_*`) are read from NotePadLX's own headers, installed in
  `NppExec/` next to the plugin. Upstream ships Notepad++'s headers there.
- `set ~ strtohex` and `set ~ hextostr` work on the 4-byte characters of Linux (`wchar_t`). Upstream uses 2-byte
  UTF-16 units.
- Running scripts and programs are ended when NotePadLX closes (NPPN_SHUTDOWN). Upstream does this when its window
  procedure gets WM_CLOSE.
