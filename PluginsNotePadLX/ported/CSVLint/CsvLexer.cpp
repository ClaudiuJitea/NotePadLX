// CSV Lint for NotePadLX: PluginInfrastructure/Lexer.cs, the "CSVLint" lexer (one color per column, cycling through
// the ColumnColor styles; fixed width columns; quoted values over several lines kept by the line state).
// Copyright (C) Bas de Reuver. GNU General Public License v3, see LICENSE.

#include "CsvLint.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "ILexer.h"
#include "Scintilla.h"
#include "SciLexer.h"
#include "Lexilla.h"
#include "LexerModule.h"
#include "DefaultLexer.h"
#include "NplxPluginKit.h"

namespace csvlint
{
int g_lexerColorsMax = -1;
}

namespace
{
using Scintilla::IDocument;

// NPLX: the properties belong to each lexer instance (one per document), upstream kept them in static fields shared by
// all documents
class CsvLexer : public Lexilla::DefaultLexer
{
public:
	CsvLexer() : Lexilla::DefaultLexer("CSVLint", SCLEX_AUTOMATIC) {}

	static Scintilla::ILexer5* LexerFactory() { return new CsvLexer(); }

	void SCI_METHOD Release() override { delete this; }
	int SCI_METHOD Version() const override { return Scintilla::lvRelease5; }

	const char* SCI_METHOD PropertyNames() override { return "fold\nfold.compact\nseparatorcolor\nseparator"; }
	int SCI_METHOD PropertyType(const char* name) override
	{
		return name && std::strcmp(name, "separator") == 0 ? SC_TYPE_STRING : SC_TYPE_BOOLEAN;
	}
	const char* SCI_METHOD DescribeProperty(const char* name) override
	{
		if (!name)
			return "";
		if (std::strcmp(name, "fold") == 0)
			return "Enable or disable the folding functionality.";
		if (std::strcmp(name, "fold.compact") == 0)
			return "If set to 0 closing tag is visible when collapsed else hidden.";
		if (std::strcmp(name, "separatorcolor") == 0)
			return "Include separator in syntax highlighting colors.";
		if (std::strcmp(name, "separator") == 0)
			return "Separator character for syntax highlighting csv data";
		return "";
	}

	Sci_Position SCI_METHOD PropertySet(const char* key, const char* val) override
	{
		const std::string name = key ? key : "";
		const std::string value = val ? val : "";
		if (name == "separator" && !value.empty())
			_separatorChar = static_cast<unsigned char>(value.back()); // the last byte, as upstream (for UTF-8 separators like ¬)
		else if (name == "fixedwidths")
		{
			_fixedWidths.clear();
			size_t start = 0;
			while (start <= value.size())
			{
				const size_t comma = value.find(',', start);
				const std::string part = value.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
				if (!part.empty())
					_fixedWidths.push_back(std::atoi(part.c_str()));
				if (comma == std::string::npos)
					break;
				start = comma + 1;
			}
			_separatorChar = 0;
		}
		else if (name == "skiplines")
			_skipLines = std::atoi(value.c_str());
		else if (name == "commentchar")
			_commentChar = value.empty() ? 0 : static_cast<unsigned char>(value[0]);
		else
			_bools[name] = value != "0";
		return 0;
	}

	const char* SCI_METHOD PropertyGet(const char* key) override
	{
		const std::string name = key ? key : "";
		_propertyValue.clear();
		if (name == "separator")
			_propertyValue = std::string(1, static_cast<char>(_separatorChar));
		else if (auto it = _bools.find(name); it != _bools.end())
			_propertyValue = it->second ? "1" : "0";
		return _propertyValue.c_str();
	}

	int SCI_METHOD NamedStyles() override { return 1; }
	const char* SCI_METHOD NameOfStyle(int) override { return "SCE_CSVLINT_DEFAULT"; }
	const char* SCI_METHOD TagsOfStyle(int) override { return "default"; }
	const char* SCI_METHOD DescriptionOfStyle(int) override { return "Default style"; }

	void SCI_METHOD Fold(Sci_PositionU, Sci_Position, int, IDocument*) override {}

	void SCI_METHOD Lex(Sci_PositionU startPos, Sci_Position lengthDoc, int, IDocument* pAccess) override;

private:
	void style(IDocument* doc, Sci_Position pos, Sci_Position len, int st)
	{
		if (len <= 0)
			return;
		doc->StartStyling(pos);
		doc->SetStyleFor(len, static_cast<char>(st));
	}

