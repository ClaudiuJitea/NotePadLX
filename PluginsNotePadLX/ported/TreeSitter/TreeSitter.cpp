// TreeSitterLexer 1.4.3 (Tuomas Hietanen), ported to NotePadLX (Linux). GNU GPL v2 or later (see LICENSE).
// https://github.com/Thorium/NppTreeSitter
//
// Syntax highlighting and code folding from tree-sitter grammars, for the languages of the Language menu and by file name,
// extension, shebang or emacs mode line (Auto-detect); go to / select definition, next / previous definition, expand / shrink
// the selection by syntax node, occurrences of the symbol under the caret, symbol path. This file is upstream's dllmain.cpp.
//
// NPLX: the grammars (tree-sitter-<language>.so and their .scm queries) are in <plugins config>/TreeSitterGrammars, not in
//   the plugin's folder, which may be read-only.
// NPLX: the JSON grammar comes with the plugin. "Install Missing Bundled Grammar" can also, after asking, download the source
//   of any other grammar of grammars.json from GitHub and compile it (build-grammars.py, with python3 and cc), as upstream's
//   build-grammars.ps1 does with MSVC; upstream's releases come with the compiled DLLs.
// NPLX: colors for dark backgrounds too, and the default text in the theme's color (upstream: one palette, black text).
// NPLX: TreeSitter.xml (upstream TreeSitterLexer.xml) claims no file extensions: with them, a file whose grammar is not
//   installed would lose its built-in highlighting.
// NPLX: auto-detection writes nothing to the status bar when a file has no grammar (it runs on every tab change).
// NPLX: the occurrence indicator is reserved from the editor (upstream: 17, which another plugin may have).
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TreeSitterLexer.h"

#include <tree_sitter/api.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>

#include "nplx_port_info.h"

using Scintilla::ILexer5;
using nplx::host;

// Indicator slot for symbol occurrence highlighting: -1 not asked for yet, -2 none left
int kOccurrenceIndicator = -1;

bool HasOccurrenceIndicator()
{
    if (kOccurrenceIndicator == -1) {
        int id = -1;
        kOccurrenceIndicator = host().npp(NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&id)) && id >= 0 ? id : -2;
    }
    return kOccurrenceIndicator >= 0;
}

// Skip per-caret-move reparsing on very large documents.
constexpr Sci_Position kMaxOccurrenceDocBytes = 2 * 1024 * 1024;

static const int kFuncItemCount = 14;

extern FuncItem g_funcItems[kFuncItemCount];

// ============================================================================
// Globals
// ============================================================================
static bool g_autoDetectEnabled = true;
static bool g_highlightOccurrencesEnabled = true;

namespace {

// Indices into g_funcItems (separators occupy 2, 7 and 12)
constexpr int kAutoDetectCommandIndex = 0;
constexpr int kInstallBundledGrammarCommandIndex = 1;
constexpr int kGoToDefinitionCommandIndex = 3;
constexpr int kSelectDefinitionCommandIndex = 4;
constexpr int kNextDefinitionCommandIndex = 5;
constexpr int kPrevDefinitionCommandIndex = 6;
constexpr int kExpandSelectionCommandIndex = 8;
constexpr int kShrinkSelectionCommandIndex = 9;
constexpr int kHighlightOccurrencesCommandIndex = 10;
constexpr int kShowSymbolPathCommandIndex = 11;

std::string DetectTreeSitterLanguageForFile(const std::wstring& path, const std::string& contentHint = {});
std::string GetDocumentTextPrefix(HWND hSci, Sci_Position maxBytes);
void UpdateSyntaxCommandStates();

struct TagEntry {
    std::string name;
    std::string role;
    std::string kind;
    bool hasSymbolRange = false;
    uint32_t symbolStartByte = 0;
    uint32_t symbolEndByte = 0;
    uint32_t startByte = 0;
    uint32_t endByte = 0;
};

struct LocalDef {
    std::string name;
    uint32_t startByte = 0;
    uint32_t endByte = 0;
    uint32_t scopeStartByte = 0;
    uint32_t scopeEndByte = 0;
};

struct LocalScopeInfo {
    uint32_t startByte = 0;
    uint32_t endByte = 0;
    bool inherits = true;
};

struct SymbolOccurrence {
    std::string name;
    uint32_t startByte = 0;
    uint32_t endByte = 0;
    bool valid = false;
};

std::wstring ToLower(const std::wstring& value)
{
    std::wstring lower = value;
    for (auto& ch : lower)
        ch = static_cast<wchar_t>(std::towlower(ch));
    return lower;
}

std::string ToLowerAscii(const std::string& value)
{
    std::string lower = value;
    for (auto& ch : lower)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return lower;
}

HWND GetCurrentScintilla()
{
    int which = MAIN_VIEW;
    if (!ts::send(host().data()._nppHandle, NPPM_GETCURRENTSCINTILLA, 0,
            reinterpret_cast<LPARAM>(&which))) {
        return host().data()._scintillaMainHandle;
    }
    return which == SUB_VIEW ? host().data()._scintillaSecondHandle : host().data()._scintillaMainHandle;
}

std::string GetCurrentLexerName(HWND hSci)
{
    if (!hSci)
        return {};
    const auto length = static_cast<int>(ts::send(hSci, SCI_GETLEXERLANGUAGE));
    if (length <= 0)
        return {};
    std::string lexerName(static_cast<size_t>(length) + 1, '\0');
    ts::send(hSci, SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexerName.data()));
    lexerName.resize(static_cast<size_t>(length));
    return lexerName;
}


std::wstring GetCurrentFilePath() { return nplx::widen(host().currentPath()); }

std::wstring GetFileExtensionLower(const std::wstring& path)
{
    const auto slash = path.find_last_of(L"//");
    const auto dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash))
        return {};
    return ToLower(path.substr(dot + 1));
}

std::wstring GetFileNameLower(const std::wstring& path)
{
    const auto slash = path.find_last_of(L"//");
    const std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    return ToLower(name);
}

std::wstring GetModuleDirectory() { return ts::moduleDir(); }


bool FileExists(const std::wstring& path) { return ts::fileExists(path); }

bool EnsureDirectoryExists(const std::wstring& path)
{
    std::error_code ec;
    ts::fs::create_directories(ts::path(path), ec);
    return ts::fs::is_directory(ts::path(path), ec);
}

bool CopyFileIfExists(const std::wstring& source, const std::wstring& destination) { return ts::copyFile(source, destination); }

std::wstring GetDeployedGrammarDirectory()
{
    TreeSitterRegistry::Instance().Initialize();
    return TreeSitterRegistry::Instance().GetGrammarDir();
}

std::wstring GetBundledGrammarPackageDirectory()
{
    const std::wstring moduleDir = GetModuleDirectory();
    if (moduleDir.empty())
        return {};
    return moduleDir + L"/BundledTreeSitterGrammars";
}

bool IsGrammarInstalled(const std::string& language)
{
    if (language.empty())
        return false;

    const std::wstring grammarDir = GetDeployedGrammarDirectory();
    if (grammarDir.empty())
        return false;

    const std::wstring languageW(language.begin(), language.end());
    return FileExists(grammarDir + L"/tree-sitter-" + languageW + L".so") &&
        FileExists(grammarDir + L"/" + languageW + L"-highlights.scm");
}

bool IsBundledGrammarBuildAvailable(const std::string& language)
{
    if (language.empty())
        return false;

    const std::wstring bundledGrammarDir = GetBundledGrammarPackageDirectory();
    if (bundledGrammarDir.empty())
        return false;

    const std::wstring languageW(language.begin(), language.end());
    return FileExists(bundledGrammarDir + L"/tree-sitter-" + languageW + L".so") &&
        FileExists(bundledGrammarDir + L"/" + languageW + L"-highlights.scm");
}

// The entry of grammars.json with this language: upstream's build-grammars.ps1 builds them, here build-grammars.py
bool CanBuildGrammar(const std::string& language)
{
    static const std::unordered_set<std::string> kBuildable = [] {
        std::unordered_set<std::string> names = { "tsx", "ocaml_interface", "fsharp_signature", "markdown_inline" };
        std::ifstream in(ts::path(ts::moduleDir()) / "grammars" / "grammars.json");
        const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string mark = "/tree-sitter-"; // "repo": "<owner>/tree-sitter-<language>"
        for (size_t at = json.find(mark); at != std::string::npos; at = json.find(mark, at + 1)) {
            const size_t from = at + mark.size();
            names.insert(json.substr(from, json.find('"', from) - from));
        }
        return names;
    }();
    return kBuildable.count(language) != 0;
}

bool CanInstallBundledGrammarForCurrentFile(HWND hSci)
{
    if (!hSci)
        return false;
    const std::string language = DetectTreeSitterLanguageForFile(GetCurrentFilePath(), GetDocumentTextPrefix(hSci, 2048));
    return !language.empty() && !IsGrammarInstalled(language) &&
        (IsBundledGrammarBuildAvailable(language) || CanBuildGrammar(language));
}

// Apply the tree-sitter style palette directly to the Scintilla view. Notepad++
// only applies the <LexerType> WordsStyle colors from TreeSitterLexer.xml for
// menu-selected languages that have an entry there (the original curated set), and
// it does not restore external-lexer styles on session reload. Setting the colors
// here makes EVERY grammar color correctly regardless of menu exposure / XML.
void ApplyTreeSitterStyleColors(HWND hSci)
{
    // Indexed by TSStyle id (0..13); 0xRRGGBB, matching TreeSitterLexer.xml.
    static const int kFore[] = {
        0x000000, // 0 default
        0x008000, // 1 comment
        0x008000, // 2 commentDoc
        0x0000FF, // 3 keyword
        0x808080, // 4 string
        0xFF8000, // 5 number
        0x000080, // 6 operator
        0x800080, // 7 function
        0x008080, // 8 type
        0x804000, // 9 preprocessor
        0x800000, // 10 variable
        0xFF0000, // 11 constant
        0x404040, // 12 punctuation
        0x0000FF, // 13 tag
    };
    // NPLX: the same colors, lighter, for a dark background
    static const int kForeDark[std::size(kFore)] = {
        0x000000, 0x6A9955, 0x6A9955, 0x569CD6, 0xCE9178, 0xFFB366, 0xB4C8E8,
        0xDCB6E8, 0x4EC9B0, 0xD7A878, 0xE8A0A0, 0xFF8080, 0xB8B8B8, 0x569CD6,
    };
    const auto back = static_cast<unsigned>(ts::send(hSci, SCI_STYLEGETBACK, STYLE_DEFAULT));
    const bool dark = (back & 0xFF) * 299 + ((back >> 8) & 0xFF) * 587 + ((back >> 16) & 0xFF) * 114 < 128000;
    ts::send(hSci, SCI_STYLESETFORE, 0, ts::send(hSci, SCI_STYLEGETFORE, STYLE_DEFAULT));
    ts::send(hSci, SCI_STYLESETBACK, 0, back);
    for (int i = 1; i < static_cast<int>(std::size(kFore)); ++i) {
        const int rgb = dark ? kForeDark[i] : kFore[i];
        const int bgr = ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);
        ts::send(hSci, SCI_STYLESETFORE, static_cast<WPARAM>(i), bgr);
        ts::send(hSci, SCI_STYLESETBACK, static_cast<WPARAM>(i), back);
    }
    ts::send(hSci, SCI_STYLESETBOLD, 3, 1);    // keyword bold
    ts::send(hSci, SCI_STYLESETITALIC, 2, 1);  // doc comment italic
}

