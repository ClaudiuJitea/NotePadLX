# jsontoolsNotePadLX — JSON Tools for NotePadLX

A C++/Qt rewrite of [JsonTools](https://github.com/molsonkiko/JsonToolsNppPlugin) 8.6.0.6 by Mark Johnston Olson
(C#, Apache License 2.0). The JSON parser and linter, the formatters, the INI file parser and the YAML dumper are
ported line by line. The port matches upstream's own tests for the linter (all 72 cases), paths, INI files and YAML.
The only YAML differences are the cases upstream itself marks as known bugs.

RemesPath, the JSON schema tools, random JSON and the CSV conversion are ported too. They pass the 1569 cases taken
from upstream's own test sources (`tests/cases.json`), which **Run tests** runs again on your machine. The
[RemesPath documentation](https://github.com/molsonkiko/JsonToolsNppPlugin/blob/main/docs/RemesPath.md) of the original
applies.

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
  as JSON, JSON Lines, INI or plain text (REGEX mode).
  - The box at the top takes a **RemesPath query**: Ctrl+Enter or **Submit query** runs it, and the tree shows the
    result. A query with an assignment, such as `@[:].n = @ * 2`, changes the document. With remembered selections it
    runs on each of them.
  - **Save query result** opens the result in a new document. **Query to CSV** makes a table of it.
    **Find/replace** writes find and replace queries for you.
  - Keys: Enter or Space opens and closes a node, Ctrl+Up goes to its parent, Ctrl+Down to its last child, Escape
    back to the text.
  - Right-click menu: value, key/index or path to the clipboard (JavaScript, Python, RemesPath or the
    `path_separator` style); expand or collapse all subtrees; select this; sort array; select all children; make this visible.
- **Get JSON from files and APIs** (Ctrl+Alt+Shift+G): reads the JSON files of a folder that match the patterns, or
  requests http/https addresses, and collects all of it in one JSON object. Nothing is sent before you press **Send
  API requests**.
- **Sort arrays:** by value, as text, by a key or index, by a query, or shuffled.
- **Settings** (Ctrl+Alt+Shift+S): every setting of upstream, by category, with its description.
- **Validate JSON against JSON schema**, **Generate schema from JSON**, **Generate random JSON from schema**.
- **Validate files with JSON schema if name matches pattern:** opens `schemasToFnamePatterns.json`, which says which
  schema checks which files when they are opened. It takes effect when it is saved.
- **Run tests:** runs upstream's test cases and lists the results in a new document.
- **About**.
- **See most recent syntax errors in this file:** a panel with severity, description and position. Clicking a row
  goes to the error. Enter refreshes, Escape returns to the editor, and typing a letter jumps to the next error that
  starts with it. Right-click: **Refresh with current errors**, **Export to JSON**.
- **JSON to YAML:** writes YAML to a new file, after upstream's warning about its known bugs.
- **Parse JSON Lines document**, **Array to JSON Lines**.
- **Dump selected text as JSON string(s)**, **Dump JSON string(s) as raw text**.
- **Open tree for INI file:** parses an INI file into the tree viewer. Pretty-printing it then rewrites the INI file.
- **Regex search to JSON:** turns the matches of a regular expression, or a CSV document, into JSON in the tree.
- **Get recent RemesPath queries:** opens the last 16 queries.

The parser reads JSON, JSON5, JSON with comments, JSON Lines and much broken JSON. Each deviation is logged at the
level of the specification that allows it: STRICT, OK, NAN_INF, JSONC, JSON5, BAD or FATAL. With `auto_validate`,
`.json`, `.jsonc`, `.jsonl` and `.json5` files are parsed again after `inactivity_seconds_before_parse` seconds
without edits.

## Settings

The settings file is `JsonTools/JsonTools.ini` in the plugins configuration folder, in upstream's format. It starts
with `; JsonTools settings file`. There is one section per category; within each section the keys are sorted, and
each key follows its description as `;` lines. Values are written as .NET writes them (`True`, `False`, enum names).

The other files of that folder are upstream's too: `recentRemesPathQueries.json5`, `schemasToFnamePatterns.json`,
`JsonTools directories visited.txt` and `JsonTools urls queried.txt`.

## Differences from the Windows plugin

- Documents are taken to be UTF-8. Node positions are UTF-8 byte offsets, as upstream.
- Pretty-printed and dumped text uses the document's end of line (upstream always uses CRLF).
- There is one tree viewer panel. It shows the tree of the current file when that file has one (upstream gives
  each file its own panel). Its title is "Json Tree View - <file name>".
- "Key/index to clipboard" and "Path to clipboard" in the tree's menu are submenus only.
- Tree node images are drawn by the port. The default `tree_view_font_size` (7.8) keeps the desktop's font size.
- No toolbar buttons (`toolbar_icons` is kept). English only. The About box is the shared NotePadLX one.
- `schemasToFnamePatterns.json` is only written when it does not exist, and never rewritten at exit.
- The results of "Get JSON from files and APIs" are shown in the same tree panel. A file that cannot be read is listed
  with the errors. In a search pattern, both `/` and `\` stand for the `/` of Linux paths.
- "Run tests" covers the engine, not upstream's user interface tests, benchmarks and tests that call APIs.
