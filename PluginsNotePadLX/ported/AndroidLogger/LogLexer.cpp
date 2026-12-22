/*
  AndroidLogger: Android Logger plugin for Notepad++
  Copyright (C) 2015 Simbaba at Najing <zhaoxi.du@gmail.com>

  ******************************************************
  Thanks for GedcomLexer & NppFtp plugin source code.
  ******************************************************

  This program is free software; you can redistribute it and/or
  modify it under the terms of the GNU General Public License
  as published by the Free Software Foundation; either version 2
  of the License, or (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.
*/
// NPLX: upstream Source/LogLexer.cpp on Lexilla 5 (ILexer5 through DefaultLexer, Sci_Position), exported with
// NotePadLX's Lexilla entry points. The lexing is upstream's: a line takes the colour of its level (the first V, D,
// I, W, E or F before a '('), or of the user tag that follows the level.

#include <cassert>
#include <cctype>
#include <map>
#include <cstring>
#include <string>
#include <string_view>

#include "ILexer.h"
#include "Lexilla.h"
#include "Scintilla.h"
#include "SciLexer.h"

#include "PropSetSimple.h"
#include "LexerModule.h"
#include "DefaultLexer.h"
#include "LexAccessor.h"
#include "WordList.h"

#include "PluginInterface.h" // NPLX_PLUGIN_EXPORT

using namespace Lexilla;
using Scintilla::IDocument;

namespace LoggerLexer
{
	const char* const LEXER_NAME = "AndroidLogger";

	enum LogState
	{
		LOG_V, LOG_D, LOG_I, LOG_W, LOG_E, LOG_USER_LEVEL, LOG_USER_TAG1, LOG_USER_TAG2, LOG_USER_TAG3, // crash, abt etc.
	};

	enum LogColor
	{
		COLOR_VERBOSE, COLOR_DEBUG, COLOR_INFO, COLOR_WARNING, COLOR_ERROR, COLOR_USER_LEVEL, COLOR_USER_TAG1, COLOR_USER_TAG2, COLOR_USER_TAG3,
	};

	class LogLexer : public DefaultLexer
	{
	public:
		LogLexer()
			: DefaultLexer(LEXER_NAME, SCLEX_AUTOMATIC)
		{
		}

		static ILexer5* LexerFactory() { return new LogLexer(); }

		void SCI_METHOD Release() override { delete this; }

		Sci_Position SCI_METHOD WordListSet(int n, const char* wl) override
		{
			WordList* wordListN = nullptr;
			switch (n)
			{
				case LOG_V: wordListN = &keywords_v; break;
				case LOG_D: wordListN = &keywords_d; break;
				case LOG_I: wordListN = &keywords_i; break;
				case LOG_W: wordListN = &keywords_w; break;
				case LOG_E: wordListN = &keywords_e; break;
				case LOG_USER_LEVEL: wordListN = &keywords_user_level; break;
				case LOG_USER_TAG1: wordListN = &keywords_user_tag1; break;
				case LOG_USER_TAG2: wordListN = &keywords_user_tag2; break;
				case LOG_USER_TAG3: wordListN = &keywords_user_tag3; break;
				default: break;
			}

			Sci_Position firstModification = -1;
			if (wordListN && wordListN->Set(wl))
				firstModification = 0;
			return firstModification;
		}

