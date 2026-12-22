/*
  GedcomLexer: GEDCOM lexer plugin for Notepad++
  Copyright (C) 2014 Stanley Mitchell <http://www.genapps.net>

  This program is free software; you can redistribute it and/or
  modify it under the terms of the GNU General Public License
  as published by the Free Software Foundation; either version 2
  of the License, or (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
*/

#define WIN32_LEAN_AND_MEAN
// NPLX: upstream src/Lexer.cpp unchanged but for the Win32 includes and the debug trace (gone)
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include "Lexer.h"
#define DebugTrace(...) ((void)0)

namespace GedcomLexer {

Scintilla::ILexer5* GedcomLexer::LexerFactory()
{
	// GEDCOM does not have an assigned LangType in SciLexer.h
	// It seems that SCLEX_AUTOMATIC=1000 would apply to an external lexer.
	return new GedcomLexer("GEDCOM", 1000 /*SCLEX_AUTOMATIC*/);
}

Lexilla::LexerFactoryFunction GetLexerFactoryByIndex(int index)
{
	return (index == 0) ? GedcomLexer::LexerFactory : nullptr;
}

//
// ILexer
//

void SCI_METHOD GedcomLexer::Release()
{
	delete this;
}

int SCI_METHOD GedcomLexer::Version() const 
{
	return lvRelease4;
}

const char* SCI_METHOD GedcomLexer::PropertyGet(const char* /* key */) {
	return "";
}

bool GedcomLexer::m_bIdentifierChar[] =
{ true  /* 0x20 */, false /* 0x21 */, true  /* 0x22 */, true  /* 0x23 */,
  true  /* 0x24 */, true  /* 0x25 */, true  /* 0x26 */, true  /* 0x27 */,
  true  /* 0x28 */, true  /* 0x29 */, true  /* 0x2a */, true  /* 0x2b */,
  true  /* 0x2c */, true  /* 0x2d */, true  /* 0x2e */, true  /* 0x2f */,
  true  /* 0x30 */, true  /* 0x31 */, true  /* 0x32 */, true  /* 0x33 */,
  true  /* 0x34 */, true  /* 0x35 */, true  /* 0x36 */, true  /* 0x37 */,
  true  /* 0x38 */, true  /* 0x39 */, false /* 0x3a */, true  /* 0x3b */,
  true  /* 0x3c */, true  /* 0x3d */, true  /* 0x3e */, true  /* 0x3f */,
  false /* 0x40 */, true  /* 0x41 */, true  /* 0x42 */, true  /* 0x43 */,
  true  /* 0x44 */, true  /* 0x45 */, true  /* 0x46 */, true  /* 0x47 */,
  true  /* 0x48 */, true  /* 0x49 */, true  /* 0x4a */, true  /* 0x4b */,
  true  /* 0x4c */, true  /* 0x4d */, true  /* 0x4e */, true  /* 0x4f */,
  true  /* 0x50 */, true  /* 0x51 */, true  /* 0x52 */, true  /* 0x53 */,
  true  /* 0x54 */, true  /* 0x55 */, true  /* 0x56 */, true  /* 0x57 */,
  true  /* 0x58 */, true  /* 0x59 */, true  /* 0x5a */, true  /* 0x5b */,
  true  /* 0x5c */, true  /* 0x5d */, true  /* 0x5e */, true  /* 0x5f */,
  true  /* 0x60 */, true  /* 0x61 */, true  /* 0x62 */, true  /* 0x63 */,
  true  /* 0x64 */, true  /* 0x65 */, true  /* 0x66 */, true  /* 0x67 */,
  true  /* 0x68 */, true  /* 0x69 */, true  /* 0x6a */, true  /* 0x6b */,
  true  /* 0x6c */, true  /* 0x6d */, true  /* 0x6e */, true  /* 0x6f */,
  true  /* 0x70 */, true  /* 0x71 */, true  /* 0x72 */, true  /* 0x73 */,
  true  /* 0x74 */, true  /* 0x75 */, true  /* 0x76 */, true  /* 0x77 */,
  true  /* 0x78 */, true  /* 0x79 */, true  /* 0x7a */, true  /* 0x7b */,
  true  /* 0x7c */, true  /* 0x7d */, true  /* 0x7e */
};

bool GedcomLexer::isIdentifierChar(int ch)
{
	if (ch < 0x20 || ch > 0x7e) return false;
	return m_bIdentifierChar[ch-0x20];
}

bool GedcomLexer::isPointerChar(int ch) 
{
	if (ch < 0x20 || ch > 0x7e) return false;
	if (m_bIdentifierChar[ch-0x20]) return true;
	if (ch == 0x3a || ch == 0x21) return true;
	return false;
}

bool GedcomLexer::m_bInvalidControlChar[] =
{ true  /* 0x00 */, true  /* 0x01 */, true  /* 0x02 */, true  /* 0x03 */,
  true  /* 0x04 */, true  /* 0x05 */, true  /* 0x06 */, true  /* 0x07 */,
  true  /* 0x08 */, false /* 0x09 */, false /* 0x0a */, true  /* 0x0b */,
  true  /* 0x0c */, false /* 0x0d */, true  /* 0x0e */, true  /* 0x0f */,
  true  /* 0x10 */, true  /* 0x11 */, true  /* 0x12 */, true  /* 0x13 */,
  true  /* 0x14 */, true  /* 0x15 */, true  /* 0x16 */, true  /* 0x17 */,
  true  /* 0x18 */, true  /* 0x19 */, true  /* 0x1a */, true  /* 0x1b */,
  true  /* 0x1c */, true  /* 0x1d */, true  /* 0x1e */, true  /* 0x1f */
};

bool GedcomLexer::isInvalidControlChar(int ch)
{
	if (ch >= 0x20) return false;
	return m_bInvalidControlChar[ch];
}

#ifdef _DEBUG
void GedcomLexer::DumpCharPosition(Lexilla::StyleContext& sc, char* curState, char* newState)
{
	DebugTrace(TEXT("%10hs  %12hs - L:%04d - %4d - sc.ch=%02x(%c)\r\n"), curState, newState, sc.currentLine, sc.currentPos, sc.ch, sc.ch);
}
#endif

/**
 * @brief Process document buffer character by character, following a state
 *    machine from TC_DEFAULT state and transition based upon input character.
 *    Reset state when reaching the end of each line; colorize the line's
 *    characters according to the elements of GEDCOM grammar.
 * @param startPos Starting character position for document buffer
 * @param lengthDoc Length of this document buffer
 * @param initStyle
 * @param pAccess Pointer to IDocument instance
 */
void SCI_METHOD GedcomLexer::Lex(Sci_PositionU startPos, Sci_Position lengthDoc, int /*initStyle*/, IDocument* pAccess)
{
	DebugTrace(TEXT("GedcomLexer: Lex() - startPos=%d, lengthDoc=%d\r\n"), startPos, lengthDoc);

	Lexilla::LexAccessor styler(pAccess);
	Lexilla::StyleContext sc(startPos, lengthDoc, TC_DEFAULT, styler);
	int idlen = 0;
	int ptrlen = 0;
	int taglen = 0;
	int escapelen = 0;
	setGLS(GLS_INITIAL);

	for (; sc.More(); sc.Forward()) {
		switch (sc.state)
		{
		case TC_LEVEL:
			if (isSpace(sc.ch) || sc.Match('\r') || sc.Match('\n')) // A delimiter or terminator has ended the level field
			{
				LexerTrace(sc, "TC_LEVEL", "TC_DEFAULT");
				sc.SetState(TC_DEFAULT);
				setGLS(GLS_POST_LEVEL);
			}
			else if (isdigit(sc.ch)) // Another consecutive digit (TODO: mark leading 0 digit as invalid)
			{
				LexerTrace(sc, "TC_LEVEL", "1");
				sc.SetState(TC_LEVEL);
			}
			else // A level field must be only the digits 0-9
			{
				LexerTrace(sc, "TC_LEVEL", "TC_INVALID");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			break;
		case TC_TAG:
			if (isAlnumUnderscore(sc.ch))
			{
				taglen++;
				LexerTrace(sc, "TC_TAG", "1");
				sc.SetState(TC_TAG);
			}
			else if (isSpace(sc.ch) || sc.Match('\r') || sc.Match('\n'))
			{
				LexerTrace(sc, "TC_TAG", "TC_DEFAULT");
				sc.SetState(TC_DEFAULT);
				setGLS(GLS_POST_TAG);
			}
			else
			{
				LexerTrace(sc, "TC_TAG", "TC_INVALID");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			break;
		case TC_USER_TAG:
			if (isAlnumUnderscore(sc.ch))
			{
				taglen++;
				LexerTrace(sc, "TC_USER_TAG", "1");
				sc.SetState(TC_USER_TAG);
			}
			else if (isSpace(sc.ch) || sc.Match('\r') || sc.Match('\n'))
			{
				LexerTrace(sc, "TC_USER_TAG", "TC_DEFAULT");
				sc.SetState(TC_DEFAULT);
				setGLS(GLS_POST_TAG);
			}
			else
			{
				LexerTrace(sc, "TC_USER_TAG", "TC_INVALID");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			break;
		case TC_ID:
			if (isGLS_PostID())
			{
				if (isSpace(sc.ch) || sc.Match('\r') || sc.Match('\n'))
				{
					LexerTrace(sc, "TC_ID", "TC_DEFAULT");
					sc.SetState(TC_DEFAULT);
					// Still GLS_POST_ID
				}
				else
				{
					LexerTrace(sc, "TC_ID", "TC_INVALID.2");
					sc.SetState(TC_INVALID);
					setGLS(GLS_ERROR);
				}
			}
			else if (idlen > 0 && isAtSign(sc.ch))
			{
				LexerTrace(sc, "TC_ID", "1");
				sc.SetState(TC_ID);
				setGLS(GLS_POST_ID);
			}
			else if (isIdentifierChar(sc.ch)) // Includes space
			{
				idlen++;
				LexerTrace(sc, "TC_ID", "2");
				sc.SetState(TC_ID);
			}
			else
			{
				LexerTrace(sc, "TC_ID", "TC_INVALID.1");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			break;
		case TC_POINTER:
			if (isGLS_PostPointer())
			{
				if (sc.Match('\r') || sc.Match('\n'))
				{
					LexerTrace(sc, "TC_POINTER", "TC_DEFAULT");
					sc.SetState(TC_DEFAULT);
					// Still GLS_POST_POINTER
				}
				else if (isSpace(sc.ch))
				{
					LexerTrace(sc, "TC_POINTER", "3");
					sc.SetState(TC_POINTER);
					// Still GLS_POST_POINTER
				}
				else
				{
					LexerTrace(sc, "TC_POINTER", "TC_INVALID.3");
					sc.SetState(TC_INVALID);
					setGLS(GLS_ERROR);
				}
			}
			else if (ptrlen > 0 && isAtSign(sc.ch))
			{
				LexerTrace(sc, "TC_POINTER", "2");
				sc.SetState(TC_POINTER);
				setGLS(GLS_POST_POINTER);
			}
			else if (isPointerChar(sc.ch))
			{
				ptrlen++;
				LexerTrace(sc, "TC_POINTER", "1");
				sc.SetState(TC_POINTER);
			}
			else if (sc.Match('\r') || sc.Match('\n'))
			{
				LexerTrace(sc, "TC_POINTER", "TC_INVALID.1");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			else
			{
				LexerTrace(sc, "TC_POINTER", "TC_INVALID.2");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			break;
		case TC_ESCAPE:
			if (isGLS_PostEscape())
			{
				LexerTrace(sc, "TC_ESCAPE", "TC_DEFAULT.1");
				sc.SetState(TC_DEFAULT);
				// Still GLS_POST_ESCAPE
			}
			else if (isAtSign(sc.ch) && isAtSign(sc.chNext)) // check for escaped '@@'
			{ 
				escapelen++;
				LexerTrace(sc, "TC_ESCAPE", "3");
				sc.SetState(TC_ESCAPE);
				sc.ForwardSetState(TC_ESCAPE); // consume "@@", second '@' does not display in LexerTrace
				// Still GLS_ESCAPE
			}
			else if (isAtSign(sc.ch) && !isAtSign(sc.chNext)) // check for escape termination
			{
				LexerTrace(sc, "TC_ESCAPE", "4");
				sc.SetState(TC_ESCAPE);
				setGLS(GLS_POST_ESCAPE);
			}
			else if (escapelen == 0 && isAlnumUnderscore(sc.ch)) // first char of Escape must be alphanumeric & not space
			{
				escapelen++;
				LexerTrace(sc, "TC_ESCAPE", "1");
				sc.SetState(TC_ESCAPE);
				// Still GLS_ESCAPE
			}
			else if (escapelen > 0 && isIdentifierChar(sc.ch)) // includes space
			{
				escapelen++;
				LexerTrace(sc, "TC_ESCAPE", "2");
				sc.SetState(TC_ESCAPE);
				// Still GLS_ESCAPE
			}
			else if (sc.Match('\r') || sc.Match('\n')) // Incomplete Escape reaches end of line
			{
				LexerTrace(sc, "TC_ESCAPE", "TC_INVALID.1");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			else
			{
				LexerTrace(sc, "TC_ESCAPE", "TC_INVALID.2");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			break;
		case TC_VALUE:
			if (sc.Match('\r') || sc.Match('\n'))
			{
				LexerTrace(sc, "TC_VALUE", "TC_DEFAULT");
				sc.SetState(TC_DEFAULT);
			}
			else if (isInvalidControlChar(sc.ch))
			{
				LexerTrace(sc, "TC_VALUE", "TC_INVALID");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			else
			{
				LexerTrace(sc, "TC_VALUE", "1");
				sc.SetState(TC_VALUE);
			}
			break;
		case TC_INVALID:
			if (sc.Match('\r') || sc.Match('\n'))
			{
				LexerTrace(sc, "TC_INVALID", "TC_DEFAULT");
				sc.SetState(TC_DEFAULT);
			}
			else 
			{
				if (sc.atLineStart) 
				{
					// Reset the error state when starting the next GEDCOM line
					DebugTrace(TEXT("atLineStart.2 - sc.currentLine = %d, sc.currentPos = %d\r\n"), sc.currentLine, sc.currentPos);
					LexerTrace(sc, "TC_INVALID", "2");
					sc.SetState(TC_INVALID);
					sc.ChangeState(TC_DEFAULT);
				}
				else
				{
					LexerTrace(sc, "TC_INVALID", "1");
					sc.SetState(TC_INVALID);
				}
			}
			break;
		}

		// Determine what new state should be entered.
		if (sc.state == TC_DEFAULT) {
			if (sc.atLineStart) {
				DebugTrace(TEXT("\r\natLineStart.1 - sc.currentLine = %d, sc.currentPos = %d\r\n"), sc.currentLine, sc.currentPos);
				setGLS(GLS_INITIAL);
				taglen = 0;
				ptrlen = 0;
				idlen = 0;
				escapelen = 0;
			}
			if (isGLS_Initial() && isdigit(sc.ch)) {
				LexerTrace(sc, "TC_DEFAULT", "TC_LEVEL");
				sc.SetState(TC_LEVEL);
				setGLS(GLS_LEVEL);
			}
			else if (isGLS_PostEscape()) 
			{
				LexerTrace(sc, "TC_DEFAULT", "TC_VALUE.3");
				sc.SetState(TC_VALUE);
				setGLS(GLS_VALUE);
			}
			else if (isSpace(sc.ch) || sc.Match('\r') || sc.Match('\n'))
			{
				LexerTrace(sc, "TC_DEFAULT", "TC_DEFAULT.1");
				sc.SetState(TC_DEFAULT);
			}
			else if (isGLS_Initial()) // A level digit has not been encountered as first non-whitespace
			{
				LexerTrace(sc, "TC_DEFAULT", "TC_INVALID.1");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
			else if (isGLS_PostID() && isAlnumUnderscore(sc.ch)) // Level and ID have been captured, expecting Tag
			{
				taglen++;
				if (isUnderscore(sc.ch)) {
					LexerTrace(sc, "TC_DEFAULT", "TC_USER_TAG.2");
					sc.SetState(TC_USER_TAG);
					setGLS(GLS_USER_TAG);
				}
				else {
					LexerTrace(sc, "TC_DEFAULT", "TC_TAG.2");
					sc.SetState(TC_TAG);
					setGLS(GLS_TAG);
				}
			}
			else if (isGLS_PostLevel() && isAlnumUnderscore(sc.ch)) // Level has been captured, expecting Tag
			{
				taglen++;
				if (isUnderscore(sc.ch)) {
					LexerTrace(sc, "TC_DEFAULT", "TC_USER_TAG.1");
					sc.SetState(TC_USER_TAG);
					setGLS(GLS_USER_TAG);
				}
				else {
					LexerTrace(sc, "TC_DEFAULT", "TC_TAG.1");
					sc.SetState(TC_TAG);
					setGLS(GLS_TAG);
				}
			}
			else if (isGLS_PostLevel() && isAtSign(sc.ch))
			{
				idlen = 0;
				LexerTrace(sc, "TC_DEFAULT", "TC_ID");
				sc.SetState(TC_ID);
				setGLS(GLS_IDENTIFIER);
			}
			else if (isGLS_PostTag())  // Level and Tag have been captured
			{
				if (isAtSign(sc.ch)) // possible Pointer or Escape
				{
					if (isNumberSign(sc.chNext)) // check for Escape open
					{
						LexerTrace(sc, "TC_DEFAULT", "TC_ESCAPE");
						sc.SetState(TC_ESCAPE);
						sc.ForwardSetState(TC_ESCAPE); // consume "@#", '#' does not display in LexerTrace
						setGLS(GLS_ESCAPE);
					}
					else if (isAtSign(sc.chNext)) // check for literal '@'
					{
						LexerTrace(sc, "TC_DEFAULT", "TC_VALUE.2");
						sc.SetState(TC_VALUE);
						setGLS(GLS_VALUE);
					}
					else // is a Pointer
					{
						ptrlen = 0;
						LexerTrace(sc, "TC_DEFAULT", "TC_POINTER");
						sc.SetState(TC_POINTER);
						setGLS(GLS_POINTER);
					}
				}
				else if (isInvalidControlChar(sc.ch))
				{
					LexerTrace(sc, "TC_DEFAULT", "TC_INVALID.2");
					sc.SetState(TC_INVALID);
					setGLS(GLS_ERROR);
				}
				else // Level and Tag have been captured, expecting Value
				{
					LexerTrace(sc, "TC_DEFAULT", "TC_VALUE.1");
					sc.SetState(TC_VALUE);
					setGLS(GLS_VALUE);
				}
			}
			else if (isGLS_PostLevel()) // A level is followed by invalid characters
			{
				LexerTrace(sc, "TC_DEFAULT", "TC_INVALID.3");
				sc.SetState(TC_INVALID);
				setGLS(GLS_ERROR);
			}
		}
	}

	sc.Complete();
	DebugTrace(TEXT("GedcomLexer: Lex() - exit\r\n"));
}

/**
 * SC_FOLDLEVELNUMBERMASK - a mask for excluding flags and returning only the
 *                     folding level nnumber.     
 * SC_FOLDLEVELBASE -  The top folding level must start at this value (0x400),
 *                     with subsequent levels being SC_FOLDLEVELBASE+1, SC_FOLDLEVELBASE+2, ...
 * GedcomLexer's folding levels are numbered as SC_FOLDLEVELBASE+(GEDCOM line level).
 * This macro extracts the GEDCOM level from a line's LevelAt() return value
 */
#define ExtractGedLevel(level_at)  (level_at & SC_FOLDLEVELNUMBERMASK) & (~SC_FOLDLEVELBASE)

/**
 * @brief Process document buffer line by line, use GEDCOM level
 *    to assign Fold points at level 0 (beginning of logical GEDCOM records)
 *    and at lines that precede a line where the level is greater.
 * @param startPos Starting character position for document buffer
 * @param lengthDoc Length of this document buffer
 * @param initStyle  
 * @param pAccess Pointer to IDocument instance
 * @remarks GEDCOM files do not have lines with only whitespace. So there is
 *   no need to examine lines for all whitespace to set the SC_FOLDLEVELWHITEFLAG
 *   flag for the line.
 */
void SCI_METHOD GedcomLexer::Fold(Sci_PositionU startPos, Sci_Position lengthDoc, int /*initStyle*/, IDocument* pAccess)
{
	DebugTrace(TEXT("GedcomLexer: Fold() - startPos = %d\r\n"), startPos);
	// Accessor styler(pAccess, nullptr);
	Lexilla::LexAccessor styler(pAccess);
    
    // The loop will range over characters from startPos to less than endPos
	Sci_PositionU endPos = startPos + lengthDoc;
	DebugTrace(TEXT("GedcomLexer: Fold() - length = %d, endPos = %d\r\n"), lengthDoc, endPos);

    // Get the line number corresponding to the startPos; lineCurrent is
    //  incremented when each end-of-line is encountered.
    // *The line number is zero-based*
	int lineCurrent = styler.GetLine(startPos);
    DebugTrace(TEXT("lineCurrent = %d\r\n"), lineCurrent);

    int levelPrev = SC_FOLDLEVELBASE;
    // If we are not at the beginning position in the file, then
    //   find the level (with flags) assigned to the last visited line
    if (lineCurrent > 0)
    {
        levelPrev = styler.LevelAt(lineCurrent-1);
        DebugTrace(TEXT("levelPrev = 0x%04x at line %d\r\n"), levelPrev, lineCurrent);
    }

	char chNext = styler[startPos];

	bool haveLevel = false;
	int gedLevel = 0;
    // The line is assigned the GEDCOM level, so extract it as previous line's value
    int prevGedLevel = ExtractGedLevel(levelPrev);

    // Loop over the buffer range and mark fold headers
	for (Sci_PositionU i = startPos; i < endPos; i++)
	{
		char ch = chNext;
		chNext = styler.SafeGetCharAt(i + 1);
        // Account for Windows, Linux, or Mac end-of-line sequences
		bool atEOL = (ch == '\r' && chNext != '\n') || (ch == '\n');
        
        // Only recognize initial digits for determining level
		if (!haveLevel && isdigit(ch))
		{
			gedLevel = ch - 0x30;
			if (isdigit(chNext))
			{
				gedLevel = (gedLevel * 10) + (chNext - 0x30);
			}
            
            haveLevel = true;
		}

        // When line is complete, decide its fate
        if (atEOL)
        {
			haveLevel = false;
            if (gedLevel == 0)
            {
                // Always make level 0 lines, parent Fold headers
                styler.SetLevel(lineCurrent, SC_FOLDLEVELBASE | SC_FOLDLEVELHEADERFLAG);
                DebugTrace(TEXT("A.level = 0x%04x at line %d\r\n"), styler.LevelAt(lineCurrent), lineCurrent+1);
            }
            else if (gedLevel > prevGedLevel)
            {
                // If the level increases from the previous line, make the previous line a Fold header
                styler.SetLevel(lineCurrent-1, SC_FOLDLEVELBASE | SC_FOLDLEVELHEADERFLAG | prevGedLevel);
                styler.SetLevel(lineCurrent, SC_FOLDLEVELBASE | gedLevel);
                DebugTrace(TEXT("B.level = 0x%04x at line %d\r\n"), styler.LevelAt(lineCurrent-1), lineCurrent);
                DebugTrace(TEXT("B.level = 0x%04x at line %d\r\n"), styler.LevelAt(lineCurrent), lineCurrent + 1);
            }
            else
            {
                styler.SetLevel(lineCurrent, SC_FOLDLEVELBASE | gedLevel);
                DebugTrace(TEXT("C.level = 0x%04x at line %d\r\n"), styler.LevelAt(lineCurrent), lineCurrent + 1);
            }

            // Start next line
            ++lineCurrent;
            haveLevel = false;
            prevGedLevel = gedLevel;
        }
    }

	styler.Flush();
	DebugTrace(TEXT("GedcomLexer: Fold() - exit\r\n"));
}


void* SCI_METHOD GedcomLexer::PrivateCall(int /*operation*/, void* /*pointer*/) 
{
	return nullptr;
}

}	// namespace GedcomLexer

