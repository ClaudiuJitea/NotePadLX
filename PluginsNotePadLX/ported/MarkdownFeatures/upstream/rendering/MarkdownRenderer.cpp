#include "rendering/MarkdownRenderer.h"

#include "core/DocumentStats.h"
#include "core/Strings.h"

// NPLX: rendered by Qt (QTextDocument's GitHub Markdown), upstream by cmark-gfm
#include <QRegularExpression>
#include <QString>
#include <QTextDocument>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>

namespace nmf {
namespace {

std::string FileUriFromDirectory(const std::wstring& sourcePath) {
    if (sourcePath.empty()) {
        return {};
    }
    std::filesystem::path path(sourcePath);
    const auto directory = path.has_parent_path() ? path.parent_path() : path;
    auto native = directory.wstring();

    std::string uri = WideToUtf8(native);
    if (uri.empty()) {
        return {};
    }
    if (uri.back() != '/') {
        uri.push_back('/');
    }
    return "file://" + uri; // NPLX: an absolute path starts with '/'

}

// NPLX: the headings get their anchors in order (Qt's HTML has no source positions)
std::string AddHeadingAnchors(std::string body, const MarkdownOutline& outline) {
    size_t searchFrom = 0;
    for (const auto& heading : outline.Headings()) {
        const std::string openTag = "<h" + std::to_string(heading.level);
        auto position = body.find(openTag, searchFrom);
        while (position != std::string::npos && position + openTag.size() < body.size()
               && body[position + openTag.size()] != ' ' && body[position + openTag.size()] != '>') {
            position = body.find(openTag, position + 1);
        }
        if (position == std::string::npos) {
            continue;
        }
        const std::string idAttribute = " id=\"" + EscapeHtmlText(heading.anchorId) + "\"";
        body.insert(position + openTag.size(), idAttribute);
        searchFrom = position + openTag.size() + idAttribute.size();
    }
    return body;
}

// what is between <body ...> and </body>
std::string BodyOf(const std::string& html) {
    const auto open = html.find("<body");
    if (open == std::string::npos) {
        return html;
    }
    const auto start = html.find('>', open);
    const auto end = html.rfind("</body>");
    if (start == std::string::npos || end == std::string::npos || end < start) {
        return html;
    }
    return html.substr(start + 1, end - start - 1);
}

}  // namespace

std::string EscapeHtmlText(const std::string& text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (const char ch : text) {
        switch (ch) {
            case '&':
                escaped += "&amp;";
                break;
            case '<':
                escaped += "&lt;";
                break;
            case '>':
                escaped += "&gt;";
                break;
            case '"':
                escaped += "&quot;";
                break;
            case '\'':
                escaped += "&#39;";
                break;
            default:
                escaped.push_back(ch);
                break;
        }
    }
    return escaped;
}

RenderedMarkdown MarkdownRenderer::Render(const std::string& markdownUtf8, const std::wstring& sourcePath) const {

    // YAML frontmatter would render as a broken thematic break / setext mess.
    // Blank those lines (keeping the line count identical so data-sourcepos
    // stays aligned with the editor) and show the raw text in a collapsible
    // block instead.
    std::string frontmatterText;
    std::string parseInput = markdownUtf8;
    {
        const auto lines = SplitLines(markdownUtf8);
        const auto frontmatter = DetectFrontmatter(lines);
        if (frontmatter.present) {
            std::string blanked;
            std::string raw;
            for (int index = 0; index < static_cast<int>(lines.size()); ++index) {
                const bool inFrontmatter = index <= frontmatter.endLine;
                if (inFrontmatter && index > 0 && index < frontmatter.endLine) {
                    raw += lines[static_cast<size_t>(index)];
                    raw += '\n';
                }
                if (index > 0) {
                    blanked += '\n';
                }
                if (!inFrontmatter) {
                    blanked += lines[static_cast<size_t>(index)];
                }
            }
            frontmatterText = raw;
            parseInput = std::move(blanked);
        }
    }

    QTextDocument rendered;
    rendered.setMarkdown(QString::fromUtf8(parseInput.data(), static_cast<qsizetype>(parseInput.size())),
        QTextDocument::MarkdownDialectGitHub);
    std::string body = BodyOf(rendered.toHtml().toStdString());
    const auto outline = MarkdownOutline::Parse(parseInput);
    body = AddHeadingAnchors(std::move(body), outline);
    if (!frontmatterText.empty()) {
        body = "<details class=\"nmf-frontmatter\"><summary>Front matter</summary><pre>" + EscapeHtmlText(frontmatterText) + "</pre></details>\n" + body;
    }
    return {body, BuildDocument(body, sourcePath), outline};
}

void MarkdownRenderer::SetTheme(std::string theme) {
    if (theme == "light" || theme == "dark") {
        theme_ = std::move(theme);
    } else {
        theme_ = "auto";
    }
}

void MarkdownRenderer::SetCustomCss(std::string cssUtf8) {
    customCss_ = std::move(cssUtf8);
}

std::string MarkdownRenderer::BuildDocument(const std::string& bodyHtml, const std::wstring& sourcePath) const {
    static const char kBaseCss[] = R"(
body {
  box-sizing: border-box;
  max-width: 980px;
  margin: 0 auto;
  padding: 28px 36px 64px;
  font-family: system-ui, "Noto Sans", "DejaVu Sans", sans-serif;
  font-size: 15px;
  line-height: 1.55;
  color: #202124;
  background: #ffffff;
}
h1, h2, h3, h4 { line-height: 1.25; margin: 1.25em 0 .55em; }
h1 { border-bottom: 1px solid #d7dce2; padding-bottom: .25em; }
pre, code { font-family: "DejaVu Sans Mono", "Noto Mono", monospace; }
pre { overflow: auto; padding: 12px 14px; background: #f5f7f9; border: 1px solid #d7dce2; border-radius: 6px; }
code { background: #f5f7f9; padding: .1em .3em; border-radius: 4px; }
pre code { padding: 0; background: transparent; }
table { border-collapse: collapse; width: 100%; margin: 1em 0; }
th, td { border: 1px solid #d7dce2; padding: 6px 9px; }
blockquote { margin-left: 0; padding-left: 1em; border-left: 4px solid #c7ced8; color: #555; }
img { max-width: 100%; height: auto; }
a { color: #0b57d0; }
li.task-list-item { list-style-type: none; }
li.task-list-item input[type="checkbox"] { margin: 0 .45em .1em -1.35em; vertical-align: middle; }
section.footnotes { margin-top: 2em; padding-top: .75em; border-top: 1px solid #d7dce2; font-size: .92em; }
details.nmf-frontmatter { margin: 0 0 1.25em; padding: .4em .8em; background: #f5f7f9; border: 1px solid #d7dce2; border-radius: 6px; font-size: .9em; }
details.nmf-frontmatter summary { cursor: pointer; color: #555; }
details.nmf-frontmatter pre { margin: .5em 0 .25em; border: none; background: transparent; padding: 0; }
.hljs-comment, .hljs-quote { color: #6a737d; }
.hljs-keyword, .hljs-selector-tag, .hljs-subst { color: #d73a49; }
.hljs-string, .hljs-attr, .hljs-regexp, .hljs-addition { color: #032f62; }
.hljs-number, .hljs-literal, .hljs-variable, .hljs-template-variable { color: #005cc5; }
.hljs-title, .hljs-name, .hljs-section, .hljs-selector-id { color: #6f42c1; }
.hljs-built_in, .hljs-type, .hljs-class .hljs-title { color: #e36209; }
.hljs-meta, .hljs-symbol, .hljs-bullet { color: #22863a; }
.hljs-emphasis { font-style: italic; }
.hljs-strong { font-weight: bold; }
)";
    static const char kDarkCss[] = R"(
body { color: #e6e6e6; background: #1f1f1f; }
a { color: #8ab4f8; }
pre, code { background: #2b2f36; }
th, td, h1, pre { border-color: #454b55; }
blockquote { border-left-color: #5f6670; color: #c8c8c8; }
section.footnotes { border-top-color: #454b55; }
details.nmf-frontmatter { background: #2b2f36; border-color: #454b55; }
details.nmf-frontmatter summary { color: #b8b8b8; }
.hljs-comment, .hljs-quote { color: #8b949e; }
.hljs-keyword, .hljs-selector-tag, .hljs-subst { color: #ff7b72; }
.hljs-string, .hljs-attr, .hljs-regexp, .hljs-addition { color: #a5d6ff; }
.hljs-number, .hljs-literal, .hljs-variable, .hljs-template-variable { color: #79c0ff; }
.hljs-title, .hljs-name, .hljs-section, .hljs-selector-id { color: #d2a8ff; }
.hljs-built_in, .hljs-type, .hljs-class .hljs-title { color: #ffa657; }
.hljs-meta, .hljs-symbol, .hljs-bullet { color: #7ee787; }
)";

    const auto baseUri = FileUriFromDirectory(sourcePath);
    std::string document;
    document.reserve(bodyHtml.size() + 8192);
    document += "<!doctype html><html><head><meta charset=\"utf-8\">";
    if (!baseUri.empty()) {
        document += "<base href=\"";
        document += EscapeHtmlText(baseUri);
        document += "\">";
    }
    document += "<style>\n";
    if (theme_ == "dark") {
        document += ":root { color-scheme: dark; }\n";
        document += kBaseCss;
        document += kDarkCss;
    } else if (theme_ == "light") {
        document += ":root { color-scheme: light; }\n";
        document += kBaseCss;
    } else {
        document += ":root { color-scheme: light dark; }\n";
        document += kBaseCss;
        document += "@media (prefers-color-scheme: dark) {\n";
        document += kDarkCss;
        document += "}\n";
    }
    if (!customCss_.empty()) {
        document += "/* user custom css */\n";
        document += customCss_;
        document += "\n";
    }
    document += "</style></head><body>";
    document += bodyHtml;
    document += "</body></html>";
    return document;
}

}  // namespace nmf
