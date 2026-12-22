//this file is part of NppCrossCheck (https://github.com/pablo-code14/NppCrossCheck), by Pablo Lopez
//Copyright (C)2022 Don HO <don.h@free.fr>
//
//This program is free software; you can redistribute it and/or
//modify it under the terms of the GNU General Public License
//as published by the Free Software Foundation; either
//version 2 of the License, or (at your option) any later version.
//
// NPLX: upstream PluginDefinition.cpp, ported to NotePadLX (Linux) on the plugin kit. The report uses the document's
// line ending (upstream: always CRLF). Its shortcut Alt+L is the Language menu's key in NotePadLX, so NotePadLX leaves
// it off (give CrossCheck a key in Settings > Shortcut Mapper).

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	std::string newLine = "\r\n";
	constexpr int nbFunc = 4;
	FuncItem funcItem[nbFunc];
	ShortcutKey altL = { false, true, false, 0x4C }; // VK_L

	struct Param
	{
		std::string commentTag;
		int showInfoMessages = 1;
		int omitDuplicateComments = 1;
	} param;
	std::string confPath;
	bool atLeastOneCommentTagFound = false;

	struct ItemStats
	{
		std::string displayItem;
		std::vector<std::string> comments;
		int appearancesInList1 = 0;
		int appearancesInList2 = 0;
	};

	std::string trimRight(std::string s)
	{
		while (!s.empty())
		{
			const char ch = s.back();
			if (ch == '\0' || ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t')
				s.pop_back();
			else
				break;
		}
		return s;
	}

	std::string trimLeft(std::string s)
	{
		while (!s.empty())
		{
			const char ch = s.front();
			if (ch == ' ' || ch == '\t')
				s.erase(s.begin());
			else
				break;
		}
		return s;
	}

	std::string toLowerCopy(const std::string& s)
	{
		std::string out = s;
		for (char& ch : out)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		return out;
	}

	bool lessIgnoreCase(const std::string& a, const std::string& b)
	{
		const size_t minSize = std::min(a.size(), b.size());
		for (size_t i = 0; i < minSize; ++i)
		{
			const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
			const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
			if (ca < cb)
				return true;
			if (ca > cb)
				return false;
		}
		return a.size() < b.size();
	}

	std::string commentsOf(const std::vector<std::string>& comments)
	{
		std::string commentStr;
		for (const std::string& comment : comments)
			commentStr += " " + comment;
		return commentStr;
	}

	std::string formatOneCountLine(int count, const std::string& item, const std::vector<std::string>& comments)
	{
		std::ostringstream oss;
		if (count == 1)
			oss << "  " << std::setw(1) << std::setfill('0') << count << "   " << item << commentsOf(comments);
		else
			oss << " " << std::setw(2) << std::setfill('0') << count << "   " << item << commentsOf(comments);
		return oss.str();
	}

	std::string formatTwoCountLine(int count1, int count2, const std::string& item, const std::vector<std::string>& comments)
	{
		std::ostringstream oss;
		if (count1 == 1)
			oss << "  " << std::setw(1) << std::setfill('0') << count1;
		else
			oss << " " << std::setw(2) << std::setfill('0') << count1;
		if (count2 == 1)
			oss << "   " << std::setw(1) << std::setfill('0') << count2;
		else
			oss << "  " << std::setw(2) << std::setfill('0') << count2;
		oss << "   " << item << commentsOf(comments);
		return oss.str();
	}

	std::string formatSectionHeaderCommon(size_t count)
	{
		std::ostringstream oss;
		oss << newLine << "=====================" << newLine << "     COMMON (" << count << ')' << newLine
			<< "=====================" << newLine << " L1  L2" << newLine << "---------";
		return oss.str();
	}

	std::string formatSectionHeaderSingle(const std::string& title, size_t count)
	{
		std::ostringstream oss;
		oss << newLine << "=====================" << newLine << title << " (" << count << ')' << newLine
			<< "=====================" << newLine << "  #" << newLine << "-----";
		return oss.str();
	}

	const char confContent[] =
		"; This section contains the configurable parameters.\n"
		"; If you modify directly this file, please restart your Notepad++ to take effect.\n"
		";\n"
		"; *            commentTag: Comment Identifier. Leave it empty to ignore comments.\n"
		"; *      showInfoMessages: Set to '1' to show info messages from the plugin. Set to '0' to hide them.\n"
		"; * omitDuplicateComments: Set to '1' to omit any duplicate comments. Set to '0' to include them.\n"
		";\n"
		"[config]\n"
		"commentTag=//\n"
		"showInfoMessages=1\n"
		"omitDuplicateComments=1\n"
		"\n";

	void loadConfFile()
	{
		nplx::Settings conf("NppCrossCheck");
		confPath = conf.path();
		if (!QFile::exists(QString::fromStdString(confPath)))
		{
			QDir().mkpath(QFileInfo(QString::fromStdString(confPath)).absolutePath());
			QFile f(QString::fromStdString(confPath));
			if (f.open(QIODevice::WriteOnly))
			{
				f.write(confContent);
				f.close();
			}
			conf.load();
		}
		param.commentTag = conf.get("config", "commentTag");
		param.showInfoMessages = conf.getInt("config", "showInfoMessages", 1);
		param.omitDuplicateComments = conf.getInt("config", "omitDuplicateComments", 1);
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "License: GPL");
	}

	void editConf()
	{
		if (!QFile::exists(QString::fromStdString(confPath)))
		{
			nplx::messageBox("Configuration file is absent", confPath + " is not present.\nPlease create this file manually.");
			return;
		}
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(confPath.c_str()));
	}

	void writeText(NppHandle sci, const std::string& text)
	{
		const std::string textWithNewLine = text + newLine;
		nplx::host().sciOn(sci, SCI_APPENDTEXT, textWithNewLine.size(), reinterpret_cast<LPARAM>(textWithNewLine.c_str()));
	}

	void writeLines(NppHandle sci, const std::vector<std::string>& lines)
	{
		for (const std::string& line : lines)
			writeText(sci, line);
	}

	std::vector<std::string> sortArray(const std::vector<std::string>& v)
	{
		std::vector<std::string> sorted = v;
		std::sort(sorted.begin(), sorted.end(), lessIgnoreCase);
		return sorted;
	}

	std::vector<std::string> readNonEmptyBlock(size_t& line_no, size_t lineCount)
	{
		const nplx::Host& h = nplx::host();
		std::vector<std::string> lines;
		while (line_no < lineCount)
		{
			if (!trimLeft(trimRight(h.lineText(static_cast<Sci_Position>(line_no)))).empty())
				break;
			++line_no;
		}
		while (line_no < lineCount)
		{
			const std::string line = trimLeft(trimRight(h.lineText(static_cast<Sci_Position>(line_no))));
			if (line.empty())
				break;
			lines.push_back(line);
			++line_no;
		}
		return lines;
	}

	void splitItemAndComment(const std::string& item, std::string& content, std::string& comment)
	{
		const size_t commentPos = param.commentTag.empty() ? std::string::npos : item.find(param.commentTag);
		if (commentPos != std::string::npos)
		{
			content = trimRight(item.substr(0, commentPos));
			comment = trimRight(item.substr(commentPos));
			atLeastOneCommentTagFound = true;
		}
		else
		{
			content = item;
			comment.clear();
		}
	}

	void addList(const std::vector<std::string>& list, std::unordered_map<std::string, ItemStats>& itemsTable,
		std::vector<std::string>& withoutComments, bool first)
	{
		for (const std::string& item : list)
		{
			std::string content, comment;
			splitItemAndComment(item, content, comment);
			ItemStats& stats = itemsTable[toLowerCopy(content)];
			if (stats.displayItem.empty())
				stats.displayItem = content;
			++(first ? stats.appearancesInList1 : stats.appearancesInList2);
			if (!comment.empty())
			{
				const bool commentExists = std::find(stats.comments.begin(), stats.comments.end(), comment) != stats.comments.end();
				if (!commentExists || param.omitDuplicateComments == 0)
					stats.comments.push_back(comment);
			}
			withoutComments.push_back(content);
		}
	}

	void compareLists()
	{
		const nplx::Host& h = nplx::host();
		NppHandle sci = h.currentView();
		switch (static_cast<int>(h.sciOn(sci, SCI_GETEOLMODE)))
		{
			case SC_EOL_CRLF: newLine = "\r\n"; break;
			case SC_EOL_CR: newLine = "\r"; break;
			default: newLine = "\n"; break;
		}
		const size_t lineCount = static_cast<size_t>(h.sciOn(sci, SCI_GETLINECOUNT));
		size_t line_no = 0;
		atLeastOneCommentTagFound = false;
		const std::vector<std::string> list1 = readNonEmptyBlock(line_no, lineCount);
		const std::vector<std::string> list2 = readNonEmptyBlock(line_no, lineCount);

		std::unordered_map<std::string, ItemStats> itemsTable;
		std::vector<std::string> list1_withoutComments, list2_withoutComments;
		addList(list1, itemsTable, list1_withoutComments, true);
		addList(list2, itemsTable, list2_withoutComments, false);

		// the order: list 1 sorted, then what only list 2 has, sorted
		std::vector<std::string> orderedKeys;
		std::unordered_set<std::string> seenKeys;
		for (const auto* sorted : { &list1_withoutComments, &list2_withoutComments })
			for (const std::string& item : sortArray(*sorted))
			{
				const std::string key = toLowerCopy(item);
				if (seenKeys.insert(key).second)
					orderedKeys.push_back(key);
			}

		std::vector<std::string> list1Only, list2Only, listCommon;
		for (const std::string& key : orderedKeys)
		{
			const ItemStats& stats = itemsTable.at(key);
			if (stats.appearancesInList1 > 0 && stats.appearancesInList2 == 0)
				list1Only.push_back(formatOneCountLine(stats.appearancesInList1, stats.displayItem, stats.comments));
			if (stats.appearancesInList2 > 0 && stats.appearancesInList1 == 0)
				list2Only.push_back(formatOneCountLine(stats.appearancesInList2, stats.displayItem, stats.comments));
			if (stats.appearancesInList1 > 0 && stats.appearancesInList2 > 0)
				listCommon.push_back(formatTwoCountLine(stats.appearancesInList1, stats.appearancesInList2, stats.displayItem, stats.comments));
		}

		h.sciOn(sci, SCI_BEGINUNDOACTION);
		writeText(sci, newLine); // Empty line
		if (atLeastOneCommentTagFound && param.showInfoMessages != 0)
		{
			const std::string rule = "-------------------------------------------------------------------------------------------------------";
			writeText(sci, rule + newLine + "[Info]: Content after \"" + param.commentTag + "\""
				+ " is treated as a comment and is not included in the cross-check validations." + newLine
				+ "        Go to [Plugins > NppCrossCheck > Edit Configuration File] to configure this functionality." + newLine + rule);
		}
		writeText(sci, formatSectionHeaderCommon(listCommon.size()));
		writeLines(sci, listCommon);
		writeText(sci, formatSectionHeaderSingle("   LIST 1 ONLY", list1Only.size()));
		writeLines(sci, list1Only);
		writeText(sci, formatSectionHeaderSingle("   LIST 2 ONLY", list2Only.size()));
		writeLines(sci, list2Only);
		writeText(sci, ""); // Extra empty line at the end
		h.sciOn(sci, SCI_SETSEL, static_cast<WPARAM>(-1), -1);
		h.sciOn(sci, SCI_ENDUNDOACTION);
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "CrossCheck");
			funcItem[0]._pFunc = compareLists;
			funcItem[0]._pShKey = &altL;
			// 1: separator
			nplx::setItemName(funcItem[2], "Edit Configuration File");
			funcItem[2]._pFunc = editConf;
			nplx::setItemName(funcItem[3], "About");
			funcItem[3]._pFunc = about;
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_READY)
			loadConfFile();
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppCrossCheck", funcItem, nbFunc, notify, message)
