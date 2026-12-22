/*
 * NPLX: the lexer part of upstream src/hlasm_ilexer.cpp (Lexilla exports visible, strcasecmp); the Notepad++ glue
 * (Win32) is HLASMLexer.cpp.
 * hlasm_ilexer.cpp -- HLASM as a real Lexilla/Scintilla ILexer5 lexer.
 *
 * This is the "proper" version of the highlighter: instead of painting
 * styles over the top via SendMessage (which Notepad++'s own lexing
 * fights, hence the flicker), this registers as the buffer's actual
 * lexer. Notepad++ then owns nothing on top of it, so the highlighting
 * just sticks. Same brain as the plugin (hlasm_core.h); different socket.
 *
 * Built with MinGW-w64 for x64 Notepad++. On 64-bit Windows there is one
 * calling convention, so the GCC<->MSVC vtable ABI is compatible for a
 * single-inheritance pure-virtual interface like ILexer5.
 */

#include <stdint.h>   /* intptr_t, for Sci_Position.h (it only pulls stddef.h) */

#include "ILexer.h"
#include "Lexilla.h"
#include "hlasm_core.h"

#include <cstring>
#include <strings.h> // NPLX: strcasecmp (was _stricmp)
#include "PluginInterface.h" // NPLX: NPLX_PLUGIN_EXPORT

using namespace Scintilla;

namespace {

/* Style names handed to Notepad++ so it can map styles to colours.
 * Order MUST match the S_* enum in hlasm_core.h. */
static const char *kStyleNames[HLASM_NUM_STYLES] = {
    "default", "label", "operation", "operand", "comment",
    "string", "number", "continuation", "sequence", "register"
};

/* Lexer identifier. Not in SciLexer.h (this is an external lexer), so use a
 * private high value. Notepad++ keys external lexers by name, not this id. */
#define HLASM_LEXER_ID 9001

class LexerHLASM : public ILexer5 {
public:
    LexerHLASM() {}
    virtual ~LexerHLASM() {}

    /* ---- ILexer4 ---- */
    int SCI_METHOD Version() const override { return lvRelease5; }
    void SCI_METHOD Release() override { delete this; }

    const char * SCI_METHOD PropertyNames() override { return ""; }
    int SCI_METHOD PropertyType(const char *) override { return 0; }
    const char * SCI_METHOD DescribeProperty(const char *) override { return ""; }
    Sci_Position SCI_METHOD PropertySet(const char *, const char *) override { return -1; }
    const char * SCI_METHOD DescribeWordListSets() override { return ""; }
    Sci_Position SCI_METHOD WordListSet(int, const char *) override { return -1; }

    void SCI_METHOD Lex(Sci_PositionU startPos, Sci_Position lengthDoc,
                        int initStyle, IDocument *pAccess) override;
    void SCI_METHOD Fold(Sci_PositionU, Sci_Position, int, IDocument *) override {}

    void * SCI_METHOD PrivateCall(int, void *) override { return nullptr; }
    int SCI_METHOD LineEndTypesSupported() override { return 0; }

    int SCI_METHOD AllocateSubStyles(int, int) override { return -1; }
    int SCI_METHOD SubStylesStart(int) override { return -1; }
    int SCI_METHOD SubStylesLength(int) override { return 0; }
    int SCI_METHOD StyleFromSubStyle(int subStyle) override { return subStyle; }
    int SCI_METHOD PrimaryStyleFromStyle(int style) override { return style; }
    void SCI_METHOD FreeSubStyles() override {}
    void SCI_METHOD SetIdentifiers(int, const char *) override {}
    int SCI_METHOD DistanceToSecondaryStyles() override { return 0; }
    const char * SCI_METHOD GetSubStyleBases() override { return ""; }

