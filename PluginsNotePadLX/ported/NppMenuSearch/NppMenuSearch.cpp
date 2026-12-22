// NppMenuSearch 0.9.7 - search menu items, preference dialog options and open files
// Copyright (C) Peter Frentrup, GNU Library General Public License 2.0 (see LICENSE.md)
// https://github.com/peter-frentrup/NppMenuSearch
//
// A C++/Qt rewrite of upstream's C# plugin (Main.cs, Settings.cs, HierarchyItem.cs, MenuItem.cs, DialogItem.cs,
// TabItem.cs, Forms/ToolbarSearchForm.cs, Forms/FlyingSearchForm.cs, Forms/ResultsPopup.cs, Localization/*):
//  - a search field at the end of the toolbar ("Search Notepad++ (Ctrl+F1)"), or a floating one when the toolbar is
//    hidden (Menu Search..., Ctrl+F1); a second Ctrl+F1 shows all results;
//  - the results: Recently Used (5), Menu (10), Open Files and Preferences (7), ranked by upstream's word
//    similarity (also matching the menu or page path); Up/Down, TAB / Shift+TAB between the groups, Enter runs the
//    menu command, activates the file or opens the Preferences page at the option, Esc abandons, Ctrl+Backspace
//    removes the previous word; a context menu with Execute / Change Shortcut... / Open Dialog / Select Tab;
//  - Clear "Recently Used" List, Repeat previous command (its menu item names the command it repeats), About;
//  - the ⁞ button: Lock widget size, About NppMenuSearch;
//  - the settings in NppMenuSearch.xml (RecentlyUsedItems, PreferredToolbarWidth, FixedToolbarWidth,
//    PreferredResultsWindowSize) and upstream's translations (NppMenuSearch.so.<native language file>.xml).
//
// NPLX: the menus are the QMenus of the menu bar (QAction data is the command ID), the Preferences options are the
//       controls of the NotePadLX Preferences pages (NPPM_NPLX_GETPREFERENCEDLG creates the dialog hidden, the
//       first time the results are shown; the controls' resource IDs are their "rcId" property), and a Preferences
//       result opens the page with NPPM_INTERNAL_LAUNCHPREFERENCES, which focuses the control and shows "Find your
//       setting here" (upstream blinks the control, by inverting its pixels).
// NPLX: the toolbar has no rebar bands to resize by dragging: unlocked, the search widget takes the free width at
//       the end of the toolbar (at least 170 px); Lock widget size keeps the width it had (PreferredToolbarWidth).
// NPLX: Change Shortcut... opens the Shortcut Mapper on the Main menu or Plugin commands tab and selects the row of
//       the command (upstream drives the BabyGrid with window messages).
// NPLX: the translation files are named after the .so (upstream: NppMenuSearch.dll.<language>.xml).

#include "NplxPluginKit.h"
#include "NplxIcons.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QScreen>
#include <QSizeGrip>
#include <QTabBar>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include "menuCmdID.h"
#include "resource.h"

#include <dlfcn.h>
#include <algorithm>
#include <climits>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <vector>

using nplx::host;

namespace
{
	constexpr const char* kVersion = "0.9.7.0";
	constexpr const char* kPluginName = "NppMenuSearch";
	constexpr int kDefaultMaxMenuResults = 10;
	constexpr int kDefaultMaxPreferencesResults = 7;
	constexpr int kRecentlyUsedListCount = 5;
	constexpr int kMinToolbarWidth = 170;
	constexpr int kBabyGridTabBar = 2600 + 4; // ShortcutMapper_rc.h IDC_BABYGRID_TABBAR
	constexpr int kShortcutMapperPluginTab = 3; // GridState STATE_PLUGIN

	enum Cmd
	{
		MenuSearchCmd = 0,
		ClearRecentlyUsedCmd,
		RepeatLastCommandCmd,
		Separator1,
		AboutCmd,
		CmdCount
	};
	FuncItem g_funcs[CmdCount];
	ShortcutKey g_keyMenuSearch{true, false, false, VK_F1};

	QMainWindow* mainWindow() { return static_cast<QMainWindow*>(static_cast<QWidget*>(host().data()._nppHandle)); }
	void focusEditor()
	{
		if (auto* view = static_cast<QWidget*>(host().currentView()))
			view->setFocus();
	}

