/*
	This file is part of Speech Plugin for Notepad++
	Copyright (C)2008 Jim Xochellis <dxoch at users.sourceforge.net>

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public License
	as published by the Free Software Foundation; either version 2
	of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.
*/
// NPLX: ported to NotePadLX (Linux). The Windows speech API (SAPI ISpVoice) is Speech Dispatcher (libspeechd,
// loaded at run time, so the plugin loads without it and says what to install).

#include <dlfcn.h>

#include <string>

#include "NplxPluginKit.h"

namespace
{
	// libspeechd.h
	struct SPDConnection;
	enum { SPD_MODE_SINGLE = 0 };
	enum { SPD_TEXT = 3 };
	using spd_open_t = SPDConnection* (*)(const char*, const char*, const char*, int);
	using spd_say_t = int (*)(SPDConnection*, int, const char*);
	using spd_conn_t = int (*)(SPDConnection*);
	using spd_close_t = void (*)(SPDConnection*);

	struct Speechd
	{
		void* lib = nullptr;
		spd_open_t open = nullptr;
		spd_say_t say = nullptr;
		spd_conn_t cancel = nullptr;
		spd_conn_t pause = nullptr;
		spd_conn_t resume = nullptr;
		spd_close_t close = nullptr;
		SPDConnection* conn = nullptr;
		bool paused = false;

		bool connect()
		{
			if (conn)
				return true;
			if (!lib)
			{
				lib = ::dlopen("libspeechd.so.2", RTLD_NOW | RTLD_LOCAL);
				if (!lib)
					return false;
				open = reinterpret_cast<spd_open_t>(::dlsym(lib, "spd_open"));
				say = reinterpret_cast<spd_say_t>(::dlsym(lib, "spd_say"));
				cancel = reinterpret_cast<spd_conn_t>(::dlsym(lib, "spd_cancel"));
				pause = reinterpret_cast<spd_conn_t>(::dlsym(lib, "spd_pause"));
				resume = reinterpret_cast<spd_conn_t>(::dlsym(lib, "spd_resume"));
				close = reinterpret_cast<spd_close_t>(::dlsym(lib, "spd_close"));
				if (!open || !say || !cancel || !pause || !resume || !close)
				{
					::dlclose(lib);
					lib = nullptr;
					return false;
				}
			}
			conn = open("notepadlx", "speech-plugin", nullptr, SPD_MODE_SINGLE);
			return conn != nullptr;
		}

		~Speechd()
		{
			if (conn)
				close(conn);
			if (lib)
				::dlclose(lib);
		}
	} gVoice;

	FuncItem funcItem[6];

	void SpeekText(const std::string& txt)
	{
		if (txt.empty())
			return;
		if (!gVoice.connect())
		{
			nplx::messageBox("Speech", "Speech Dispatcher is not available.\n\n"
				"Install it (for example: sudo apt install speech-dispatcher) and try again.", true);
			return;
		}
		gVoice.cancel(gVoice.conn); // upstream: SPF_PURGEBEFORESPEAK
		gVoice.paused = false;
		gVoice.say(gVoice.conn, SPD_TEXT, txt.c_str());
	}

	void SpeakDocument()
	{
		SpeekText(nplx::host().text());
	}

	void SpeakSelection()
	{
		const std::string sel = nplx::host().selectedText();
		if (!sel.empty())
			SpeekText(sel);
		else
			nplx::messageBox("No selection", "Please select some text first");
	}

	void StopSpeech()
	{
		if (gVoice.conn)
		{
			gVoice.cancel(gVoice.conn);
			gVoice.paused = false;
		}
	}

	void PauseSpeech()
	{
		if (gVoice.conn && !gVoice.paused)
		{
			gVoice.pause(gVoice.conn);
			gVoice.paused = true;
		}
	}

	void ResumeSpeech()
	{
		if (gVoice.conn && gVoice.paused)
		{
			gVoice.resume(gVoice.conn);
			gVoice.paused = false;
		}
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Speak &Selection");
			funcItem[0]._pFunc = SpeakSelection;
			nplx::setItemName(funcItem[1], "Speak &Document");
			funcItem[1]._pFunc = SpeakDocument;
			// funcItem[2]: separator
			nplx::setItemName(funcItem[3], "S&top Speech");
			funcItem[3]._pFunc = StopSpeech;
			nplx::setItemName(funcItem[4], "&Pause Speech");
			funcItem[4]._pFunc = PauseSpeech;
			nplx::setItemName(funcItem[5], "&Resume Speech");
			funcItem[5]._pFunc = ResumeSpeech;
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_SHUTDOWN)
			StopSpeech();
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Speech", funcItem, 6, notify, message)
