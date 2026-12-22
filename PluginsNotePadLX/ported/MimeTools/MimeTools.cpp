// This file is part of mimeTools (https://github.com/npp-plugins/mimetools), Copyright (C) Don HO.
// GNU General Public License version 3 or later (LICENSE).
//
// NPLX: MIME Tools 3.2, ported to NotePadLX (Linux). The encoders and decoders (upstream/: Base64, quoted-printable,
// URL, SAML with tinflate) are upstream's, unchanged but for windows.h; this file is upstream's mimeTools.cpp on the
// plugin kit: the same menu and the same handling of the selection (one selection, replaced by the result).

#include <cstring>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "b64.h"
#include "qp.h"
#include "saml.h"
#include "url.h"

namespace
{
	constexpr int nbFunc = 22;
	FuncItem funcItem[nbFunc];

	// the single selection, or nothing
	bool selection(std::string& text, Sci_Position& start, Sci_Position& end)
	{
		const nplx::Host& h = nplx::host();
		if (h.sci(SCI_GETSELECTIONS) > 1)
			return false;
		start = h.sci(SCI_GETSELECTIONSTART);
		end = h.sci(SCI_GETSELECTIONEND);
		if (start == end)
			return false;
		text = h.textRange(start, end);
		return true;
	}

	void replace(Sci_Position start, Sci_Position end, const char* text, size_t len, bool select)
	{
		const nplx::Host& h = nplx::host();
		h.sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(start), end);
		h.sci(SCI_REPLACETARGET, len, reinterpret_cast<LPARAM>(text));
		if (select)
			h.sci(SCI_SETSEL, static_cast<WPARAM>(start), start + static_cast<Sci_Position>(len));
	}

	void convertAsciiToBase64(size_t wrapLength, bool padFlag, bool byLineFlag)
	{
		std::string text;
		Sci_Position start, end;
		if (!selection(text, start, end))
			return;
		size_t bufferLength = (text.size() + 2) / 3 * 4 + 1;
		if (wrapLength > 0)
			bufferLength += bufferLength / wrapLength;
		std::vector<char> encoded(bufferLength + 1);
		const int len = base64Encode(encoded.data(), text.data(), text.size(), wrapLength, padFlag, byLineFlag);
		replace(start, end, encoded.data(), static_cast<size_t>(len), false);
	}

	void convertBase64ToAscii(bool strictFlag, bool whitespaceReset)
	{
		std::string text;
		Sci_Position start, end;
		if (!selection(text, start, end))
			return;
		std::vector<char> decoded(text.size() + 1);
		const int len = base64Decode(decoded.data(), text.data(), text.size(), strictFlag, whitespaceReset);
		if (len < 0)
			nplx::messageBox("Base64", "Problem!", true);
		else
			replace(start, end, decoded.data(), static_cast<size_t>(len), false);
	}

	void convertURLEncode(UrlEncodeMethod method, bool isByLine = false)
	{
		std::string text;
		Sci_Position start, end;
		if (!selection(text, start, end))
			return;
		const size_t destBufLen = std::strlen(text.c_str()) * 3 + 1;
		std::vector<char> encoded(destBufLen);
		const int len = AsciiToUrl(encoded.data(), text.c_str(), static_cast<int>(destBufLen), method, isByLine);
		replace(start, end, encoded.data(), static_cast<size_t>(len), true);
	}

	void convertURLDecode()
	{
		std::string text;
		Sci_Position start, end;
		if (!selection(text, start, end))
			return;
		const size_t destBufLen = std::strlen(text.c_str()) + 1;
		std::vector<char> decoded(destBufLen + 1);
		const int len = UrlToAscii(decoded.data(), text.c_str(), static_cast<int>(destBufLen));
		if (len <= -1)
			nplx::messageBox("URL Decode", "Encoding Invalid!", true);
		else
			replace(start, end, decoded.data(), static_cast<size_t>(len), true);
	}

	void quotedPrintableConvert(bool decode)
	{
		std::string text;
		Sci_Position start, end;
		if (!selection(text, start, end))
			return;
		QuotedPrintable qp;
		const char* qpText = decode ? qp.decode(text.c_str()) : qp.encode(text.c_str());
		if (!qpText)
		{
			if (decode)
				nplx::messageBox("Quoted-printable decode error", "It's not a valid Quoted-printable text", true);
			else
				nplx::messageBox("Quoted-printable encoding", "Problem!", true);
			return;
		}
		replace(start, end, qpText, std::strlen(qpText), true);
	}

	void convertSamlDecode()
	{
		std::string text;
		Sci_Position start, end;
		if (!selection(text, start, end))
			return;
		std::vector<char> decoded(SAML_MESSAGE_MAX_SIZE);
		const int len = samlDecode(decoded.data(), text.c_str(), static_cast<int>(std::strlen(text.c_str()) + 1));
		switch (len)
		{
			case 0: nplx::messageBox("SAML Decode", "SAML Decode returned zero size.", true); break;
			case SAML_DECODE_ERROR_URLDECODE: nplx::messageBox("SAML Decode", "Could not URL Decode text.", true); break;
			case SAML_DECODE_ERROR_BASE64DECODE: nplx::messageBox("SAML Decode", "Could not BASE64 Decode text after URL Decoding.", true); break;
			case SAML_DECODE_ERROR_INFLATE: nplx::messageBox("SAML Decode", "Could not inflate text after BASE64 Decoding.", true); break;
			default: replace(start, end, decoded.data(), static_cast<size_t>(len), true); break;
		}
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Base64, Quoted-printable, URL encoding/decoding and SAML decoding.\nGNU General Public License version 3.");
	}

	struct Init
	{
		Init()
		{
			struct Item
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			};
			const Item items[nbFunc] = {
				{ "Base64 Encode", [] { convertAsciiToBase64(0, false, false); } },
				{ "Base64 Encode with padding", [] { convertAsciiToBase64(0, true, false); } },
				{ "Base64 Encode with Unix EOL", [] { convertAsciiToBase64(64, true, false); } },
				{ "Base64 Encode by line", [] { convertAsciiToBase64(0, false, true); } },
				{ "Base64 Decode", [] { convertBase64ToAscii(false, false); } },
				{ "Base64 Decode strict", [] { convertBase64ToAscii(true, false); } },
				{ "Base64 Decode by line", [] { convertBase64ToAscii(false, true); } },
				{ "", nullptr },
				{ "Quoted-printable Encode", [] { quotedPrintableConvert(false); } },
				{ "Quoted-printable Decode", [] { quotedPrintableConvert(true); } },
				{ "", nullptr },
				{ "URL Encode (RFC1738)", [] { convertURLEncode(UrlEncodeMethod::RFC1738); } },
				{ "URL Encode (RFC1738) by line", [] { convertURLEncode(UrlEncodeMethod::RFC1738, true); } },
				{ "URL Encode (Extended)", [] { convertURLEncode(UrlEncodeMethod::extended); } },
				{ "URL Encode (Extended) by line", [] { convertURLEncode(UrlEncodeMethod::extended, true); } },
				{ "URL Encode (Full)", [] { convertURLEncode(UrlEncodeMethod::full); } },
				{ "URL Encode (Full) by line", [] { convertURLEncode(UrlEncodeMethod::full, true); } },
				{ "URL Decode", convertURLDecode },
				{ "", nullptr },
				{ "SAML Decode", convertSamlDecode },
				{ "", nullptr },
				{ "About", about },
			};
			for (int i = 0; i < nbFunc; i++)
			{
				nplx::setItemName(funcItem[i], items[i].name);
				funcItem[i]._pFunc = items[i].fn;
			}
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("MIME Tools", funcItem, nbFunc, notify, message)
