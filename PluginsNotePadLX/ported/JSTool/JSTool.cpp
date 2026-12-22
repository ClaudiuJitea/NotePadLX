// NotePadLX port of JSTool (JSToolNpp) 25.11.16 by Sun Junwen, with the JSON viewer of Kapil Ratnani. GPL-2.0-or-later.
//
// JSMin, JavaScript/JSON formatting, JSON sorting and a JSON tree viewer.
//
// NPLX: upstream's minifier, formatter and JSON parser (upstream/) are unchanged; this file replaces jsMinNpp.cpp, the
// Win32 JSON viewer (JSONDialog, JsonTree), the options dialog and the option file code with Qt:
//   - the options are kept in the same JSMinNpp.ini (key=value lines) in the plugins configuration folder
//   - no automatic version check (upstream asked its web site in the background); "Check for update" opens the page
//   - no toolbar button

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTextStream>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <map>
#include <stdexcept>
#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "menuCmdID.h"

#include "jsformatString.h"
#include "jsminCharArray.h"
#include "jsonStringProc.h"

namespace
{
using nplx::host;
using std::string;

const char* const kPluginName = "JSTool";
const char* const kSplitter = ": "; // upstream JSON_TREE_SPLITOR
const char* const kRoot = "$";      // upstream JSON_TREE_ROOT

// ---- the options (upstream utility.cpp)

enum { EOL_LF = 0, EOL_CRLF = 1, EOL_AUTO = 3 };

struct Options
{
	int nPutCR = EOL_AUTO;
	char chIndent = ' ';
	int nChPerInd = 4;
	bool bNLBracket = false;
	bool bKeepTopComt = false;
	bool bIndentInEmpty = false;
	bool bDisableVersionCheck = false;
} g_options;

QString optionsFile() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/JSMinNpp.ini"); }

void loadOptions()
{
	g_options = Options();
	if (host().pluginsConfigDir().empty())
		return;
	QFile file(optionsFile());
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		return;
	std::map<QString, QString> values;
	QTextStream in(&file);
	while (!in.atEnd())
	{
		const QString line = in.readLine();
		const qsizetype eq = line.indexOf(QLatin1Char('='));
		if (eq > 0)
			values[line.left(eq).trimmed()] = line.mid(eq + 1).trimmed();
	}
	auto has = [&](const char* key) { return values.count(QString::fromLatin1(key)) != 0; };
	auto val = [&](const char* key) { return values[QString::fromLatin1(key)]; };
	if (has("Put CR"))
	{
		g_options.nPutCR = val("Put CR").toInt();
		if (g_options.nPutCR != EOL_AUTO && g_options.nPutCR != EOL_CRLF && g_options.nPutCR != EOL_LF)
			g_options.nPutCR = EOL_AUTO;
	}
	if (has("Indent char"))
		g_options.chIndent = val("Indent char") == QLatin1String("tab") ? '\t' : ' ';
	if (has("Chars per indent"))
		g_options.nChPerInd = val("Chars per indent").toInt();
	g_options.bNLBracket = val("New line before {") == QLatin1String("1");
	g_options.bKeepTopComt = val("Kepp top comment") == QLatin1String("1"); // [sic], upstream's key
	g_options.bIndentInEmpty = val("Indent in empty") == QLatin1String("1");
	g_options.bDisableVersionCheck = val("Disable version check") == QLatin1String("1");
}

void saveOptions()
{
	if (host().pluginsConfigDir().empty())
		return;
	QFile file(optionsFile());
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		return;
	QTextStream out(&file);
	out << "Put CR=" << g_options.nPutCR << "\n"
		<< "Indent char=" << (g_options.chIndent == '\t' ? "tab" : "space") << "\n"
		<< "Chars per indent=" << g_options.nChPerInd << "\n"
		<< "New line before {=" << (g_options.bNLBracket ? 1 : 0) << "\n"
		<< "Kepp top comment=" << (g_options.bKeepTopComt ? 1 : 0) << "\n"
		<< "Indent in empty=" << (g_options.bIndentInEmpty ? 1 : 0) << "\n"
		<< "Disable version check=" << (g_options.bDisableVersionCheck ? 1 : 0) << "\n";
}

// ---- the commands (upstream jsMinNpp.cpp)

bool guessJson(const string& code)
{
	const auto first = code.find_first_not_of(" \t\r\n");
	const auto last = code.find_last_not_of(" \t\r\n");
	if (first == string::npos)
		return false;
	return (code[first] == '{' && code[last] == '}') || (code[first] == '[' && code[last] == ']');
}

bool eolCR()
{
	return host().sci(SCI_GETEOLMODE) == SC_EOL_CRLF;
}

bool putCR()
{
	switch (g_options.nPutCR)
	{
		case EOL_CRLF: return true;
		case EOL_LF: return false;
		default: return eolCR();
	}
}

void setLanguage(bool json) { host().npp(NPPM_MENUCOMMAND, 0, json ? IDM_LANG_JSON : IDM_LANG_JS); }

void trimStart(string& text)
{
	const auto start = text.find_first_not_of(" \t\r\n");
	text.erase(0, start == string::npos ? text.size() : start);
}

void jsMin(bool newFile)
{
	const string js = host().text();
	if (js.empty())
		return;
	std::vector<unsigned char> minified(js.size() + 10, 0);
	try
	{
		JSMinCharArray jsmin(reinterpret_cast<const unsigned char*>(js.c_str()), minified.data(), putCR(), g_options.bKeepTopComt);
		jsmin.go();
		string result(reinterpret_cast<const char*>(minified.data()));
		trimStart(result);
		if (newFile)
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(result.c_str()));
		setLanguage(guessJson(result));
	}
	catch (const std::exception&)
	{
		nplx::messageBox("JSMin", "ERROR");
	}
}

