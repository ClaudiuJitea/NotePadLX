// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// The NotePadLX side of the plugin (Plugin.cpp, Dialogs.cpp): what the Qt pieces share.
#pragma once

#include <string>

class Settings;
class SpellerContainer;
class NppInterface;
class QWidget;

// a context-menu or suggestion-menu item was chosen (upstream: WM_COMMAND with the item's id)
void nplx_dsc_context_menu_command(int id);
// the language list changed (upstream: do_plugin_menu_inclusion rebuilt the "Change Current Language" submenu)
void nplx_dsc_update_language_menu();
// the menu being opened was asked for with the mouse (its word is the one under the mouse)
bool nplx_dsc_menu_by_mouse();
QWidget* nplx_dsc_main_window();

// dialogs (Dialogs.cpp), modal on the main window
void nplx_dsc_settings_dialog(const Settings& settings, const SpellerContainer& speller_container, NppInterface& npp);
void nplx_dsc_multiple_languages_dialog(const Settings& settings, const SpellerContainer& speller_container);
void nplx_dsc_remove_dictionaries_dialog(const Settings& settings, const SpellerContainer& speller_container);
void nplx_dsc_download_dictionaries_dialog(const Settings& settings, const SpellerContainer& speller_container);
void nplx_dsc_connection_settings_dialog(const Settings& settings, QWidget* parent);
void nplx_dsc_aspell_options_dialog(const Settings& settings, const SpellerContainer& speller_container, QWidget* parent);
void nplx_dsc_close_dialogs();