	int _separatorChar = ';';
	std::vector<int> _fixedWidths;
	int _skipLines = 0;
	int _commentChar = 0;
	std::map<std::string, bool> _bools{{"fold", true}, {"fold.compact", false}, {"separatorcolor", false}, {"separator", false}};
	std::string _propertyValue;
};

void CsvLexer::Lex(Sci_PositionU startPos, Sci_Position lengthDoc, int, IDocument* pAccess)
{
	const Sci_Position length = lengthDoc;
	const Sci_Position start = static_cast<Sci_Position>(startPos);
	if (length <= 0)
		return;
	std::vector<unsigned char> content(static_cast<size_t>(length));
	pAccess->GetCharRange(reinterpret_cast<char*>(content.data()), start, length);

	int idx = 1;
	Sci_Position i = 0;
	Sci_Position lineCurrent = pAccess->LineFromPosition(start);
	bool isEOL = false;
	bool quote = false;

	// when redrawing, it can be middle of a quoted text so continue with the same color from there
	if (start > 0)
	{
		idx = static_cast<unsigned char>(pAccess->StyleAt(start));
		if (idx == 0)
			idx = 1;
	}
	// a previous line that ends with an open quote: its state is the style index of the quoted value
	if (lineCurrent > 0)
	{
		const int lineState = pAccess->GetLineState(lineCurrent - 1);
		if (lineState > 0)
		{
			quote = true;
			idx = lineState;
		}
	}

	const int IDX_MAX = csvlint::g_lexerColorsMax > 0 ? csvlint::g_lexerColorsMax : 12;

	// the skipped lines are not colored
	if (lineCurrent < _skipLines)
	{
		const Sci_Position skipEnd = pAccess->LineStart(_skipLines);
		i = std::min(skipEnd - start, length);
		style(pAccess, start, i, 0);
	}

	isEOL = false;
	Sci_Position start_col = i;
	Sci_Position end_col = 0;
	bool bNextCol = false;
	const bool sepcol = _bools["separatorcolor"];

	if (_separatorChar == 0)
	{
		size_t colidx = 0;
		int widthcount = _fixedWidths.empty() ? 9999 : _fixedWidths[0];
		while (i < length)
		{
			const unsigned char cur = content[static_cast<size_t>(i)];
			i++;
			if (cur == '\n' || cur == '\r')
			{
				isEOL = true;
				end_col = i;
			}
			widthcount--;
			if (widthcount == 0)
			{
				bNextCol = true;
				end_col = i;
			}
			if (bNextCol || isEOL)
			{
				if (end_col != start_col)
					style(pAccess, start + start_col, end_col - start_col, idx);
				colidx++;
				if (isEOL)
					colidx = 0;
				idx++;
				if (idx > IDX_MAX || isEOL)
					idx = 1;
				if (colidx < _fixedWidths.size())
					widthcount = _fixedWidths[colidx];
				else
				{
					widthcount = 9999; // the rest of the line
					idx = 0;           // no color for an incorrect column
				}
				if (isEOL)
					lineCurrent++;
				bNextCol = false;
				isEOL = false;
				start_col = i;
			}
		}
	}
	else
	{
		const int quote_char = csvlint::settings().DefaultQuoteChar.unicode();
		bool whitespace = true; // a value of just two quotes "" right at the start of a line
		bool iscomment = false;
		bool newline = true;
		while (i < length - 1)
		{
			const unsigned char cur = content[static_cast<size_t>(i)];
			const unsigned char next = content[static_cast<size_t>(i + 1)];
			if (newline)
			{
				iscomment = cur == _commentChar;
				newline = false;
				if (iscomment)
					idx = 0;
			}
			if (iscomment)
			{
			}
			else if (!quote)
			{
				if (cur == quote_char && whitespace)
				{
					quote = true;
					whitespace = false;
				}
				else if (cur == _separatorChar)
				{
					bNextCol = true;
					end_col = i;
				}
				if (whitespace && cur != ' ')
					whitespace = false;
			}
			else
			{
				if (cur == quote_char && next == quote_char)
					i++;
				else if (cur == quote_char)
					quote = false;
			}
			if (cur == '\r' && next == '\n')
			{
				isEOL = true;
				end_col = i;
				i++;
			}
			else if (cur == '\n' || cur == '\r')
			{
				isEOL = true;
				end_col = i;
			}
			if (bNextCol || isEOL)
			{
				if (sepcol && !isEOL)
					end_col++;
				style(pAccess, start + start_col, end_col - start_col, idx);
				if (!sepcol)
					style(pAccess, start + i, 1, 0);
				if (!quote)
				{
					if (++idx > IDX_MAX || isEOL)
						idx = 1;
				}
				if (isEOL)
				{
					pAccess->SetLineState(lineCurrent, quote ? idx : 0);
					lineCurrent++;
					newline = true;
				}
				bNextCol = false;
				isEOL = false;
				start_col = i + 1;
				whitespace = true;
			}
			i++;
		}
	}
	if (length - start_col > 0)
	{
		style(pAccess, start + start_col, length - start_col, idx);
		if (_separatorChar != 0 && !sepcol && content[static_cast<size_t>(length - 1)] == _separatorChar)
			style(pAccess, start + i, 1, 0);
	}
}
} // namespace

// ---- the Lexilla exports
extern "C" {

NPLX_PLUGIN_EXPORT int LEXILLA_CALL GetLexerCount(void)
{
	return 1;
}

NPLX_PLUGIN_EXPORT void LEXILLA_CALL GetLexerName(unsigned int index, char* name, int buflength)
{
	if (!name || buflength <= 0)
		return;
	name[0] = '\0';
	if (index == 0)
	{
		std::strncpy(name, "CSVLint", static_cast<size_t>(buflength) - 1);
		name[buflength - 1] = '\0';
	}
}

NPLX_PLUGIN_EXPORT LexerFactoryFunction LEXILLA_CALL GetLexerFactory(unsigned int index)
{
	return index == 0 ? CsvLexer::LexerFactory : nullptr;
}

NPLX_PLUGIN_EXPORT Scintilla::ILexer5* LEXILLA_CALL CreateLexer(const char* name)
{
	if (name && std::strcmp(name, "CSVLint") == 0)
		return CsvLexer::LexerFactory();
	return nullptr;
}

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetNameSpace(void)
{
	return "";
}

NPLX_PLUGIN_EXPORT const char* LEXILLA_CALL GetLibraryPropertyNames(void)
{
	return "";
}

NPLX_PLUGIN_EXPORT void LEXILLA_CALL SetLibraryProperty(const char*, const char*) {}

} // extern "C"