FormatterOption formatOption()
{
	FormatterOption option;
	option.chIndent = g_options.chIndent;
	option.nChPerInd = g_options.chIndent == '\t' ? 1 : g_options.nChPerInd;
	option.eCRPut = putCR() ? PUT_CR : NOT_PUT_CR;
	option.eBracNL = g_options.bNLBracket ? NEWLINE_BRAC : NO_NEWLINE_BRAC;
	option.eEmpytIndent = g_options.bIndentInEmpty ? INDENT_IN_EMPTYLINE : NO_INDENT_IN_EMPTYLINE;
	return option;
}

void jsFormat()
{
	const auto length = host().sci(SCI_GETTEXTLENGTH);
	if (length == 0)
		return;
	auto selStart = host().sci(SCI_GETSELECTIONSTART);
	auto selEnd = host().sci(SCI_GETSELECTIONEND);
	const bool selection = selStart != selEnd;
	string js;
	string initIndent;
	int line = 0;
	if (!selection)
	{
		js = host().text();
		line = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, host().sci(SCI_GETCURRENTPOS)));
	}
	else
	{
		// the whole lines of the selection
		while (selStart > 0)
		{
			const char c = static_cast<char>(host().sci(SCI_GETCHARAT, selStart - 1));
			if (c == '\r' || c == '\n')
				break;
			--selStart;
		}
		while (selEnd < length)
		{
			const char c = static_cast<char>(host().sci(SCI_GETCHARAT, selEnd));
			if (c == '\r' || c == '\n')
				break;
			++selEnd;
		}
		host().sci(SCI_SETSELECTIONSTART, selStart);
		host().sci(SCI_SETSELECTIONEND, selEnd);
		const auto selLength = host().sci(SCI_GETSELTEXT);
		js.assign(static_cast<size_t>(selLength) + 1, '\0');
		host().sci(SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(js.data()));
		js.resize(strlen(js.c_str()));
		for (char c : js)
		{
			if (c != ' ' && c != '\t')
				break;
			initIndent += c;
		}
	}
	try
	{
		string formatted;
		JSFormatString formatter(js.c_str(), &formatted, formatOption());
		if (selection)
			formatter.SetInitIndent(initIndent);
		formatter.Go();
		if (!selection)
		{
			host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(formatted.c_str()));
			setLanguage(guessJson(formatted));
			const int formattedLine = formatter.GetFormattedLine(line + 1) - 1;
			host().sci(SCI_GOTOLINE, formattedLine + 10); // for a better scroll position
			host().sci(SCI_GOTOLINE, formattedLine);
		}
		else
		{
			// without the last new line
			if (formatted.size() >= 2 && formatted[formatted.size() - 2] == '\r')
				formatted.resize(formatted.size() - 2);
			else if (!formatted.empty())
				formatted.resize(formatted.size() - 1);
			host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(formatted.c_str()));
			host().sci(SCI_SETCURRENTPOS, selStart);
		}
	}
	catch (const std::exception&)
	{
		nplx::messageBox("JSFormat", "ERROR");
	}
}

