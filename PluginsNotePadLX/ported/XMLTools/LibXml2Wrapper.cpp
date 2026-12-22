// NotePadLX port of XML Tools: libxml2/libxslt in place of MSXML (see LibXml2Wrapper.h).

#include "LibXml2Wrapper.h"

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/valid.h>
#include <libxml/xmlerror.h>
#include <libxml/xmlschemas.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>
#include <libxslt/transform.h>
#include <libxslt/xslt.h>
#include <libxslt/xsltInternals.h>
#include <libxslt/xsltutils.h>

#include <QFileInfo>
#include <QRegularExpression>
#include <QString>
#include <QStringDecoder>
#include <QUrl>

#include <dlfcn.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {

// ---- the libraries, loaded when first needed

struct Lib {
	bool tried = false;
	bool ok = false;
	bool xsltOk = false;
	std::wstring error;

#define XT_FN(name) decltype(&::name) name = nullptr;
	XT_FN(xmlReadMemory)
	XT_FN(xmlReadFile)
	XT_FN(xmlFreeDoc)
	XT_FN(xmlSetStructuredErrorFunc)
	XT_FN(xmlSetGenericErrorFunc)
	XT_FN(xmlDocGetRootElement)
	XT_FN(xmlXPathNewContext)
	XT_FN(xmlXPathFreeContext)
	XT_FN(xmlXPathRegisterNs)
	XT_FN(xmlXPathEvalExpression)
	XT_FN(xmlXPathFreeObject)
	XT_FN(xmlXPathCastToString)
	XT_FN(xmlNewValidCtxt)
	XT_FN(xmlFreeValidCtxt)
	XT_FN(xmlValidateDocument)
	XT_FN(xmlSchemaNewMemParserCtxt)
	XT_FN(xmlSchemaNewParserCtxt)
	XT_FN(xmlSchemaParse)
	XT_FN(xmlSchemaFreeParserCtxt)
	XT_FN(xmlSchemaNewValidCtxt)
	XT_FN(xmlSchemaFreeValidCtxt)
	XT_FN(xmlSchemaValidateDoc)
	XT_FN(xmlSchemaFree)
	XT_FN(xmlSchemaSetParserStructuredErrors)
	XT_FN(xmlSchemaSetValidStructuredErrors)
	XT_FN(xsltParseStylesheetDoc)
	XT_FN(xsltApplyStylesheet)
	XT_FN(xsltSaveResultToString)
	XT_FN(xsltFreeStylesheet)
	XT_FN(xsltSetGenericErrorFunc)
#undef XT_FN
	int (*exsltRegisterAll)() = nullptr;
};

void* openFirst(std::initializer_list<const char*> names)
{
	for (const char* name : names)
		if (void* h = ::dlopen(name, RTLD_NOW | RTLD_LOCAL))
			return h;
	return nullptr;
}

template <typename T> bool bind(void* lib, T& fn, const char* name)
{
	fn = reinterpret_cast<T>(::dlsym(lib, name));
	return fn != nullptr;
}

