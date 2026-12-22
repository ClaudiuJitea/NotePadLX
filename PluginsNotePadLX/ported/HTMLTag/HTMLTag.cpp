// HTML Tag (https://github.com/rdipardo/nppHTMLTag), Copyright (c) 2024 Robert Di Pardo; original Pascal plugin (c)
// Martijn Coppoolse. This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0 (LICENSE).
//
// NPLX: HTML Tag 1.6.1 for NotePadLX (Linux): upstream's HtmlTag.cpp, TagFinder.cpp, Entities.cpp and Unicode.cpp on
// the plugin kit, the same logic line by line: tag jumping and selection (void elements, self-closing tags, a tag with
// no match flashed in STYLE_BRACEBAD), entity and Unicode encoding and decoding (UTF-16 code units and surrogate pairs
// as upstream's Windows wide strings, here in QString), decoding as you type, entity and emoji autocompletion and
// synchronized tag renaming, with the menu, shortcuts and options (<config>/HTMLTag/options.ini) of upstream. The
// entity table is upstream's HTMLTag-entities.ini (installed beside the plugin; a copy in <config>/HTMLTag/entities.ini
// is used first and reloaded when saved), read with case-sensitive names; the icons are upstream's (upstream/XPM.h).
// The menu is in English (upstream's translations follow the Windows UI language).

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>

#include <dlfcn.h>

#include <algorithm>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "NplxPluginKit.h"
#include "upstream/XPM.h"

bool nplxHtmlTagDarkMode() { return nplx::host().npp(NPPM_ISDARKMODEENABLED) != 0; }

namespace
{
	// ---- upstream's options (HtmlTag.h)
	struct Options
	{
		bool liveEntityDecoding = false;
		bool liveUnicodeDecoding = false;
		bool entityAutoCompletion = true;
		std::string unicodePrefix;
		std::string unicodeRE;
	} options;

	constexpr unsigned soNone = 0x1, soTags = 0x2, soContents = 0x4;
	constexpr char amp = '&', semi = ';', colon = ':';
	const QString scDigits = QStringLiteral("0123456789");
	const QString scHexLetters = QStringLiteral("ABCDEFabcdef");
	const QString scLetters = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz");
	constexpr char acListKey[] = "_autocompletions";
	constexpr char defaultUnicodePrefix[] = R"(\u)";

	typedef std::unordered_map<std::string, std::string> EntityList;
	std::map<std::string, EntityList> entityMap;

	enum SelectionMode { smStreamSingle, smStreamMulti, smOther };
	enum DecodeCmd { dcAuto = -1, dcEntity, dcUnicode };

