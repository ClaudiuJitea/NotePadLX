// JSON Viewer (NPP-JSONViewer/JSON-Viewer), ported to NotePadLX. MIT License (see LICENSE).
// NPLX: the settings part of upstream Define.h (the TCHAR strings are in JSONViewer.cpp, UTF-8).
#pragma once

enum class LineEnding
{
    AUTO,
    WINDOWS,
    UNIX,
    MAC
};

enum class LineFormat
{
    DEFAULT,
    SINGLELINE
};

enum class IndentStyle
{
    AUTO,
    TAB,
    SPACE
};

struct Indent
{
    unsigned    len   = 4;
    IndentStyle style = IndentStyle::AUTO;
};

struct ParseOptions
{
    bool bIgnoreComment       = true;
    bool bIgnoreTrailingComma = true;
    bool bReplaceUndefined    = false;
};

struct Setting
{
    LineEnding   lineEnding = LineEnding::AUTO;
    LineFormat   lineFormat = LineFormat::DEFAULT;
    Indent       indent {};
    bool         bFollowCurrentTab = false;
    bool         bAutoFormat       = false;
    bool         bUseJsonHighlight = true;
    int          nTreeZoom         = 100;    // Tree view font zoom in percent (80..250)
    ParseOptions parseOptions {};
};
