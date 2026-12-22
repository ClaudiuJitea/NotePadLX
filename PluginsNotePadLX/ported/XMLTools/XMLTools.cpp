// NotePadLX port of XML Tools 3.1.1.14 by Nicolas Crittin (morbac) and contributors. GNU GPL v3.
//
// XML syntax check and validation (DTD, XML Schema), errors shown as annotations, pretty print and linearize (with the
// QuickXml, SimpleXml or StringXml engine), current XPath, XPath evaluation, XSL transformation, escaping, comments, tag
// auto-close.
//
// NPLX: upstream's formatting engines (upstream/QuickXml, SimpleXml, StringXml) are kept; this file rewrites the MFC
// plugin in Qt (XMLTools.cpp, nppMenu.cpp, Config.cpp, Tools*.cpp and the dialogs), the XML API being libxml2 and
// libxslt (LibXml2Wrapper) in place of MSXML:
//   - "Tag auto-indent" and "Auto-complete attributes" were hidden in upstream's menu: left out
//   - the MSXML options (allowDocumentFunction, prohibitDTD, ...) and the proxy have no libxml2 counterpart: kept in
//     XMLTools.ini, not in the options dialog
//   - an XSL transformation result is always UTF-8
//   - an XPath result that is not a node set (count(//a), name(/*)) is shown too (MSXML evaluated node sets only)
//   - "Prevent XXE" now means something: off, entities are substituted when parsing (XML_PARSE_NOENT)

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <stack>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

#include "LibXml2Wrapper.h"
#include "XmlFormater.h"
#include "XmlParser.h"
#include "PrettyPrinter.h"
#include "StringXml.h"

using nplx::host;

namespace
{
const char* const kPluginName = "XML Tools";
const char* const kVersion = "3.1.1.14 beta";

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }
NppHandle currentView() { return host().currentView(); }
LRESULT sciOn(NppHandle view, UINT msg, WPARAM w = 0, LPARAM l = 0) { return host().sciOn(view, msg, w, l); }

QString pluginDir()
{
	Dl_info info;
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
}

std::string utf8(const std::wstring& s) { return QString::fromStdWString(s).toStdString(); }
std::wstring wide(const std::string& s) { return QString::fromStdString(s).toStdWString(); }

void info(const std::wstring& text) { nplx::messageBox(kPluginName, utf8(text)); }
void error(const std::wstring& text) { nplx::messageBox(kPluginName, utf8(text), true); }

// ---- the debug window's log (upstream: dbg/dbgln)

QStringList g_log;
QPointer<QPlainTextEdit> g_logView;
void dbgln(const QString& line)
{
	const QString entry = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz ")) + line;
	g_log.append(entry);
	if (g_log.size() > 2000)
		g_log.removeFirst();
	if (g_logView)
		g_logView->appendPlainText(entry);
}

// ---- configuration (upstream Config.h/.cpp: XMLTools.ini, section "XML Tools")

struct Config
{
	bool doCheckXML = true, doValidation = false, doCloseTag = true, doAutoXMLType = true, doPreventXXE = true,
		 doAllowHuge = false, doPrettyPrintAllOpenFiles = false;
	std::wstring formatingEngine = L"QuickXml";
	std::wstring errorDisplayMode = L"Annotation"; // Annotation / Dialog / Alert
	int annotationStyle = 12, annotationHighlightStyle = 13, maxErrorsNum = 10, maxIndentLevel = 0;
	bool xpathOnStatusbar = true, dumpAttributeName = false, printXPathIndex = false;
	std::wstring identityAttributes = L"id;name";
	bool convertAmp = true, convertLt = true, convertGt = true, convertQuote = true, convertApos = true;
	bool ppAutoclose = true, ensureConformity = true, applySpacePreserve = false;
	// toolbar
	bool tbEnabled = true;
	std::map<std::string, bool> tb;
} config;

const char* const kToolbarKeys[] = { "tbCheckXML", "tbValidateXML", "tbFirstError", "tbPrevError", "tbNextError", "tbLastError",
	"tbPrettyPrint", "tbPrettyPrintIndentAttr", "tbPrettyPrintIndentOnly", "tbLinearize", "tbCurrentXMLPath", "tbCurrentXMLPathNS",
	"tbEvalXPath", "tbXSLTransform", "tbEscape", "tbUnescape", "tbComment", "tbUncomment", "tbOptions" };

const std::string kSection = "XML Tools";
nplx::Settings& settings()
{
	static nplx::Settings s("XMLTools");
	return s;
}

void readConfig()
{
	nplx::Settings& s = settings();
	s.load();
	auto b = [&](const char* key, bool& v) { v = s.getBool(kSection, key, v); };
	auto i = [&](const char* key, int& v) { v = s.getInt(kSection, key, v); };
	auto w = [&](const char* key, std::wstring& v) { v = wide(s.get(kSection, key, utf8(v))); };
	b("doCheckXML", config.doCheckXML);
	b("doValidation", config.doValidation);
	b("doCloseTag", config.doCloseTag);
	b("doAutoXMLType", config.doAutoXMLType);
	b("doPreventXXE", config.doPreventXXE);
	b("doAllowHuge", config.doAllowHuge);
	b("doPrettyPrintAllOpenFiles", config.doPrettyPrintAllOpenFiles);
	w("formatingEngine", config.formatingEngine);
	w("errorDisplayMode", config.errorDisplayMode);
	i("annotationStyle", config.annotationStyle);
	i("annotationHighlightStyle", config.annotationHighlightStyle);
	i("maxErrorsNum", config.maxErrorsNum);
	i("maxIndentLevel", config.maxIndentLevel);
	b("xpathOnStatusbar", config.xpathOnStatusbar);
	b("dumpAttributeName", config.dumpAttributeName);
	b("printXPathIndex", config.printXPathIndex);
	w("identityAttributes", config.identityAttributes);
	b("convertAmp", config.convertAmp);
	b("convertLt", config.convertLt);
	b("convertGt", config.convertGt);
	b("convertQuote", config.convertQuote);
	b("convertApos", config.convertApos);
	b("ppAutoclose", config.ppAutoclose);
	b("ensureConformity", config.ensureConformity);
	b("applySpacePreserve", config.applySpacePreserve);
	b("tbEnabled", config.tbEnabled);
	for (const char* key : kToolbarKeys)
	{
		bool v = true;
		b(key, v);
		config.tb[key] = v;
	}
}

void writeConfig()
{
	nplx::Settings& s = settings();
	auto b = [&](const char* key, bool v) { s.setBool(kSection, key, v); };
	auto i = [&](const char* key, int v) { s.setInt(kSection, key, v); };
	auto w = [&](const char* key, const std::wstring& v) { s.set(kSection, key, utf8(v)); };
	b("doCheckXML", config.doCheckXML);
	b("doValidation", config.doValidation);
	b("doCloseTag", config.doCloseTag);
	b("doAutoXMLType", config.doAutoXMLType);
	b("doPreventXXE", config.doPreventXXE);
	b("doAllowHuge", config.doAllowHuge);
	b("doPrettyPrintAllOpenFiles", config.doPrettyPrintAllOpenFiles);
	w("formatingEngine", config.formatingEngine);
	w("errorDisplayMode", config.errorDisplayMode);
	i("annotationStyle", config.annotationStyle);
	i("annotationHighlightStyle", config.annotationHighlightStyle);
	i("maxErrorsNum", config.maxErrorsNum);
	i("maxIndentLevel", config.maxIndentLevel);
	b("xpathOnStatusbar", config.xpathOnStatusbar);
	b("dumpAttributeName", config.dumpAttributeName);
	b("printXPathIndex", config.printXPathIndex);
	w("identityAttributes", config.identityAttributes);
	b("convertAmp", config.convertAmp);
	b("convertLt", config.convertLt);
	b("convertGt", config.convertGt);
	b("convertQuote", config.convertQuote);
	b("convertApos", config.convertApos);
	b("ppAutoclose", config.ppAutoclose);
	b("ensureConformity", config.ensureConformity);
	b("applySpacePreserve", config.applySpacePreserve);
	b("tbEnabled", config.tbEnabled);
	for (const char* key : kToolbarKeys)
		b(key, config.tb[key]);
	s.save();
}

// ---- the document

UINT_PTR currentBuffer() { return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)); }

bool currentIsUtf8() { return host().npp(NPPM_GETBUFFERENCODING, currentBuffer()) != 0; } // 0: ANSI

std::string documentText(NppHandle view)
{
	const auto length = static_cast<size_t>(sciOn(view, SCI_GETLENGTH));
	std::string text(length + 1, '\0');
	sciOn(view, SCI_GETTEXT, length + 1, reinterpret_cast<LPARAM>(text.data()));
	text.resize(length);
	return text;
}

LibXml2Wrapper::Options wrapperOptions()
{
	LibXml2Wrapper::Options o;
	o.preventXXE = config.doPreventXXE;
	o.allowHuge = config.doAllowHuge;
	return o;
}

std::unique_ptr<LibXml2Wrapper> wrapperFor(const std::string& text)
{
	return std::make_unique<LibXml2Wrapper>(text.data(), text.size(), host().currentPath(), currentIsUtf8(), wrapperOptions());
}

bool requireLibxml()
{
	if (LibXml2Wrapper::available())
		return true;
	error(LibXml2Wrapper::loadError());
	return false;
}