	std::string pluginPath()
	{
		Dl_info i{};
		dladdr(reinterpret_cast<void*>(&pluginPath), &i);
		return i.dli_fname ? i.dli_fname : "";
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Localization/LocalizedStrings.cs

	struct Strings
	{
		QString SearchWidgetTitle = QStringLiteral("Search Notepad++");
		QString MenuTitle_RepeatCommand_Previous = QStringLiteral("Repeat previous command");
		QString MenuTitle_RepeatCommand_arg = QStringLiteral("Repeat command \u201C{0}\u201D");
		QString MenuTitle_About = QStringLiteral("&About NppMenuSearch");
		QString MenuTitle_FixWidgetSize = QStringLiteral("&Lock widget size");
		QString MenuTitle_ChangeShortcut = QStringLiteral("Change &Shortcut...");
		QString MenuTitle_Execute = QStringLiteral("E&xecute");
		QString MenuTitle_SelectTab = QStringLiteral("Select &Tab");
		QString MenuTitle_OpenDialog = QStringLiteral("&Open Dialog");
		QString GroupTitle_RecentlyUsed = QStringLiteral("Recently Used");
		QString GroupTitle_Menu = QStringLiteral("Menu");
		QString GroupTitle_Preferences = QStringLiteral("Preferences");
		QString GroupTitle_OpenFiles = QStringLiteral("Open Files");
		QString SwitchGroupHelpText = QStringLiteral("TAB switches groups: Recently Used \u2194 Menu \u2194 Open Files \u2194 Preferences.");
		QString ShortcutHelpText_arg = QStringLiteral("Press {0} again for all results.");
	} g_strings;

	QString nativeLangFileName()
	{
		char buf[512] = {};
		host().npp(NPPM_GETNATIVELANGFILENAME, sizeof buf, reinterpret_cast<LPARAM>(buf));
		return QString::fromUtf8(buf);
	}

	// Localizations.cs LoadStrings: <NppMenuSearch><Native-Lang>...</Native-Lang></NppMenuSearch>
	void loadStrings()
	{
		g_strings = Strings();
		const QString lang = nativeLangFileName();
		if (lang.isEmpty())
			return;
		QFile f(QString::fromStdString(pluginPath()) + QLatin1Char('.') + lang);
		QDomDocument doc;
		if (!f.open(QIODevice::ReadOnly) || !doc.setContent(&f))
			return;
		const QDomElement root = doc.documentElement().firstChildElement(QStringLiteral("Native-Lang"));
		auto read = [&](QString& text, const char* path) {
			QDomElement e = root;
			for (const QString& part : QString::fromLatin1(path).split(QLatin1Char('/')))
				e = e.firstChildElement(part);
			if (!e.isNull())
				text = e.text();
		};
		read(g_strings.SearchWidgetTitle, "General/SearchWidgetTitle");
		read(g_strings.MenuTitle_RepeatCommand_Previous, "MenuTitles/RepeatPreviousCommand");
		read(g_strings.MenuTitle_RepeatCommand_arg, "MenuTitles/RepeatCommand");
		read(g_strings.MenuTitle_About, "MenuTitles/About");
		read(g_strings.MenuTitle_FixWidgetSize, "MenuTitles/FixWidgetSize");
		read(g_strings.MenuTitle_ChangeShortcut, "MenuTitles/ChangeShortcut");
		read(g_strings.MenuTitle_Execute, "MenuTitles/Execute");
		read(g_strings.MenuTitle_SelectTab, "MenuTitles/SelectTab");
		read(g_strings.MenuTitle_OpenDialog, "MenuTitles/OpenDialog");
		read(g_strings.GroupTitle_RecentlyUsed, "GroupTitles/RecentlyUsed");
		read(g_strings.GroupTitle_Menu, "GroupTitles/Menu");
		read(g_strings.GroupTitle_Preferences, "GroupTitles/Preferences");
		read(g_strings.GroupTitle_OpenFiles, "GroupTitles/OpenFiles");
		read(g_strings.SwitchGroupHelpText, "Help/SwitchGroup");
		read(g_strings.ShortcutHelpText_arg, "Help/RepeatForAllResults");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Settings.cs: NppMenuSearch.xml

	struct UniqueControlIdx
	{
		unsigned controlId = 0;
		unsigned pageIdx = 0;
		bool operator==(const UniqueControlIdx& o) const { return controlId == o.controlId && pageIdx == o.pageIdx; }
	};

	std::list<UniqueControlIdx> g_recentlyUsed;
	int g_preferredToolbarWidth = 0;
	bool g_fixedToolbarWidth = false;
	QSize g_preferredResultsWindowSize(0, 0);

	QString settingsPath() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/NppMenuSearch.xml"); }

	void loadSettings()
	{
		QFile f(settingsPath());
		QDomDocument doc;
		if (!f.open(QIODevice::ReadOnly) || !doc.setContent(&f))
			return;
		const QDomElement root = doc.documentElement();
		g_recentlyUsed.clear();
		for (QDomElement e = root.firstChildElement(QStringLiteral("RecentlyUsedItems")).firstChildElement(); !e.isNull(); e = e.nextSiblingElement())
		{
			bool okId = false, okPage = false;
			const qlonglong id = e.attribute(QStringLiteral("id")).toLongLong(&okId);
			const qlonglong page = e.attribute(QStringLiteral("pageIdx")).toLongLong(&okPage);
			if (okId && okPage)
				g_recentlyUsed.push_back({static_cast<unsigned>(id), static_cast<unsigned>(page)});
		}
		g_preferredToolbarWidth = 0;
		const int width = root.firstChildElement(QStringLiteral("PreferredToolbarWidth")).attribute(QStringLiteral("value")).toInt();
		if (width > 0)
			g_preferredToolbarWidth = width;
		g_fixedToolbarWidth = root.firstChildElement(QStringLiteral("FixedToolbarWidth")).attribute(QStringLiteral("value")).toInt() != 0;
		const QDomElement size = root.firstChildElement(QStringLiteral("PreferredResultsWindowSize"));
		const int w = size.attribute(QStringLiteral("width")).toInt(), h = size.attribute(QStringLiteral("height")).toInt();
		g_preferredResultsWindowSize = w > 0 && h > 0 ? QSize(w, h) : QSize(0, 0);
	}

	void saveSettings()
	{
		QDomDocument doc;
		doc.appendChild(doc.createProcessingInstruction(QStringLiteral("xml"), QStringLiteral("version=\"1.0\" encoding=\"utf-8\"")));
		QDomElement root = doc.createElement(QStringLiteral("Settings"));
		doc.appendChild(root);
		QDomElement items = doc.createElement(QStringLiteral("RecentlyUsedItems"));
		root.appendChild(items);
		for (const UniqueControlIdx& id : g_recentlyUsed)
		{
			QDomElement item = doc.createElement(QStringLiteral("Item"));
			item.setAttribute(QStringLiteral("id"), QString::number(static_cast<int>(id.controlId)));
			item.setAttribute(QStringLiteral("pageIdx"), QString::number(static_cast<int>(id.pageIdx)));
			items.appendChild(item);
		}
		QDomElement width = doc.createElement(QStringLiteral("PreferredToolbarWidth"));
		width.setAttribute(QStringLiteral("value"), QString::number(g_preferredToolbarWidth));
		root.appendChild(width);
		QDomElement fixed = doc.createElement(QStringLiteral("FixedToolbarWidth"));
		fixed.setAttribute(QStringLiteral("value"), g_fixedToolbarWidth ? QStringLiteral("1") : QStringLiteral("0"));
		root.appendChild(fixed);
		QDomElement size = doc.createElement(QStringLiteral("PreferredResultsWindowSize"));
		size.setAttribute(QStringLiteral("width"), QString::number(g_preferredResultsWindowSize.width()));
		size.setAttribute(QStringLiteral("height"), QString::number(g_preferredResultsWindowSize.height()));
		root.appendChild(size);
		QDir().mkpath(QString::fromStdString(host().pluginsConfigDir()));
		QFile f(settingsPath());
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			f.write(doc.toByteArray(2));
	}

	// ---------------------------------------------------------------------------------------------------------------
	// HierarchyItem.cs, MenuItem.cs, DialogItem.cs

	struct Item
	{
		enum Kind
		{
			Menu,
			Dialog
		} kind = Menu;
		QString text;
		QString shortcut;
		unsigned commandId = 0;
		UniqueControlIdx ctrlIdx; // Dialog
		QIcon icon;
		Item* parent = nullptr;
		std::vector<std::unique_ptr<Item>> items;

		Item* add(std::unique_ptr<Item> item)
		{
			item->parent = this;
			items.push_back(std::move(item));
			return items.back().get();
		}

		std::unique_ptr<Item> take(Item* item)
		{
			for (auto it = items.begin(); it != items.end(); ++it)
				if (it->get() == item)
				{
					std::unique_ptr<Item> out = std::move(*it);
					items.erase(it);
					out->parent = nullptr;
					return out;
				}
			return nullptr;
		}

		void finalItems(std::vector<Item*>& out)
		{
			if (items.empty())
				out.push_back(this);
			else
				for (auto& sub : items)
					sub->finalItems(out);
		}

		QString plainText() const
		{
			QString t = text;
			return t.remove(QLatin1Char('&'));
		}

		double matchingSimilarity(const QStringList& words) const
		{
			const QString t = plainText();
			std::vector<bool> matched(static_cast<size_t>(t.size()), false);
			qsizetype wordCharsCount = 0, matchedWordCharsCount = 0;
			QStringList unmatchedWords;
			for (const QString& word : words)
			{
				wordCharsCount += word.size();
				const qsizetype pos = t.indexOf(word, 0, Qt::CaseInsensitive);
				if (pos >= 0)
				{
					matchedWordCharsCount += word.size();
					for (qsizetype i = pos; i < pos + word.size() && i < t.size(); ++i)
						matched[static_cast<size_t>(i)] = true;
				}
				else
					unmatchedWords << word;
			}
			if (wordCharsCount == 0)
				return 0.0;
			qsizetype matchable = t.size(), matchedChars = 0;
			for (qsizetype i = 0; i < t.size(); ++i)
			{
				if (matched[static_cast<size_t>(i)])
					++matchedChars;
				else if (t[i] <= QLatin1Char(' '))
					--matchable;
			}
			if (matchable < 1)
				matchable = 1;
			double result = static_cast<double>(matchedChars) / static_cast<double>(matchable);
			result *= static_cast<double>(matchedWordCharsCount) / static_cast<double>(wordCharsCount);
			if (parent)
				result = result * 0.5 + 0.5 * parent->matchingSimilarity(unmatchedWords);
			return result;
		}

		QString toString() const
		{
			QString result;
			if (parent)
			{
				result = parent->toString();
				if (!result.isEmpty())
					result += QStringLiteral(" \u2192 ");
			}
			result += plainText();
			if (kind == Menu && !shortcut.isEmpty() && !items.size())
				result += QStringLiteral(" (") + shortcut + QLatin1Char(')');
			return result;
		}
	};

	// HierarchyItem.RemoveRedundantHeadings
	std::unique_ptr<Item> removeRedundantHeadings(std::unique_ptr<Item> item)
	{
		for (auto& sub : item->items)
		{
			sub = removeRedundantHeadings(std::move(sub));
			sub->parent = item.get();
		}
		if (item->items.size() == 1 && item->items[0]->text == item->text)
		{
			std::unique_ptr<Item> only = std::move(item->items[0]);
			only->parent = nullptr;
			return only;
		}
		return item;
	}

	// MenuItem(hmenu): the menu bar's QMenus
	void addMenu(Item* parent, QMenu* menu)
	{
		for (QAction* a : menu->actions())
		{
			if (a->isSeparator() || !a->isVisible() || a->text().isEmpty())
				continue;
			auto item = std::make_unique<Item>();
			// as upstream: "text\tshortcut" (the host's menu texts), else the action's shortcut
			const QString text = a->text();
			const qsizetype tab = text.indexOf(QLatin1Char('\t'));
			item->text = tab < 0 ? text : text.left(tab);
			item->shortcut = tab < 0 ? a->shortcut().toString(QKeySequence::NativeText) : text.mid(tab + 1);
			item->commandId = a->data().toUInt();
			item->icon = a->icon();
			Item* added = parent->add(std::move(item));
			if (QMenu* sub = a->menu())
				addMenu(added, sub);
		}
	}

	std::unique_ptr<Item> buildMainMenu()
	{
		auto root = std::make_unique<Item>();
		for (QAction* a : mainWindow()->menuBar()->actions())
		{
			if (!a->menu() || !a->isVisible())
				continue;
			auto item = std::make_unique<Item>();
			item->text = a->text();
			Item* added = root->add(std::move(item));
			addMenu(added, a->menu());
		}
		return root;
	}

	// DialogItem.CreateFromDialogFlat and ReorderItemsByGroupBoxes on a NotePadLX Preferences page
	std::unique_ptr<Item> buildPage(QWidget* page, unsigned pageIdx, const QString& title)
	{
		auto pageItem = std::make_unique<Item>();
		pageItem->kind = Item::Dialog;
		pageItem->text = title;
		struct Ctrl
		{
			Item* item;
			QRect rect;
		};
		std::vector<Ctrl> groups, others;
		for (QObject* o : page->children())
		{
			auto* w = qobject_cast<QWidget*>(o);
			if (!w || w->isHidden())
				continue;
			const QVariant id = w->property("rcId");
			if (!id.isValid())
				continue;
			QString text;
			bool isGroup = false;
			if (auto* g = qobject_cast<QGroupBox*>(w))
			{
				text = g->title();
				isGroup = !text.isEmpty();
			}
			else if (auto* b = qobject_cast<QAbstractButton*>(w))
				text = b->text();
			else if (auto* l = qobject_cast<QLabel*>(w))
				text = l->text();
			else
				continue;
			if (text.trimmed().isEmpty())
				continue;
			auto item = std::make_unique<Item>();
			item->kind = Item::Dialog;
			item->text = text;
			item->ctrlIdx = {id.toUInt(), pageIdx};
			Item* added = pageItem->add(std::move(item));
			(isGroup ? groups : others).push_back({added, w->geometry()});
		}
		auto byWidth = [](const Ctrl& a, const Ctrl& b) { return a.rect.width() < b.rect.width(); };
		std::vector<Ctrl> narrowFirst = groups;
		std::sort(narrowFirst.begin(), narrowFirst.end(), byWidth);
		std::vector<Ctrl> wideFirst(narrowFirst.rbegin(), narrowFirst.rend());
		// inner group boxes into the narrowest top-level group box around them
		for (const Ctrl& inner : wideFirst)
			for (const Ctrl& outer : narrowFirst)
			{
				if (outer.item == inner.item || outer.item->parent != pageItem.get())
					continue;
				if (outer.rect.contains(inner.rect))
				{
					outer.item->add(inner.item->parent->take(inner.item));
					break;
				}
			}
		// the other controls into the narrowest group box around them
		for (const Ctrl& other : others)
			for (const Ctrl& group : narrowFirst)
				if (group.rect.contains(other.rect))
				{
					group.item->add(other.item->parent->take(other.item));
					break;
				}
		return pageItem;
	}

	std::unique_ptr<Item> buildPreferences()
	{
		auto* dlg = reinterpret_cast<QWidget*>(host().npp(NPPM_NPLX_GETPREFERENCEDLG, 0, 0));
		auto root = std::make_unique<Item>();
		root->kind = Item::Dialog;
		if (!dlg)
			return root;
		root->text = dlg->windowTitle();
		auto* list = dlg->findChild<QListWidget*>(QString(), Qt::FindDirectChildrenOnly);
		std::vector<QWidget*> pages;
		for (QObject* o : dlg->children())
			if (auto* page = qobject_cast<QDialog*>(o))
				pages.push_back(page);
		for (size_t i = 0; i < pages.size(); ++i)
		{
			const QString title = list && static_cast<int>(i) < list->count() ? list->item(static_cast<int>(i))->text() : pages[i]->windowTitle();
			root->add(buildPage(pages[i], static_cast<unsigned>(i), title));
		}
		return removeRedundantHeadings(std::move(root));
	}

	// TabItem.cs
	struct TabItem
	{
		int view = MAIN_VIEW;
		int index = 0;
		QString fullFileName;
		QString fileName() const { return QFileInfo(fullFileName).fileName(); }
		bool matches(const QString& search) const { return !fullFileName.isEmpty() && fileName().contains(search, Qt::CaseInsensitive); }
		QString toolTip() const { return (view == MAIN_VIEW ? QStringLiteral("Primary View") : QStringLiteral("Secondary View")) + QStringLiteral(": ") + fullFileName; }
	};

	std::vector<TabItem> openFileTabs()
	{
		std::vector<TabItem> tabs;
		for (int view : {MAIN_VIEW, SUB_VIEW})
		{
			const int count = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
			for (int i = 0; i < count; ++i)
			{
				const auto id = static_cast<UINT_PTR>(host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(i), view));
				if (!id)
					continue;
				tabs.push_back({view, i, QString::fromStdString(host().pathOfBuffer(id))});
			}
		}
		return tabs;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Main.cs: the plugin's own menu items

	QAction* pluginAction(int cmd)
	{
		auto* menu = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU, 0));
		if (!menu)
			return nullptr;
		const int id = g_funcs[cmd]._cmdID;
		for (QAction* a : menu->findChildren<QAction*>())
			if (!a->menu() && a->data().toInt() == id)
				return a;
		for (QMenu* sub : menu->findChildren<QMenu*>())
			for (QAction* a : sub->actions())
				if (!a->menu() && a->data().toInt() == id)
					return a;
		return nullptr;
	}