Lib& lib()
{
	static Lib l;
	if (l.tried)
		return l;
	l.tried = true;
	void* xml = openFirst({ "libxml2.so.16", "libxml2.so.2", "libxml2.so" });
	if (!xml) {
		l.error = L"libxml2 could not be loaded (libxml2.so.16 or libxml2.so.2). Please install libxml2 with your distribution's package manager.";
		return l;
	}
	bool ok = true;
#define XT_BIND(h, name) ok = bind(h, l.name, #name) && ok;
	XT_BIND(xml, xmlReadMemory)
	XT_BIND(xml, xmlReadFile)
	XT_BIND(xml, xmlFreeDoc)
	XT_BIND(xml, xmlSetStructuredErrorFunc)
	XT_BIND(xml, xmlSetGenericErrorFunc)
	XT_BIND(xml, xmlDocGetRootElement)
	XT_BIND(xml, xmlXPathNewContext)
	XT_BIND(xml, xmlXPathFreeContext)
	XT_BIND(xml, xmlXPathRegisterNs)
	XT_BIND(xml, xmlXPathEvalExpression)
	XT_BIND(xml, xmlXPathFreeObject)
	XT_BIND(xml, xmlXPathCastToString)
	XT_BIND(xml, xmlNewValidCtxt)
	XT_BIND(xml, xmlFreeValidCtxt)
	XT_BIND(xml, xmlValidateDocument)
	XT_BIND(xml, xmlSchemaNewMemParserCtxt)
	XT_BIND(xml, xmlSchemaNewParserCtxt)
	XT_BIND(xml, xmlSchemaParse)
	XT_BIND(xml, xmlSchemaFreeParserCtxt)
	XT_BIND(xml, xmlSchemaNewValidCtxt)
	XT_BIND(xml, xmlSchemaFreeValidCtxt)
	XT_BIND(xml, xmlSchemaValidateDoc)
	XT_BIND(xml, xmlSchemaFree)
	XT_BIND(xml, xmlSchemaSetParserStructuredErrors)
	XT_BIND(xml, xmlSchemaSetValidStructuredErrors)
	if (!ok) {
		l.error = L"The libxml2 found lacks functions XML Tools needs.";
		return l;
	}
	l.ok = true;
	if (void* xslt = openFirst({ "libxslt.so.1", "libxslt.so" })) {
		bool xok = true;
		ok = true;
		XT_BIND(xslt, xsltParseStylesheetDoc)
		XT_BIND(xslt, xsltApplyStylesheet)
		XT_BIND(xslt, xsltSaveResultToString)
		XT_BIND(xslt, xsltFreeStylesheet)
		XT_BIND(xslt, xsltSetGenericErrorFunc)
		xok = ok;
		l.xsltOk = xok;
		if (void* exslt = openFirst({ "libexslt.so.0", "libexslt.so" }))
			if (bind(exslt, l.exsltRegisterAll, "exsltRegisterAll"))
				l.exsltRegisterAll();
	}
#undef XT_BIND
	return l;
}

std::wstring wide(const std::string& utf8)
{
	return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size())).toStdWString();
}

std::wstring wide(const xmlChar* s)
{
	return s ? QString::fromUtf8(reinterpret_cast<const char*>(s)).toStdWString() : std::wstring();
}

std::string narrow(const std::wstring& s)
{
	return QString::fromStdWString(s).toStdString();
}

const xmlChar* X(const char* s) { return reinterpret_cast<const xmlChar*>(s); }

} // namespace

// ---- errors: collected while an action runs

struct LibXml2Wrapper::ErrorSink {
	const LibXml2Wrapper* owner;
	std::vector<ErrorEntryType>* errors;
	std::string generic; // libxslt's messages, which come in pieces

	ErrorSink(const LibXml2Wrapper* o, std::vector<ErrorEntryType>* e) : owner(o), errors(e)
	{
		lib().xmlSetStructuredErrorFunc(this, &ErrorSink::onError);
		lib().xmlSetGenericErrorFunc(this, &ErrorSink::onGeneric);
		if (lib().xsltOk)
			lib().xsltSetGenericErrorFunc(this, &ErrorSink::onGeneric);
	}
	~ErrorSink()
	{
		flushGeneric();
		lib().xmlSetStructuredErrorFunc(nullptr, nullptr);
		lib().xmlSetGenericErrorFunc(nullptr, nullptr);
		if (lib().xsltOk)
			lib().xsltSetGenericErrorFunc(nullptr, nullptr);
	}

	static void onError(void* ctx, const xmlError* error)
	{
		auto* sink = static_cast<ErrorSink*>(ctx);
		if (!error || error->level < XML_ERR_ERROR)
			return; // warnings left out, as MSXML gave none
		std::string message = error->message ? error->message : "Unknown error";
		while (!message.empty() && (message.back() == '\n' || message.back() == '\r'))
			message.pop_back();
		ErrorEntryType entry{};
		const std::string file = error->file ? error->file : "";
		const bool ours = file.empty() || file == sink->owner->_url;
		if (ours && error->line > 0) {
			entry.positioned = true;
			entry.line = static_cast<size_t>(error->line);
			entry.linepos = error->int2 > 0 ? static_cast<size_t>(error->int2) : 1;
			entry.filepos = sink->owner->fileposOf(entry.line, entry.linepos);
		}
		else {
			entry.positioned = false;
			if (!file.empty() && error->line > 0)
				message = file + ":" + std::to_string(error->line) + ": " + message;
		}
		entry.reason = wide(message);
		sink->errors->push_back(entry);
	}

