/*
*  Chocobo1/nppAutoDetectIndent, ported to NotePadLX (Linux)
*
*   Copyright 2017-2022 by Mike Tzou (Chocobo1)
*     https://github.com/Chocobo1/nppAutoDetectIndent
*
*   Licensed under GNU General Public License 3 or later.
*
*  NPLX: one file in place of dllmain.cpp / nppAutoDetectIndent.cpp / settings.cpp. The detection is upstream's;
*  the Win32 shell became the NotePadLX ABI: UTF-8 names, the NPPM_*_UTF8 path messages, ::PostMessage became
*  nplx::post (the settings apply after NotePadLX has applied the language's own tab settings), ShellExecute became
*  nplx::openUrl. The "Disable plugin" state is kept in AutoDetectIndent.ini (upstream forgets it on exit).
*/

#include <algorithm>
#include <array>
#include <string>
#include <unordered_map>

#include "NplxPluginKit.h"

#define PLUGIN_VERSION "2.3"

namespace
{
	const int MAX_INDENTS = (80 * 2 / 3) + 1;  // 2/3 of 80-width screen
	const int MAX_LINES = 5000;

	struct IndentInfo
	{
		enum class IndentType { Space, Tab, Invalid };
		IndentType type = IndentType::Invalid;
		int num = 0;  // number of indention per line
	};

	struct NppSettings
	{
		bool tabIndents = false;
		bool useTabs = false;
		bool backspaceIndents = false;
		int indents = 0;
	};

	using IndentCache = std::unordered_map<std::string, IndentInfo>;  // <full file path, IndentInfo>

	IndentCache indentCache;
	std::unordered_map<UINT_PTR, std::string> fileRenameMap;
	NppSettings nppOriginalSettings;
	bool disablePlugin = false;

	bool isCommentContinuation(const LangType langId, const char c)
	{
		switch (langId)
		{
			case L_PHP:
			case L_C:
			case L_CPP:
			case L_CS:
			case L_OBJC:
			case L_JAVA:
			case L_JAVASCRIPT:
				return (c == '*');
			default:
				return false;
		}
	}

	char findFirstCharAfterIndention(const std::string& str)
	{
		const auto iter = std::find_if(str.begin(), str.end(), [](const char c) { return (c != '\t') && (c != ' '); });
		return (iter != str.end()) ? *iter : -1;
	}

	struct IndentionStats
	{
		int tabCount = 0;
		int spaceTotal = 0;
		std::array<int, MAX_INDENTS + 1> spaceCount {};
	};

