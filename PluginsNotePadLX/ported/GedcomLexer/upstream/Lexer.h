/*
  GedcomLexer: GEDCOM lexer plugin for Notepad++
  Copyright (C) 2014-2019 Stanley Mitchell <http://www.genapps.net>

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

#ifndef GEDCOMLEXER_LEXER_H_
#define GEDCOMLEXER_LEXER_H_

#include <string>
#include <string_view>

#include "Scintilla.h"
#include "Sci_Position.h"
#include "ILexer.h"
#include "LexAccessor.h"
#include "LexerModule.h"
#include "StyleContext.h"
#include "CharacterSet.h"
#include "DefaultLexer.h"

using namespace Scintilla;

namespace GedcomLexer {

class GedcomLexer : public Lexilla::DefaultLexer
	{
public:
	GedcomLexer(const char* languageName_, int language_) : Lexilla::DefaultLexer(languageName_, language_) {}
	virtual ~GedcomLexer() {}

	static Scintilla::ILexer5* LexerFactory();

	// ILexer
	void        SCI_METHOD Release();
	int         SCI_METHOD Version() const;
	void        SCI_METHOD Lex(Sci_PositionU startPos, Sci_Position lengthDoc, int initStyle, IDocument* pAccess);
	void        SCI_METHOD Fold(Sci_PositionU startPos, Sci_Position lengthDoc, int initStyle, IDocument* pAccess);
	void*       SCI_METHOD PrivateCall(int operation, void* pointer);

	// ILexer5 Methods
	const char* SCI_METHOD PropertyGet(const char* key) override;

private:

	enum GedcomLineState
	{
		GLS_INITIAL,
		GLS_LEVEL,
		GLS_POST_LEVEL,
		GLS_IDENTIFIER,
		GLS_POST_ID,
		GLS_TAG,
		GLS_USER_TAG,
		GLS_POST_TAG,
		GLS_ESCAPE,
		GLS_POST_ESCAPE,
		GLS_POINTER,
		GLS_POST_POINTER,
		GLS_VALUE,
		GLS_ERROR
	};
	GedcomLineState gedLineState = GLS_INITIAL;
	void setGLS(GedcomLineState gls) { gedLineState = gls; }
	bool isGLS_Initial() { return gedLineState == GLS_INITIAL; }
	bool isGLS_PostLevel() { return gedLineState == GLS_POST_LEVEL; }
	bool isGLS_PostTag() { return gedLineState == GLS_POST_TAG; }
	bool isGLS_PostID() { return gedLineState == GLS_POST_ID; }
	bool isGLS_PostPointer() { return gedLineState == GLS_POST_POINTER; }
	bool isGLS_PostEscape() { return gedLineState == GLS_POST_ESCAPE; }
	bool isGLS_Error() { return gedLineState == GLS_ERROR; }

	bool isSpace(int ch)                     { return ch == 0x20; }
	bool isNumberSign(int ch)                { return ch == 0x23; }
	bool isAtSign(int ch)                    { return ch == 0x40; }
	bool isUnderscore(int ch)                { return ch == 0x5f; }
	bool isAlnumUnderscore(int ch)           { return (Lexilla::IsAlphaNumeric(ch) || ch == 0x5f); }

#ifdef _DEBUG
	void DumpCharPosition(Lexilla::StyleContext& sc, char* curState, char* newState);
#define LexerTrace DumpCharPosition
#else
#define LexerTrace(...) ((void)0) // NPLX: was empty (comma-expression warnings)
#endif

	static bool m_bIdentifierChar[];
	bool isIdentifierChar(int ch);
	bool isPointerChar(int ch);
	static bool m_bInvalidControlChar[];
    bool isInvalidControlChar(int ch);

	enum TextColor
	{
		TC_DEFAULT,
		TC_LEVEL,
		TC_TAG,
		TC_ID,
		TC_POINTER,
		TC_INVALID,
		TC_VALUE,
		TC_ESCAPE,
		TC_USER_TAG,
		TC_EXTRA2
	};
};

} // namespace GedcomLexer

#endif