	static void onGeneric(void* ctx, const char* fmt, ...)
	{
		auto* sink = static_cast<ErrorSink*>(ctx);
		char buffer[2048];
		va_list args;
		va_start(args, fmt);
		std::vsnprintf(buffer, sizeof buffer, fmt, args);
		va_end(args);
		sink->generic += buffer;
		size_t eol;
		while ((eol = sink->generic.find('\n')) != std::string::npos) {
			const std::string line = sink->generic.substr(0, eol);
			sink->generic.erase(0, eol + 1);
			if (!line.empty())
				sink->errors->push_back({ false, 0, 0, 0, wide(line) });
		}
	}

	void flushGeneric()
	{
		if (!generic.empty())
			errors->push_back({ false, 0, 0, 0, wide(generic) });
		generic.clear();
	}
};

LibXml2Wrapper::LibXml2Wrapper(const char* xml, size_t size, const std::string& url, bool utf8, Options options)
	: _xml(xml ? std::string(xml, size) : std::string()), _url(url), _utf8(utf8), _options(options)
{
	_lineStarts.push_back(0);
	for (size_t i = 0; i < _xml.size(); ++i) {
		if (_xml[i] == '\n' || (_xml[i] == '\r' && (i + 1 >= _xml.size() || _xml[i + 1] != '\n')))
			_lineStarts.push_back(i + 1);
	}
}

LibXml2Wrapper::~LibXml2Wrapper()
{
	resetErrors();
}

bool LibXml2Wrapper::available()
{
	return lib().ok;
}

std::wstring LibXml2Wrapper::loadError()
{
	return lib().error;
}

int LibXml2Wrapper::getCapabilities()
{
	if (!lib().ok)
		return 0;
	int caps = GET_ERROR_DETAILS | CHECK_SYNTAX | CHECK_VALIDITY | EVALUATE_XPATH;
	if (lib().xsltOk)
		caps |= XSL_TRANSFORM;
	return caps;
}

// 1-based like MSXML's filepos + 1 (the plugin goes to filepos - 1)
size_t LibXml2Wrapper::fileposOf(size_t line, size_t column) const
{
	if (line == 0 || line > _lineStarts.size())
		return 0;
	return _lineStarts[line - 1] + (column > 0 ? column - 1 : 0) + 1;
}

void LibXml2Wrapper::addError(const std::wstring& reason)
{
	errors.push_back({ false, 0, 0, 0, reason });
}

void* LibXml2Wrapper::parse(int extraOptions, ErrorSink&) const
{
	int options = extraOptions;
	if (_options.allowHuge)
		options |= XML_PARSE_HUGE;
	if (!_options.preventXXE)
		options |= XML_PARSE_NOENT;
	return lib().xmlReadMemory(_xml.data(), static_cast<int>(_xml.size()), _url.empty() ? nullptr : _url.c_str(),
		_utf8 ? "UTF-8" : nullptr, options);
}

bool LibXml2Wrapper::checkSyntax()
{
	resetErrors();
	if (!lib().ok) {
		addError(lib().error);
		return false;
	}
	xmlDocPtr doc;
	{
		ErrorSink sink(this, &errors);
		// a syntax check reads no DTD: XXE from the internal subset at most, when not prevented
		doc = static_cast<xmlDocPtr>(parse(0, sink));
	}
	if (!doc) {
		if (errors.empty())
			addError(L"The document could not be parsed.");
		return false;
	}
	lib().xmlFreeDoc(doc);
	return errors.empty();
}

