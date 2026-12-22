/** @file NWScriptLogger.cpp
 * Replaces the default NWScript Compiler Library logger with something a little more... juicy.
 *
 **/
 // Copyright (C) 2022 - Leonardo Silva 
 // The License.txt file describes the conditions under which this software may be distributed.

// NPLX: the jpcre2 regexes run on QRegularExpression (nplx_regex.hpp); include paths joined with '/'.

#include <cstdarg>
#include <cstdio>

#include "nplx_regex.hpp"
//#include <stdarg.h>
//#include "jpcre2.hpp"

#include "NWScriptLogger.h"

#define PREPROCESSORPARSE R"((?:[\w\s\\.\-\(\):]+)(?:[\w\s\\.\-\(\):]+)\((?:\d+)\):\s(?:\w+):\s(?:NSC6022): Preprocessed: (.*))"
#define COMPILERREGEXNATIVE R"((?<fileName>[\w\s\\.\-\(\):]+)\.(?<fileExt>[\w\s\\.\-\(\):]+)\((?<lineNumber>\d+)\):\s(?<type>\w+):\s(?<message>.+)\s(?<code>NSC\d+))"
#define COMPILERREGEXLEGACY R"((?<fileName>[\w\s\\.\-\(\):]+)\.(?<fileExt>[\w\s\\.\-\(\):]+)\((?<lineNumber>\d+)\):\s(?<type>\w+):\s(?<code>NSC\d+):\s(?<message>.+))"
#define GENERALMESSAGE R"(\s*(?<type>WARNING|ERROR|INFO)\s*:\s*(?<message>.+))"
#define INCLUDESPARSEREGEX R"( ShowIncludes: Handled resource ([^\/]+)\/([^\\\n]+))"

static const QRegularExpression preprocessorRegex = nplxre::make(PREPROCESSORPARSE);
static const QRegularExpression fileParsingMessageRegexNative = nplxre::make(COMPILERREGEXNATIVE);
static const QRegularExpression fileParsingMessageRegexLegacy = nplxre::make(COMPILERREGEXLEGACY);
static const QRegularExpression generalMessageRegex = nplxre::make(GENERALMESSAGE, false, true);
static const QRegularExpression includesRegex = nplxre::make(INCLUDESPARSEREGEX);

using namespace NWScriptPlugin;

void NWScriptLogger::log(const generic_string& message, LogType type, const generic_string& messageCode,
	const generic_string& fileName, const generic_string& fileExt, const generic_string& lineNumber)
{
	CompilerMessage newMessage = { type, message, messageCode, fileName, fileExt, lineNumber, {} };
	compilerMessages.push_back(newMessage);

	if (_messageCallback)
	{
		_messageCallback(newMessage);
	}
}

void NWScriptLogger::WriteText(const char* fmt, ...) {
	va_list params;
	va_start(params, fmt);
	WriteTextV(fmt, params);
	va_end(params);
}

void NWScriptLogger::WriteTextV(const char* fmt, va_list ap)
{
	char buf[1024];
	vsnprintf(buf, sizeof(buf), fmt, ap);

	// First deal with preprocessor's messages
	auto numbered = nplxre::matchNumbered(preprocessorRegex, buf, false);
	if (!numbered.empty())
	{
		processorContents << numbered[0][1] << "\n";
		return;
	}

	// Check for include files parsing
	numbered = nplxre::matchNumbered(includesRegex, buf, false);
	if (!numbered.empty())
	{
		includeFiles.push_back(properDirNameA(numbered[0][1]) + "/" + numbered[0][2]);
		return;
	}

	// Check for compiler file parsing messages
	// Parsing messages from new Beamdog's compiler, then from Legacy Compiler
	for (const QRegularExpression* re : { &fileParsingMessageRegexNative, &fileParsingMessageRegexLegacy })
	{
		auto named = nplxre::matchNamed(*re, buf, false);
		if (!named.empty())
		{
			auto& g = named[0];
			log(g["message"],
				(g["type"] == "Error") ? LogType::Error : (g["type"] == "Warning") ? LogType::Warning : LogType::Info,
				g["code"], g["fileName"], g["fileExt"], g["lineNumber"]);
			return;
		}
	}

	// Try again if nothing got first for general-purpose library messages
	auto named = nplxre::matchNamed(generalMessageRegex, buf, false);
	if (!named.empty())
	{
		auto& g = named[0];
		log(g["message"], (g["type"] == "ERROR") ? LogType::Error : (g["type"] == "WARNING") ? LogType::Warning : LogType::Info);
		return;
	}

	// If everything else fails, write a simple log message
	log(buf, LogType::ConsoleMessage);
}
