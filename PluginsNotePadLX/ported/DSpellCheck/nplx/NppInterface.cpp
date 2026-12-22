// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// upstream/npp/NppInterface.h on the NotePadLX plugin kit (upstream: SendMessage to the Notepad++ and Scintilla windows).
// NPLX: the Scintilla calls upstream posts (SCI_SETSEL, the indicator fills) are sent at once; the open files are
//   listed by buffer id (NPPM_GETNBOPENFILES, NPPM_GETBUFFERIDFROMPOS, NPPM_GETFULLPATHFROMBUFFERID); the view
//   windows are the Scintilla widgets (QAbstractScrollArea), their client area the viewport.
#include "npp/NppInterface.h"

#include "Notepad_plus_msgs.h"
#include "NplxPluginKit.h"
#include "PluginInterface.h"
#include "menuCmdID.h"
#include "plugin/Constants.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QWidget>

#include <cassert>

using nplx::host;

NppInterface::NppInterface(const NppData* nppData) : m_npp_data{*nppData} {}

LRESULT NppInterface::send_msg_to_npp(UINT msg, WPARAM w, LPARAM l) const { return host().npp(msg, w, l); }

LRESULT NppInterface::send_msg_to_scintilla(UINT msg, WPARAM w, LPARAM l) const
{
	assert(m_target_view != NppViewType::COUNT && "Outside view scope");
	return host().sciOn(get_view_hwnd(), msg, w, l);
}

void NppInterface::post_msg_to_scintilla(UINT msg, WPARAM w, LPARAM l) const { send_msg_to_scintilla(msg, w, l); }

std::wstring NppInterface::get_dir_msg(UINT msg) const
{
	std::vector<wchar_t> buf(MAX_PATH);
	send_msg_to_npp(msg, MAX_PATH, reinterpret_cast<LPARAM>(buf.data()));
	return {buf.data()};
}

std::wstring NppInterface::get_npp_directory() const { return get_dir_msg(NPPM_GETNPPDIRECTORY); }
bool NppInterface::is_allocate_cmdid_supported() const { return true; }

int NppInterface::allocate_cmdid(int requested_number)
{
	int id = 0;
	send_msg_to_npp(NPPM_ALLOCATECMDID, requested_number, reinterpret_cast<LPARAM>(&id));
	return id;
}

void NppInterface::set_menu_item_check(int cmd_id, bool checked) { send_msg_to_npp(NPPM_SETMENUITEMCHECK, cmd_id, static_cast<LPARAM>(checked)); }
HMENU NppInterface::get_menu_handle(int menu_type) const { return reinterpret_cast<HMENU>(send_msg_to_npp(NPPM_GETMENUHANDLE, menu_type)); }
int NppInterface::get_target_view() const { return static_cast<int>(m_target_view); }

int NppInterface::get_indicator_value_at(int indicator_id, TextPosition position) const
{
	return static_cast<int>(send_msg_to_scintilla(SCI_INDICATORVALUEAT, indicator_id, position));
}

HWND NppInterface::get_view_hwnd() const
{
	return m_target_view == NppViewType::secondary ? m_npp_data._scintillaSecondHandle : m_npp_data._scintillaMainHandle;
}

std::wstring NppInterface::get_editor_directory() const { return get_npp_directory(); }

int NppInterface::to_index(NppViewType target)
{
	switch (target)
	{
	case NppViewType::primary: return 0;
	case NppViewType::secondary: return 1;
	case NppViewType::COUNT: break;
	}
	assert(false);
	return 0;
}

int NppInterface::active_view() const
{
	int cur = 0;
	send_msg_to_npp(NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&cur));
	return cur;
}

std::optional<POINT> NppInterface::get_mouse_cursor_pos() const
{
	POINT p;
	if (GetCursorPos(&p) == FALSE)
		return std::nullopt;
	return p;
}

bool NppInterface::open_document(std::wstring filename) { return send_msg_to_npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(filename.data())) != 0; }