// the document's root attribute values, read with XPath
static std::vector<std::string> rootAttribute(xmlDocPtr doc, const char* attribute)
{
	std::vector<std::string> values;
	xmlXPathContextPtr ctx = lib().xmlXPathNewContext(doc);
	if (!ctx)
		return values;
	lib().xmlXPathRegisterNs(ctx, X("xsi"), X("http://www.w3.org/2001/XMLSchema-instance"));
	const std::string expr = std::string("/*/@xsi:") + attribute;
	if (xmlXPathObjectPtr obj = lib().xmlXPathEvalExpression(X(expr.c_str()), ctx)) {
		if (obj->type == XPATH_NODESET && obj->nodesetval)
			for (int i = 0; i < obj->nodesetval->nodeNr; ++i)
				for (xmlNodePtr child = obj->nodesetval->nodeTab[i]->children; child; child = child->next)
					if (child->content)
						values.emplace_back(reinterpret_cast<const char*>(child->content));
		lib().xmlXPathFreeObject(obj);
	}
	lib().xmlXPathFreeContext(ctx);
	return values;
}

static std::string xmlEscape(const std::string& s)
{
	std::string out;
	for (char c : s) {
		switch (c) {
			case '&': out += "&amp;"; break;
			case '<': out += "&lt;"; break;
			case '"': out += "&quot;"; break;
			default: out += c;
		}
	}
	return out;
}

bool LibXml2Wrapper::checkValidity(std::wstring schemaFilename, std::wstring validationNamespace)
{
	resetErrors();
	if (!lib().ok) {
		addError(lib().error);
		return false;
	}
	ErrorSink sink(this, &errors);
	// as upstream: externals resolved and the DTD read for a validation
	auto* doc = static_cast<xmlDocPtr>(parse(XML_PARSE_DTDLOAD | XML_PARSE_DTDATTR, sink));
	if (!doc) {
		if (errors.empty())
			addError(L"The document could not be parsed.");
		return false;
	}
	std::unique_ptr<xmlDoc, void (*)(xmlDocPtr)> docGuard(doc, [](xmlDocPtr d) { lib().xmlFreeDoc(d); });
	if (!errors.empty())
		return false;

	// the schema: the given one, else those the document names (xsi:schemaLocation pairs, xsi:noNamespaceSchemaLocation),
	// imported by one schema made here (libxml2 validates against one schema)
	std::string schemaXml;
	std::string schemaBase;
	if (!schemaFilename.empty()) {
		const std::string path = narrow(schemaFilename);
		if (!QFileInfo::exists(QString::fromStdWString(schemaFilename))) {
			addError(L"The referenced schema is detected as being invalid. Please fix it before using it as validation schema.");
			return false;
		}
		if (validationNamespace.empty()) {
			schemaBase = path;
		}
		else {
			schemaXml = "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:import namespace=\"" + xmlEscape(narrow(validationNamespace))
				+ "\" schemaLocation=\"" + xmlEscape(QUrl::fromLocalFile(QString::fromStdString(path)).toString().toStdString()) + "\"/></xs:schema>";
		}
	}
	else {
		const QString base = _url.empty() ? QString() : QFileInfo(QString::fromStdString(_url)).absolutePath();
		auto resolve = [&](const std::string& location) {
			const QUrl url(QString::fromStdString(location));
			if (url.isRelative() && !base.isEmpty())
				return QUrl::fromLocalFile(base + QLatin1Char('/') + QString::fromStdString(location)).toString().toStdString();
			return location;
		};
		std::string imports;
		for (const std::string& value : rootAttribute(doc, "schemaLocation")) {
			const QStringList parts = QString::fromStdString(value).simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
			for (int i = 0; i + 1 < parts.size(); i += 2)
				imports += "<xs:import namespace=\"" + xmlEscape(parts[i].toStdString()) + "\" schemaLocation=\"" + xmlEscape(resolve(parts[i + 1].toStdString())) + "\"/>";
		}
		const std::vector<std::string> noNamespace = rootAttribute(doc, "noNamespaceSchemaLocation");
		if (!noNamespace.empty() && imports.empty()) {
			schemaBase = resolve(QString::fromStdString(noNamespace.front()).trimmed().toStdString());
			const QUrl url(QString::fromStdString(schemaBase));
			if (url.isLocalFile())
				schemaBase = url.toLocalFile().toStdString();
		}
		else if (!noNamespace.empty()) {
			imports += "<xs:include schemaLocation=\"" + xmlEscape(resolve(noNamespace.front())) + "\"/>";
		}
		if (!imports.empty())
			schemaXml = "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">" + imports + "</xs:schema>";
	}

	if (!schemaXml.empty() || !schemaBase.empty()) {
		xmlSchemaParserCtxtPtr pctx = schemaXml.empty() ? lib().xmlSchemaNewParserCtxt(schemaBase.c_str())
			: lib().xmlSchemaNewMemParserCtxt(schemaXml.data(), static_cast<int>(schemaXml.size()));
		if (!pctx) {
			addError(L"Invalid schema or missing namespace.");
			return false;
		}
		lib().xmlSchemaSetParserStructuredErrors(pctx, &ErrorSink::onError, &sink);
		xmlSchemaPtr schema = lib().xmlSchemaParse(pctx);
		lib().xmlSchemaFreeParserCtxt(pctx);
		if (!schema) {
			addError(L"The referenced schema is detected as being invalid. Please fix it before using it as validation schema.");
			return false;
		}
		xmlSchemaValidCtxtPtr vctx = lib().xmlSchemaNewValidCtxt(schema);
		lib().xmlSchemaSetValidStructuredErrors(vctx, &ErrorSink::onError, &sink);
		const int rc = lib().xmlSchemaValidateDoc(vctx, doc);
		lib().xmlSchemaFreeValidCtxt(vctx);
		lib().xmlSchemaFree(schema);
		if (rc != 0 && errors.empty())
			addError(L"The document is not valid.");
		return rc == 0 && errors.empty();
	}

	// a DTD
	if (doc->intSubset || doc->extSubset) {
		xmlValidCtxtPtr vctx = lib().xmlNewValidCtxt();
		const int ok = lib().xmlValidateDocument(vctx, doc);
		lib().xmlFreeValidCtxt(vctx);
		if (!ok && errors.empty())
			addError(L"The document is not valid.");
		return ok && errors.empty();
	}
	addError(L"No schema nor DTD to validate the document against.");
	return false;
}

