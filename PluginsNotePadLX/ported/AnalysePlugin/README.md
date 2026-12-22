# analysepluginNotePadLX — AnalysePlugin for NotePadLX

A port to Linux/Qt of [AnalysePlugin](https://sourceforge.net/projects/analyseplugin) 1.14 by Mattes H. (GPL-3.0).

Searches for a whole list of patterns at once, for example in a log file. All matching lines go to a result window,
each pattern in its own colors.

## Menu (Plugins › AnalysePlugin)

- **Show Analyse Dialog:** shows or hides the pattern panel and the result window.
- **Add selection as patterns:** each selected line becomes a pattern.
- **Search now**.
- **Options...:** values for new patterns, bookmarks, automatic update, synchronized scrolling, the action on Enter,
  the font of the result.
- **Help...:** the About text, upstream's manual and its list of changes.

## The pattern panel

- Fill in the fields, then **Add** (a new pattern) or **Update** (the selected one). Search types: normal, escaped,
  regex, regex over several lines.
- The order matters: where two patterns match, the later one gives the color. **^** and **v** move a pattern; **Order**
  sorts the list or numbers it.
- A double click on a row switches its pattern on or off. The right-click menu does it for all patterns or for a group.
- **Load** and **Save** use upstream's XML files, also with the number of hits. Files can be dropped on the panel.
- Escape cancels a running search.

## The result window

- A double click goes to the line in the document.
- The right-click menu copies (also as rich text), finds in the result, writes each result to a file, saves it as rich
  text, and lists the patterns that match the line.

The settings are in `AnalysePlugin.ini` and the last patterns in `AnalysePlugin.xml`, with upstream's names. The
differences from upstream are listed at the top of `AnalysePlugin.cpp`.