// upstream ScintillaDoc: the selection, else the whole document
struct ScintillaDoc
{
	NppHandle view;
	bool inSelection = false;
	explicit ScintillaDoc(NppHandle v) : view(v) {}
	bool IsReadOnly() const { return sciOn(view, SCI_GETREADONLY) != 0; }
	std::string Tab() const
	{
		if (sciOn(view, SCI_GETUSETABS))
			return "\t";
		int width = static_cast<int>(sciOn(view, SCI_GETTABWIDTH));
		if (width <= 0)
			width = 4;
		return std::string(static_cast<size_t>(width), ' ');
	}
	std::string EOL() const
	{
		switch (sciOn(view, SCI_GETEOLMODE))
		{
			case SC_EOL_CR: return "\r";
			case SC_EOL_LF: return "\n";
			default: return "\r\n";
		}
	}
	std::string GetWorkText()
	{
		const Sci_Position start = sciOn(view, SCI_GETSELECTIONSTART);
		const Sci_Position end = sciOn(view, SCI_GETSELECTIONEND);
		inSelection = end > start;
		if (!inSelection)
			return documentText(view);
		std::string text(static_cast<size_t>(end - start) + 1, '\0');
		sciOn(view, SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(text.data()));
		text.resize(static_cast<size_t>(end - start));
		return text;
	}
	void SetWorkText(const std::string& text)
	{
		sciOn(view, inSelection ? SCI_REPLACESEL : SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
	}
	size_t GetText(size_t offset, char* target, size_t length) const
	{
		const auto max = static_cast<size_t>(sciOn(view, SCI_GETLENGTH));
		if (!target || offset >= max)
			return 0;
		Sci_TextRangeFull range;
		range.chrg.cpMin = static_cast<Sci_Position>(offset);
		range.chrg.cpMax = static_cast<Sci_Position>(std::min(offset + length, max));
		range.lpstrText = target;
		return static_cast<size_t>(sciOn(view, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range)));
	}
	void SetScrollWidth(int width) { sciOn(view, SCI_SETSCROLLWIDTH, static_cast<WPARAM>(width)); }
};

// upstream nppMultiDocumentCommand: the current document, or all of them ("Apply to all open files")
void multiDocumentCommand(const QString& name, const std::function<void(ScintillaDoc&)>& action, bool allFiles)
{
	const std::clock_t start = std::clock();
	std::vector<std::pair<int, int>> docs; // view, index
	if (allFiles)
	{
		for (int view : { MAIN_VIEW, SUB_VIEW })
		{
			if (host().npp(NPPM_GETCURRENTDOCINDEX, 0, view) < 0)
				continue;
			const int count = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
			for (int i = 0; i < count; ++i)
				docs.emplace_back(view, i);
		}
	}
	else
		docs.emplace_back(-1, -1);
	for (const auto& [view, index] : docs)
	{
		if (view >= 0)
			host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(view), index);
		ScintillaDoc doc(currentView());
		if (doc.IsReadOnly())
			continue;
		action(doc);
		sciOn(doc.view, SCI_SETXOFFSET, 0);
	}
	dbgln(QStringLiteral("%1 => time taken: %2 ms").arg(name).arg((std::clock() - start) * 1000 / CLOCKS_PER_SEC));
}

int currentLangType()
{
	int lang = L_TEXT;
	host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
	return lang;
}

// upstream setAutoXMLType: a document beginning with "<?xml " gets the XML language
int setAutoXMLType(bool force = false)
{
	int docType = currentLangType();
	if (force || (config.doAutoXMLType && docType != L_XML))
	{
		char head[8] = { 0 };
		sciOn(currentView(), SCI_GETTEXT, 7, reinterpret_cast<LPARAM>(head));
		if (std::strlen(head) >= 6 && !std::strcmp(head, "<?xml "))
		{
			host().npp(NPPM_SETCURRENTLANGTYPE, 0, L_XML);
			docType = L_XML;
		}
	}
	return docType;
}

// ---- errors (upstream ToolsErrors.cpp)

std::map<UINT_PTR, bool> hasAnnotations;
std::map<UINT_PTR, std::vector<ErrorEntryDesc>> xmlErrors;
std::map<UINT_PTR, size_t> currentError;

void centerOnPosition(NppHandle view, size_t line, size_t hofs, size_t wofs)
{
	auto* widget = static_cast<QAbstractScrollArea*>(view);
	const QSize client = widget->viewport() ? widget->viewport()->size() : widget->size();
	const int height = std::max(1, static_cast<int>(sciOn(view, SCI_TEXTHEIGHT, line)));
	const auto last = static_cast<size_t>(sciOn(view, SCI_GETLINECOUNT));
	const size_t half = static_cast<size_t>(client.height()) / (2 * static_cast<size_t>(height));
	sciOn(view, SCI_ENSUREVISIBLE, line - 1);
	sciOn(view, SCI_SETFIRSTVISIBLELINE, line - 1);
	if (line - 1 + half > last)
		sciOn(view, SCI_SHOWLINES, line - 1, static_cast<LPARAM>(line + hofs));
	else
	{
		if (line - 1 >= half)
			sciOn(view, SCI_GOTOLINE, line - 1 - half);
		sciOn(view, SCI_GOTOLINE, line - 1 + half);
	}
	sciOn(view, SCI_GOTOLINE, line - 1);
	const std::string spaces(wofs, ' ');
	const auto width = static_cast<size_t>(sciOn(view, SCI_TEXTWIDTH, 32, reinterpret_cast<LPARAM>(spaces.c_str())));
	size_t margins = 0;
	const auto count = static_cast<size_t>(sciOn(view, SCI_GETMARGINS));
	for (size_t i = 0; i < count; ++i)
		margins += static_cast<size_t>(sciOn(view, SCI_GETMARGINWIDTHN, i));
	const size_t visible = static_cast<size_t>(client.width()) > margins ? static_cast<size_t>(client.width()) - margins : 0;
	if (width + wofs > visible)
		sciOn(view, SCI_SETXOFFSET, width + wofs - visible);
}

void highlightCurrentError()
{
	const UINT_PTR buffer = currentBuffer();
	auto found = xmlErrors.find(buffer);
	if (found == xmlErrors.end() || found->second.empty())
		return;
	std::vector<ErrorEntryDesc>& errors = found->second;
	const size_t c = std::min(currentError[buffer], errors.size() - 1);
	const ErrorEntryDesc err = errors[c];
	const auto view = static_cast<NppHandle>(err.view);
	if (err.positioned && err.line > 0)
	{
		centerOnPosition(view, err.line, err.numlines, err.maxannotwidth);
		if (err.filepos > 0)
			sciOn(view, SCI_GOTOPOS, err.filepos - 1);
	}
	if (config.errorDisplayMode == L"Annotation")
	{
		// every annotation in its style, the current one highlighted
		std::map<size_t, std::string> styles;
		for (const ErrorEntryDesc& e : errors)
		{
			if (!e.positioned || e.line == 0)
				continue;
			const auto length = static_cast<size_t>(sciOn(static_cast<NppHandle>(e.view), SCI_ANNOTATIONGETSTYLES, e.line - 1));
			std::string& s = styles[e.line];
			if (s.size() < length)
				s.resize(length, static_cast<char>(config.annotationStyle));
		}
		for (auto& [line, s] : styles)
			if (!s.empty())
				sciOn(view, SCI_ANNOTATIONGETSTYLES, line - 1, reinterpret_cast<LPARAM>(s.data()));
		for (const ErrorEntryDesc& e : errors)
		{
			if (!e.positioned || e.line == 0)
				continue;
			std::string& s = styles[e.line];
			if (e.start + e.length <= s.size())
				std::fill_n(s.begin() + static_cast<long>(e.start), e.length, static_cast<char>(e.style));
		}
		if (err.positioned && styles.count(err.line))
		{
			std::string& s = styles[err.line];
			if (err.start + err.length <= s.size())
				std::fill_n(s.begin() + static_cast<long>(err.start), err.length, static_cast<char>(config.annotationHighlightStyle));
		}
		for (auto& [line, s] : styles)
			if (!s.empty())
				sciOn(view, SCI_ANNOTATIONSETSTYLES, line - 1, reinterpret_cast<LPARAM>(s.data()));
	}
}

void highlightFirstError()
{
	if (xmlErrors[currentBuffer()].empty())
		return;
	currentError[currentBuffer()] = 0;
	highlightCurrentError();
}

void highlightPreviousError()
{
	if (xmlErrors[currentBuffer()].empty())
		return;
	if (currentError[currentBuffer()] > 0)
		--currentError[currentBuffer()];
	highlightCurrentError();
}

void highlightNextError()
{
	const UINT_PTR buffer = currentBuffer();
	if (xmlErrors[buffer].empty())
		return;
	if (currentError[buffer] < xmlErrors[buffer].size() - 1)
		++currentError[buffer];
	highlightCurrentError();
}

void highlightLastError()
{
	const UINT_PTR buffer = currentBuffer();
	if (xmlErrors[buffer].empty())
		return;
	currentError[buffer] = xmlErrors[buffer].size() - 1;
	highlightCurrentError();
}

void highlightError(size_t num)
{
	if (num < xmlErrors[currentBuffer()].size())
	{
		currentError[currentBuffer()] = num;
		highlightCurrentError();
	}
}

bool hasCurrentDocAnnotations()
{
	if (config.errorDisplayMode != L"Annotation")
		return false;
	auto found = hasAnnotations.find(currentBuffer());
	return found != hasAnnotations.end() && found->second;
}

void clearErrors(NppHandle view = nullptr, bool force = false)
{
	const UINT_PTR buffer = currentBuffer();
	currentError[buffer] = 0;
	xmlErrors.erase(buffer);
	if (force || hasCurrentDocAnnotations())
	{
		sciOn(view ? view : currentView(), SCI_ANNOTATIONCLEARALL);
		hasAnnotations[buffer] = false;
	}
}

void registerError(const ErrorEntryDesc& err)
{
	std::vector<ErrorEntryDesc>& errors = xmlErrors[currentBuffer()];
	if (config.maxErrorsNum >= 0 && errors.size() > static_cast<size_t>(config.maxErrorsNum))
		return;
	errors.push_back(err);
}

enum { MODE_DEFAULT = 0, MODE_ANNOTATION = 1, MODE_DIALOG = 2, MODE_ALERT = 3 };