void jsonSort(bool newFile)
{
	const string js = host().text();
	if (js.empty())
		return;
	try
	{
		JsonStringProc proc(js);
		JsonValue value;
		proc.Go(value);
		const string sorted = value.ToStringSorted();
		string formatted;
		JSFormatString formatter(sorted.c_str(), &formatted, formatOption());
		formatter.Go();
		if (newFile)
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(formatted.c_str()));
		setLanguage(true);
	}
	catch (const std::exception&)
	{
		nplx::messageBox("JSON Sort", "ERROR");
	}
}

// ---- the JSON viewer (upstream JSONDialog, JsonTree)

enum Command { CmdMin, CmdMinNew, Sep1, CmdFormat, Sep2, CmdViewer, Sep3, CmdSort, CmdSortNew, Sep4, CmdOptions, Sep5,
	CmdSite, CmdGitHub, CmdUpdate, CmdAbout, CommandCount };
FuncItem g_items[CommandCount];

void splitNodeText(const QString& text, QString& key, QString& value)
{
	// upstream's rule: the ": " after which a value starts
	const QString splitter = QString::fromLatin1(kSplitter);
	qsizetype begin = 0, split = -1;
	while (true)
	{
		const qsizetype pos = text.indexOf(splitter, begin);
		if (pos < 0)
		{
			split = text.indexOf(splitter);
			break;
		}
		const QChar c = pos + splitter.size() < text.size() ? text[pos + splitter.size()] : QChar();
		if (c == QLatin1Char('"') || c == QLatin1Char('[') || c == QLatin1Char('/') || c == QLatin1Char('-') || c.isDigit()
			|| c == QLatin1Char('t') || c == QLatin1Char('f') || c == QLatin1Char('n'))
		{
			split = pos;
			break;
		}
		begin = pos + 1;
	}
	if (split < 0)
	{
		key = text;
		value.clear();
		return;
	}
	key = text.left(split).trimmed();
	value = text.mid(split + splitter.size()).trimmed();
}

class JsonViewer : public QWidget
{
public:
	JsonViewer()
	{
		setObjectName(QStringLiteral("JSToolJsonViewer"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(4, 4, 4, 4);
		auto* top = new QHBoxLayout;
		_refresh = new QPushButton(QStringLiteral("Refresh"), this);
		_refresh->setObjectName(QStringLiteral("refresh"));
		_search = new QLineEdit(this);
		_search->setObjectName(QStringLiteral("search"));
		_search->setPlaceholderText(QStringLiteral("Search"));
		auto* find = new QPushButton(QStringLiteral("Search"), this);
		find->setObjectName(QStringLiteral("find"));
		top->addWidget(_refresh);
		top->addWidget(_search, 1);
		top->addWidget(find);
		_tree = new QTreeWidget(this);
		_tree->setObjectName(QStringLiteral("tree"));
		_tree->setHeaderHidden(true);
		_tree->setContextMenuPolicy(Qt::CustomContextMenu);
		_path = new QLineEdit(this);
		_path->setObjectName(QStringLiteral("path"));
		_path->setReadOnly(true);
		layout->addLayout(top);
		layout->addWidget(_tree, 1);
		layout->addWidget(_path);
		connect(_refresh, &QPushButton::clicked, this, [this] { refresh(); });
		connect(find, &QPushButton::clicked, this, [this] { search(); });
		connect(_search, &QLineEdit::returnPressed, this, [this] { search(); });
		connect(_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) { clicked(item); });
		connect(_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& at) { contextMenu(at); });
	}

