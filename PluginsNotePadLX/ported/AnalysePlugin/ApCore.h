// AnalysePlugin for NotePadLX: the search patterns, their colors, the configuration files (AnalyseDoc XML) and the
// results of a search. From tclPattern, tclColor, FindConfigDoc, tclResult(List) and tclPatternList.
// Copyright (c) 2022 Matthias H. GPL v3 or later, see LICENSE.

#pragma once

#include <QString>
#include <QStringList>

#include <string>
#include <vector>

namespace ap
{

using Color = unsigned; // a COLORREF: 0xBBGGRR

constexpr int COLOR_COUNT = 30;
extern const char* const COLOR_NAMES[COLOR_COUNT];
extern const Color COLOR_VALUES[COLOR_COUNT];

QString colorName(Color c);             // "darkRed", or "#bbggrr"
Color colorFromName(const QString& s);  // black when unknown

enum SearchType { Normal, Escaped, Regex, RegexMultiline, SearchTypeCount };
enum SelectionType { SelectText, SelectLine, SelectionTypeCount };
extern const char* const SEARCH_TYPES[SearchTypeCount];
extern const char* const SELECTION_TYPES[SelectionTypeCount];

struct Pattern
{
	QString orderNum;
	bool doSearch = true;
	QString searchText;
	SearchType searchType = Normal;
	bool wholeWord = false;
	bool matchCase = false;
	Color color = 0;
	Color bgColor = 0xFFFFFF;
	bool hideText = false;
	SelectionType selection = SelectLine;
	QString comment;
	QString group;
	// not in the dialogs (as upstream); kept when a configuration file has them
	bool bold = false;
	bool italic = false;
	bool underlined = false;

	void setSearchType(const QString& s);
	void setSelection(const QString& s);
	bool operator==(const Pattern& o) const;
	bool sameSearch(const Pattern& o) const; // finds the same: no new search needed

	// "normal,false,false,true,false,black,line,white": the defaultOptions setting
	QString options() const;
	void setOptions(const QString& s);
};

// where a pattern was found; a match over several lines has one position for each of them
struct Position
{
	long long start;
	long long end;
	long long line;
};

struct Entry
{
	Pattern pattern;
	bool dirty = true; // to be searched
	std::vector<Position> found;
};
using Entries = std::vector<Entry>;

// an AnalyseDoc file; hits: with the number of matches of each searched pattern
bool readConfig(const QString& path, std::vector<Pattern>& patterns, QString* error);
bool writeConfig(const QString& path, const Entries& entries, bool hits);

// the text of an "escaped" search in UTF-8
std::string unescape(const QString& s);

// a history of a combo box in the settings: items separated by '|', a '|' in an item doubled
QString joinHistory(const QStringList& items);
QStringList splitHistory(const QString& s);

}
