// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// The plugin glue: upstream/plugin/Plugin.cpp (the commands, the menu, the notifications, the recheck timers, the
// context menu and the messages from other plugins) on the NotePadLX plugin kit and Qt.
// NPLX: Linux equivalents of upstream's Windows mechanisms:
//   - window subclassing (WM_CONTEXTMENU, WM_INITMENUPOPUP) and the WH_MOUSE hook: an application event filter. The
//     suggestions are put at the top of the editor's context menu when it is polished (before it is laid out); the
//     suggestion button follows the mouse moves over the editor views.
//   - the "Change Current Language" item: a QMenu set on the plugin menu's action, refilled before it opens.
//   - the rc string table: rc_strings.inc, generated from DSpellCheck.rc (tools/rc_strings.py).
//   - WinApi::Timer: QTimer; the debug log: $TMPDIR/DSpellCheck_Debug_Log.txt.
//   - the About box: nplx::showAbout (the NotePadLX port and the credit to the original).
#include "plugin/Plugin.h"

#include "Glue.h"
#include "NplxPluginKit.h"
#include "SuggestionMenuButton.h"
#include "core/SpellChecker.h"
#include "core/SpellCheckerHelpers.h"
#include "npp/NppInterface.h"
#include "plugin/Constants.h"
#include "plugin/PluginMsg.h"
#include "plugin/Settings.h"
#include "spellers/HunspellInterface.h"
#include "spellers/LanguageInfo.h"
#include "spellers/SpellerContainer.h"
#include "spellers/SpellerInterface.h"
#include "ui/ContextMenuHandler.h"
#include "ui/MenuItem.h"

#include "common/TaskWrapper.h"
#include "common/winapi.h"

#include <QAbstractScrollArea>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <dlfcn.h>

#include <cstring>
#include <unordered_map>

using nplx::host;

FuncItem func_item[nb_func];

enum_array<Action, int> action_index = []() {
	enum_array<Action, int> val;
	val.fill(-1);
	return val;
}();