	void refresh()
	{
		_view = host().currentView();
		_tree->clear();
		_path->clear();
		const auto selStart = host().sci(SCI_GETSELECTIONSTART);
		const auto selEnd = host().sci(SCI_GETSELECTIONEND);
		string code;
		if (selStart == selEnd)
		{
			code = host().text();
			_lineBase = 0;
		}
		else
		{
			code.assign(static_cast<size_t>(host().sci(SCI_GETSELTEXT)) + 1, '\0');
			host().sci(SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(code.data()));
			code.resize(strlen(code.c_str()));
			_lineBase = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, selStart));
		}
		_utf8 = host().sci(SCI_GETCODEPAGE) == SC_CP_UTF8;
		JsonValue value;
		try
		{
			JsonStringProc proc(code);
			proc.Go(value);
		}
		catch (const std::exception&)
		{
		}
		auto* root = new QTreeWidgetItem(_tree, { QString::fromLatin1(kRoot) });
		root->setData(0, Qt::UserRole, -1);
		if (value.GetValueType() == JsonValue::UNKNOWN_VALUE)
		{
			nplx::messageBox("JSON Viewer", "Cannot parse json...");
			return;
		}
		insertChildren(value, root);
		root->setExpanded(true);
		_search->setFocus();
	}

	QTreeWidget* tree() const { return _tree; }

private:
	QString dialogText(const string& text) const
	{
		return _utf8 ? QString::fromStdString(text) : QString::fromLocal8Bit(text.c_str());
	}

	void insertChildren(const JsonValue& value, QTreeWidgetItem* node)
	{
		if (value.GetValueType() == JsonValue::MAP_VALUE)
		{
			for (const auto& [key, child] : value.GetMapValue())
				insertValue(key, child, node);
		}
		else if (value.GetValueType() == JsonValue::ARRAY_VALUE)
		{
			size_t index = 0;
			for (const auto& child : value.GetArrayValue())
				insertValue("[" + std::to_string(index++) + "]", child, node);
		}
	}

	void insertValue(const string& key, const JsonValue& value, QTreeWidgetItem* node)
	{
		QString text = dialogText(key) + QString::fromLatin1(kSplitter);
		switch (value.GetValueType())
		{
			case JsonValue::STRING_VALUE:
				text += QLatin1Char('"') + dialogText(value.GetStrValue()) + QLatin1Char('"');
				break;
			case JsonValue::MAP_VALUE:
				text += QStringLiteral("[Object]");
				break;
			case JsonValue::ARRAY_VALUE:
				text += QStringLiteral("[Array]");
				break;
			default:
				text += dialogText(value.GetStrValue());
				break;
		}
		auto* item = new QTreeWidgetItem(node, { text });
		item->setData(0, Qt::UserRole, static_cast<int>(value.line));
		if (value.GetValueType() == JsonValue::MAP_VALUE || value.GetValueType() == JsonValue::ARRAY_VALUE)
			insertChildren(value, item);
	}

	static QString pathOf(QTreeWidgetItem* item)
	{
		QString path;
		for (QTreeWidgetItem* at = item; at; at = at->parent())
		{
			QString key, value;
			splitNodeText(at->text(0), key, value);
			if (at->text(0) == QLatin1String(kRoot))
				key = QString::fromLatin1(kRoot);
			if (path.isEmpty())
				path = key;
			else if (path.startsWith(QLatin1Char('[')))
				path = key + path;
			else
				path = key + QLatin1Char('.') + path;
		}
		return path;
	}

	void clicked(QTreeWidgetItem* item)
	{
		if (!item)
			return;
		_path->setText(pathOf(item));
		const int line = item->data(0, Qt::UserRole).toInt();
		if (line >= 0 && _view)
			host().sciOn(_view, SCI_GOTOLINE, line - 1 + _lineBase);
	}

	static QTreeWidgetItem* next(QTreeWidgetItem* item)
	{
		if (item->childCount() > 0)
			return item->child(0);
		for (QTreeWidgetItem* at = item; at; at = at->parent())
		{
			QTreeWidgetItem* parent = at->parent();
			if (!parent)
				return nullptr;
			const int index = parent->indexOfChild(at);
			if (index + 1 < parent->childCount())
				return parent->child(index + 1);
		}
		return nullptr;
	}

	void search()
	{
		const QString key = _search->text();
		QTreeWidgetItem* start = _tree->currentItem() ? _tree->currentItem() : _tree->topLevelItem(0);
		if (!start || key.isEmpty())
			return;
		for (QTreeWidgetItem* at = next(start); at; at = next(at))
		{
			QString k, v;
			splitNodeText(at->text(0), k, v);
			const bool container = v == QLatin1String("[Object]") || v == QLatin1String("[Array]");
			if ((container ? k : at->text(0)).contains(key, Qt::CaseInsensitive))
			{
				_tree->setCurrentItem(at);
				_tree->scrollToItem(at);
				clicked(at);
				return;
			}
		}
		nplx::messageBox("Search in JSON", "No results found.");
	}

	static void setExpandedAll(QTreeWidgetItem* item, bool expand)
	{
		item->setExpanded(expand);
		for (int i = 0; i < item->childCount(); ++i)
			setExpandedAll(item->child(i), expand);
	}

	void contextMenu(const QPoint& at)
	{
		QTreeWidgetItem* item = _tree->itemAt(at);
		if (!item)
			return;
		_tree->setCurrentItem(item);
		QMenu menu(this);
		QString key, value;
		splitNodeText(item->text(0), key, value);
		const QString all = item->text(0), path = pathOf(item);
		menu.addAction(QStringLiteral("Copy"), [all] { QApplication::clipboard()->setText(all); });
		menu.addAction(QStringLiteral("Copy Name"), [key] { QApplication::clipboard()->setText(key); });
		menu.addAction(QStringLiteral("Copy Value"), [value] { QApplication::clipboard()->setText(value); });
		menu.addAction(QStringLiteral("Copy Path"), [path] { QApplication::clipboard()->setText(path); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Expand"), [item] { setExpandedAll(item, true); });
		menu.addAction(QStringLiteral("Collapse"), [item] { setExpandedAll(item, false); });
		menu.exec(_tree->viewport()->mapToGlobal(at));
	}

	QPushButton* _refresh;
	QLineEdit* _search;
	QTreeWidget* _tree;
	QLineEdit* _path;
	void* _view = nullptr;
	int _lineBase = 0;
	bool _utf8 = true;
};

QPointer<JsonViewer> g_viewer;

void jsonViewer()
{
	static DockedWidgetData data;
	if (!g_viewer)
	{
		g_viewer = new JsonViewer;
		data.hClient = g_viewer.data();
		data.pszName = "JSToolNpp JSON Viewer";
		data.dlgID = CmdViewer;
		data.uMask = DWS_DF_CONT_LEFT;
		data.pszModuleName = "JSTool.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
	}
	else if (g_viewer->isVisible())
	{
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_viewer.data()));
		host().setMenuCheck(g_items[CmdViewer], false);
		return;
	}
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_viewer.data()));
	host().setMenuCheck(g_items[CmdViewer], true);
	g_viewer->refresh();
}

