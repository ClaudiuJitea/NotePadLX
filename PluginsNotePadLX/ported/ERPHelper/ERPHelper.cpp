// NotePadLX rewrite of ERP Helper 1.2.0 by Shannon Whitley (C#, MIT), https://github.com/swhitley/ERPHelper
//
// Utilities for developing Workday® integrations, in one window (Plugins › ERP Helper › Workday):
//  - XSLT: the XML document transformed by the XSLT document in the tab after it (the result in the .xform document
//    after them, made if there is none); "Convert to XSLT": a request wrapped in a stylesheet; XPath: the matching
//    nodes shown as annotations at their lines (and in a new document as an option); close the document;
//  - Studio Files: the files of a Workday Studio workspace matching a filter, as a tree; a double-click opens one;
//  - Web Services: a sample request of a service's operation and version, from Workday's Web Services directory;
//  - API Calls: the document sent to a connection's SOAP API (wrapped in a SOAP envelope with the credentials), to a
//    RaaS URL, to a REST URL (GET, POST, PUT, DELETE with a bearer token) or as a plain GET, the answer in a new
//    document; a sample request; a SOAP wrapper; connections (environment, tenant, user, password) kept in the ini;
//  - Integrations: an integration system got as a Put request, and put back.
//
// NPLX: Saxon-HE (XSLT 3.0, XPath 3.1) is replaced by libxml2 and libxslt (XSLT 1.0 with EXSLT, XPath 1.0) loaded at
// run time, or by Saxon itself when a Saxon command is set (the "Saxon command" box: e.g. "java -jar
// /path/saxon-he.jar", run with -s:, -xsl: and -o:); the saved passwords are kept in the desktop's keyring
// (libsecret) in place of Windows' DPAPI, and are not saved where there is none; the update notification tab is not
// taken over. Settings in <plugins config>/ERPHelper.ini, as upstream.

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDomDocument>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>
#include <libxslt/transform.h>
#include <libxslt/xslt.h>
#include <libxslt/xsltInternals.h>
#include <libxslt/xsltutils.h>

#include <dlfcn.h>

#include <map>
#include <string>

#include "NplxTheme.h"
#include "NplxPluginKit.h"

using nplx::host;

namespace
{
constexpr const char* kName = "ERP Helper";
const QString kWwsUri = QStringLiteral("https://community.workday.com/sites/default/files/file-hosting/productionapi/");
const QString kWwsUrl = kWwsUri + QStringLiteral("index.html");

std::string pluginDir()
{
	Dl_info info{};
	dladdr(reinterpret_cast<void*>(&pluginDir), &info);
	const std::string p = info.dli_fname ? info.dli_fname : "";
	return p.substr(0, p.find_last_of('/'));
}

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

// ------------------------------------------------------------------------------------------------------ settings

nplx::Settings& ini()
{
	static nplx::Settings s("ERPHelper");
	static bool loaded = false;
	if (!loaded)
	{
		s.load();
		loaded = true;
	}
	return s;
}
QString iniGet(const QString& section, const char* key) { return QString::fromStdString(ini().get(section.toStdString().c_str(), key, "")); }
void iniSet(const QString& section, const char* key, const QString& value)
{
	ini().set(section.toStdString().c_str(), key, value.toStdString());
	ini().save();
}
QString connSection(const QString& conn) { return QStringLiteral("Connection.") + conn; }
QString iniPath() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/ERPHelper.ini"); }

// ------------------------------------------------------------------------------------- passwords: the keyring

// libsecret, loaded at run time (the passwords of the connections whose "Save Password" is checked)
struct Keyring
{
	struct Schema
	{
		const char* name;
		int flags;
		struct
		{
			const char* name;
			int type;
		} attributes[32];
		int r[8];
	};
	using Store = int (*)(const Schema*, const char*, const char*, const char*, void*, void**, ...);
	using Lookup = char* (*)(const Schema*, void*, void**, ...);
	using Clear = int (*)(const Schema*, void*, void**, ...);
	using Free = void (*)(char*);
	Store store = nullptr;
	Lookup lookup = nullptr;
	Clear clear = nullptr;
	Free free = nullptr;
	Schema schema{ "org.notepadlx.ERPHelper", 0, { { "connection", 0 }, { nullptr, 0 } }, {} };

	Keyring()
	{
		if (qEnvironmentVariableIsSet("NPLX_NO_KEYRING"))
			return;
		void* h = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
		if (!h)
			return;
		store = reinterpret_cast<Store>(dlsym(h, "secret_password_store_sync"));
		lookup = reinterpret_cast<Lookup>(dlsym(h, "secret_password_lookup_sync"));
		clear = reinterpret_cast<Clear>(dlsym(h, "secret_password_clear_sync"));
		free = reinterpret_cast<Free>(dlsym(h, "secret_password_free"));
	}
	bool ok() const { return store && lookup && clear && free; }
	bool save(const QString& conn, const QString& password)
	{
		if (!ok())
			return false;
		void* error = nullptr;
		const QByteArray c = conn.toUtf8();
		return store(&schema, nullptr, ("ERP Helper: " + c).constData(), password.toUtf8().constData(), nullptr, &error, "connection", c.constData(), nullptr) && !error;
	}
	QString load(const QString& conn)
	{
		if (!ok())
			return QString();
		void* error = nullptr;
		char* p = lookup(&schema, nullptr, &error, "connection", conn.toUtf8().constData(), nullptr);
		const QString r = p ? QString::fromUtf8(p) : QString();
		if (p)
			free(p);
		return r;
	}
	void remove(const QString& conn)
	{
		if (!ok())
			return;
		void* error = nullptr;
		clear(&schema, nullptr, &error, "connection", conn.toUtf8().constData(), nullptr);
	}
};
Keyring& keyring()
{
	static Keyring k;
	return k;
}

// ---------------------------------------------------------------------------------------- libxml2 and libxslt

struct XmlLib
{
	bool ok = false, xsltOk = false;
#define XL_FN(name) decltype(&::name) name = nullptr;
	XL_FN(xmlReadMemory)
	XL_FN(xmlFreeDoc)
	XL_FN(xmlDocGetRootElement)
	XL_FN(xmlXPathNewContext)
	XL_FN(xmlXPathFreeContext)
	XL_FN(xmlXPathRegisterNs)
	XL_FN(xmlXPathEvalExpression)
	XL_FN(xmlXPathFreeObject)
	XL_FN(xmlGetLineNo)
	XL_FN(xmlNodeDump)
	XL_FN(xmlBufferCreate)
	XL_FN(xmlBufferFree)
	XL_FN(xmlBufferContent)
	XL_FN(xmlNodeGetContent)
	XL_FN(xmlSetGenericErrorFunc)
	XL_FN(xsltParseStylesheetDoc)
	XL_FN(xsltApplyStylesheet)
	XL_FN(xsltSaveResultToString)
	XL_FN(xsltFreeStylesheet)
	XL_FN(xsltSetGenericErrorFunc)
#undef XL_FN
	void (*xmlFreeFn)(void*) = nullptr;
	QString errors;

	XmlLib()
	{
		void* xml = nullptr;
		for (const char* n : { "libxml2.so.16", "libxml2.so.2", "libxml2.so" })
			if ((xml = dlopen(n, RTLD_NOW | RTLD_LOCAL)))
				break;
		if (!xml)
			return;
#define XL_LOAD(h, name) name = reinterpret_cast<decltype(name)>(dlsym(h, #name));
		XL_LOAD(xml, xmlReadMemory)
		XL_LOAD(xml, xmlFreeDoc)
		XL_LOAD(xml, xmlDocGetRootElement)
		XL_LOAD(xml, xmlXPathNewContext)
		XL_LOAD(xml, xmlXPathFreeContext)
		XL_LOAD(xml, xmlXPathRegisterNs)
		XL_LOAD(xml, xmlXPathEvalExpression)
		XL_LOAD(xml, xmlXPathFreeObject)
		XL_LOAD(xml, xmlGetLineNo)
		XL_LOAD(xml, xmlNodeDump)
		XL_LOAD(xml, xmlBufferCreate)
		XL_LOAD(xml, xmlBufferFree)
		XL_LOAD(xml, xmlBufferContent)
		XL_LOAD(xml, xmlNodeGetContent)
		XL_LOAD(xml, xmlSetGenericErrorFunc)
		if (auto** f = reinterpret_cast<void (**)(void*)>(dlsym(xml, "xmlFree")))
			xmlFreeFn = *f;
		ok = xmlReadMemory && xmlFreeDoc && xmlXPathNewContext && xmlXPathEvalExpression && xmlGetLineNo && xmlNodeDump && xmlBufferCreate && xmlFreeFn;
		void* xslt = nullptr;
		for (const char* n : { "libxslt.so.1", "libxslt.so" })
			if ((xslt = dlopen(n, RTLD_NOW | RTLD_LOCAL)))
				break;
		if (xslt)
		{
			XL_LOAD(xslt, xsltParseStylesheetDoc)
			XL_LOAD(xslt, xsltApplyStylesheet)
			XL_LOAD(xslt, xsltSaveResultToString)
			XL_LOAD(xslt, xsltFreeStylesheet)
			XL_LOAD(xslt, xsltSetGenericErrorFunc)
			xsltOk = xsltParseStylesheetDoc && xsltApplyStylesheet && xsltSaveResultToString && xsltFreeStylesheet;
			if (void* exslt = dlopen("libexslt.so.0", RTLD_NOW | RTLD_LOCAL))
				if (auto reg = reinterpret_cast<int (*)()>(dlsym(exslt, "exsltRegisterAll")))
					reg();
		}
#undef XL_LOAD
	}