bool ActivateTreeSitterLexer(HWND hSci, const std::string& language)
{
    if (!hSci || language.empty())
        return false;

    // Initialize (scan once), not Refresh: this runs on every buffer
    // activation, and a Refresh here would rescan the grammar directory and
    // re-attempt LoadLibrary on known-broken DLLs each tab switch. Flows that
    // change the grammar directory (bundled install) call Refresh explicitly.
    TreeSitterRegistry::Instance().Initialize();
    const std::string lexerName = "treesitter." + language;
    Scintilla::ILexer5* lexer = TreeSitterRegistry::Instance().CreateLexer(lexerName.c_str());
    if (!lexer)
        return false;

    ts::send(hSci, SCI_SETILEXER, 0, reinterpret_cast<LPARAM>(lexer));
    ApplyTreeSitterStyleColors(hSci);
    ts::send(hSci, SCI_CLEARDOCUMENTSTYLE, 0, 0);
    const auto docLen = static_cast<Sci_Position>(ts::send(hSci, SCI_GETLENGTH, 0, 0));
    ts::send(hSci, SCI_COLOURISE, 0, static_cast<LPARAM>(docLen));
    return true;
}

bool TryInstallBundledGrammar(const std::string& language)
{
    if (language.empty())
        return false;

    const std::wstring bundledGrammarDir = GetBundledGrammarPackageDirectory();
    const std::wstring deployedGrammarDir = GetDeployedGrammarDirectory();
    if (bundledGrammarDir.empty() || deployedGrammarDir.empty())
        return false;

    if (!EnsureDirectoryExists(deployedGrammarDir))
        return false;

    std::wstring languageW(language.begin(), language.end());
    const std::wstring sourceDll = bundledGrammarDir + L"/tree-sitter-" + languageW + L".so";
    const std::wstring targetDll = deployedGrammarDir + L"/tree-sitter-" + languageW + L".so";
    if (!FileExists(sourceDll))
        return false;

    bool copiedAny = false;
    copiedAny = CopyFileIfExists(sourceDll, targetDll) || copiedAny;

    const std::wstring queryKinds[] = { L"highlights", L"locals", L"injections", L"tags" };
    for (const auto& kind : queryKinds) {
        const std::wstring sourceQuery = bundledGrammarDir + L"/" + languageW + L"-" + kind + L".scm";
        const std::wstring targetQuery = deployedGrammarDir + L"/" + languageW + L"-" + kind + L".scm";
        copiedAny = CopyFileIfExists(sourceQuery, targetQuery) || copiedAny;
    }

    return copiedAny;
}

// Map an interpreter/mode token (from a shebang or an emacs mode line) to one of
// the grammars we ship. Tokens are matched case-insensitively after stripping a
// trailing version digit (e.g. "python3" -> "python") and any "-ts"/"-mode"
// suffix used by emacs major-mode names (e.g. "python-ts-mode" -> "python").
std::string LanguageFromInterpreterToken(std::string token)
{
    for (auto& c : token)
        c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));

    // Drop emacs major-mode decorations: "python-ts-mode" / "c++-mode" -> "python" / "c++".
    for (const char* suffix : { "-ts-mode", "-mode", "-ts" }) {
        const size_t len = std::strlen(suffix);
        if (token.size() > len && token.compare(token.size() - len, len, suffix) == 0) {
            token.resize(token.size() - len);
            break;
        }
    }
    // Drop a trailing interpreter version ("python3", "python2.7", "ruby2").
    while (!token.empty() && (std::isdigit(static_cast<unsigned char>(token.back())) || token.back() == '.'))
        token.pop_back();

    static const std::unordered_map<std::string, std::string> kTokenMap = {
        { "python", "python" }, { "py", "python" },
        { "bash", "bash" }, { "sh", "bash" }, { "zsh", "bash" }, { "ksh", "bash" },
        { "dash", "bash" }, { "ash", "bash" }, { "shell", "bash" }, { "shell-script", "bash" },
        { "ruby", "ruby" }, { "perl", "perl" }, { "raku", "perl" },
        { "node", "javascript" }, { "nodejs", "javascript" }, { "javascript", "javascript" }, { "js", "javascript" },
        { "lua", "lua" }, { "php", "php" }, { "r", "r" }, { "rscript", "r" }, { "littler", "r" },
        { "scheme", "scheme" }, { "guile", "scheme" }, { "chicken", "scheme" }, { "csi", "scheme" },
        { "racket", "racket" },
        { "sbcl", "commonlisp" }, { "lisp", "commonlisp" }, { "clisp", "commonlisp" }, { "ecl", "commonlisp" },
        { "common-lisp", "commonlisp" }, { "commonlisp", "commonlisp" }, { "lisp-interaction", "commonlisp" },
        { "clojure", "clojure" }, { "clj", "clojure" }, { "clojurescript", "clojure" }, { "clojurec", "clojure" },
        { "bb", "clojure" }, { "babashka", "clojure" },
        { "emacs-lisp", "elisp" }, { "elisp", "elisp" },
        { "julia", "julia" }, { "elixir", "elixir" }, { "iex", "elixir" },
        { "escript", "erlang" }, { "erlang", "erlang" },
        { "haskell", "haskell" }, { "runhaskell", "haskell" }, { "runghc", "haskell" }, { "stack", "haskell" },
        { "swift", "swift" }, { "scala", "scala" }, { "ocaml", "ocaml" }, { "ocamlrun", "ocaml" },
        { "tcc", "c" }, { "c++", "cpp" }, { "cpp", "cpp" }, { "c", "c" },
        { "fsharpi", "fsharp" }, { "dotnet-script", "fsharp" },
        { "tex", "latex" }, { "latex", "latex" }, { "xelatex", "latex" }, { "pdflatex", "latex" }, { "lualatex", "latex" },
        { "sql", "sql" }, { "nix", "nix" }, { "nix-shell", "nix" },
        { "make", "make" }, { "makefile", "make" }, { "cmake", "cmake" },
        { "vhdl", "vhdl" }, { "verilog", "verilog" }, { "systemverilog", "verilog" },
        { "asm", "asm" }, { "nasm", "asm" }, { "gas", "asm" },
        { "hcl", "hcl" }, { "terraform", "hcl" },
        { "proto", "proto" }, { "protobuf", "proto" },
        { "dockerfile", "dockerfile" },
    };
    const auto it = kTokenMap.find(token);
    return it != kTokenMap.end() ? it->second : std::string{};
}

// Recognize a shebang ("#!/usr/bin/env python3", "#!/bin/bash", "#!/usr/bin/perl -w")
// and resolve the interpreter to a grammar.
std::string DetectFromShebang(const std::string& firstLine)
{
    if (firstLine.size() < 2 || firstLine[0] != '#' || firstLine[1] != '!')
        return {};

    // Split the shebang into whitespace-delimited words after "#!".
    std::vector<std::string> words;
    std::string word;
    for (size_t i = 2; i < firstLine.size(); ++i) {
        const char c = firstLine[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!word.empty()) { words.push_back(word); word.clear(); }
        } else {
            word.push_back(c);
        }
    }
    if (!word.empty())
        words.push_back(word);
    if (words.empty())
        return {};

    auto baseName = [](std::string p) -> std::string {
        const auto slash = p.find_last_of("/\\");
        return slash == std::string::npos ? p : p.substr(slash + 1);
    };

    // The interpreter is the first word's basename; "env" defers to the next word.
    std::string interp = baseName(words[0]);
    if ((interp == "env" || interp.empty()) && words.size() > 1) {
        // Skip env options like "-S" and VAR=value assignments.
        for (size_t i = 1; i < words.size(); ++i) {
            const std::string& w = words[i];
            if (!w.empty() && w[0] == '-')
                continue;
            if (w.find('=') != std::string::npos)
                continue;
            interp = baseName(w);
            break;
        }
    }
    return LanguageFromInterpreterToken(interp);
}

// Recognize an emacs file-local mode line within the first two lines:
//   "-*- mode: python -*-"  or the shorthand  "-*- ruby -*-".
std::string DetectFromEmacsModeline(const std::string& text)
{
    // Limit the scan to the first two lines, where emacs looks for the mode line.
    size_t scanEnd = 0;
    int newlines = 0;
    for (; scanEnd < text.size() && newlines < 2; ++scanEnd) {
        if (text[scanEnd] == '\n')
            ++newlines;
    }
    const std::string head = text.substr(0, scanEnd);

    const auto open = head.find("-*-");
    if (open == std::string::npos)
        return {};
    const auto close = head.find("-*-", open + 3);
    if (close == std::string::npos)
        return {};

    std::string body = head.substr(open + 3, close - (open + 3));

    // Form 1: a property list containing "mode: <name>" (possibly among others).
    const auto modePos = body.find("mode:");
    std::string token;
    if (modePos != std::string::npos) {
        size_t i = modePos + 5;
        while (i < body.size() && (body[i] == ' ' || body[i] == '\t'))
            ++i;
        while (i < body.size() && body[i] != ';' && body[i] != ' ' && body[i] != '\t')
            token.push_back(body[i++]);
    } else if (body.find(':') == std::string::npos) {
        // Form 2 (shorthand): the whole body is the mode name.
        size_t start = body.find_first_not_of(" \t");
        size_t stop = body.find_last_not_of(" \t");
        if (start != std::string::npos)
            token = body.substr(start, stop - start + 1);
    }
    if (token.empty())
        return {};
    return LanguageFromInterpreterToken(token);
}