ErrorEntryDesc displayXMLError(std::wstring wmsg, NppHandle view, size_t line, size_t linepos, size_t filepos, int forcedMode)
{
	const auto p = wmsg.find_last_not_of(L"\r\n");
	if (p != std::wstring::npos)
		wmsg.erase(p + 1);
	if (!view)
		view = currentView();
	const UINT_PTR buffer = currentBuffer();
	ErrorEntryDesc res{};
	res.view = view;
	res.style = config.annotationStyle;
	if (forcedMode == MODE_ANNOTATION || (forcedMode == MODE_DEFAULT && config.errorDisplayMode == L"Annotation"))
	{
		if (line == 0)
			line = static_cast<size_t>(host().npp(NPPM_GETCURRENTLINE)) + 1;
		size_t maxannotwidth = 0;
		std::string lineText;
		if (linepos != 0 && sciOn(view, SCI_GETWRAPMODE) == 0)
		{
			// the message under the error's column
			const auto linelen = static_cast<size_t>(sciOn(view, SCI_LINELENGTH, line - 1));
			lineText.assign(linelen + 1, '\0');
			sciOn(view, SCI_GETLINE, line - 1, reinterpret_cast<LPARAM>(lineText.data()));
			if (linepos <= linelen)
			{
				size_t tabwidth = static_cast<size_t>(sciOn(view, SCI_GETTABWIDTH));
				if (tabwidth <= 0)
					tabwidth = 4;
				std::wstring spaces;
				for (size_t i = 0; i + 1 < linepos; ++i)
					spaces += lineText[i] == '\t' ? std::wstring(tabwidth, L' ') : std::wstring(L" ");
				lineText.resize(linepos - 1);
				wmsg.insert(0, spaces);
				std::wstring::size_type oldpos = spaces.length(), pos = wmsg.find(L"\n");
				while (pos != std::wstring::npos)
				{
					maxannotwidth = std::max(maxannotwidth, static_cast<size_t>(sciOn(view, SCI_TEXTWIDTH, 32,
						reinterpret_cast<LPARAM>(utf8(wmsg.substr(oldpos, pos - oldpos)).c_str()))));
					pos += 1;
					wmsg.insert(pos, spaces);
					oldpos = pos + spaces.length();
					pos = wmsg.find(L"\n", pos);
				}
				maxannotwidth = std::max(maxannotwidth, static_cast<size_t>(sciOn(view, SCI_TEXTWIDTH, 32,
					reinterpret_cast<LPARAM>(utf8(wmsg.substr(oldpos)).c_str()))));
			}
			else
				lineText.clear();
		}
		// added to the line's annotation, if any
		res.start = 0;
		std::string msg;
		const auto annotationLength = static_cast<size_t>(sciOn(view, SCI_ANNOTATIONGETTEXT, line - 1));
		if (annotationLength > 0)
		{
			std::string annotation(annotationLength + 1, '\0');
			sciOn(view, SCI_ANNOTATIONGETTEXT, line - 1, reinterpret_cast<LPARAM>(annotation.data()));
			annotation.resize(annotationLength);
			msg = annotation + "\n";
			for (ErrorEntryDesc& e : xmlErrors[buffer])
			{
				if (e.line == line && e.start + e.length == annotationLength)
				{
					e.length += 1;
					break;
				}
			}
			res.start = msg.length();
		}
		const std::string newmsg = utf8(wmsg);
		res.length = newmsg.length();
		msg += newmsg;
		std::string styles(res.start + res.length, static_cast<char>(config.annotationStyle));
		if (res.start > 0)
			sciOn(view, SCI_ANNOTATIONGETSTYLES, line - 1, reinterpret_cast<LPARAM>(styles.data()));
		sciOn(view, SCI_ANNOTATIONSETTEXT, line - 1, reinterpret_cast<LPARAM>(msg.c_str()));
		std::fill_n(styles.begin() + static_cast<long>(res.start), res.length, static_cast<char>(config.annotationStyle));
		sciOn(view, SCI_ANNOTATIONSETSTYLES, line - 1, reinterpret_cast<LPARAM>(styles.data()));
		sciOn(view, SCI_ANNOTATIONSETVISIBLE, ANNOTATION_BOXED);
		hasAnnotations[buffer] = true;
		res.positioned = true;
		res.line = line;
		res.linepos = linepos;
		res.filepos = filepos;
		res.numlines = static_cast<size_t>(std::count(wmsg.begin(), wmsg.end(), L'\n'));
		res.maxannotwidth = maxannotwidth;
		res.width = lineText.empty() ? 0 : static_cast<size_t>(sciOn(view, SCI_TEXTWIDTH, 32, reinterpret_cast<LPARAM>(lineText.c_str())));
	}
	else
	{
		res.numlines = static_cast<size_t>(std::count(wmsg.begin(), wmsg.end(), L'\n'));
		if (linepos != 0)
		{
			error(L"Line " + std::to_wstring(line) + L", pos " + std::to_wstring(linepos) + L":\n" + wmsg);
			res.positioned = true;
			res.line = line;
			res.linepos = linepos;
			res.filepos = filepos;
		}
		else
		{
			error(wmsg);
			res.positioned = false;
		}
	}
	return res;
}

// upstream CMessageDlg: the errors listed, a double click goes to one
QPointer<QDialog> g_messageDlg;
void showErrorsDialog(const std::vector<QString>& lines, const QString& description)
{
	if (!g_messageDlg)
	{
		auto* dlg = new QDialog(mainWindow());
		dlg->setObjectName(QStringLiteral("XMLToolsMessages"));
		dlg->setWindowTitle(QStringLiteral("XML Tools"));
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->resize(640, 320);
		auto* layout = new QVBoxLayout(dlg);
		auto* label = new QLabel(dlg);
		label->setObjectName(QStringLiteral("description"));
		layout->addWidget(label);
		auto* list = new QListWidget(dlg);
		list->setObjectName(QStringLiteral("errors"));
		layout->addWidget(list);
		QObject::connect(list, &QListWidget::itemActivated, dlg, [list](QListWidgetItem* item) {
			const int n = item->data(Qt::UserRole).toInt();
			if (n >= 0)
				highlightError(static_cast<size_t>(n));
			Q_UNUSED(list);
		});
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
		QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
		layout->addWidget(buttons);
		g_messageDlg = dlg;
	}
	g_messageDlg->findChild<QLabel*>(QStringLiteral("description"))->setText(description);
	auto* list = g_messageDlg->findChild<QListWidget*>(QStringLiteral("errors"));
	list->clear();
	int n = 0;
	for (const QString& line : lines)
	{
		auto* item = new QListWidgetItem(line, list);
		item->setData(Qt::UserRole, line.startsWith(QLatin1Char(' ')) ? -1 : n++);
	}
	g_messageDlg->show();
	g_messageDlg->raise();
}

void displayXMLErrors(const std::vector<ErrorEntryType>& errors, NppHandle view, const wchar_t* szDesc, int forcedMode = MODE_DEFAULT)
{
	if (forcedMode == MODE_DIALOG || (forcedMode == MODE_DEFAULT && config.errorDisplayMode == L"Dialog"))
	{
		std::vector<QString> lines;
		for (size_t i = 0; i < errors.size(); ++i)
		{
			const ErrorEntryType& e = errors[i];
			if (config.maxErrorsNum >= 0 && i >= static_cast<size_t>(config.maxErrorsNum))
			{
				const size_t rest = errors.size() - i;
				lines.push_back(rest > 1 ? QStringLiteral("  %1 errors follow but are not displayed").arg(rest)
										 : QStringLiteral("  1 error follows but is not displayed"));
				break;
			}
			registerError({ view, e.positioned, e.line, e.linepos, e.filepos, 1, 0, 0, 0, 0, config.annotationStyle });
			lines.push_back(e.positioned ? QStringLiteral("Line %1, pos %2: %3").arg(e.line).arg(e.linepos).arg(QString::fromStdWString(e.reason))
										 : QString::fromStdWString(e.reason));
		}
		showErrorsDialog(lines, QString::fromWCharArray(szDesc ? szDesc : L""));
	}
	else
	{
		for (size_t i = 0; i < errors.size(); ++i)
		{
			const ErrorEntryType& e = errors[i];
			if (config.maxErrorsNum >= 0 && i >= static_cast<size_t>(config.maxErrorsNum))
				break;
			if (!e.positioned)
			{
				registerError({ view, false, 0, 0, 0, static_cast<size_t>(std::count(e.reason.begin(), e.reason.end(), L'\n')), 0, 0, 0, 0, config.annotationStyle });
				error(e.reason);
			}
			else
				registerError(displayXMLError(e.reason, view, e.line, e.linepos, e.filepos, forcedMode));
		}
	}
	if (forcedMode != MODE_ALERT && config.errorDisplayMode != L"Alert")
		highlightFirstError();
}

// ---- check and validation (upstream ToolsXmlValidate.cpp)

int performXMLCheck(bool informIfNoError)
{
	if (!requireLibxml())
		return -1;
	const NppHandle view = currentView();
	clearErrors(view);
	const std::clock_t start = std::clock();
	auto wrapper = wrapperFor(documentText(view));
	const bool ok = wrapper->checkSyntax();
	dbgln(QStringLiteral("checkSyntax => %1 ms").arg((std::clock() - start) * 1000 / CLOCKS_PER_SEC));
	if (ok)
	{
		if (informIfNoError)
			info(L"No error detected.");
	}
	else
		displayXMLErrors(wrapper->getLastErrors(), view, L"XML Parsing error");
	return ok ? 0 : 1;
}

void autoXMLCheck() { performXMLCheck(false); }
void manualXMLCheck() { performXMLCheck(true); }

