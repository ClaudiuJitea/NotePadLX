// NotePadLX port of XML Tools: the XML API of the plugin (upstream: MSXMLWrapper, on Windows' MSXML 6).
//
// libxml2 and libxslt (with libexslt when there) are loaded when first needed, by the names Linux distributions give
// them (libxml2.so.16, libxml2.so.2, ...), so that the plugin loads whatever the version installed; the headers in
// third_party/include give the declarations only.

#pragma once

#include "XmlWrapperInterface.h"

#include <string>
#include <vector>

struct LibXml2Options {
	bool preventXXE = true; // no entity substituted (off: XML_PARSE_NOENT)
	bool allowHuge = false; // libxml2's limits off (XML_PARSE_HUGE)
};

class LibXml2Wrapper : public XmlWrapperInterface {
public:
	using Options = LibXml2Options;

	// xml: the document, UTF-8 when utf8 (the encoding declaration then ignored), else as declared
	// url: the document's file, for the relative paths (DTD, schemas, xsl:include); empty for none
	LibXml2Wrapper(const char* xml, size_t size, const std::string& url = {}, bool utf8 = true, Options options = Options());
	~LibXml2Wrapper() override;

	// false when libxml2 cannot be loaded; why in loadError()
	static bool available();
	static std::wstring loadError();

	int getCapabilities() override;
	bool checkSyntax() override;
	bool checkValidity(std::wstring schemaFilename = L"", std::wstring validationNamespace = L"") override;
	std::vector<XPathResultEntryType> xpathEvaluate(std::wstring xpath, std::wstring ns = L"") override;
	bool xslTransform(std::wstring xslfile, XSLTransformResultType* out, std::wstring options = L"", UniMode srcEncoding = UniMode::uniEnd) override;

	// NPLX: a result that is not a node set (a number, a string, a boolean) gives one entry of that type

private:
	std::string _xml;
	std::string _url;
	bool _utf8;
	Options _options;
	std::vector<size_t> _lineStarts;

	struct ErrorSink;
	void* parse(int extraOptions, ErrorSink& sink) const;
	void addError(const std::wstring& reason);
	size_t fileposOf(size_t line, size_t column) const;
};
