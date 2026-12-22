#include "core/MarkdownOutline.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <vector>
#include <map>

namespace nmf {
namespace {

std::string TrimAscii(std::string value) {
    const auto begin = std::find_if_not(value.begin(), value.end(), [](unsigned char ch) { return std::isspace(ch) != 0; });
    const auto end = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) { return std::isspace(ch) != 0; }).base();
    if (begin >= end) {
        return {};
    }
    return std::string(begin, end);
}

// NPLX: a line scanner in place of cmark-gfm's parser: ATX and setext headings, outside fenced and indented code
// blocks, HTML comments and a YAML front matter, the heading text without its inline markup.

size_t Indent(const std::string& line) {
    size_t i = 0;
    while (i < line.size() && line[i] == ' ') {
        ++i;
    }
    return i;
}

bool IsBlank(const std::string& line) {
    return line.find_first_not_of(" \t") == std::string::npos;
}

// the fence characters of a ``` or ~~~ line, or empty
std::string FenceOf(const std::string& line) {
    const size_t indent = Indent(line);
    if (indent > 3 || indent >= line.size() || (line[indent] != '`' && line[indent] != '~')) {
        return {};
    }
    size_t end = indent;
    while (end < line.size() && line[end] == line[indent]) {
        ++end;
    }
    if (end - indent < 3 || (line[indent] == '`' && line.find('`', end) != std::string::npos)) {
        return {};
    }
    return line.substr(indent, end - indent);
}

// the level of a "===" (1) or "---" (2) underline, or 0
int SetextLevel(const std::string& line) {
    const size_t indent = Indent(line);
    if (indent > 3 || indent >= line.size() || (line[indent] != '=' && line[indent] != '-')) {
        return 0;
    }
    const char ch = line[indent];
    size_t i = indent;
    while (i < line.size() && line[i] == ch) {
        ++i;
    }
    if (!IsBlank(line.substr(i))) {
        return 0;
    }
    return ch == '=' ? 1 : 2;
}

bool IsThematicBreakOrListOrBlock(const std::string& line) {
    const size_t indent = Indent(line);
    if (indent >= line.size()) {
        return false;
    }
    const char ch = line[indent];
    if (ch == '>' || ch == '#' || ch == '|') {
        return true;
    }
    if ((ch == '-' || ch == '*' || ch == '+') && (indent + 1 >= line.size() || line[indent + 1] == ' ')) {
        return true;
    }
    return !FenceOf(line).empty();
}

// heading text without emphasis, code, link and image syntax and HTML tags
std::string PlainInline(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == '\\' && i + 1 < text.size() && std::ispunct(static_cast<unsigned char>(text[i + 1]))) {
            out += text[++i];
            continue;
        }
        if (ch == '`') {
            size_t ticks = i;
            while (ticks < text.size() && text[ticks] == '`') {
                ++ticks;
            }
            const std::string fence = text.substr(i, ticks - i);
            const auto close = text.find(fence, ticks);
            if (close != std::string::npos) {
                out += TrimAscii(text.substr(ticks, close - ticks));
                i = close + fence.size() - 1;
                continue;
            }
            out += fence;
            i = ticks - 1;
            continue;
        }
        if (ch == '*' || ch == '_' || ch == '~') {
            // emphasis markers: dropped when they touch a word, an intraword '_' stays
            if (ch == '_' && i > 0 && i + 1 < text.size() && std::isalnum(static_cast<unsigned char>(text[i - 1]))
                && std::isalnum(static_cast<unsigned char>(text[i + 1]))) {
                out += ch;
            }
            continue;
        }
        if (ch == '!' && i + 1 < text.size() && text[i + 1] == '[') {
            continue;  // the image's alternative text follows
        }
        if (ch == '[') {
            const auto close = text.find(']', i + 1);
            if (close != std::string::npos) {
                out += PlainInline(text.substr(i + 1, close - i - 1));
                size_t next = close + 1;
                if (next < text.size() && text[next] == '(') {
                    const auto end = text.find(')', next);
                    next = end == std::string::npos ? text.size() : end + 1;
                } else if (next < text.size() && text[next] == '[') {
                    const auto end = text.find(']', next);
                    next = end == std::string::npos ? text.size() : end + 1;
                }
                i = next - 1;
                continue;
            }
        }
        if (ch == '<') {
            const auto close = text.find('>', i + 1);
            if (close != std::string::npos && close > i + 1
                && (std::isalpha(static_cast<unsigned char>(text[i + 1])) || text[i + 1] == '/')) {
                const std::string inner = text.substr(i + 1, close - i - 1);
                if (inner.find("://") != std::string::npos || inner.find('@') != std::string::npos) {
                    out += inner;  // an autolink
                }
                i = close;
                continue;
            }
        }
        out += ch;
    }
    return TrimAscii(out);
}

std::vector<std::string> LinesOf(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        for (auto& c : line) {
            if (c == '\t') {
                c = ' ';
            }
        }
        lines.push_back(std::move(line));
        if (end == text.size()) {
            break;
        }
        start = end + 1;
    }
    return lines;
}

}  // namespace

