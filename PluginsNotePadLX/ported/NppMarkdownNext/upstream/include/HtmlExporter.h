#pragma once
// NPLX: <windows.h> and the Win32 file and clipboard I/O removed (QSaveFile and QClipboard in NppMarkdownNext.cpp)
#include <string>
#include <vector>
#include "MarkdownParser.h"
#include "Config.h"

using PreviewTheme = ReaderTheme;

// NPLX: the HTML of one line of a fenced code block (the Qt preview colours it); null: escaped text, as upstream
extern std::wstring (*g_nplxCodeLineHtml)(const std::wstring& line, const std::wstring& language);

struct PreviewComponents {
    std::string fullHtml;
    std::string bodyHtml;
    std::string tocHtml;
};

class HtmlExporter {
public:
    static std::string GeneratePreviewHtml(
        const MarkdownDocument& doc,
        const std::wstring& title,
        PreviewTheme theme,
        float zoomLevel = 1.0f,
        bool isSyncEnabled = true,
        int darkModeOverride = 0,
        const std::wstring& beardedVariant = L""
    );

    static PreviewComponents GeneratePreviewComponents(
        const MarkdownDocument& doc,
        const std::wstring& title,
        PreviewTheme theme,
        float zoomLevel = 1.0f,
        bool isSyncEnabled = true,
        int darkModeOverride = 0,
        const std::wstring& beardedVariant = L""
    );

    static std::wstring ExportToHtml(const MarkdownDocument& doc, const std::wstring& title, PreviewTheme theme, const std::wstring& beardedVariant = L"");

    static std::wstring EscapeHtml(const std::wstring& str);
    static std::string EscapeHtmlUtf8(const std::string& str);
    static std::wstring InlinesToHtml(const std::vector<MarkdownSpan>& inlines);
    static std::wstring InlinesToPlainText(const std::vector<MarkdownSpan>& inlines);

    static std::wstring DocumentToPlainText(const MarkdownDocument& doc);
};

