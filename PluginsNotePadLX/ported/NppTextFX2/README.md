# NppTextFX2 for NotePadLX

A port of [NppTextFX2](https://github.com/rainman74/NPPTextFX2) 3.0.0 (TextFX by Chris Severance, adapted to
Notepad++ v8+ by Karlheinz Graf; GPL-3.0). It performs a variety of common conversions on selected text.

The text tools are upstream's code (`upstream/NPPTextFX.cpp`, the case tables, the transforms, MicroXML and the
Find/Replace dialog procedure), unchanged except where Linux needs it. The Win32 calls go through a small shim
(`upstream/nplx/`); menus, clipboard, folders and the Find/Replace dialog are Qt (`NplxTextFX.cpp`).

## Menus

As upstream, the items leave the Plugins menu: a **TextFX** menu goes on the menu bar before Plugins, with the plain
items (quotes, escapes, case, zap) and the submenus **TextFX Edit**, **TextFX Convert**, **TextFX Insert**,
**TextFX Tools**, **TextFX Viz Settings** and **TextFX Settings**. **TextFX Quick** (Find/Replace Ctrl+R, matching
brace Ctrl+B, mark word...) and **TextFX Viz** (show/hide lines) go on the menu bar too, or inside TextFX when
*Move quick menus out of 'Plugins' menu* is off.

Some of the tools: convert quotes, escape/unescape, UPPER/lower/Proper/sentence case, line up by a character,
rewrap, sort lines (case sensitive or not, at a column, ascending or descending, unique), fill down, insert line
numbers, decimal/hex/octal/binary conversions, encode HTML and strip tags, ROT13, word count, add up numbers, date and
time insertion, show and hide lines (Viz).

## Settings

`<plugins config dir>/NppTextFX.ini`, with upstream's sections and keys ([Settings], [Viz], [FindReplace]).
Temporary files go in `<plugins config dir>/NppTextFX`.

## Differences from the Windows plugin

- No subclassing of the editor window (upstream used it only to redirect Go to matching brace).
- Text is UTF-8; "ANSI" tools work on the bytes as upstream did with the code page.
- The clipboard is UTF-8 text; a rectangular selection uses Scintilla's Qt marker.
- The Find/Replace dialog keeps its Qt layout (no saved size or maximized state); Load and Save answer "This key
  doesn't work yet!", as upstream's release build does.
- Caps Lock reads as off where TextFX checks it.
- HTML Tidy (TidyDLL) is not included.
- The About box is the NotePadLX one.