		void SCI_METHOD Lex(Sci_PositionU startPos, Sci_Position length, int /*initStyle*/, IDocument* pAccess) override
		{
			LexAccessor styler(pAccess);
			// NPLX: start at the beginning of the line (Scintilla may ask from the middle of one)
			Sci_Position line = styler.GetLine(startPos);
			const Sci_Position lineStart0 = styler.LineStart(line);
			length += static_cast<Sci_Position>(startPos) - lineStart0;
			startPos = static_cast<Sci_PositionU>(lineStart0);
			styler.StartAt(startPos);
			styler.StartSegment(startPos);

			Sci_Position lineStart = styler.LineStart(line);
			Sci_Position lineEnd = styler.LineEnd(line);

			int state = LOG_I;
			Sci_Position curPos = static_cast<Sci_Position>(startPos);
			length += static_cast<Sci_Position>(startPos);

			while (curPos < length)
			{
				state = COLOR_VERBOSE;

				for (Sci_Position curLinePos = lineStart; curLinePos < lineEnd; curLinePos++)
				{
					char ch[2] = { 0 };
					ch[0] = styler.SafeGetCharAt(curLinePos, '\0');

					if (ch[0] == '(')
					{
						state = -1;
						break;
					}

					if (keywords_v.InList(ch))
						state = LOG_V;
					else if (keywords_d.InList(ch))
						state = LOG_D;
					else if (keywords_i.InList(ch))
						state = LOG_I;
					else if (keywords_w.InList(ch))
						state = LOG_W;
					else if (keywords_e.InList(ch))
						state = LOG_E;
					else if (keywords_user_level.InList(ch))
						state = LOG_USER_LEVEL;
					else
						state = -1;

					if (state != -1)
					{
						char words[64] = { 0 };

						for (int i = 0, j = 0; i < 63; j++)
						{
							const char c = styler.SafeGetCharAt(curLinePos + 2 + j, '\0');

							if (c != '\0' && !isspace(static_cast<unsigned char>(c)) && c != '(' && c != ':')
								words[i++] = c;
							else if (i == 0 && c != '\0' && curLinePos + 2 + j < lineEnd)
								continue;
							else
							{
								words[i] = '\0';
								break;
							}
						}

						if (keywords_user_tag1.InList(words))
							state = LOG_USER_TAG1;
						else if (keywords_user_tag2.InList(words))
							state = LOG_USER_TAG2;
						else if (keywords_user_tag3.InList(words))
							state = LOG_USER_TAG3;
						break;
					}
				}

				if (state == -1)
					state = LOG_V;

				int color = COLOR_VERBOSE;
				switch (state)
				{
					case LOG_E: color = COLOR_ERROR; break;
					case LOG_W: color = COLOR_WARNING; break;
					case LOG_I: color = COLOR_INFO; break;
					case LOG_D: color = COLOR_DEBUG; break;
					case LOG_USER_LEVEL: color = COLOR_USER_LEVEL; break;
					case LOG_USER_TAG1: color = COLOR_USER_TAG1; break;
					case LOG_USER_TAG2: color = COLOR_USER_TAG2; break;
					case LOG_USER_TAG3: color = COLOR_USER_TAG3; break;
					default: color = COLOR_VERBOSE; break;
				}
				if (lineEnd > lineStart)
					styler.ColourTo(lineEnd - 1, color);

				// The last line of log have none \r\n
				if (lineEnd >= styler.Length())
					break;

				// NPLX: the line end (\n, \r or \r\n) as upstream, verbose
				const Sci_Position nextStart = styler.LineStart(line + 1);
				if (nextStart > lineEnd)
					styler.ColourTo(nextStart - 1, COLOR_VERBOSE);

				++line;
				lineStart = nextStart;
				lineEnd = styler.LineEnd(line);
				curPos = lineStart;
			}

			styler.Flush();
		}

		void SCI_METHOD Fold(Sci_PositionU, Sci_Position, int, IDocument*) override {}

	private:
		WordList keywords_v, keywords_d, keywords_i, keywords_w, keywords_e;
		WordList keywords_user_level, keywords_user_tag1, keywords_user_tag2, keywords_user_tag3;
	};
}

// ---- the Lexilla exports (upstream: GetLexerCount, GetLexerName, GetLexerStatusText, GetLexerFactory)
extern "C" {

NPLX_PLUGIN_EXPORT ILexer5* LEXILLA_CALL CreateLexer(const char* name)
{
	return (name && std::strcmp(name, LoggerLexer::LEXER_NAME) == 0) ? LoggerLexer::LogLexer::LexerFactory() : nullptr;
}

NPLX_PLUGIN_EXPORT int LEXILLA_CALL GetLexerCount(void) { return 1; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL GetLexerName(unsigned int index, char* name, int buflength)
{
	if (!name || buflength <= 0)
		return;
	name[0] = '\0';
	if (index == 0)
	{
		std::strncpy(name, LoggerLexer::LEXER_NAME, static_cast<size_t>(buflength) - 1);
		name[buflength - 1] = '\0';
	}
}

NPLX_PLUGIN_EXPORT LexerFactoryFunction LEXILLA_CALL GetLexerFactory(unsigned int index)
{
	return index == 0 ? LoggerLexer::LogLexer::LexerFactory : nullptr;
}

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetNameSpace(void) { return ""; }

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetLibraryPropertyNames(void) { return ""; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL SetLibraryProperty(const char*, const char*) {}

} /* extern "C" */
