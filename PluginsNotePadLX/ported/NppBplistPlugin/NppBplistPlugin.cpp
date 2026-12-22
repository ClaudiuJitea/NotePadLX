// Notepad++ bplist plugin (https://github.com/azerg/NppBplistPlugin), Copyright (c) 2015, azerg. All rights reserved.
// BSD 3-clause license (LICENSE).
//
// NPLX: ported to NotePadLX (Linux) on the plugin kit. libplist is loaded at run time (dlopen libplist-2.0.so.4,
// as packaged by the distributions), so the plugin builds without its headers and says so if it is missing. A bplist
// is read from the file itself (byte for byte) rather than from the editor.

#include <QFile>

#include <dlfcn.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	using CharVt = std::vector<char>;
	const char g_szHeader[]{ 'b', 'p', 'l', 'i', 's', 't', '0', '0' };

	// ---- libplist, at run time
	using plist_t = void*;
	struct LibPlist
	{
		void* lib = nullptr;
		int (*from_bin)(const char*, uint32_t, plist_t*) = nullptr;
		int (*to_xml)(plist_t, char**, uint32_t*) = nullptr;
		int (*from_xml)(const char*, uint32_t, plist_t*) = nullptr;
		int (*to_bin)(plist_t, char**, uint32_t*) = nullptr;
		void (*free_plist)(plist_t) = nullptr;
		void (*mem_free)(void*) = nullptr;

		bool load()
		{
			if (lib)
				return true;
			for (const char* name : { "libplist-2.0.so.4", "libplist-2.0.so.3", "libplist-2.0.so", "libplist.so.3" })
				if ((lib = ::dlopen(name, RTLD_NOW | RTLD_LOCAL)) != nullptr)
					break;
			if (!lib)
				return false;
			from_bin = reinterpret_cast<decltype(from_bin)>(::dlsym(lib, "plist_from_bin"));
			to_xml = reinterpret_cast<decltype(to_xml)>(::dlsym(lib, "plist_to_xml"));
			from_xml = reinterpret_cast<decltype(from_xml)>(::dlsym(lib, "plist_from_xml"));
			to_bin = reinterpret_cast<decltype(to_bin)>(::dlsym(lib, "plist_to_bin"));
			free_plist = reinterpret_cast<decltype(free_plist)>(::dlsym(lib, "plist_free"));
			mem_free = reinterpret_cast<decltype(mem_free)>(::dlsym(lib, "plist_mem_free")); // libplist 2.3 and later
			if (!from_bin || !to_xml || !from_xml || !to_bin || !free_plist)
			{
				::dlclose(lib);
				lib = nullptr;
				return false;
			}
			return true;
		}
		void freeMem(void* p) const { mem_free ? mem_free(p) : std::free(p); }
	} libplist;

	struct GuardedPlist
	{
		plist_t p = nullptr;
		~GuardedPlist()
		{
			if (p)
				libplist.free_plist(p);
		}
	};

	enum class ContentType { raw, xml, corrupted };

	// upstream PlistEntry
	class PlistEntry
	{
	public:
		const CharVt& GetXML(const CharVt& bplistBuff)
		{
			GuardedPlist plist;
			libplist.from_bin(bplistBuff.data(), static_cast<uint32_t>(bplistBuff.size()), &plist.p);
			char* pXML = nullptr;
			uint32_t cbXML = 0;
			if (plist.p)
				libplist.to_xml(plist.p, &pXML, &cbXML);
			if (pXML)
			{
				if (cbXML > 0)
					_xmlBuff.assign(pXML, pXML + cbXML);
				libplist.freeMem(pXML);
			}
			if (_xmlBuff.empty())
			{
				_contentType = ContentType::corrupted;
				throw std::runtime_error("error converting bplist to xml");
			}
			_rawFileBuff = bplistBuff;
			_contentType = ContentType::xml;
			return _xmlBuff;
		}

		const CharVt& GetBinPlist(const CharVt& xmlBuff)
		{
			GuardedPlist plist;
			libplist.from_xml(xmlBuff.data(), static_cast<uint32_t>(xmlBuff.size()), &plist.p);
			char* pBin = nullptr;
			uint32_t cbBin = 0;
			if (plist.p)
				libplist.to_bin(plist.p, &pBin, &cbBin);
			CharVt bin;
			if (pBin)
			{
				if (cbBin > 0)
					bin.assign(pBin, pBin + cbBin);
				libplist.freeMem(pBin);
			}
			if (bin.empty())
			{
				_contentType = ContentType::corrupted;
				throw std::runtime_error("error converting xml to bplist - bplist will be restored.");
			}
			_rawFileBuff = std::move(bin);
			_contentType = ContentType::raw;
			return _rawFileBuff;
		}

		const CharVt& GetBinPlist() const { return _rawFileBuff; } // the last good one
		ContentType GetContentType() const { return _contentType; }

	private:
		CharVt _xmlBuff;
		CharVt _rawFileBuff;
		ContentType _contentType = ContentType::raw;
	};

	std::map<UINT_PTR, std::unique_ptr<PlistEntry>> g_loadedBplists; // by buffer id
	FuncItem funcItem[3];
	bool g_warnedMissing = false;

	CharVt readEditor()
	{
		const nplx::Host& h = nplx::host();
		const Sci_Position len = h.sci(SCI_GETLENGTH);
		CharVt buf(static_cast<size_t>(len) + 1);
		h.sci(SCI_GETTEXT, buf.size(), reinterpret_cast<LPARAM>(buf.data()));
		buf.resize(static_cast<size_t>(len));
		return buf;
	}

	void insertIntoEditor(const CharVt& data)
	{
		const nplx::Host& h = nplx::host();
		h.sci(SCI_CLEARALL);
		h.sci(SCI_ADDTEXT, data.size(), reinterpret_cast<LPARAM>(data.data()));
	}

	void markUnmodified() { nplx::host().sci(SCI_SETSAVEPOINT); }

	bool editorStartsWithHeader()
	{
		const nplx::Host& h = nplx::host();
		if (h.sci(SCI_GETLENGTH) <= static_cast<LRESULT>(sizeof(g_szHeader)))
			return false;
		return h.textRange(0, sizeof(g_szHeader)) == std::string(g_szHeader, sizeof(g_szHeader));
	}

	// the bytes of the file: the editor may hold the binary in another form
	CharVt readFileBytes()
	{
		QFile f(QString::fromStdString(nplx::host().currentPath()));
		if (!f.open(QIODevice::ReadOnly))
			return readEditor();
		const QByteArray bytes = f.readAll();
		return CharVt(bytes.begin(), bytes.end());
	}

	bool haveLibplist()
	{
		if (libplist.load())
			return true;
		if (!g_warnedMissing)
		{
			g_warnedMissing = true;
			nplx::messageBox("Notepad++ bplist plugin",
				"This file is a binary plist, and libplist is needed to show it as XML.\n"
				"Install it with your package manager (libplist-2.0-4, libplist3 or libplist), then open the file again.", true);
		}
		return false;
	}

	void OnBufferActivated(UINT_PTR bufferId)
	{
		if (g_loadedBplists.count(bufferId) || !editorStartsWithHeader())
			return;
		if (!haveLibplist())
			return;
		auto entry = std::make_unique<PlistEntry>();
		const CharVt& xml = entry->GetXML(readFileBytes());
		insertIntoEditor(xml);
		g_loadedBplists.emplace(bufferId, std::move(entry));
		markUnmodified();
	}

	// Move bplist back to the editor in order to save it. If, after the user's changes, the xml cannot be converted
	// to bplist, the original bplist is saved and the user is told.
	void OnFileBeforeSave(UINT_PTR bufferId)
	{
		auto it = g_loadedBplists.find(bufferId);
		if (it == g_loadedBplists.end())
			return;
		try
		{
			insertIntoEditor(it->second->GetBinPlist(readEditor()));
		}
		catch (std::runtime_error&)
		{
			insertIntoEditor(it->second->GetBinPlist());
			markUnmodified();
			throw;
		}
	}

	// Raw bplist data was saved: the friendly xml goes back to the editor
	void OnFileSaved(UINT_PTR bufferId)
	{
		auto it = g_loadedBplists.find(bufferId);
		if (it == g_loadedBplists.end() || !editorStartsWithHeader())
			return;
		insertIntoEditor(it->second->GetXML(it->second->GetBinPlist()));
		markUnmodified();
	}

	void IsItABplistFileHandler()
	{
		const UINT_PTR bufferId = static_cast<UINT_PTR>(nplx::host().npp(NPPM_GETCURRENTBUFFERID));
		nplx::messageBox("Notepad++ plist plugin", g_loadedBplists.count(bufferId) ? "Bplist file!" : "NOT a Bplist file!");
	}

	void helloDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Just open a bplist file and use it as an ordinary text file. Uses libplist.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Is currently opened file a bplist file?");
			funcItem[0]._pFunc = IsItABplistFileHandler;
			nplx::setItemName(funcItem[2], "About");
			funcItem[2]._pFunc = helloDlg;
		}
	} init;

	void notify(SCNotification* n)
	{
		const UINT_PTR bufferId = n->nmhdr.idFrom;
		try
		{
			switch (n->nmhdr.code)
			{
				case NPPN_BUFFERACTIVATED: OnBufferActivated(bufferId); break;
				case NPPN_FILEBEFORESAVE: OnFileBeforeSave(bufferId); break;
				case NPPN_FILESAVED: OnFileSaved(bufferId); break;
				case NPPN_FILECLOSED: g_loadedBplists.erase(bufferId); break;
				default: break;
			}
		}
		catch (std::bad_alloc& err)
		{
			nplx::messageBox("Notepad++ bplist bad allocation", err.what(), true);
		}
		catch (std::runtime_error& err)
		{
			nplx::messageBox("Notepad++ bplist plugin error", err.what(), true);
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Notepad++ bplist plugin", funcItem, 3, notify, message)