namespace {

std::string qualifiedName(xmlNodePtr node)
{
	std::string name = node->name ? reinterpret_cast<const char*>(node->name) : "";
	if (node->ns && node->ns->prefix)
		name = std::string(reinterpret_cast<const char*>(node->ns->prefix)) + ":" + name;
	return name;
}

std::string childText(xmlNodePtr node)
{
	std::string text;
	for (xmlNodePtr child = node->children; child; child = child->next)
		if ((child->type == XML_TEXT_NODE || child->type == XML_CDATA_SECTION_NODE) && child->content)
			text += reinterpret_cast<const char*>(child->content);
	return text;
}

// as MSXML gives a node: its type string, its name, its value
XPathResultEntryType describe(xmlNodePtr node)
{
	XPathResultEntryType entry;
	const char* content = node->content ? reinterpret_cast<const char*>(node->content) : "";
	switch (node->type) {
		case XML_ELEMENT_NODE: entry = { L"element", wide(qualifiedName(node)), wide(childText(node)) }; break;
		case XML_ATTRIBUTE_NODE: entry = { L"attribute", wide(qualifiedName(node)), wide(childText(node)) }; break;
		case XML_TEXT_NODE: entry = { L"text", L"#text", wide(content) }; break;
		case XML_CDATA_SECTION_NODE: entry = { L"cdatasection", L"#cdata-section", wide(content) }; break;
		case XML_COMMENT_NODE: entry = { L"comment", L"#comment", wide(content) }; break;
		case XML_PI_NODE: entry = { L"processinginstruction", wide(qualifiedName(node)), wide(content) }; break;
		case XML_DOCUMENT_NODE: entry = { L"document", L"#document", L"" }; break;
		case XML_NAMESPACE_DECL: {
			auto* ns = reinterpret_cast<xmlNsPtr>(node);
			entry = { L"namespace", ns->prefix ? L"xmlns:" + wide(ns->prefix) : std::wstring(L"xmlns"), wide(ns->href) };
			break;
		}
		default: entry = { L"node", wide(qualifiedName(node)), wide(content) }; break;
	}
	return entry;
}

} // namespace

