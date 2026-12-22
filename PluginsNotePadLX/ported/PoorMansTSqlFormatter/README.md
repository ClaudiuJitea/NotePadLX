# poormanstsqlformatterNotePadLX — Poor Man's T-Sql Formatter for NotePadLX

A C++/Qt rewrite of the Notepad++ plugin of [Poor Man's T-SQL Formatter](https://github.com/TaoK/PoorMansTSqlFormatter)
1.6.16 by Tao Klerks (C#, AGPL v3). The tokenizer, parser and formatters are ported line by line. The port gives the
same output as upstream for every expected-output file in upstream's test data.

## Menu (Plugins › Poor Man's T-Sql Formatter)

- **Format T-SQL Code:** formats the selection. With no selection it formats the whole document, and the caret moves
  to the same relative place. If the code has parse errors, it asks whether to apply the formatting anyway. Applied
  output then starts with `--WARNING! ERRORS ENCOUNTERED DURING SQL PARSING!`.
- **T-SQL Formating Options...** (upstream's spelling):
  - Checkboxes: expand comma lists, IN lists, boolean expressions, CASE statements and BETWEEN conditions; trailing
    commas; a space after an expanded comma; break JOIN ON sections; uppercase keywords; standardize keywords
    (`JOIN` → `INNER JOIN`, `INTEGER` → `INT`, ...).
  - Fields: the indent string (`\t` for a tab, `\s` for a space), spaces per tab, max line width, and the line breaks
    between statements and between clauses.
  - Buttons: **Save**, **Cancel**, **Reset** (shows the defaults without saving them) and **About...**.

Comments containing `[noformat]` ... `[/noformat]` leave the code between them as it is. `[minify]` ... `[/minify]`
compresses the code between them.

## Settings

The settings file is `Poor Man's T-Sql Formatter.ini.xml` in the plugins configuration folder, in upstream's format:
`<Settings><Setting name="...">value</Setting></Settings>`. The options are in `OptionsSerialized`, as
`key=value` pairs for the options that differ from the defaults. Older files without that setting are read from the
individual settings (`ExpandCommaLists`, `IndentString`, ...).

## Differences from the Windows plugin

- Line breaks in the formatted code follow the document's end of line (upstream always uses CRLF).
- Replacing the whole document is one undo action.
- English only (upstream also has French and Spanish). The About box is the shared NotePadLX one.
- Upstream's SSMS hotkey settings (hidden in the Notepad++ plugin) and HTML output are not included.
