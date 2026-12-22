// TidyText (Notepad++ plugin). GPL-2.0 (LICENSE).
//
// NPLX: upstream PluginDefinition.cpp, SendToAI.cpp and ContextMenu.cpp, ported to NotePadLX (Linux) on the plugin
// kit; the character scan and its replacement table (upstream/NonPrintingChars.cpp) are upstream's, unchanged.
// "Add TidyText to Right-Click Menu" writes the entries into NotePadLX's contextMenu.xml (in its settings folder).

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QMessageBox>
#include <QUrl>

#include <string>
#include <vector>

#include "NonPrintingChars.h"
#include "NplxPluginKit.h"
#include "TidyTextCompat.h"

NppData nppData; // for the upstream sources

LRESULT SendMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (hwnd == nplx::host().data()._nppHandle)
		return nplx::host().npp(msg, wParam, lParam);
	return nplx::host().sciOn(hwnd, msg, wParam, lParam);
}

int MessageBox(HWND, const wchar_t* text, const wchar_t* caption, unsigned int type)
{
	nplx::messageBox(nplx::narrow(caption), nplx::narrow(text), (type & MB_ICONWARNING) == MB_ICONWARNING);
	return 1; // IDOK
}

void tidySetStatus(const wchar_t* text)
{
	nplx::host().setStatus(nplx::narrow(text));
}

namespace
{
	constexpr int nbFunc = 11;
	FuncItem funcItem[nbFunc];
	ShortcutKey skNext = { false, true, false, VK_F7 };
	ShortcutKey skPrev = { false, true, true, VK_F7 };

	// ---- upstream SendToAI.cpp
	const size_t kMaxUrlChars = 2000;

	void sendSelection(const char* baseUrl, const char* promptUrlPrefix)
	{
		const std::string selection = nplx::host().selectedText();
		if (selection.empty())
		{
			nplx::messageBox("TidyText", "No text selected.");
			return;
		}
		QApplication::clipboard()->setText(QString::fromStdString(selection));
		if (promptUrlPrefix)
		{
			const QByteArray url = QByteArray(promptUrlPrefix) + QUrl::toPercentEncoding(QString::fromStdString(selection));
			if (static_cast<size_t>(url.size()) <= kMaxUrlChars)
			{
				nplx::openUrl(url.toStdString());
				tidySetStatus(L"TidyText: opened the chat with your text (also copied to the clipboard)");
				return;
			}
			nplx::openUrl(baseUrl);
			tidySetStatus(L"TidyText: selection too long to put in the link - it is on the clipboard, press Ctrl+V in the chat");
			return;
		}
		nplx::openUrl(baseUrl);
		tidySetStatus(L"TidyText: selection copied - press Ctrl+V in the chat box");
	}

	void sendSelectionToChatGPT() { sendSelection("https://chatgpt.com/", "https://chatgpt.com/?q="); }
	void sendSelectionToClaude() { sendSelection("https://claude.ai/new", "https://claude.ai/new?q="); }
	void sendSelectionToGemini() { sendSelection("https://gemini.google.com/app", nullptr); }

	// ---- upstream ContextMenu.cpp
	const char* kEntryNames[] = {
		"Highlight Non-Printing Characters", "Clear Highlights", "Replace Non-Printing Characters", "Next Match",
		"Previous Match", "Send Selection to ChatGPT", "Send Selection to Claude", "Send Selection to Gemini",
	};

	// Removes every line that mentions the TidyText plugin entry or our marker comment.
	std::string removeOldEntries(const std::string& xml)
	{
		std::string out;
		size_t pos = 0;
		while (pos < xml.size())
		{
			size_t nl = xml.find('\n', pos);
			size_t end = (nl == std::string::npos) ? xml.size() : nl + 1;
			std::string line = xml.substr(pos, end - pos);
			if (line.find("PluginEntryName=\"TidyText\"") == std::string::npos && line.find("TidyText plugin commands") == std::string::npos)
				out += line;
			pos = end;
		}
		return out;
	}

	void installContextMenuEntries()
	{
		char dir[4096] = {};
		nplx::host().npp(NPPM_GETNPPSETTINGSDIRPATH_UTF8, sizeof(dir), reinterpret_cast<LPARAM>(dir));
		const QString target = QString::fromUtf8(dir) + QStringLiteral("/contextMenu.xml");
		QFile in(target);
		if (!in.open(QIODevice::ReadOnly))
		{
			nplx::messageBox("TidyText", "Could not read contextMenu.xml.", true);
			return;
		}
		std::string xml = in.readAll().toStdString();
		in.close();
		const char* closeTag = "</ScintillaContextMenu>";
		if (xml.find(closeTag) == std::string::npos)
		{
			nplx::messageBox("TidyText", "contextMenu.xml has no <ScintillaContextMenu> section; left it unchanged.", true);
			return;
		}
		QFile::remove(target + QStringLiteral(".tidytext.bak"));
		QFile::copy(target, target + QStringLiteral(".tidytext.bak"));
		xml = removeOldEntries(xml);
		const char* eol = (xml.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
		std::string block = std::string("        <!-- TidyText plugin commands -->") + eol;
		for (const char* name : kEntryNames)
			block += std::string("        <Item FolderName=\"TidyText\" PluginEntryName=\"TidyText\" PluginCommandItemName=\"") + name + "\" />" + eol;
		// Put it after the last existing plugin entry (next to "Plugin commands"); else before the closing tag.
		size_t insertAt = std::string::npos;
		size_t last = xml.rfind("PluginEntryName=");
		if (last != std::string::npos)
		{
			size_t nl = xml.find('\n', last);
			if (nl != std::string::npos)
				insertAt = nl + 1;
		}
		if (insertAt == std::string::npos)
		{
			size_t close = xml.find(closeTag);
			insertAt = xml.rfind('\n', close);
			insertAt = (insertAt == std::string::npos) ? close : insertAt + 1;
		}
		xml.insert(insertAt, block);
		QFile out(target);
		if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(xml.data(), static_cast<qint64>(xml.size())) != static_cast<qint64>(xml.size()))
		{
			nplx::messageBox("TidyText", "Could not write contextMenu.xml (is it read-only?).", true);
			return;
		}
		nplx::messageBox("TidyText", "TidyText entries were added to the right-click menu.\n\nRestart NotePadLX to see them. "
			"A backup of the previous file was saved as contextMenu.xml.tidytext.bak.");
	}

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* sk = nullptr) {
				nplx::setItemName(funcItem[i], name);
				funcItem[i]._pFunc = fn;
				funcItem[i]._pShKey = sk;
			};
			set(0, "Highlight Non-Printing Characters", highlightNonPrintingChars);
			set(1, "Clear Highlights", clearNonPrintingHighlights);
			set(2, "Replace Non-Printing Characters", replaceNonPrintingChars);
			set(3, "Next Match", nextNonPrintingChar, &skNext);
			set(4, "Previous Match", prevNonPrintingChar, &skPrev);
			set(6, "Send Selection to ChatGPT", sendSelectionToChatGPT);
			set(7, "Send Selection to Claude", sendSelectionToClaude);
			set(8, "Send Selection to Gemini", sendSelectionToGemini);
			set(10, "Add TidyText to Right-Click Menu", installContextMenuEntries);
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	nplx::host().setInfo(data);
	nppData = data;
}
NPLX_PLUGIN_EXPORT const char* getName() { return "TidyText"; }
NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = nbFunc;
	return funcItem;
}
NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n) { notify(n); }
NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT m, WPARAM w, LPARAM l) { return message(m, w, l); }