	static void collect(void* ctx, const char* fmt, ...)
	{
		char buf[2048];
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(buf, sizeof buf, fmt, ap);
		va_end(ap);
		static_cast<XmlLib*>(ctx)->errors += QString::fromUtf8(buf);
	}
	void captureErrors()
	{
		errors.clear();
		if (xmlSetGenericErrorFunc)
			xmlSetGenericErrorFunc(this, reinterpret_cast<xmlGenericErrorFunc>(&XmlLib::collect));
		if (xsltSetGenericErrorFunc)
			xsltSetGenericErrorFunc(this, reinterpret_cast<xmlGenericErrorFunc>(&XmlLib::collect));
	}
	xmlDocPtr parse(const QByteArray& data, const char* name)
	{
		return xmlReadMemory(data.constData(), static_cast<int>(data.size()), name, nullptr, XML_PARSE_NONET);
	}
};
XmlLib& xmlLib()
{
	static XmlLib l;
	return l;
}

struct Error
{
	QString message;
};

// the namespace declarations that repeat one in scope removed (Qt's DOM writes them on every element)
void dropRedundantNs(QDomElement e, QHash<QString, QString> scope)
{
	const QDomNamedNodeMap attrs = e.attributes();
	QStringList redundant;
	for (int i = 0; i < attrs.count(); ++i)
	{
		const QDomAttr a = attrs.item(i).toAttr();
		if (a.name() == QLatin1String("xmlns") || a.name().startsWith(QLatin1String("xmlns:")))
		{
			if (scope.contains(a.name()) && scope.value(a.name()) == a.value())
				redundant << a.name();
			else
				scope.insert(a.name(), a.value());
		}
	}
	for (const QString& n : redundant)
		e.removeAttribute(n);
	for (QDomElement c = e.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
		dropRedundantNs(c, scope);
}

// an XML document indented (by Qt's DOM), or as it is when it is not well-formed
QString pretty(const QString& xml)
{
	QDomDocument doc;
	if (!doc.setContent(xml))
		return xml;
	dropRedundantNs(doc.documentElement(), {});
	QString s = doc.toString(2);
	if (s.startsWith(QLatin1String("<?xml")))
		s = s.mid(s.indexOf(QLatin1Char('\n')) + 1);
	return s.trimmed();
}

QString declaration(const QString& version = QStringLiteral("1.0"), const QString& encoding = QStringLiteral("UTF-8"), const QString& standalone = QString())
{
	QString d = QStringLiteral("<?xml version=\"%1\" encoding=\"%2\"").arg(version, encoding);
	if (!standalone.isEmpty())
		d += QStringLiteral(" standalone=\"%1\"").arg(standalone);
	return d + QStringLiteral("?>\n");
}

// upstream SaxonXForm.TransformXml: the result indented, with the stylesheet's xsl:output declaration
QString transformXml(const QString& xmlData, const QString& xslData, const QString& saxonCommand)
{
	QString xml;
	if (!saxonCommand.trimmed().isEmpty())
	{
		QTemporaryDir dir;
		const QString in = dir.filePath(QStringLiteral("in.xml")), xsl = dir.filePath(QStringLiteral("t.xsl")), out = dir.filePath(QStringLiteral("out.xml"));
		for (const auto& [file, data] : { std::pair{ in, xmlData }, std::pair{ xsl, xslData } })
		{
			QFile f(file);
			if (!f.open(QIODevice::WriteOnly))
				throw Error{ QStringLiteral("Could not write ") + file };
			f.write(data.toUtf8());
		}
		QStringList args = QProcess::splitCommand(saxonCommand);
		const QString program = args.takeFirst();
		args << QStringLiteral("-s:") + in << QStringLiteral("-xsl:") + xsl << QStringLiteral("-o:") + out;
		QProcess p;
		p.start(program, args);
		if (!p.waitForStarted(10000))
			throw Error{ QStringLiteral("Could not start the Saxon command: ") + p.errorString() };
		p.waitForFinished(120000);
		if (p.exitCode() != 0)
			throw Error{ QString::fromUtf8(p.readAllStandardError()).trimmed() };
		QFile f(out);
		if (!f.open(QIODevice::ReadOnly))
			throw Error{ QStringLiteral("Saxon wrote no result.") };
		xml = QString::fromUtf8(f.readAll());
	}
	else
	{
		XmlLib& l = xmlLib();
		if (!l.ok || !l.xsltOk)
			throw Error{ QStringLiteral("libxslt could not be loaded (libxml2, libxslt). Please install them, or set a Saxon command.") };
		l.captureErrors();
		xmlDocPtr doc = l.parse(xmlData.toUtf8(), "input.xml");
		if (!doc)
			throw Error{ QStringLiteral("The XML document is not well-formed.\n") + l.errors };
		xmlDocPtr styleDoc = l.parse(xslData.toUtf8(), "stylesheet.xsl");
		if (!styleDoc)
		{
			l.xmlFreeDoc(doc);
			throw Error{ QStringLiteral("The XSLT document is not well-formed.\n") + l.errors };
		}
		xsltStylesheetPtr style = l.xsltParseStylesheetDoc(styleDoc); // owns styleDoc
		if (!style)
		{
			l.xmlFreeDoc(styleDoc);
			l.xmlFreeDoc(doc);
			throw Error{ QStringLiteral("The XSLT stylesheet could not be compiled.\n") + l.errors };
		}
		xmlDocPtr res = l.xsltApplyStylesheet(style, doc, nullptr);
		if (!res)
		{
			l.xsltFreeStylesheet(style);
			l.xmlFreeDoc(doc);
			throw Error{ QStringLiteral("The transformation failed.\n") + l.errors };
		}
		xmlChar* out = nullptr;
		int len = 0;
		l.xsltSaveResultToString(&out, &len, res, style);
		xml = out ? QString::fromUtf8(reinterpret_cast<const char*>(out), len) : QString();
		if (out)
			l.xmlFreeFn(out);
		l.xmlFreeDoc(res);
		l.xsltFreeStylesheet(style);
		l.xmlFreeDoc(doc);
		if (xml.startsWith(QLatin1String("<?xml")))
			xml = xml.mid(xml.indexOf(QLatin1String("?>")) + 2).trimmed();
	}
	xml = pretty(xml);
	// the XML declaration
	QString decl = declaration();
	QDomDocument xslt;
	if (xslt.setContent(xslData, QDomDocument::ParseOption::UseNamespaceProcessing))
	{
		const QDomElement output = xslt.documentElement().firstChildElement(QStringLiteral("output"));
		if (!output.isNull() && output.namespaceURI() == QLatin1String("http://www.w3.org/1999/XSL/Transform"))
		{
			decl = declaration(output.attribute(QStringLiteral("version"), QStringLiteral("1.0")), output.attribute(QStringLiteral("encoding"), QStringLiteral("UTF-8")),
				output.attribute(QStringLiteral("standalone")));
			if (output.attribute(QStringLiteral("omit-xml-declaration")) == QLatin1String("yes"))
				decl.clear();
			if (output.hasAttribute(QStringLiteral("method")) && output.attribute(QStringLiteral("method")) != QLatin1String("xml"))
				decl.clear();
		}
	}
	if (xml.startsWith(QLatin1String("<?")))
		decl.clear();
	return decl + xml;
}

// upstream SaxonXForm.XPath: the matching nodes by line (0-based); the document's namespaces declared by their prefix
std::map<int, QString> xpath(const QString& xmlData, const QString& expr)
{
	XmlLib& l = xmlLib();
	if (!l.ok)
		throw Error{ QStringLiteral("libxml2 could not be loaded. Please install it.") };
	l.captureErrors();
	xmlDocPtr doc = l.parse(xmlData.toUtf8(), "document.xml");
	if (!doc)
		throw Error{ QStringLiteral("The XML document is not well-formed.\n") + l.errors };
	xmlXPathContextPtr ctx = l.xmlXPathNewContext(doc);
	// the namespaces declared in the document
	QDomDocument dom;
	dom.setContent(xmlData);
	static const QRegularExpression nsDecl(QStringLiteral("xmlns:([\\w.-]+)\\s*=\\s*[\"']([^\"']*)[\"']"));
	for (auto it = nsDecl.globalMatch(xmlData); it.hasNext();)
	{
		const auto m = it.next();
		l.xmlXPathRegisterNs(ctx, reinterpret_cast<const xmlChar*>(m.captured(1).toUtf8().constData()), reinterpret_cast<const xmlChar*>(m.captured(2).toUtf8().constData()));
	}
	xmlXPathObjectPtr obj = l.xmlXPathEvalExpression(reinterpret_cast<const xmlChar*>(expr.toUtf8().constData()), ctx);
	std::map<int, QString> lines;
	if (!obj)
	{
		l.xmlXPathFreeContext(ctx);
		l.xmlFreeDoc(doc);
		throw Error{ QStringLiteral("The XPath expression is not valid.\n") + l.errors };
	}
	if (obj->type == XPATH_NODESET && obj->nodesetval)
		for (int i = 0; i < obj->nodesetval->nodeNr; ++i)
		{
			xmlNodePtr node = obj->nodesetval->nodeTab[i];
			const long line = l.xmlGetLineNo(node);
			xmlBufferPtr buf = l.xmlBufferCreate();
			l.xmlNodeDump(buf, doc, node, 0, 0);
			const QString text = QString::fromUtf8(reinterpret_cast<const char*>(l.xmlBufferContent(buf)));
			l.xmlBufferFree(buf);
			if (line > 0 && !lines.count(static_cast<int>(line - 1)))
				lines[static_cast<int>(line - 1)] = text;
		}
	l.xmlXPathFreeObject(obj);
	l.xmlXPathFreeContext(ctx);
	l.xmlFreeDoc(doc);
	return lines;
}

// the request element of a document: the first child of a Body element, or the document element
QDomElement requestElement(const QDomDocument& doc)
{
	const QDomNodeList all = doc.elementsByTagName(QStringLiteral("*"));
	std::function<QDomElement(const QDomElement&)> findBody = [&](const QDomElement& e) -> QDomElement {
		if (e.localName() == QLatin1String("Body") || e.tagName().endsWith(QLatin1String(":Body")) || e.tagName() == QLatin1String("Body"))
			return e;
		for (QDomElement c = e.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
		{
			const QDomElement b = findBody(c);
			if (!b.isNull())
				return b;
		}
		return QDomElement();
	};
	Q_UNUSED(all);
	const QDomElement body = findBody(doc.documentElement());
	return body.isNull() ? doc.documentElement() : body.firstChildElement();
}

// upstream WDWebService.WrapSOAP: the request in a SOAP envelope with a WS-Security user name token
QString wrapSoap(const QString& username, const QString& password, const QString& xmlBody)
{
	QDomDocument src;
	if (!src.setContent(xmlBody, QDomDocument::ParseOption::UseNamespaceProcessing))
		throw Error{ QStringLiteral("The XML is not well-formed. Please ensure that an xml declaration (<?xml...) is included.") };
	const QDomElement request = requestElement(src);
	if (request.isNull())
		throw Error{ QStringLiteral("The XML is not well-formed. Please ensure that an xml declaration (<?xml...) is included.") };
	const QString nsEnv = QStringLiteral("http://schemas.xmlsoap.org/soap/envelope/");
	const QString nsWsse = QStringLiteral("http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd");
	QDomDocument doc;
	QDomElement env = doc.createElement(QStringLiteral("xsd:Envelope"));
	env.setAttribute(QStringLiteral("xmlns:xsd"), nsEnv);
	QDomElement header = doc.createElement(QStringLiteral("xsd:Header"));
	QDomElement sec = doc.createElement(QStringLiteral("wsse:Security"));
	sec.setAttribute(QStringLiteral("xmlns:wsse"), nsWsse);
	QDomElement token = doc.createElement(QStringLiteral("wsse:UsernameToken"));
	QDomElement user = doc.createElement(QStringLiteral("wsse:Username"));
	QDomElement pass = doc.createElement(QStringLiteral("wsse:Password"));
	user.appendChild(doc.createTextNode(username));
	pass.appendChild(doc.createTextNode(password));
	pass.setAttribute(QStringLiteral("Type"), QStringLiteral("http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-username-token-profile-1.0#PasswordText"));
	token.appendChild(user);
	token.appendChild(pass);
	sec.appendChild(token);
	header.appendChild(sec);
	QDomElement body = doc.createElement(QStringLiteral("env:Body"));
	body.setAttribute(QStringLiteral("xmlns:env"), nsEnv);
	body.appendChild(doc.importNode(request, true));
	env.appendChild(header);
	env.appendChild(body);
	doc.appendChild(env);
	return declaration() + pretty(doc.toString());
}

// upstream WDXMLSample.WrapXSLT: a request in a stylesheet that makes one for each report entry
QString wrapXslt(const QString& xmlRequest)
{
	QDomDocument src;
	if (!src.setContent(xmlRequest, QDomDocument::ParseOption::UseNamespaceProcessing))
		throw Error{ QStringLiteral("The XML is not well-formed.") };
	if (src.documentElement().localName() == QLatin1String("stylesheet"))
		throw Error{ QStringLiteral("An XSLT stylesheet already exists in the document.") };
	const QString nsXsl = QStringLiteral("http://www.w3.org/1999/XSL/Transform");
	const QString nsEnv = QStringLiteral("http://schemas.xmlsoap.org/soap/envelope/");
	QDomDocument doc;
	QDomElement stylesheet = doc.createElement(QStringLiteral("xsl:stylesheet"));
	stylesheet.setAttribute(QStringLiteral("xmlns:xsl"), nsXsl);
	stylesheet.setAttribute(QStringLiteral("xmlns:wd"), QStringLiteral("urn:com.workday/bsvc"));
	stylesheet.setAttribute(QStringLiteral("version"), QStringLiteral("2.0"));
	stylesheet.appendChild(doc.createComment(QStringLiteral(" Helpers:  \n<xsl:value-of select=\"\" /> \n<xsl:param name=\"\" select=\"\" /> \n"
															  "<xsl:variable name=\"\" select=\"\" />\n<xsl:value-of select=\"format-date(current-date(), '[Y0001]-[M01]-[D01]')\" />\n")));
	QDomElement tmpl = doc.createElement(QStringLiteral("xsl:template"));
	tmpl.setAttribute(QStringLiteral("match"), QStringLiteral("/"));
	QDomElement env = doc.createElement(QStringLiteral("env:Envelope"));
	env.setAttribute(QStringLiteral("xmlns:env"), nsEnv);
	env.setAttribute(QStringLiteral("xmlns:xsd"), QStringLiteral("http://www.w3.org/2001/XMLSchema"));
	QDomElement body = doc.createElement(QStringLiteral("Body"));
	QDomElement forEach = doc.createElement(QStringLiteral("xsl:for-each"));
	forEach.setAttribute(QStringLiteral("select"), QStringLiteral("wd:Report_Data/wd:Report_Entry"));
	forEach.appendChild(doc.importNode(src.documentElement(), true));
	body.appendChild(forEach);
	env.appendChild(body);
	tmpl.appendChild(env);
	stylesheet.appendChild(tmpl);
	doc.appendChild(stylesheet);
	return declaration() + pretty(doc.toString());
}

QString escapeXml(QString s) { return s.toHtmlEscaped(); }

// ---------------------------------------------------------------------------------------------------- network

struct Reply
{
	int status = 0;
	QByteArray body;
	QString error;
};

Reply request(const QString& url, const QByteArray& method, const QByteArray& data, const QList<std::pair<QByteArray, QByteArray>>& headers,
	const QString& user = QString(), const QString& password = QString())
{
	static QNetworkAccessManager* nam = new QNetworkAccessManager(qApp);
	QNetworkRequest req{ QUrl(url) };
	req.setTransferTimeout(120000);
	for (const auto& [k, v] : headers)
		req.setRawHeader(k, v);
	if (!user.isEmpty())
		req.setRawHeader("Authorization", "Basic " + (user + QLatin1Char(':') + password).toUtf8().toBase64());
	QNetworkReply* r = nam->sendCustomRequest(req, method, data);
	QEventLoop loop;
	QObject::connect(r, &QNetworkReply::finished, &loop, &QEventLoop::quit);
	QApplication::setOverrideCursor(Qt::WaitCursor);
	loop.exec();
	QApplication::restoreOverrideCursor();
	Reply out;
	out.status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	out.body = r->readAll();
	if (r->error() != QNetworkReply::NoError)
		out.error = r->errorString();
	r->deleteLater();
	return out;
}

QString download(const QString& url)
{
	const Reply r = request(url, "GET", {}, {});
	if (!r.error.isEmpty())
		throw Error{ r.error };
	return QString::fromUtf8(r.body);
}

// upstream WDWebService.CallAPI: the response indented, or the error with the server's answer
QString callSoap(const QString& username, const QString& password, const QString& url, const QString& xmlData)
{
	const Reply r = request(url, "POST", wrapSoap(username, password, xmlData).toUtf8(), { { "Content-Type", "text/xml; charset=utf-8" } }, username, password);
	if (!r.error.isEmpty())
		return r.error + QLatin1Char('\n') + pretty(QString::fromUtf8(r.body));
	return declaration() + pretty(QString::fromUtf8(r.body)) + QLatin1Char('\n');
}

// upstream WDWebService.CallRest
QString callRest(const QString& tenant, const QString& username, const QString& password, const QString& token, const QString& url, const QString& method, QString data)
{
	QList<std::pair<QByteArray, QByteArray>> headers;
	QString user;
	if (!username.isEmpty())
	{
		user = username + QLatin1Char('@') + tenant;
		headers << std::pair<QByteArray, QByteArray>{ "X-Originator", "Studio" } << std::pair<QByteArray, QByteArray>{ "X-Tenant", tenant.toUtf8() };
	}
	if (!token.isEmpty())
		headers << std::pair<QByteArray, QByteArray>{ "Authorization", "Bearer " + token.toUtf8() };
	if (method == QLatin1String("DELETE"))
		data.clear();
	const Reply r = request(url, method.toUtf8(), method == QLatin1String("GET") ? QByteArray() : data.toUtf8(), headers, user, password);
	if (!r.error.isEmpty())
		throw Error{ r.error + QLatin1Char('\n') + QString::fromUtf8(r.body) };
	return QString::fromUtf8(r.body);
}

// upstream WDWebService.GetServiceURL
QString serviceUrl(const QString& envUrl, const QString& tenant, const QString& username, const QString& password)
{
	const Reply r = request(envUrl + QStringLiteral("/cc-cloud-master/service-gateway"), "GET", {}, {}, username + QLatin1Char('@') + tenant, password);
	if (!r.error.isEmpty())
		throw Error{ r.error };
	return QString::fromUtf8(r.body).trimmed();
}

// the Workday environments (name -> https://<e2-endpoint>/ccx)
QList<std::pair<QString, QString>> environments()
{
	QList<std::pair<QString, QString>> out;
	QFile f(QString::fromStdString(pluginDir()) + QStringLiteral("/WDEnvironments.xml"));
	QDomDocument doc;
	if (f.open(QIODevice::ReadOnly) && doc.setContent(f.readAll()))
		for (QDomElement e = doc.documentElement().firstChildElement(QStringLiteral("env")); !e.isNull(); e = e.nextSiblingElement(QStringLiteral("env")))
			out << std::pair{ e.attribute(QStringLiteral("name")), QStringLiteral("https://") + e.firstChildElement(QStringLiteral("e2-endpoint")).text() + QStringLiteral("/ccx") };
	return out;
}

// ------------------------------------------------------------------------------------------- editor helpers

QString allText()
{
	const std::string t = host().text();
	return QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
}

void setText(const QString& text)
{
	const QByteArray b = text.toUtf8();
	host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(b.constData()));
}

void setXml(const QString& xml)
{
	setText(xml);
	host().npp(NPPM_MENUCOMMAND, 0, IDM_LANG_XML);
}

void fileNew() { host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW); }

void annotate(const std::map<int, QString>& lines)
{
	host().sci(SCI_ANNOTATIONCLEARALL);
	for (const auto& [line, text] : lines)
	{
		host().sci(SCI_GOTOLINE, static_cast<WPARAM>(line));
		host().sci(SCI_ANNOTATIONSETTEXT, static_cast<WPARAM>(line), reinterpret_cast<LPARAM>(text.toUtf8().constData()));
		host().sci(SCI_ANNOTATIONSETSTYLE, static_cast<WPARAM>(line), 10);
	}
	host().sci(SCI_ANNOTATIONSETVISIBLE, ANNOTATION_BOXED);
}

// the open documents' paths in tab order (the main view, then the other)
QStringList openedFiles()
{
	QStringList out;
	for (int view : { MAIN_VIEW, SUB_VIEW })
	{
		const int n = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
		for (int i = 0; i < n; ++i)
		{
			const LRESULT id = host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(i), view);
			if (id)
				out << QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(id)));
		}
	}
	return out;
}

