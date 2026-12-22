// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// The suggestion button (upstream/ui/SuggestionMenuButton: a layered popup dialog painting arrow bitmaps), here a
// QToolButton with a down arrow over the editor, child of the main window, its opacity from the settings.
// NPLX: the button is a child widget of the main window, so it can't leave the window; upstream's is a popup.
#pragma once

#include "dsc_win32.h"

class NppInterface;
class Settings;
class ContextMenuHandler;
class QToolButton;
class QWidget;

class SuggestionMenuButton {
public:
  SuggestionMenuButton(QWidget *parent, NppInterface &npp, ContextMenuHandler &context_menu_handler, const Settings &settings);
  ~SuggestionMenuButton();
  HWND getHSelf() const;
  void display(bool to_show = true, bool to_focus = true);
  bool is_pressed() const;
  bool isVisible() const;
  void show_suggestion_menu();
  void on_settings_changed();
  void set_transparency();

private:
  QToolButton *m_button = nullptr;
  bool m_state_menu = false;
  NppInterface &m_npp;
  const Settings &m_settings;
  ContextMenuHandler &m_context_menu_handler;
};
