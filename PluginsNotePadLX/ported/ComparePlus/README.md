# ComparePlus for NotePadLX

A port of [ComparePlus](https://github.com/pnedev/comparePlus) 3.0.0 by Pavel Nedev (GPL-3.0-or-later; based on the
Compare plugin by Ty Landercasper and Jean-Sébastien Leroy). It compares two files side by side in the two views.
It also replaces the old **Compare** plugin, which is built from the same sources.

## Menu

- **Set as First to Compare**, **Compare**, **Compare Selections**, **Find Unique Lines** (in selections too).
- **Diff since last Save**, **Compare file/selection to Clipboard**, **SVN Diff**, **Git Diff** (the version in
  the index), **Git Diff since Commit** (a commit, branch or tag).
- **Clear Active Compare**, **Clear All Compares**.
- Navigation: first, previous, next and last diff block; previous and next diff in a changed line.
- **Active Compare Summary**, plus copy, delete or bookmark the visible lines.
- **Generate Patch**, **Apply Patch on current file**, **Revert Patch on current file**.
- **Compare Options**: detect moves, sub-block diffs, sub-line moves and character diffs; ignore folded or hidden
  lines, empty lines, case, line endings, changed spaces or all spaces, or the parts of lines that match a regex
  (or compare only those parts).
- **Use Bookmarks as Manual Sync Points**, **Diffs Visual Filters** (hide matches, added, removed, changed or moved
  lines; show only the compared selections), **Navigation Bar**, **Auto Re-Compare on Change**, **Settings**, and
  **Help / About**.

The toolbar buttons use NotePadLX's line icons, which follow the theme of the app.

## Settings

`<plugins config dir>/ComparePlus.ini`. It has the same sections and keys as upstream, including the colors and the
regex history. The interface language follows NotePadLX's, using the files in `localization/`.

## Linux differences

- Git runs through the `git` command (upstream links libgit2). The Git items are disabled when `git` is not on the
  PATH.
- SVN reads the working copy's `.svn/wc.db` through the system `libsqlite3.so.0`, read-only. Upstream bundles SQLite.
- NotePadLX's tab bars always have one row, so upstream's switch between multi-line and single-line tabs does
  nothing here.
- Upstream renames tabs: the first file's " ** New/Old to Compare" mark, the "Last Save" / "Git" / "SVN" names of
  temporary files, and the " - Outdated" mark. Here the tab texts are left alone: the first file's mark shows in
  the status bar, and a temporary file's name already says what it is (`name_LastSave1.ext`).
- Upstream flashes the window frame when navigation wraps around. Here the window asks for attention
  (`QApplication::alert`).
- Temporary files go in the system temporary folder (`$TMPDIR` or `/tmp`).
- The color settings use color buttons (a color dialog) in place of upstream's color drop-down lists.

## Fixes over upstream

- **Ignore changed spaces** no longer reads before the start of a line that holds only blanks.

## Third-party code

Boost.Regex (Boost Software License, standalone and header-only) and nlohmann/json (MIT), both bundled with
upstream.