void switchTo(const QString& path)
{
	const std::wstring w = nplx::widen(path.toStdString());
	host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str()));
}

bool currentIsXml()
{
	int lang = 0;
	host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
	return lang == L_XML;
}

// --------------------------------------------------------------------------------------------- connections

class ConnectionsDialog : public QDialog
{
public:
	QListWidget* list;
	QLineEdit *name, *tenant, *username, *password;
	QComboBox* env;
	QLabel* url;
	QCheckBox* savePassword;
	QString selected, sessionPassword;

	explicit ConnectionsDialog(QWidget* parent, const QString& current) : QDialog(parent)
	{
		setObjectName(QStringLiteral("ERPHelperConnections"));
		setWindowTitle(QStringLiteral("Connections"));
		auto* layout = new QHBoxLayout(this);
		auto* left = new QVBoxLayout;
		left->addWidget(new QLabel(QStringLiteral("Connections")));
		list = new QListWidget(this);
		list->setObjectName(QStringLiteral("connections"));
		left->addWidget(list, 1);
		layout->addLayout(left);
		auto* right = new QVBoxLayout;
		auto* form = new QFormLayout;
		name = new QLineEdit(this);
		name->setObjectName(QStringLiteral("name"));
		name->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[A-Za-z0-9]*")), name));
		env = new QComboBox(this);
		env->setObjectName(QStringLiteral("environment"));
		for (const auto& [n, u] : environments())
			env->addItem(n, u);
		env->setCurrentIndex(-1);
		url = new QLabel(this);
		url->setObjectName(QStringLiteral("url"));
		url->setTextInteractionFlags(Qt::TextSelectableByMouse);
		tenant = new QLineEdit(this);
		tenant->setObjectName(QStringLiteral("tenant"));
		username = new QLineEdit(this);
		username->setObjectName(QStringLiteral("username"));
		password = new QLineEdit(this);
		password->setObjectName(QStringLiteral("password"));
		password->setEchoMode(QLineEdit::Password);
		savePassword = new QCheckBox(QStringLiteral("Save Password"), this);
		savePassword->setObjectName(QStringLiteral("savePassword"));
		savePassword->setToolTip(keyring().ok() ? QStringLiteral("The password is saved in the desktop's keyring.")
												: QStringLiteral("No keyring (libsecret) was found: the password is kept until NotePadLX is closed."));
		form->addRow(QStringLiteral("Name"), name);
		form->addRow(QStringLiteral("Environment"), env);
		form->addRow(QStringLiteral("URL"), url);
		form->addRow(QStringLiteral("Tenant"), tenant);
		form->addRow(QStringLiteral("Username"), username);
		form->addRow(QStringLiteral("Password"), password);
		form->addRow(savePassword);
		right->addLayout(form);
		auto* buttons = new QHBoxLayout;
		auto add = [&](const char* text, const char* id, auto fn) {
			auto* b = new QPushButton(QString::fromLatin1(text), this);
			b->setObjectName(QString::fromLatin1(id));
			connect(b, &QPushButton::clicked, this, fn);
			buttons->addWidget(b);
		};
		add("New", "new", [this] { clearForm(); });
		add("Save", "save", [this] { save(); });
		add("Delete", "delete", [this] { remove(); });
		add("Test", "test", [this] { test(); });
		add("Close", "close", [this] { accept(); });
		right->addLayout(buttons);
		auto* settings = new QPushButton(QStringLiteral("View Configuration File"), this);
		connect(settings, &QPushButton::clicked, this, [this] {
			host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(iniPath().toUtf8().constData()));
			accept();
		});
		right->addWidget(settings);
		layout->addLayout(right, 1);
		connect(env, &QComboBox::currentIndexChanged, this, [this] { url->setText(env->currentData().toString()); });
		connect(list, &QListWidget::currentRowChanged, this, [this] { showSelected(); });
		for (const QString& c : iniGet(QStringLiteral("Connections"), "Names").split(QLatin1Char(','), Qt::SkipEmptyParts))
			list->addItem(c);
		const auto found = list->findItems(current, Qt::MatchExactly);
		if (!found.isEmpty())
			list->setCurrentItem(found.first());
	}

	void clearForm()
	{
		list->setCurrentRow(-1);
		name->clear();
		name->setEnabled(true);
		env->setCurrentIndex(-1);
		url->clear();
		tenant->clear();
		username->clear();
		password->clear();
		savePassword->setChecked(false);
		sessionPassword.clear();
	}

	void showSelected()
	{
		if (!list->currentItem())
			return;
		const QString c = list->currentItem()->text();
		selected = c;
		name->setText(c);
		name->setEnabled(false);
		env->setCurrentIndex(env->findText(iniGet(connSection(c), "Environment")));
		url->setText(iniGet(connSection(c), "URL"));
		tenant->setText(iniGet(connSection(c), "Tenant"));
		username->setText(iniGet(connSection(c), "Username"));
		savePassword->setChecked(iniGet(connSection(c), "SavePassword").compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
		password->setText(savePassword->isChecked() ? keyring().load(c) : sessionPasswords().value(c));
		sessionPassword = password->text();
	}

	static QHash<QString, QString>& sessionPasswords()
	{
		static QHash<QString, QString> h;
		return h;
	}

	QString names() const
	{
		QStringList n;
		for (int i = 0; i < list->count(); ++i)
			n << list->item(i)->text();
		return n.join(QLatin1Char(','));
	}

	void save()
	{
		const QString c = name->text();
		if (c.isEmpty())
			return nplx::messageBox("Connections", "Name is required.", true);
		if (env->currentIndex() < 0)
			return nplx::messageBox("Connections", "An environment URL must be selected.", true);
		if (list->findItems(c, Qt::MatchExactly).isEmpty())
		{
			if (names().size() + c.size() + 1 > 500)
				return nplx::messageBox("Connections", "List of all names cannot exceed 500 characters.", true);
			list->addItem(c);
			iniSet(QStringLiteral("Connections"), "Names", names());
		}
		name->setEnabled(false);
		selected = c;
		iniSet(connSection(c), "Environment", env->currentText());
		iniSet(connSection(c), "Tenant", tenant->text());
		iniSet(connSection(c), "Username", username->text());
		iniSet(connSection(c), "SavePassword", savePassword->isChecked() ? QStringLiteral("True") : QStringLiteral("False"));
		sessionPasswords()[c] = password->text();
		sessionPassword = password->text();
		if (savePassword->isChecked())
			keyring().save(c, password->text());
		else
			keyring().remove(c);
		if (!tenant->text().isEmpty() && !username->text().isEmpty() && !password->text().isEmpty())
		{
			try
			{
				const QString u = serviceUrl(env->currentData().toString(), tenant->text(), username->text(), password->text()) + QLatin1Char('/') + tenant->text() + QLatin1Char('/');
				iniSet(connSection(c), "URL", u);
				url->setText(u);
			}
			catch (const Error& e)
			{
				nplx::messageBox("Connections", ("The service URL could not be found: " + e.message).toStdString(), true);
			}
		}
	}

	void remove()
	{
		if (!list->currentItem())
			return;
		const QString c = list->currentItem()->text();
		if (!nplx::askYesNo("Delete Connection", ("Delete the connection '" + c + "'?").toStdString()))
			return;
		ini().removeSection(connSection(c).toStdString().c_str());
		keyring().remove(c);
		delete list->takeItem(list->currentRow());
		iniSet(QStringLiteral("Connections"), "Names", names());
		clearForm();
		selected.clear();
	}

	void test()
	{
		try
		{
			const QString u = serviceUrl(env->currentData().toString(), tenant->text(), username->text(), password->text());
			if (!u.startsWith(QLatin1String("http")))
				throw Error{ QStringLiteral("Data returned: ") + u.left(30) };
			url->setText(u + QLatin1Char('/') + tenant->text() + QLatin1Char('/'));
			nplx::messageBox("Connection Test", "Success");
		}
		catch (const Error& e)
		{
			nplx::messageBox("Connection Test", e.message.toStdString(), true);
		}
	}
};