// upstream CSelectFileDlg: the schema to validate against, when the document names none
bool selectSchema(const std::wstring& rootElement, std::wstring& file, std::wstring& ns)
{
	static QString lastFile, lastNs;
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("XMLToolsSelectSchema"));
	dlg.setWindowTitle(QStringLiteral("Select XML schema"));
	auto* layout = new QFormLayout(&dlg);
	auto* path = new QLineEdit(lastFile, &dlg);
	path->setObjectName(QStringLiteral("file"));
	auto* browse = new QPushButton(QStringLiteral("..."), &dlg);
	browse->setObjectName(QStringLiteral("browse"));
	auto* row = new QHBoxLayout;
	row->addWidget(path);
	row->addWidget(browse);
	layout->addRow(QStringLiteral("XML Schema file:"), row);
	auto* nsEdit = new QLineEdit(lastNs, &dlg);
	nsEdit->setObjectName(QStringLiteral("namespace"));
	layout->addRow(QStringLiteral("Validation namespace:"), nsEdit);
	auto* sample = new QPlainTextEdit(QStringLiteral("Please select a XML schema file"), &dlg);
	sample->setObjectName(QStringLiteral("sample"));
	sample->setReadOnly(true);
	sample->setMaximumHeight(90);
	layout->addRow(QStringLiteral("Root element sample:"), sample);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addRow(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	// a schema picked: its target namespace, and how the root element would name it
	auto update = [&, rootElement](const QString& chosen) {
		if (rootElement.empty() || !LibXml2Wrapper::available())
			return;
		std::ifstream in(chosen.toStdString(), std::ios::binary);
		const std::string xsd((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		LibXml2Wrapper wrapper(xsd.data(), xsd.size(), chosen.toStdString(), false, wrapperOptions());
		const auto nodes = wrapper.xpathEvaluate(L"/xs:schema/@targetNamespace", L"xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"");
		const QString root = QString::fromStdWString(rootElement);
		if (nodes.size() == 1)
		{
			const QString target = QString::fromStdWString(nodes[0].value);
			nsEdit->setText(target);
			sample->setPlainText(QStringLiteral("<%1\n    xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"\n    xsi:schemaLocation=\"%2 %3\">").arg(root, target, chosen));
		}
		else
		{
			nsEdit->clear();
			sample->setPlainText(QStringLiteral("<%1\n    xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"\n    xsi:noNamespaceSchemaLocation=\"%2\">").arg(root, chosen));
		}
	};
	QObject::connect(browse, &QPushButton::clicked, &dlg, [&] {
		const QString chosen = QFileDialog::getOpenFileName(&dlg, QStringLiteral("XML Schema"), path->text(),
			QStringLiteral("XML Schema (*.xsd);;All files (*)"));
		if (chosen.isEmpty())
			return;
		update(chosen);
		path->setText(chosen);
	});
	if (dlg.exec() != QDialog::Accepted || path->text().isEmpty())
		return false;
	lastFile = path->text();
	lastNs = nsEdit->text();
	file = lastFile.toStdWString();
	ns = lastNs.toStdWString();
	return true;
}

// NPLX: for the tests, the schema the next validation without one uses (no dialog)
std::wstring g_testSchema, g_testSchemaNs;
bool g_testSchemaSet = false;

void XMLValidation(bool informIfNoError)
{
	if (!requireLibxml())
		return;
	const NppHandle view = currentView();
	clearErrors(view);
	const std::string text = documentText(view);
	auto wrapper = wrapperFor(text);
	if (!wrapper->checkSyntax())
	{
		info(L"Please fix xml syntax first.");
		return;
	}
	const std::wstring xsi = L"xmlns:xsi='http://www.w3.org/2001/XMLSchema-instance'";
	bool hasSchemaOrDTD = !wrapper->xpathEvaluate(L"/*/@xsi:noNamespaceSchemaLocation", xsi).empty()
		|| !wrapper->xpathEvaluate(L"/*/@xsi:schemaLocation", xsi).empty();
	if (!hasSchemaOrDTD)
	{
		// a DOCTYPE before the root element
		QuickXml::XmlParser parser(text.data(), text.size());
		QuickXml::XmlToken token = QuickXml::undefinedToken;
		do
		{
			token = parser.parseUntil(QuickXml::XmlTokenType::DeclarationBeg | QuickXml::XmlTokenType::TagOpening);
			if (token.type == QuickXml::XmlTokenType::DeclarationBeg && !std::strncmp(token.chars, "<!DOCTYPE", 9))
				break;
		} while (token.type != QuickXml::XmlTokenType::EndOfFile && token.type != QuickXml::XmlTokenType::TagOpening);
		hasSchemaOrDTD = token.type == QuickXml::XmlTokenType::DeclarationBeg;
	}
	bool ok = false;
	if (hasSchemaOrDTD)
		ok = wrapper->checkValidity();
	else
	{
		std::wstring file, ns;
		if (g_testSchemaSet)
		{
			file = g_testSchema;
			ns = g_testSchemaNs;
		}
		else
		{
			const auto nodes = wrapper->xpathEvaluate(L"/*", L"");
			if (!selectSchema(nodes.size() == 1 ? nodes[0].name : std::wstring(), file, ns))
				return;
		}
		ok = wrapper->checkValidity(file, ns);
	}
	if (ok)
	{
		if (informIfNoError)
			info(L"No error detected.");
	}
	else
		displayXMLErrors(wrapper->getLastErrors(), view, L"XML Validation error");
}

void autoValidation() { XMLValidation(false); }
void manualValidation() { XMLValidation(true); }

// ---- pretty print (upstream ToolsPrettyPrintFast.cpp)

enum class PrettyMode { Normal, Attributes, IndentOnly, Linearize };

void prettyPrint(ScintillaDoc& doc, PrettyMode mode)
{
	std::string text = doc.GetWorkText();
	if (text.empty())
		return;
	const std::wstring& engine = config.formatingEngine;
	std::string out;
	if (engine == L"QuickXml")
	{
		QuickXml::XmlFormaterParamsType params;
		params.indentChars = doc.Tab();
		params.eolChars = doc.EOL();
		params.maxIndentLevel = static_cast<size_t>(std::max(0, config.maxIndentLevel));
		params.ensureConformity = config.ensureConformity;
		params.autoCloseTags = config.ppAutoclose;
		params.indentAttributes = mode == PrettyMode::Attributes || mode == PrettyMode::IndentOnly;
		params.indentOnly = mode == PrettyMode::IndentOnly;
		params.applySpacePreserve = config.applySpacePreserve;
		QuickXml::XmlFormater formater(text.data(), text.size(), params);
		std::stringstream* result = mode == PrettyMode::Linearize ? formater.linearize() : formater.prettyPrint();
		out = result->str();
	}
	else if (engine == L"StringXml")
	{
		StringXml::XmlFormaterParamsType params;
		params.indentChars = doc.Tab();
		params.eolChars = doc.EOL();
		params.autoCloseTags = config.ppAutoclose;
		StringXml::XmlFormater formater(&text, params);
		switch (mode)
		{
			case PrettyMode::Normal: formater.prettyPrint(); break;
			case PrettyMode::Attributes: formater.prettyPrintAttr(); break;
			case PrettyMode::IndentOnly: formater.prettyPrintIndent(); break;
			case PrettyMode::Linearize: formater.linearize(); break;
		}
		out = text;
	}
	else // SimpleXml
	{
		SimpleXml::PrettyPrintParms parms;
		parms.eol = mode == PrettyMode::Linearize ? "" : doc.EOL();
		parms.tab = mode == PrettyMode::Linearize ? "" : doc.Tab();
		parms.insertIndents = mode != PrettyMode::Linearize;
		parms.insertNewLines = mode != PrettyMode::Linearize;
		parms.removeWhitespace = true;
		parms.autocloseEmptyElements = config.ppAutoclose;
		if (config.maxIndentLevel > 0 && mode != PrettyMode::Linearize)
			parms.maxElementDepth = config.maxIndentLevel;
		parms.keepExistingBreaks = mode == PrettyMode::IndentOnly;
		parms.indentAttributes = mode == PrettyMode::Attributes;
		try
		{
			SimpleXml::ChunkedStream stream(text.data(), text.size());
			auto printer = SimpleXml::PrettyPrinter(stream, parms);
			printer.Convert();
			out = printer.Stream()->str();
		}
		catch (const std::exception& e)
		{
			error(wide(e.what()));
			return;
		}
	}
	doc.SetWorkText(out);
	if (mode != PrettyMode::IndentOnly || engine != L"SimpleXml")
		doc.SetScrollWidth(80);
}

void runPretty(PrettyMode mode, const char* name)
{
	multiDocumentCommand(QString::fromLatin1(name) + QStringLiteral(" (") + QString::fromStdWString(config.formatingEngine) + QStringLiteral(")"),
		[mode](ScintillaDoc& doc) { prettyPrint(doc, mode); }, config.doPrettyPrintAllOpenFiles);
	setAutoXMLType();
}

void nppPrettyPrintXmlFast() { runPretty(PrettyMode::Normal, "PrettyPrint"); }
void nppPrettyPrintXmlAttrFast() { runPretty(PrettyMode::Attributes, "PrettyPrintAttr"); }
void nppPrettyPrintXmlIndentOnlyFast() { runPretty(PrettyMode::IndentOnly, "PrettyPrintIndentOnly"); }
void nppLinearizeXmlFast() { runPretty(PrettyMode::Linearize, "Linearize"); }

void nppTokenizeXmlFast()
{
	ScintillaDoc doc(currentView());
	const std::string text = doc.GetWorkText();
	QuickXml::XmlFormaterParamsType params;
	params.indentChars = doc.Tab();
	params.eolChars = doc.EOL();
	QuickXml::XmlFormater formater(text.data(), text.size(), params);
	const std::string tokens = formater.debugTokens("\n", true);
	for (const QString& line : QString::fromStdString(tokens).split(QLatin1Char('\n'), Qt::SkipEmptyParts))
		dbgln(line);
	dbgln(QStringLiteral("Tokenize: see above"));
}

// ---- escape (upstream ToolsConvert.cpp)

void strreplaceall(std::string& str, const char* find, const char* replacement)
{
	auto curpos = str.size();
	const auto findSize = std::strlen(find);
	while (curpos != std::string::npos && (curpos = str.rfind(find, curpos)) != std::string::npos)
	{
		str.replace(curpos, findSize, replacement);
		if (curpos == 0)
			break;
		--curpos;
	}
}

bool selection(NppHandle view, Sci_Position& start, std::string& text)
{
	start = sciOn(view, SCI_GETSELECTIONSTART);
	const Sci_Position end = sciOn(view, SCI_GETSELECTIONEND);
	if (end <= start)
	{
		error(L"Please select text to transform before you call the function.");
		return false;
	}
	text.assign(static_cast<size_t>(end - start) + 1, '\0');
	sciOn(view, SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(text.data()));
	text.resize(static_cast<size_t>(end - start));
	return true;
}

void replaceSelection(NppHandle view, Sci_Position start, const std::string& text)
{
	sciOn(view, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(text.c_str()));
	sciOn(view, SCI_SETCURRENTPOS, static_cast<WPARAM>(start));
	sciOn(view, SCI_SETANCHOR, static_cast<WPARAM>(start + static_cast<Sci_Position>(text.length())));
}

void nppConvertText2XML()
{
	const NppHandle view = currentView();
	if (sciOn(view, SCI_GETREADONLY))
		return;
	Sci_Position start;
	std::string str;
	if (!selection(view, start, str))
		return;
	if (config.convertApos) strreplaceall(str, "&apos;", "'");
	if (config.convertQuote) strreplaceall(str, "&quot;", "\"");
	if (config.convertLt) strreplaceall(str, "&lt;", "<");
	if (config.convertGt) strreplaceall(str, "&gt;", ">");
	if (config.convertAmp) strreplaceall(str, "&amp;", "&");
	replaceSelection(view, start, str);
}

void nppConvertXML2Text()
{
	const NppHandle view = currentView();
	if (sciOn(view, SCI_GETREADONLY))
		return;
	Sci_Position start;
	std::string str;
	if (!selection(view, start, str))
		return;
	if (config.convertAmp) strreplaceall(str, "&", "&amp;");
	if (config.convertApos) strreplaceall(str, "'", "&apos;");
	if (config.convertQuote) strreplaceall(str, "\"", "&quot;");
	if (config.convertLt) strreplaceall(str, "<", "&lt;");
	if (config.convertGt) strreplaceall(str, ">", "&gt;");
	replaceSelection(view, start, str);
}

// ---- comments (upstream ToolsComment.cpp): nested comments kept as <!{n}** ... **{n}>

int validateSelectionForComment(const std::string& str, std::string::size_type sellength)
{
	std::stack<int> checkstack;
	std::string::size_type curpos = 0;
	int errflag = 0;
	while (curpos <= sellength && !errflag && (curpos = str.find_first_of("<-*", curpos)) != std::string::npos)
	{
		if (curpos > sellength)
			break;
		if (!str.compare(curpos, 4, "<!--"))
			checkstack.push(0);
		if (!str.compare(curpos, 3, "-->"))
		{
			if (!checkstack.empty())
			{
				if (checkstack.top() != 0)
					errflag = checkstack.top();
				else
					checkstack.pop();
			}
			else
			{
				errflag = -3;
				break;
			}
		}
		if (!str.compare(curpos, 3, "<![")) // NPLX: upstream's check, kept as it is ("<![" ... "]**")
		{
			const auto endvalpos = str.find("]**", curpos);
			if (endvalpos != std::string::npos)
				checkstack.push(std::atoi(str.substr(curpos + 3, endvalpos).c_str()));
		}
		if (!str.compare(curpos, 3, "**["))
		{
			if (!checkstack.empty())
			{
				const auto endvalpos = str.find("]>", curpos);
				if (endvalpos != std::string::npos && std::atoi(str.substr(curpos + 3, endvalpos).c_str()) != checkstack.top())
					errflag = -2;
				else
					checkstack.pop();
			}
			else
			{
				errflag = -4;
				break;
			}
		}
		++curpos;
	}
	if (!checkstack.empty())
		errflag = -1;
	return errflag;
}

// replaces, from the end, each occurrence; nothing found at 0 ends it
template <typename F> void eachFromEnd(std::string& str, std::string::size_type& sellength, const char* what, F action)
{
	std::string::size_type curpos = sellength;
	while (curpos != std::string::npos && (curpos = str.rfind(what, curpos)) != std::string::npos)
	{
		action(curpos);
		if (curpos == 0)
			break;
		--curpos;
	}
}

void commentSelection()
{
	const NppHandle view = currentView();
	if (sciOn(view, SCI_GETREADONLY))
		return;
	Sci_Position selstart;
	std::string str;
	if (!selection(view, selstart, str))
		return;
	// NPLX: upstream meant to leave the trailing line breaks out, but its loop tested the string's terminator: the whole
	// selection is commented, as there
	std::string::size_type sellength = str.size();
	const int errflag = validateSelectionForComment(str, sellength);
	if (errflag != 0)
	{
		if (!nplx::askYesNo(kPluginName, "The current selection covers part of another comment.\nUncomment process may be not applicable.\n\n"
										 "Do you want to continue ? Error code " + std::to_string(errflag)))
			return;
	}
	eachFromEnd(str, sellength, "<!{", [&](std::string::size_type curpos) {
		const auto endvalpos = str.find("}**", curpos);
		const int endval = std::atoi(str.substr(curpos + 3, endvalpos).c_str());
		const std::string tmp = "<!{" + std::to_string(endval + 1) + "}**";
		str.replace(curpos, endvalpos - curpos + 3, tmp);
		sellength += tmp.size() - (endvalpos - curpos + 3);
	});
	eachFromEnd(str, sellength, "**{", [&](std::string::size_type curpos) {
		const auto endvalpos = str.find("}>", curpos);
		const int endval = std::atoi(str.substr(curpos + 3, endvalpos).c_str());
		const std::string tmp = "**{" + std::to_string(endval + 1) + "}>";
		str.replace(curpos, endvalpos - curpos + 2, tmp);
		sellength += tmp.size() - (endvalpos - curpos + 2);
	});
	eachFromEnd(str, sellength, "<!--", [&](std::string::size_type curpos) {
		str.replace(curpos, 4, "<!{1}**");
		sellength += 3;
	});
	eachFromEnd(str, sellength, "-->", [&](std::string::size_type curpos) {
		str.replace(curpos, 3, "**{1}>");
		sellength += 3;
	});
	str.insert(0, "<!--");
	sellength += 4;
	str.insert(sellength, "-->");
	sellength += 3;
	sciOn(view, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(str.c_str()));
	sciOn(view, SCI_SETCURRENTPOS, static_cast<WPARAM>(selstart));
	sciOn(view, SCI_SETANCHOR, static_cast<WPARAM>(selstart + static_cast<Sci_Position>(sellength)));
}

void uncommentSelection()
{
	const NppHandle view = currentView();
	if (sciOn(view, SCI_GETREADONLY))
		return;
	Sci_Position selstart;
	std::string str;
	if (!selection(view, selstart, str))
		return;
	std::string::size_type sellength = str.size();
	const int errflag = validateSelectionForComment(str, sellength);
	if (errflag != 0)
	{
		error(L"Unable to uncomment the current selection.\nError code is " + std::to_wstring(errflag) + L".");
		return;
	}
	eachFromEnd(str, sellength, "-->", [&](std::string::size_type curpos) {
		str.erase(curpos, 3);
		sellength -= 3;
	});
	eachFromEnd(str, sellength, "<!--", [&](std::string::size_type curpos) {
		str.erase(curpos, 4);
		sellength -= 4;
	});
	eachFromEnd(str, sellength, "<!{", [&](std::string::size_type curpos) {
		const auto endvalpos = str.find("}**", curpos);
		const int endval = std::atoi(str.substr(curpos + 3, endvalpos).c_str());
		const std::string tmp = endval > 1 ? "<!{" + std::to_string(endval - 1) + "}**" : "<!--";
		str.replace(curpos, endvalpos - curpos + 3, tmp);
		sellength += tmp.size() - (endvalpos - curpos + 3);
	});
	eachFromEnd(str, sellength, "**{", [&](std::string::size_type curpos) {
		const auto endvalpos = str.find("}>", curpos);
		const int endval = std::atoi(str.substr(curpos + 3, endvalpos).c_str());
		const std::string tmp = endval > 1 ? "**{" + std::to_string(endval - 1) + "}>" : "-->";
		str.replace(curpos, endvalpos - curpos + 2, tmp);
		sellength += tmp.size() - (endvalpos - curpos + 2);
	});
	sciOn(view, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(str.c_str()));
	sciOn(view, SCI_SETCURRENTPOS, static_cast<WPARAM>(selstart));
	sciOn(view, SCI_SETANCHOR, static_cast<WPARAM>(selstart + static_cast<Sci_Position>(sellength)));
}

// ---- the editor (upstream ToolsEditor.cpp): "</tag>" after a typed "<tag ...>"

void closeXMLTag()
{
	const NppHandle view = currentView();
	char buf[512];
	const Sci_Position currentPos = sciOn(view, SCI_GETCURRENTPOS);
	const Sci_Position startPos = std::max<Sci_Position>(0, currentPos - static_cast<Sci_Position>(sizeof(buf) - 1));
	const Sci_Position size = currentPos - startPos;
	if (size < 3)
		return;
	Sci_TextRangeFull tr{ { startPos, currentPos }, buf };
	sciOn(view, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
	const char before = buf[size - 2];
	if (before == '/' || before == '-' || before == '?' || before == ']' || before == ')' || before == '%')
		return;
	const char* pBegin = &buf[0];
	const char* pCur = &buf[size - 2];
	for (; pCur > pBegin && *pCur != '<' && *pCur != '>';)
		--pCur;
	std::string insert = "</";
	if (*pCur == '<')
	{
		++pCur;
		if (*pCur == '/' || *pCur == '!' || *pCur == '?' || *pCur == '[' || *pCur == '%')
			return;
		while (*pCur != '>' && *pCur != ' ' && *pCur != '\n' && *pCur != '\r' && *pCur != '\t')
		{
			if (insert.size() >= 514)
				return;
			insert += *pCur++;
		}
	}
	insert += '>';
	if (insert.size() > 3)
	{
		sciOn(view, SCI_BEGINUNDOACTION);
		sciOn(view, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(insert.c_str()));
		sciOn(view, SCI_SETSEL, static_cast<WPARAM>(currentPos), currentPos);
		sciOn(view, SCI_ENDUNDOACTION);
	}
}

// ---- XPath (upstream ToolsXPath.cpp)

std::wstring currentXPath(int xpathMode)
{
	const NppHandle view = currentView();
	const std::string data = documentText(view);
	const auto pos = static_cast<size_t>(sciOn(view, SCI_GETCURRENTPOS));
	QuickXml::XmlFormaterParamsType params = QuickXml::XmlFormater::getDefaultParams();
	if ((xpathMode & XPATH_MODE_KEEPIDATTRIBUTE) != 0 && !config.identityAttributes.empty())
	{
		params.dumpIdAttributesName = config.dumpAttributeName;
		for (const QString& attr : QString::fromStdWString(config.identityAttributes).split(QLatin1Char(';'), Qt::SkipEmptyParts))
			params.identityAttribues.push_back(attr.toStdString());
	}
	QuickXml::XmlFormater formater(data.data(), data.size(), params);
	return wide(formater.currentPath(pos, xpathMode)->str());
}

void printCurrentXPathInStatusbar()
{
	int mode = XPATH_MODE_WITHNAMESPACE | XPATH_MODE_KEEPIDATTRIBUTE;
	if (config.printXPathIndex)
		mode |= XPATH_MODE_WITHNODEINDEX;
	std::wstring path = currentXPath(mode);
	if (path.empty())
		path = L" ";
	host().setStatus(utf8(path));
}

void getCurrentXPath(bool precise)
{
	int mode = precise ? (XPATH_MODE_WITHNAMESPACE | XPATH_MODE_KEEPIDATTRIBUTE) : XPATH_MODE_BASIC;
	if (config.printXPathIndex)
		mode |= XPATH_MODE_WITHNODEINDEX;
	const std::wstring path = currentXPath(mode);
	if (path.empty())
	{
		info(L"Current node cannot be resolved.");
		return;
	}
	QGuiApplication::clipboard()->setText(QString::fromStdWString(path));
	info(path + L"\n\n(Path has been copied into clipboard)");
}

void getCurrentXPathStd() { getCurrentXPath(false); }
void getCurrentXPathPredicate() { getCurrentXPath(true); }

// upstream CXPathEvalDlg
QPointer<QDialog> g_xpathDlg;
void evaluateXPath()
{
	if (!g_xpathDlg)
	{
		auto* dlg = new QDialog(mainWindow());
		dlg->setObjectName(QStringLiteral("XMLToolsXPath"));
		dlg->setWindowTitle(QStringLiteral("XPath expression evaluation"));
		dlg->resize(700, 420);
		auto* layout = new QVBoxLayout(dlg);
		auto* form = new QFormLayout;
		auto* expression = new QLineEdit(dlg);
		expression->setObjectName(QStringLiteral("expression"));
		form->addRow(QStringLiteral("XPath expression:"), expression);
		auto* ns = new QLineEdit(dlg);
		ns->setObjectName(QStringLiteral("namespace"));
		form->addRow(QStringLiteral("Namespace definition:"), ns);
		auto* nfo = new QLabel(QStringLiteral("If your expression requires namespaces, please declare them in \"Namespace definition\" field the "
											  "same way you declare namespaces in xml, for instance:\nxmlns:npp='http://notepad-plus-plus.org' "
											  "xmlns:a='another-namespace'"), dlg);
		nfo->setWordWrap(true);
		form->addRow(QString(), nfo);
		layout->addLayout(form);
		auto* buttons = new QHBoxLayout;
		buttons->addStretch();
		auto* evaluate = new QPushButton(QStringLiteral("&Evaluate"), dlg);
		evaluate->setObjectName(QStringLiteral("evaluate"));
		evaluate->setDefault(true);
		auto* copy = new QPushButton(QStringLiteral("&Copy to clipboard"), dlg);
		copy->setObjectName(QStringLiteral("copy"));
		auto* clear = new QPushButton(QStringLiteral("C&lear list"), dlg);
		clear->setObjectName(QStringLiteral("clear"));
		buttons->addWidget(evaluate);
		buttons->addWidget(copy);
		buttons->addWidget(clear);
		layout->addLayout(buttons);
		auto* results = new QTableWidget(0, 3, dlg);
		results->setObjectName(QStringLiteral("results"));
		results->setHorizontalHeaderLabels({ QStringLiteral("Type"), QStringLiteral("Name"), QStringLiteral("Value") });
		results->horizontalHeader()->setStretchLastSection(true);
		results->setColumnWidth(0, 100);
		results->setColumnWidth(1, 150);
		results->setEditTriggers(QAbstractItemView::NoEditTriggers);
		results->setSelectionBehavior(QAbstractItemView::SelectRows);
		results->verticalHeader()->hide();
		layout->addWidget(results);
		auto addRow = [results](const QString& type, const QString& name, const QString& value) {
			const int row = results->rowCount();
			results->insertRow(row);
			results->setItem(row, 0, new QTableWidgetItem(type));
			results->setItem(row, 1, new QTableWidgetItem(name));
			results->setItem(row, 2, new QTableWidgetItem(value));
		};
		QObject::connect(evaluate, &QPushButton::clicked, dlg, [=] {
			results->setRowCount(0);
			if (expression->text().isEmpty())
			{
				error(L"Empty expression; evaluation aborted.");
				return;
			}
			if (!requireLibxml())
				return;
			const NppHandle view = currentView();
			auto wrapper = wrapperFor(documentText(view));
			const auto nodes = wrapper->xpathEvaluate(expression->text().toStdWString(), ns->text().toStdWString());
			const auto errors = wrapper->getLastErrors();
			if (!errors.empty())
			{
				displayXMLErrors(errors, view, L"Error: unable to parse XML", MODE_ALERT);
				return;
			}
			if (nodes.empty())
				addRow(QString(), QStringLiteral("No result"), QString());
			for (const XPathResultEntryType& n : nodes)
				addRow(QString::fromStdWString(n.type), QString::fromStdWString(n.name), QString::fromStdWString(n.value));
		});
		QObject::connect(expression, &QLineEdit::returnPressed, evaluate, &QPushButton::click);
		QObject::connect(copy, &QPushButton::clicked, dlg, [=] {
			QString text;
			for (int r = 0; r < results->rowCount(); ++r)
				text += QStringLiteral("%1\t%2\t%3\n").arg(results->item(r, 0)->text(), results->item(r, 1)->text(), results->item(r, 2)->text());
			if (text.isEmpty())
			{
				info(L"Result is empty.");
				return;
			}
			QGuiApplication::clipboard()->setText(text);
			info(L"Result has been copied into clipboard.");
		});
		QObject::connect(clear, &QPushButton::clicked, results, [results] { results->setRowCount(0); });
		g_xpathDlg = dlg;
	}
	g_xpathDlg->show();
	g_xpathDlg->raise();
	g_xpathDlg->activateWindow();
	g_xpathDlg->findChild<QLineEdit*>(QStringLiteral("expression"))->setFocus();
}

// ---- XSL transformation (upstream CXSLTransformDlg)

bool xslTransform(const QString& file, const QString& options)
{
	if (file.isEmpty())
	{
		error(L"Cannot continue, missing parameters. Please select a file.");
		return false;
	}
	if (!requireLibxml())
		return false;
	const NppHandle view = currentView();
	auto wrapper = wrapperFor(documentText(view));
	XSLTransformResultType res;
	if (!wrapper->xslTransform(file.toStdWString(), &res, options.toStdWString()))
	{
		displayXMLErrors(wrapper->getLastErrors(), view, L"Error while XSL transformation");
		return false;
	}
	host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
	host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(res.data.c_str()));
	return true;
}

QPointer<QDialog> g_xslDlg;
void performXSLTransform()
{
	if (!g_xslDlg)
	{
		auto* dlg = new QDialog(mainWindow());
		dlg->setObjectName(QStringLiteral("XMLToolsXSLT"));
		dlg->setWindowTitle(QStringLiteral("XSL Transformation"));
		dlg->resize(560, 160);
		auto* layout = new QFormLayout(dlg);
		auto* file = new QLineEdit(dlg);
		file->setObjectName(QStringLiteral("file"));
		auto* browse = new QPushButton(QStringLiteral("..."), dlg);
		browse->setObjectName(QStringLiteral("browse"));
		auto* row = new QHBoxLayout;
		row->addWidget(file);
		row->addWidget(browse);
		layout->addRow(QStringLiteral("XSL file (or XML file when the current document is the stylesheet):"), row);
		auto* options = new QLineEdit(dlg);
		options->setObjectName(QStringLiteral("options"));
		options->setPlaceholderText(QStringLiteral("param1=value1 param2='value 2'"));
		layout->addRow(QStringLiteral("XSLT parameters:"), options);
		auto* transform = new QPushButton(QStringLiteral("&Transform"), dlg);
		transform->setObjectName(QStringLiteral("transform"));
		transform->setDefault(true);
		auto* buttons = new QDialogButtonBox(dlg);
		buttons->addButton(transform, QDialogButtonBox::ActionRole);
		buttons->addButton(QDialogButtonBox::Close);
		layout->addRow(buttons);
		QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
		QObject::connect(browse, &QPushButton::clicked, dlg, [dlg, file] {
			const QString chosen = QFileDialog::getOpenFileName(dlg, QStringLiteral("XSL file"), file->text(),
				QStringLiteral("XML/XSL Files (*.xml *.xsl *.xslt);;All files (*)"));
			if (!chosen.isEmpty())
				file->setText(chosen);
		});
		QObject::connect(transform, &QPushButton::clicked, dlg, [file, options] { xslTransform(file->text(), options->text()); });
		g_xslDlg = dlg;
	}
	g_xslDlg->show();
	g_xslDlg->raise();
	g_xslDlg->activateWindow();
}

// ---- options (upstream COptionsDlg, a property grid)

void optionsDlg()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("XMLToolsOptions"));
	dlg.setWindowTitle(QStringLiteral("XML Tools options"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* tabs = new QTabWidget(&dlg);
	layout->addWidget(tabs);

	auto* general = new QWidget;
	auto* form = new QFormLayout(general);
	auto combo = [&](const char* name, QStringList items, const std::wstring& value) {
		auto* c = new QComboBox(general);
		c->setObjectName(QString::fromLatin1(name));
		c->addItems(items);
		c->setCurrentText(QString::fromStdWString(value));
		return c;
	};
	auto spin = [&](const char* name, int min, int max, int value) {
		auto* s = new QSpinBox(general);
		s->setObjectName(QString::fromLatin1(name));
		s->setRange(min, max);
		s->setValue(value);
		return s;
	};
	auto check = [&](QWidget* parent, const char* name, const QString& text, bool value) {
		auto* c = new QCheckBox(text, parent);
		c->setObjectName(QString::fromLatin1(name));
		c->setChecked(value);
		return c;
	};
	auto* engine = combo("formatingEngine", { QStringLiteral("QuickXml"), QStringLiteral("SimpleXml"), QStringLiteral("StringXml") }, config.formatingEngine);
	form->addRow(QStringLiteral("Formatting engine:"), engine);
	auto* maxIndent = spin("maxIndentLevel", 0, 1000, config.maxIndentLevel);
	form->addRow(QStringLiteral("Max indent level (0: no limit):"), maxIndent);
	auto* ppAutoclose = check(general, "ppAutoclose", QStringLiteral("Auto-close empty elements (<a></a> becomes <a/>)"), config.ppAutoclose);
	form->addRow(ppAutoclose);
	auto* conformity = check(general, "ensureConformity", QStringLiteral("Ensure conformity (no change of the text content)"), config.ensureConformity);
	form->addRow(conformity);
	auto* spacePreserve = check(general, "applySpacePreserve", QStringLiteral("Apply xml:space=\"preserve\""), config.applySpacePreserve);
	form->addRow(spacePreserve);
	auto* displayMode = combo("errorDisplayMode", { QStringLiteral("Annotation"), QStringLiteral("Dialog"), QStringLiteral("Alert") }, config.errorDisplayMode);
	form->addRow(QStringLiteral("Errors display mode:"), displayMode);
	auto* annotationStyle = spin("annotationStyle", 0, 255, config.annotationStyle);
	form->addRow(QStringLiteral("Annotation style:"), annotationStyle);
	auto* highlightStyle = spin("annotationHighlightStyle", 0, 255, config.annotationHighlightStyle);
	form->addRow(QStringLiteral("Current annotation style:"), highlightStyle);
	auto* maxErrors = spin("maxErrorsNum", -1, 10000, config.maxErrorsNum);
	form->addRow(QStringLiteral("Max errors displayed (-1: all):"), maxErrors);
	tabs->addTab(general, QStringLiteral("General"));

	auto* xpath = new QWidget;
	auto* xform = new QFormLayout(xpath);
	auto* onStatus = check(xpath, "xpathOnStatusbar", QStringLiteral("Show the current XPath in the status bar"), config.xpathOnStatusbar);
	xform->addRow(onStatus);
	auto* dumpName = check(xpath, "dumpAttributeName", QStringLiteral("Write the identity attributes' names"), config.dumpAttributeName);
	xform->addRow(dumpName);
	auto* printIndex = check(xpath, "printXPathIndex", QStringLiteral("Write the node index"), config.printXPathIndex);
	xform->addRow(printIndex);
	auto* identity = new QLineEdit(QString::fromStdWString(config.identityAttributes), xpath);
	identity->setObjectName(QStringLiteral("identityAttributes"));
	xform->addRow(QStringLiteral("Identity attributes (;-separated):"), identity);
	tabs->addTab(xpath, QStringLiteral("XPath"));

	auto* escape = new QWidget;
	auto* eform = new QVBoxLayout(escape);
	auto* amp = check(escape, "convertAmp", QStringLiteral("& ↔ &&amp;"), config.convertAmp);
	auto* lt = check(escape, "convertLt", QStringLiteral("< ↔ &&lt;"), config.convertLt);
	auto* gt = check(escape, "convertGt", QStringLiteral("> ↔ &&gt;"), config.convertGt);
	auto* quote = check(escape, "convertQuote", QStringLiteral("\" ↔ &&quot;"), config.convertQuote);
	auto* apos = check(escape, "convertApos", QStringLiteral("' ↔ &&apos;"), config.convertApos);
	for (QCheckBox* c : { amp, lt, gt, quote, apos })
		eform->addWidget(c);
	eform->addStretch();
	tabs->addTab(escape, QStringLiteral("Escape"));

	auto* toolbar = new QWidget;
	auto* tform = new QVBoxLayout(toolbar);
	auto* tbEnabled = check(toolbar, "tbEnabled", QStringLiteral("Toolbar icons (restart NotePadLX to apply)"), config.tbEnabled);
	tform->addWidget(tbEnabled);
	std::map<std::string, QCheckBox*> tbChecks;
	for (const char* key : kToolbarKeys)
	{
		tbChecks[key] = check(toolbar, key, QString::fromLatin1(key + 2), config.tb[key]);
		tform->addWidget(tbChecks[key]);
	}
	auto* scroll = new QScrollArea;
	scroll->setWidget(toolbar);
	scroll->setWidgetResizable(true);
	tabs->addTab(scroll, QStringLiteral("Toolbar"));

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	config.formatingEngine = engine->currentText().toStdWString();
	config.maxIndentLevel = maxIndent->value();
	config.ppAutoclose = ppAutoclose->isChecked();
	config.ensureConformity = conformity->isChecked();
	config.applySpacePreserve = spacePreserve->isChecked();
	config.errorDisplayMode = displayMode->currentText().toStdWString();
	config.annotationStyle = annotationStyle->value();
	config.annotationHighlightStyle = highlightStyle->value();
	config.maxErrorsNum = maxErrors->value();
	config.xpathOnStatusbar = onStatus->isChecked();
	config.dumpAttributeName = dumpName->isChecked();
	config.printXPathIndex = printIndex->isChecked();
	config.identityAttributes = identity->text().toStdWString();
	config.convertAmp = amp->isChecked();
	config.convertLt = lt->isChecked();
	config.convertGt = gt->isChecked();
	config.convertQuote = quote->isChecked();
	config.convertApos = apos->isChecked();
	config.tbEnabled = tbEnabled->isChecked();
	for (auto& [key, c] : tbChecks)
		config.tb[key] = c->isChecked();
	writeConfig();
}

void showDebugDlg()
{
	static QPointer<QDialog> dlg;
	if (!dlg)
	{
		dlg = new QDialog(mainWindow());
		dlg->setObjectName(QStringLiteral("XMLToolsDebug"));
		dlg->setWindowTitle(QStringLiteral("XML Tools debug window"));
		dlg->resize(600, 400);
		auto* layout = new QVBoxLayout(dlg);
		g_logView = new QPlainTextEdit(dlg);
		g_logView->setObjectName(QStringLiteral("log"));
		g_logView->setReadOnly(true);
		g_logView->setPlainText(g_log.join(QLatin1Char('\n')));
		layout->addWidget(g_logView);
		auto* clear = new QPushButton(QStringLiteral("Clear"), dlg);
		QObject::connect(clear, &QPushButton::clicked, dlg, [] {
			g_log.clear();
			g_logView->clear();
		});
		layout->addWidget(clear, 0, Qt::AlignRight);
	}
	dlg->show();
	dlg->raise();
}

void aboutBox()
{
	nplx::showAbout(NPLX_PORT_INFO, std::string("XML API: libxml2 and libxslt (") + (LibXml2Wrapper::available() ? "loaded" : utf8(LibXml2Wrapper::loadError())) + ")\nGNU GPL v3.");
}

// ---- the menu (upstream nppMenu.cpp)

std::vector<FuncItem> g_menu;
struct MenuIndex
{
	int toggleCheckXML, checkXML, toggleValidation, validate, firstError, previousError, nextError, lastError, toggleCloseTag,
		toggleAutoXMLType, togglePreventXXE, toggleAllowHuge, prettyPrint, prettyPrintAttr, prettyPrintIndentOnly, linearize,
		toggleAllFiles, tokenize, currentPath, currentPathNS, evalXPath, xslTransform, escape, unescape, comment, uncomment,
		options, debug, about;
} idx;

ShortcutKey* shortcut(unsigned char key)
{
	static std::vector<std::unique_ptr<ShortcutKey>> keys;
	keys.push_back(std::make_unique<ShortcutKey>(ShortcutKey{ true, true, true, key })); // Ctrl+Alt+Shift, as upstream
	return keys.back().get();
}

int addItem(const char* title, PFUNCPLUGINCMD fn, bool checked = false, ShortcutKey* key = nullptr)
{
	FuncItem item{};
	nplx::setItemName(item, title);
	item._pFunc = fn;
	item._init2Check = checked;
	item._pShKey = key;
	g_menu.push_back(item);
	return static_cast<int>(g_menu.size() - 1);
}

void addSeparator() { g_menu.push_back(FuncItem{}); }

void toggle(int index, bool& value)
{
	value = !value;
	host().setMenuCheck(g_menu[static_cast<size_t>(index)], value);
	g_menu[static_cast<size_t>(index)]._init2Check = value;
	writeConfig();
}

void buildMenu()
{
	if (!g_menu.empty())
		return;
	readConfig();
	g_menu.reserve(40);
	idx.toggleCheckXML = addItem("Enable XML syntax auto-check", [] { toggle(idx.toggleCheckXML, config.doCheckXML); }, config.doCheckXML);
	idx.checkXML = addItem("Check XML syntax now", manualXMLCheck);
	addSeparator();
	idx.toggleValidation = addItem("Enable auto-validation", [] { toggle(idx.toggleValidation, config.doValidation); }, config.doValidation);
	idx.validate = addItem("Validate now", manualValidation, false, shortcut('M'));
	idx.firstError = addItem("First error", highlightFirstError);
	idx.previousError = addItem("Previous error", highlightPreviousError);
	idx.nextError = addItem("Next error", highlightNextError);
	idx.lastError = addItem("Last error", highlightLastError);
	addSeparator();
	idx.toggleCloseTag = addItem("Tag auto-close", [] { toggle(idx.toggleCloseTag, config.doCloseTag); }, config.doCloseTag);
	addSeparator();
	idx.toggleAutoXMLType = addItem("Set XML type automatically", [] { toggle(idx.toggleAutoXMLType, config.doAutoXMLType); }, config.doAutoXMLType);
	idx.togglePreventXXE = addItem("Prevent XXE", [] { toggle(idx.togglePreventXXE, config.doPreventXXE); }, config.doPreventXXE);
	idx.toggleAllowHuge = addItem("Allow huge files", [] { toggle(idx.toggleAllowHuge, config.doAllowHuge); }, config.doAllowHuge);
	addSeparator();
	idx.prettyPrint = addItem("Pretty print", nppPrettyPrintXmlFast, false, shortcut('B'));
	idx.prettyPrintAttr = addItem("Pretty print - indent attributes", nppPrettyPrintXmlAttrFast, false, shortcut('A'));
	idx.prettyPrintIndentOnly = addItem("Pretty print - indent only", nppPrettyPrintXmlIndentOnlyFast);
	idx.linearize = addItem("Linearize", nppLinearizeXmlFast, false, shortcut('L'));
	idx.toggleAllFiles = addItem("Apply to all open files", [] { toggle(idx.toggleAllFiles, config.doPrettyPrintAllOpenFiles); }, config.doPrettyPrintAllOpenFiles);
	addSeparator();
	idx.tokenize = addItem("Tokenize (debug)", nppTokenizeXmlFast);
	addSeparator();
	idx.currentPath = addItem("Current XML Path", getCurrentXPathStd);
	idx.currentPathNS = addItem("Current XML Path with predicates", getCurrentXPathPredicate, false, shortcut('P'));
	idx.evalXPath = addItem("Evaluate XPath expression...", evaluateXPath);
	addSeparator();
	idx.xslTransform = addItem("XSL Transformation...", performXSLTransform);
	addSeparator();
	idx.escape = addItem("Escape characters in selection (<> → &&lt;&&gt;)", nppConvertXML2Text);
	idx.unescape = addItem("Unescape characters in selection (&&lt;&&gt; → <>)", nppConvertText2XML);
	addSeparator();
	idx.comment = addItem("Comment selection", commentSelection, false, shortcut('C'));
	idx.uncomment = addItem("Uncomment selection", uncommentSelection, false, shortcut('R'));
	addSeparator();
	idx.options = addItem("Options...", optionsDlg);
	idx.debug = addItem("Debug window...", showDebugDlg);
	idx.about = addItem("About XML Tools...", aboutBox); // NPLX: upstream "About XML Tools / Donate..."
}

void addToolbarIcons()
{
	if (!config.tbEnabled)
		return;
	const std::string dir = (pluginDir() + QStringLiteral("/icons/")).toStdString();
	static std::vector<std::string> paths;
	paths.reserve(64);
	const std::pair<const char*, std::pair<int, const char*>> icons[] = {
		{ "tbCheckXML", { idx.checkXML, "CheckXml" } }, { "tbValidateXML", { idx.validate, "ValidateXml" } },
		{ "tbFirstError", { idx.firstError, "First" } }, { "tbPrevError", { idx.previousError, "Previous" } },
		{ "tbNextError", { idx.nextError, "Next" } }, { "tbLastError", { idx.lastError, "Last" } },
		{ "tbPrettyPrint", { idx.prettyPrint, "PrettyPrint" } }, { "tbPrettyPrintIndentAttr", { idx.prettyPrintAttr, "PrettyPrintAttr" } },
		{ "tbPrettyPrintIndentOnly", { idx.prettyPrintIndentOnly, "PrettyPrintIndentOnly" } }, { "tbLinearize", { idx.linearize, "Linearize" } },
		{ "tbCurrentXMLPath", { idx.currentPath, "CurrentXPath" } }, { "tbCurrentXMLPathNS", { idx.currentPathNS, "CurrentXPathNS" } },
		{ "tbEvalXPath", { idx.evalXPath, "EvaluateXPath" } }, { "tbXSLTransform", { idx.xslTransform, "XslTransform" } },
		{ "tbEscape", { idx.escape, "EscapeXml" } }, { "tbUnescape", { idx.unescape, "UnescapeXml" } },
		{ "tbComment", { idx.comment, "Comment" } }, { "tbUncomment", { idx.uncomment, "Uncomment" } },
		{ "tbOptions", { idx.options, "Options" } },
	};
	for (const auto& [key, entry] : icons)
	{
		if (!config.tb[key])
			continue;
		paths.push_back(dir + entry.second + ".png");
		const char* light = paths.back().c_str();
		paths.push_back(dir + entry.second + "_DM.png");
		const char* dark = paths.back().c_str();
		toolbarIconsWithDarkMode tb{ nullptr, light, dark };
		host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_menu[static_cast<size_t>(entry.first)]._cmdID), reinterpret_cast<LPARAM>(&tb));
	}
}

// Escape in an editor clears the errors (upstream: a keyboard hook)
class EscapeFilter : public QObject
{
protected:
	bool eventFilter(QObject*, QEvent* event) override
	{
		if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape && !xmlErrors[currentBuffer()].empty())
			clearErrors();
		return false;
	}
};