namespace {
std::wstring ini_file_path;
std::unique_ptr<NppInterface> npp;
std::unique_ptr<const Settings> settings;
std::unique_ptr<const SpellerContainer> speller_container;
std::unique_ptr<SpellChecker> spell_checker;
std::unique_ptr<ContextMenuHandler> context_menu_handler;
std::unique_ptr<SuggestionMenuButton> suggestions_button;
int context_menu_id_start = 0;
int langs_menu_id_start = 0;
QTimer* edit_recheck_timer = nullptr;
QTimer* scroll_recheck_timer = nullptr;
constexpr int scroll_recheck_timer_resolution = 100;
bool restyling_caused_recheck_was_done = false;
bool first_restyle = true;
std::vector<MenuItem> cur_menu_list;
bool menu_by_mouse = false;
QPointer<QMenu> languages_menu;
QObject* event_filter = nullptr;

const Settings& get_settings() { return *settings; }

QWidget* view_widget(int index)
{
	const NppData& d = host().data();
	return static_cast<QWidget*>(index == 0 ? d._scintillaMainHandle : d._scintillaSecondHandle);
}

QWidget* viewport_of(int index)
{
	auto* area = qobject_cast<QAbstractScrollArea*>(view_widget(index));
	return area ? area->viewport() : nullptr;
}

QString plugin_dir()
{
	Dl_info info{};
	if (!dladdr(reinterpret_cast<void*>(&plugin_dir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
}

bool check_if_any_language_available()
{
	if (!speller_container->active_speller().get_language_list().empty())
		return true;
	MessageBox(npp->get_editor_hwnd(), rc_str(IDC_WARNING_NO_DICTIONARIES_TEXT).c_str(), rc_str(IDC_WARNING_NO_DICTIONARIES_TITLE).c_str(),
		MB_OK | MB_ICONWARNING);
	return false;
}

bool ready() { return spell_checker != nullptr; }

// ---- commands

void switch_auto_check_text()
{
	if (!ready())
		return;
	auto mut = settings->modify(SettingsModificationStyle::ignore_file_errors);
	mut->data.auto_check_text = !settings->data.auto_check_text;
}

void find_next_mistake()
{
	if (ready() && check_if_any_language_available())
		spell_checker->find_next_mistake();
}

void find_prev_mistake()
{
	if (ready() && check_if_any_language_available())
		spell_checker->find_prev_mistake();
}

void quick_lang_change_context()
{
	if (!ready())
		return;
	nplx_dsc_update_language_menu();
	if (languages_menu)
		languages_menu->exec(QCursor::pos());
}

void start_settings()
{
	if (ready())
		nplx_dsc_settings_dialog(*settings, *speller_container, *npp);
}

void copy_misspellings_to_clipboard_cmd() { copy_misspellings_to_clipboard(); }

void erase_misspellings()
{
	if (ready() && check_if_any_language_available())
		spell_checker->erase_all_misspellings();
}

void reload_hunspell_dictionaries()
{
	if (!ready())
		return;
	speller_container->get_hunspell_speller().reset_spellers();
	settings->settings_changed();
}

void switch_debug_logging()
{
	if (!ready())
		return;
	auto mut = settings->modify(SettingsModificationStyle::ignore_file_errors);
	mut->data.write_debug_log = !mut->data.write_debug_log;
	if (mut->data.write_debug_log)
		WinApi::delete_file(get_debug_log_path().c_str());
}

void open_debug_log() { nplx::openUrl(nplx::narrow(get_debug_log_path())); }
void start_manual() { nplx::openUrl("https://github.com/Predelnik/DSpellCheck/wiki/Manual"); }

void start_about_dlg()
{
	nplx::showAbout(NPLX_PORT_INFO,
		"Spell checking for NotePadLX with Hunspell (bundled) or GNU Aspell (libaspell), the dictionaries of "
		"/usr/share/hunspell or of the plugin's Hunspell folder, and the dictionary download of the original.\n\n"
		"GNU General Public License v2 or later.",
		nplx_dsc_main_window());
}

void show_spell_check_menu_at_cursor()
{
	if (!ready())
		return;
	menu_by_mouse = false;
	context_menu_handler->update_word_under_cursor_data();
	if (context_menu_handler->is_word_under_cursor_correct())
		return;
	QMenu menu(nplx_dsc_main_window());
	menu.setObjectName(QStringLiteral("DSpellCheckCursorMenu"));
	MenuItem::append_to_menu(&menu, context_menu_handler->select_word_and_get_suggestion_menu_items());
	ACTIVE_VIEW_BLOCK(*npp);
	const auto start = npp->get_selection_start();
	POINT pnt{npp->get_point_x_from_position(start), npp->get_point_y_from_position(start)};
	ClientToScreen(npp->get_view_hwnd(), &pnt);
	menu.exec(QPoint(pnt.x - menu.sizeHint().width(), pnt.y)); // right-aligned, as upstream's TPM_RIGHTALIGN
}

void replace_with_1st_suggestion()
{
	if (ready() && check_if_any_language_available())
		SpellCheckerHelpers::replace_current_word_with_topmost_suggestion(*npp, *spell_checker, *speller_container);
}

void ignore_for_current_session()
{
	if (!ready())
		return;
	TextPosition pos, length;
	if (!spell_checker->is_word_under_cursor_correct(pos, length, true))
	{
		ACTIVE_VIEW_BLOCK(*npp);
		auto wstr = npp->get_mapped_wstring_range(pos, pos + length);
		auto mut = speller_container->modify();
		mut->ignore_word(std::move(wstr.str));
	}
}

void mark_lines_with_misspelling()
{
	if (ready() && check_if_any_language_available())
		spell_checker->mark_lines_with_misspelling();
}

int set_next_command(const wchar_t* cmd_name, PFUNCPLUGINCMD p_func)
{
	static int counter = 0;
	if (counter >= nb_func)
		return -1;
	if (p_func)
		nplx::setItemName(func_item[counter], nplx::narrow(cmd_name).c_str());
	func_item[counter]._pFunc = p_func;
	func_item[counter]._init2Check = false;
	func_item[counter]._pShKey = nullptr;
	return counter++;
}

// upstream's command_menu_init: the order is kept so that the configured shortcuts stay with their commands
struct CommandMenuInit
{
	CommandMenuInit()
	{
		action_index[Action::toggle_auto_spell_check] = set_next_command(rc_str(IDS_AUTO_SPELL_CHECK).c_str(), switch_auto_check_text);
		action_index[Action::find_next_error] = set_next_command(rc_str(IDS_FIND_NEXT_ERROR).c_str(), find_next_mistake);
		action_index[Action::find_prev_error] = set_next_command(rc_str(IDS_FIND_PREV_ERROR).c_str(), find_prev_mistake);
		action_index[Action::quick_language_change] = set_next_command(rc_str(IDS_CHANGE_CURRENT_LANG).c_str(), quick_lang_change_context);
		set_next_command(L"---", nullptr);
		action_index[Action::settings] = set_next_command(rc_str(IDS_SETTINGS).c_str(), start_settings);
		action_index[Action::copy_all_misspellings] = set_next_command(rc_str(IDS_COPY_ALL_MISSPELLED).c_str(), copy_misspellings_to_clipboard_cmd);
		action_index[Action::erase_all_misspellings] = set_next_command(rc_str(IDS_ERASE_ALL_MISSPELLED).c_str(), erase_misspellings);
		action_index[Action::reload_user_dictionaries] = set_next_command(rc_str(IDS_RELOAD_HUNSPELL).c_str(), reload_hunspell_dictionaries);
		action_index[Action::toggle_debug_logging] = set_next_command(rc_str(IDS_SWITCH_DEBUG_LOGGING).c_str(), switch_debug_logging);
		action_index[Action::open_debug_log] = set_next_command(rc_str(IDS_OPEN_DEBUG_LOG).c_str(), open_debug_log);
		action_index[Action::online_manual] = set_next_command(rc_str(IDS_ONLINE_MANUAL).c_str(), start_manual);
		action_index[Action::about] = set_next_command(rc_str(IDS_ABOUT).c_str(), start_about_dlg);
		action_index[Action::show_spell_check_menu_at_cursor] =
			set_next_command(rc_str(IDS_SHOW_SPELL_CHECK_MENU_AT_CURSOR).c_str(), show_spell_check_menu_at_cursor);
		action_index[Action::replace_with_1st_suggestion] = set_next_command(rc_str(IDS_REPLACE_WITH_1ST_SUGGESTION).c_str(), replace_with_1st_suggestion);
		action_index[Action::ignore_for_current_session] = set_next_command(rc_str(IDS_IGNORE_WORD_AT_CURSOR).c_str(), ignore_for_current_session);
		action_index[Action::mark_lines_with_misspelling] =
			set_next_command(rc_str(IDS_BOOKMARK_LINES_WITH_MISSPELLING).c_str(), mark_lines_with_misspelling);
	}
} command_menu_init;

// ---- the plugin menu

QAction* find_command_action(int cmd_id)
{
	auto* plugins = static_cast<QMenu*>(reinterpret_cast<void*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU)));
	if (!plugins)
		return nullptr;
	std::function<QAction*(QMenu*)> search = [&](QMenu* m) -> QAction* {
		for (QAction* a : m->actions())
		{
			if (a->menu())
			{
				if (QAction* found = search(a->menu()))
					return found;
			}
			else if (!a->isSeparator() && a->data().toInt() == cmd_id)
				return a;
		}
		return nullptr;
	};
	return search(plugins);
}

QMenu* this_plugin_menu()
{
	QAction* first = find_command_action(func_item[0]._cmdID);
	if (!first)
		return nullptr;
	for (QObject* o : first->associatedObjects())
		if (auto* m = qobject_cast<QMenu*>(o))
			return m;
	return nullptr;
}

// upstream's rearrange_menu: the less used commands go to "Additional Actions", before Settings
void rearrange_menu()
{
	QMenu* mine = this_plugin_menu();
	QAction* settings_action = find_command_action(func_item[action_index[Action::settings]]._cmdID);
	if (!mine || !settings_action)
		return;
	auto* sub = new QMenu(QString::fromStdWString(rc_str(IDS_ADDITIONAL_ACTIONS)), mine);
	sub->setObjectName(QStringLiteral("DSpellCheckAdditionalActions"));
	for (Action action : {Action::copy_all_misspellings, Action::erase_all_misspellings, Action::mark_lines_with_misspelling,
			 Action::replace_with_1st_suggestion, Action::ignore_for_current_session, Action::show_spell_check_menu_at_cursor,
			 Action::reload_user_dictionaries, Action::toggle_debug_logging, Action::open_debug_log})
	{
		if (QAction* a = find_command_action(func_item[action_index[action]]._cmdID))
		{
			mine->removeAction(a);
			sub->addAction(a);
		}
	}
	mine->insertMenu(settings_action, sub);
}

void on_settings_changed()
{
	if (!npp)
		return;
	npp->set_menu_item_check(func_item[action_index[Action::toggle_auto_spell_check]]._cmdID, settings->data.auto_check_text);
	npp->set_menu_item_check(func_item[action_index[Action::toggle_debug_logging]]._cmdID, settings->data.write_debug_log);
	if (suggestions_button)
		suggestions_button->on_settings_changed();
}

void language_chosen(const std::wstring& lang)
{
	auto mut = settings->modify(SettingsModificationStyle::ignore_file_errors);
	mut->get_active_language() = lang;
}

void fill_languages_menu(QMenu* menu)
{
	menu->clear();
	if (!ready())
		return;
	const auto cur_lang = settings->get_active_language();
	const auto langs = speller_container->get_available_languages();
	const bool hunspell = settings->data.active_speller_lib_id == SpellerId::hunspell;
	auto add = [menu](const std::wstring& text, std::function<void()> fn) {
		QAction* a = menu->addAction(QString::fromStdWString(text));
		QObject::connect(a, &QAction::triggered, menu, [fn]() { nplx::post(fn); });
		return a;
	};
	if (!langs.empty())
	{
		auto* group = new QActionGroup(menu);
		for (const auto& lang : langs)
		{
			const auto name = settings->data.language_name_style != LanguageNameStyle::original ? lang.alias_name : lang.orig_name;
			QAction* a = add(name, [orig = lang.orig_name]() { language_chosen(orig); });
			a->setCheckable(true);
			a->setChecked(cur_lang == lang.orig_name);
			group->addAction(a);
		}
		QAction* multi = add(rc_str(IDS_MULTIPLE_LANGUAGES), []() { language_chosen(multiple_language_alias); });
		multi->setCheckable(true);
		multi->setChecked(cur_lang == multiple_language_alias);
		group->addAction(multi);
		menu->addSeparator();
		add(rc_str(IDS_SET_MULTIPLE_LANG), []() { nplx_dsc_multiple_languages_dialog(*settings, *speller_container); });
		if (hunspell)
		{
			add(rc_str(IDS_DOWNLOAD_LANGS), []() { nplx_dsc_download_dictionaries_dialog(*settings, *speller_container); });
			add(rc_str(IDS_REMOVE_LANG), []() { nplx_dsc_remove_dictionaries_dialog(*settings, *speller_container); });
		}
	}
	else if (hunspell)
		add(rc_str(IDS_DOWNLOAD_LANG), []() { nplx_dsc_download_dictionaries_dialog(*settings, *speller_container); });
}

void init_languages_menu()
{
	QAction* action = find_command_action(func_item[action_index[Action::quick_language_change]]._cmdID);
	if (!action)
		return;
	if (!languages_menu)
	{
		languages_menu = new QMenu(action->text(), nplx_dsc_main_window());
		languages_menu->setObjectName(QStringLiteral("DSpellCheckLanguages"));
		QObject::connect(languages_menu.data(), &QMenu::aboutToShow, languages_menu.data(), []() { fill_languages_menu(languages_menu); });
	}
	action->setMenu(languages_menu);
	fill_languages_menu(languages_menu);
}

// ---- recheck

bool is_any_timer_active()
{
	return (edit_recheck_timer && edit_recheck_timer->isActive()) || (scroll_recheck_timer && scroll_recheck_timer->isActive());
}

void recheck_callback()
{
	if (!ready())
		return;
	ACTIVE_VIEW_BLOCK(npp_interface());
	spell_checker->recheck_visible();
	if (!first_restyle)
		restyling_caused_recheck_was_done = true;
	first_restyle = false;
}

void recheck_visible()
{
	print_to_log(L"recheck_visible ()", npp->get_editor_hwnd());
	ACTIVE_VIEW_BLOCK(npp_interface());
	spell_checker->recheck_visible();
}

void update_on_visible_area_changed()
{
	if (!is_any_timer_active() && scroll_recheck_timer)
		scroll_recheck_timer->start(scroll_recheck_timer_resolution);
}

// ---- the event filter: the editor's context menu, the suggestion button

int view_of_viewport(QObject* obj)
{
	for (int i = 0; i < 2; ++i)
		if (obj == viewport_of(i))
			return i;
	return -1;
}

class DscEventFilter : public QObject
{
public:
	using QObject::QObject;

	bool eventFilter(QObject* obj, QEvent* ev) override
	{
		if (!ready())
			return false;
		switch (ev->type())
		{
		case QEvent::MouseMove:
			if (view_of_viewport(obj) >= 0)
				context_menu_handler->init_suggestions_box(*suggestions_button);
			break;
		case QEvent::MouseButtonRelease:
			if (static_cast<QMouseEvent*>(ev)->button() == Qt::RightButton && view_of_viewport(obj) >= 0)
				arm(true);
			break;
		case QEvent::ContextMenu:
			if (view_of_viewport(obj) >= 0)
				arm(static_cast<QContextMenuEvent*>(ev)->reason() == QContextMenuEvent::Mouse);
			break;
		case QEvent::Polish:
		case QEvent::Show:
			if (m_armed && !cur_menu_list.empty())
				if (auto* menu = qobject_cast<QMenu*>(obj); menu && menu->isWindow() && menu != languages_menu)
				{
					m_armed = false;
					MenuItem::prepend_to_menu(menu, cur_menu_list);
					cur_menu_list.clear();
					if (ev->type() == QEvent::Show)
						menu->adjustSize();
				}
			break;
		case QEvent::Move:
		case QEvent::Resize:
			if (obj == nplx_dsc_main_window() && suggestions_button)
				suggestions_button->display(false);
			break;
		default: break;
		}
		return false;
	}

private:
	// the host opens its menu during this event: the suggestions are computed now and go into the next menu
	void arm(bool by_mouse)
	{
		menu_by_mouse = by_mouse;
		suggestions_button->display(false);
		cur_menu_list.clear();
		context_menu_handler->precalculate_menu();
		menu_by_mouse = false;
		m_armed = !cur_menu_list.empty();
		if (m_armed)
			nplx::post([this]() {
				m_armed = false;
				cur_menu_list.clear();
			});
	}

	bool m_armed = false;
};

// ---- start and end

void init_classes()
{
	npp = std::make_unique<NppInterface>(&host().data());
	context_menu_id_start = npp->allocate_cmdid(requested_menu_count);
	langs_menu_id_start = context_menu_id_start + 103;
	ini_file_path = npp->plugin_config_dir();
	if (!PathFileExists(ini_file_path.c_str()))
		check_for_directory_existence(ini_file_path);
	ini_file_path += L"/";
	ini_file_path += config_file_name;

	auto s = std::make_unique<Settings>(ini_file_path);
	s->settings_changed.connect(on_settings_changed);
	settings = std::move(s);
	speller_container = std::make_unique<SpellerContainer>(settings.get(), &host().data());
	spell_checker = std::make_unique<SpellChecker>(settings.get(), *npp, *speller_container);
	context_menu_handler = std::make_unique<ContextMenuHandler>(*settings, *speller_container, *npp, *spell_checker);
	suggestions_button = std::make_unique<SuggestionMenuButton>(nplx_dsc_main_window(), *npp, *context_menu_handler, *settings);
	{
		auto mut = settings->modify_without_saving();
		mut->load();
	}
}

void plugin_clean_up()
{
	nplx_dsc_close_dialogs();
	delete event_filter;
	event_filter = nullptr;
	delete edit_recheck_timer;
	delete scroll_recheck_timer;
	edit_recheck_timer = scroll_recheck_timer = nullptr;
	if (speller_container)
	{
		auto mut = speller_container->modify();
		mut->cleanup();
	}
	nplx_dsc_join_tasks();
	suggestions_button.reset();
	context_menu_handler.reset();
	spell_checker.reset();
	speller_container.reset();
	if (settings)
		WinApi::delete_file(get_debug_log_path().c_str());
	settings.reset();
	npp.reset();
}

void add_icons()
{
	static std::string light, dark;
	const QString dir = plugin_dir();
	light = (dir + QStringLiteral("/icons/Autocheck.svg")).toStdString();
	dark = (dir + QStringLiteral("/icons/Autocheck-dark.svg")).toStdString();
	toolbarIconsWithDarkMode icons{nullptr, light.c_str(), dark.c_str()};
	host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(func_item[action_index[Action::toggle_auto_spell_check]]._cmdID),
		reinterpret_cast<LPARAM>(&icons));
}

void be_notified(SCNotification* notify_code)
{
	if (npp)
		npp->notify(notify_code);
	switch (notify_code->nmhdr.code)
	{
	case NPPN_READY:
	{
		init_classes();
		print_to_log(L"NPPN_READY", npp->get_editor_hwnd());
		edit_recheck_timer = new QTimer();
		edit_recheck_timer->setSingleShot(true);
		QObject::connect(edit_recheck_timer, &QTimer::timeout, recheck_callback);
		scroll_recheck_timer = new QTimer();
		scroll_recheck_timer->setSingleShot(true);
		QObject::connect(scroll_recheck_timer, &QTimer::timeout, recheck_callback);
		host().npp(NPPM_ADDSCNMODIFIEDFLAGS, 0, SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT);
		spell_checker->recheck_visible_both_views();
		restyling_caused_recheck_was_done = false;
		suggestions_button->set_transparency();
		init_languages_menu();
		rearrange_menu();
		on_settings_changed();
		event_filter = new DscEventFilter();
		qApp->installEventFilter(event_filter);
		break;
	}
	case NPPN_SHUTDOWN:
		if (settings)
			print_to_log(L"NPPN_SHUTDOWN", npp->get_editor_hwnd());
		plugin_clean_up();
		break;
	case NPPN_BUFFERACTIVATED:
		if (!ready())
			return;
		print_to_log(L"NPPN_BUFFERACTIVATED", npp->get_editor_hwnd());
		recheck_visible();
		restyling_caused_recheck_was_done = false;
		break;
	case SCN_FOLDINGSTATECHANGED:
	case SCN_ZOOM:
		if (ready())
			update_on_visible_area_changed();
		break;
	case SCN_UPDATEUI:
		if (!ready())
			return;
		if ((notify_code->updated & SC_UPDATE_CONTENT) != 0 && (!is_any_timer_active() || first_restyle) && !restyling_caused_recheck_was_done)
		{
			ACTIVE_VIEW_BLOCK(npp_interface());
			spell_checker->recheck_visible();
			if (!first_restyle)
				restyling_caused_recheck_was_done = true;
			first_restyle = false;
		}
		else if ((notify_code->updated & (SC_UPDATE_V_SCROLL | SC_UPDATE_H_SCROLL)) != 0)
			update_on_visible_area_changed();
		if (!suggestions_button->is_pressed())
			suggestions_button->display(false);
		break;
	case SCN_MODIFIED:
		if (ready() && edit_recheck_timer && (notify_code->modificationType & (SC_MOD_DELETETEXT | SC_MOD_INSERTTEXT)) != 0)
			edit_recheck_timer->start(get_settings().data.recheck_delay);
		break;
	case NPPN_LANGCHANGED:
		if (!ready())
			return;
		print_to_log(L"NPPN_LANGCHANGED", npp->get_editor_hwnd());
		spell_checker->recheck_visible_on_active_view();
		break;
	case NPPN_TBMODIFICATION:
		add_icons();
		break;
	default: break;
	}
}

bool process_internal_msg(const CommunicationInfo& communication_info)
{
	if (!ready())
		return false;
	switch (communication_info.internalMsg)
	{
	case DSPELLCHECK_SETLANG_MSG:
		if (const auto info = reinterpret_cast<DSpellCheckSetLangMsgInfo*>(communication_info.info))
		{
			const auto lang_list = speller_container->active_speller().get_language_list();
			const auto exists = std::ranges::find(lang_list, info->lang_name, &LanguageInfo::orig_name) != lang_list.end();
			if (exists)
			{
				auto mut = settings->modify();
				mut->get_active_language() = info->lang_name;
			}
			if (info->was_success)
				*info->was_success = exists;
			return true;
		}
		break;
	case DSPELLCHECK_GETLANGUAGELIST_MSG:
		if (const auto info = reinterpret_cast<DSpellCheckGetLanguageListMsgInfo*>(communication_info.info))
			for (auto& lang : speller_container->active_speller().get_language_list())
				info->language_callback(info->payload, lang.orig_name.c_str());
		return true;
	case DSPELLCHECK_ENABLESPELLCHECK_MSG:
		if (const auto info = reinterpret_cast<DSpellCheckEnableSpellCheckMsgInfo*>(communication_info.info))
		{
			auto mut = settings->modify(SettingsModificationStyle::ignore_file_errors);
			mut->data.auto_check_text = info->enabled;
		}
		return true;
	default: break;
	}
	return false;
}

LRESULT message_proc(UINT message, WPARAM, LPARAM l_param)
{
	if (message == NPPM_MSGTOPLUGIN)
		if (const auto info = reinterpret_cast<const CommunicationInfo*>(l_param))
			return process_internal_msg(*info) ? TRUE : FALSE;
	return FALSE;
}

const std::unordered_map<UINT, std::wstring_view>& rc_table()
{
	static const std::unordered_map<UINT, std::wstring_view> table = {
#include "plugin/rc_strings.inc"
	};
	return table;
}
} // namespace