// ------------------------------------------------------------------------------------------------ the window

const char* const kSampleGetWorkers = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
									  "<wd:Get_Workers_Request xmlns:wd=\"urn:com.workday/bsvc\" wd:version=\"{0}\">\n"
									  "\t<wd:Request_References wd:Ignore_Invalid_References=\"true\" wd:Skip_Non_Existing_Instances=\"true\">\n"
									  "\t\t<wd:Worker_Reference>\n\t\t\t<wd:ID wd:type=\"Employee_ID\">{Employee ID}</wd:ID>\n\t\t</wd:Worker_Reference>\n"
									  "\t</wd:Request_References>\n</wd:Get_Workers_Request>";
const char* const kIntSysGet = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
							   "<bsvc:Get_Integration_Systems_Request bsvc:version=\"v36.0\" xmlns:bsvc=\"urn:com.workday/bsvc\">\n"
							   "\t<bsvc:Request_References>\n\t\t<bsvc:Integration_System_Reference>\n"
							   "\t\t\t<bsvc:ID bsvc:type=\"Integration_System_ID\">{Integration_System_ID}</bsvc:ID>\n"
							   "\t\t</bsvc:Integration_System_Reference>\n\t</bsvc:Request_References>\n</bsvc:Get_Integration_Systems_Request>";