bool g_ready = false;

void onNotify(SCNotification* n)
{
	const bool fromNpp = n->nmhdr.hwndFrom == host().data()._nppHandle;
	if (fromNpp)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
			{
				g_ready = true;
				static EscapeFilter* filter = new EscapeFilter;
				for (void* view : { host().data()._scintillaMainHandle, host().data()._scintillaSecondHandle })
					if (view)
						static_cast<QObject*>(view)->installEventFilter(filter);
				setAutoXMLType();
				break;
			}
			case NPPN_TBMODIFICATION: addToolbarIcons(); break;
			case NPPN_FILEBEFORESAVE:
				if (currentLangType() == L_XML)
				{
					// the validation checks the syntax too
					if (config.doValidation)
						autoValidation();
					else if (config.doCheckXML)
						autoXMLCheck();
				}
				break;
			case NPPN_BUFFERACTIVATED:
				if (g_ready)
					setAutoXMLType();
				break;
			case NPPN_FILEBEFORECLOSE:
			{
				const auto buffer = static_cast<UINT_PTR>(n->nmhdr.idFrom);
				currentError.erase(buffer);
				xmlErrors.erase(buffer);
				hasAnnotations.erase(buffer);
				break;
			}
			case NPPN_SHUTDOWN:
				g_ready = false;
				hasAnnotations.clear();
				writeConfig();
				break;
			default: break;
		}
		return;
	}
	if (!g_ready)
		return;
	switch (n->nmhdr.code)
	{
		case SCN_CHARADDED:
			if (setAutoXMLType() == L_XML && config.doCloseTag && n->ch == '>')
				closeXMLTag();
			break;
		case SCN_MODIFIED:
			if ((n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && hasCurrentDocAnnotations())
				QMetaObject::invokeMethod(qApp, [] { clearErrors(); }, Qt::QueuedConnection); // not while the editor modifies
			break;
		case SCN_UPDATEUI:
			if (config.xpathOnStatusbar && (n->updated & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT)) && setAutoXMLType() == L_XML)
				printCurrentXPathInStatusbar();
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }

FuncItem* menuItems()
{
	buildMenu();
	return g_menu.data();
}

int menuCount()
{
	buildMenu();
	return static_cast<int>(g_menu.size());
}
} // namespace

// NPLX: for the tests
NPLX_PLUGIN_EXPORT void nplxXMLToolsSchema(const wchar_t* file, const wchar_t* ns)
{
	g_testSchemaSet = file != nullptr;
	g_testSchema = file ? file : L"";
	g_testSchemaNs = ns ? ns : L"";
}
NPLX_PLUGIN_EXPORT int nplxXMLToolsErrorCount() { return static_cast<int>(xmlErrors[currentBuffer()].size()); }
NPLX_PLUGIN_EXPORT void nplxXMLToolsSetOption(const char* key, const char* value)
{
	const std::string k = key;
	if (k == "formatingEngine")
		config.formatingEngine = wide(value);
	else if (k == "errorDisplayMode")
		config.errorDisplayMode = wide(value);
}
NPLX_PLUGIN_EXPORT int nplxXMLToolsXslTransform(const char* file, const char* options)
{
	return xslTransform(QString::fromUtf8(file), QString::fromUtf8(options)) ? 1 : 0;
}

NPLX_PLUGIN_ENTRY_POINTS(kPluginName, menuItems(), menuCount(), onNotify, onMessage)