	QString menuSearchShortcut()
	{
		QAction* a = pluginAction(MenuSearchCmd);
		if (!a)
			return QString();
		const qsizetype tab = a->text().indexOf(QLatin1Char('\t'));
		return tab < 0 ? a->shortcut().toString(QKeySequence::NativeText) : a->text().mid(tab + 1);
	}

	QString menuSearchTitle()
	{
		const QString shortcut = menuSearchShortcut();
		return shortcut.isEmpty() ? g_strings.SearchWidgetTitle : QStringLiteral("%1 (%2)").arg(g_strings.SearchWidgetTitle, shortcut);
	}

	struct LastUsed
	{
		QString text;
		unsigned commandId = 0;
	};

	// Main.GetLastUsedMenuItem
	std::optional<LastUsed> lastUsedMenuItem()
	{
		const auto rlcId = static_cast<unsigned>(g_funcs[RepeatLastCommandCmd]._cmdID);
		std::unique_ptr<Item> menu = buildMainMenu();
		std::vector<Item*> finals;
		menu->finalItems(finals);
		for (const UniqueControlIdx& id : g_recentlyUsed)
		{
			if (id.controlId == rlcId)
				continue;
			for (Item* item : finals)
				if (item->commandId == id.controlId && item->commandId != 0)
					return LastUsed{item->toString(), item->commandId};
		}
		return std::nullopt;
	}

