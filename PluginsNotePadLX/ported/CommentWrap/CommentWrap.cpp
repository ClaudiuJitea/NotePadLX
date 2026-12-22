// Comment Wrap for NotePadLX: an independent implementation of the Notepad++ plugin "Comment Wrap" 1.0.0.7 by Derek Brown
// (https://sourceforge.net/projects/kered13-notepad-plugins/, published without a license), written from its behaviour.
//
// Copyright (C) 2026 the NotePadLX authors.
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
// version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
// warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with this program. If not, see
// <https://www.gnu.org/licenses/>.
//
// What it does, as the original: comments of C-like languages (//, ///, /* * */), Rust, D (also /+ + +/), Python
// (#, ##, """), Ruby, Perl (#), Lua (--), CSS and HTML/XML are
//  - wrapped at the vertical edge (or WrapAtColumn of <config>/Comment Wrap.ini [Settings]): "Wrap Current or Selected
//    Lines", or as you type with "Automatically Wrap Comments" — the words past the column move to the next comment line
//    when it is a comment with text, or to a new comment line, and that line is wrapped in turn;
//  - continued: Enter on a comment line that is followed by more comment ("Automatically Insert New Comment Lines"),
//    or "Insert New Comment Line" anywhere in a comment, starts the next line with the same indentation and prefix.
// A line is a comment when every character but the indentation and trailing blanks has a comment style of the lexer.

#include <QCoreApplication>
#include <QTimer>

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <SciLexer.h>

#include "NplxPluginKit.h"