std::string DetectTreeSitterLanguageForFile(const std::wstring& path, const std::string& contentHint)
{
    const std::wstring fileName = GetFileNameLower(path);

    // Whole-filename matches for files whose extension is absent or misleading.
    // Only names backed by a grammar we ship are listed here.
    static const std::unordered_map<std::wstring, std::string> kFileNameMap = {
        { L"dockerfile", "dockerfile" },
        { L"containerfile", "dockerfile" },
        { L"cmakelists.txt", "cmake" },
        { L"rakefile", "ruby" },
        { L"gemfile", "ruby" },
        { L"podfile", "ruby" },
        { L"guardfile", "ruby" },
        { L"capfile", "ruby" },
        { L"thorfile", "ruby" },
        { L"berksfile", "ruby" },
        { L"brewfile", "ruby" },
        { L"vagrantfile", "ruby" },
        { L"rebar.config", "erlang" },
        { L"rebar.lock", "erlang" },
        { L"emakefile", "erlang" },
        { L"pkgbuild", "bash" },
        { L".bashrc", "bash" },
        { L".bash_profile", "bash" },
        { L".bash_login", "bash" },
        { L".bash_logout", "bash" },
        { L".bash_aliases", "bash" },
        { L".profile", "bash" },
        { L".zshrc", "bash" },
        { L".zshenv", "bash" },
        { L".zprofile", "bash" },
        { L".zlogin", "bash" },
        { L".zlogout", "bash" },
        { L"sconstruct", "python" },
        { L"sconscript", "python" },
        { L"wscript", "python" },
        { L"build.bazel", "python" },
        { L"workspace.bazel", "python" },
        { L"cargo.lock", "toml" },
        { L"pipfile", "toml" },
        { L"poetry.lock", "toml" },
        { L"uv.lock", "toml" },
        { L".clang-format", "yaml" },
        { L".clang-tidy", "yaml" },
        { L".babelrc", "json" },
        { L".eslintrc", "json" },
    };
    {
        const auto it = kFileNameMap.find(fileName);
        if (it != kFileNameMap.end())
            return it->second;
    }

    const std::wstring extension = GetFileExtensionLower(path);
    static const std::unordered_map<std::wstring, std::string> kExtensionMap = {
        { L"py", "python" },
        { L"pyw", "python" },
        { L"bzl", "python" },
        { L"r", "r" },
        { L"rmd", "markdown" },
        { L"rs", "rust" },
        { L"go", "go" },
        { L"c", "c" },
        { L"cc", "cpp" },
        { L"cpp", "cpp" },
        { L"cxx", "cpp" },
        { L"h", "cpp" },
        { L"hh", "cpp" },
        { L"hpp", "cpp" },
        { L"hxx", "cpp" },
        { L"ino", "cpp" },
        { L"cu", "cpp" },
        { L"cuh", "cpp" },
        { L"ixx", "cpp" },
        { L"cppm", "cpp" },
        { L"cs", "c-sharp" },
        { L"js", "javascript" },
        { L"mjs", "javascript" },
        { L"cjs", "javascript" },
        { L"jsx", "javascript" },
        { L"ts", "typescript" },
        { L"tsx", "tsx" },
        { L"java", "java" },
        { L"json", "json" },
        { L"geojson", "json" },
        { L"webmanifest", "json" },
        { L"ipynb", "json" },
        { L"har", "json" },
        { L"htm", "html" },
        { L"html", "html" },
        { L"shtml", "html" },
        { L"xhtml", "html" },
        { L"css", "css" },
        { L"sh", "bash" },
        { L"bash", "bash" },
        { L"zsh", "bash" },
        { L"rb", "ruby" },
        { L"rake", "ruby" },
        { L"gemspec", "ruby" },
        { L"pl", "perl" },
        { L"pm", "perl" },
        { L"t", "perl" },
        { L"php", "php" },
        { L"phtml", "php" },
        { L"xml", "xml" },
        { L"xsd", "xml" },
        { L"xsl", "xml" },
        { L"xslt", "xml" },
        { L"svg", "xml" },
        // MSBuild / .NET project files are XML.
        { L"csproj", "xml" },
        { L"vbproj", "xml" },
        { L"fsproj", "xml" },
        { L"vcxproj", "xml" },
        { L"proj", "xml" },
        { L"props", "xml" },
        { L"targets", "xml" },
        { L"nuspec", "xml" },
        { L"resx", "xml" },
        { L"xaml", "xml" },
        { L"axaml", "xml" },
        { L"config", "xml" },
        { L"manifest", "xml" },
        { L"ruleset", "xml" },
        { L"runsettings", "xml" },
        { L"filters", "xml" },
        { L"pubxml", "xml" },
        { L"slnx", "xml" },
        { L"wxs", "xml" },
        { L"wsdl", "xml" },
        { L"xlf", "xml" },
        { L"xliff", "xml" },
        { L"rss", "xml" },
        { L"atom", "xml" },
        { L"fs", "fsharp" },
        { L"fsx", "fsharp" },
        { L"fsi", "fsharp_signature" },
        { L"lua", "lua" },
        { L"yaml", "yaml" },
        { L"yml", "yaml" },
        { L"toml", "toml" },
        { L"md", "markdown" },
        { L"markdown", "markdown" },
        { L"mkd", "markdown" },
        { L"cmake", "cmake" },
        { L"sql", "sql" },
        { L"f", "fortran" },
        { L"for", "fortran" },
        { L"f90", "fortran" },
        { L"f95", "fortran" },
        { L"f03", "fortran" },
        { L"f08", "fortran" },
        { L"pas", "pascal" },
        { L"pp", "pascal" },
        { L"inc", "pascal" },
        { L"swift", "swift" },
        { L"scala", "scala" },
        { L"sbt", "scala" },
        { L"sc", "scala" },
        { L"hs", "haskell" },
        { L"ml", "ocaml" },
        { L"mli", "ocaml_interface" },
        { L"jl", "julia" },
        { L"ex", "elixir" },
        { L"exs", "elixir" },
        { L"zig", "zig" },
        { L"elm", "elm" },
        { L"nix", "nix" },
        { L"kt", "kotlin" },
        { L"ktm", "kotlin" },
        { L"kts", "kotlin" },
        { L"erl", "erlang" },
        { L"hrl", "erlang" },
        { L"es", "erlang" },
        { L"escript", "erlang" },
        { L"xrl", "erlang" },
        { L"yrl", "erlang" },
        { L"sol", "solidity" },
        { L"scm", "scheme" },
        { L"ss", "scheme" },
        { L"rkt", "racket" },
        { L"el", "elisp" },
        { L"clj", "clojure" },
        { L"cljs", "clojure" },
        { L"cljc", "clojure" },
        { L"cljd", "clojure" },
        { L"edn", "clojure" },
        { L"bb", "clojure" },
        { L"lisp", "commonlisp" },
        { L"lsp", "commonlisp" },
        { L"cl", "commonlisp" },
        { L"v", "verilog" },
        { L"vh", "verilog" },
        { L"sv", "verilog" },
        { L"svh", "verilog" },
        { L"vhd", "vhdl" },
        { L"vhdl", "vhdl" },
        { L"asm", "asm" },
        { L"s", "asm" },
        { L"hcl", "hcl" },
        { L"tf", "hcl" },
        { L"tfvars", "hcl" },
        { L"nomad", "hcl" },
        { L"proto", "proto" },
        { L"dockerfile", "dockerfile" },
    };

    const auto it = kExtensionMap.find(extension);
    if (it != kExtensionMap.end())
        return it->second;

    // Content-based fallbacks (like difftastic): an emacs mode line wins over a
    // shebang, mirroring emacs/difftastic precedence. Only consulted when neither
    // the filename nor the extension resolved the language.
    if (!contentHint.empty()) {
        std::string lang = DetectFromEmacsModeline(contentHint);
        if (!lang.empty())
            return lang;

        const auto lineEnd = contentHint.find('\n');
        const std::string firstLine = contentHint.substr(0, lineEnd);
        lang = DetectFromShebang(firstLine);
        if (!lang.empty())
            return lang;
    }

    return {};
}


std::string TrimSelection(const std::string& value)
{
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos)
        return {};
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(start, end - start + 1);
}