// ---- the options dialog (upstream optionsDlg.cpp)

void options()
{
	QDialog dialog(static_cast<QWidget*>(host().data()._nppHandle));
	dialog.setObjectName(QStringLiteral("JSToolOptions"));
	dialog.setWindowTitle(QStringLiteral("JSTool Options"));
	auto* layout = new QVBoxLayout(&dialog);
	auto* eolBox = new QGroupBox(QStringLiteral("Line ending"), &dialog);
	auto* eolLayout = new QVBoxLayout(eolBox);
	auto* autoEol = new QRadioButton(QStringLiteral("Auto (as the document)"), eolBox);
	auto* crlf = new QRadioButton(QStringLiteral("Windows (\\r\\n)"), eolBox);
	auto* lf = new QRadioButton(QStringLiteral("Unix (\\n)"), eolBox);
	autoEol->setObjectName(QStringLiteral("eolAuto"));
	crlf->setObjectName(QStringLiteral("eolCrlf"));
	lf->setObjectName(QStringLiteral("eolLf"));
	for (QRadioButton* b : { autoEol, crlf, lf })
		eolLayout->addWidget(b);
	(g_options.nPutCR == EOL_CRLF ? crlf : g_options.nPutCR == EOL_LF ? lf : autoEol)->setChecked(true);
	layout->addWidget(eolBox);
	auto* indentRow = new QHBoxLayout;
	auto* spaces = new QCheckBox(QStringLiteral("Indent with spaces:"), &dialog);
	spaces->setObjectName(QStringLiteral("spaces"));
	spaces->setChecked(g_options.chIndent == ' ');
	auto* count = new QSpinBox(&dialog);
	count->setObjectName(QStringLiteral("count"));
	count->setRange(1, 16);
	count->setValue(std::max(1, g_options.nChPerInd));
	count->setEnabled(spaces->isChecked());
	QObject::connect(spaces, &QCheckBox::toggled, count, &QSpinBox::setEnabled);
	indentRow->addWidget(spaces);
	indentRow->addWidget(count);
	indentRow->addStretch();
	layout->addLayout(indentRow);
	auto* bracket = new QCheckBox(QStringLiteral("New line before {"), &dialog);
	bracket->setObjectName(QStringLiteral("newLineBracket"));
	bracket->setChecked(g_options.bNLBracket);
	auto* comment = new QCheckBox(QStringLiteral("Keep the top comment when minifying"), &dialog);
	comment->setObjectName(QStringLiteral("keepComment"));
	comment->setChecked(g_options.bKeepTopComt);
	auto* empty = new QCheckBox(QStringLiteral("Indent empty lines"), &dialog);
	empty->setObjectName(QStringLiteral("indentEmpty"));
	empty->setChecked(g_options.bIndentInEmpty);
	for (QCheckBox* b : { bracket, comment, empty })
		layout->addWidget(b);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	layout->addWidget(buttons);
	if (dialog.exec() != QDialog::Accepted)
		return;
	g_options.nPutCR = crlf->isChecked() ? EOL_CRLF : lf->isChecked() ? EOL_LF : EOL_AUTO;
	g_options.chIndent = spaces->isChecked() ? ' ' : '\t';
	g_options.nChPerInd = count->value();
	g_options.bNLBracket = bracket->isChecked();
	g_options.bKeepTopComt = comment->isChecked();
	g_options.bIndentInEmpty = empty->isChecked();
	saveOptions();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "JSMin, JavaScript/JSON formatting, JSON sorting and a JSON tree viewer.\nBy Sun Junwen, the JSON viewer by Kapil Ratnani.\nGNU GPL v2 or later.");
}

