// The regular expressions of editor.search(), research(), replace() and rereplace() for the Npp module. GPL v2 or later.
#pragma once
#include <cstddef>

namespace pyscr::regex
{
enum Flags { IgnoreCase = 2, DotAll = 16, WholeDoc = 0x10000000, Utf8 = 0x20000000, Literal = 0x40000000 };

// nullptr and a message in error if the expression is not valid. The text must live as long as the engine.
void* open(const char* pattern, size_t patternLength, const char* text, size_t length, ptrdiff_t start, int flags, char* error, size_t errorSize);
// the start and end of each group (-1: unmatched); the number of groups, 0: no more matches, -1: too complex
int next(void* engine, ptrdiff_t* spans, int maxGroups);
// malloc'ed
char* expand(void* engine, const char* format, size_t formatLength, size_t* size);
int group(void* engine, const char* name); // -1: no such group
void close(void* engine);
}