	IndentionStats parseDocument()
	{
		const nplx::Host& h = nplx::host();
		IndentionStats result;

		LangType langId = L_EXTERNAL;
		h.npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&langId));

		const int maxLines = std::min(static_cast<int>(h.sci(SCI_GETLINECOUNT)), MAX_LINES);
		for (int i = 0; i < maxLines; ++i)
		{
			const int indentWidth = static_cast<int>(h.sci(SCI_GETLINEINDENTATION, i));
			if (indentWidth > MAX_INDENTS)  // over MAX_INDENTS, this line must be for alignment, skip it
				continue;

			const Sci_Position pos = h.sci(SCI_POSITIONFROMLINE, i);
			const Sci_Position lineEnd = h.sci(SCI_GETLINEENDPOSITION, i);

			// avoid interference from comment documentation blocks, such as:
			// /*
			//  *
			// */
			const std::string head = h.textRange(pos, std::min<Sci_Position>(pos + indentWidth + 1, lineEnd));
			if (head.empty())
				continue;

			const char headChar = head[0];
			if (isCommentContinuation(langId, findFirstCharAfterIndention(head)))
				continue;

			if (headChar == '\t')
				++result.tabCount;
			if (headChar == ' ')
			{
				++result.spaceTotal;
				++result.spaceCount[indentWidth];
			}
		}
		return result;
	}

	IndentInfo detectIndentInfo()
	{
		const IndentionStats result = parseDocument();
		IndentInfo info;

		// decide `type`
		if ((result.tabCount == 0) && (result.spaceTotal == 0))
			info.type = IndentInfo::IndentType::Invalid;
		else if (result.spaceTotal > (result.tabCount * 4))
			info.type = IndentInfo::IndentType::Space;
		else if (result.tabCount > (result.spaceTotal * 4))
			info.type = IndentInfo::IndentType::Tab;

		// decide `num`
		if (info.type == IndentInfo::IndentType::Space)
		{
			decltype(IndentionStats::spaceCount) tempCount {};
			for (int i = 2; i < static_cast<int>(result.spaceCount.size()); ++i)
			{
				for (int k = 2; k <= i; ++k)
				{
					if ((i % k) == 0)
						tempCount[k] += result.spaceCount[i];
				}
			}

			int which = 0;
			int weight = 0;
			for (int i = (static_cast<int>(tempCount.size()) - 1); i >= 0; --i)  // give big indents higher chance
			{
				if (tempCount[i] > (weight * 3 / 2))
				{
					weight = tempCount[i];
					which = i;
				}
			}
			info.num = which;
		}
		return info;
	}

	void applyIndentInfo(const IndentInfo& info)
	{
		if (info.type == IndentInfo::IndentType::Invalid)
			return;
		nplx::post([info]() {
			const nplx::Host& h = nplx::host();
			h.sci(SCI_SETTABINDENTS, true);
			h.sci(SCI_SETUSETABS, info.type == IndentInfo::IndentType::Tab);
			h.sci(SCI_SETBACKSPACEUNINDENTS, true);
			if (info.type == IndentInfo::IndentType::Space)
				h.sci(SCI_SETINDENT, static_cast<WPARAM>(info.num));
		});
	}

	NppSettings detectNppSettings()
	{
		const nplx::Host& h = nplx::host();
		return { h.sci(SCI_GETTABINDENTS) != 0, h.sci(SCI_GETUSETABS) != 0, h.sci(SCI_GETBACKSPACEUNINDENTS) != 0,
			static_cast<int>(h.sci(SCI_GETINDENT)) };
	}

	void applyNppSettings(const NppSettings& s)
	{
		nplx::post([s]() {
			const nplx::Host& h = nplx::host();
			h.sci(SCI_SETTABINDENTS, s.tabIndents);
			h.sci(SCI_SETUSETABS, s.useTabs);
			h.sci(SCI_SETBACKSPACEUNINDENTS, s.backspaceIndents);
			h.sci(SCI_SETINDENT, static_cast<WPARAM>(s.indents));
		});
	}

	void detectAndApplyCurrent()
	{
		const std::string path = nplx::host().currentPath();
		const auto iter = indentCache.find(path);
		const IndentInfo info = (iter != indentCache.end()) ? iter->second : detectIndentInfo();
		indentCache[path] = info;
		applyIndentInfo(info);
	}

	void selectDisablePlugin();
	void doNothing() {}
	void gotoWebsite() { nplx::openUrl("https://github.com/Chocobo1/nppAutoDetectIndent"); }

	FuncItem funcItems[4];

	void selectDisablePlugin()
	{
		disablePlugin = !disablePlugin;
		nplx::host().setMenuCheck(funcItems[0], disablePlugin);
		nplx::Settings s("AutoDetectIndent");
		s.setBool("General", "DisablePlugin", disablePlugin);
		s.save();

		if (disablePlugin)
		{
			indentCache.clear();
			applyNppSettings(nppOriginalSettings);
		}
		else
		{
			indentCache.erase(nplx::host().currentPath());
			detectAndApplyCurrent();
		}
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItems[0], "Disable plugin");
			funcItems[0]._pFunc = selectDisablePlugin;
			// funcItems[1]: a separator (empty name, no function)
			nplx::setItemName(funcItems[2], "Version: " PLUGIN_VERSION);
			funcItems[2]._pFunc = doNothing;
			nplx::setItemName(funcItems[3], "Goto website...");
			funcItems[3]._pFunc = gotoWebsite;
		}
	} init;

	void notify(SCNotification* notifyCode)
	{
		switch (notifyCode->nmhdr.code)
		{
			case NPPN_READY:
			{
				nppOriginalSettings = detectNppSettings();
				disablePlugin = nplx::Settings("AutoDetectIndent").getBool("General", "DisablePlugin", false);
				nplx::host().setMenuCheck(funcItems[0], disablePlugin);
				if (!disablePlugin)
					detectAndApplyCurrent();
				break;
			}

			case NPPN_FILEBEFORECLOSE:
				indentCache.erase(nplx::host().pathOfBuffer(notifyCode->nmhdr.idFrom));
				break;

			case NPPN_FILEBEFORESAVE:
				fileRenameMap[notifyCode->nmhdr.idFrom] = nplx::host().pathOfBuffer(notifyCode->nmhdr.idFrom);
				break;

			case NPPN_FILESAVED:
			{
				const UINT_PTR bufferId = notifyCode->nmhdr.idFrom;
				const std::string oldPath = fileRenameMap[bufferId];
				fileRenameMap.erase(bufferId);
				const std::string newPath = nplx::host().pathOfBuffer(bufferId);
				if (newPath != oldPath && indentCache.count(oldPath))
				{
					indentCache[newPath] = indentCache[oldPath];
					indentCache.erase(oldPath);
				}
				break;
			}

			case NPPN_BUFFERACTIVATED:
			{
				if (!disablePlugin)
					detectAndApplyCurrent();
				break;
			}

			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM)
	{
		return TRUE;
	}
}

NPLX_PLUGIN_ENTRY_POINTS("Auto Detect Indention", funcItems, 4, notify, message)