	void recalcRepeatLastCommandMenuItem()
	{
		QAction* a = pluginAction(RepeatLastCommandCmd);
		if (!a)
			return;
		const auto last = lastUsedMenuItem();
		a->setEnabled(last.has_value());
		const qsizetype tab = a->text().indexOf(QLatin1Char('\t'));
		const QString shortcut = tab < 0 ? QString() : a->text().mid(tab); // the host's "\tshortcut"
		a->setText((last ? QString(g_strings.MenuTitle_RepeatCommand_arg).replace(QStringLiteral("{0}"), last->text) : g_strings.MenuTitle_RepeatCommand_Previous) + shortcut);
	}

	void runCommand(unsigned id)
	{
		host().npp(NPPM_MENUCOMMAND, 0, static_cast<LPARAM>(id));
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Searches the menus, the preferences and the open files.");
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Forms/ResultsPopup.cs

	class ResultsPopup : public QFrame
	{
	public:
		enum Group
		{
			RecentlyUsed,
			Menu,
			OpenFiles,
			Preferences,
			GroupCount
		};

		ResultsPopup()
			: QFrame(mainWindow(), Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus)
		{
			setObjectName(QStringLiteral("NppMenuSearchResults"));
			setAttribute(Qt::WA_ShowWithoutActivating);
			setFrameShape(QFrame::StyledPanel);
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(2, 2, 2, 2);
			layout->setSpacing(2);
			m_list = new QListWidget;
			m_list->setObjectName(QStringLiteral("NppMenuSearchList"));
			m_list->setFocusPolicy(Qt::NoFocus);
			m_list->setContextMenuPolicy(Qt::CustomContextMenu);
			m_list->setUniformItemSizes(false);
			layout->addWidget(m_list, 1);
			auto* bottom = new QHBoxLayout;
			m_help = new QLabel;
			m_help->setObjectName(QStringLiteral("NppMenuSearchHelp"));
			m_help->setWordWrap(true);
			m_help->setEnabled(false);
			bottom->addWidget(m_help, 1);
			bottom->addWidget(new QSizeGrip(this), 0, Qt::AlignBottom | Qt::AlignRight);
			layout->addLayout(bottom);
			resize(g_preferredResultsWindowSize.width() > 0 ? g_preferredResultsWindowSize : QSize(450, 400));

			connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
				if (item->flags() & Qt::ItemIsSelectable)
				{
					m_list->setCurrentItem(item);
					itemSelected();
				}
			});
			connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
				if (QListWidgetItem* item = m_list->itemAt(pos); item && (item->flags() & Qt::ItemIsSelectable))
					m_list->setCurrentItem(item);
				showContextMenu(m_list->viewport()->mapToGlobal(pos));
			});
		}

		QLineEdit* owner = nullptr;
		std::function<void()> finished;

		void open(QLineEdit* field)
		{
			owner = field;
			if (isVisible())
				return;
			m_maxMenu = kDefaultMaxMenuResults;
			m_maxPreferences = kDefaultMaxPreferencesResults;
			QString help = g_strings.SwitchGroupHelpText;
			const QString shortcut = menuSearchShortcut();
			if (!shortcut.isEmpty())
			{
				const QString shortcutHelp = QString(g_strings.ShortcutHelpText_arg).replace(QStringLiteral("{0}"), shortcut);
				if (!shortcutHelp.isEmpty())
				{
					const QChar last = shortcutHelp.back();
					help = (last <= QLatin1Char(' ') || last == QChar(0x2028) || last == QChar(0x2029) || last == QChar(0x200B)) ? shortcutHelp + help : shortcutHelp + QLatin1Char(' ') + help;
				}
			}
			m_help->setText(help);
			m_help->setVisible(true);
			m_mainMenu = buildMainMenu();
			if (!m_preferences || m_preferencesDirty)
			{
				m_preferences = buildPreferences();
				m_preferencesDirty = false;
			}
			m_tabs = openFileTabs();
			// under the right end of the search field, inside the screen
			const QPoint bottomRight = field->mapToGlobal(QPoint(field->width(), field->height()));
			QPoint pt(bottomRight.x() - width(), bottomRight.y());
			if (QScreen* screen = field->screen())
			{
				const QRect area = screen->availableGeometry();
				pt.setX(std::clamp(pt.x(), area.left(), std::max(area.left(), area.right() - width())));
			}
			move(pt);
			rebuild();
			show();
			raise();
		}

		void preferencesChanged() { m_preferencesDirty = true; }

		void showMoreResults()
		{
			m_maxMenu = INT_MAX;
			m_maxPreferences = INT_MAX;
			m_help->setVisible(false);
			rebuild();
		}

		void textChanged()
		{
			m_maxMenu = kDefaultMaxMenuResults;
			m_maxPreferences = kDefaultMaxPreferencesResults;
			m_help->setVisible(true);
			rebuild();
		}

		// upstream OwnerTextBox_KeyDown
		bool key(QKeyEvent* e)
		{
			switch (e->key())
			{
				case Qt::Key_Down:
					step(+1);
					return true;
				case Qt::Key_Up:
					step(-1);
					return true;
				case Qt::Key_Tab:
					switchGroup(e->modifiers() & Qt::ShiftModifier ? -1 : +1);
					return true;
				case Qt::Key_Backtab:
					switchGroup(-1);
					return true;
				case Qt::Key_Return:
				case Qt::Key_Enter:
					itemSelected();
					return true;
				case Qt::Key_Menu:
					if (QListWidgetItem* item = m_list->currentItem())
					{
						const QRect r = m_list->visualItemRect(item);
						showContextMenu(m_list->viewport()->mapToGlobal(r.bottomRight()));
						return true;
					}
					return false;
				default:
					return false;
			}
		}

		void itemSelected()
		{
			QListWidgetItem* current = m_list->currentItem();
			if (!current || !(current->flags() & Qt::ItemIsSelectable))
				return;
			const int kind = current->data(KindRole).toInt();
			if (kind == KindMenu)
			{
				const UniqueControlIdx id{current->data(IdRole).toUInt(), 0};
				g_recentlyUsed.remove(id);
				g_recentlyUsed.push_front(id);
				done();
				focusEditor();
				runCommand(id.controlId);
				recalcRepeatLastCommandMenuItem();
			}
			else if (kind == KindDialog)
			{
				const UniqueControlIdx id{current->data(IdRole).toUInt(), current->data(PageRole).toUInt()};
				g_recentlyUsed.remove(id);
				g_recentlyUsed.push_front(id);
				done();
				host().npp(NPPM_INTERNAL_LAUNCHPREFERENCES, id.pageIdx, static_cast<LPARAM>(id.controlId));
			}
			else if (kind == KindTab)
			{
				const int view = current->data(IdRole).toInt();
				const int index = current->data(PageRole).toInt();
				done();
				host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(view), index);
			}
		}

		void hideEvent(QHideEvent* e) override
		{
			g_preferredResultsWindowSize = size();
			QFrame::hideEvent(e);
		}

	private:
		enum Kind
		{
			KindHeader,
			KindMenu,
			KindDialog,
			KindTab
		};
		static constexpr int KindRole = Qt::UserRole;
		static constexpr int IdRole = Qt::UserRole + 1;
		static constexpr int PageRole = Qt::UserRole + 2;
		static constexpr int GroupRole = Qt::UserRole + 3;

		void done()
		{
			hide();
			if (owner)
			{
				const QSignalBlocker block(owner);
				owner->clear();
			}
			if (finished)
				finished();
		}

		QListWidgetItem* addHeader(const QString& text)
		{
			auto* item = new QListWidgetItem(text, m_list);
			item->setFlags(Qt::ItemIsEnabled);
			QFont f = item->font();
			f.setBold(true);
			item->setFont(f);
			item->setData(KindRole, KindHeader);
			return item;
		}

		QListWidgetItem* addResult(const QString& text, const QIcon& icon, Kind kind, int group)
		{
			auto* item = new QListWidgetItem(icon, QString(text).replace(QLatin1Char('\n'), QLatin1Char(' ')).remove(QLatin1Char('\r')), m_list);
			item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
			item->setData(KindRole, kind);
			item->setData(GroupRole, group);
			return item;
		}

		// upstream RebuildResultsList
		void rebuild()
		{
			const QString search = owner ? owner->text() : QString();
			const QStringList words = search.split(QLatin1Char(' '));
			auto ranked = [&](Item* root) {
				std::vector<Item*> finals;
				root->finalItems(finals);
				std::vector<std::pair<double, Item*>> scored;
				for (Item* item : finals)
					if (item != root)
						if (const double s = item->matchingSimilarity(words); s > 0.0)
							scored.emplace_back(s, item);
				std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
				std::vector<Item*> out;
				for (auto& [s, item] : scored)
					out.push_back(item);
				return out;
			};
			const std::vector<Item*> menuItems = ranked(m_mainMenu.get());
			const std::vector<Item*> prefItems = m_preferences ? ranked(m_preferences.get()) : std::vector<Item*>();
			std::vector<Item*> recentlyUsed;
			for (const UniqueControlIdx& id : g_recentlyUsed)
			{
				if (static_cast<int>(recentlyUsed.size()) == kRecentlyUsedListCount)
					break;
				Item* found = nullptr;
				for (Item* item : menuItems)
					if (item->commandId == id.controlId && id.controlId)
					{
						found = item;
						break;
					}
				if (!found)
					for (Item* item : prefItems)
						if (item->ctrlIdx == id)
						{
							found = item;
							break;
						}
				if (found && std::find(recentlyUsed.begin(), recentlyUsed.end(), found) == recentlyUsed.end())
					recentlyUsed.push_back(found);
			}
			std::vector<const TabItem*> tabs;
			for (const TabItem& t : m_tabs)
				if (t.matches(search) && static_cast<int>(tabs.size()) < m_maxMenu)
					tabs.push_back(&t);
			const auto recentMenus = std::count_if(recentlyUsed.begin(), recentlyUsed.end(), [](Item* i) { return i->kind == Item::Menu; });
			const auto recentPrefs = static_cast<qsizetype>(recentlyUsed.size()) - recentMenus;

			m_list->clear();
			auto isRecent = [&](Item* item) { return std::find(recentlyUsed.begin(), recentlyUsed.end(), item) != recentlyUsed.end(); };
			auto addItem = [&](Item* item, int group) {
				QListWidgetItem* row = addResult(item->toString(), item->kind == Item::Menu ? item->icon : gearIcon(), item->kind == Item::Menu ? KindMenu : KindDialog, group);
				row->setData(IdRole, item->kind == Item::Menu ? item->commandId : item->ctrlIdx.controlId);
				row->setData(PageRole, item->ctrlIdx.pageIdx);
			};
			if (!recentlyUsed.empty())
			{
				addHeader(g_strings.GroupTitle_RecentlyUsed);
				for (Item* item : recentlyUsed)
					addItem(item, RecentlyUsed);
			}
			bool header = false;
			int i = 0;
			for (Item* item : menuItems)
			{
				if (isRecent(item))
					continue;
				if (i++ == m_maxMenu)
					break;
				if (!header)
				{
					addHeader(QStringLiteral("%1 (%2)").arg(g_strings.GroupTitle_Menu).arg(static_cast<qsizetype>(menuItems.size()) - recentMenus));
					header = true;
				}
				addItem(item, Menu);
			}
			if (!tabs.empty())
			{
				addHeader(QStringLiteral("%1 (%2)").arg(g_strings.GroupTitle_OpenFiles).arg(tabs.size()));
				for (const TabItem* t : tabs)
				{
					QListWidgetItem* row = addResult(t->fileName(), QIcon(), KindTab, OpenFiles);
					row->setToolTip(t->toolTip());
					row->setData(IdRole, t->view);
					row->setData(PageRole, t->index);
				}
			}
			header = false;
			i = 0;
			for (Item* item : prefItems)
			{
				if (isRecent(item))
					continue;
				if (i++ == m_maxPreferences)
					break;
				if (!header)
				{
					addHeader(QStringLiteral("%1 (%2)").arg(g_strings.GroupTitle_Preferences).arg(static_cast<qsizetype>(prefItems.size()) - recentPrefs));
					header = true;
				}
				addItem(item, Preferences);
			}
			for (int r = 0; r < m_list->count(); ++r)
				if (m_list->item(r)->flags() & Qt::ItemIsSelectable)
				{
					m_list->setCurrentRow(r);
					break;
				}
		}

		QIcon gearIcon() const { return nplx::icon(QStringLiteral("gear")); }

		std::vector<int> selectableRows() const
		{
			std::vector<int> rows;
			for (int r = 0; r < m_list->count(); ++r)
				if (m_list->item(r)->flags() & Qt::ItemIsSelectable)
					rows.push_back(r);
			return rows;
		}

		void step(int delta)
		{
			const std::vector<int> rows = selectableRows();
			if (rows.empty())
				return;
			const auto it = std::find(rows.begin(), rows.end(), m_list->currentRow());
			int index = it == rows.end() ? 0 : static_cast<int>(it - rows.begin()) + delta;
			if (it != rows.end())
				index = (index + static_cast<int>(rows.size())) % static_cast<int>(rows.size());
			m_list->setCurrentRow(rows[static_cast<size_t>(index)]);
			m_list->scrollToItem(m_list->currentItem());
		}

		// upstream Keys.Tab: the first item of the next (previous) group that has items
		void switchGroup(int delta)
		{
			const std::vector<int> rows = selectableRows();
			if (rows.empty())
				return;
			QListWidgetItem* current = m_list->currentItem();
			int group = current ? current->data(GroupRole).toInt() : 0;
			for (int n = 0; n < GroupCount; ++n)
			{
				group = (group + delta + GroupCount) % GroupCount;
				for (int r : rows)
					if (m_list->item(r)->data(GroupRole).toInt() == group)
					{
						m_list->setCurrentRow(r);
						m_list->scrollToItem(m_list->currentItem());
						return;
					}
			}
		}

		void showContextMenu(const QPoint& globalPos)
		{
			QListWidgetItem* current = m_list->currentItem();
			const int kind = current && (current->flags() & Qt::ItemIsSelectable) ? current->data(KindRole).toInt() : KindHeader;
			QMenu menu(this);
			menu.setObjectName(QStringLiteral("NppMenuSearchContextMenu"));
			QAction* execute = menu.addAction(g_strings.MenuTitle_Execute);
			QAction* openDialog = menu.addAction(g_strings.MenuTitle_OpenDialog);
			QAction* selectTab = menu.addAction(g_strings.MenuTitle_SelectTab);
			menu.addSeparator();
			QAction* changeShortcut = menu.addAction(g_strings.MenuTitle_ChangeShortcut);
			execute->setEnabled(kind != KindHeader);
			openDialog->setVisible(kind == KindDialog);
			selectTab->setVisible(kind == KindTab);
			execute->setVisible(!openDialog->isVisible() && !selectTab->isVisible());
			changeShortcut->setEnabled(kind == KindMenu);
			QAction* chosen = menu.exec(globalPos);
			if (!chosen)
				return;
			if (chosen == changeShortcut)
				openShortcutMapper(current->data(IdRole).toUInt(), current->text());
			else
				itemSelected();
		}

		// upstream OpenShortcutMapper / ShortcutMapperUtil.GotoGridItem
		void openShortcutMapper(unsigned commandId, const QString& resultText)
		{
			QString name;
			{
				std::vector<Item*> finals;
				m_mainMenu->finalItems(finals);
				for (Item* item : finals)
					if (item->commandId == commandId)
						name = item->plainText();
			}
			if (name.isEmpty())
				name = resultText;
			done();
			const bool plugin = commandId >= ID_PLUGINS_CMD && commandId <= ID_PLUGINS_CMD_DYNAMIC_LIMIT;
			// the Shortcut Mapper is modal: wait for it (up to 2 s) from its event loop
			auto* timer = new QTimer(mainWindow());
			timer->setInterval(20);
			auto tries = std::make_shared<int>(0);
			QObject::connect(timer, &QTimer::timeout, timer, [timer, tries, name, plugin] {
				QWidget* modal = QApplication::activeModalWidget();
				auto* grid = modal ? modal->findChild<QTableWidget*>(QStringLiteral("shortcutGrid")) : nullptr;
				if (!grid || grid->rowCount() == 0)
				{
					if (++*tries > 100)
						timer->deleteLater();
					return;
				}
				timer->deleteLater();
				for (auto* tabs : modal->findChildren<QTabBar*>())
					if (tabs->property("rcId").toInt() == kBabyGridTabBar)
					{
						tabs->setCurrentIndex(plugin ? kShortcutMapperPluginTab : 0);
						break;
					}
				for (int r = 0; r < grid->rowCount(); ++r)
					if (QTableWidgetItem* cell = grid->item(r, 0); cell && QString(cell->text()).remove(QLatin1Char('&')) == name)
					{
						grid->setCurrentCell(r, 0);
						grid->scrollToItem(cell);
						grid->setFocus();
						return;
					}
				QApplication::beep();
			});
			timer->start();
			host().npp(NPPM_MENUCOMMAND, 0, IDM_SETTING_SHORTCUT_MAPPER);
		}

		QListWidget* m_list;
		QLabel* m_help;
		std::unique_ptr<Item> m_mainMenu = std::make_unique<Item>();
		std::unique_ptr<Item> m_preferences;
		bool m_preferencesDirty = false;
		std::vector<TabItem> m_tabs;
		int m_maxMenu = kDefaultMaxMenuResults;
		int m_maxPreferences = kDefaultMaxPreferencesResults;
	};

	QPointer<ResultsPopup> g_popup;

	ResultsPopup* popup()
	{
		if (!g_popup)
			g_popup = new ResultsPopup;
		return g_popup;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Forms/ToolbarSearchForm.cs and Forms/FlyingSearchForm.cs: the search field

	class SearchWidget : public QWidget
	{
	public:
		explicit SearchWidget(bool flying)
			: QWidget(flying ? mainWindow() : nullptr, flying ? Qt::Tool | Qt::FramelessWindowHint : Qt::Widget)
			, m_flying(flying)
		{
			setObjectName(flying ? QStringLiteral("NppMenuSearchFlying") : QStringLiteral("NppMenuSearchToolbar"));
			auto* layout = new QHBoxLayout(this);
			layout->setContentsMargins(flying ? 4 : 2, flying ? 4 : 0, flying ? 4 : 2, flying ? 4 : 0);
			layout->setSpacing(2);
			m_field = new QLineEdit;
			m_field->setObjectName(QStringLiteral("NppMenuSearchField"));
			m_field->setClearButtonEnabled(true);
			layout->addWidget(m_field, 1);
			if (!flying)
			{
				m_options = new QToolButton;
				m_options->setObjectName(QStringLiteral("NppMenuSearchOptions"));
				m_options->setText(QStringLiteral("\u205E"));
				m_options->setAutoRaise(true);
				m_options->setPopupMode(QToolButton::InstantPopup);
				auto* menu = new QMenu(m_options);
				m_fix = menu->addAction(QString());
				m_fix->setObjectName(QStringLiteral("NppMenuSearchFixWidth"));
				m_fix->setCheckable(true);
				m_about = menu->addAction(QString(), [] { about(); });
				connect(m_fix, &QAction::toggled, this, [this](bool on) {
					if (on)
						g_preferredToolbarWidth = width();
					g_fixedToolbarWidth = on;
					applyWidth();
				});
				m_options->setMenu(menu);
				layout->addWidget(m_options);
			}
			m_field->installEventFilter(this);
			connect(m_field, &QLineEdit::textChanged, this, [this] { textChanged(); });
			updateStrings();
			if (!flying)
				applyWidth();
			else
				resize(320, sizeHint().height());
		}

		QLineEdit* field() const { return m_field; }

		void updateStrings()
		{
			m_field->setPlaceholderText(menuSearchTitle());
			if (m_fix)
			{
				const QSignalBlocker block(m_fix);
				m_fix->setText(g_strings.MenuTitle_FixWidgetSize);
				m_fix->setChecked(g_fixedToolbarWidth);
				m_about->setText(g_strings.MenuTitle_About);
			}
		}

		void applyWidth()
		{
			if (g_fixedToolbarWidth)
			{
				setFixedWidth(std::max(kMinToolbarWidth, g_preferredToolbarWidth > 0 ? g_preferredToolbarWidth : 250));
				setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
			}
			else
			{
				setMinimumWidth(kMinToolbarWidth);
				setMaximumWidth(QWIDGETSIZE_MAX);
				setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
			}
		}

		// upstream SelectSearchField
		void select()
		{
			if (m_flying)
			{
				QMainWindow* mw = mainWindow();
				const QPoint topRight = mw->mapToGlobal(QPoint(mw->width() - width() - 24, mw->menuBar()->height() + 8));
				move(topRight);
				show();
				raise();
				activateWindow();
			}
			ResultsPopup* p = popup();
			if (p->isVisible() && p->owner == m_field)
			{
				p->showMoreResults();
				return;
			}
			m_field->selectAll();
			m_field->setFocus();
			textChanged();
		}

		void finished()
		{
			if (m_flying)
				hide();
		}

	protected:
		void resizeEvent(QResizeEvent* e) override
		{
			QWidget::resizeEvent(e);
			if (!m_flying && isVisible())
				g_preferredToolbarWidth = width();
		}

		bool eventFilter(QObject* o, QEvent* e) override
		{
			if (o != m_field)
				return false;
			if (e->type() == QEvent::KeyPress)
			{
				auto* key = static_cast<QKeyEvent*>(e);
				if (key->key() == Qt::Key_Escape)
				{
					popup()->hide();
					finished();
					focusEditor();
					return true;
				}
				if (key->key() == Qt::Key_Backspace && (key->modifiers() & Qt::ControlModifier))
				{
					removePreviousWord();
					return true;
				}
				ResultsPopup* p = popup();
				if (p->isVisible() && p->owner == m_field && p->key(key))
					return true;
				if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
					return true; // upstream suppresses them
			}
			else if (e->type() == QEvent::FocusOut)
			{
				// the popup takes no focus: a click elsewhere ends the search
				QTimer::singleShot(0, this, [this] {
					ResultsPopup* p = popup();
					if (m_field->hasFocus() || (p->isVisible() && p->underMouse()))
						return;
					if (QApplication::activePopupWidget())
						return; // the context menu of the results
					if (p->owner == m_field)
						p->hide();
					if (m_flying && !isActiveWindow())
						hide();
				});
			}
			return false;
		}

	private:
		void textChanged()
		{
			ResultsPopup* p = popup();
			if (m_field->text().isEmpty())
			{
				if (p->owner == m_field)
					p->hide();
				return;
			}
			if (!p->isVisible() || p->owner != m_field)
			{
				p->hide();
				p->finished = [this] { finished(); };
				p->open(m_field);
			}
			else
				p->textChanged();
		}

		// StringUtil.RemovePreviousWord
		void removePreviousWord()
		{
			QString s = m_field->text();
			int pos = m_field->cursorPosition();
			if (m_field->hasSelectedText())
			{
				const int start = m_field->selectionStart();
				s.remove(start, m_field->selectedText().size());
				m_field->setText(s);
				m_field->setCursorPosition(start);
				return;
			}
			int n = static_cast<int>(std::min<qsizetype>(pos, s.size())) - 1;
			while (n >= 0 && s[n].isSpace())
				--n;
			while (n >= 0 && !s[n].isSpace())
				--n;
			while (n >= 0 && s[n].isSpace())
				--n;
			const QString result = s.left(n + 1) + s.mid(pos);
			m_field->setText(result);
			m_field->setCursorPosition(n + 1);
		}

		bool m_flying;
		QLineEdit* m_field;
		QToolButton* m_options = nullptr;
		QAction* m_fix = nullptr;
		QAction* m_about = nullptr;
	};

	QPointer<SearchWidget> g_toolbarWidget;
	QPointer<QAction> g_toolbarAction;
	QPointer<SearchWidget> g_flyingWidget;

	QToolBar* mainToolBar() { return mainWindow()->findChild<QToolBar*>(QStringLiteral("mainToolBar")); }

	void createToolbarWidget()
	{
		QToolBar* bar = mainToolBar();
		if (!bar || g_toolbarWidget)
			return;
		g_toolbarWidget = new SearchWidget(false);
		g_toolbarAction = bar->addWidget(g_toolbarWidget);
	}

	bool toolbarVisible()
	{
		QToolBar* bar = mainToolBar();
		return g_toolbarWidget && bar && bar->isVisibleTo(mainWindow()) && g_toolbarWidget->isVisibleTo(mainWindow());
	}

	void updateStrings()
	{
		if (g_toolbarWidget)
			g_toolbarWidget->updateStrings();
		if (g_flyingWidget)
			g_flyingWidget->updateStrings();
		recalcRepeatLastCommandMenuItem();
	}

	// Main.MenuSearchFunction
	void menuSearch()
	{
		if (g_popup && g_popup->isVisible())
		{
			g_popup->showMoreResults();
			return;
		}
		if (toolbarVisible())
		{
			g_toolbarWidget->select();
			return;
		}
		if (!g_flyingWidget)
			g_flyingWidget = new SearchWidget(true);
		g_flyingWidget->select();
	}

	void clearRecentlyUsedList()
	{
		g_recentlyUsed.clear();
		recalcRepeatLastCommandMenuItem();
	}

	void repeatLastCommand()
	{
		const auto last = lastUsedMenuItem();
		if (!last)
		{
			QApplication::beep();
			return;
		}
		runCommand(last->commandId);
	}

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD f, ShortcutKey* key = nullptr) {
				nplx::setItemName(g_funcs[i], name);
				g_funcs[i]._pFunc = f;
				g_funcs[i]._pShKey = key;
			};
			set(MenuSearchCmd, "Menu Search...", menuSearch, &g_keyMenuSearch);
			set(ClearRecentlyUsedCmd, "Clear \u201CRecently Used\u201D List", clearRecentlyUsedList);
			set(RepeatLastCommandCmd, "Repeat previous command", repeatLastCommand);
			set(AboutCmd, "About", about);
		}
	} g_init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.hwndFrom != host().data()._nppHandle)
			return;
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadSettings();
				loadStrings();
				createToolbarWidget();
				updateStrings();
				break;
			case NPPN_NATIVELANGCHANGED:
				loadStrings();
				updateStrings();
				if (g_popup)
					g_popup->preferencesChanged();
				break;
			case NPPN_SHORTCUTREMAPPED:
				updateStrings();
				break;
			case NPPN_SHUTDOWN:
				if (g_popup && g_popup->isVisible())
					g_preferredResultsWindowSize = g_popup->size();
				saveSettings();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// test hook: the settings written now (as at shutdown)
NPLX_PLUGIN_EXPORT void nplxMenuSearchSave() { saveSettings(); }

NPLX_PLUGIN_ENTRY_POINTS("NppMenuSearch", g_funcs, CmdCount, notify, message)
