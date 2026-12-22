# csvqueryNotePadLX — CSV Query for NotePadLX

A C++/Qt rewrite of [CsvQuery](https://github.com/jokedst/CsvQuery) 1.2.1 by jokedst (C#, GPL v3): SQL queries on
CSV files. The current file is read into an SQLite database and the result of a query is shown in a grid.

## Menu (Plugins › CsvQuery)

- **Toggle CSV Query window** (Ctrl+Alt+C when free): the docking window. Opening it reads the current file. The
  separator, quotes, header row, fixed-width columns and W3C logs are detected. The file is the table `THIS`; every
  file read gets its own table `T1`, `T2`… Type a query and press Enter or **Execute**. **Read File** reads the
  current file again; when the separator can't be detected it asks for the settings. Earlier queries are offered as
  you type (`CsvQuery/querycache.txt` in the plugins configuration folder). Right-click the grid for **Copy**,
  **Copy with headers**, **Select All**, **Create new CSV...** (the result in a new tab, with the separator,
  quotes and header row you choose) and **Show row numbers**.
- **Manual parse settings**: read the file with the separator, comment character, quotes and header row you give.
- **List parsed files**: `SELECT * FROM sqlite_master`.
- **Settings**, **About**.

## Settings

`CsvQuery.ini` in the plugins configuration folder, with upstream's sections (General, Generation, SQL), keys,
values and comments. `Database` is `:memory:` or an SQLite file that other tools can open.

## Differences from the Windows plugin

- The system SQLite is used, so newer SQL (window functions etc.) works. MSSQL is not available (it needs SQL
  Server with Windows integrated security); choosing it reports an error and SQLite is kept.
- Reading and querying run on the main thread.
- "Create new CSV..." uses the new document's end of line, without a byte order mark.
- No toolbar or tab icons.

## About

Plugins › CsvQuery › About shows *csvqueryNotePadLX*, this folder as its home page, and the credit to the original.

## Licence

GNU General Public License v3 (see LICENSE), as upstream.
