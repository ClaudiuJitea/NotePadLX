# caddytoolsNotePadLX — CADdyTools for NotePadLX

A C++/Qt rewrite of [CADdyTools](https://github.com/MarioRosi/CADdyTools) 1.1.3.7 by Mario Rosenbohm (C#, GPL v2):
tools for the CADdy coordinate and measurement text files used in surveying.

## Menu (Plugins › CADdyTools)

The items work on the current file. Whether it holds coordinates or measurements is decided from its first line,
each time a file is activated, and only the matching items are enabled.

- **Coordinates** (`pointnumber east north elevation [code [description]]`): format to CADdy (the fixed columns
  of the settings), format to Excel (tab separated, decimal comma), sort by point number, east, north, elevation
  or code, rotate the coordinates around a point (the direction point gets the bearing entered, in gon), translate
  them (the selected lines, or all), transform them (4 parameters, from the points common to a source and a
  destination file, with residuals and sigmas; the other source points are added to the destination, or to a new
  `<source>_WORLD` file), polar values between two points (bearing, horizontal length, height difference, 3D
  distance, slope) and compare two coordinate files (epochs). Transform and compare need exactly two open files.
- **Measurements** (station lines `-name instrument-height code`, then target lines
  `name horizontal-angle distance zenith-angle reflector-height code`): format to CADdy, Excel or CAPLAN (one
  station line per station name), and set the instrument / reflector heights.
- **change CADdy-code**: by point name or by old code. Names and codes accept `*` (all), `*12` (ends with),
  `12*` (starts with) or a regular expression.
- **Settings**: the CADdy column layout (column, start, length, decimals), the decimal separator and upper-case
  point names.

The tools are docking panels. The texts are English, or German when NotePadLX runs in German
(`CADdyTools_Lang.ini`, next to the plugin).

## Settings

`CADdyTools.ini` in the plugins configuration folder, with upstream's sections (`All`, `coord`, `measure`) and keys.

## Differences from the Windows plugin

- The rewritten file keeps its end-of-line mode (upstream converts it to CR LF).
- "change code" by old code sets the new code (upstream passed the old code twice). "set default" fills in the
  default values (upstream reloaded the saved ones). With no selection, setting a code by point name changes every
  matching point.
- The language follows NotePadLX's localization file (german.xml → German).
- Panels are hidden, not destroyed, when the current file no longer fits them. No tab icons.

## About

Plugins › CADdyTools › About ... shows *caddytoolsNotePadLX*, this folder as its home page, and the credit to the
original.

## Licence

GNU General Public License v2 (see LICENSE), as upstream.