bool NppInterface::is_opened(const std::wstring& filename) const
{
	auto names = get_open_filenames();
	return std::find(names.begin(), names.end(), filename) != names.end();
}

EditorCodepage NppInterface::get_encoding() const
{
	return send_msg_to_scintilla(SCI_GETCODEPAGE) == SC_CP_UTF8 ? EditorCodepage::utf8 : EditorCodepage::ansi;
}

void NppInterface::activate_document(int index) { send_msg_to_npp(NPPM_ACTIVATEDOC, to_index(m_target_view), index); }

void NppInterface::activate_document(const std::wstring& filepath)
{
	auto names = get_open_filenames();
	auto it = std::find(names.begin(), names.end(), filepath);
	if (it != names.end())
		activate_document(static_cast<int>(it - names.begin()));
}

std::wstring NppInterface::active_document_path() const { return get_dir_msg(NPPM_GETFULLCURRENTPATH); }
void NppInterface::switch_to_file(const std::wstring& path) { send_msg_to_npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(path.data())); }
std::wstring NppInterface::active_file_directory() const { return get_dir_msg(NPPM_GETCURRENTDIRECTORY); }
void NppInterface::do_command(int id) { send_msg_to_npp(NPPM_MENUCOMMAND, 0, id); }

void NppInterface::add_bookmark(TextPosition line)
{
	const auto marker = static_cast<int>(send_msg_to_npp(NPPM_GETBOOKMARKID));
	send_msg_to_scintilla(SCI_MARKERADD, line, marker > 0 ? marker : 20);
}

int NppInterface::get_view_count() const { return 2; }
void NppInterface::set_target_view(int view_index) const { m_target_view = static_cast<NppViewType>(view_index); }
int NppInterface::get_text_height(int line) const { return static_cast<int>(send_msg_to_scintilla(SCI_TEXTHEIGHT, line)); }
int NppInterface::get_point_x_from_position(TextPosition position) const { return static_cast<int>(send_msg_to_scintilla(SCI_POINTXFROMPOSITION, 0, position)); }
int NppInterface::get_point_y_from_position(TextPosition position) const { return static_cast<int>(send_msg_to_scintilla(SCI_POINTYFROMPOSITION, 0, position)); }
bool NppInterface::is_line_visible(TextPosition line) const { return send_msg_to_scintilla(SCI_GETLINEVISIBLE, line) != 0; }

TextPosition NppInterface::find_next(TextPosition from_position, const char* needle)
{
	Sci_TextToFindFull ttf;
	ttf.chrg.cpMin = from_position;
	ttf.chrg.cpMax = get_active_document_length();
	ttf.lpstrText = needle;
	return send_msg_to_scintilla(SCI_FINDTEXTFULL, 0, reinterpret_cast<LPARAM>(&ttf));
}

void NppInterface::replace_text(TextPosition from, TextPosition to, std::string_view replacement)
{
	send_msg_to_scintilla(SCI_SETTARGETSTART, from);
	send_msg_to_scintilla(SCI_SETTARGETEND, to);
	send_msg_to_scintilla(SCI_REPLACETARGET, replacement.size(), reinterpret_cast<LPARAM>(replacement.data()));
}

