# csvvisualeditorNotePadLX — CSV Visual Editor for NotePadLX

A C++/Qt rewrite of [CSV Visual Editor](https://github.com/zzsolt/notepadplusplus-csv-visual-editor) 1.0.1 by
Zolnai Zsolt (C#, GPL v3). It shows the current document as a table in a docking window. You can search, filter,
sort and summarize the data, and edit cells and rows. Edits stay pending until **Apply** writes them to the document
as one undo action. Records you did not change keep their exact source text.

## Menu (Plugins › CSV Visual Editor)

- **Open Visual Table** (Alt+F10): shows or hides the table, docked on the right. Showing it reads the current
  document again, unless Edit mode is on.
- **Refresh Table**, **Filter and Sort**, **Column Summary**, **About**, **Cell details**.

## The window

- **Menus:** Table, Edit, View (Sort by, Diagnostics, Show spaces...), CSV (Delimiter, Header), Search and About.
- **Toolbars:**
  - Paste / Cut / Copy (spreadsheet tab-separated text), Source (selects the field in the editor).
  - Edit / Add Row / Delete Row / Transform (replace, trim, UPPERCASE or lowercase, with a preview).
  - Apply / Revert All and the pending-changes counter.
  - Cell details (exact text with `\t \r \n \uXXXX` notation), Show spaces (orange dots).
- **Delimiter:** Auto detect (comma, semicolon or tab, used only when the detection is reliable), Comma,
  Semicolon or Tab.
- **Header:** first row or none.
- **Reading:** a search bar (all columns or one), clicking a column header to sort (ascending, descending, then
  source order), a Diagnostics tab and a status line.
- **Limits:** 10,000 rows, 512 columns and 250,000 cells are shown. Edit mode needs the whole file without parse
  errors. The snapshot limit is 64 MiB.

## Differences from the Windows plugin

- Reading runs on the main thread.
- Apply writes UTF-8 documents only. Upstream also writes Windows-1250.
- Copied cells use LF between rows.
- The grid shows line breaks inside a cell as ↵. Edit multi-line values in Cell details.
- English only. The window follows the Qt palette.
- No toolbar icons.