MarkdownOutline MarkdownOutline::Parse(const std::string& markdownUtf8) {
    MarkdownOutline outline;
    std::map<std::string, int> anchorCounts;
    const auto lines = LinesOf(markdownUtf8);

    auto add = [&](int line, int level, const std::string& raw) {
        const auto text = PlainInline(raw);
        if (text.empty()) {
            return;
        }
        const auto base = SlugifyHeading(text, 0);
        const int duplicate = anchorCounts[base]++;
        outline.headings_.push_back({line, level, text, SlugifyHeading(text, duplicate)});
    };

    size_t index = 0;
    if (!lines.empty() && TrimAscii(lines[0]) == "---") {  // YAML front matter
        for (size_t i = 1; i < lines.size(); ++i) {
            const auto t = TrimAscii(lines[i]);
            if (t == "---" || t == "...") {
                index = i + 1;
                break;
            }
        }
    }

    std::string fence;
    bool inComment = false;
    int paragraphStart = -1;  // first line of the paragraph a setext underline would make a heading
    std::string paragraph;
    for (; index < lines.size(); ++index) {
        const std::string& line = lines[index];
        if (!fence.empty()) {
            const auto close = FenceOf(line);
            if (!close.empty() && close[0] == fence[0] && close.size() >= fence.size()
                && IsBlank(line.substr(Indent(line) + close.size()))) {
                fence.clear();
            }
            continue;
        }
        if (inComment) {
            if (line.find("-->") != std::string::npos) {
                inComment = false;
            }
            continue;
        }
        const auto opening = FenceOf(line);
        if (!opening.empty()) {
            fence = opening;
            paragraphStart = -1;
            continue;
        }
        const size_t indent = Indent(line);
        if (indent <= 3 && line.compare(indent, 4, "<!--") == 0 && line.find("-->", indent + 4) == std::string::npos) {
            inComment = true;
            paragraphStart = -1;
            continue;
        }
        if (IsBlank(line)) {
            paragraphStart = -1;
            continue;
        }
        if (indent >= 4 && paragraphStart < 0) {
            continue;  // an indented code block
        }
        if (paragraphStart >= 0) {
            const int level = SetextLevel(line);
            if (level > 0) {
                add(paragraphStart, level, paragraph);
                paragraphStart = -1;
                continue;
            }
        }
        if (indent <= 3 && line[indent] == '#') {
            size_t hashes = indent;
            while (hashes < line.size() && line[hashes] == '#') {
                ++hashes;
            }
            const int level = static_cast<int>(hashes - indent);
            if (level <= 6 && (hashes == line.size() || line[hashes] == ' ')) {
                std::string text = TrimAscii(line.substr(hashes));
                // a closing sequence of '#'
                auto last = text.find_last_not_of('#');
                if (last == std::string::npos) {
                    text.clear();
                } else if (last + 1 < text.size() && text[last] == ' ') {
                    text = TrimAscii(text.substr(0, last));
                }
                add(static_cast<int>(index), level, text);
                paragraphStart = -1;
                continue;
            }
        }
        if (paragraphStart < 0) {
            if (IsThematicBreakOrListOrBlock(line) || SetextLevel(line) == 2) {
                continue;
            }
            paragraphStart = static_cast<int>(index);
            paragraph = TrimAscii(line);
        } else {
            paragraph += ' ';
            paragraph += TrimAscii(line);
        }
    }
    return outline;
}

const std::vector<MarkdownHeading>& MarkdownOutline::Headings() const {
    return headings_;
}

std::optional<MarkdownHeading> MarkdownOutline::HeadingAtOrBeforeLine(int line) const {
    std::optional<MarkdownHeading> result;
    for (const auto& heading : headings_) {
        if (heading.line > line) {
            break;
        }
        result = heading;
    }
    return result;
}

std::optional<MarkdownHeading> MarkdownOutline::HeadingByAnchor(const std::string& anchorId) const {
    const auto it = std::find_if(headings_.begin(), headings_.end(), [&](const MarkdownHeading& heading) { return heading.anchorId == anchorId; });
    if (it == headings_.end()) {
        return std::nullopt;
    }
    return *it;
}

std::string SlugifyHeading(const std::string& headingText, int duplicateIndex) {
    std::string slug;
    bool previousDash = false;
    for (unsigned char ch : headingText) {
        if (std::isalnum(ch) != 0) {
            slug.push_back(static_cast<char>(std::tolower(ch)));
            previousDash = false;
        } else if ((std::isspace(ch) != 0 || ch == '-' || ch == '_') && !slug.empty() && !previousDash) {
            slug.push_back('-');
            previousDash = true;
        }
    }
    while (!slug.empty() && slug.back() == '-') {
        slug.pop_back();
    }
    if (slug.empty()) {
        slug = "section";
    }
    if (duplicateIndex > 0) {
        slug += "-" + std::to_string(duplicateIndex + 1);
    }
    return "nmf-heading-" + slug;
}

}  // namespace nmf