void NppInterface::set_selection(TextPosition from, TextPosition to) { post_msg_to_scintilla(SCI_SETSEL, from, to); }
void NppInterface::replace_selection(const char* str) { send_msg_to_scintilla(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(str)); }
void NppInterface::set_indicator_style(int indicator_index, int style) { send_msg_to_scintilla(SCI_INDICSETSTYLE, indicator_index, style); }
void NppInterface::set_indicator_foreground(int indicator_index, int style) { send_msg_to_scintilla(SCI_INDICSETFORE, indicator_index, style); }
void NppInterface::set_current_indicator(int indicator_index) { post_msg_to_scintilla(SCI_SETINDICATORCURRENT, indicator_index); }
void NppInterface::indicator_fill_range(TextPosition from, TextPosition to) { post_msg_to_scintilla(SCI_INDICATORFILLRANGE, from, to - from); }
void NppInterface::indicator_clear_range(TextPosition from, TextPosition to) { post_msg_to_scintilla(SCI_INDICATORCLEARRANGE, from, to - from); }
TextPosition NppInterface::get_first_visible_line() const { return send_msg_to_scintilla(SCI_GETFIRSTVISIBLELINE); }
TextPosition NppInterface::get_lines_on_screen() const { return send_msg_to_scintilla(SCI_LINESONSCREEN); }
TextPosition NppInterface::get_document_line_from_visible(TextPosition visible_line) const { return send_msg_to_scintilla(SCI_DOCLINEFROMVISIBLE, visible_line); }
TextPosition NppInterface::get_document_line_count() const { return send_msg_to_scintilla(SCI_GETLINECOUNT); }

std::string NppInterface::get_active_document_text() const
{
	TARGET_VIEW_BLOCK(*this, static_cast<int>(m_target_view));
	const auto len = get_active_document_length() + 1;
	std::vector<char> buf(len);
	send_msg_to_scintilla(SCI_GETTEXT, len, reinterpret_cast<LPARAM>(buf.data()));
	return buf.data();
}

std::wstring NppInterface::get_full_current_path() const { return get_dir_msg(NPPM_GETFULLCURRENTPATH); }

RECT NppInterface::editor_rect() const
{
	RECT out;
	GetClientRect(get_view_hwnd(), &out);
	return out;
}

void NppInterface::delete_range(TextPosition start, TextPosition length) { send_msg_to_scintilla(SCI_DELETERANGE, start, length); }
void NppInterface::begin_undo_action() { send_msg_to_scintilla(SCI_BEGINUNDOACTION); }
void NppInterface::end_undo_action() { send_msg_to_scintilla(SCI_ENDUNDOACTION); }
void NppInterface::undo() { send_msg_to_scintilla(SCI_UNDO); }

std::optional<TextPosition> NppInterface::char_position_from_global_point(int x, int y) const
{
	auto* view = static_cast<QAbstractScrollArea*>(static_cast<QWidget*>(get_view_hwnd()));
	if (!view || !view->isVisible())
		return std::nullopt;
	QWidget* vp = view->viewport();
	const QPoint local = vp->mapFromGlobal(QPoint(x, y));
	if (!vp->rect().contains(local))
		return std::nullopt;
	const auto result = send_msg_to_scintilla(SCI_CHARPOSITIONFROMPOINTCLOSE, local.x(), local.y());
	if (result < 0)
		return std::nullopt;
	return result;
}

TextPosition NppInterface::char_position_from_point(const POINT& pnt) const { return send_msg_to_scintilla(SCI_CHARPOSITIONFROMPOINT, pnt.x, pnt.y); }
TextPosition NppInterface::get_selection_start() const { return send_msg_to_scintilla(SCI_GETSELECTIONSTART); }
TextPosition NppInterface::get_selection_end() const { return send_msg_to_scintilla(SCI_GETSELECTIONEND); }
TextPosition NppInterface::get_line_length(int line) const { return send_msg_to_scintilla(SCI_LINELENGTH, line); }

std::string NppInterface::get_line(TextPosition line_number) const
{
	const auto size = static_cast<size_t>(send_msg_to_scintilla(SCI_LINELENGTH, line_number)) + 1;
	std::vector<char> buf(size);
	send_msg_to_scintilla(SCI_GETLINE, line_number, reinterpret_cast<LPARAM>(buf.data()));
	return buf.data();
}

void NppInterface::move_active_document_to_other_view() { do_command(IDM_VIEW_GOTO_ANOTHER_VIEW); }

void NppInterface::add_toolbar_icon(int cmdId, const toolbarIconsWithDarkMode* icons)
{
	send_msg_to_npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(cmdId), reinterpret_cast<LPARAM>(icons));
}