// ---- Plugin.h

void set_hmodule(HANDLE) {}
HANDLE get_h_module() { return nullptr; }

std::wstring_view rc_str_view(UINT string_id)
{
	const auto& t = rc_table();
	const auto it = t.find(string_id);
	return it == t.end() ? std::wstring_view{} : it->second;
}

std::wstring rc_str(UINT string_id) { return std::wstring{rc_str_view(string_id)}; }

LRESULT show_calculated_menu(std::vector<MenuItem>&& menu_list)
{
	cur_menu_list = std::move(menu_list);
	return TRUE;
}

HMENU get_this_plugin_menu() { return this_plugin_menu(); }
HMENU get_langs_sub_menu() { return languages_menu.data(); }
SelectMultipleLanguagesDialog* get_lang_list() { return nullptr; }
RemoveDictionariesDialog* get_remove_dics() { return nullptr; }
AspellOptionsDialog* get_aspell_options_dlg() { return nullptr; }
ConnectionSettingsDialog* get_select_proxy() { return nullptr; }
ProgressDialog* get_progress_dlg() { return nullptr; }
FuncItem* get_func_item() { return func_item; }
std::wstring get_default_hunspell_path() { return ini_file_path.substr(0, ini_file_path.find_last_of(L"\\/")) + L"/Hunspell"; }
int get_context_menu_id_start() { return context_menu_id_start; }
int get_langs_menu_id_start() { return langs_menu_id_start; }
bool get_use_allocated_ids() { return true; }
DWORD get_custom_gui_message_id(CustomGuiMessage) { return 0; }