std::string GetDocumentText(HWND hSci)
{
    if (!hSci)
        return {};

    const auto docEnd = static_cast<Sci_Position>(ts::send(hSci, SCI_GETLENGTH, 0, 0));
    if (docEnd <= 0)
        return {};

    std::string text(static_cast<size_t>(docEnd) + 1, '\0');
    Sci_TextRangeFull range{};
    range.chrg.cpMin = 0;
    range.chrg.cpMax = docEnd;
    range.lpstrText = text.data();
    ts::send(hSci, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
    text.resize(static_cast<size_t>(docEnd));
    return text;
}

// Read at most maxBytes from the start of the document. Used for the cheap
// shebang / emacs mode line sniff so language auto-detection does not copy the
// entire (possibly multi-MB) buffer on every activation.
std::string GetDocumentTextPrefix(HWND hSci, Sci_Position maxBytes)
{
    if (!hSci || maxBytes <= 0)
        return {};

    Sci_Position docEnd = static_cast<Sci_Position>(ts::send(hSci, SCI_GETLENGTH, 0, 0));
    if (docEnd <= 0)
        return {};
    if (docEnd > maxBytes)
        docEnd = maxBytes;

    std::string text(static_cast<size_t>(docEnd) + 1, '\0');
    Sci_TextRangeFull range{};
    range.chrg.cpMin = 0;
    range.chrg.cpMax = docEnd;
    range.lpstrText = text.data();
    ts::send(hSci, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
    text.resize(static_cast<size_t>(docEnd));
    return text;
}

std::string GetSelectedOrCurrentWord(HWND hSci)
{
    if (!hSci)
        return {};

    auto selStart = static_cast<Sci_Position>(ts::send(hSci, SCI_GETSELECTIONSTART, 0, 0));
    auto selEnd = static_cast<Sci_Position>(ts::send(hSci, SCI_GETSELECTIONEND, 0, 0));
    const auto docLen = static_cast<Sci_Position>(ts::send(hSci, SCI_GETLENGTH, 0, 0));
    if (docLen <= 0)
        return {};

    std::string doc = GetDocumentText(hSci);
    if (doc.empty())
        return {};

    if (selStart < selEnd && selEnd <= docLen) {
        return TrimSelection(doc.substr(static_cast<size_t>(selStart), static_cast<size_t>(selEnd - selStart)));
    }

    auto pos = static_cast<Sci_Position>(ts::send(hSci, SCI_GETCURRENTPOS, 0, 0));
    if (pos < 0 || pos > docLen)
        return {};

    auto isWordChar = [](unsigned char ch) {
        return std::isalnum(ch) || ch == '_' || ch == '$';
    };

    // If the caret sits just after an identifier, treat that identifier as current.
    if (pos > 0 && (pos == docLen || !isWordChar(static_cast<unsigned char>(doc[static_cast<size_t>(pos)])))) {
        const auto prev = static_cast<unsigned char>(doc[static_cast<size_t>(pos - 1)]);
        if (isWordChar(prev))
            --pos;
    }

    auto start = pos;
    while (start > 0 && isWordChar(static_cast<unsigned char>(doc[static_cast<size_t>(start - 1)])))
        --start;
    auto end = pos;
    while (end < docLen && isWordChar(static_cast<unsigned char>(doc[static_cast<size_t>(end)])))
        ++end;

    if (start >= end)
        return {};
    return doc.substr(static_cast<size_t>(start), static_cast<size_t>(end - start));
}

std::string GetActiveTreeSitterLanguage(HWND hSci)
{
    std::string lexerName = GetCurrentLexerName(hSci);
    const std::string prefix = "treesitter.";
    if (lexerName.compare(0, prefix.size(), prefix) == 0)
        return lexerName.substr(prefix.size());
    return {};
}

const TreeSitterGrammar* GetActiveGrammar(HWND hSci)
{
    const std::string language = GetActiveTreeSitterLanguage(hSci);
    if (language.empty())
        return nullptr;

    TreeSitterRegistry::Instance().Initialize();
    return TreeSitterRegistry::Instance().GetGrammarByName(language);
}

std::string GetSetProperty(const TSQuery* query, uint32_t patternIndex, const std::string& key)
{
    uint32_t stepCount = 0;
    const TSQueryPredicateStep* steps = ts_query_predicates_for_pattern(query, patternIndex, &stepCount);
    if (!steps)
        return {};

    for (uint32_t i = 0; i + 2 < stepCount; ++i) {
        if (steps[i].type != TSQueryPredicateStepTypeString)
            continue;

        uint32_t nameLen = 0;
        const char* name = ts_query_string_value_for_id(query, steps[i].value_id, &nameLen);
        if (!name || std::string(name, nameLen) != "set!")
            continue;

        if (steps[i + 1].type != TSQueryPredicateStepTypeString ||
            steps[i + 2].type != TSQueryPredicateStepTypeString) {
            continue;
        }

        uint32_t keyLen = 0;
        const char* keyStr = ts_query_string_value_for_id(query, steps[i + 1].value_id, &keyLen);
        if (!keyStr || std::string(keyStr, keyLen) != key)
            continue;

        uint32_t valueLen = 0;
        const char* value = ts_query_string_value_for_id(query, steps[i + 2].value_id, &valueLen);
        if (value)
            return std::string(value, valueLen);
    }

    return {};
}

SymbolOccurrence GetCurrentSymbolOccurrence(HWND hSci, const std::string& doc)
{
    SymbolOccurrence occurrence;
    if (!hSci || doc.empty())
        return occurrence;

    auto selStart = static_cast<Sci_Position>(ts::send(hSci, SCI_GETSELECTIONSTART, 0, 0));
    auto selEnd = static_cast<Sci_Position>(ts::send(hSci, SCI_GETSELECTIONEND, 0, 0));
    const auto docLen = static_cast<Sci_Position>(doc.size());

    auto isWordChar = [](unsigned char ch) {
        return std::isalnum(ch) || ch == '_' || ch == '$' || ch == '\'';
    };

    if (selStart < selEnd && selEnd <= docLen) {
        while (selStart < selEnd && std::isspace(static_cast<unsigned char>(doc[static_cast<size_t>(selStart)])))
            ++selStart;
        while (selEnd > selStart && std::isspace(static_cast<unsigned char>(doc[static_cast<size_t>(selEnd - 1)])))
            --selEnd;

        if (selStart < selEnd) {
            bool allWordChars = true;
            for (auto i = selStart; i < selEnd; ++i) {
                if (!isWordChar(static_cast<unsigned char>(doc[static_cast<size_t>(i)]))) {
                    allWordChars = false;
                    break;
                }
            }
            if (allWordChars) {
                occurrence.name = doc.substr(static_cast<size_t>(selStart), static_cast<size_t>(selEnd - selStart));
                occurrence.startByte = static_cast<uint32_t>(selStart);
                occurrence.endByte = static_cast<uint32_t>(selEnd);
                occurrence.valid = !occurrence.name.empty();
            }
        }

        return occurrence;
    }

    auto pos = static_cast<Sci_Position>(ts::send(hSci, SCI_GETCURRENTPOS, 0, 0));
    if (pos < 0 || pos > docLen)
        return occurrence;

    if (pos > 0 && (pos == docLen || !isWordChar(static_cast<unsigned char>(doc[static_cast<size_t>(pos)])))) {
        const auto prev = static_cast<unsigned char>(doc[static_cast<size_t>(pos - 1)]);
        if (isWordChar(prev))
            --pos;
    }

    auto start = pos;
    while (start > 0 && isWordChar(static_cast<unsigned char>(doc[static_cast<size_t>(start - 1)])))
        --start;
    auto end = pos;
    while (end < docLen && isWordChar(static_cast<unsigned char>(doc[static_cast<size_t>(end)])))
        ++end;

    if (start >= end)
        return occurrence;

    occurrence.name = doc.substr(static_cast<size_t>(start), static_cast<size_t>(end - start));
    occurrence.startByte = static_cast<uint32_t>(start);
    occurrence.endByte = static_cast<uint32_t>(end);
    occurrence.valid = true;
    return occurrence;
}

std::vector<LocalDef> CollectLocals(const TreeSitterGrammar* grammar, const std::string& docText)
{
    std::vector<LocalDef> defs;
    if (!grammar || !grammar->GetLanguage() || !grammar->GetLocalsQuery() || docText.empty())
        return defs;

    TSParser* parser = ts_parser_new();
    if (!parser)
        return defs;

    ts_parser_set_language(parser, grammar->GetLanguage());
    TSTree* tree = ts_parser_parse_string(parser, nullptr, docText.c_str(), static_cast<uint32_t>(docText.size()));
    if (!tree) {
        ts_parser_delete(parser);
        return defs;
    }

    const TSQuery* query = grammar->GetLocalsQuery();
    TSQueryCursor* cursor = ts_query_cursor_new();
    if (!cursor) {
        ts_tree_delete(tree);
        ts_parser_delete(parser);
        return defs;
    }

    std::vector<LocalScopeInfo> scopes;
    ts_query_cursor_exec(cursor, query, ts_tree_root_node(tree));

    TSQueryMatch match;
    while (ts_query_cursor_next_match(cursor, &match)) {
        for (uint16_t i = 0; i < match.capture_count; ++i) {
            const TSQueryCapture capture = match.captures[i];
            uint32_t captureLen = 0;
            const char* captureName = ts_query_capture_name_for_id(query, capture.index, &captureLen);
            if (!captureName)
                continue;

            const std::string name(captureName, captureLen);
            const uint32_t nodeStart = ts_node_start_byte(capture.node);
            const uint32_t nodeEnd = ts_node_end_byte(capture.node);

            if (name == "local.scope") {
                LocalScopeInfo scope;
                scope.startByte = nodeStart;
                scope.endByte = nodeEnd;
                scope.inherits = GetSetProperty(query, match.pattern_index, "local.scope-inherits") != "false";
                scopes.push_back(scope);
                continue;
            }

            if (!IsLocalDefinitionCapture(name))
                continue;
            if (nodeStart >= nodeEnd || nodeEnd > docText.size())
                continue;

            LocalDef def;
            def.name = docText.substr(nodeStart, nodeEnd - nodeStart);
            def.startByte = nodeStart;
            def.endByte = nodeEnd;

            const LocalScopeInfo* bestScope = nullptr;
            for (const auto& scope : scopes) {
                if (nodeStart >= scope.startByte && nodeEnd <= scope.endByte) {
                    if (!bestScope ||
                        (scope.endByte - scope.startByte) < (bestScope->endByte - bestScope->startByte)) {
                        bestScope = &scope;
                    }
                }
            }

            if (bestScope) {
                def.scopeStartByte = bestScope->startByte;
                def.scopeEndByte = bestScope->endByte;
            }
            defs.push_back(std::move(def));
        }
    }

    ts_query_cursor_delete(cursor);
    ts_tree_delete(tree);
    ts_parser_delete(parser);
    return defs;
}

bool FindLocalDefinitionAtCaret(const TreeSitterGrammar* grammar, const std::string& docText,
    const SymbolOccurrence& symbol, TagEntry& out)
{
    if (!symbol.valid)
        return false;

    const std::vector<LocalDef> defs = CollectLocals(grammar, docText);
    const LocalDef* best = nullptr;
    for (const auto& def : defs) {
        if (def.name != symbol.name)
            continue;
        if (def.startByte == symbol.startByte && def.endByte == symbol.endByte)
            continue;
        if (def.startByte > symbol.startByte)
            continue;
        if (def.scopeStartByte > 0 || def.scopeEndByte > 0) {
            if (symbol.startByte < def.scopeStartByte || symbol.endByte > def.scopeEndByte)
                continue;
        }
        if (!best || def.startByte > best->startByte)
            best = &def;
    }

    if (!best)
        return false;

    out = TagEntry{};
    out.name = best->name;
    out.role = "definition";
    out.kind = "local";
    out.hasSymbolRange = true;
    out.symbolStartByte = best->startByte;
    out.symbolEndByte = best->endByte;
    out.startByte = best->startByte;
    out.endByte = best->endByte;
    return true;
}

std::vector<TagEntry> CollectTags(const TreeSitterGrammar* grammar, const std::string& docText)
{
    std::vector<TagEntry> tags;
    if (!grammar || !grammar->GetLanguage() || !grammar->GetTagsQuery() || docText.empty())
        return tags;

    TSParser* parser = ts_parser_new();
    if (!parser)
        return tags;

    ts_parser_set_language(parser, grammar->GetLanguage());
    TSTree* tree = ts_parser_parse_string(parser, nullptr, docText.c_str(), static_cast<uint32_t>(docText.size()));
    if (!tree) {
        ts_parser_delete(parser);
        return tags;
    }

    const TSQuery* query = grammar->GetTagsQuery();
    TSQueryCursor* cursor = ts_query_cursor_new();
    if (!cursor) {
        ts_tree_delete(tree);
        ts_parser_delete(parser);
        return tags;
    }

    ts_query_cursor_exec(cursor, query, ts_tree_root_node(tree));

    TSQueryMatch match;
    while (ts_query_cursor_next_match(cursor, &match)) {
        TagEntry entry;
        entry.role = GetSetProperty(query, match.pattern_index, "role");
        entry.kind = GetSetProperty(query, match.pattern_index, "kind");

        uint32_t earliestStart = UINT32_MAX;
        uint32_t latestEnd = 0;

        for (uint16_t i = 0; i < match.capture_count; ++i) {
            const TSQueryCapture capture = match.captures[i];
            uint32_t captureLen = 0;
            const char* captureName = ts_query_capture_name_for_id(query, capture.index, &captureLen);
            if (!captureName)
                continue;

            const std::string name(captureName, captureLen);
            const uint32_t capStart = ts_node_start_byte(capture.node);
            const uint32_t capEnd = ts_node_end_byte(capture.node);

            if (capStart < earliestStart)
                earliestStart = capStart;
            if (capEnd > latestEnd)
                latestEnd = capEnd;

            if (name.rfind("name", 0) == 0) {
                entry.hasSymbolRange = true;
                entry.symbolStartByte = capStart;
                entry.symbolEndByte = capEnd;
                if (entry.symbolStartByte < entry.symbolEndByte && entry.symbolEndByte <= docText.size()) {
                    entry.name = docText.substr(entry.symbolStartByte, entry.symbolEndByte - entry.symbolStartByte);
                }
            }

            const auto dot = name.find('.');
            if (dot != std::string::npos) {
                const std::string captureRole = name.substr(0, dot);
                if (entry.role.empty() && (captureRole == "definition" || captureRole == "reference"))
                    entry.role = captureRole;

                if (entry.kind.empty() && dot + 1 < name.size())
                    entry.kind = name.substr(dot + 1);
            }
        }

        if (!entry.name.empty()) {
            if (entry.role.empty())
                entry.role = "definition";
            if (entry.startByte == 0 && entry.endByte == 0 && earliestStart != UINT32_MAX && earliestStart < latestEnd) {
                entry.startByte = earliestStart;
                entry.endByte = latestEnd;
            }
            if (entry.hasSymbolRange) {
                entry.startByte = entry.symbolStartByte;
                entry.endByte = entry.symbolEndByte;
            }
            tags.push_back(std::move(entry));
        }
    }

    ts_query_cursor_delete(cursor);
    ts_tree_delete(tree);
    ts_parser_delete(parser);
    return tags;
}


void ShowStatus(const std::wstring& text)
{
    host().npp(NPPM_SETSTATUSBAR, STATUSBAR_CUR_POS, reinterpret_cast<LPARAM>(text.c_str()));
}

void ShowInstallResultDialog(const wchar_t* title, const std::wstring& message, bool warning = false)
{
    nplx::messageBox(nplx::narrow(title), nplx::narrow(message), warning);
}

void NavigateToPosition(HWND hSci, Sci_Position pos)
{
    if (!hSci || pos < 0)
        return;

    ts::send(hSci, SCI_GOTOPOS, static_cast<WPARAM>(pos), 0);
    ts::send(hSci, SCI_SETSEL, static_cast<WPARAM>(pos), static_cast<LPARAM>(pos));
    const auto line = static_cast<Sci_Position>(ts::send(hSci, SCI_LINEFROMPOSITION,
        static_cast<WPARAM>(pos), 0));
    if (line >= 0)
        ts::send(hSci, SCI_ENSUREVISIBLE, static_cast<WPARAM>(line), 0);
    ts::send(hSci, SCI_GRABFOCUS, 0, 0);
}

QAction* CommandAction(int commandIndex)
{
    static QPointer<QAction> actions[kFuncItemCount];
    if (!actions[commandIndex]) {
        std::function<QAction*(QMenu*)> search = [&](QMenu* m) -> QAction* {
            for (QAction* a : m->actions()) {
                if (a->menu()) {
                    if (QAction* found = search(a->menu()))
                        return found;
                } else if (!a->isSeparator() && a->data().toInt() == g_funcItems[commandIndex]._cmdID) {
                    return a;
                }
            }
            return nullptr;
        };
        if (auto* plugins = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU)))
            actions[commandIndex] = search(plugins);
    }
    return actions[commandIndex];
}

