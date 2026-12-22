# jsontoolsNotePadLX — JSON Tools for NotePadLX

A C++/Qt rewrite of [JsonTools](https://github.com/molsonkiko/JsonToolsNppPlugin) 8.6.0.6 by Mark Johnston Olson
(C#, Apache License 2.0). The JSON parser and linter, the formatters, the INI file parser and the YAML dumper are
ported line by line. The port matches upstream's own tests for the linter (all 72 cases), paths, INI files and YAML.
The only YAML differences are the cases upstream itself marks as known bugs.

This is the first part of the rewrite. Still to come: RemesPath queries, JSON schema validation and generation,
random JSON, sorting arrays, "Get JSON from files and APIs", "Regex search to JSON" and the test runner.

## Menu (Plugins › JsonTools)

- **Documentation:** opens this page.
- **Pretty-print current JSON file** (Ctrl+Alt+Shift+P), **Compress current JSON file** (Ctrl+Alt+Shift+C): the
  whole document, or each selection on its own. A selection is remembered, so the next command finds it again. With
  `remember_comments`, comments are kept.
- **Path to current position** (Ctrl+Alt+Shift+L): copies the path of the JSON node at the caret, in the `key_style`
  (or `path_separator`) style, for example `.a[1][`b c`]`.
- **Select every valid JSON in selection:** selects each JSON element that starts with one of
  `try_parse_start_chars`.
- **Check JSON syntax now:** parses the document. The status bar shows its kind (`JSON`, `JSON5`,
  `JSON with comments`, ..., and the number of errors). It offers to show the errors.
- **Open JSON tree viewer** (Ctrl+Alt+Shift+J): a panel with the document as a tree. Children are added when a node
  is opened. Selecting a node moves the caret there and shows its path. **Refresh** re-parses. The mode box parses
  as JSON, JSON Lines or INI.
  - Right-click menu: value, key/index or path to the clipboard (JavaScript, Python, RemesPath or the
    `path_separator` style); expand or collapse all subtrees; select this; select all children; make this visible.
- **Settings** (Ctrl+Alt+Shift+S): every setting of upstream, by category, with its description.
- **About**.
- **See most recent syntax errors in this file:** a panel with severity, description and position. Clicking a row
  goes to the error. Enter refreshes, Escape returns to the editor, and typing a letter jumps to the next error that
  starts with it. Right-click: **Refresh with current errors**, **Export to JSON**.
- **JSON to YAML:** writes YAML to a new file, after upstream's warning about its known bugs.
- **Parse JSON Lines document**, **Array to JSON Lines**.
- **Dump selected text as JSON string(s)**, **Dump JSON string(s) as raw text**.
- **Open tree for INI file:** parses an INI file into the tree viewer. Pretty-printing it then rewrites the INI file.

The parser reads JSON, JSON5, JSON with comments, JSON Lines and much broken JSON. Each deviation is logged at the
level of the specification that allows it: STRICT, OK, NAN_INF, JSONC, JSON5, BAD or FATAL. With `auto_validate`,
`.json`, `.jsonc`, `.jsonl` and `.json5` files are parsed again after `inactivity_seconds_before_parse` seconds
without edits.

## Settings

The settings file is `JsonTools/JsonTools.ini` in the plugins configuration folder, in upstream's format. It starts
with `; JsonTools settings file`. There is one section per category; within each section the keys are sorted, and
each key follows its description as `;` lines. Values are written as .NET writes them (`True`, `False`, enum names).
The settings of the commands not yet ported are kept.

## Differences from the Windows plugin

- Documents are taken to be UTF-8. Node positions are UTF-8 byte offsets, as upstream.
- Pretty-printed and dumped text uses the document's end of line (upstream always uses CRLF).
- There is one tree viewer panel. It shows the tree of the current file when that file has one (upstream gives
  each file its own panel). Its title is "Json Tree View - <file name>".
- "Key/index to clipboard" and "Path to clipboard" in the tree's menu are submenus only.
- Tree node images are drawn by the port. The default `tree_view_font_size` (7.8) keeps the desktop's font size.
- No toolbar buttons (`toolbar_icons` is kept). English only. The About box is the shared NotePadLX one.
