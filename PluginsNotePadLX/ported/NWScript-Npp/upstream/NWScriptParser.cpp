/** @file NWScriptParser.cpp
 * Parser for a NWScript.nss file
 *
 **/
 // Copyright (C) 2022 - Leonardo Silva 
 // The License.txt file describes the conditions under which this software may be distributed.

// NPLX: see NWScriptParser.h; the jpcre2 regexes run on QRegularExpression, UTF-16 files are decoded with
// QStringDecoder (upstream: Notepad++'s Utf8_16_Read).

#include <cstring>

//#include <assert.h>
//#include <memory>
//#include <string>
//#include <sstream>
//#include <algorithm>
//#include <utility>
//#include <tchar.h>
//#include <sys/stat.h>
//#include <fstream>
//#include <cctype>
//#include <iterator>
//#include <locale>
//#include <ShlObj.h>

#include <QStringDecoder>

#include "nplx_regex.hpp"
#include "NWScriptParser.h"

const std::string BASEREGEX = R"((?(DEFINE)(?<word>[\w\d.\-]++)(?<string>"(?>\\.|[^"\\]*+)*+")(?<token>\g<word>|\g<string>)(?<tokenVector>\[\s*+(?>\g<validValue>(?=\])|\g<validValue>,(?=\g<validValue>))*+\])(?<object>\{\s*+(?>\g<validValue>(?=\})|\g<validValue>,(?=\g<validValue>))*+\})(?<validValue>\s*+(?>\g<token>|\g<tokenVector>|\g<object>)\s*+)(?'param'\s*+(?>const)?\s*+(?#paramType)\w+\s*+(?#paramName)\w+\s*+(?>=\s*+(?#paramDefaultValue)\g<validValue>)?\s*+)(?<fnContents>{(?:[^{"}]*+|\g<string>|\g<fnContents>)*})))";
const std::string COMMENTSREGEX = R"((?(DEFINE)(?'commentLine'\/\/.*+)(?'comment'\/\*(?>\*\/|(?>(?>.|\n)(?!\*\/))*+)(?>(?>.|\n)(?=\*\/)\*\/)?)(?'cnotnull'(?>\g<commentLine>|\g<comment>)++)(?'c'\g<cnotnull>?))\g<cnotnull>)";
const std::string ENGINESTRUCTREGEX = R"(^\s*+\K(?>#define)\s++(?>ENGINE_STRUCTURE_\d++)\s++(?<name>\w++))";
const std::string FUNCTIONDECLARATIONREGEX = BASEREGEX + R"(^\s*+\K(?<type>\w+)\s*+(?<name>\w+)\s*+\((?<parametersString>(?>\g<param>(?=\))|\g<param>,(?=\g<param>))*+)\)\s*+;)";
const std::string FUNCTIONSDEFINITIONREGEX = BASEREGEX + R"(^\s*+\K(?>\w+)\s*+(?>\w+)\s*+\((?>(?>\g<param>,(?=\g<param>)|\g<param>(?=\))))*+\)\s*+\g<fnContents>)";
const std::string FUNTIONPARAMETERREGEX = BASEREGEX + R"(\s*+(?>const)?\s*+(?'type'\w+)\s*+(?'name'\w+)\s*+(?>=\s*+(?'defaultValue'\g<validValue>))?\s*+,?)";
const std::string CONSTANTREGEX = BASEREGEX + R"(^\s*+(?>const)?\s*+\K(?<type>\w+)\s*+(?<name>\w+)\s*+=\s*+(?<value>\g<validValue>)\s*+;)";
const std::string KEYWORDREGEX = R"(#?\w+)";

// We create and compile regexes only once during code initialization
static const QRegularExpression commentsRegEx = nplxre::make(COMMENTSREGEX, true);
static const QRegularExpression engineStructRegEx = nplxre::make(ENGINESTRUCTREGEX, true);
static const QRegularExpression functionsDeclarationRegEx = nplxre::make(FUNCTIONDECLARATIONREGEX, true);
static const QRegularExpression functionsDefinitionRegEx = nplxre::make(FUNCTIONSDEFINITIONREGEX, true);
static const QRegularExpression functionsParamRegEx = nplxre::make(FUNTIONPARAMETERREGEX, true);
static const QRegularExpression constantsRegEx = nplxre::make(CONSTANTREGEX, true);
static const QRegularExpression keywordImportW = nplxre::make(KEYWORDREGEX, true);

constexpr const int blockSize = 128 * 1024 + 4;

using namespace NWScriptPlugin;

bool NWScriptParser::ParseFile(const generic_string& sFileName, ScriptParseResults& outParseResults)
{
	// Read the raw file contents
	std::string sFileContents;
	if (!fileToBuffer(sFileName, sFileContents))
		return false;

	// Convert unicode files
	if (auto encoding = QStringConverter::encodingForData(QByteArrayView(sFileContents.data(), static_cast<qsizetype>(std::min<size_t>(sFileContents.size(), blockSize))));
		encoding && (*encoding == QStringConverter::Utf16LE || *encoding == QStringConverter::Utf16BE))
	{
		QStringDecoder decoder(*encoding);
		sFileContents = QString(decoder(QByteArrayView(sFileContents.data(), static_cast<qsizetype>(sFileContents.size())))).toStdString();
	}

	// Create file structure
	CreateNWScriptStructure(sFileContents, outParseResults);

	return true;
}

bool NWScriptParser::ParseBatch(const std::vector<generic_string>& sFilePaths, ScriptParseResults& outParseResults)
{
	for (const generic_string& path : sFilePaths)
	{
		if (!ParseFile(path, outParseResults))
			return false;
	}

	return true;
}

void NWScriptParser::CreateNWScriptStructure(const std::string& sFileContents, ScriptParseResults& outParseResults)
{
	// First we strip all comments - even malformed ones, so we can use faster regexes for the rest
	std::string cleanFile = nplxre::replaceAll(commentsRegEx, sFileContents, "");

	// And then we strip function definitions - so we don't catch any scoped variable.
	cleanFile = nplxre::replaceAll(functionsDefinitionRegEx, cleanFile, "");

	// Then we create the capture groups and first step: engine structs.
	auto captureGroup = nplxre::matchNamed(engineStructRegEx, cleanFile);
	outParseResults.EngineStructuresCount += static_cast<int>(captureGroup.size());
	for (auto& group : captureGroup)
	{
		NWScriptParser::ScriptMember n;
		n.mID = MemberID::EngineStruct; n.sName = group["name"];
		outParseResults.Members.insert(n);
	}

	// Function declarations and their parameters
	captureGroup = nplxre::matchNamed(functionsDeclarationRegEx, cleanFile);
	outParseResults.FunctionsCount += static_cast<int>(captureGroup.size());
	for (auto& group : captureGroup)
	{
		std::vector<ScriptParamMember> params;
		for (auto& sub : nplxre::matchNamed(functionsParamRegEx, group["parametersString"]))
		{
			ScriptParamMember s;
			s.sType = sub["type"]; s.sName = sub["name"];
			s.sDefaultValue = sub["defaultValue"];
			params.push_back(s);
		}

		NWScriptParser::ScriptMember Me;
		Me.mID = MemberID::Function; Me.sType = group["type"];
		Me.sName = group["name"]; Me.params = params;
		outParseResults.Members.insert(Me);
	}

	// Constants
	captureGroup = nplxre::matchNamed(constantsRegEx, cleanFile);
	outParseResults.ConstantsCount += static_cast<int>(captureGroup.size());
	for (auto& group : captureGroup)
	{
		NWScriptParser::ScriptMember n;
		n.mID = MemberID::Constant; n.sType = group["type"]; n.sName = group["name"];
		n.sValue = group["value"];
		outParseResults.Members.insert(n);
	}
}

void NWScriptParser::ScriptParseResults::AddSpacedStringAsKeywords(const std::string& sKWArray)
{
	for (auto& match : nplxre::matchNumbered(keywordImportW, sKWArray))
	{
		ScriptMember m;
		m.mID = MemberID::Keyword; m.sName = match[0];
		Members.insert(m);
		KeywordCount++;
	}
}

// bitsery's default configuration: little-endian fixed-size integers (the enum as its int), and container and
// string sizes as 1, 2 or 4 bytes (high bits 0x, 10 or 11 of the first byte), elements following.
namespace {

	struct Writer {
		std::string out;
		void u8(uint8_t v) { out.push_back(static_cast<char>(v)); }
		void i32(int32_t v) { for (int i = 0; i < 4; ++i) u8(static_cast<uint8_t>(static_cast<uint32_t>(v) >> (8 * i))); }
		void size(size_t n) {
			if (n < 0x80u) u8(static_cast<uint8_t>(n));
			else if (n < 0x4000u) { u8(static_cast<uint8_t>((n >> 8) | 0x80u)); u8(static_cast<uint8_t>(n)); }
			else { u8(static_cast<uint8_t>((n >> 24) | 0xC0u)); u8(static_cast<uint8_t>(n >> 16)); u8(static_cast<uint8_t>(n)); u8(static_cast<uint8_t>(n >> 8)); }
		}
		void str(const std::string& s) { size(s.size()); out += s; }
	};

	struct Reader {
		const std::string& in;
		size_t pos = 0;
		bool ok = true;
		uint8_t u8() { if (pos >= in.size()) { ok = false; return 0; } return static_cast<uint8_t>(in[pos++]); }
		int32_t i32() { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(u8()) << (8 * i); return static_cast<int32_t>(v); }
		size_t size() {
			const uint8_t hb = u8();
			if (hb < 0x80u) return hb;
			const uint8_t lb = u8();
			if (hb & 0x40u) {
				const uint16_t lw = static_cast<uint16_t>(u8() | (u8() << 8));
				return ((((hb & 0x3Fu) << 8) | lb) << 16) | lw;
			}
			return ((hb & 0x7Fu) << 8) | lb;
		}
		std::string str() {
			const size_t n = size();
			if (!ok || pos + n > in.size()) { ok = false; return std::string(); }
			std::string s = in.substr(pos, n);
			pos += n;
			return s;
		}
	};

}

bool NWScriptParser::ScriptParseResults::SerializeToFile(generic_string filePath)
{
	Writer w;
	w.i32(EngineStructuresCount); w.i32(FunctionsCount); w.i32(ConstantsCount); w.i32(KeywordCount);
	w.size(Members.size());
	for (const ScriptMember& m : Members)
	{
		w.i32(static_cast<int32_t>(m.mID));
		w.str(m.sType); w.str(m.sName); w.str(m.sValue);
		w.size(m.params.size());
		for (const ScriptParamMember& p : m.params)
		{
			w.str(p.sType); w.str(p.sName); w.str(p.sDefaultValue);
		}
	}
	return bufferToFile(filePath, w.out);
}

bool NWScriptParser::ScriptParseResults::SerializeFromFile(generic_string filePath)
{
	std::string fileContents;
	if (!fileToBuffer(filePath, fileContents))
		return false;

	Reader r { fileContents };
	EngineStructuresCount = r.i32(); FunctionsCount = r.i32(); ConstantsCount = r.i32(); KeywordCount = r.i32();
	const size_t count = r.size();
	for (size_t i = 0; i < count && r.ok; ++i)
	{
		ScriptMember m;
		m.mID = static_cast<MemberID>(r.i32());
		m.sType = r.str(); m.sName = r.str(); m.sValue = r.str();
		const size_t params = r.size();
		for (size_t j = 0; j < params && r.ok; ++j)
		{
			ScriptParamMember p;
			p.sType = r.str(); p.sName = r.str(); p.sDefaultValue = r.str();
			m.params.push_back(p);
		}
		if (r.ok)
			Members.insert(m);
	}
	return true;
}
