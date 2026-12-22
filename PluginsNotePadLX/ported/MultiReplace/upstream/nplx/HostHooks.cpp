// This file is part of the NotePadLX port of MultiReplace (GPL-3.0-or-later).
// NPLX: what upstream does by subclassing the window of Notepad++: save a copy without the padding of Flow Tabs, follow
// the Show Symbol options, gray the commands of the plugin menu, and put the commands for a replacement mark in the
// context menu of the editor.
#include "MultiReplacePanel.h"
#include "PluginDefinition.h"
#include "ResultDock.h"
#include "menuCmdID.h"

#include <QAbstractScrollArea>
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QTimer>

extern NppData g_nppData;

class NplxHostHooks : public QObject
{
public:
    explicit NplxHostHooks(QObject* parent) : QObject(parent)
    {
        auto* bar = reinterpret_cast<QWidget*>(::SendMessage(g_nppData._nppHandle, NPPM_GETMENUHANDLE, NPPMAINMENU, 0));
        if (bar) visit(bar->actions(), 0);
        if (auto* menu = reinterpret_cast<QWidget*>(::SendMessage(g_nppData._nppHandle, NPPM_GETMENUHANDLE, NPPPLUGINMENU, 0)))
            watchMenus(qobject_cast<QMenu*>(menu), 0);
        qApp->installEventFilter(this);
    }

    bool eventFilter(QObject* o, QEvent* e) override
    {
        MultiReplace* panel = MultiReplace::hooked();
        if (!panel) return false;
        const bool release = e->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(e)->button() == Qt::RightButton;
        if (e->type() == QEvent::ContextMenu || release) {   // NotePadLX opens the menu on one or the other
            HWND view = nullptr;
            for (HWND h : { g_nppData._scintillaMainHandle, g_nppData._scintillaSecondHandle })
                if (const auto* area = qobject_cast<QAbstractScrollArea*>(static_cast<QWidget*>(h)); area && area->viewport() == o) view = h;
            if (view) {
                QPoint at(-1, -1);
                if (release) at = static_cast<QMouseEvent*>(e)->globalPosition().toPoint();
                else if (static_cast<QContextMenuEvent*>(e)->reason() == QContextMenuEvent::Mouse) at = static_cast<QContextMenuEvent*>(e)->globalPos();
                panel->prepareReplaceMarksMenu(view, MAKELPARAM(static_cast<WORD>(at.x()), static_cast<WORD>(at.y())));
                if (panel->_replaceMarksMenu.pending)   // for the menu of this click only
                    QTimer::singleShot(0, this, [] { if (MultiReplace* p = MultiReplace::hooked()) p->_replaceMarksMenu.pending = false; });
            }
        }
        else if ((e->type() == QEvent::Polish || e->type() == QEvent::Show) && panel->_replaceMarksMenu.pending) {
            auto* menu = qobject_cast<QMenu*>(o);
            if (menu && menu->isWindow()) {
                panel->fillReplaceMarksMenu(static_cast<QWidget*>(menu));
                // only the four commands: the id in data() tells ours from those of NotePadLX
                for (QAction* a : menu->actions().first(qMin<qsizetype>(menu->actions().size(), 4))) {
                    const UINT id = a->data().toUInt();
                    a->setData(QVariant());
                    connect(a, &QAction::triggered, a, [id] { if (MultiReplace* p = MultiReplace::hooked()) p->runReplaceMarksMenu(id); }, Qt::QueuedConnection);
                    connect(menu, &QMenu::aboutToHide, a, &QObject::deleteLater);
                }
                if (menu->actions().size() > 4 && menu->actions().at(4)->isSeparator())
                    connect(menu, &QMenu::aboutToHide, menu->actions().at(4), &QObject::deleteLater);
                if (e->type() == QEvent::Show) menu->adjustSize();
            }
        }
        return false;
    }

private:
    void visit(const QList<QAction*>& all, int depth)
    {
        for (QAction* a : all) {
            if (a->menu()) {
                if (depth < 5) visit(a->menu()->actions(), depth + 1);
                continue;
            }
            const int id = a->data().toInt();
            if (id == IDM_FILE_SAVECOPYAS && !a->property("MultiReplaceSaveCopy").isValid()) {
                // runs through here from now on, also after the panel is gone
                a->setProperty("MultiReplaceSaveCopy", true);
                disconnect(a, &QAction::triggered, nullptr, nullptr);
                connect(a, &QAction::triggered, a, [] {
                    const auto save = [] { return ::SendMessage(g_nppData._nppHandle, NPPM_MENUCOMMAND, 0, IDM_FILE_SAVECOPYAS); };
                    if (MultiReplace* p = MultiReplace::hooked()) p->saveCopyWithoutPadding(save);
                    else save();
                });
            }
            if (id == IDM_VIEW_NPC || id == IDM_VIEW_NPC_CCUNIEOL || id == IDM_VIEW_ALL_CHARACTERS)
                connect(a, &QAction::triggered, this, [] { ResultDock::instance().applyEditorDisplay(); }, Qt::QueuedConnection);
        }
    }
    void watchMenus(QMenu* menu, int depth)
    {
        if (!menu) return;
        connect(menu, &QMenu::aboutToShow, this, [menu] { syncMarkReplacementsMenu(static_cast<QWidget*>(menu)); });
        // a disabled action would not take its shortcut either: they are gray only while the menu shows
        connect(menu, &QMenu::aboutToHide, this, [menu] { syncMarkReplacementsMenu(static_cast<QWidget*>(menu), true); });
        if (depth < 2)
            for (QAction* a : menu->actions()) watchMenus(a->menu(), depth + 1);
    }
};

void nplxHookHost(bool on)
{
    static QPointer<NplxHostHooks> hooks;
    if (on && !hooks) hooks = new NplxHostHooks(qApp);
    else if (!on) delete hooks.data();
}
