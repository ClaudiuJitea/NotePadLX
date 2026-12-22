// LDAP Formatter for Notepad++ by Ignacio Julio (https://github.com/ignaciojulio/npp-ldap-formatter) - MIT (see LICENSE)
//
// NPLX: LDAP Formatter 1.0.0, ported to NotePadLX (Linux) on the plugin kit. The RFC 4515 parser and formatter
// (upstream/LdapParser.*, upstream/CoreBudget.*) are upstream's, unchanged. Upstream runs them on a worker thread
// behind a Win32 message window; a filter is at most 5 MiB, so here they run in the command, and the result
// replaces the selection (or the document) in one undo step, as upstream. The menu and the messages, Spanish
// upstream, are in English.

#include <array>
#include <memory>
#include <string>

#include "LdapParser.hpp"
#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 3;
	FuncItem functions[nbFunc];

	const char* causeOf(ldap::LdapErrorCode code)
	{
		static const std::array<const char*, 16> causes = {
			"The text contains invalid UTF-8 characters. Fix the document's encoding and try again.",
			"The LDAP filter is not valid. Check the expression; for example: (attribute=value).",
			"The LDAP filter contains an invalid attribute. Check the name; for example: (cn=value).",
			"The LDAP filter contains an invalid escape. Use a backslash followed by two hexadecimal digits.",
			"The LDAP filter uses an unsupported expression. Check that it has the form (attribute=value).",
			"The LDAP group is empty. Add a filter inside the parentheses.",
			"The LDAP group has a wrong number of filters. Check the filters of the &, | and ! operators.",
			"The LDAP filter has unbalanced parentheses. Check that each opening parenthesis has its closing one.",
			"The LDAP filter is nested too deeply (more than 128 levels). Split or simplify the expression.",
			"The text contains a NUL character, which is not supported. Remove it before formatting.",
			"There are not enough resources to format. Select a smaller filter and try again.",
			"The LDAP filter could not be formatted. Try again.",
			"The selected text is too large (more than 5 MiB). Select a smaller filter.",
			"The formatted result would be too large (more than 5 MiB). Select a smaller filter.",
			"There is not enough memory to format. Select a smaller filter and try again.",
			"Formatting was cancelled. Select the filter again and retry.",
		};
		const auto i = static_cast<size_t>(code);
		return i < causes.size() ? causes[i] : "The LDAP filter could not be formatted.";
	}

	void capture(ldap::OutputMode mode)
	{
		const nplx::Host& h = nplx::host();
		if (h.sci(SCI_GETSELECTIONS) > 1 || h.sci(SCI_SELECTIONISRECTANGLE) || h.sci(SCI_GETREADONLY))
		{
			nplx::messageBox("LDAP Formatter", "The editor cannot format in its current state. Use a single, non-rectangular "
				"selection in an editable document.", true);
			return;
		}
		if (h.sci(SCI_GETCODEPAGE) != SC_CP_UTF8)
		{
			nplx::messageBox("LDAP Formatter", "The document must use UTF-8. Convert its encoding to UTF-8 and try again.", true);
			return;
		}
		Sci_Position begin = h.sci(SCI_GETSELECTIONSTART), end = h.sci(SCI_GETSELECTIONEND);
		const bool whole = begin == end;
		if (whole)
		{
			begin = 0;
			end = h.sci(SCI_GETLENGTH);
		}
		const std::string input = h.textRange(begin, end);
		ldap::FormatOptions options;
		options.mode = mode;
		const int eol = static_cast<int>(h.sci(SCI_GETEOLMODE));
		options.eol = eol == SC_EOL_LF ? ldap::Eol::Lf : eol == SC_EOL_CR ? ldap::Eol::Cr : ldap::Eol::CrLf;
		options.budget = std::make_shared<ldap::CoreBudget>();
		const ldap::FormatResult result = ldap::formatFilter(input, options);
		if (!result.ok())
		{
			std::string text = causeOf(result.error->code);
			if (result.error->code != ldap::LdapErrorCode::OutputTooLarge && result.error->code != ldap::LdapErrorCode::ResourceFailure
				&& result.error->code != ldap::LdapErrorCode::MemoryExceeded && result.error->code != ldap::LdapErrorCode::InternalFailure)
				text += "\n\nAt byte " + std::to_string(begin + static_cast<Sci_Position>(result.error->offset)) + " of the document.";
			nplx::messageBox("LDAP Formatter", text, true);
			return;
		}
		const std::string_view out = result.textView();
		if (out == input)
			return;
		h.sci(SCI_BEGINUNDOACTION);
		h.sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(begin), end);
		h.sci(SCI_REPLACETARGET, out.size(), reinterpret_cast<LPARAM>(out.data()));
		h.sci(SCI_ENDUNDOACTION);
		if (whole)
			h.sci(SCI_GOTOPOS, 0);
		else
			h.sci(SCI_SETSEL, static_cast<WPARAM>(begin), begin + static_cast<Sci_Position>(out.size()));
	}

	void pretty() { capture(ldap::OutputMode::Pretty); }
	void compact() { capture(ldap::OutputMode::Compact); }
	void about() {
		nplx::showAbout(NPLX_PORT_INFO, "Formats and validates LDAP filters (RFC 4515), offline.\nLicense: MIT");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(functions[0], "Format LDAP (Pretty)");
			functions[0]._pFunc = pretty;
			nplx::setItemName(functions[1], "Format LDAP (Compact)");
			functions[1]._pFunc = compact;
			nplx::setItemName(functions[2], "About LDAP Formatter");
			functions[2]._pFunc = about;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("LDAP Formatter", functions, nbFunc, notify, message)
