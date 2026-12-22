# NppEventExec for NotePadLX

A C++/Qt rewrite of [NppEventExec](https://github.com/MIvanchev/NppEventExec) 0.9.0 by Mihail Ivanchev (GPL-3.0),
whose upstream is written in C for Win32. It runs NppExec scripts on editor events. A rule names an event, a regular
expression and an NppExec command. When the event fires for a document whose full path matches the expression, the
command runs. NppExec must be installed too.

## Menu

- **Edit rules...**: the rule list.
  - The toolbar moves a rule up or down, and adds, copies, removes or edits rules. Double-click or Enter also edits
    a rule, and Delete removes it.
  - **Save** writes the list. If rules are still queued, it first waits for them, or until you abort them.
  - **Reset** reverts all unsaved changes.
  - Each rule has: **Name**, **Event** (one of upstream's 25 `NPPN_*` events), **Regex**, **NppExec command** (a saved
    NppExec script or the path of a script file), **Enabled?** and **Run in the foreground (block UI)?**.
  - The rule editor shows upstream's errors:
    - an empty name or command;
    - leading spaces in a name or command, or trailing spaces in a name;
    - an invalid regular expression.
- **Execution queue...**: the queued rules, with their state (Queued, Waiting, Executing). You can abort any of them
  except the one NppExec is running.
- **About...**

## How rules run

These work as in upstream:

- Each matching rule is queued and sent to NppExec in turn, with two arguments: the buffer ID in `$(ARGV[1])` and
  the file path in `$(ARGV[2])`.
- A foreground rule opens the queue dialog, which blocks the editor until that rule has finished.
- When NotePadLX closes, it waits for the queued rules.

## Settings

The rules are kept in `<plugins config dir>/NppEventExec_rules.csv`, in upstream's format:

- a header row, then one row per rule: `Event,Enabled?,Name,Regex,Command,Background?`;
- UTF-8 with CRLF line endings;
- the text fields are quoted;
- the booleans are written `yes`/`no`, and also read as `0`/`1`, `on`/`off` and `true`/`false`.

A rules file from Windows can be copied over as it is, but its paths and regular expressions need Linux paths.

## Linux differences

- Regular expressions use QRegularExpression (PCRE2) in place of boost::wregex. They must match the whole path and
  are case-sensitive, as in upstream; on Linux, paths are case-sensitive too.
- NppExec is reached as `NppExec.so` in place of `NppExec.dll`.
- The rules file is saved atomically with QSaveFile. Upstream wrote it to the temp folder, then copied it over the
  rules file. Rules files with LF-only line endings are read as well.
- The queue dialog has no "<< Basic" button, which upstream always kept disabled.
- If the rules file cannot be read, the menu commands show the error. Upstream greyed them out.
