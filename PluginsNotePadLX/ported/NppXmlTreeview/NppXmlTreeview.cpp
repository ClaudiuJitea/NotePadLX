// NotePadLX rewrite of Npp Xml Treeview 2.0.0 by João Rosa (C#, Apache-2.0), https://github.com/joaoasrosa/nppxmltreeview
//
// A docked "XML Treeview" panel showing the elements of the current XML document as a tree: the tree is rebuilt when
// the document changes, is opened, saved or shown; clicking a node selects its element in the editor; moving the
// caret selects the element it is in; the toggle button expands or collapses the whole tree; the node names are the
// tag names or, in Attribute mode, the value of a given attribute (the tag name when the element has none);
// "Document is not valid." when the XML can't be parsed.
//
// NPLX: parsed with QXmlStreamReader on the UI thread (debounced) instead of a background worker; a node selects its
// whole element, from "<" to the end of its closing tag (upstream: from "<" to the end of the closing tag's name);
// the caret is followed on every selection change (upstream: on mouse selections only); no log files.

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#include <dlfcn.h>

#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
constexpr const char* kName = "Npp Xml Treeview";

std::string pluginDir()
{
	Dl_info info{};
	dladdr(reinterpret_cast<void*>(&pluginDir), &info);
	const std::string p = info.dli_fname ? info.dli_fname : "";
	return p.substr(0, p.find_last_of('/'));
}

QString icon(const char* name) { return QString::fromStdString(pluginDir()) + QLatin1Char('/') + QLatin1String(name); }

enum Role
{
	kStart = Qt::UserRole, // byte positions in the document
	kEnd
};

FuncItem g_funcs[2];

class Panel : public QWidget
{
public:
	QTreeWidget* tree;
	QToolButton *toggle, *mode;
	QAction *tagName, *attribute;
	QLineEdit* attributeName;
	QLabel* status;
	QTimer reparse;
	bool expanded = true;
	bool syncing = false;
	QList<QTreeWidgetItem*> items; // in document order

	Panel()
	{
		setObjectName(QStringLiteral("NppXmlTreeview"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		auto* bar = new QHBoxLayout;
		toggle = new QToolButton(this);
		toggle->setObjectName(QStringLiteral("toggle"));
		toggle->setIcon(QIcon(icon("toggle.png")));
		toggle->setToolTip(QStringLiteral("Collapse treeview"));
		toggle->setAutoRaise(true);
		mode = new QToolButton(this);
		mode->setObjectName(QStringLiteral("nodeName"));
		mode->setIcon(QIcon(icon("node-name.png")));
		mode->setToolTip(QStringLiteral("Node name"));
		mode->setPopupMode(QToolButton::InstantPopup);
		mode->setAutoRaise(true);
		auto* menu = new QMenu(mode);
		tagName = menu->addAction(QStringLiteral("Tag Name"));
		attribute = menu->addAction(QStringLiteral("Attribute"));
		tagName->setCheckable(true);
		attribute->setCheckable(true);
		tagName->setChecked(true);
		mode->setMenu(menu);
		attributeName = new QLineEdit(this);
		attributeName->setObjectName(QStringLiteral("attributeName"));
		attributeName->setPlaceholderText(QStringLiteral("attribute"));
		attributeName->setEnabled(false);
		bar->addWidget(toggle);
		bar->addWidget(mode);
		bar->addWidget(attributeName, 1);
		layout->addLayout(bar);
		tree = new QTreeWidget(this);
		tree->setObjectName(QStringLiteral("tree"));
		tree->setHeaderHidden(true);
		layout->addWidget(tree, 1);
		status = new QLabel(this);
		status->setObjectName(QStringLiteral("status"));
		layout->addWidget(status);
		reparse.setSingleShot(true);
		reparse.setInterval(400);
		connect(&reparse, &QTimer::timeout, this, [this] { update(); });
		connect(toggle, &QToolButton::clicked, this, [this] { setExpanded(!expanded); });
		connect(tagName, &QAction::triggered, this, [this] { setAttributeMode(false); });
		connect(attribute, &QAction::triggered, this, [this] { setAttributeMode(true); });
		connect(attributeName, &QLineEdit::textChanged, this, [this] { update(); });
		connect(tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* i) { selectInEditor(i); });
		connect(tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* i) { selectInEditor(i); });
	}

	void setAttributeMode(bool on)
	{
		tagName->setChecked(!on);
		attribute->setChecked(on);
		attributeName->setEnabled(on);
		update();
	}

	void setExpanded(bool on)
	{
		expanded = on;
		if (on)
			tree->expandAll();
		else
			tree->collapseAll();
		if (tree->topLevelItemCount())
			tree->scrollToItem(tree->topLevelItem(0));
		toggle->setIcon(QIcon(icon(on ? "toggle.png" : "toggle-expand.png")));
		toggle->setToolTip(on ? QStringLiteral("Collapse treeview") : QStringLiteral("Expand treeview"));
	}