std::vector<XPathResultEntryType> LibXml2Wrapper::xpathEvaluate(std::wstring xpath, std::wstring ns)
{
	std::vector<XPathResultEntryType> res;
	resetErrors();
	if (!lib().ok) {
		addError(lib().error);
		return res;
	}
	ErrorSink sink(this, &errors);
	auto* doc = static_cast<xmlDocPtr>(parse(0, sink));
	if (!doc) {
		if (errors.empty())
			addError(L"The document could not be parsed.");
		return res;
	}
	errors.clear(); // a document with errors libxml2 recovered from is still searched
	xmlXPathContextPtr ctx = lib().xmlXPathNewContext(doc);
	// the namespaces as upstream takes them: xmlns:npp='http://notepad-plus-plus.org' xmlns:a="another-namespace"
	static const QRegularExpression nsRx(QStringLiteral("xmlns:([\\w.\\-]+)\\s*=\\s*(['\"])(.*?)\\2"));
	auto it = nsRx.globalMatch(QString::fromStdWString(ns));
	while (it.hasNext()) {
		const auto m = it.next();
		lib().xmlXPathRegisterNs(ctx, X(m.captured(1).toUtf8().constData()), X(m.captured(3).toUtf8().constData()));
	}
	const std::string expr = narrow(xpath);
	xmlXPathObjectPtr obj = lib().xmlXPathEvalExpression(X(expr.c_str()), ctx);
	if (!obj) {
		errors.push_back({ false, 0, 0, 0, L"Error: error on XPath expression, or missing namespace definition." });
	}
	else {
		errors.clear();
		switch (obj->type) {
			case XPATH_NODESET:
				if (obj->nodesetval)
					for (int i = 0; i < obj->nodesetval->nodeNr; ++i)
						res.push_back(describe(obj->nodesetval->nodeTab[i]));
				break;
			case XPATH_BOOLEAN: res.push_back({ L"boolean", L"", obj->boolval ? L"true" : L"false" }); break;
			case XPATH_NUMBER:
			case XPATH_STRING: {
				xmlChar* s = lib().xmlXPathCastToString(obj);
				res.push_back({ obj->type == XPATH_NUMBER ? L"number" : L"string", L"", wide(s) });
				std::free(s); // libxml2's default allocator
				break;
			}
			default: break;
		}
		lib().xmlXPathFreeObject(obj);
	}
	lib().xmlXPathFreeContext(ctx);
	lib().xmlFreeDoc(doc);
	return res;
}

// upstream's parameter parser: key=value key2='value with spaces'
static std::string::size_type getNextParam(std::wstring& str, std::string::size_type startpos, std::wstring* key, std::wstring* val)
{
	std::string::size_type len = str.length();
	if (startpos == std::string::npos || startpos >= len || !key || !val) return std::string::npos;
	std::string::size_type keypos = str.find_first_not_of(L" \t\r\n", startpos);
	if (keypos == std::string::npos || keypos >= len) return std::string::npos;
	if (str.at(keypos) == '=') return std::string::npos;
	std::string::size_type valpos = str.find_first_of(L"=", keypos + 1);
	if (valpos == std::string::npos) return std::string::npos; // NPLX: a key without value
	valpos = str.find_last_not_of(L" =", valpos);
	*key = str.substr(keypos, valpos - keypos + 1);
	valpos = 1 + str.find_first_of(L"=", valpos + 1);
	if (valpos >= len) return std::string::npos;
	if (str.at(valpos) == ' ') valpos = str.find_first_not_of(L" ", valpos);
	if (valpos == std::string::npos || valpos >= len) return std::string::npos;
	std::string::size_type valendpos = valpos;
	if (str.at(valendpos) == '\'') {
		valendpos = str.find_first_of(L"\'", valendpos + 1);
		if (valendpos == std::string::npos) valendpos = len;
		*val = str.substr(valpos + 1, valendpos - valpos - 1);
	}
	else {
		valendpos = str.find_first_of(L" \t\r\n", valendpos);
		if (valendpos == std::string::npos) valendpos = len;
		*val = str.substr(valpos, valendpos - valpos);
	}
	return valendpos;
}