std::wstring get_debug_log_path()
{
	std::vector<wchar_t> buf(MAX_PATH);
	GetTempPath(static_cast<DWORD>(buf.size()), buf.data());
	return std::wstring(buf.data()) + L"DSpellCheck_Debug_Log.txt";
}

NppInterface& npp_interface() { return *npp; }

void copy_misspellings_to_clipboard()
{
	if (!ready() || !check_if_any_language_available())
		return;
	QGuiApplication::clipboard()->setText(QString::fromStdWString(spell_checker->get_all_misspellings_as_string()));
}

void delete_log()
{
	if (settings && settings->data.write_debug_log)
		WinApi::delete_file(get_debug_log_path().c_str());
}

void print_to_log(std::wstring_view line, HWND)
{
	if (!settings || !settings->data.write_debug_log)
		return;
	if (FILE* fp = _wfopen(get_debug_log_path().c_str(), L"a"))
	{
		const std::string s = nplx::narrow(std::wstring(line));
		std::fprintf(fp, "%s\n", s.c_str());
		std::fclose(fp);
	}
}

// ---- Glue.h

void nplx_dsc_context_menu_command(int id)
{
	if (ready())
		context_menu_handler->process_menu_result(static_cast<WPARAM>(id));
}

void nplx_dsc_update_language_menu()
{
	if (languages_menu && !languages_menu->isVisible())
		fill_languages_menu(languages_menu);
}

bool nplx_dsc_menu_by_mouse() { return menu_by_mouse; }

QWidget* nplx_dsc_main_window() { return static_cast<QWidget*>(host().data()._nppHandle); }

NPLX_PLUGIN_ENTRY_POINTS("DSpellCheck", func_item, nb_func, be_notified, message_proc)
