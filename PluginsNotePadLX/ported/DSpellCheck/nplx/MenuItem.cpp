// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// upstream/ui/MenuItem.h on QMenu (HMENU here is a QMenu*): an item's action reports its id (the allocated context
// menu ids, as upstream) to the context menu handler when chosen.
#include "ui/MenuItem.h"

#include "Glue.h"
#include "plugin/Constants.h"

#include <QAction>
#include <QMenu>

MenuItem::MenuItem(const wchar_t* text_arg, int id_arg, bool separator_arg)
{
	text = text_arg;
	id = static_cast<BYTE>(id_arg);
	separator = separator_arg;
}

void MenuItem::append_to_menu(HMENU menu_handle, int insert_pos) const
{
	auto* menu = static_cast<QMenu*>(menu_handle);
	if (!menu)
		return;
	const QList<QAction*> existing = menu->actions();
	QAction* before = (insert_pos >= 0 && insert_pos < existing.size()) ? existing[insert_pos] : nullptr;
	QAction* action = nullptr;
	if (separator)
	{
		action = new QAction(menu);
		action->setSeparator(true);
	}
	else if (!children.empty())
	{
		auto* sub = new QMenu(QString::fromStdWString(text), menu);
		for (auto& child : children)
			child.append_to_menu(sub);
		action = sub->menuAction();
	}
	else
	{
		action = new QAction(QString::fromStdWString(text).replace(QLatin1Char('&'), QStringLiteral("&&")), menu);
		action->setObjectName(QStringLiteral("DSpellCheckMenuItem"));
		const int cmd = get_context_menu_id_start() + id;
		QObject::connect(action, &QAction::triggered, menu, [cmd]() { nplx_dsc_context_menu_command(cmd); });
	}
	menu->insertAction(before, action);
}