class MainForm : public QDialog
{
public:
	QTabWidget* tabs;
	// XSLT
	QLineEdit *xpathEdit, *saxon;
	QCheckBox* xpathNewWindow;
	QLabel* warning;
	// Studio files
	QLineEdit *workspace, *filter;
	QTreeWidget* files;
	// Web services
	QComboBox *wws1, *operation;
	QLineEdit* version1;
	// API calls
	QComboBox *connection, *wws2;
	QLineEdit *tenant, *username, *version2, *restUrl, *token, *intSysId;
	QLabel* apiUrl;
	QRadioButton *soap, *raas, *rest, *basicGet;
	QRadioButton *get, *post, *put, *del;
	QWidget *soapRow, *restRow, *restActions, *tokenRow;
	QMap<QString, QString> services; // xsd URL -> service name
	QString verDefault;

	MainForm() : QDialog(mainWindow())
	{
		setObjectName(QStringLiteral("ERPHelperWorkday"));
		setWindowTitle(QStringLiteral("ERP Helper - Workday"));
		setModal(false);
		resize(620, 560);
		auto* layout = new QVBoxLayout(this);
		tabs = new QTabWidget(this);
		tabs->setObjectName(QStringLiteral("tabs"));
		layout->addWidget(tabs);
		warning = new QLabel(this);
		warning->setObjectName(QStringLiteral("warning"));
		warning->setStyleSheet(nplx::textColorSheet(nplx::errorColor()));
		layout->addWidget(warning);
		buildXslt();
		buildStudio();
		buildWebServices();
		buildApiCalls();
		buildIntegrations();
		loadServices();
		const QString tab = iniGet(QStringLiteral("State"), "tabControl");
		for (int i = 0; i < tabs->count(); ++i)
			if (tabs->widget(i)->objectName() == tab)
				tabs->setCurrentIndex(i);
		connect(tabs, &QTabWidget::currentChanged, this, [this](int i) { iniSet(QStringLiteral("State"), "tabControl", tabs->widget(i)->objectName()); });
	}

	void warn(const QString& text)
	{
		warning->setText(text);
		QTimer::singleShot(4000, warning, [w = QPointer<QLabel>(warning)] {
			if (w)
				w->clear();
		});
	}

	QPushButton* button(QWidget* parent, const char* text, const char* id, std::function<void()> fn)
	{
		auto* b = new QPushButton(QString::fromLatin1(text), parent);
		b->setObjectName(QString::fromLatin1(id));
		connect(b, &QPushButton::clicked, this, [this, fn] {
			try
			{
				fn();
			}
			catch (const Error& e)
			{
				QMessageBox::critical(this, QString::fromLatin1(kName), e.message);
			}
		});
		return b;
	}

