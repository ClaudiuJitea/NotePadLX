# csvlintNotePadLX — CSV Lint for NotePadLX

A C++/Qt rewrite of [CSV Lint](https://github.com/BdR76/CSVLint/) 0.4.9.1 by Bas de Reuver (C#, GPL v3): syntax
highlighting of csv and fixed width files, one color per column, plus detection, validation and editing of the
data.

## The CSVLint language

The plugin adds the language *CSVLint* (Language menu), used for `.csv`, `.ssv`, `.tsv` and `.skv` files. Its
colors are in `CSVLint.xml` in the plugins configuration folder, written on first use with four presets (light
background colors, light foreground colors, dark pastel, dark neon); the active one is the light one, or dark neon
when NotePadLX is in dark mode. Settings › Highlighting rewrites the file with another preset (restart to see it).

The column separator, header, column widths and datatypes of every file are detected from its data, or read from
the file's section in a `schema.ini` next to it.

## Menu (Plugins › CSV Lint)

- **CSV Lint window**: the docking window. On the left the metadata of the current file (schema.ini syntax),
  editable; on the right the output. Buttons: Detect columns (automatically, or manually when *automatic* is off),
  Validate data (double-click an error line to go to it), Reformat (separator, datetime format, decimal separator,
  replace line breaks in values, align vertically, trim, quotes), Sort, Add column (pad, search and replace, split
  valid / invalid values, split on a character or a position, remove the column), Apply (save the metadata to
  schema.ini), Settings, Colors (toggle the CSVLint language).
- **Analyse data report**: per column, the datatypes, widths, ranges and the most frequent values, in a new tab.
- **Select columns**: a subset or a new order of the columns, or their distinct values with a count.
- **Convert data**: to SQL (MySQL / MariaDB, MS-SQL, PostgreSQL), XML, JSON or HTML.
- **Generate metadata**: schema.ini, W3C CSV schema JSON, a data dictionary csv, or a Python, R or PowerShell
  script that reads the file with its datatypes.
- **Settings**, **Documentation** (upstream's documentation in the browser), **About**.

## Settings

`CSV Lint.ini` in the plugins configuration folder, with upstream's sections and keys; the dialogs keep their last
used options in the `UserDialogs` section.

## Differences from the Windows plugin

- Generated texts use the new document's end of line (upstream: CR LF), and schema.ini is written with LF.
- XML values are escaped once (upstream escaped them twice); an HTML batch closes only its table; the PowerShell
  fixed width "skip lines" loop is written (upstream's code threw an error there).
- The lexer's settings belong to each document (upstream shared them between all documents).
- The settings dialog is a form instead of a .NET property grid. No toolbar or tab icons; the dialogs follow
  NotePadLX's theme.

## About

Plugins › CSV Lint › About shows *csvlintNotePadLX*, this folder as its home page, and the credit to the original.

## Licence

GNU General Public License v3 (see LICENSE), as upstream.
