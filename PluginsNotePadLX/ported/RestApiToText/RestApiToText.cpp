// RestApiToText for Notepad++ by Jeffrey Smith <jeffdsmith3@gmail.com> - GPL v3 (see LICENSE)
//
// NPLX: RestApiToText 1.4.0.1 (https://github.com/eljefe7000/RestApiToText) PluginDefinition.cpp, rewritten for
// NotePadLX (Linux) on the plugin kit. The request text is parsed as upstream does it (verb and URL on the first line,
// then **Headers**, **Body** and **RestApiToTextOptions** sections, $(env:NAME) variables), the JSON pretty-printer
// and the error text are upstream's; WinInet became QNetworkAccessManager, run in a local event loop as upstream's
// call blocks too (with a 60 s limit). The About and Help dialogs are message boxes with upstream's text.

#include <QCoreApplication>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_set>

#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 3;
	FuncItem funcItem[nbFunc];
	ShortcutKey makeApiCallShortcutKey{ true, true, false, 'A' };

	const std::string varStartTag("$(");
	const std::string varEndTag(")");
	const std::string envTag("ENV:");

	void ToUpper(std::string* token)
	{
		std::transform(token->begin(), token->end(), token->begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
	}

	void LTrim(std::string* token)
	{
		token->erase(token->begin(), std::find_if(token->begin(), token->end(), [](unsigned char c) { return !std::isspace(c); }));
	}

	bool EndsWith(const std::string& stringToSearch, const std::string& stringToFind)
	{
		return stringToSearch.length() >= stringToFind.length()
			&& stringToSearch.compare(stringToSearch.length() - stringToFind.length(), stringToFind.length(), stringToFind) == 0;
	}

	void envMissing(const std::string& name)
	{
		nplx::messageBox("RestApiToText", "Could not find environment variable \"" + name
			+ "\".  If NotePadLX was running when you created the variable, try closing and reopening it.");
	}

	bool GetEnvironmentVar(const std::string& envVar, const std::string& tag, std::string& returnValue)
	{
		const char* v = std::getenv(envVar.substr(tag.length()).c_str());
		if (!v)
			return false;
		returnValue = v;
		return true;
	}

	void InjectEnvironmentVars(std::string tmpToken, std::string& returnValue)
	{
		std::string tmpBody;
		while (tmpToken.length() >= varStartTag.length() + varEndTag.length())
		{
			size_t startTagPos = tmpToken.find(varStartTag);
			if (startTagPos == std::string::npos)
				break;
			const size_t endTagPos = tmpToken.find(varEndTag, startTagPos + 2);
			if (endTagPos == std::string::npos)
				break;
			startTagPos += 2;
			const std::string contents = tmpToken.substr(startTagPos, endTagPos - startTagPos);
			const size_t colonPos = contents.find(':');
			if (colonPos == std::string::npos || colonPos == 0)
				break;
			std::string tag = contents.substr(0, colonPos + 1);
			ToUpper(&tag);
			if (tag != envTag)
				break;
			std::string value;
			if (!GetEnvironmentVar(contents, envTag, value))
			{
				envMissing(contents.substr(envTag.length()));
				break;
			}
			tmpBody += tmpToken.substr(0, startTagPos - 2) + value;
			tmpToken = tmpToken.substr(endTagPos + 1);
		}
		returnValue += tmpBody + tmpToken;
	}

	std::string FormatResponseIntoJson(const std::string& response)
	{
		std::string json;
		bool isEscaped = false;
		bool insideQuotedString = false;
		const std::unordered_set<char> delimiters = { '{', '}', '[', ']', ',' };
		int nbrTabs = 0;
		for (char c : response)
		{
			if (c == '"' && !isEscaped)
				insideQuotedString = !insideQuotedString;
			isEscaped = (c == '\\') && !isEscaped; // NPLX: "\\" before a quote does not escape it
			if (!insideQuotedString && delimiters.count(c))
			{
				switch (c)
				{
					case '{':
					case '[':
						nbrTabs++;
						json.push_back(c);
						json.push_back('\n');
						json.append(static_cast<size_t>(std::max(nbrTabs, 0)), '\t');
						break;
					case '}':
					case ']':
						nbrTabs--;
						json.push_back('\n');
						json.append(static_cast<size_t>(std::max(nbrTabs, 0)), '\t');
						json.push_back(c);
						break;
					case ',':
						json.push_back(c);
						json.push_back('\n');
						json.append(static_cast<size_t>(std::max(nbrTabs, 0)), '\t');
						break;
					default:
						break;
				}
			}
			else
				json.push_back(c);
		}
		return json;
	}

	// upstream HTTP_QUERY_RAW_HEADERS_CRLF: the status line, then the headers
	std::string GetResponseHeaders(QNetworkReply* reply)
	{
		const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (!status)
			return {};
		std::string h = "HTTP/1.1 " + std::to_string(status) + " "
			+ reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString().toStdString() + "\r\n";
		for (const auto& [name, value] : reply->rawHeaderPairs())
			h += name.toStdString() + ": " + value.toStdString() + "\r\n";
		return h + "\r\n";
	}

	bool IsContentTypeResponseHeaderForJson(QNetworkReply* reply)
	{
		if (!reply->hasRawHeader("Content-Type"))
			return true; // as upstream (ERROR_HTTP_HEADER_NOT_FOUND)
		return QString::fromLatin1(reply->rawHeader("Content-Type")).toLower().contains(QLatin1String("application/json"));
	}

	std::string CheckForError(QNetworkReply* reply)
	{
		const QVariant code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
		if (!code.isValid())
			return "Call failed.  Error = " + std::to_string(static_cast<int>(reply->error())) + " (" + reply->errorString().toStdString() + ")\n";
		std::string response;
		const int statusCode = code.toInt();
		if (statusCode / 100 > 2)
			response += std::to_string(statusCode) + " - ";
		if (statusCode != 200 && statusCode != 201)
		{
			const std::string text = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString().toStdString();
			if (!text.empty())
				response += text + "\n\n";
		}
		return response;
	}

	void MakeRestCall()
	{
		const nplx::Host& h = nplx::host();
		Sci_Position start = h.sci(SCI_GETSELECTIONSTART);
		Sci_Position end = h.sci(SCI_GETSELECTIONEND);
		if (end < start)
			std::swap(start, end);
		if (end == start)
		{
			end = h.sci(SCI_GETLENGTH);
			h.sci(SCI_SETSELECTIONSTART, 0);
			h.sci(SCI_SETSELECTIONEND, static_cast<WPARAM>(end));
		}
		const std::string s = h.selectedText();

		const std::array<std::string, 7> restVerbs = { "GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS" };
		const std::string httpProtocol("http://");
		const std::string httpsProtocol("https://");
		std::string domain, path, verb, url, body;
		bool firstLine = true;
		bool workingOnHeaders = false, workingOnBody = false, workingOnOptions = false;
		bool httpsProtocolFound = false;
		bool showResponseHeaders = false, showResponseOnSamePage = false;
		std::map<std::string, std::string> headers;
		int port = 0;

		// upstream strtok(text, "\r\n"): the lines, the empty ones skipped
		size_t pos = 0;
		while (pos < s.size())
		{
			const size_t eol = s.find_first_of("\r\n", pos);
			std::string strToken = s.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
			pos = eol == std::string::npos ? s.size() : s.find_first_not_of("\r\n", eol);
			if (pos == std::string::npos)
				pos = s.size();
			if (strToken.empty())
				continue;

			LTrim(&strToken);
			std::string tmpToken = strToken;
			ToUpper(&tmpToken);

			// Check for a header or body indicator
			if (!firstLine && tmpToken.find("**HEADERS**") != std::string::npos)
			{
				workingOnHeaders = true;
				workingOnBody = workingOnOptions = false;
				continue;
			}
			if (!firstLine && tmpToken.find("**BODY**") != std::string::npos)
			{
				workingOnBody = true;
				workingOnHeaders = workingOnOptions = false;
				continue;
			}
			if (!firstLine && tmpToken.find("**RESTAPITOTEXTOPTIONS**") != std::string::npos)
			{
				workingOnOptions = true;
				workingOnBody = workingOnHeaders = false;
				continue;
			}

			if (firstLine) // the verb and the URL
			{
				firstLine = false;
				size_t index = strToken.find_first_of(" \t");
				verb = index == std::string::npos ? strToken : strToken.substr(0, index);
				ToUpper(&verb);
				if (std::none_of(restVerbs.begin(), restVerbs.end(), [&](const std::string& v) { return v == verb; }))
				{
					verb = "GET"; // URLs with no verb default to a GET
					index = 0;
				}
				strToken = index == std::string::npos ? std::string() : strToken.substr(index);
				LTrim(&strToken);
				InjectEnvironmentVars(strToken, url);

				// Remove the HTTP/S protocol if it's there
				std::string lowerUrl = url;
				std::transform(lowerUrl.begin(), lowerUrl.end(), lowerUrl.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (lowerUrl.rfind(httpProtocol, 0) == 0)
				{
					url = url.substr(httpProtocol.length());
					port = 80;
				}
				else if (lowerUrl.rfind(httpsProtocol, 0) == 0)
				{
					httpsProtocolFound = true;
					url = url.substr(httpsProtocol.length());
					port = 443;
				}

				const size_t slashIndex = url.find('/');
				const size_t portIndex = url.find(':');
				if (portIndex != std::string::npos && (slashIndex == std::string::npos || portIndex < slashIndex))
				{
					const std::string portString = url.substr(portIndex + 1);
					port = std::atoi(portString.c_str());
					domain = url.substr(0, portIndex);
					const size_t ps = portString.find('/');
					if (ps != std::string::npos)
						path = portString.substr(ps);
				}
				else
				{
					domain = url.substr(0, slashIndex);
					if (slashIndex != std::string::npos)
						path = url.substr(slashIndex);
				}
			}
			else if (workingOnHeaders)
			{
				const size_t headerIndex = strToken.find(':');
				if (headerIndex == std::string::npos)
					continue;
				const std::string headerName = strToken.substr(0, headerIndex);
				strToken = strToken.substr(headerIndex + 1);
				LTrim(&strToken);
				std::string headerValue = strToken;
				std::string tmpHeaderValue = headerValue;
				ToUpper(&tmpHeaderValue);
				// Is this a reference to a variable?
				if (tmpHeaderValue.length() > varStartTag.length() + varEndTag.length() && tmpHeaderValue.rfind(varStartTag, 0) == 0
					&& EndsWith(tmpHeaderValue, varEndTag))
				{
					// NPLX: the variable name keeps its case (upstream looked up the upper-cased name, which Windows ignores)
					const std::string hv = headerValue.substr(varStartTag.length(), headerValue.length() - (varStartTag.length() + varEndTag.length()));
					std::string tag = hv.substr(0, envTag.length());
					ToUpper(&tag);
					if (tag == envTag && !GetEnvironmentVar(hv, envTag, headerValue))
						envMissing(hv.substr(envTag.length()));
				}
				headers.emplace(headerName, headerValue);
			}
			else if (workingOnBody)
				InjectEnvironmentVars(strToken, body);
			else if (workingOnOptions)
			{
				ToUpper(&strToken);
				while (!strToken.empty() && std::isspace(static_cast<unsigned char>(strToken.back())))
					strToken.pop_back();
				if (strToken == "SHOWRESPONSEHEADERS")
					showResponseHeaders = true;
				if (strToken == "SHOWRESPONSEONSAMEPAGE")
					showResponseOnSamePage = true;
			}
		}

		if (httpsProtocolFound && port == 0)
			port = 443;

		QUrl qurl;
		qurl.setScheme((httpsProtocolFound || port == 443) ? QStringLiteral("https") : QStringLiteral("http"));
		qurl.setHost(QString::fromStdString(domain));
		if (port)
			qurl.setPort(port);
		const QUrl rel = QUrl(QString::fromStdString(path.empty() ? std::string("/") : path), QUrl::TolerantMode);
		qurl.setPath(rel.path());
		qurl.setQuery(rel.query(QUrl::FullyEncoded), QUrl::TolerantMode);

		std::string response;
		if (domain.empty() || !qurl.isValid())
			response = "Call failed.  Error = invalid URL \"" + url + "\"\n";
		else
		{
			QNetworkAccessManager manager;
			QNetworkRequest request(qurl);
			request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0"));
			request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false); // INTERNET_FLAG_NO_CACHE_WRITE
			request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
			for (const auto& [name, value] : headers)
				request.setRawHeader(QByteArray::fromStdString(name), QByteArray::fromStdString(value));
			const bool sendsBody = verb == "POST" || verb == "PUT" || verb == "DELETE" || verb == "PATCH";
			const QByteArray data = sendsBody ? QByteArray::fromStdString(body) : QByteArray();
			QNetworkReply* reply = manager.sendCustomRequest(request, QByteArray::fromStdString(verb), data);
			QEventLoop loop;
			QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
			QTimer::singleShot(60000, &loop, [reply] { reply->abort(); });
			if (!reply->isFinished())
				loop.exec(QEventLoop::ExcludeUserInputEvents);

			if (!reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid())
				response = CheckForError(reply);
			else if (verb == "HEAD" || verb == "OPTIONS")
				response = GetResponseHeaders(reply);
			else
			{
				response = CheckForError(reply);
				response += reply->readAll().toStdString();
				if (IsContentTypeResponseHeaderForJson(reply))
					response = FormatResponseIntoJson(response);
				if (showResponseHeaders)
					response = GetResponseHeaders(reply) + "\n\n" + response;
			}
			delete reply;
		}

		if (!showResponseOnSamePage)
		{
			h.npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
			end = 0;
		}
		h.sci(SCI_INSERTTEXT, static_cast<WPARAM>(end), reinterpret_cast<LPARAM>(response.c_str()));
	}

	void AboutDialog()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Jeffrey Smith <jeffdsmith3@gmail.com>\nLicense: GPL v3");
	}

	void HelpDialog()
	{
		nplx::messageBox("REST API To Text Help",
			"Make a REST API call and get the results in a new NotePadLX tab.\n\n"
			"Here is how it works:\n"
			"1.  At the start of a line, type in the elements of a REST call.  Put each header on its own line.\n"
			"2.  Under the Plugins menu, pick REST API To Text and Make REST Call.\n"
			"3.  A new tab containing the results of the REST call should appear.\n\n"
			"Example\n"
			"    GET http://localhost:12345/weatherforecast\n"
			"    **Headers**\n"
			"    Content-Type: application/json\n"
			"    X-Api-Key: 1234\n\n"
			"(The **Headers** line tells RestApiToText that you have headers to send)\n\n"
			"Notes\n"
			"- To add a body for a POST/PUT, add a **Body** line, then the body.\n"
			"- Calls to regular web pages should also work and return the HTML markup.\n"
			"- If the page has content besides the REST call, select the REST content before making the call.\n"
			"- Prepending the URL with HTTP:// or HTTPS:// is optional, as is the port.\n"
			"- To keep an API key private, create an environment variable for the key and use it like so:\n"
			"    X-Api-Key: $(env:YOUR-ENVIRONMENT-VARIABLE-NAME-HERE)\n"
			"  (Works in the URI, querystring, headers and body)\n\n"
			"Features Available for **RestApiToTextOptions**:\n"
			"ShowResponseHeaders - Show response headers in the REST response.\n"
			"ShowResponseOnSamePage - Show response after the REST call, on the same page.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "&Make REST Call");
			funcItem[0]._pFunc = MakeRestCall;
			funcItem[0]._pShKey = &makeApiCallShortcutKey;
			nplx::setItemName(funcItem[1], "&About...");
			funcItem[1]._pFunc = AboutDialog;
			nplx::setItemName(funcItem[2], "&Help...");
			funcItem[2]._pFunc = HelpDialog;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("REST API To Text", funcItem, nbFunc, notify, message)