void SetCommandEnabled(int commandIndex, bool enabled)
{
    if (g_funcItems[commandIndex]._cmdID == 0)
        return;
    if (QAction* action = CommandAction(commandIndex))
        action->setEnabled(enabled);
}

void SetMenuItemChecked(int commandIndex, bool checked)
{
    host().setMenuCheck(g_funcItems[commandIndex], checked);
}

bool FindDefinitionAtCaret(HWND hSci, TagEntry& out)
{
    if (!hSci)
        return false;

    const TreeSitterGrammar* grammar = GetActiveGrammar(hSci);
    if (!grammar)
        return false;

    const std::string docText = GetDocumentText(hSci);
    if (docText.empty())
        return false;

    const SymbolOccurrence symbol = GetCurrentSymbolOccurrence(hSci, docText);
    if (!symbol.valid)
        return false;

    if (FindLocalDefinitionAtCaret(grammar, docText, symbol, out))
        return true;

    if (!grammar->GetTagsQuery())
        return false;

    const std::vector<TagEntry> tags = CollectTags(grammar, docText);
    if (tags.empty())
        return false;

    const TagEntry* best = nullptr;
    for (const auto& tag : tags) {
        if (tag.name != symbol.name || tag.role != "definition")
            continue;
        if (tag.startByte == symbol.startByte && tag.endByte == symbol.endByte)
            continue;
        if (!best || tag.startByte < best->startByte)
            best = &tag;
    }

    if (!best) {
        for (const auto& tag : tags) {
            if (tag.name == symbol.name && tag.role == "definition") {
                best = &tag;
                break;
            }
        }
    }

    if (!best)
        return false;

    out = *best;
    return true;
}

void UpdateDefinitionCommandState()
{
    // Runs on every caret move (SCN_UPDATEUI), so it must stay cheap: no
    // document copies and no parsing. Enable the commands whenever the active
    // grammar can answer definition queries at all; the command handlers
    // report "definition not found" in the status bar when there is no match.
    HWND hSci = GetCurrentScintilla();
    const TreeSitterGrammar* grammar = GetActiveGrammar(hSci);
    const bool enabled = grammar &&
        (grammar->GetLocalsQuery() != nullptr || grammar->GetTagsQuery() != nullptr);
    SetCommandEnabled(kGoToDefinitionCommandIndex, enabled);
    SetCommandEnabled(kSelectDefinitionCommandIndex, enabled);
    UpdateSyntaxCommandStates(); // NPLX: also right after a grammar is installed or auto-detection is turned on
}

void UpdateInstallBundledGrammarCommandState()
{
    HWND hSci = GetCurrentScintilla();
    SetCommandEnabled(kInstallBundledGrammarCommandIndex, CanInstallBundledGrammarForCurrentFile(hSci));
}

void UpdateSyntaxCommandStates()
{
    HWND hSci = GetCurrentScintilla();
    const bool hasTreeSitter = !GetActiveTreeSitterLanguage(hSci).empty();
    SetCommandEnabled(kNextDefinitionCommandIndex, hasTreeSitter);
    SetCommandEnabled(kPrevDefinitionCommandIndex, hasTreeSitter);
    SetCommandEnabled(kExpandSelectionCommandIndex, hasTreeSitter);
    SetCommandEnabled(kShrinkSelectionCommandIndex, hasTreeSitter);
    SetCommandEnabled(kShowSymbolPathCommandIndex, hasTreeSitter);
}

// ============================================================================
// Shared parse helper for the interactive commands below
// ============================================================================
struct ParsedDocument {
    TSParser* parser = nullptr;
    TSTree* tree = nullptr;

    ~ParsedDocument()
    {
        if (tree)
            ts_tree_delete(tree);
        if (parser)
            ts_parser_delete(parser);
    }

    bool Parse(const TreeSitterGrammar* grammar, const std::string& docText)
    {
        if (!grammar || !grammar->GetLanguage() || docText.empty())
            return false;

        parser = ts_parser_new();
        if (!parser)
            return false;

        ts_parser_set_language(parser, grammar->GetLanguage());
        tree = ts_parser_parse_string(parser, nullptr, docText.c_str(),
            static_cast<uint32_t>(docText.size()));
        return tree != nullptr;
    }
};

UINT_PTR GetCurrentBufferId()
{
    return static_cast<UINT_PTR>(ts::send(host().data()._nppHandle, NPPM_GETCURRENTBUFFERID, 0, 0));
}

// ============================================================================
// Syntax-aware selection expansion (grow to enclosing AST node) and shrink
// ============================================================================
struct SelectionStep {
    UINT_PTR bufferId = 0;
    Sci_Position prevStart = 0;
    Sci_Position prevEnd = 0;
    Sci_Position newStart = 0;
    Sci_Position newEnd = 0;
};

std::vector<SelectionStep> g_selectionHistory;

void expandSyntaxSelection()
{
    HWND hSci = GetCurrentScintilla();
    const TreeSitterGrammar* grammar = GetActiveGrammar(hSci);
    if (!grammar) {
        ShowStatus(L"TreeSitterLexer: current buffer is not using a tree-sitter lexer");
        return;
    }

    const std::string docText = GetDocumentText(hSci);
    ParsedDocument doc;
    if (!doc.Parse(grammar, docText)) {
        ShowStatus(L"TreeSitterLexer: could not parse the current document");
        return;
    }

    auto selStart = static_cast<Sci_Position>(ts::send(hSci, SCI_GETSELECTIONSTART, 0, 0));
    auto selEnd = static_cast<Sci_Position>(ts::send(hSci, SCI_GETSELECTIONEND, 0, 0));
    if (selStart < 0 || selEnd < selStart || selEnd > static_cast<Sci_Position>(docText.size()))
        return;

    TSNode root = ts_tree_root_node(doc.tree);
    TSNode node = ts_node_named_descendant_for_byte_range(root,
        static_cast<uint32_t>(selStart), static_cast<uint32_t>(selEnd));

    // Climb past nodes whose range equals the current selection so each
    // invocation grows the selection by one syntactic level.
    while (!ts_node_is_null(node) &&
           static_cast<Sci_Position>(ts_node_start_byte(node)) == selStart &&
           static_cast<Sci_Position>(ts_node_end_byte(node)) == selEnd) {
        node = ts_node_parent(node);
    }

    if (ts_node_is_null(node)) {
        ShowStatus(L"TreeSitterLexer: nothing larger to select");
        return;
    }

    const auto nodeStart = static_cast<Sci_Position>(ts_node_start_byte(node));
    const auto nodeEnd = static_cast<Sci_Position>(ts_node_end_byte(node));

    const UINT_PTR bufferId = GetCurrentBufferId();
    if (!g_selectionHistory.empty() &&
        (g_selectionHistory.back().bufferId != bufferId ||
         g_selectionHistory.back().newStart != selStart ||
         g_selectionHistory.back().newEnd != selEnd)) {
        g_selectionHistory.clear();
    }
    g_selectionHistory.push_back({ bufferId, selStart, selEnd, nodeStart, nodeEnd });

    ts::send(hSci, SCI_SETSEL, static_cast<WPARAM>(nodeStart), static_cast<LPARAM>(nodeEnd));

    const char* nodeType = ts_node_type(node);
    std::wstring status = L"TreeSitterLexer: selected ";
    if (nodeType) {
        const std::string typeName(nodeType);
        status += nplx::widen(typeName);
    }
    ShowStatus(status);
}