std::string NppInterface::selected_text() const
{
	const auto size = static_cast<size_t>(send_msg_to_scintilla(SCI_GETSELTEXT)) + 1;
	if (size <= 1)
		return {};
	std::vector<char> buf(size);
	send_msg_to_scintilla(SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(buf.data()));
	return buf.data();
}

std::string NppInterface::get_current_line() const { return get_line(get_current_line_number()); }
TextPosition NppInterface::get_current_pos() const { return send_msg_to_scintilla(SCI_GETCURRENTPOS); }
int NppInterface::get_current_line_number() const { return line_from_position(get_current_pos()); }
int NppInterface::line_from_position(TextPosition position) const { return static_cast<int>(send_msg_to_scintilla(SCI_LINEFROMPOSITION, position)); }
std::wstring NppInterface::plugin_config_dir() const { return get_dir_msg(NPPM_GETPLUGINSCONFIGDIR); }
TextPosition NppInterface::get_line_start_position(TextPosition line) const { return send_msg_to_scintilla(SCI_POSITIONFROMLINE, line); }
TextPosition NppInterface::get_line_end_position(TextPosition line) const { return send_msg_to_scintilla(SCI_GETLINEENDPOSITION, line); }
HWND NppInterface::get_editor_hwnd() const { return m_npp_data._nppHandle; }

void NppInterface::notify(SCNotification* notify_code)
{
	switch (notify_code->nmhdr.code)
	{
	case NPPN_LANGCHANGED:
	case NPPN_BUFFERACTIVATED:
		for (auto& val : m_lexer_cache)
			val = std::nullopt;
		break;
	default: break;
	}
}

int NppInterface::get_lexer() const
{
	if (m_lexer_cache[m_target_view])
		return *m_lexer_cache[m_target_view];
	return *(m_lexer_cache[m_target_view] = static_cast<int>(send_msg_to_scintilla(SCI_GETLEXER)));
}

int NppInterface::get_style_at(TextPosition position) const { return static_cast<int>(send_msg_to_scintilla(SCI_GETSTYLEAT, position)); }
TextPosition NppInterface::get_active_document_length() const { return send_msg_to_scintilla(SCI_GETLENGTH); }

std::string NppInterface::get_text_range(TextPosition from, TextPosition to) const
{
	if (from > to)
		return {};
	std::vector<char> buf(static_cast<size_t>(to - from) + 1);
	Sci_TextRangeFull range;
	range.chrg.cpMin = from;
	range.chrg.cpMax = to;
	range.lpstrText = buf.data();
	send_msg_to_scintilla(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
	return buf.data();
}

void NppInterface::force_style_update(TextPosition from, TextPosition to) { send_msg_to_scintilla(SCI_COLOURISE, from, to); }

std::vector<std::wstring> NppInterface::get_open_filenames_helper(int enum_val, int /*msg*/) const
{
	std::vector<std::wstring> res;
	auto add_view = [&](int view) {
		const auto count = static_cast<int>(send_msg_to_npp(NPPM_GETNBOPENFILES, 0, view == 0 ? PRIMARY_VIEW : SECOND_VIEW));
		for (int i = 0; i < count; ++i)
		{
			const auto id = static_cast<UINT_PTR>(send_msg_to_npp(NPPM_GETBUFFERIDFROMPOS, i, view));
			if (id != 0)
				res.push_back(nplx::widen(host().pathOfBuffer(id)));
		}
	};
	if (enum_val == ALL_OPEN_FILES || enum_val == PRIMARY_VIEW)
		add_view(0);
	if (enum_val == ALL_OPEN_FILES || enum_val == SECOND_VIEW)
		add_view(1);
	return res;
}

std::vector<std::wstring> NppInterface::get_open_filenames_all_views() const { return get_open_filenames_helper(ALL_OPEN_FILES, 0); }

std::vector<std::wstring> NppInterface::get_open_filenames() const
{
	return get_open_filenames_helper(m_target_view == NppViewType::secondary ? SECOND_VIEW : PRIMARY_VIEW, 0);
}
