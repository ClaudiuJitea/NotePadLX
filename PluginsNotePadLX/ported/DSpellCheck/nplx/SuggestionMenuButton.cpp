// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// See SuggestionMenuButton.h.
#include "SuggestionMenuButton.h"

#include "npp/NppInterface.h"
#include "plugin/Settings.h"
#include "ui/ContextMenuHandler.h"
#include "ui/MenuItem.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QGraphicsOpacityEffect>
#include <QMenu>
#include <QToolButton>
#include <QWheelEvent>

namespace {
// the mouse wheel over the button hides it and scrolls the editor (upstream: WM_MOUSEWHEEL posted to the view)
class WheelForwarder : public QObject
{
public:
	WheelForwarder(QObject* parent, NppInterface& npp) : QObject(parent), m_npp(npp) {}
	bool eventFilter(QObject* obj, QEvent* ev) override
	{
		if (ev->type() != QEvent::Wheel)
			return false;
		static_cast<QWidget*>(obj)->hide();
		ACTIVE_VIEW_BLOCK(m_npp);
		auto* view = static_cast<QWidget*>(m_npp.get_view_hwnd());
		if (auto* area = qobject_cast<QAbstractScrollArea*>(view))
			view = area->viewport();
		auto* we = static_cast<QWheelEvent*>(ev);
		QWheelEvent copy(view->mapFromGlobal(we->globalPosition()), we->globalPosition(), we->pixelDelta(), we->angleDelta(), we->buttons(),
			we->modifiers(), we->phase(), we->inverted());
		QApplication::sendEvent(view, &copy);
		return true;
	}

private:
	NppInterface& m_npp;
};
} // namespace

SuggestionMenuButton::SuggestionMenuButton(QWidget* parent, NppInterface& npp, ContextMenuHandler& context_menu_handler, const Settings& settings)
	: m_npp(npp), m_settings(settings), m_context_menu_handler(context_menu_handler)
{
	m_button = new QToolButton(parent);
	m_button->setObjectName(QStringLiteral("DSpellCheckSuggestionButton"));
	m_button->setArrowType(Qt::DownArrow);
	m_button->setFocusPolicy(Qt::NoFocus);
	m_button->setToolTip(QStringLiteral("Suggestions"));
	m_button->hide();
	m_button->installEventFilter(new WheelForwarder(m_button, npp));
	QObject::connect(m_button, &QToolButton::clicked, m_button, [this]() { show_suggestion_menu(); });
}

SuggestionMenuButton::~SuggestionMenuButton() { delete m_button; }

HWND SuggestionMenuButton::getHSelf() const { return m_button; }

void SuggestionMenuButton::display(bool to_show, bool to_focus)
{
	if (!m_button)
		return;
	if (to_show)
	{
		m_button->show();
		m_button->raise();
		if (to_focus)
			m_button->setFocus();
	}
	else if (!m_state_menu)
		m_button->hide();
}

bool SuggestionMenuButton::is_pressed() const { return m_state_menu || (m_button && m_button->isDown()); }
bool SuggestionMenuButton::isVisible() const { return m_button && m_button->isVisible(); }

void SuggestionMenuButton::show_suggestion_menu()
{
	ACTIVE_VIEW_BLOCK(m_npp);
	QMenu menu(m_button);
	menu.setObjectName(QStringLiteral("DSpellCheckSuggestionMenu"));
	MenuItem::append_to_menu(&menu, m_context_menu_handler.select_word_and_get_suggestion_menu_items());
	if (menu.isEmpty())
		return;
	m_state_menu = true;
	// right-aligned under the button, as upstream's TPM_RIGHTALIGN
	const QPoint at = m_button->mapToGlobal(QPoint(m_button->width(), m_button->height()));
	menu.exec(QPoint(at.x() - menu.sizeHint().width(), at.y()));
	m_state_menu = false;
	m_button->hide();
	if (auto* view = static_cast<QWidget*>(m_npp.get_view_hwnd()))
		view->setFocus();
}

void SuggestionMenuButton::on_settings_changed()
{
	display(false);
	set_transparency();
}

void SuggestionMenuButton::set_transparency()
{
	auto* effect = qobject_cast<QGraphicsOpacityEffect*>(m_button->graphicsEffect());
	if (!effect)
	{
		effect = new QGraphicsOpacityEffect(m_button);
		m_button->setGraphicsEffect(effect);
	}
	effect->setOpacity(std::clamp(m_settings.data.suggestion_button_opacity, 5, 100) / 100.0);
}