void shrinkSyntaxSelection()
{
    HWND hSci = GetCurrentScintilla();
    if (!hSci)
        return;

    const auto selStart = static_cast<Sci_Position>(ts::send(hSci, SCI_GETSELECTIONSTART, 0, 0));
    const auto selEnd = static_cast<Sci_Position>(ts::send(hSci, SCI_GETSELECTIONEND, 0, 0));

    if (g_selectionHistory.empty() ||
        g_selectionHistory.back().bufferId != GetCurrentBufferId() ||
        g_selectionHistory.back().newStart != selStart ||
        g_selectionHistory.back().newEnd != selEnd) {
        g_selectionHistory.clear();
        ShowStatus(L"TreeSitterLexer: no selection expansion to undo");
        return;
    }

    const SelectionStep step = g_selectionHistory.back();
    g_selectionHistory.pop_back();
    ts::send(hSci, SCI_SETSEL, static_cast<WPARAM>(step.prevStart), static_cast<LPARAM>(step.prevEnd));
    ShowStatus(L"TreeSitterLexer: selection shrunk");
}

// ============================================================================
// Symbol breadcrumb: show the enclosing definition path at the caret
// (e.g. "MyClass.MyMethod"). Ported from WinMerge's GetEnclosingSymbols.
// ============================================================================

// Heuristic: does this AST node type represent a named definition?
// Matches the node-type names used across tree-sitter grammars for functions,
// methods, types and modules (e.g. "function_definition", "class_specifier",
// "impl_item", "namespace_definition"); excludes call/invocation nodes.
static bool IsDefinitionLikeNodeType(const char* type)
{
    if (!type || strstr(type, "call") != nullptr)
        return false;
    static const char* const keywords[] = {
        "function", "method", "class", "struct", "interface",
        "namespace", "module", "impl", "trait", "enum", "constructor",
    };
    for (const char* kw : keywords) {
        if (strstr(type, kw) != nullptr)
            return true;
    }
    return false;
}

void showSymbolPath()
{
    HWND hSci = GetCurrentScintilla();
    const TreeSitterGrammar* grammar = GetActiveGrammar(hSci);
    if (!grammar) {
        ShowStatus(L"TreeSitterLexer: current buffer is not using a tree-sitter lexer");
        return;
    }

    const std::string docText = GetDocumentText(hSci);
    ParsedDocument doc;
    if (!doc.Parse(grammar, docText)) {
        ShowStatus(L"TreeSitterLexer: could not parse the current document");
        return;
    }

    auto caret = static_cast<Sci_Position>(ts::send(hSci, SCI_GETCURRENTPOS, 0, 0));
    if (caret < 0 || caret > static_cast<Sci_Position>(docText.size()))
        return;

    const uint32_t byteOffset = static_cast<uint32_t>(caret);
    TSNode node = ts_node_descendant_for_byte_range(
        ts_tree_root_node(doc.tree), byteOffset, byteOffset);

    // Collect enclosing definition names, innermost first. Requiring a "body"
    // field filters out references/invocations and forward declarations that
    // match the type-name heuristic but are not real definitions.
    std::vector<std::string> names;
    while (!ts_node_is_null(node)) {
        if (IsDefinitionLikeNodeType(ts_node_type(node)) &&
            !ts_node_is_null(ts_node_child_by_field_name(node, "body", 4))) {
            // Most grammars expose the symbol as a "name" field; C/C++ use a
            // (possibly nested) "declarator" field instead.
            TSNode nameNode = ts_node_child_by_field_name(node, "name", 4);
            if (ts_node_is_null(nameNode)) {
                TSNode declNode = ts_node_child_by_field_name(node, "declarator", 10);
                while (!ts_node_is_null(declNode)) {
                    TSNode inner = ts_node_child_by_field_name(declNode, "declarator", 10);
                    if (ts_node_is_null(inner))
                        break;
                    declNode = inner;
                }
                nameNode = declNode;
            }
            if (!ts_node_is_null(nameNode)) {
                const uint32_t s = ts_node_start_byte(nameNode);
                const uint32_t e = ts_node_end_byte(nameNode);
                if (s < e && e <= docText.size() && e - s <= 256)
                    names.push_back(docText.substr(s, e - s));
            }
        }
        node = ts_node_parent(node);
    }

    if (names.empty()) {
        ShowStatus(L"TreeSitterLexer: not inside a named definition");
        return;
    }

    // Join outermost -> innermost, keeping at most the 3 innermost names.
    const size_t nCount = names.size() < 3 ? names.size() : 3;
    std::string joined;
    for (size_t i = nCount; i-- > 0; ) {
        if (!joined.empty())
            joined += '.';
        joined += names[i];
    }

    std::wstring status = L"TreeSitterLexer: ";
    status += nplx::widen(joined);  // ASCII-ish symbol names
    ShowStatus(status);
}

// ============================================================================
// Symbol occurrence highlighting - marks identifiers that share both the
// text and the syntax node type of the symbol under the caret, so matches
// inside strings and comments are not highlighted.
// ============================================================================

bool g_occurrenceTextDirty = false;

// Cached parse of the document in the active view, reused across caret moves
// so moving the caret to a different symbol only re-walks the existing tree
// instead of copying and reparsing the whole document. Invalidated on any
// text modification (g_occurrenceTextDirty) or when the view shows a
// different document / grammar. `generation` increments on every reparse and
// lets dependent caches detect staleness.
struct ParsedTextCache {
    LRESULT docPointer = 0;
    const TSLanguage* language = nullptr;
    std::string text;
    TSParser* parser = nullptr;
    TSTree* tree = nullptr;
    unsigned generation = 0;

    void DropTree()
    {
        if (tree) {
            ts_tree_delete(tree);
            tree = nullptr;
        }
        text.clear();
        text.shrink_to_fit();
        docPointer = 0;
        language = nullptr;
    }
};

ParsedTextCache g_parsedTextCache;

const ParsedTextCache* GetParsedText(HWND hSci, const TreeSitterGrammar* grammar)
{
    if (!hSci || !grammar || !grammar->GetLanguage())
        return nullptr;

    const auto docPointer = static_cast<LRESULT>(ts::send(hSci, SCI_GETDOCPOINTER, 0, 0));
    if (g_parsedTextCache.tree && !g_occurrenceTextDirty &&
        g_parsedTextCache.docPointer == docPointer &&
        g_parsedTextCache.language == grammar->GetLanguage()) {
        return &g_parsedTextCache;
    }

    std::string docText = GetDocumentText(hSci);
    if (docText.empty()) {
        g_parsedTextCache.DropTree();
        return nullptr;
    }

    if (!g_parsedTextCache.parser) {
        g_parsedTextCache.parser = ts_parser_new();
        if (!g_parsedTextCache.parser)
            return nullptr;
    }
    ts_parser_set_language(g_parsedTextCache.parser, grammar->GetLanguage());
    TSTree* tree = ts_parser_parse_string(g_parsedTextCache.parser, nullptr,
        docText.c_str(), static_cast<uint32_t>(docText.size()));
    if (!tree) {
        g_parsedTextCache.DropTree();
        return nullptr;
    }

    g_parsedTextCache.DropTree();
    g_parsedTextCache.tree = tree;
    g_parsedTextCache.text = std::move(docText);
    g_parsedTextCache.docPointer = docPointer;
    g_parsedTextCache.language = grammar->GetLanguage();
    g_parsedTextCache.generation++;
    g_occurrenceTextDirty = false;
    return &g_parsedTextCache;
}

// Last applied highlight state; caret moves that keep the same symbol on the
// same parse generation skip the tree walk entirely.
struct OccurrenceCache {
    unsigned generation = 0;
    std::string name;
    uint32_t startByte = 0;
    uint32_t endByte = 0;
    bool valid = false;
};

OccurrenceCache g_occurrenceCache;

void EnsureOccurrenceIndicatorStyle(HWND hSci)
{
    static std::unordered_set<HWND> styledViews;
    if (!styledViews.insert(hSci).second)
        return;

    ts::send(hSci, SCI_INDICSETSTYLE, static_cast<WPARAM>(kOccurrenceIndicator), INDIC_ROUNDBOX);
    ts::send(hSci, SCI_INDICSETFORE, static_cast<WPARAM>(kOccurrenceIndicator), RGB(0x33, 0x99, 0xFF));
    ts::send(hSci, SCI_INDICSETALPHA, static_cast<WPARAM>(kOccurrenceIndicator), 60);
    ts::send(hSci, SCI_INDICSETOUTLINEALPHA, static_cast<WPARAM>(kOccurrenceIndicator), 150);
    ts::send(hSci, SCI_INDICSETUNDER, static_cast<WPARAM>(kOccurrenceIndicator), TRUE);
}

void ClearOccurrenceHighlights(HWND hSci)
{
    g_occurrenceCache.valid = false;
    if (!hSci || kOccurrenceIndicator < 0)
        return;

    const auto docLen = static_cast<Sci_Position>(ts::send(hSci, SCI_GETLENGTH, 0, 0));
    ts::send(hSci, SCI_SETINDICATORCURRENT, static_cast<WPARAM>(kOccurrenceIndicator), 0);
    ts::send(hSci, SCI_INDICATORCLEARRANGE, 0, static_cast<LPARAM>(docLen));
}

