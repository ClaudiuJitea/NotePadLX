//this file is part of Npp Chinese Converter (https://github.com/lkk9898969/Npp_ChineseConverter)
//Copyright (C)2022 Don HO <don.h@free.fr>
//Copyright (C)2026 lkk9898969 <lkk9898969@gmail.com>
//
//This program is free software; you can redistribute it and/or
//modify it under the terms of the GNU General Public License
//as published by the Free Software Foundation; either
//version 3 of the License, or (at your option) any later version.
//
// NPLX: ported to NotePadLX (Linux). Upstream builds OpenCC into the plugin and unpacks its dictionaries; on Linux
// OpenCC is a system package, loaded at run time (libopencc.so) with its own dictionaries (/usr/share/opencc). A
// configuration in <plugins config>/ChineseConverter/ (for example s2t.json) is used in place of the system one.

#include <QDir>
#include <QFile>

#include <dlfcn.h>

#include <cstddef>
#include <map>
#include <stdexcept>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	typedef enum TRANSLATE_MODE
	{
		SC2TC = 1, // 簡體到繁體
		SC2TW,     // 簡體到台灣正體
		SC2HK,     // 簡體到香港繁體
		S2TWP,     // 簡體到台灣正體(含用詞)
		TC2SC,     // 繁體到簡體
		TC2TW,     // 繁體到台灣正體
		TC2HK,     // 繁體到香港繁體
		TW2SC,     // 台灣正體到簡體
		TW2TC,     // 台灣正體到繁體
		TW2SP,     // 台灣正體到簡體(含用詞)
		HK2SC,     // 香港繁體到簡體
		HK2TC,     // 香港繁體到繁體
	} TRANSLATE_MODE;

	const char* const TRANSLATE_MODE_NAME[] = { "", "s2t", "s2tw", "s2hk", "s2twp", "t2s", "t2tw", "t2hk", "tw2s",
		"tw2t", "tw2sp", "hk2s", "hk2t" };

	constexpr int nbFunc = 6;
	FuncItem funcItem[nbFunc];

	// ---- OpenCC (its C API), at run time
	using opencc_t = void*;
	struct LibOpenCC
	{
		void* lib = nullptr;
		opencc_t (*open)(const char*) = nullptr;
		int (*close)(opencc_t) = nullptr;
		char* (*convert_utf8)(opencc_t, const char*, size_t) = nullptr;
		void (*convert_utf8_free)(char*) = nullptr;
		const char* (*error)() = nullptr;

		bool load()
		{
			if (lib)
				return true;
			for (const char* name : { "libopencc.so.1.1", "libopencc.so.1.2", "libopencc.so.2", "libopencc.so.1", "libopencc.so" })
				if ((lib = ::dlopen(name, RTLD_NOW | RTLD_LOCAL)) != nullptr)
					break;
			if (!lib)
				return false;
			open = reinterpret_cast<decltype(open)>(::dlsym(lib, "opencc_open"));
			close = reinterpret_cast<decltype(close)>(::dlsym(lib, "opencc_close"));
			convert_utf8 = reinterpret_cast<decltype(convert_utf8)>(::dlsym(lib, "opencc_convert_utf8"));
			convert_utf8_free = reinterpret_cast<decltype(convert_utf8_free)>(::dlsym(lib, "opencc_convert_utf8_free"));
			error = reinterpret_cast<decltype(error)>(::dlsym(lib, "opencc_error"));
			if (!open || !close || !convert_utf8 || !convert_utf8_free)
			{
				::dlclose(lib);
				lib = nullptr;
				return false;
			}
			return true;
		}
	} opencc;

	std::map<int, opencc_t> converters; // by TRANSLATE_MODE

	std::string userConfigDir()
	{
		std::string dir = nplx::host().pluginsConfigDir();
		return dir.empty() ? std::string() : dir + "/ChineseConverter";
	}

	opencc_t converter(TRANSLATE_MODE mode)
	{
		auto it = converters.find(mode);
		if (it != converters.end())
			return it->second;
		const std::string file = std::string(TRANSLATE_MODE_NAME[mode]) + ".json";
		std::string candidates[] = { userConfigDir() + "/" + file, "/usr/share/opencc/" + file, "/usr/local/share/opencc/" + file, file };
		for (const std::string& c : candidates)
		{
			if (c.find('/') != std::string::npos && !QFile::exists(QString::fromStdString(c)))
				continue;
			opencc_t od = opencc.open(c.c_str());
			if (od != reinterpret_cast<opencc_t>(-1) && od != nullptr)
			{
				converters[mode] = od;
				return od;
			}
		}
		throw std::runtime_error("OpenCC cannot open " + file + (opencc.error ? std::string(": ") + opencc.error() : std::string()));
	}

	void closeConverters()
	{
		for (auto& [mode, od] : converters)
			opencc.close(od);
		converters.clear();
	}

	std::string convert(opencc_t od, const std::string& text)
	{
		char* out = opencc.convert_utf8(od, text.data(), text.size());
		if (!out)
			throw std::runtime_error(opencc.error ? opencc.error() : "OpenCC conversion failed");
		std::string result(out);
		opencc.convert_utf8_free(out);
		return result;
	}

	void translateAll(NppHandle sci, TRANSLATE_MODE translate_mode)
	{
		const nplx::Host& h = nplx::host();
		const opencc_t od = converter(translate_mode);
		const int64_t numSelections = h.sciOn(sci, SCI_GETSELECTIONS);
		h.sciOn(sci, SCI_BEGINUNDOACTION);
		for (int64_t i = numSelections - 1; i >= 0; --i)
		{
			// 起點與終點一致代表沒選字，跳過
			const Sci_Position startPos = h.sciOn(sci, SCI_GETSELECTIONNSTART, static_cast<WPARAM>(i));
			const Sci_Position endPos = h.sciOn(sci, SCI_GETSELECTIONNEND, static_cast<WPARAM>(i));
			if (startPos == endPos)
				continue;
			std::string selectedText(static_cast<size_t>(endPos - startPos) + 1, '\0');
			Sci_TextRangeFull trf{ { startPos, endPos }, selectedText.data() };
			h.sciOn(sci, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&trf));
			selectedText.resize(static_cast<size_t>(endPos - startPos));
			// 翻譯後替換掉原本的文字
			const std::string convertedText = convert(od, selectedText);
			h.sciOn(sci, SCI_SETTARGETRANGE, static_cast<WPARAM>(startPos), endPos);
			h.sciOn(sci, SCI_REPLACETARGET, convertedText.length(), reinterpret_cast<LPARAM>(convertedText.c_str()));
		}
		h.sciOn(sci, SCI_ENDUNDOACTION);
	}

	void translate(TRANSLATE_MODE translate_mode)
	{
		if (!opencc.load())
		{
			nplx::messageBox("Chinese Converter",
				"OpenCC is needed for the conversion. Install it with your package manager (opencc, or libopencc1.1 and "
				"opencc-data / libopencc-data), then try again.", true);
			return;
		}
		try
		{
			translateAll(nplx::host().currentView(), translate_mode);
		}
		catch (const std::exception& e)
		{
			nplx::messageBox("Error", e.what(), true);
		}
	}

	void reloadConfigs()
	{
		closeConverters();
		nplx::messageBox("成功", "重新載入成功。");
	}

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD fn) {
				nplx::setItemName(funcItem[i], name);
				funcItem[i]._pFunc = fn;
			};
			set(0, "簡體到繁體", []() { translate(SC2TC); });
			set(1, "簡體到繁體 (含用詞)", []() { translate(S2TWP); });
			set(2, "繁體到簡體", []() { translate(TC2SC); });
			set(3, "繁體到簡體 (含用詞)", []() { translate(TW2SP); });
			// nbFunc - 2: separator
			set(nbFunc - 1, "重新載入翻譯設定", reloadConfigs);
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_READY && !userConfigDir().empty())
			QDir().mkpath(QString::fromStdString(userConfigDir())); // where a configuration of one's own goes
		else if (n->nmhdr.code == NPPN_SHUTDOWN && opencc.lib)
			closeConverters();
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Chinese Converter", funcItem, nbFunc, notify, message)