namespace
{
	using Pos = Sci_Position;

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }

	bool isBlank(char c) { return c == ' ' || c == '\t'; }
	std::string_view stripLeading(std::string_view s)
	{
		size_t i = 0;
		while (i < s.size() && isBlank(s[i]))
			++i;
		return s.substr(i);
	}
	std::string_view stripTrailing(std::string_view s)
	{
		size_t n = s.size();
		while (n > 0 && isBlank(s[n - 1]))
			--n;
		return s.substr(0, n);
	}

	// ---- the document
	Pos lineCount() { return sci(SCI_GETLINECOUNT); }
	Pos lineStart(Pos line) { return sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)); }
	Pos lineEnd(Pos line) { return sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line)); }
	Pos indentPos(Pos line) { return sci(SCI_GETLINEINDENTPOSITION, static_cast<WPARAM>(line)); }
	std::string range(Pos a, Pos b) { return b > a ? nplx::host().textRange(a, b) : std::string(); }
	std::string getLine(Pos line) { return line < 0 || line >= lineCount() ? std::string() : range(lineStart(line), lineEnd(line)); }
	std::string getIndent(Pos line)
	{
		if (line < 0)
			return {};
		if (line >= lineCount())
			return getIndent(lineCount() - 1);
		return range(lineStart(line), indentPos(line));
	}
	Pos insertText(Pos pos, std::string_view text)
	{
		const std::string t(text);
		sci(SCI_INSERTTEXT, static_cast<WPARAM>(pos), reinterpret_cast<LPARAM>(t.c_str()));
		return pos + static_cast<Pos>(t.size());
	}
	// the line's indentation replaced; the position after it
	Pos setIndent(Pos line, std::string_view indent)
	{
		const Pos start = lineStart(line);
		sci(SCI_DELETERANGE, static_cast<WPARAM>(start), indentPos(line) - start);
		return insertText(start, indent);
	}
	std::string_view eol()
	{
		switch (sci(SCI_GETEOLMODE))
		{
			case SC_EOL_CRLF: return "\r\n";
			case SC_EOL_CR: return "\r";
			default: return "\n";
		}
	}
	struct UndoGroup
	{
		UndoGroup() { sci(SCI_BEGINUNDOACTION); }
		~UndoGroup() { sci(SCI_ENDUNDOACTION); }
	};

	// ---- comment styles
	struct LanguageStyle;

	struct CommentStyle
	{
		virtual ~CommentStyle() = default;
		virtual bool matchLine(std::string_view line) const = 0;
		virtual bool shouldAutoComment(const LanguageStyle& language, Pos line) const = 0;
		virtual bool isCloser(std::string_view line) const = 0;
		// the prefix for a new line, padded so that the text lines up with the given line's
		std::string newlinePrefixWithPadding(std::string_view line) const
		{
			const std::string_view text = stripLeading(line);
			const std::string_view prefix = newlinePrefix(text);
			size_t end = std::min(prefix.size(), text.size());
			while (end < text.size() && isBlank(text[end]))
				++end;
			const size_t padding = end > prefix.size() ? end - prefix.size() : 0;
			return std::string(prefix) + std::string(padding, ' ');
		}

	protected:
		virtual std::string_view newlinePrefix(std::string_view lineWithoutIndent) const = 0;
	};

	struct LanguageStyle
	{
		std::set<int> commentStyles;
		std::vector<const CommentStyle*> styles;

		bool isComment(Pos line) const
		{
			if (line < 0 || line >= lineCount())
				return false;
			const Pos a = lineStart(line), b = lineEnd(line);
			if (b <= a)
				return false;
			std::vector<char> styled(static_cast<size_t>(2 * (b - a) + 2));
			Sci_TextRangeFull tr{ { a, b }, styled.data() };
			sci(SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&tr));
			const size_t n = static_cast<size_t>(b - a);
			size_t first = 0, last = n;
			while (first < n && isBlank(styled[2 * first]))
				++first;
			while (last > first && isBlank(styled[2 * (last - 1)]))
				--last;
			if (first == last)
				return false;
			for (size_t i = first; i < last; ++i)
				if (!commentStyles.count(static_cast<unsigned char>(styled[2 * i + 1])))
					return false;
			return true;
		}

		const CommentStyle* styleOf(std::string_view line) const;

		const CommentStyle* commentStyle(Pos line) const { return isComment(line) ? styleOf(getLine(line)) : nullptr; }

		bool shouldAutoComment(Pos line) const
		{
			if (!isComment(line))
				return false;
			const CommentStyle* s = styleOf(getLine(line));
			return s && s->shouldAutoComment(*this, line);
		}
	};

	struct SingleLine : CommentStyle
	{
		explicit SingleLine(std::string p) : prefix(std::move(p)) {}
		bool matchLine(std::string_view line) const override { return stripLeading(line).starts_with(prefix); }
		// the line after the new one must be a comment too (the end of the document ends the block)
		bool shouldAutoComment(const LanguageStyle& language, Pos line) const override { return language.isComment(line + 2); }
		bool isCloser(std::string_view) const override { return false; }

	protected:
		std::string_view newlinePrefix(std::string_view) const override { return prefix; }
		std::string prefix;
	};

	struct MultiLine : CommentStyle
	{
		MultiLine(std::string b, std::string c, std::string e) : begin(std::move(b)), cont(std::move(c)), end(std::move(e)) {}
		bool matchLine(std::string_view line) const override
		{
			const std::string_view text = stripLeading(line);
			return text.starts_with(begin) || text.starts_with(stripLeading(cont));
		}
		// an unclosed comment at the end of the document goes on
		bool shouldAutoComment(const LanguageStyle& language, Pos line) const override { return line + 2 >= lineCount() || language.isComment(line + 2); }
		bool isCloser(std::string_view line) const override
		{
			for (size_t i = 0; i < line.size(); ++i)
			{
				if (line.substr(i).starts_with(end))
					return true;
				if (line[i] != end[0] && !isBlank(line[i]) && line[i] != '\0')
					return false;
			}
			return false;
		}

	protected:
		std::string_view newlinePrefix(std::string_view text) const override
		{
			if (text.starts_with(begin))
				return cont;
			// a continuation line: its own mark, the last character repeated as often as it is
			size_t i = std::min(cont.size(), text.size());
			if (!cont.empty())
				while (i < text.size() && text[i] == cont.back())
					++i;
			return text.substr(0, i);
		}

	private:
		std::string begin, cont, end;
	};

	const SingleLine doubleSlash("//"), tripleSlash("///"), singleHash("#"), doubleHash("##"), luaLine("--"), noPrefix("");
	const MultiLine cBlock("/*", " *", "*/"), dNested("/+", " +", "+/"), pyDoc("\"\"\"", "", "\"\"\"");

	const CommentStyle* LanguageStyle::styleOf(std::string_view line) const
	{
		for (const CommentStyle* s : styles)
			if (s->matchLine(line))
				return s;
		return &noPrefix;
	}

	const LanguageStyle cStyle{ { SCE_C_COMMENT, SCE_C_COMMENTLINE, SCE_C_COMMENTDOC, SCE_C_COMMENTLINEDOC, SCE_C_COMMENTDOCKEYWORD, SCE_C_COMMENTDOCKEYWORDERROR },
		{ &tripleSlash, &doubleSlash, &cBlock } };
	const LanguageStyle rustStyle{ { SCE_RUST_COMMENTBLOCK, SCE_RUST_COMMENTBLOCKDOC, SCE_RUST_COMMENTLINE, SCE_RUST_COMMENTLINEDOC },
		{ &tripleSlash, &doubleSlash, &cBlock } };
	const LanguageStyle dStyle{ { SCE_D_COMMENT, SCE_D_COMMENTLINE, SCE_D_COMMENTDOC, SCE_D_COMMENTNESTED, SCE_D_COMMENTLINEDOC, SCE_D_COMMENTDOCKEYWORD,
									SCE_D_COMMENTDOCKEYWORDERROR },
		{ &tripleSlash, &doubleSlash, &cBlock, &dNested } };
	const LanguageStyle pythonStyle{ { SCE_P_COMMENTLINE, SCE_P_COMMENTBLOCK, SCE_P_TRIPLEDOUBLE }, { &doubleHash, &singleHash, &pyDoc } };
	const LanguageStyle rubyStyle{ { SCE_RB_COMMENTLINE, SCE_RB_POD }, { &doubleHash, &singleHash } };
	const LanguageStyle luaStyle{ { SCE_LUA_COMMENT, SCE_LUA_COMMENTLINE, SCE_LUA_COMMENTDOC }, { &luaLine } };
	const LanguageStyle perlStyle{ { SCE_PL_COMMENTLINE, SCE_PL_POD, SCE_PL_POD_VERB }, { &doubleHash, &singleHash } };
	const LanguageStyle htmlStyle{ { SCE_H_COMMENT, SCE_H_SGML_COMMENT, SCE_H_SGML_1ST_PARAM_COMMENT, SCE_HJ_COMMENT, SCE_HJ_COMMENTLINE, SCE_HJ_COMMENTDOC,
									   SCE_HB_COMMENTLINE, SCE_HBA_COMMENTLINE, SCE_HP_COMMENTLINE, SCE_HPA_COMMENTLINE, SCE_HPHP_COMMENT, SCE_HPHP_COMMENTLINE },
		{} };
	const LanguageStyle cssStyle{ { SCE_CSS_COMMENT }, { &tripleSlash, &doubleSlash, &cBlock } };

	const LanguageStyle* languageStyle()
	{
		switch (sci(SCI_GETLEXER))
		{
			case SCLEX_CPP: return &cStyle;
			case SCLEX_RUST: return &rustStyle;
			case SCLEX_D: return &dStyle;
			case SCLEX_PYTHON: return &pythonStyle;
			case SCLEX_RUBY: return &rubyStyle;
			case SCLEX_LUA: return &luaStyle;
			case SCLEX_PERL: return &perlStyle;
			case SCLEX_HTML:
			case SCLEX_XML: return &htmlStyle;
			case SCLEX_CSS: return &cssStyle;
			default: return nullptr;
		}
	}

	// ---- wrapping
	class Wrapper
	{
	public:
		Wrapper(const LanguageStyle& language, Pos column) : _language(language), _column(column) {}

		void wrapSelection() const
		{
			const Pos selStart = sci(SCI_GETSELECTIONSTART), selEnd = sci(SCI_GETSELECTIONEND);
			Pos line = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(selStart));
			// a selection that ends at the start of a line leaves that line alone
			const Pos fudge = selStart != selEnd && selEnd == lineStart(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(selEnd))) ? 0 : 1;
			while (line < sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONEND))) + fudge && line < lineCount())
			{
				if (isLineLong(line) && _language.isComment(line))
					line = wrapLine(line, *_language.commentStyle(line));
				else
					++line;
			}
		}

	private:
		struct Pre
		{
			Pos wrapStart, trimmedStart, trimmedEnd, lineEnd;
		};
		struct Post
		{
			Pos insertStart, textStart, insertEnd;
		};

		// where a position ends up after the words moved
		static Pos moved(Pos p, const Pre& pre, const Post& post)
		{
			const Pos deleted = pre.lineEnd - pre.wrapStart;
			const Pos text = pre.trimmedEnd - pre.trimmedStart;
			const Pos inserted = post.insertEnd - post.insertStart;
			if (p <= pre.wrapStart)
				return p;
			if (p < pre.trimmedStart)
				return post.textStart;
			if (p < pre.trimmedEnd)
				return post.textStart + (p - pre.trimmedStart);
			if (p <= pre.lineEnd)
				return post.textStart + text;
			if (p < post.insertStart + deleted)
				return post.insertEnd;
			return p - deleted + inserted;
		}

		Pos wrapLine(Pos line, const CommentStyle& style) const
		{
			const Pos caret = sci(SCI_GETCURRENTPOS), anchor = sci(SCI_GETANCHOR);
			const Pos start = lineStart(line);
			const std::string text = getLine(line);
			const std::string next = getLine(line + 1);
			const size_t wrapAt = wrapStart(line, text);
			const std::string_view rest = std::string_view(text).substr(wrapAt);
			const std::string_view words = stripLeading(stripTrailing(rest));
			const Pre pre{ start + static_cast<Pos>(wrapAt), start + static_cast<Pos>(words.data() - text.data()),
				start + static_cast<Pos>(words.data() - text.data() + words.size()), start + static_cast<Pos>(text.size()) };
			const std::string moving(words);
			sci(SCI_DELETERANGE, static_cast<WPARAM>(pre.wrapStart), pre.lineEnd - pre.wrapStart);
			if (moving.empty())
				return line + 1;
			const std::string prefix = style.newlinePrefixWithPadding(text);
			Post post;
			if (isNonEmptyComment(next, line + 1, prefix, style))
			{
				// at the start of the next comment's text: after its indentation, its comment mark and the blanks after it
				// (NPLX: measured on that line; indentation + prefix length landed inside the text for " * ")
				const std::string_view nextText = stripLeading(next);
				const std::string_view mark = stripLeading(stripTrailing(prefix));
				size_t skip = nextText.starts_with(mark) ? mark.size() : 0;
				while (skip < nextText.size() && isBlank(nextText[skip]))
					++skip;
				post.insertStart = post.textStart = indentPos(line + 1) + static_cast<Pos>(skip);
				post.insertEnd = insertText(insertText(post.insertStart, moving), " ");
			}
			else
			{
				post.insertStart = lineEnd(line);
				post.textStart = insertText(insertText(insertText(post.insertStart, eol()), getIndent(line)), prefix);
				post.insertEnd = insertText(post.textStart, moving);
			}
			sci(SCI_SETCURRENTPOS, static_cast<WPARAM>(moved(caret, pre, post)));
			sci(SCI_SETANCHOR, static_cast<WPARAM>(moved(anchor, pre, post)));
			// the next line may be too long now
			return isLineLong(line + 1) ? wrapLine(line + 1, style) : line + 1;
		}

		// the first character to move: never the prefix or the first word, else the start of the word at the column
		size_t wrapStart(Pos line, const std::string& text) const
		{
			size_t i = 0;
			auto skipBlank = [&] {
				while (i < text.size() && isBlank(text[i]))
					++i;
			};
			auto skipWord = [&] {
				while (i < text.size() && !isBlank(text[i]))
					++i;
			};
			skipBlank();
			skipWord(); // the comment prefix
			skipBlank();
			skipWord(); // the first word stays
			const size_t first = i;
			size_t at = static_cast<size_t>(sci(SCI_FINDCOLUMN, static_cast<WPARAM>(line), _column) - lineStart(line));
			if (at <= first)
				return first;
			while (at > first && (at >= text.size() || !isBlank(text[at])))
				--at;
			while (at > first && isBlank(text[at - 1]))
				--at;
			return at;
		}

		bool isLineLong(Pos line) const
		{
			if (line >= lineCount())
				return false;
			const Pos begin = lineStart(line);
			Pos end = lineEnd(line);
			while (end > begin && isBlank(static_cast<char>(sci(SCI_GETCHARAT, static_cast<WPARAM>(end - 1)))))
				--end;
			return sci(SCI_FINDCOLUMN, static_cast<WPARAM>(line), _column) < end;
		}

		bool isNonEmptyComment(std::string_view text, Pos line, std::string_view prefix, const CommentStyle& style) const
		{
			if (!_language.isComment(line))
				return false;
			const std::string_view mark = stripTrailing(prefix);
			const std::string_view trimmed = stripLeading(text);
			if (trimmed.size() < mark.size())
				return false;
			for (size_t i = mark.size(); i < trimmed.size(); ++i)
				if (!isBlank(trimmed[i]) && trimmed[i] != '\0')
					return !style.isCloser(trimmed);
			return false;
		}

		const LanguageStyle& _language;
		const Pos _column;
	};

	// ---- the plugin (CommentWrap.cpp)
	bool continueComments = false, autoWrap = false;
	int wrapAtColumn = 0;
	bool g_working = false;

	nplx::Settings& ini()
	{
		static nplx::Settings s("Comment Wrap.ini");
		return s;
	}

	Pos wrapColumn() { return wrapAtColumn == 0 ? sci(SCI_GETEDGECOLUMN) : wrapAtColumn; }

	// colour the lines around the caret first: the comment test reads the styles
	void colourise(Pos fromLine, Pos toLine)
	{
		const Pos a = lineStart(std::max<Pos>(0, fromLine));
		const Pos b = lineEnd(std::min(toLine, lineCount() - 1));
		sci(SCI_COLOURISE, static_cast<WPARAM>(a), b);
	}

	void wrapSelection()
	{
		const LanguageStyle* language = languageStyle();
		if (!language)
			return;
		g_working = true;
		const Pos a = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONSTART)));
		const Pos b = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONEND)));
		colourise(a, b + 2);
		{
			UndoGroup undo;
			Wrapper(*language, wrapColumn()).wrapSelection();
		}
		g_working = false;
	}

	// the new line `line` continues the comment of the line above
	void commentLine(const LanguageStyle& language, Pos line)
	{
		UndoGroup undo;
		const std::string indent = getIndent(line - 1);
		const Pos at = setIndent(line, indent);
		const CommentStyle* style = language.commentStyle(line - 1);
		const std::string prefix = style ? style->newlinePrefixWithPadding(getLine(line - 1)) : std::string();
		sci(SCI_GOTOPOS, static_cast<WPARAM>(insertText(at, prefix)));
	}

	void autoComment()
	{
		if (!continueComments)
			return;
		const LanguageStyle* language = languageStyle();
		const Pos line = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS)));
		if (!language || line < 1)
			return;
		colourise(line - 1, line + 1);
		g_working = true;
		if (language->shouldAutoComment(line - 1))
			commentLine(*language, line);
		g_working = false;
	}

	void insertCommentLine()
	{
		const LanguageStyle* language = languageStyle();
		const Pos line = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS)));
		if (language)
			colourise(line, line);
		if (language && language->isComment(line))
		{
			g_working = true;
			UndoGroup undo;
			sci(SCI_GOTOPOS, static_cast<WPARAM>(insertText(sci(SCI_GETCURRENTPOS), eol())));
			commentLine(*language, line + 1);
			g_working = false;
		}
		else
			sci(SCI_NEWLINE); // a normal new line, with everything a new line does
	}

	enum
	{
		CmdWrap, CmdAutoWrap, CmdInsert, CmdAutoComment, CmdColumn, CmdCount
	};
	FuncItem funcItem[CmdCount];

	void toggleAutoWrap()
	{
		autoWrap = !autoWrap;
		ini().setBool("Settings", "EnableAutoWrap", autoWrap);
		ini().save();
		nplx::host().setMenuCheck(funcItem[CmdAutoWrap], autoWrap);
	}

	void toggleContinue()
	{
		continueComments = !continueComments;
		ini().setBool("Settings", "ContinueComments", continueComments);
		ini().save();
		nplx::host().setMenuCheck(funcItem[CmdAutoComment], continueComments);
	}

	void showWrapColumnMessage()
	{
		nplx::messageBox("Comment Wrap", "To set the wrap column edit the WrapAtColumn field in \"Comment Wrap.ini\" in your plugins config folder and restart "
										 "NotePadLX.\n\nSet WrapAtColumn=0 to wrap at the vertical edge.\n\n\"Comment Wrap.ini\" will now open.",
			false);
		ini().load();
		if (ini().get("Settings", "WrapAtColumn").empty())
		{
			ini().setInt("Settings", "WrapAtColumn", wrapAtColumn);
			ini().save();
		}
		const std::string p = ini().path();
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
	}

	struct Init
	{
		Init()
		{
			const char* names[CmdCount] = { "Wrap Current or Selected Lines", "Automatically Wrap Comments", "Insert New Comment Line",
				"Automatically Insert New Comment Lines", "Wrap at Column: 0 (Vertical Edge)" };
			PFUNCPLUGINCMD actions[CmdCount] = { wrapSelection, toggleAutoWrap, insertCommentLine, toggleContinue, showWrapColumnMessage };
			for (int i = 0; i < CmdCount; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
			}
		}
	} init;

	bool g_userInsert = false;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				ini().load();
				continueComments = ini().getBool("Settings", "ContinueComments", false);
				autoWrap = ini().getBool("Settings", "EnableAutoWrap", false);
				wrapAtColumn = ini().getInt("Settings", "WrapAtColumn", 0);
				nplx::host().setMenuCheck(funcItem[CmdAutoWrap], autoWrap);
				nplx::host().setMenuCheck(funcItem[CmdAutoComment], continueComments);
				if (wrapAtColumn != 0)
					nplx::setItemName(funcItem[CmdColumn], ("Wrap at Column: " + std::to_string(wrapAtColumn)).c_str());
				break;
			case SCN_CHARADDED:
				// after the editor's own handling of the new line (its indentation)
				if (n->ch == '\n' && continueComments && !g_working)
					QTimer::singleShot(0, qApp, autoComment);
				break;
			case SCN_MODIFIED:
				if (!g_working && autoWrap && (n->modificationType & SC_MOD_INSERTTEXT) && (n->modificationType & SC_PERFORMED_USER)
					&& !(n->modificationType & (SC_PERFORMED_UNDO | SC_PERFORMED_REDO)) && !g_userInsert)
				{
					g_userInsert = true;
					QTimer::singleShot(0, qApp, [] {
						g_userInsert = false;
						if (autoWrap)
							wrapSelection();
					});
				}
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Comment Wrap", funcItem, CmdCount, notify, message)