void UpdateOccurrenceHighlights(HWND hSci)
{
    if (!hSci)
        return;

    if (!g_highlightOccurrencesEnabled) {
        ClearOccurrenceHighlights(hSci);
        return;
    }

    const TreeSitterGrammar* grammar = GetActiveGrammar(hSci);
    if (!grammar) {
        ClearOccurrenceHighlights(hSci);
        return;
    }

    if (!HasOccurrenceIndicator())
        return;

    const auto docLen = static_cast<Sci_Position>(ts::send(hSci, SCI_GETLENGTH, 0, 0));
    if (docLen > kMaxOccurrenceDocBytes) {
        ClearOccurrenceHighlights(hSci);
        return;
    }

    const ParsedTextCache* parsed = GetParsedText(hSci, grammar);
    if (!parsed) {
        ClearOccurrenceHighlights(hSci);
        return;
    }

    const std::string& docText = parsed->text;
    const SymbolOccurrence symbol = GetCurrentSymbolOccurrence(hSci, docText);
    if (!symbol.valid || symbol.endByte > docText.size()) {
        ClearOccurrenceHighlights(hSci);
        return;
    }

    if (g_occurrenceCache.valid &&
        g_occurrenceCache.generation == parsed->generation &&
        g_occurrenceCache.startByte == symbol.startByte &&
        g_occurrenceCache.endByte == symbol.endByte &&
        g_occurrenceCache.name == symbol.name) {
        return;
    }

    TSNode root = ts_tree_root_node(parsed->tree);
    TSNode caretNode = ts_node_named_descendant_for_byte_range(root, symbol.startByte, symbol.endByte);

    // Only highlight when the caret symbol is itself a syntax node
    // (i.e. not a word inside a string or comment).
    if (ts_node_is_null(caretNode) ||
        ts_node_start_byte(caretNode) != symbol.startByte ||
        ts_node_end_byte(caretNode) != symbol.endByte) {
        ClearOccurrenceHighlights(hSci);
        return;
    }

    const char* caretType = ts_node_type(caretNode);
    if (!caretType) {
        ClearOccurrenceHighlights(hSci);
        return;
    }

    const uint32_t symbolLen = symbol.endByte - symbol.startByte;

    std::vector<std::pair<uint32_t, uint32_t>> matches;
    std::vector<TSNode> stack;
    stack.push_back(root);
    while (!stack.empty()) {
        TSNode node = stack.back();
        stack.pop_back();

        const uint32_t nodeStart = ts_node_start_byte(node);
        const uint32_t nodeEnd = ts_node_end_byte(node);
        if (nodeEnd - nodeStart < symbolLen)
            continue;

        if (nodeEnd - nodeStart == symbolLen && ts_node_is_named(node) &&
            std::strcmp(ts_node_type(node), caretType) == 0 &&
            docText.compare(nodeStart, symbolLen, symbol.name) == 0) {
            matches.emplace_back(nodeStart, nodeEnd);
        }

        const uint32_t childCount = ts_node_child_count(node);
        for (uint32_t i = 0; i < childCount; ++i)
            stack.push_back(ts_node_child(node, i));
    }

    EnsureOccurrenceIndicatorStyle(hSci);
    ts::send(hSci, SCI_SETINDICATORCURRENT, static_cast<WPARAM>(kOccurrenceIndicator), 0);
    ts::send(hSci, SCI_INDICATORCLEARRANGE, 0, static_cast<LPARAM>(docLen));
    for (const auto& m : matches) {
        ts::send(hSci, SCI_INDICATORFILLRANGE, static_cast<WPARAM>(m.first),
            static_cast<LPARAM>(m.second - m.first));
    }

    g_occurrenceCache.generation = parsed->generation;
    g_occurrenceCache.name = symbol.name;
    g_occurrenceCache.startByte = symbol.startByte;
    g_occurrenceCache.endByte = symbol.endByte;
    g_occurrenceCache.valid = true;
}

void toggleHighlightOccurrences()
{
    g_highlightOccurrencesEnabled = !g_highlightOccurrencesEnabled;
    SetMenuItemChecked(kHighlightOccurrencesCommandIndex, g_highlightOccurrencesEnabled);

    if (g_highlightOccurrencesEnabled) {
        UpdateOccurrenceHighlights(GetCurrentScintilla());
        ShowStatus(L"TreeSitterLexer: symbol occurrence highlighting enabled");
    } else {
        // Indicators live in the documents shown in either view; clear both.
        ClearOccurrenceHighlights(host().data()._scintillaMainHandle);
        ClearOccurrenceHighlights(host().data()._scintillaSecondHandle);
        ShowStatus(L"TreeSitterLexer: symbol occurrence highlighting disabled");
    }
}

// ============================================================================
// Definition navigation - jump between tagged definitions (functions,
// methods, classes, ...) from the grammar's tags query.
// ============================================================================
void NavigateDefinition(bool forward)
{
    HWND hSci = GetCurrentScintilla();
    const TreeSitterGrammar* grammar = GetActiveGrammar(hSci);
    if (!grammar) {
        ShowStatus(L"TreeSitterLexer: current buffer is not using a tree-sitter lexer");
        return;
    }
    if (!grammar->GetTagsQuery()) {
        ShowStatus(L"TreeSitterLexer: no tags query available for this language");
        return;
    }

    const std::string docText = GetDocumentText(hSci);
    std::vector<TagEntry> definitions;
    for (auto& tag : CollectTags(grammar, docText)) {
        if (tag.role == "definition")
            definitions.push_back(std::move(tag));
    }
    if (definitions.empty()) {
        ShowStatus(L"TreeSitterLexer: no definitions found in current buffer");
        return;
    }

    std::sort(definitions.begin(), definitions.end(),
        [](const TagEntry& a, const TagEntry& b) { return a.startByte < b.startByte; });

    const auto caretPos = static_cast<Sci_Position>(ts::send(hSci, SCI_GETCURRENTPOS, 0, 0));

    // First definition strictly after the caret; everything before that
    // (exclusive of definitions at the caret itself) is "behind" the caret.
    const auto firstAfter = std::upper_bound(definitions.begin(), definitions.end(), caretPos,
        [](Sci_Position pos, const TagEntry& def) {
            return pos < static_cast<Sci_Position>(def.startByte);
        });
    const auto firstAtOrAfter = std::lower_bound(definitions.begin(), definitions.end(), caretPos,
        [](const TagEntry& def, Sci_Position pos) {
            return static_cast<Sci_Position>(def.startByte) < pos;
        });

    size_t index = 0;
    bool wrapped = false;
    if (forward) {
        wrapped = firstAfter == definitions.end();
        index = wrapped ? 0 : static_cast<size_t>(firstAfter - definitions.begin());
    } else {
        wrapped = firstAtOrAfter == definitions.begin();
        index = (wrapped ? definitions.size() : static_cast<size_t>(firstAtOrAfter - definitions.begin())) - 1;
    }
    const TagEntry* target = &definitions[index];

    NavigateToPosition(hSci, static_cast<Sci_Position>(target->startByte));

    std::wstring status = L"TreeSitterLexer: ";
    if (!target->kind.empty()) {
        status += nplx::widen(target->kind);
        status += L' ';
    }
    status += nplx::widen(target->name);
    if (wrapped)
        status += L" (wrapped)";
    ShowStatus(status);
}

void goToNextDefinition() {
    NavigateDefinition(true);
}

void goToPreviousDefinition() {
    NavigateDefinition(false);
}

void autoDetectTreeSitterLanguage(bool quiet)
{
    HWND hSci = GetCurrentScintilla();
    if (!hSci) {
        if (!quiet)
            ShowStatus(L"TreeSitterLexer: no active editor");
        return;
    }

    const std::wstring path = GetCurrentFilePath();
    // Filename + extension first (cheap). Only read buffer content - and only a
    // small prefix - for the shebang / emacs mode line fallback when those don't
    // resolve. This runs on every buffer activation, so avoid copying the whole
    // document for the common (recognized-extension) case.
    std::string language = DetectTreeSitterLanguageForFile(path);
    if (language.empty())
        language = DetectTreeSitterLanguageForFile(path, GetDocumentTextPrefix(hSci, 2048));
    if (language.empty()) {
        if (!quiet)
            ShowStatus(L"TreeSitterLexer: no tree-sitter lexer mapped for this file");
        return;
    }

    TreeSitterRegistry::Instance().Initialize();
    if (!TreeSitterRegistry::Instance().GetGrammarByName(language)) {
        if (!quiet)
            ShowStatus(L"TreeSitterLexer: mapped grammar is not available");
        return;
    }

    const std::string currentLexer = GetCurrentLexerName(hSci);
    const std::string targetLexer = "treesitter." + language;

    // We apply the lexer + our color palette directly via Scintilla rather than via
    // Notepad++'s Languages-menu command: that only colors the curated languages
    // that have an XML <LexerType>, is capped by NB_MAX_EXTERNAL_LANG, and is not
    // re-applied on session reload (so a file remembered as treesitter.<lang> would
    // show no colors). Applying here colors every grammar uniformly.
    if (ToLowerAscii(currentLexer) == ToLowerAscii(targetLexer)) {
        // Our lexer is already attached to this buffer. Notepad++ reuses one
        // Scintilla view across tabs and style colors are per-view, so re-assert
        // the palette (cheap). Only re-parse if the document isn't already fully
        // styled (e.g. just restored from a session) - this avoids re-lexing the
        // whole file every time the tab is revisited.
        ApplyTreeSitterStyleColors(hSci);
        const auto docLen = static_cast<Sci_Position>(ts::send(hSci, SCI_GETLENGTH, 0, 0));
        const auto endStyled = static_cast<Sci_Position>(ts::send(hSci, SCI_GETENDSTYLED, 0, 0));
        if (endStyled < docLen)
            ts::send(hSci, SCI_COLOURISE, 0, static_cast<LPARAM>(docLen));
        UpdateDefinitionCommandState();
        return;
    }

    if (!ActivateTreeSitterLexer(hSci, language)) {
        if (!quiet)
            ShowStatus(L"TreeSitterLexer: could not activate lexer for this file");
        return;
    }

    std::wstring status = L"TreeSitterLexer: auto-detected treesitter.";
    status += nplx::widen(language);
    if (!quiet)
        ShowStatus(status);

    UpdateDefinitionCommandState();
}

void toggleAutoDetectTreeSitterLanguage()
{
    g_autoDetectEnabled = !g_autoDetectEnabled;
    SetMenuItemChecked(kAutoDetectCommandIndex, g_autoDetectEnabled);

    if (g_autoDetectEnabled) {
        autoDetectTreeSitterLanguage(false);
    } else {
        ShowStatus(L"TreeSitterLexer: auto-detect disabled");
    }
}

// NPLX: downloads and compiles a grammar that is not bundled, in the background, after asking
QPointer<QProcess> g_build;

