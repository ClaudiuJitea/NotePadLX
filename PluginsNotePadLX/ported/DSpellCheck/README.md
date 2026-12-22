# DSpellCheck for NotePadLX

A port of [DSpellCheck](https://github.com/Predelnik/DSpellCheck) by Sergey Semushin: spell checking while you
type, with Hunspell (bundled) or GNU Aspell.

- Misspelled words are underlined in both views. Checking runs after a short delay when you type and when you scroll.
- Suggestions appear at the top of the editor's context menu (the default), or on a small button under the word.
  You can replace the word, use "Replace All", ignore it for the session, or add it to your dictionary.
- You can check several languages at once, choose which file types to check, and in source code limit checking to
  comments, strings and identifiers.
- You can download Hunspell dictionaries from the LibreOffice dictionaries on GitHub, or from any GitHub repository
  or local folder, and remove them again.

## Menu (Plugins > DSpellCheck)

- Spell Check Document Automatically (also a toolbar button)
- Find Next Misspelling / Find Previous Misspelling
- Change Current Language: the installed languages, Multiple Languages, Set Multiple Languages...,
  Download More Languages..., Remove Unneeded Languages...
- Additional Actions: Copy All Misspelled Words to Clipboard, Erase All Misspelled Words, Bookmark Lines with
  Misspelling, Replace with Topmost Suggestion, Ignore Word at Cursor, Show Suggestions Menu at Cursor, Reload
  Hunspell Dictionaries, Enable Debug Logging, Open Debug Log...
- Settings... (Simple and Advanced tabs, as upstream)
- Online Manual, About

Other plugins can still set the language, list the languages and turn checking on or off through
`NPPM_MSGTOPLUGIN` (`PluginMsg.h`: `DSPELLCHECK_SETLANG_MSG`, `DSPELLCHECK_GETLANGUAGELIST_MSG`,
`DSPELLCHECK_ENABLESPELLCHECK_MSG`).

## Dictionaries

- Hunspell, current user: `<plugins config>/Hunspell` (the default "User_Hunspell_Path", as upstream).
- Hunspell, all users: `/usr/share/hunspell` (the `hunspell-*` packages of the distribution). Upstream used
  `.\plugins\config\Hunspell`.
- User dictionaries (words you add) go next to the dictionaries as `<language>.usr`, or into one shared file when
  "Unified User Dictionary" is on.
- Aspell: `libaspell.so.15`, found by the dynamic loader, with the distribution's `aspell-*` dictionaries.

## Settings

`<plugins config>/DSpellCheck.ini`, section `[SpellCheck]`, with the same keys as upstream. The file is written as
UTF-8. A UTF-16 file copied from Windows is still read.

## Differences from the Windows plugin

- The Windows spell checker ("Native (Windows)") isn't available. Hunspell and Aspell are.
- FTP download addresses aren't supported, because Qt has no FTP client. GitHub repositories and local folders are.
  Connection Settings applies to the HTTP proxy.
- Windows window subclassing and the mouse hook are replaced by an application event filter. The suggestions are
  added to the editor's context menu before it opens. A menu opened with the mouse uses the word under the mouse,
  because Scintilla on Linux doesn't move the caret on a right click.
- The suggestion button is a child of the main window, so it can't extend beyond the window's edges.
- Downloading and removing dictionaries for all users needs write access to the system folder.
- The debug log is `$TMPDIR/DSpellCheck_Debug_Log.txt` (`/tmp` by default).
- The About box names the port, dspellcheckNotePadLX, links to its folder in the NotePadLX repository, and credits
  the original. It shows none of the original's logos.

## Licence

GPL-2.0-or-later, as upstream (`LICENSE`). Hunspell is under MPL 1.1/GPL 2.0/LGPL 2.1 (`hunspell/`).