    int SCI_METHOD NamedStyles() override { return HLASM_NUM_STYLES; }
    const char * SCI_METHOD NameOfStyle(int style) override {
        return (style >= 0 && style < HLASM_NUM_STYLES) ? kStyleNames[style] : "";
    }
    const char * SCI_METHOD TagsOfStyle(int) override { return ""; }
    const char * SCI_METHOD DescriptionOfStyle(int) override { return ""; }

    /* ---- ILexer5 ---- */
    const char * SCI_METHOD GetName() override { return "HLASM"; }
    int SCI_METHOD GetIdentifier() override { return HLASM_LEXER_ID; }
    const char * SCI_METHOD PropertyGet(const char *) override { return ""; }
};

void SCI_METHOD LexerHLASM::Lex(Sci_PositionU startPos, Sci_Position lengthDoc,
                                int /*initStyle*/, IDocument *pAccess) {
    const Sci_Position docLen = pAccess->Length();
    const Sci_Position startLine = pAccess->LineFromPosition((Sci_Position)startPos);

    Sci_Position endPos = (Sci_Position)startPos + lengthDoc;
    if (endPos > docLen) endPos = docLen;
    const Sci_Position endLine =
        pAccess->LineFromPosition(endPos > 0 ? endPos - 1 : 0);

    /* Continuation state carried in from the previous line (line-state),
     * so re-lexing a slice mid-document resumes correctly. */
    int prevState = (startLine > 0) ? (pAccess->GetLineState(startLine - 1) & 3) : 0;

    for (Sci_Position line = startLine; line <= endLine; line++) {
        const Sci_Position ls = pAccess->LineStart(line);
        const Sci_Position lnext = pAccess->LineStart(line + 1);
        int rawLen = (int)(lnext - ls);

        if (rawLen <= 0) {
            pAccess->StartStyling(ls);
            pAccess->SetLineState(line, 0);
            prevState = 0;
            continue;
        }
        if (rawLen > MAX_LINE - 1) rawLen = MAX_LINE - 1;

        char buf[MAX_LINE];
        char sty[MAX_LINE];
        pAccess->GetCharRange(buf, ls, rawLen);
        buf[rawLen] = '\0';

        /* Strip the line ending to get content length; the ending bytes
         * stay S_DEFAULT. */
        int n = rawLen;
        while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n')) n--;

        memset(sty, S_DEFAULT, rawLen);
        const int newState = LexLine(buf, sty, n, prevState);

        pAccess->StartStyling(ls);
        pAccess->SetStyles(rawLen, sty);

        pAccess->SetLineState(line, newState);
        prevState = newState;
    }
}

LexerHLASM *FactoryHLASM() { return new LexerHLASM(); }

} /* anonymous namespace */

/* ---- Lexilla exports (Notepad++ loads these) ---- */

extern "C" {

NPLX_PLUGIN_EXPORT ILexer5 * LEXILLA_CALL CreateLexer(const char *name) {
    if (name && strcasecmp(name, "HLASM") == 0) return FactoryHLASM();
    return nullptr;
}

NPLX_PLUGIN_EXPORT int LEXILLA_CALL GetLexerCount(void) { return 1; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL GetLexerName(unsigned int index, char *name, int buflength) {
    if (buflength <= 0) return;
    name[0] = '\0';
    if (index == 0) {
        strncpy(name, "HLASM", buflength - 1);
        name[buflength - 1] = '\0';
    }
}

NPLX_PLUGIN_EXPORT LexerFactoryFunction LEXILLA_CALL GetLexerFactory(unsigned int index) {
    return (index == 0) ? reinterpret_cast<LexerFactoryFunction>(FactoryHLASM) : nullptr;
}

NPLX_PLUGIN_EXPORT const char * LEXILLA_CALL GetNameSpace(void) { return ""; }

NPLX_PLUGIN_EXPORT const char * LEXILLA_CALL GetLibraryPropertyNames(void) { return ""; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL SetLibraryProperty(const char *, const char *) {}

} /* extern "C" */