void BuildGrammar(const std::string& language)
{
    const std::string name = "treesitter." + language;
    if (g_build) {
        nplx::messageBox("TreeSitterLexer", "Another grammar is still being built.", true);
        return;
    }
    if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty() || QStandardPaths::findExecutable(QStringLiteral("cc")).isEmpty()) {
        nplx::messageBox("TreeSitterLexer", "The grammar " + name + " does not come with the plugin. Building it needs python3 and a C compiler (cc).", true);
        return;
    }
    if (!nplx::askYesNo("TreeSitterLexer", "The grammar " + name + " does not come with the plugin.\n\n"
            "Download its source from GitHub and compile it with cc? This takes up to a few minutes, in the background."))
        return;

    g_build = new QProcess(static_cast<QWidget*>(host().data()._nppHandle));
    g_build->setObjectName(QStringLiteral("TreeSitterBuild"));
    g_build->setProcessChannelMode(QProcess::MergedChannels);
    QObject::connect(g_build, &QProcess::finished, g_build, [language, name](int code, QProcess::ExitStatus status) {
        const std::string log = g_build->readAll().toStdString();
        g_build->deleteLater();
        g_build = nullptr;
        TreeSitterRegistry::Instance().Refresh();
        if (status != QProcess::NormalExit || code != 0 || !IsGrammarInstalled(language)) {
            nplx::messageBox("TreeSitterLexer", "The grammar " + name + " could not be built:\n\n" + log.substr(log.size() > 1500 ? log.size() - 1500 : 0), true);
            return;
        }
        HWND hSci = GetCurrentScintilla();
        if (DetectTreeSitterLanguageForFile(GetCurrentFilePath(), GetDocumentTextPrefix(hSci, 2048)) == language)
            ActivateTreeSitterLexer(hSci, language);
        UpdateDefinitionCommandState();
        UpdateInstallBundledGrammarCommandState();
        UpdateSyntaxCommandStates();
        nplx::messageBox("TreeSitterLexer", "Built and installed the grammar:\n\n " + name);
    });
    const std::string dir = nplx::narrow(ts::moduleDir()) + "/grammars";
    g_build->start(QStringLiteral("nice"), { QStringLiteral("python3"), QStringLiteral("-I"), QString::fromStdString(dir + "/build-grammars.py"),
        QStringLiteral("--out"), QString::fromStdString(nplx::narrow(GetDeployedGrammarDirectory())), QString::fromStdString(language) });
    ShowStatus(L"TreeSitterLexer: building " + nplx::widen(name) + L"...");
}

void installMissingBundledGrammar()
{
    HWND hSci = GetCurrentScintilla();
    if (!hSci) {
        ShowStatus(L"TreeSitterLexer: no active editor");
        return;
    }

    const std::wstring path = GetCurrentFilePath();
    const std::string language = DetectTreeSitterLanguageForFile(path, GetDocumentText(hSci));
    if (language.empty()) {
        ShowStatus(L"TreeSitterLexer: no bundled grammar mapping for this file");
        ShowInstallResultDialog(
            L"TreeSitterLexer",
            L"No bundled Tree-sitter grammar is mapped for this file type.\n\n"
            L"For example, `.rst` is reStructuredText, not Rust. Rust files are detected from `.rs`.");
        return;
    }

    TreeSitterRegistry::Instance().Initialize();
    if (TreeSitterRegistry::Instance().GetGrammarByName(language)) {
        if (ActivateTreeSitterLexer(hSci, language)) {
            std::wstring status = L"TreeSitterLexer: grammar already available -> treesitter.";
            status += nplx::widen(language);
            ShowStatus(status);
            std::wstring message = L"The grammar is already installed and has been applied:\n\n treesitter.";
            message += nplx::widen(language);
            ShowInstallResultDialog(L"TreeSitterLexer", message);
            UpdateDefinitionCommandState();
            UpdateInstallBundledGrammarCommandState();
            return;
        }
    }

    if (!TryInstallBundledGrammar(language) && CanBuildGrammar(language)) {
        BuildGrammar(language);
        return;
    }
    if (!IsGrammarInstalled(language)) {
        ShowStatus(L"TreeSitterLexer: bundled grammar build output not found for this file type");
        std::wstring message =
            L"The file type is recognized, but no locally built bundled grammar package was found to install.\n\n"
            L"Expected local build output for: treesitter.";
        message += nplx::widen(language);
        ShowInstallResultDialog(L"TreeSitterLexer", message, true);
        return;
    }

    // Pick up the freshly copied grammar and clear any earlier load failure
    // recorded for this language before it was installed.
    TreeSitterRegistry::Instance().Refresh();

    if (!ActivateTreeSitterLexer(hSci, language)) {
        ShowStatus(L"TreeSitterLexer: grammar copied but activation failed; restart NotePadLX if needed");
        std::wstring message =
            L"The grammar files were copied, but the lexer could not be activated immediately.\n\n"
            L"Try restarting NotePadLX and selecting treesitter.";
        message += nplx::widen(language);
        ShowInstallResultDialog(L"TreeSitterLexer", message, true);
        return;
    }

    std::wstring status = L"TreeSitterLexer: installed bundled grammar -> treesitter.";
    status += nplx::widen(language);
    ShowStatus(status);
    std::wstring message = L"Installed and activated bundled grammar:\n\n treesitter.";
    message += nplx::widen(language);
    ShowInstallResultDialog(L"TreeSitterLexer", message);
    UpdateDefinitionCommandState();
    UpdateInstallBundledGrammarCommandState();
}

void GoToDefinitionImpl()
{
    HWND hSci = GetCurrentScintilla();
    TagEntry best;
    if (!FindDefinitionAtCaret(hSci, best)) {
        const std::string language = GetActiveTreeSitterLanguage(hSci);
        if (language.empty()) {
            ShowStatus(L"TreeSitterLexer: current buffer is not using a tree-sitter lexer");
        } else {
            ShowStatus(L"TreeSitterLexer: definition not found in current buffer");
        }
        return;
    }

    const std::string symbol = GetSelectedOrCurrentWord(hSci);
    if (symbol.empty()) {
        ShowStatus(L"TreeSitterLexer: current buffer is not using a tree-sitter lexer");
        return;
    }

    NavigateToPosition(hSci, static_cast<Sci_Position>(best.startByte));
    std::wstring status = L"TreeSitterLexer: go to definition -> ";
    status += nplx::widen(symbol);
    ShowStatus(status);

    UpdateDefinitionCommandState();
}

void selectCurrentSymbolDefinition() {
    GoToDefinitionImpl();
}

void goToCurrentSymbolDefinition() {
    GoToDefinitionImpl();
}

} // namespace

static void aboutDlg()
{
    nplx::showAbout(NPLX_PORT_INFO, "Syntax highlighting, folding and syntax-aware commands powered by tree-sitter grammars.\n"
        "Libraries: tree-sitter and tree-sitter-json by Max Brunsfeld and contributors (MIT); some queries from nvim-treesitter (Apache-2.0).\n"
        "GNU General Public License v2 or later.");
}

// Default shortcuts (users can remap them in the Shortcut Mapper)
static ShortcutKey g_nextDefinitionKey   = { true, true, false, 0x28 }; // Down
static ShortcutKey g_prevDefinitionKey   = { true, true, false, 0x26 }; // Up
static ShortcutKey g_expandSelectionKey  = { true, true, false, 'W' };
static ShortcutKey g_shrinkSelectionKey  = { true, true, true,  'W' };

FuncItem g_funcItems[kFuncItemCount];

static const bool g_init = [] {
    auto set = [](int i, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* key = nullptr, bool check = false) {
        nplx::setItemName(g_funcItems[i], name);
        g_funcItems[i]._pFunc = fn;
        g_funcItems[i]._pShKey = key;
        g_funcItems[i]._init2Check = check;
    };
    // 2, 7 and 12 are separators
    set(0, "Auto-detect Tree-sitter Language", toggleAutoDetectTreeSitterLanguage, nullptr, true);
    set(1, "Install Missing Bundled Grammar", installMissingBundledGrammar);
    set(3, "Go to Definition", goToCurrentSymbolDefinition);
    set(4, "Select Definition", selectCurrentSymbolDefinition);
    set(5, "Go to Next Definition", goToNextDefinition, &g_nextDefinitionKey);
    set(6, "Go to Previous Definition", goToPreviousDefinition, &g_prevDefinitionKey);
    set(8, "Expand Selection", expandSyntaxSelection, &g_expandSelectionKey);
    set(9, "Shrink Selection", shrinkSyntaxSelection, &g_shrinkSelectionKey);
    set(10, "Highlight Symbol Occurrences", toggleHighlightOccurrences, nullptr, true);
    set(11, "Show Symbol Path", showSymbolPath);
    set(13, "About TreeSitterLexer", aboutDlg);
    return true;
}();

static void onNotify(SCNotification* notifyCode)
{
    switch (notifyCode->nmhdr.code) {
    case NPPN_READY:
        SetMenuItemChecked(kAutoDetectCommandIndex, g_autoDetectEnabled);
        SetMenuItemChecked(kHighlightOccurrencesCommandIndex, g_highlightOccurrencesEnabled);
        if (g_autoDetectEnabled)
            autoDetectTreeSitterLanguage(true);
        UpdateDefinitionCommandState();
        UpdateInstallBundledGrammarCommandState();
        UpdateSyntaxCommandStates();
        break;
    case NPPN_BUFFERACTIVATED:
        if (g_autoDetectEnabled)
            autoDetectTreeSitterLanguage(true);
        UpdateDefinitionCommandState();
        UpdateInstallBundledGrammarCommandState();
        UpdateSyntaxCommandStates();
        UpdateOccurrenceHighlights(GetCurrentScintilla());
        break;
    case NPPN_LANGCHANGED:
        // NPLX: chosen in the Language menu, NotePadLX gave it the colors of TreeSitter.xml, for a light background
        if (HWND hSci = GetCurrentScintilla(); !GetActiveTreeSitterLanguage(hSci).empty())
            ApplyTreeSitterStyleColors(hSci);
        UpdateDefinitionCommandState();
        UpdateSyntaxCommandStates();
        UpdateOccurrenceHighlights(GetCurrentScintilla());
        break;
    case SCN_MODIFIED:
        if (notifyCode->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
            g_occurrenceTextDirty = true;
        break;
    case SCN_UPDATEUI:
        if (notifyCode->updated & SC_UPDATE_SELECTION) {
            UpdateDefinitionCommandState();
            // Install-ability depends on the file, not the caret, and checking
            // it hits the file system; it is refreshed on buffer activation
            // and after an install instead.
            // Use the view that fired the notification, not the focused one;
            // in split view they can differ.
            UpdateOccurrenceHighlights(static_cast<HWND>(notifyCode->nmhdr.hwndFrom));
        }
        break;
    }
}

static LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }

NPLX_PLUGIN_ENTRY_POINTS("TreeSitterLexer", g_funcItems, kFuncItemCount, onNotify, onMessage)

// ============================================================================
// Lexilla API exports: how NotePadLX discovers and creates external lexers
// ============================================================================
extern "C" {
NPLX_PLUGIN_EXPORT int GetLexerCount()
{
    TreeSitterRegistry::Instance().Initialize();
    return TreeSitterRegistry::Instance().GetLexerCount();
}

NPLX_PLUGIN_EXPORT void GetLexerName(unsigned int index, char* name, int bufLength)
{
    TreeSitterRegistry::Instance().GetLexerName(index, name, bufLength);
}

NPLX_PLUGIN_EXPORT ILexer5* CreateLexer(const char* name)
{
    return TreeSitterRegistry::Instance().CreateLexer(name);
}
}