void setItem(int index, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* key = nullptr)
{
	nplx::setItemName(g_items[index], name);
	g_items[index]._pFunc = fn;
	g_items[index]._pShKey = key;
}

FuncItem* menuItems()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		static ShortcutKey formatKey{ true, true, false, 'M' };
		static ShortcutKey viewerKey{ true, true, false, 'J' };
		setItem(CmdMin, "JS&Min", [] { jsMin(false); });
		setItem(CmdMinNew, "JSMin (&New file)", [] { jsMin(true); });
		setItem(CmdFormat, "JS&Format", jsFormat, &formatKey);
		setItem(CmdViewer, "JSON &Viewer", jsonViewer, &viewerKey);
		setItem(CmdSort, "JSON So&rt", [] { jsonSort(false); });
		setItem(CmdSortNew, "JSON Sor&t (New file)", [] { jsonSort(true); });
		setItem(CmdOptions, "&Options...", options);
		setItem(CmdSite, "&Project site", [] { nplx::openUrl("http://www.sunjw.us/jstool/"); });
		setItem(CmdGitHub, "&Source code on GitHub", [] { nplx::openUrl("https://github.com/sunjw/jstoolnpp"); });
		setItem(CmdUpdate, "&Check for update", [] { nplx::openUrl("http://www.sunjw.us/jstool/npp/"); });
		setItem(CmdAbout, "&About", about);
	}
	return g_items;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom == host().data()._nppHandle && n->nmhdr.code == NPPN_READY)
		loadOptions();
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

// NPLX: for the tests
NPLX_PLUGIN_EXPORT QWidget* nplxJSToolViewer() { return g_viewer.data(); }

NPLX_PLUGIN_ENTRY_POINTS("&JSTool", menuItems(), CommandCount, onNotify, onMessage)