	void buildXslt()
	{
		auto* page = new QWidget;
		page->setObjectName(QStringLiteral("tabXForm"));
		auto* l = new QVBoxLayout(page);
		auto* title = new QLabel(QStringLiteral("<b>Transform an XML file using XSLT</b>"));
		l->addWidget(title);
		auto* inst = new QLabel(QStringLiteral("1. Open the XML and XSLT documents.\n2. Position the tabs as shown (XML, XSLT).\n3. Select the XML or XSLT document tab.\n"
											  "4. Click the 'Transform' button.\n\n- Tab order is important.\n- Tab names are not considered."));
		l->addWidget(inst);
		auto* row = new QHBoxLayout;
		row->addWidget(button(page, "Transform", "transform", [this] { transform(); }));
		row->addWidget(button(page, "Convert to XSLT", "convertToXslt", [] {
			const QString xml = allText();
			const QString wrapped = wrapXslt(xml);
			fileNew();
			setXml(wrapped + QLatin1Char('\n'));
		}));
		row->addWidget(button(page, "Close Document", "closeDocument", [] { host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_CLOSE); }));
		row->addStretch(1);
		l->addLayout(row);
		auto* saxRow = new QFormLayout;
		saxon = new QLineEdit(iniGet(QStringLiteral("XSLT"), "SaxonCommand"));
		saxon->setObjectName(QStringLiteral("saxon"));
		saxon->setPlaceholderText(QStringLiteral("empty: libxslt (XSLT 1.0); e.g. java -jar /opt/saxon/saxon-he.jar"));
		connect(saxon, &QLineEdit::editingFinished, this, [this] { iniSet(QStringLiteral("XSLT"), "SaxonCommand", saxon->text()); });
		saxRow->addRow(QStringLiteral("Saxon command"), saxon);
		l->addLayout(saxRow);
		auto* xp = new QHBoxLayout;
		xp->addWidget(new QLabel(QStringLiteral("XPath")));
		xpathEdit = new QLineEdit;
		xpathEdit->setObjectName(QStringLiteral("xpath"));
		xp->addWidget(xpathEdit, 1);
		xp->addWidget(button(page, "Go", "xpathGo", [this] { runXPath(); }));
		connect(xpathEdit, &QLineEdit::returnPressed, this, [this] {
			try
			{
				runXPath();
			}
			catch (const Error& e)
			{
				QMessageBox::critical(this, QStringLiteral("XPath Error"), e.message);
			}
		});
		l->addLayout(xp);
		xpathNewWindow = new QCheckBox(QStringLiteral("Show XPath results in a new window."));
		xpathNewWindow->setObjectName(QStringLiteral("xpathNewWindow"));
		l->addWidget(xpathNewWindow);
		l->addStretch(1);
		tabs->addTab(page, QStringLiteral("XSLT"));
	}

	// upstream btnTransform_Click
	void transform()
	{
		if (!currentIsXml())
			return warn(QStringLiteral("Please select an XML file to transform."));
		QString xmlFile = QString::fromStdString(host().currentPath());
		QString xmlData = allText();
		const QStringList list = openedFiles();
		if (xmlData.indexOf(QLatin1String("</xsl:stylesheet>")) > 0) // on the XSLT: the XML is the tab before
		{
			const qsizetype i = list.indexOf(xmlFile);
			if (i > 0)
			{
				switchTo(list[i - 1]);
				xmlFile = list[i - 1];
				xmlData = allText();
			}
		}
		bool foundXml = false, foundXslt = false, foundXForm = false;
		QString xslData;
		for (const QString& file : list)
		{
			if (foundXml)
			{
				switchTo(file);
				if (currentIsXml() && !foundXslt)
				{
					foundXslt = true;
					xslData = allText();
				}
				else if (foundXslt && file.toLower().contains(QLatin1String(".xform")))
				{
					foundXForm = true;
					break;
				}
			}
			if (file == xmlFile)
				foundXml = true;
		}
		if (!foundXml || !foundXslt)
			return nplx::messageBox(kName, "The XML and XSLT documents could not be identified.");
		if (!foundXForm)
		{
			fileNew();
			QTemporaryFile tmp(QDir::tempPath() + QStringLiteral("/erphelper_XXXXXX.xform"));
			tmp.setAutoRemove(false);
			if (tmp.open())
			{
				const std::wstring w = nplx::widen(tmp.fileName().toStdString());
				host().npp(NPPM_SAVECURRENTFILEAS, 0, reinterpret_cast<LPARAM>(w.c_str()));
			}
		}
		setText(QStringLiteral("Working..."));
		QApplication::processEvents();
		try
		{
			setXml(transformXml(xmlData, xslData, saxon->text()) + QLatin1Char('\n'));
		}
		catch (...)
		{
			setText(QStringLiteral("\n"));
			throw;
		}
	}

	void runXPath()
	{
		host().sci(SCI_ANNOTATIONCLEARALL);
		if (xpathEdit->text().isEmpty())
			return;
		const auto lines = xpath(allText(), xpathEdit->text());
		if (lines.empty())
			return warn(QStringLiteral("No matches found."));
		annotate(lines);
		if (xpathNewWindow->isChecked())
		{
			QStringList values;
			for (const auto& [line, v] : lines)
				values << v;
			fileNew();
			setText(values.join(QLatin1Char('\n')));
		}
	}

	void buildStudio()
	{
		auto* page = new QWidget;
		page->setObjectName(QStringLiteral("tabWDStudioFiles"));
		auto* l = new QVBoxLayout(page);
		l->addWidget(new QLabel(QStringLiteral("<b>Find and Open Workday Studio Files</b>")));
		auto* form = new QFormLayout;
		auto* ws = new QHBoxLayout;
		workspace = new QLineEdit(iniGet(QStringLiteral("WDStudio"), "Workspace"));
		workspace->setObjectName(QStringLiteral("workspace"));
		ws->addWidget(workspace, 1);
		ws->addWidget(button(page, "...", "workspaceSelect", [this] {
			const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Workday Studio Workspace"), workspace->text());
			if (d.isEmpty())
				return;
			workspace->setText(d);
			iniSet(QStringLiteral("WDStudio"), "Workspace", d);
			updateTree();
		}));
		form->addRow(QStringLiteral("Workday Studio Workspace"), ws);
		auto* fl = new QHBoxLayout;
		const QString savedFilter = iniGet(QStringLiteral("WDStudio"), "WorkspaceFilter");
		filter = new QLineEdit(savedFilter.isEmpty() ? QStringLiteral("*.xslt, *.xml, *.xsl") : savedFilter);
		filter->setObjectName(QStringLiteral("filter"));
		fl->addWidget(filter, 1);
		fl->addWidget(button(page, "Filter", "applyFilter", [this] {
			iniSet(QStringLiteral("WDStudio"), "WorkspaceFilter", filter->text());
			updateTree();
		}));
		form->addRow(QStringLiteral("File Filter"), fl);
		l->addLayout(form);
		files = new QTreeWidget;
		files->setObjectName(QStringLiteral("files"));
		files->setHeaderHidden(true);
		l->addWidget(files, 1);
		connect(files, &QTreeWidget::itemDoubleClicked, this, [](QTreeWidgetItem* item) {
			const QString path = item->data(0, Qt::UserRole).toString();
			if (QFileInfo(path).isFile())
				host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.toUtf8().constData()));
		});
		tabs->addTab(page, QStringLiteral("Studio Files"));
		if (QDir(workspace->text()).exists() && !workspace->text().isEmpty())
			updateTree();
	}

	// upstream CTreeView.Update: the folders that hold matching files, and the files
	void updateTree()
	{
		files->clear();
		const QString dir = workspace->text();
		if (dir.isEmpty() || !QDir(dir).exists())
			return;
		if (QDir(dir).isRoot() && !nplx::askYesNo("Root Folder", "The root folder has been selected. This may take some time.\n\nContinue?"))
			return;
		QStringList patterns;
		for (const QString& p : filter->text().split(QLatin1Char(','), Qt::SkipEmptyParts))
			patterns << p.trimmed();
		std::function<bool(const QString&, QTreeWidgetItem*)> fill = [&](const QString& path, QTreeWidgetItem* parent) {
			bool any = false;
			QDir d(path);
			for (const QFileInfo& sub : d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
			{
				auto* item = new QTreeWidgetItem({ sub.fileName() });
				item->setData(0, Qt::UserRole, sub.absoluteFilePath());
				if (fill(sub.absoluteFilePath(), item))
				{
					parent ? parent->addChild(item) : files->addTopLevelItem(item);
					any = true;
				}
				else
					delete item;
			}
			for (const QFileInfo& f : d.entryInfoList(patterns, QDir::Files, QDir::Name))
			{
				auto* item = new QTreeWidgetItem({ f.fileName() });
				item->setData(0, Qt::UserRole, f.absoluteFilePath());
				parent ? parent->addChild(item) : files->addTopLevelItem(item);
				any = true;
			}
			return any;
		};
		fill(dir, nullptr);
	}

	void buildWebServices()
	{
		auto* page = new QWidget;
		page->setObjectName(QStringLiteral("tabWebSvcs"));
		auto* l = new QVBoxLayout(page);
		l->addWidget(new QLabel(QStringLiteral("<b>Generate Sample Workday API Requests</b>")));
		auto* form = new QFormLayout;
		wws1 = new QComboBox;
		wws1->setObjectName(QStringLiteral("service1"));
		operation = new QComboBox;
		operation->setObjectName(QStringLiteral("operation"));
		operation->setEditable(true);
		operation->setInsertPolicy(QComboBox::NoInsert);
		operation->completer()->setFilterMode(Qt::MatchContains);
		operation->completer()->setCompletionMode(QCompleter::PopupCompletion);
		version1 = new QLineEdit;
		version1->setObjectName(QStringLiteral("version1"));
		form->addRow(QStringLiteral("Service"), wws1);
		form->addRow(QStringLiteral("Operation"), operation);
		form->addRow(QStringLiteral("Version"), version1);
		l->addLayout(form);
		auto* row = new QHBoxLayout;
		row->addWidget(button(page, "Generate Request", "generateRequest", [this] { generateRequest(); }));
		auto* link = new QPushButton(QStringLiteral("Workday Web Services (WWS) Directory"));
		link->setFlat(true);
		connect(link, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(kWwsUrl)); });
		row->addWidget(link);
		row->addStretch(1);
		l->addLayout(row);
		l->addStretch(1);
		tabs->addTab(page, QStringLiteral("Web Services"));
		connect(wws1, &QComboBox::activated, this, [this] {
			iniSet(QStringLiteral("State"), "cboWWS1", wws1->currentText());
			loadOperations();
		});
		connect(operation, &QComboBox::activated, this, [this] { iniSet(QStringLiteral("State"), "cboXSD", operation->currentText()); });
		connect(version1, &QLineEdit::editingFinished, this, [this] {
			if (version1->text().isEmpty())
				version1->setText(verDefault);
			iniSet(QStringLiteral("WDWebServices"), "Version", version1->text());
		});
	}

	// upstream: the list of services from the WWS directory, kept in a file of the config folder
	void loadServices()
	{
		const QString file = QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/ERPHelperWebServices1.2.0.txt");
		QJsonObject obj;
		QFile f(file);
		if (f.open(QIODevice::ReadOnly))
			obj = QJsonDocument::fromJson(f.readAll()).object();
		f.close();
		if (obj.isEmpty() && !qEnvironmentVariableIsSet("NPLX_ERPHELPER_OFFLINE"))
		{
			try
			{
				for (const QFileInfo& old : QDir(QString::fromStdString(host().pluginsConfigDir())).entryInfoList({ QStringLiteral("ERPHelperWebServices*") }))
					QFile::remove(old.absoluteFilePath());
				const QString html = download(kWwsUrl);
				static const QRegularExpression href(QStringLiteral("<a[^>]+href=\"([^\"]*\\.xsd)\""));
				for (auto it = href.globalMatch(html); it.hasNext();)
				{
					const QString key = kWwsUri + it.next().captured(1);
					obj.insert(key, key.mid(key.lastIndexOf(QLatin1Char('/')) + 1).remove(QStringLiteral(".xsd")));
				}
				if (f.open(QIODevice::WriteOnly))
					f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
			}
			catch (const Error& e)
			{
				warn(QStringLiteral("The Workday Web Services directory could not be loaded: ") + e.message);
			}
			iniSet(QStringLiteral("WDWebServices"), "URL", kWwsUrl);
		}
		services.clear();
		for (auto it = obj.begin(); it != obj.end(); ++it)
			services.insert(it.key(), it.value().toString());
		for (auto it = services.begin(); it != services.end(); ++it)
		{
			const QStringList seg = QUrl(it.key()).path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
			if (seg.size() >= 2)
				verDefault = seg[seg.size() - 2];
			break;
		}
		QList<std::pair<QString, QString>> sorted;
		for (auto it = services.begin(); it != services.end(); ++it)
			sorted << std::pair{ it.value(), it.key() };
		std::sort(sorted.begin(), sorted.end());
		for (QComboBox* c : { wws1, wws2 })
		{
			c->clear();
			for (const auto& [n, k] : sorted)
				c->addItem(n, k);
		}
		wws1->setCurrentIndex(wws1->findText(iniGet(QStringLiteral("State"), "cboWWS1")));
		wws2->setCurrentIndex(wws2->findText(iniGet(QStringLiteral("State"), "cboWWS2")));
		const QString ver = iniGet(QStringLiteral("WDWebServices"), "Version");
		version1->setText(ver.isEmpty() ? verDefault : ver);
		version2->setText(ver.isEmpty() ? verDefault : ver);
		if (wws1->currentIndex() >= 0)
			loadOperations();
		operation->setCurrentIndex(operation->findText(iniGet(QStringLiteral("State"), "cboXSD")));
		updateApiUrl();
	}

	// upstream cboXSD_Load: the top-level elements of the service's schema
	void loadOperations()
	{
		operation->clear();
		const QString url = wws1->currentData().toString();
		if (!QUrl(url).isValid() || url.isEmpty())
			return;
		try
		{
			QDomDocument doc;
			if (!doc.setContent(download(url), QDomDocument::ParseOption::UseNamespaceProcessing))
				return;
			QStringList names;
			for (QDomElement e = doc.documentElement().firstChildElement(); !e.isNull(); e = e.nextSiblingElement())
				if (e.localName() == QLatin1String("element") && e.hasAttribute(QStringLiteral("name")))
					names << e.attribute(QStringLiteral("name"));
			operation->addItems(names);
		}
		catch (const Error& e)
		{
			QMessageBox::critical(this, QStringLiteral("Load Operations Error"), QStringLiteral("An unexpected error occurred. ") + e.message);
		}
	}

	void generateRequest()
	{
		QString sample;
		if (wws1->currentIndex() >= 0 && !operation->currentText().isEmpty() && !version1->text().isEmpty())
			sample = download(kWwsUri + QStringLiteral("%1/%2/samples/%3.xml").arg(wws1->currentText(), version1->text(), operation->currentText()));
		if (sample.isEmpty())
			throw Error{ QStringLiteral("Sample could not be generated.  Check for a valid Service and Operation.") };
		sample.replace(QStringLiteral("bsvc:version=\"string\""), QStringLiteral("bsvc:version=\"") + escapeXml(version1->text()) + QLatin1Char('"'));
		fileNew();
		setXml(declaration() + sample + QLatin1Char('\n'));
	}

	void buildApiCalls()
	{
		auto* page = new QWidget;
		page->setObjectName(QStringLiteral("tabAPICalls"));
		auto* l = new QVBoxLayout(page);
		l->addWidget(new QLabel(QStringLiteral("<b>Make API Requests using a Document</b>")));
		auto* connBox = new QGroupBox(QStringLiteral("Connection"));
		auto* cf = new QFormLayout(connBox);
		auto* cr = new QHBoxLayout;
		connection = new QComboBox;
		connection->setObjectName(QStringLiteral("connection"));
		cr->addWidget(connection, 1);
		cr->addWidget(button(page, "...", "connections", [this] { editConnections(); }));
		cf->addRow(QStringLiteral("Connection"), cr);
		tenant = new QLineEdit;
		tenant->setObjectName(QStringLiteral("tenant"));
		tenant->setReadOnly(true);
		username = new QLineEdit;
		username->setObjectName(QStringLiteral("username"));
		username->setReadOnly(true);
		cf->addRow(QStringLiteral("Tenant"), tenant);
		cf->addRow(QStringLiteral("Username"), username);
		l->addWidget(connBox);
		auto* actions = new QGroupBox(QStringLiteral("Actions"));
		auto* al = new QVBoxLayout(actions);
		auto* kinds = new QHBoxLayout;
		soap = new QRadioButton(QStringLiteral("Soap"));
		raas = new QRadioButton(QStringLiteral("RaaS"));
		rest = new QRadioButton(QStringLiteral("Rest"));
		basicGet = new QRadioButton(QStringLiteral("Basic Get"));
		for (auto* r : { soap, raas, rest, basicGet })
		{
			r->setObjectName(r->text().toLower().remove(QLatin1Char(' ')));
			kinds->addWidget(r);
			connect(r, &QRadioButton::toggled, this, [this] { updateKind(); });
		}
		kinds->addStretch(1);
		al->addLayout(kinds);
		soapRow = new QWidget;
		auto* sf = new QFormLayout(soapRow);
		sf->setContentsMargins(0, 0, 0, 0);
		wws2 = new QComboBox;
		wws2->setObjectName(QStringLiteral("service2"));
		version2 = new QLineEdit;
		version2->setObjectName(QStringLiteral("version2"));
		apiUrl = new QLabel;
		apiUrl->setObjectName(QStringLiteral("apiUrl"));
		apiUrl->setTextInteractionFlags(Qt::TextSelectableByMouse);
		apiUrl->setToolTip(QStringLiteral("Click to copy to clipboard"));
		sf->addRow(QStringLiteral("Service"), wws2);
		sf->addRow(QStringLiteral("Version"), version2);
		sf->addRow(QStringLiteral("URL"), apiUrl);
		al->addWidget(soapRow);
		restRow = new QWidget;
		auto* rf = new QFormLayout(restRow);
		rf->setContentsMargins(0, 0, 0, 0);
		restUrl = new QLineEdit;
		restUrl->setObjectName(QStringLiteral("restUrl"));
		rf->addRow(QStringLiteral("Url"), restUrl);
		al->addWidget(restRow);
		restActions = new QWidget;
		auto* ra = new QHBoxLayout(restActions);
		ra->setContentsMargins(0, 0, 0, 0);
		get = new QRadioButton(QStringLiteral("Get"));
		post = new QRadioButton(QStringLiteral("Post"));
		put = new QRadioButton(QStringLiteral("Put"));
		del = new QRadioButton(QStringLiteral("Delete"));
		for (auto* r : { get, post, put, del })
		{
			r->setObjectName(QStringLiteral("method") + r->text());
			ra->addWidget(r);
		}
		ra->addStretch(1);
		al->addWidget(restActions);
		tokenRow = new QWidget;
		auto* tf = new QFormLayout(tokenRow);
		tf->setContentsMargins(0, 0, 0, 0);
		token = new QLineEdit;
		token->setObjectName(QStringLiteral("token"));
		tf->addRow(QStringLiteral("Access Token"), token);
		al->addWidget(tokenRow);
		auto* call = new QHBoxLayout;
		call->addWidget(button(page, "Call API", "callApi", [this] { callApi(allText(), QStringLiteral("GET")); }));
		call->addStretch(1);
		al->addLayout(call);
		l->addWidget(actions);
		auto* more = new QGroupBox(QStringLiteral("Additional Actions"));
		auto* ml = new QHBoxLayout(more);
		ml->addWidget(button(page, "Create Sample", "createSample", [this] {
			fileNew();
			setXml(QString::fromLatin1(kSampleGetWorkers).replace(QStringLiteral("{0}"), escapeXml(version2->text())));
		}));
		ml->addWidget(button(page, "Add SOAP Wrapper", "addSoapWrapper", [] {
			const QString xml = allText();
			const QString wrapped = wrapSoap(QStringLiteral("username"), QStringLiteral("password"), xml);
			fileNew();
			setXml(wrapped + QLatin1Char('\n'));
		}));
		ml->addStretch(1);
		l->addWidget(more);
		l->addStretch(1);
		tabs->addTab(page, QStringLiteral("API Calls"));
		soap->setChecked(true);
		get->setChecked(true);
		loadConnections();
		connection->setCurrentIndex(connection->findText(iniGet(QStringLiteral("State"), "cboConnections")));
		connectionChanged();
		connect(connection, &QComboBox::activated, this, [this] { connectionChanged(); });
		connect(wws2, &QComboBox::activated, this, [this] {
			iniSet(QStringLiteral("State"), "cboWWS2", wws2->currentText());
			updateApiUrl();
		});
		connect(version2, &QLineEdit::editingFinished, this, [this] {
			if (version2->text().isEmpty())
				version2->setText(verDefault);
			iniSet(QStringLiteral("WDWebServices"), "Version", version2->text());
			updateApiUrl();
		});
		updateKind();
	}

	void updateKind()
	{
		const bool isSoap = soap->isChecked();
		soapRow->setVisible(isSoap);
		restRow->setVisible(!isSoap);
		restActions->setVisible(rest->isChecked());
		tokenRow->setVisible(rest->isChecked());
	}

	void loadConnections()
	{
		const QString current = connection->currentText();
		connection->clear();
		connection->addItems(iniGet(QStringLiteral("Connections"), "Names").split(QLatin1Char(','), Qt::SkipEmptyParts));
		connection->setCurrentIndex(connection->findText(current));
	}

	void connectionChanged()
	{
		if (connection->currentIndex() < 0)
			return;
		const QString c = connection->currentText();
		tenant->setText(iniGet(connSection(c), "Tenant"));
		username->setText(iniGet(connSection(c), "Username"));
		iniSet(QStringLiteral("State"), "cboConnections", c);
		updateApiUrl();
		if (intSysId)
		{
			findChild<QLineEdit*>(QStringLiteral("connection2"))->setText(c);
			findChild<QLineEdit*>(QStringLiteral("tenant2"))->setText(tenant->text());
			findChild<QLineEdit*>(QStringLiteral("username2"))->setText(username->text());
		}
	}

	void updateApiUrl()
	{
		if (!apiUrl || connection->currentIndex() < 0 || wws2->currentIndex() < 0)
			return;
		apiUrl->setText(iniGet(connSection(connection->currentText()), "URL") + wws2->currentText() + QLatin1Char('/') + version2->text());
	}

	void editConnections()
	{
		ConnectionsDialog dlg(this, connection->currentText());
		dlg.exec();
		loadConnections();
		connection->setCurrentIndex(connection->findText(dlg.selected));
		connectionChanged();
	}

	QString passwordFor(const QString& conn)
	{
		QString p = ConnectionsDialog::sessionPasswords().value(conn);
		if (p.isEmpty() && iniGet(connSection(conn), "SavePassword").compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
			p = keyring().load(conn);
		if (p.isEmpty())
		{
			bool ok = false;
			p = QInputDialog::getText(this, QStringLiteral("Password"), QStringLiteral("Password for %1:").arg(username->text()), QLineEdit::Password, QString(), &ok);
			if (!ok)
				throw Error{ QStringLiteral("No password was given.") };
			ConnectionsDialog::sessionPasswords()[conn] = p;
		}
		return p;
	}

	// upstream CallAPI: the answer in a new document
	void callApi(const QString& data, QString method)
	{
		const QString t = tenant->text();
		QString user = username->text() + QLatin1Char('@') + t;
		QString password, tok = token->text();
		if (soap->isChecked() || raas->isChecked() || rest->isChecked())
			if (connection->currentIndex() >= 0 && !basicGet->isChecked())
				password = passwordFor(connection->currentText());
		if (soap->isChecked())
		{
			const QString result = callSoap(user, password, apiUrl->text(), data);
			fileNew();
			setXml(result);
			return;
		}
		user = username->text();
		if (raas->isChecked())
			tok.clear();
		if (rest->isChecked())
		{
			user.clear();
			for (auto* r : { get, post, put, del })
				if (r->isChecked())
					method = r->text().toUpper();
		}
		if (basicGet->isChecked())
		{
			user.clear();
			tok.clear();
		}
		const QString result = callRest(t, user, password, tok, restUrl->text(), method, data);
		fileNew();
		if (!result.isEmpty())
			setXml(result);
	}

	void buildIntegrations()
	{
		auto* page = new QWidget;
		page->setObjectName(QStringLiteral("tabIntSys"));
		auto* l = new QVBoxLayout(page);
		l->addWidget(new QLabel(QStringLiteral("<b>Get and Put Integration Systems</b>")));
		auto* box = new QGroupBox(QStringLiteral("Connection"));
		auto* f = new QFormLayout(box);
		for (const char* id : { "connection2", "tenant2", "username2" })
		{
			auto* e = new QLineEdit;
			e->setObjectName(QString::fromLatin1(id));
			e->setReadOnly(true);
			f->addRow(QString::fromLatin1(id).chopped(1).replace(0, 1, QString::fromLatin1(id).left(1).toUpper()), e);
		}
		f->addRow(new QLabel(QStringLiteral("Set on the 'API Calls' tab")));
		l->addWidget(box);
		auto* form = new QFormLayout;
		auto* id = new QLineEdit;
		id->setObjectName(QStringLiteral("integrationSystemId"));
		form->addRow(QStringLiteral("Integration System ID"), id);
		l->addLayout(form);
		auto* row = new QHBoxLayout;
		row->addWidget(button(page, "Get", "intSysGet", [this] { integrationGet(); }));
		row->addWidget(button(page, "Put", "intSysPut", [this] {
			wws2->setCurrentIndex(wws2->findText(QStringLiteral("Integrations")));
			soap->setChecked(true);
			updateApiUrl();
			callApi(allText(), QStringLiteral("GET"));
		}));
		row->addStretch(1);
		l->addLayout(row);
		l->addStretch(1);
		tabs->addTab(page, QStringLiteral("Integrations"));
		intSysId = id;
		connectionChanged();
	}

	// upstream btnGet_Click: Get_Integration_Systems, its response made into a Put_Integration_System_Request
	void integrationGet()
	{
		wws2->setCurrentIndex(wws2->findText(QStringLiteral("Integrations")));
		soap->setChecked(true);
		updateApiUrl();
		callApi(QString::fromLatin1(kIntSysGet).replace(QStringLiteral("{Integration_System_ID}"), escapeXml(intSysId->text())), QStringLiteral("GET"));
		setXml(declaration() + pretty(toPutRequest(allText())));
	}

public:
	static QString toPutRequest(const QString& xml)
	{
		const QString wd = QStringLiteral("urn:com.workday/bsvc");
		QDomDocument doc;
		if (!doc.setContent(xml, QDomDocument::ParseOption::UseNamespaceProcessing))
			throw Error{ QStringLiteral("The response is not well-formed XML.") };
		auto find = [&](const QString& local) {
			const QDomNodeList l = doc.elementsByTagNameNS(wd, local);
			return l.isEmpty() ? QDomElement() : l.at(0).toElement();
		};
		QDomElement response = find(QStringLiteral("Get_Integration_Systems_Response"));
		QDomElement sysRef = find(QStringLiteral("Integration_System_Reference"));
		QDomElement data = find(QStringLiteral("Integration_System_Data"));
		if (response.isNull() || sysRef.isNull() || data.isNull())
			throw Error{ QStringLiteral("The response holds no integration system.") };
		QDomElement putReq = doc.createElementNS(wd, QStringLiteral("wd:Put_Integration_System_Request"));
		putReq.appendChild(sysRef.cloneNode(true));
		QDomElement newData = doc.createElement(QStringLiteral("wd:Integration_System_Data"));
		for (QDomNode c = data.firstChild(); !c.isNull(); c = c.nextSibling())
			newData.appendChild(c.cloneNode(true));
		putReq.appendChild(newData);
		response.parentNode().replaceChild(putReq, response);
		return pretty(doc.toString());
	}
};