static bool isStylesheet(xmlDocPtr doc)
{
	xmlNodePtr root = lib().xmlDocGetRootElement(doc);
	if (!root || !root->ns || !root->ns->href)
		return false;
	const std::string name = reinterpret_cast<const char*>(root->name);
	return std::string(reinterpret_cast<const char*>(root->ns->href)) == "http://www.w3.org/1999/XSL/Transform"
		&& (name == "stylesheet" || name == "transform");
}

bool LibXml2Wrapper::xslTransform(std::wstring xslfile, XSLTransformResultType* out, std::wstring options, UniMode srcEncoding)
{
	resetErrors();
	if (!lib().ok || !lib().xsltOk) {
		addError(lib().ok ? L"libxslt could not be loaded (libxslt.so.1). Please install libxslt with your distribution's package manager." : lib().error);
		return false;
	}
	ErrorSink sink(this, &errors);
	auto* current = static_cast<xmlDocPtr>(parse(0, sink));
	if (!current) {
		if (errors.empty())
			addError(L"An error occurred during current source loading. Please check source validity. Transformation aborted.");
		return false;
	}
	errors.clear();
	// as upstream: when the current document is the stylesheet, the file is the XML to transform
	const bool currentIsXsl = isStylesheet(current);
	int fileOptions = _options.allowHuge ? XML_PARSE_HUGE : 0;
	xmlDocPtr file = lib().xmlReadFile(narrow(xslfile).c_str(), nullptr, fileOptions);
	if (!file) {
		lib().xmlFreeDoc(current);
		if (errors.empty())
			addError(currentIsXsl ? L"An error occurred during XML loading. Please check XML validity. Transformation aborted."
				: L"An error occurred during XSL loading. Please check XSL validity. Transformation aborted.");
		return false;
	}
	xmlDocPtr xml = currentIsXsl ? file : current;
	xmlDocPtr xsl = currentIsXsl ? current : file;
	xsltStylesheetPtr style = lib().xsltParseStylesheetDoc(xsl); // owns xsl from here
	if (!style) {
		lib().xmlFreeDoc(xsl);
		lib().xmlFreeDoc(xml);
		if (errors.empty())
			addError(L"The XSL stylesheet is not valid. Transformation aborted.");
		return false;
	}
	errors.clear();

	// the parameters, as strings
	std::vector<std::string> keep;
	std::string::size_type i = std::string::npos;
	std::wstring key, val;
	while ((i = getNextParam(options, i + 1, &key, &val)) != std::string::npos) {
		keep.push_back(narrow(key));
		const std::string value = narrow(val);
		keep.push_back(value.find('\'') == std::string::npos ? "'" + value + "'" : "\"" + value + "\"");
	}
	std::vector<const char*> params;
	for (const std::string& s : keep)
		params.push_back(s.c_str());
	params.push_back(nullptr);

	bool ok = false;
	xmlDocPtr result = lib().xsltApplyStylesheet(style, xml, params.data());
	if (result) {
		xmlChar* bytes = nullptr;
		int length = 0;
		if (lib().xsltSaveResultToString(&bytes, &length, result, style) == 0) {
			std::string data = bytes ? std::string(reinterpret_cast<const char*>(bytes), static_cast<size_t>(length)) : std::string();
			std::free(bytes);
			// NPLX: the result always in UTF-8 (the new document's encoding), whatever xsl:output's encoding
			const std::string encoding = style->encoding ? reinterpret_cast<const char*>(style->encoding) : "UTF-8";
			if (QString::fromStdString(encoding).compare(QStringLiteral("UTF-8"), Qt::CaseInsensitive) != 0) {
				QStringDecoder decoder(encoding.c_str());
				if (decoder.isValid())
					data = QString(decoder.decode(QByteArray::fromStdString(data))).toStdString();
			}
			out->data = data;
			out->encoding = UniMode::uniCookie;
			ok = true;
		}
		lib().xmlFreeDoc(result);
	}
	if (!ok && errors.empty())
		addError(L"An error occurred during XSL transformation");
	lib().xsltFreeStylesheet(style);
	lib().xmlFreeDoc(xml);
	(void)srcEncoding;
	return ok;
}