	// rebuilds the tree from the document
	void update()
	{
		reparse.stop();
		const std::string doc = host().text();
		const QString text = QString::fromUtf8(doc.data(), static_cast<qsizetype>(doc.size()));
		// UTF-16 index to UTF-8 byte offset
		std::vector<int> bytes(static_cast<size_t>(text.size()) + 1);
		int b = 0;
		for (qsizetype i = 0; i < text.size(); ++i)
		{
			bytes[static_cast<size_t>(i)] = b;
			const char16_t c = text[i].unicode();
			if (QChar::isHighSurrogate(c))
				b += 2; // 4 bytes for the pair
			else if (QChar::isLowSurrogate(c))
				b += 2;
			else
				b += c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
		}
		bytes[static_cast<size_t>(text.size())] = b;
		const QString attr = attributeName->isEnabled() ? attributeName->text().trimmed() : QString();
		QXmlStreamReader xml(text);
		QList<QTreeWidgetItem*> built;
		QList<QTreeWidgetItem*> stack;
		QTreeWidgetItem* root = nullptr;
		bool secondRoot = false;
		while (!xml.atEnd())
		{
			const auto token = xml.readNext();
			if (token == QXmlStreamReader::StartElement)
			{
				// the start of the tag: the "<" before the token's end
				const qsizetype end = xml.characterOffset();
				qsizetype lt = text.lastIndexOf(QLatin1Char('<'), std::max<qsizetype>(0, end - 1));
				if (lt < 0)
					lt = 0;
				if (stack.isEmpty() && root)
				{
					secondRoot = true;
					break;
				}
				QString name = xml.qualifiedName().toString();
				if (!attr.isEmpty() && xml.attributes().hasAttribute(attr))
					name = xml.attributes().value(attr).toString();
				auto* item = new QTreeWidgetItem(QStringList{ name });
				item->setToolTip(0, name);
				item->setData(0, kStart, bytes[static_cast<size_t>(lt)]);
				if (stack.isEmpty())
					root = item;
				else
					stack.last()->addChild(item);
				stack << item;
				built << item;
			}
			else if (token == QXmlStreamReader::EndElement && !stack.isEmpty())
			{
				stack.last()->setData(0, kEnd, bytes[static_cast<size_t>(std::min<qsizetype>(xml.characterOffset(), text.size()))]);
				stack.removeLast();
			}
		}
		tree->clear();
		items.clear();
		if (xml.hasError() || !root || !stack.isEmpty() || secondRoot)
		{
			delete root;
			status->setText(QStringLiteral("Document is not valid."));
			tree->setVisible(false);
			toggle->setEnabled(false);
			return;
		}
		tree->addTopLevelItem(root);
		items = built;
		status->clear();
		tree->setVisible(true);
		toggle->setEnabled(true);
		setExpanded(true);
		followCaret();
	}

	void selectInEditor(QTreeWidgetItem* i)
	{
		if (!i || syncing)
			return;
		const LRESULT start = i->data(0, kStart).toLongLong(), end = i->data(0, kEnd).toLongLong();
		syncing = true;
		host().sci(SCI_SETSEL, static_cast<WPARAM>(end), start); // the caret at the start
		host().sci(SCI_SCROLLCARET);
		syncing = false;
	}

	// the innermost element the caret is in
	void followCaret()
	{
		if (syncing || items.isEmpty())
			return;
		const LRESULT pos = host().sci(SCI_GETSELECTIONSTART);
		QTreeWidgetItem* best = nullptr;
		for (QTreeWidgetItem* i : items)
			if (i->data(0, kStart).toLongLong() <= pos && pos <= i->data(0, kEnd).toLongLong())
				best = i; // later items are inside earlier ones
		if (best && best != tree->currentItem())
		{
			syncing = true;
			tree->setCurrentItem(best);
			tree->scrollToItem(best);
			syncing = false;
		}
	}
};

QPointer<Panel> g_panel;
bool g_visible = false;

void showPanel()
{
	if (g_panel && g_visible && !g_panel->isVisible())
		g_visible = false;
	if (!g_panel)
	{
		g_panel = new Panel;
		static DockedWidgetData dock;
		static const std::string tab = icon("blue-document-tree.png").toStdString();
		dock.hClient = g_panel;
		dock.pszName = "XML Treeview";
		dock.dlgID = 0;
		dock.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
		dock.pszIconTab = tab.c_str();
		dock.pszModuleName = "NppXmlTreeview.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
	}
	g_visible = !g_visible;
	host().npp(g_visible ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	host().setMenuCheck(g_funcs[0], g_visible);
	if (g_visible)
		g_panel->update();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Displays the XML document as a treeview.\nBy João Rosa. Apache License 2.0.\nIcons by Yusuke Kamiyamane.");
}

FuncItem* menuItems()
{
	static bool built = false;
	if (!built)
	{
		built = true;
		nplx::setItemName(g_funcs[0], "Npp XML TreeView");
		g_funcs[0]._pFunc = showPanel;
		nplx::setItemName(g_funcs[1], "About NppXMLTreeView");
		g_funcs[1]._pFunc = about;
	}
	return g_funcs;
}

bool active() { return g_panel && g_visible; }

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_TBMODIFICATION:
		{
			static const std::string png = icon("blue-document-tree.png").toStdString();
			toolbarIconsWithDarkMode tb{ nullptr, png.c_str(), png.c_str() };
			host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[0]._cmdID), reinterpret_cast<LPARAM>(&tb));
			break;
		}
		case NPPN_FILEOPENED:
		case NPPN_FILESAVED:
		case NPPN_BUFFERACTIVATED:
			if (active())
				g_panel->reparse.start();
			break;
		case SCN_MODIFIED:
			if (active() && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->nmhdr.hwndFrom == host().currentView())
				g_panel->reparse.start();
			break;
		case SCN_UPDATEUI:
			if (active() && (n->updated & SC_UPDATE_SELECTION) && !g_panel->reparse.isActive() && n->nmhdr.hwndFrom == host().currentView())
				g_panel->followCaret();
			break;
		case NPPN_SHUTDOWN:
			g_panel = nullptr; // NotePadLX owns the docked widget
			g_visible = false;
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 2, onNotify, onMessage)

// NPLX: for the tests: the panel
NPLX_PLUGIN_EXPORT void* nplxXmlTreeviewWidget() { return static_cast<QWidget*>(g_panel.data()); }