QPointer<MainForm> g_form;
FuncItem g_funcs[2];

void showMain()
{
	if (!g_form)
	{
		g_form = new MainForm;
		g_form->setAttribute(Qt::WA_DeleteOnClose);
	}
	g_form->show();
	g_form->raise();
	g_form->activateWindow();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Utilities for developing ERP integrations: XSL transformations and Workday\u00ae API calls. MIT License.");
}

FuncItem* menuItems()
{
	nplx::setItemName(g_funcs[0], "Workday");
	g_funcs[0]._pFunc = showMain;
	nplx::setItemName(g_funcs[1], "About");
	g_funcs[1]._pFunc = about;
	return g_funcs;
}

void onNotify(SCNotification*) {}
LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 2, onNotify, onMessage)

// NPLX: for the tests: the transformation, XPath, SOAP and XSLT wrappers and the Put request, without the window
NPLX_PLUGIN_EXPORT int nplxErpHelper(int what, const char* a, const char* b, char* out, int size)
{
	QString r;
	try
	{
		const QString sa = QString::fromUtf8(a), sb = QString::fromUtf8(b ? b : "");
		switch (what)
		{
			case 0:
				r = transformXml(sa, sb, QString());
				break;
			case 1:
				for (const auto& [line, v] : xpath(sa, sb))
					r += QString::number(line) + QLatin1Char('=') + v + QLatin1Char('\n');
				break;
			case 2:
				r = wrapSoap(QStringLiteral("user"), QStringLiteral("pw"), sa);
				break;
			case 3:
				r = wrapXslt(sa);
				break;
			case 4:
				r = MainForm::toPutRequest(sa);
				break;
			default:
				return -1;
		}
	}
	catch (const Error& e)
	{
		r = QStringLiteral("ERROR: ") + e.message;
	}
	const QByteArray u = r.toUtf8();
	qstrncpy(out, u.constData(), static_cast<size_t>(size));
	return static_cast<int>(u.size());
}