	// ---- the document (upstream SciTextObjects)
	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }
	Sci_Position docLength() { return sci(SCI_GETLENGTH); }

	struct Range
	{
		Sci_Position start = 0, end = 0;
		Sci_Position length() const { return std::abs(end - start); }
		explicit operator bool() const { return length() > 0; }
		void clear() { start = end = 0; }
		void setStart(Sci_Position v) { start = v <= INVALID_POSITION ? 0 : v; }
		void setEnd(Sci_Position v) { end = v <= INVALID_POSITION ? docLength() : v; }
		std::string bytes() const { return length() > 0 ? nplx::host().textRange(std::min(start, end), std::max(start, end)) : std::string(); }
		QString text() const { return QString::fromStdString(bytes()); }
		// SciTextRange::setText
		void setText(const QString& value)
		{
			const QByteArray chars = value.toUtf8();
			sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(start), end);
			const LRESULT n = sci(SCI_REPLACETARGETMINIMAL, static_cast<WPARAM>(chars.size()), reinterpret_cast<LPARAM>(chars.constData()));
			start += n;
		}
		void select() const
		{
			sci(SCI_SETSELECTION, static_cast<WPARAM>(end), start);
			sci(SCI_SCROLLCARET);
		}
		// SciTextRange::mark: the range in a style for a while
		void mark(int style, int durationMs) const
		{
			const Sci_Position styleEnd = sci(SCI_GETENDSTYLED);
			sci(SCI_STARTSTYLING, static_cast<WPARAM>(start));
			sci(SCI_SETSTYLING, static_cast<WPARAM>(length()), style);
			sci(SCI_STARTSTYLING, static_cast<WPARAM>(styleEnd));
			const Sci_Position from = start;
			NppHandle view = nplx::host().currentView();
			QTimer::singleShot(durationMs, [view, from] {
				Sci_Position e = nplx::host().sciOn(view, SCI_GETENDSTYLED);
				nplx::host().sciOn(view, SCI_STARTSTYLING, static_cast<WPARAM>(std::min(e, from)));
				nplx::host().sciOn(view, SCI_COLOURISE, static_cast<WPARAM>(std::min(e, from)), -1);
			});
		}
	};

	// SciActiveDocument::find: start > end searches backward; -1 is the document's start / end
	void find(const std::string& text, Range& target, int flags = 0, Sci_Position startPos = INVALID_POSITION, Sci_Position endPos = INVALID_POSITION)
	{
		Sci_TextToFindFull ttf{};
		ttf.chrg.cpMin = startPos < 0 ? 0 : startPos;
		ttf.chrg.cpMax = endPos < 0 ? docLength() : endPos;
		ttf.lpstrText = text.c_str();
		if (sci(SCI_FINDTEXTFULL, static_cast<WPARAM>(flags), reinterpret_cast<LPARAM>(&ttf)) == INVALID_POSITION)
			target.start = target.end = 0;
		else
		{
			target.setStart(ttf.chrgText.cpMin);
			target.setEnd(ttf.chrgText.cpMax);
		}
	}

	SelectionMode selectionMode()
	{
		if (sci(SCI_GETSELECTIONMODE) != SC_SEL_STREAM)
			return smOther;
		return sci(SCI_GETSELECTIONS) > 1 ? smStreamMulti : smStreamSingle;
	}
	Sci_Position currentPosition() { return sci(SCI_GETCURRENTPOS); }
	void currentPosition(Sci_Position v)
	{
		sci(SCI_SETANCHOR, static_cast<WPARAM>(v));
		sci(SCI_SETCURRENTPOS, static_cast<WPARAM>(v));
	}
	Sci_Position nextLineStartPosition()
	{
		return sci(SCI_POSITIONAFTER, static_cast<WPARAM>(sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(currentPosition()))))));
	}
	void select(Sci_Position startPos, Sci_Position length)
	{
		const LRESULT mode = sci(SCI_GETSELECTIONMODE);
		if (mode != SC_SEL_STREAM)
			sci(SCI_SETSELECTIONMODE, SC_SEL_STREAM);
		sci(SCI_SETSEL, static_cast<WPARAM>(startPos), startPos + length);
		if (mode != SC_SEL_STREAM)
			sci(SCI_SETSELECTIONMODE, static_cast<WPARAM>(mode));
	}
	bool hasSelection() { return sci(SCI_GETSELECTIONEND) != sci(SCI_GETSELECTIONSTART); }
	QString selectionText() { return QString::fromStdString(nplx::host().selectedText()); }
	// SciSelection::setText: the selection replaced, and kept around the new text
	void setSelectionText(const QString& value)
	{
		const QByteArray chars = value.toUtf8();
		const bool reversed = sci(SCI_GETANCHOR) > currentPosition();
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(chars.constData()));
		const Sci_Position endPos = currentPosition();
		if (reversed)
			sci(SCI_SETSEL, static_cast<WPARAM>(endPos), endPos - chars.size());
		else
			sci(SCI_SETSEL, static_cast<WPARAM>(endPos - chars.size()), endPos);
	}
	void clearSelection() { sci(SCI_SETANCHOR, static_cast<WPARAM>(currentPosition())); }

	int documentLangType()
	{
		int lang = L_TEXT;
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
		return lang;
	}

	bool sameText(std::string a, std::string b)
	{
		std::transform(a.begin(), a.end(), a.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a == b;
	}
	// TextConv::pos: 1-based, 0 when not found
	size_t pos(const char* sub, const std::string& s)
	{
		const size_t r = s.find(sub);
		return r == std::string::npos ? 0 : r + 1;
	}

	// ---- files
	std::string moduleDir()
	{
		Dl_info info{};
		if (dladdr(reinterpret_cast<void*>(&moduleDir), &info) && info.dli_fname)
			return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath().toStdString();
		return {};
	}
	QString configDir()
	{
		const std::string base = nplx::host().pluginsConfigDir();
		return base.empty() ? QString() : QString::fromStdString(base) + QStringLiteral("/HTMLTag");
	}
	QString entitiesConfigPath() { return configDir().isEmpty() ? QString() : configDir() + QStringLiteral("/entities.ini"); }

	// a plain INI reader for the entity table: names are case-sensitive (&Aacute; and &aacute; differ)
	bool readIniSection(const QString& path, const std::string& section, std::vector<std::pair<std::string, std::string>>& out)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			return false;
		bool in = false;
		while (!f.atEnd())
		{
			std::string line = f.readLine().trimmed().toStdString();
			if (line.empty() || line[0] == ';' || line[0] == '#')
				continue;
			if (line.front() == '[')
			{
				in = line == "[" + section + "]";
				continue;
			}
			if (!in)
				continue;
			const size_t eq = line.find('=');
			if (eq != std::string::npos)
				out.emplace_back(line.substr(0, eq), line.substr(eq + 1));
		}
		return true;
	}

	// ---- HtmlTagPlugin::getEntities
	void getEntities(EntityList& list, bool preferEmoji = false)
	{
		const char* listName = documentLangType() == L_XML ? "XML" : (preferEmoji ? "Emoji" : "HTML 5");
		auto it = entityMap.find(listName);
		if (it != entityMap.end() && !it->second.empty())
		{
			list = it->second;
			return;
		}
		QString iniFile = entitiesConfigPath();
		if (iniFile.isEmpty() || !QFileInfo::exists(iniFile))
		{
			const QString installed = QString::fromStdString(moduleDir()) + QStringLiteral("/HTMLTag-entities.ini");
			if (!QFileInfo::exists(installed))
			{
				nplx::messageBox("Missing Entities File", ("entities.ini must be saved in folder:\n" + configDir() + "\nor HTMLTag-entities.ini in folder:\n" + QString::fromStdString(moduleDir())).toStdString(), true);
				return;
			}
			iniFile = installed;
		}
		std::vector<std::pair<std::string, std::string>> charRefs;
		if (!readIniSection(iniFile, listName, charRefs) || charRefs.empty())
			return;
		EntityList& entities = entityMap[listName];
		std::stringstream acListBuf;
		for (const auto& [name, value] : charRefs)
		{
			int codePoint = 0;
			try
			{
				codePoint = std::stoi(value);
			}
			catch (...)
			{
				continue;
			}
			if (codePoint > 0)
			{
				entities[name] = std::to_string(codePoint);
				acListBuf << name;
				if (!preferEmoji)
				{
					entities[std::to_string(codePoint)] = name;
					acListBuf << semi << '?' << HtmlTag::Entities::XPM::getID();
				}
				else
					acListBuf << colon << '?' << HtmlTag::Entities::XPM::getGitHubID();
				acListBuf << ' ';
			}
		}
		entities[acListKey] = acListBuf.str();
		list = entities;
	}

	// ---- Entities.cpp
	int doEncodeEntities(QString& text, const EntityList& entities, bool includeLineBreaks)
	{
		int result = 0;
		if (entities.empty() || selectionMode() != smStreamSingle)
			return result;
		QString encodedEntity;
		for (qsizetype chIndex = text.size() - 1; chIndex >= 0; chIndex--)
		{
			qsizetype startPos = chIndex, endPos = chIndex + 1;
			uint32_t charCode = text[chIndex].unicode();
			bool didReplace = false;
			auto e = entities.find(std::to_string(charCode));
			if (e != entities.end() && !e->second.empty())
			{
				didReplace = true;
				encodedEntity = QString::fromStdString(e->second);
			}
			else if (charCode > 127 || (includeLineBreaks && (charCode == '\n' || charCode == '\r')))
			{
				const qsizetype chPrevIndex = std::max<qsizetype>(0, chIndex - 1);
				const uint32_t chPrevCode = text[chPrevIndex].unicode();
				if (chPrevCode >= 0xD800 && chPrevCode <= 0xDBFF)
				{
					charCode = ((chPrevCode & 0x03FFU) << 10) | (charCode & 0x03FFU) | 0x10000U;
					encodedEntity = QStringLiteral("#x") + QString::number(charCode, 16).toUpper().rightJustified(6, QLatin1Char('0'));
					startPos = chPrevIndex;
					chIndex--;
				}
				else
					encodedEntity = QStringLiteral("#") + QString::number(charCode);
				didReplace = true;
			}
			if (didReplace)
			{
				text.replace(startPos, endPos - startPos, QLatin1Char('&') + encodedEntity + QLatin1Char(';'));
				++result;
			}
		}
		return result;
	}

	void encodeEntities(bool includeLineBreaks = false)
	{
		EntityList entities;
		getEntities(entities);
		QString text = selectionText();
		if (doEncodeEntities(text, entities, includeLineBreaks) > 0)
		{
			setSelectionText(text);
			clearSelection();
		}
	}

	int decodeEntities()
	{
		int result = 0;
		if (selectionMode() != smStreamSingle)
			return result;
		QChar chStart = QLatin1Char(amp), chEnd = QLatin1Char(semi), chInvalid = QLatin1Char(colon);
		QString target = selectionText();
		qsizetype charIndex = target.indexOf(chStart); // an entity
		if (charIndex < 0)
		{
			chStart = QLatin1Char(colon);
			charIndex = target.indexOf(chStart); // an emoji
			if (charIndex < 0)
				return result;
			chInvalid = QLatin1Char(semi);
			chEnd = chStart;
		}
		const qsizetype endPos = target.indexOf(chEnd, charIndex);
		// the selection must hold the terminating char; no `:` inside entities, no `;` inside emoji
		{
			const qsizetype invalidAt = target.indexOf(chInvalid, charIndex);
			if (endPos < 0 || (invalidAt >= 0 && invalidAt < endPos))
				return result;
		}
		EntityList entities;
		const bool preferEmoji = chStart == QLatin1Char(colon);
		getEntities(entities, preferEmoji);
		while (charIndex >= 0)
		{
			const qsizetype firstPos = charIndex + 1;
			qsizetype lastPos = firstPos;
			qsizetype nextIndex = target.size() + 1;
			bool isNumeric = false, isHex = false;
			QString allowedChars;
			for (qsizetype i = 1; i < target.size() - firstPos; i++)
			{
				if (i == 1)
				{
					if (!preferEmoji && target[firstPos] == QLatin1Char('#'))
					{
						isNumeric = true;
						allowedChars += QStringLiteral("x") + scDigits;
					}
					else
					{
						allowedChars += scLetters + scDigits;
						if (preferEmoji)
							allowedChars += QStringLiteral("+_-");
					}
				}
				else if (i == 2)
				{
					if (isNumeric && target[firstPos + 1] == QLatin1Char('x'))
					{
						isHex = true;
						allowedChars += scHexLetters;
					}
					allowedChars += chEnd;
				}
				if (!allowedChars.contains(target[firstPos + i]))
				{
					lastPos = firstPos + i - 1; // an invalid char
					nextIndex = firstPos + i;
					break;
				}
				else if (target[firstPos + i] == chEnd)
				{
					lastPos = firstPos + i - 1; // the end
					nextIndex = firstPos + i + 1;
					break;
				}
			}
			int codePoint = 0;
			bool isValid = false, ok = true;
			if (isNumeric)
			{
				if (isHex)
					codePoint = target.mid(firstPos + 2, lastPos - firstPos - 1).toInt(&ok, 16);
				else
					codePoint = target.mid(firstPos + 1, lastPos - firstPos).toInt(&ok);
				isValid = ok && codePoint != 0;
			}
			else
			{
				auto e = entities.find(target.mid(firstPos, lastPos - firstPos + 1).toStdString());
				if (e != entities.end() && !e->second.empty())
				{
					codePoint = std::atoi(e->second.c_str());
					isValid = codePoint != 0;
				}
			}
			if (!ok || (isValid && nextIndex > target.size()))
				break; // upstream: std::stoi / substr throw, and the loop ends
			if (isValid)
			{
				QString decoded;
				if (codePoint >= 0x010000 && codePoint <= 0x10FFFF)
				{
					decoded += QChar(static_cast<char16_t>(((codePoint - 0x10000) >> 10) + 0xD800));
					decoded += QChar(static_cast<char16_t>(((codePoint - 0x10000) & 0x03FF) + 0xDC00));
				}
				else
					decoded += QChar(static_cast<char16_t>(codePoint));
				target = target.left(firstPos - 1) + decoded + target.mid(nextIndex);
				++result;
			}
			charIndex = target.indexOf(chStart, firstPos);
		}
		if (result > 0)
		{
			setSelectionText(target);
			clearSelection();
		}
		return result;
	}

	// ---- Unicode.cpp
	int doEncodeUnicode(QString& text, bool multiSel)
	{
		int result = 0;
		if (multiSel)
			return result;
		const QString prefix = QString::fromStdString(options.unicodePrefix);
		for (qsizetype chIndex = text.size() - 1; chIndex >= 0; chIndex--)
		{
			uint32_t charCode = text[chIndex].unicode();
			if (charCode > 127)
			{
				int nDigits = 4;
				qsizetype startPos = chIndex, endPos = chIndex + 1;
				const qsizetype chPrevIndex = std::max<qsizetype>(0, chIndex - 1);
				const uint32_t chPrevCode = text[chPrevIndex].unicode();
				if (chPrevCode >= 0xD800 && chPrevCode <= 0xDBFF)
				{
					charCode = ((chPrevCode & 0x03FFU) << 10) | (charCode & 0x03FFU) | 0x10000U;
					startPos = chPrevIndex;
					nDigits = 6;
					chIndex--;
				}
				text = text.left(startPos) + prefix + QString::number(charCode, 16).toUpper().rightJustified(nDigits, QLatin1Char('0')) + text.mid(endPos);
				++result;
			}
		}
		return result;
	}

	void encodeUnicode()
	{
		QString targetText = selectionText();
		if (doEncodeUnicode(targetText, selectionMode() != smStreamSingle) > 0)
		{
			setSelectionText(targetText);
			clearSelection();
		}
	}

	QString utf16Pair(int head, int tail)
	{
		const char16_t units[2] = { static_cast<char16_t>(head), static_cast<char16_t>(tail) };
		return QString(reinterpret_cast<const QChar*>(units), 2);
	}

	int decodeUnicode()
	{
		int result = 0;
		if (selectionMode() != smStreamSingle)
			return result;
		const Sci_Position lenPrefix = static_cast<Sci_Position>(options.unicodePrefix.size());
		const std::string& pattern = options.unicodeRE;
		Range target;
		target.setStart(sci(SCI_GETSELECTIONSTART));
		target.setEnd(sci(SCI_GETSELECTIONEND));
		Range match;
		sci(SCI_BEGINUNDOACTION);
		do
		{
			find(pattern, match, SCFIND_REGEXP, target.start, target.end);
			if (match.length() != 0)
			{
				target.setStart(match.start + 1);
				bool ok = false;
				int head = QString::fromStdString(match.bytes().substr(static_cast<size_t>(lenPrefix), 6)).toInt(&ok, 16), tail = 0;
				if (!ok)
					break;
				if (head >= 0x010000 && head <= 0x10FFFF)
				{
					tail = ((head - 0x10000) & 0x03FF) + 0xDC00;
					head = ((head - 0x10000) >> 10) + 0xD800;
					match.setText(utf16Pair(head, tail));
				}
				else if (head >= 0xD800 && head <= 0xDBFF)
				{
					Range matchNext;
					find(pattern, matchNext, SCFIND_REGEXP, match.end - lenPrefix, target.end);
					if (matchNext.length() != 0)
					{
						tail = QString::fromStdString(matchNext.bytes().substr(static_cast<size_t>(lenPrefix), 4)).toInt(&ok, 16);
						if (ok && tail > 0 && tail < 0xFFFF)
						{
							matchNext.setText(QString());
							match.setText(utf16Pair(head, tail));
							if (result < 1)
								sci(SCI_SETSELECTIONSTART, static_cast<WPARAM>(match.start));
						}
					}
				}
				else
					match.setText(QString(QChar(static_cast<char16_t>(head))));
				if (result < 1)
					sci(SCI_SETSELECTIONSTART, static_cast<WPARAM>(match.start));
				++result;
			}
		} while (match.length() != 0);
		sci(SCI_ENDUNDOACTION);
		if (result > 0)
			clearSelection();
		return result;
	}

	// ---- TagFinder.cpp
	const char* voidElements[] = { "AREA", "BASE", "BASEFONT", "BR", "COL", "EMBED", "FRAME", "HR", "IMG", "INPUT",
		"ISINDEX", "LINK", "META", "PARAM", "SOURCE", "TRACK", "WBR" };
	constexpr int ncHighlightTimeout = 1000;
	enum SearchDirection { dirBackward = -1, dirNone, dirForward, dirUnknown };

	Range extractTagName(std::string& tagName, bool& isOpenTag, bool& isEndTag, Sci_Position tagPos = -1)
	{
		bool closureFound = false;
		isOpenTag = true;
		isEndTag = false;
		tagName.clear();
		if (tagPos < 0)
		{
			const Sci_Position caret = currentPosition();
			// the default search direction forward
			tagPos = caret <= sci(SCI_GETANCHOR) ? caret + 1 : caret;
		}
		Range result;
		// backward first, in case the nearest tag is before the caret
		find("<", result, 0, tagPos, 0);
		if (result.length() == 0)
		{
			find("<", result, 0, tagPos);
			if (result.length() == 0)
				return result;
		}
		Range tagEnd;
		find(">", tagEnd, 0, result.end + 1);
		if (tagEnd.length() == 0)
			return result;
		result.setEnd(tagEnd.end);
		const std::string digits = "0123456789", letters = scLetters.toStdString(), attrchars = "-_.:";
		tagName = result.bytes();
		size_t startIndex = 0, endIndex = 0;
		auto isNameChar = [&](char c) {
			return digits.find(c) != std::string::npos || letters.find(c) != std::string::npos || attrchars.find(c) != std::string::npos;
		};
		for (size_t i = 1; i < tagName.length(); i++)
		{
			if (tagName.substr(i) == "/>")
			{
				// obviously a self-closing tag
				isOpenTag = true;
				isEndTag = true;
				endIndex = i - 1;
				break;
			}
			else if (startIndex == 0)
			{
				if (tagName[i] == '/')
				{
					isOpenTag = false;
					isEndTag = true;
				}
				else if (isNameChar(tagName[i]))
					startIndex = i;
			}
			else if (endIndex == 0)
			{
				if (tagName[i] && !isNameChar(tagName[i]))
				{
					endIndex = i - 1;
					if (isEndTag)
						break;
				}
			}
			else
			{
				if (tagName[i] == '/')
					closureFound = true;
				else if (closureFound && !std::isspace(static_cast<unsigned char>(tagName[i])))
					closureFound = false;
			}
		}
		isEndTag = isEndTag || closureFound;
		if (endIndex == 0)
			tagName = tagName.substr(startIndex);
		else
			tagName = tagName.substr(startIndex, endIndex - startIndex + 1);
		return result;
	}

	void selectTags(Range startTag, Range* endTag = nullptr)
	{
		const std::string startTagName = startTag.bytes();
		size_t tagAttrPos = pos(" ", startTagName);
		// attributes left out of the selection
		if (tagAttrPos > pos("<", startTagName))
			startTag.setEnd(startTag.start + static_cast<Sci_Position>(tagAttrPos));
		// '<' or '</' and '>' left out
		if (endTag == nullptr)
		{
			startTag.setStart(startTag.start + static_cast<Sci_Position>(pos("<", startTagName)));
			if (startTag.bytes().find("/>") != std::string::npos)
				startTag.setEnd(startTag.end - 1);
		}
		else
		{
			const std::string tagNameBuf = startTagName.substr(0, static_cast<size_t>(startTag.length()));
			startTag.setStart(startTag.start + static_cast<Sci_Position>(pos("/", tagNameBuf) >> 1) + 1);
		}
		sci(SCI_SETSELECTION, static_cast<WPARAM>(startTag.start), startTag.end - 1);
		if (endTag)
		{
			const std::string endTagName = endTag->bytes();
			tagAttrPos = pos(" ", endTagName);
			if (tagAttrPos > pos("<", endTagName))
				endTag->setEnd(endTag->start + static_cast<Sci_Position>(tagAttrPos));
			const std::string tagNameBuf = endTagName.substr(0, static_cast<size_t>(endTag->length()));
			sci(SCI_ADDSELECTION, static_cast<WPARAM>(endTag->start + static_cast<Sci_Position>(pos("/", tagNameBuf) >> 1) + 1), endTag->end - 1);
		}
	}

	void findMatchingTag(unsigned opts = soNone)
	{
		struct TagPair
		{
			std::string name;
			Range tag;
		};
		std::string tagName;
		bool dispose = false;
		SearchDirection searchDirection = dirUnknown;
		Range match;
		Range currentTag;
		bool haveCurrent = false;
		std::vector<TagPair> matchingTags;

		auto classifyTag = [&](SearchDirection processDirection, char prefix) {
			tagName.insert(0, 1, prefix);
			if (matchingTags.empty())
			{
				matchingTags.push_back(TagPair{ tagName, currentTag });
				dispose = false;
				searchDirection = processDirection;
			}
			else if (sameText(tagName.substr(1), matchingTags.front().name.substr(1)))
			{
				if (searchDirection == processDirection)
				{
					matchingTags.push_back(TagPair{ tagName, currentTag });
					dispose = false;
				}
				else if (matchingTags.size() > 1)
					matchingTags.pop_back();
				else
				{
					match = currentTag;
					matchingTags.push_back(TagPair{ tagName, currentTag });
					dispose = false;
				}
			}
		};

		Range nextTag;
		bool isStartTag = false, isEndTag = false;
		const bool isXML = documentLangType() == L_XML;
		const bool wantSelection = !(opts & soNone);
		const bool contentsOnly = wantSelection && !(opts & soTags);
		const bool tagsOnly = wantSelection && !(opts & soContents);
		do
		{
			dispose = true;
			if (!nextTag)
				currentTag = extractTagName(tagName, isStartTag, isEndTag); // first: from the caret
			else
			{
				currentTag = extractTagName(tagName, isStartTag, isEndTag, nextTag.start + 1);
				nextTag.clear();
			}
			haveCurrent = true;
			if (!tagName.empty())
			{
				// HTML void elements close themselves
				if (!isXML && isStartTag && !isEndTag)
					for (const char* v : voidElements)
						if (sameText(tagName, v))
						{
							isEndTag = true;
							break;
						}
				if (isStartTag && isEndTag)
				{
					tagName.insert(0, 1, '*');
					if (matchingTags.empty())
					{
						match = currentTag;
						matchingTags.push_back(TagPair{ tagName, currentTag });
						dispose = false;
						searchDirection = dirNone;
					}
				}
				else if (isStartTag)
					classifyTag(dirForward, '+');
				else if (isEndTag)
					classifyTag(dirBackward, '-');
				else
					QApplication::beep();
			}
			// the next tag in the search direction
			switch (searchDirection)
			{
				case dirForward:
					nextTag.clear();
					find("<[^%\\?\\r\\n\\t 0-9]", nextTag, SCFIND_REGEXP | SCFIND_POSIX, currentTag.end);
					if (nextTag.length() != 0)
						nextTag.setEnd(nextTag.end - 1);
					else
						nextTag.clear();
					break;
				case dirBackward:
				{
					Sci_Position initPos = currentTag.start;
					do
					{
						nextTag.clear();
						find(">", nextTag, 0, initPos, 0);
						if (nextTag.length() != 0)
						{
							if (nextTag.start == 0)
							{
								nextTag.clear();
								break;
							}
							nextTag.setStart(nextTag.start - 1);
							const std::string t = nextTag.bytes();
							if (!t.empty() && (t[0] == '%' || t[0] == '?'))
							{
								initPos = nextTag.start;
								continue;
							}
							nextTag.setStart(nextTag.start + 1);
							break;
						}
						nextTag.clear();
					} while (nextTag);
					break;
				}
				default:
					nextTag.clear();
					break;
			}
			if (dispose)
				haveCurrent = false;
		} while (nextTag && !match);

		if (match)
		{
			if (matchingTags.size() == 2)
			{
				currentTag = matchingTags.front().tag;
				// the matching tag may be in a fold
				sci(SCI_FOLDLINE, static_cast<WPARAM>(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(match.start))), SC_FOLDACTION_EXPAND);
				if (wantSelection && !tagsOnly)
				{
					Range selRange, selRangeNoSpaces;
					if (currentTag.start < match.start)
					{
						selRange.setStart(contentsOnly ? currentTag.end : currentTag.start);
						selRange.setEnd(contentsOnly ? match.start : match.end);
					}
					else
					{
						selRange.setStart(contentsOnly ? match.end : match.start);
						selRange.setEnd(contentsOnly ? currentTag.start : currentTag.end);
					}
					if (contentsOnly)
					{
						// whitespace left out at both ends
						find("[^ \\r\\n\\t]", selRangeNoSpaces, SCFIND_REGEXP | SCFIND_POSIX, selRange.start, selRange.end);
						if (selRangeNoSpaces.length() != 0)
							selRange.setStart(selRangeNoSpaces.start);
						find("[^ \\r\\n\\t]", selRangeNoSpaces, SCFIND_REGEXP | SCFIND_POSIX, selRange.end, selRange.start);
						if (selRangeNoSpaces.length() != 0)
							selRange.setEnd(selRangeNoSpaces.end);
					}
					selRange.select();
				}
				else if (wantSelection)
					selectTags(currentTag, &match);
				else
					match.select();
			}
			else if (tagsOnly)
				selectTags(match); // a self-closing tag
			else
				match.select();
		}
		else if (!matchingTags.empty())
		{
			// a tag with no match
			currentTag = matchingTags.front().tag;
			if (wantSelection)
				currentTag.select();
			currentTag.mark(STYLE_BRACEBAD, ncHighlightTimeout);
			QApplication::beep();
		}
		(void)haveCurrent;
	}

	// ---- HtmlTag.cpp
	bool isStartOfEntity(int ch, bool isXml = false) { return ch == amp || (!isXml && ch == colon); }
	bool isEndOfEntity(int ch) { return ch == semi || ch == colon; }

	bool isWebDocument(int& lang)
	{
		const int webLangs[] = { L_HTML, L_XML, L_PHP, L_ASP, L_JSP };
		lang = documentLangType();
		if (std::find(std::begin(webLangs), std::end(webLangs), lang) != std::end(webLangs))
			return true;
		static const char* ftypes[] = { ".adoc", ".asciidoc", ".creole", ".markdown", ".md", ".mdoc", ".mdown",
			".mdtext", ".mdtxt", ".mdwn", ".mediawiki", ".mkd", ".mkdn", ".org", ".pod", ".rdoc", ".rst", ".textile", ".wiki" };
		const std::string path = nplx::host().currentPath();
		const size_t dot = path.find_last_of('.');
		const size_t slash = path.find_last_of('/');
		if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
			return false;
		const std::string docExt = path.substr(dot);
		return std::any_of(std::begin(ftypes), std::end(ftypes), [&](const char* e) { return sameText(docExt, e); });
	}

	void autoCompleteEntity(bool preferEmoji)
	{
		EntityList entities;
		getEntities(entities, preferEmoji);
		const int xpmId = preferEmoji ? HtmlTag::Entities::XPM::getGitHubID() : HtmlTag::Entities::XPM::getID();
		std::stringstream delimBuf;
		delimBuf << static_cast<char>(sci(SCI_AUTOCGETTYPESEPARATOR)) << xpmId << static_cast<char>(sci(SCI_AUTOCGETSEPARATOR));
		std::string acList = entities[acListKey];
		if (acList.find(delimBuf.str()) == std::string::npos)
		{
			acList = std::regex_replace(acList, std::regex(R"(\?\d+ )"), delimBuf.str());
			entityMap[documentLangType() == L_XML ? "XML" : (preferEmoji ? "Emoji" : "HTML 5")][acListKey] = acList;
		}
		const char* const* xpm = preferEmoji ? HtmlTag::Entities::XPM::getGitHubData() : HtmlTag::Entities::XPM::getData();
		sci(SCI_REGISTERIMAGE, static_cast<WPARAM>(xpmId), reinterpret_cast<LPARAM>(xpm));
		sci(SCI_AUTOCSHOW, 0, reinterpret_cast<LPARAM>(acList.c_str()));
	}

	bool autoCompleteMatchingTag(Sci_Position startPos, const char* tagName)
	{
		constexpr size_t maxTagLength = 72; // https://www.rfc-editor.org/rfc/rfc1866#section-3.2.3
		if (selectionMode() != smStreamMulti || !tagName || strlen(tagName) > maxTagLength)
			return false;
		Range tagEnd;
		find(R"([/>\s])", tagEnd, SCFIND_REGEXP, startPos, startPos + static_cast<Sci_Position>(maxTagLength) + 1);
		return tagEnd.length() != 0;
	}

	void findAndDecode(int keyCode, DecodeCmd cmd = dcAuto)
	{
		using Decoder = int (*)();
		const int ch = keyCode & 0xff;
		if (cmd == dcAuto && ((ch == 0x0D && sci(SCI_GETEOLMODE) == SC_EOL_CRLF) || !(options.liveEntityDecoding || options.liveUnicodeDecoding)
				|| !((ch >= 0x09 && ch <= 0x0D) || ch == 0x20)))
			return;
		Sci_Position caret = currentPosition(), charOffset = -1, anchor = 0, selStart = 0, nextCaretPos = 0;
		bool didReplace = false, skipEntities = false;
		auto replace = [](Decoder decoder, Sci_Position start, Sci_Position end) {
			select(start, end - start);
			return decoder() > 0;
		};
		auto charAt = [](Sci_Position p) { return static_cast<int>(sci(SCI_GETCHARAT, static_cast<WPARAM>(p))); };
		if (cmd == dcAuto)
			caret = sci(SCI_POSITIONBEFORE, static_cast<WPARAM>(currentPosition()));
		const Sci_Position startPos = caret - 1;
		for (anchor = startPos; anchor >= 0; anchor--)
		{
			int chCurrent = charAt(anchor);
			if (chCurrent >= 0 && chCurrent <= 0x20)
				break;
			if (options.liveEntityDecoding || cmd == dcEntity)
			{
				if (anchor == startPos)
					// no entity here, or the text is `:;`, `;:`, `;;` or `::`
					skipEntities = !isEndOfEntity(chCurrent) || isEndOfEntity(charAt(anchor - 1));
				else if (anchor < startPos && !skipEntities && isStartOfEntity(chCurrent))
				{
					didReplace = replace(decodeEntities, anchor, caret);
					if (!(ch == 0x0A || ch == 0x0D))
						++charOffset;
					break;
				}
			}
			if (!options.unicodePrefix.empty() && chCurrent == options.unicodePrefix[0] && (options.liveUnicodeDecoding || cmd == dcUnicode))
			{
				const Sci_Position lenPrefix = static_cast<Sci_Position>(options.unicodePrefix.size());
				const Sci_Position lenCodePt = 4 + lenPrefix;
				selStart = anchor;
				// back to the previous code point, in case of a surrogate pair
				chCurrent = charAt(anchor - lenCodePt);
				if (chCurrent == options.unicodePrefix[0])
				{
					select(anchor - lenCodePt, lenCodePt);
					const QString str = selectionText().mid(lenPrefix, 4);
					bool ok = str.size() == 4;
					const int chValue = str.toInt(&ok, 16);
					if (ok && chValue >= 0xD800 && chValue <= 0xDBFF)
						selStart -= lenCodePt;
				}
				didReplace = replace(decodeUnicode, selStart, caret);
				for (Sci_Position i = 1; i < lenPrefix; ++i) // the prefix's length
					++charOffset;
				break;
			}
		}
		if (didReplace)
		{
			if (ch == 0x0A || ch == 0x0D) // Enter
				currentPosition(nextLineStartPosition());
			else
			{
				nextCaretPos = sci(SCI_POSITIONAFTER, static_cast<WPARAM>(currentPosition()));
				if (nextCaretPos >= nextLineStartPosition())
				{
					// at the end of the line: stay there, ahead of the typed char
					if (cmd == dcAuto)
						currentPosition(caret);
					return;
				}
				if (cmd > dcAuto) // no typed char
					charOffset = -1;
				currentPosition(nextCaretPos + charOffset);
			}
		}
		else
		{
			if (cmd == dcAuto)
			{
				// after the typed char
				++caret;
				if (ch == 0x0A && sci(SCI_GETEOLMODE) == SC_EOL_CRLF)
					++caret;
			}
			clearSelection();
			currentPosition(caret);
		}
	}

	// ---- options
	void setUnicodeFormatOption(const std::string& userPrefix)
	{
		if (!userPrefix.empty())
		{
			std::string reStr = std::regex_replace(userPrefix, std::regex(R"([\.*+?^${}()[\]|])"), R"(\$&)");
			reStr = std::regex_replace(reStr, std::regex(R"(\\[[:alpha:]])"), R"(\\$&)");
			reStr += R"(((00[7-9A-F][0-9A-F])|[0-9A-F]{6}|[1-9A-F]?[0-9A-F]{4}))";
			options.unicodePrefix = userPrefix;
			options.unicodeRE = reStr;
		}
		else if (options.unicodePrefix.empty())
			setUnicodeFormatOption(defaultUnicodePrefix);
	}

	nplx::Settings& optionsIni()
	{
		static nplx::Settings s("HTMLTag/options.ini");
		return s;
	}

	void loadOptions()
	{
		nplx::Settings& s = optionsIni();
		s.load();
		options.liveEntityDecoding = s.getBool("AUTO_DECODE", "ENTITIES", false);
		options.liveUnicodeDecoding = s.getBool("AUTO_DECODE", "UNICODE_ESCAPE_CHARS", false);
		options.entityAutoCompletion = s.getBool("AUTO_COMPLETE", "ENTITIES", true);
		setUnicodeFormatOption(s.get("FORMAT", "UNICODE_ESCAPE_PREFIX", defaultUnicodePrefix));
	}

	void saveOptions()
	{
		if (configDir().isEmpty() || !QDir().mkpath(configDir()))
			return;
		nplx::Settings& s = optionsIni();
		s.setBool("AUTO_DECODE", "ENTITIES", options.liveEntityDecoding);
		s.setBool("AUTO_DECODE", "UNICODE_ESCAPE_CHARS", options.liveUnicodeDecoding);
		s.setBool("AUTO_COMPLETE", "ENTITIES", options.entityAutoCompletion);
		s.set("FORMAT", "UNICODE_ESCAPE_PREFIX", options.unicodePrefix);
		s.save();
	}

	// ---- the menu
	enum Menu
	{
		M_FIND, M_SELECT_TAGS, M_SELECT_TAG_CONTENTS, M_SELECT_CONTENTS, M_SEP1, M_ENCODE, M_ENCODE_BREAKS, M_DECODE, M_SEP2,
		M_ENCODE_JS, M_DECODE_JS, M_SEP3, M_LIVE_ENTITIES, M_LIVE_UNICODE, M_AC_ENTITIES, M_SEP4, M_ABOUT, nbFunc
	};
	FuncItem funcItem[nbFunc];
	ShortcutKey keys[] = {
		{ false, true, false, 'T' }, { false, true, false, VK_F2 }, { false, true, true, 'T' }, { true, true, false, 'T' },
		{ true, false, false, 'E' }, { true, true, false, 'E' }, { true, false, true, 'E' }, { false, true, false, 'J' },
		{ false, true, true, 'J' },
	};

	void toggleOption(bool& option, Menu item)
	{
		option = !option;
		nplx::host().setMenuCheck(funcItem[item], option);
		saveOptions();
	}

	void commandAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "HTML and XML tag jumping and selection, synchronized tag renaming, HTML entity, Unicode and emoji shortcode encoding and decoding.\nCopyright (c) 2024 Robert Di Pardo; original plugin (c) Martijn Coppoolse. Mozilla Public License 2.0.");
	}

	struct Init
	{
		Init()
		{
			const char* names[nbFunc] = { "&Find matching tag", "Select &matching tags", "&Select tag and contents",
				"Select tag &contents only", "", "&Encode entities", "Encode entities (incl. line &breaks)", "&Decode entities", "",
				"Encode &Unicode characters", "Dec&ode Unicode characters", "", "Automatically decode entities",
				"Automatically decode Unicode characters", "Auto-complete HTML entities", "", "&About..." };
			PFUNCPLUGINCMD actions[nbFunc] = {
				[] { findMatchingTag(); }, [] { findMatchingTag(soTags); }, [] { findMatchingTag(soTags | soContents); },
				[] { findMatchingTag(soContents); }, nullptr, [] { encodeEntities(); }, [] { encodeEntities(true); },
				[] {
					if (!hasSelection())
						findAndDecode(0, dcEntity);
					else
						decodeEntities();
				},
				nullptr, encodeUnicode,
				[] {
					if (!hasSelection())
						findAndDecode(0, dcUnicode);
					else
						decodeUnicode();
				},
				nullptr, [] { toggleOption(options.liveEntityDecoding, M_LIVE_ENTITIES); },
				[] { toggleOption(options.liveUnicodeDecoding, M_LIVE_UNICODE); },
				[] { toggleOption(options.entityAutoCompletion, M_AC_ENTITIES); }, nullptr, commandAbout };
			const Menu withKeys[] = { M_FIND, M_SELECT_TAGS, M_SELECT_TAG_CONTENTS, M_SELECT_CONTENTS, M_ENCODE, M_ENCODE_BREAKS, M_DECODE, M_ENCODE_JS, M_DECODE_JS };
			for (int i = 0; i < nbFunc; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
			}
			for (size_t k = 0; k < std::size(withKeys); ++k)
				funcItem[withKeys[k]]._pShKey = &keys[k];
			funcItem[M_AC_ENTITIES]._init2Check = true;
		}
	} init;

	bool isWebDoc = false, isXml = false;

	void notify(SCNotification* scn)
	{
		const nplx::Host& h = nplx::host();
		if (scn->nmhdr.hwndFrom == h.data()._nppHandle)
		{
			switch (scn->nmhdr.code)
			{
				case NPPN_READY:
					loadOptions();
					h.setMenuCheck(funcItem[M_AC_ENTITIES], options.entityAutoCompletion);
					h.setMenuCheck(funcItem[M_LIVE_UNICODE], options.liveUnicodeDecoding);
					h.setMenuCheck(funcItem[M_LIVE_ENTITIES], options.liveEntityDecoding);
					[[fallthrough]];
				case NPPN_BUFFERACTIVATED:
				case NPPN_LANGCHANGED:
				{
					int lang = L_TEXT;
					isWebDoc = isWebDocument(lang);
					isXml = lang == L_XML;
					break;
				}
				case NPPN_FILESAVED:
					if (QFileInfo(QString::fromStdString(h.pathOfBuffer(scn->nmhdr.idFrom))) == QFileInfo(entitiesConfigPath()))
						entityMap.clear();
					break;
				case NPPN_SHUTDOWN:
					saveOptions();
					break;
				default:
					break;
			}
			return;
		}
		static bool isAutoCompletionCandidate = false;
		static intptr_t acInsertMode = SC_MULTIAUTOC_ONCE;
		switch (scn->nmhdr.code)
		{
			case SCN_AUTOCSELECTION:
				acInsertMode = sci(SCI_AUTOCGETMULTI);
				if (isWebDoc && isAutoCompletionCandidate && autoCompleteMatchingTag(scn->position, scn->text))
					for (NppHandle v : { h.data()._scintillaMainHandle, h.data()._scintillaSecondHandle })
						h.sciOn(v, SCI_AUTOCSETMULTI, SC_MULTIAUTOC_EACH);
				break;
			case SCN_AUTOCCOMPLETED:
				for (NppHandle v : { h.data()._scintillaMainHandle, h.data()._scintillaSecondHandle })
					h.sciOn(v, SCI_AUTOCSETMULTI, static_cast<WPARAM>(acInsertMode));
				break;
			case SCN_AUTOCSELECTIONCHANGE:
				isAutoCompletionCandidate = scn->listType == 0;
				break;
			case SCN_USERLISTSELECTION:
				isAutoCompletionCandidate = false;
				break;
			case SCN_AUTOCCHARDELETED:
				if (options.entityAutoCompletion && isWebDoc)
				{
					const int ch = static_cast<int>(sci(SCI_GETCHARAT, static_cast<WPARAM>(currentPosition() - 1)));
					if (isStartOfEntity(ch, isXml))
						autoCompleteEntity(ch == colon);
				}
				break;
			case SCN_CHARADDED:
				if (scn->nmhdr.hwndFrom != h.currentView())
					break;
				if (scn->characterSource == SC_CHARACTERSOURCE_DIRECT_INPUT && !hasSelection())
					findAndDecode(scn->ch);
				if (options.entityAutoCompletion && isStartOfEntity(scn->ch, isXml) && isWebDoc)
					autoCompleteEntity(scn->ch == colon);
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("HTML Tag", funcItem, nbFunc, notify, message)
