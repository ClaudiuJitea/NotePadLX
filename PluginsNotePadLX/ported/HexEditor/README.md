# hexeditorNotePadLX — HEX-Editor for NotePadLX

A port to Linux/Qt of [HEX-Editor](https://github.com/chcg/NPP_HexEditor) 0.9.14 by Jens Lorenz (GPL-2.0).

The hex view lies over the text of the document and edits it directly, so Undo and Redo work as usual.

## Menu (Plugins › HEX-Editor)

- **View in HEX** (Ctrl+Alt+Shift+H): switches the document between the text and the hex view.
- **Compare HEX:** marks the differences between the two documents shown in the two views (both in the hex view).
- **Clear Compare Result**.
- **Insert Columns...:** inserts columns filled with a pattern into every row.
- **Pattern Replace...:** fills the selection with a pattern.
- **Options...:** start layout, files that open in the hex view (by extension or share of control characters), colors
  and font.
- **Help...:** the About box.

## In the hex view

- Type hex (or binary) digits in the hex field, characters in the dump field. **Tab** switches between the two.
- Shift+arrows or the mouse select; with **Alt**, a block. A click on an address sets a bookmark.
- NotePadLX's shortcuts for cut, copy, paste, delete, select all, zoom, find, replace, go to and bookmarks work on the
  hex view. The same items clicked in the main menu work on the text underneath.
- The right-click menu has the clipboard commands, 8/16/32/64-bit items, binary, little-endian, the address width and
  the number of columns.

A UTF-16 document, one with a BOM or one in a character set is shown as the bytes of its file, and turned back into
text when the hex view is left. That empties the undo history.

The settings are in `HexEditor.ini`, with upstream's names. The differences from upstream are listed at the top of
`HexEditor.cpp`.
