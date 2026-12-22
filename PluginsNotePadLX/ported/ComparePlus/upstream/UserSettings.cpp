/*
 * This file is part of ComparePlus plugin for Notepad++
 * Copyright (C)2017-2025 Pavel Nedev (pg.nedev@gmail.com)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "Compare.h"
#include "UserSettings.h"
#include "Strings.h"

#include "NplxPluginKit.h"

#include <cwchar>
#include <cstdlib>


namespace
{
// NPLX: <plugins config dir>/ComparePlus.ini through the kit (upstream: Get/WritePrivateProfileString)
int readInt(const nplx::Settings& ini, const wchar_t* section, const wchar_t* key, int def)
{
	return ini.getInt(nplx::narrow(section), nplx::narrow(key), def);
}

void writeStr(nplx::Settings& ini, const wchar_t* section, const wchar_t* key, const wchar_t* value)
{
	ini.set(nplx::narrow(section), nplx::narrow(key), nplx::narrow(value));
}
} // anonymous namespace

const wchar_t UserSettings::cRegexEntriesDelimiter[]		= L";\\;";

const wchar_t UserSettings::mainSection[]					= L"main_settings";

const wchar_t UserSettings::firstIsNewSetting[]				= L"set_first_as_new";
const wchar_t UserSettings::newFileViewSetting[]			= L"new_in_sub_view";
const wchar_t UserSettings::compareToPrevSetting[]			= L"default_compare_to_prev";

const wchar_t UserSettings::encodingsCheckSetting[]			= L"check_encodings";
const wchar_t UserSettings::manualSyncCheckSetting[]		= L"check_manual_sync";
const wchar_t UserSettings::promptCloseOnMatchSetting[]		= L"prompt_to_close_on_match";
const wchar_t UserSettings::hideMarginSetting[]				= L"hide_margin";
const wchar_t UserSettings::markIgnoredLinesSetting[]		= L"never_colorize_ignored_lines";
const wchar_t UserSettings::followingCaretSetting[]			= L"following_caret";
const wchar_t UserSettings::wrapAroundSetting[]				= L"wrap_around";
const wchar_t UserSettings::noBlinkingSetting[]				= L"no_line_blinking";
const wchar_t UserSettings::gotoFirstDiffSetting[]			= L"go_to_first_on_recompare";

const wchar_t UserSettings::detectMovesSetting[]			= L"detect_moves";
const wchar_t UserSettings::detectSubBlockDiffsSetting[]	= L"detect_sub_block_diffs";
const wchar_t UserSettings::detectSubLineMovesSetting[]		= L"detect_sub_line_moves";
const wchar_t UserSettings::detectCharDiffsSetting[]		= L"detect_character_diffs";
const wchar_t UserSettings::ignoreEmptyLinesSetting[]		= L"ignore_empty_lines";
const wchar_t UserSettings::ignoreFoldedLinesSetting[]		= L"ignore_folded_lines";
const wchar_t UserSettings::ignoreHiddenLinesSetting[]		= L"ignore_hidden_lines";
const wchar_t UserSettings::ignoreChangedSpacesSetting[]	= L"ignore_changed_spaces";
const wchar_t UserSettings::ignoreAllSpacesSetting[]		= L"ignore_all_spaces";
const wchar_t UserSettings::ignoreEOLSetting[]				= L"ignore_eol";
const wchar_t UserSettings::ignoreCaseSetting[]				= L"ignore_case";
const wchar_t UserSettings::ignoreRegexSetting[]			= L"ignore_regex";
const wchar_t UserSettings::invertRegexSetting[]			= L"invert_regex";
const wchar_t UserSettings::inclRegexNomatchLinesSetting[]	= L"incl_regex_nomatch_lines";
const wchar_t UserSettings::highlightRegexIgnoresSetting[]	= L"highlight_regex_ignores";
const wchar_t UserSettings::ignoreRegexStrSetting[]			= L"ignore_regex_strings";
const wchar_t UserSettings::hideMatchesSetting[]			= L"hide_matches";
const wchar_t UserSettings::hideNewLinesSetting[]			= L"hide_added_removed_lines";
const wchar_t UserSettings::hideChangedLinesSetting[]		= L"hide_changed_lines";
const wchar_t UserSettings::hideMovedLinesSetting[]			= L"hide_moved_lines";
const wchar_t UserSettings::showOnlySelSetting[]			= L"show_only_selections";
const wchar_t UserSettings::navBarSetting[]					= L"navigation_bar";

const wchar_t UserSettings::bookmarksAsSyncSetting[]		= L"bookmarks_as_sync";
const wchar_t UserSettings::reCompareOnChangeSetting[]		= L"recompare_on_change";

const wchar_t UserSettings::statusInfoSetting[]				= L"status_info";

const wchar_t UserSettings::colorsSection[]					= L"color_settings";

const wchar_t UserSettings::addedColorSetting[]				= L"added";
const wchar_t UserSettings::removedColorSetting[]			= L"removed";
const wchar_t UserSettings::movedColorSetting[]				= L"moved";
const wchar_t UserSettings::changedColorSetting[]			= L"changed";
const wchar_t UserSettings::addedPartColorSetting[]			= L"added_part";
const wchar_t UserSettings::removedPartColorSetting[]		= L"removed_part";
const wchar_t UserSettings::movedPartColorSetting[]			= L"moved_part";
const wchar_t UserSettings::partTranspSetting[]				= L"part_transparency";
const wchar_t UserSettings::caretLineTranspSetting[]		= L"caret_line_transparency";

const wchar_t UserSettings::addedColorDarkSetting[]			= L"added_dark";
const wchar_t UserSettings::removedColorDarkSetting[]		= L"removed_dark";
const wchar_t UserSettings::movedColorDarkSetting[]			= L"moved_dark";
const wchar_t UserSettings::changedColorDarkSetting[]		= L"changed_dark";
const wchar_t UserSettings::addedPartColorDarkSetting[]		= L"added_part_dark";
const wchar_t UserSettings::removedPartColorDarkSetting[]	= L"removed_part_dark";
const wchar_t UserSettings::movedPartColorDarkSetting[]		= L"moved_part_dark";
const wchar_t UserSettings::highlightTranspDarkSetting[]	= L"part_transparency_dark";
const wchar_t UserSettings::caretLineTranspDarkSetting[]	= L"caret_line_transparency_dark";

const wchar_t UserSettings::changedResemblSetting[]			= L"changed_resemblance";

const wchar_t UserSettings::toolbarSection[]				= L"toolbar_settings";

const wchar_t UserSettings::enableToolbarSetting[]			= L"enable_toolbar";
const wchar_t UserSettings::setAsFirstTBSetting[]			= L"set_as_first_tb";
const wchar_t UserSettings::compareTBSetting[]				= L"compare_tb";
const wchar_t UserSettings::compareSelTBSetting[]			= L"compare_selection_tb";
const wchar_t UserSettings::clearCompareTBSetting[]			= L"clear_compare_tb";
const wchar_t UserSettings::navigationTBSetting[]			= L"navigation_tb";
const wchar_t UserSettings::compareOptsTBSetting[]			= L"compare_options_tb";
const wchar_t UserSettings::diffsFilterTBSetting[]			= L"diffs_filter_tb";
const wchar_t UserSettings::navBarTBSetting[]				= L"nav_bar_tb";


constexpr int UserSettings::MaxRegexStrSize()
{
	return ((cMaxRegexLen * cMaxRegexHistory) +
			((_countof(cRegexEntriesDelimiter) - 1) * (cMaxRegexHistory - 1)) + 1);
}


void UserSettings::load()
{
	dirty = false;

	nplx::Settings ini("ComparePlus");
	ini.load();

	FirstFileIsNew			= readInt(ini, mainSection, firstIsNewSetting, DEFAULT_FIRST_IS_NEW) != 0;
	NewFileViewId			= readInt(ini, mainSection, newFileViewSetting, DEFAULT_NEW_IN_SUB_VIEW) == 0 ? MAIN_VIEW : SUB_VIEW;
	CompareToPrev			= readInt(ini, mainSection, compareToPrevSetting, DEFAULT_COMPARE_TO_PREV) != 0;
	EncodingsCheck			= readInt(ini, mainSection, encodingsCheckSetting, DEFAULT_ENCODINGS_CHECK) != 0;
	ManualSyncCheck			= readInt(ini, mainSection, manualSyncCheckSetting, DEFAULT_MANUAL_SYNC_CHECK) != 0;
	PromptToCloseOnMatch	= readInt(ini, mainSection, promptCloseOnMatchSetting, DEFAULT_PROMPT_CLOSE_ON_MATCH) != 0;
	HideMargin				= readInt(ini, mainSection, hideMarginSetting, DEFAULT_HIDE_MARGIN) != 0;
	NeverMarkIgnored		= readInt(ini, mainSection, markIgnoredLinesSetting, DEFAULT_NEVER_MARK_IGNORED) != 0;
	FollowingCaret			= readInt(ini, mainSection, followingCaretSetting, DEFAULT_FOLLOWING_CARET) != 0;
	WrapAround				= readInt(ini, mainSection, wrapAroundSetting, DEFAULT_WRAP_AROUND) != 0;
	NoBlinking				= readInt(ini, mainSection, noBlinkingSetting, DEFAULT_NO_BLINKING) != 0;
	GotoFirstDiff			= readInt(ini, mainSection, gotoFirstDiffSetting, DEFAULT_GOTO_FIRST_DIFF) != 0;

	DetectMoves				= readInt(ini, mainSection, detectMovesSetting, 1) != 0;
	DetectSubBlockDiffs		= readInt(ini, mainSection, detectSubBlockDiffsSetting, 1) != 0;
	DetectSubLineMoves		= readInt(ini, mainSection, detectSubLineMovesSetting, 1) != 0;
	DetectCharDiffs			= readInt(ini, mainSection, detectCharDiffsSetting, 0) != 0;
	IgnoreEmptyLines		= readInt(ini, mainSection, ignoreEmptyLinesSetting, 0) != 0;
	IgnoreFoldedLines		= readInt(ini, mainSection, ignoreFoldedLinesSetting, 0) != 0;
	IgnoreHiddenLines		= readInt(ini, mainSection, ignoreHiddenLinesSetting, 0) != 0;
	IgnoreChangedSpaces		= readInt(ini, mainSection, ignoreChangedSpacesSetting, 0) != 0;
	IgnoreAllSpaces			= readInt(ini, mainSection, ignoreAllSpacesSetting, 0) != 0;
	IgnoreEOL				= readInt(ini, mainSection, ignoreEOLSetting, 0) != 0;
	IgnoreCase				= readInt(ini, mainSection, ignoreCaseSetting, 0) != 0;
	IgnoreRegex				= readInt(ini, mainSection, ignoreRegexSetting, 0) != 0;
	InvertRegex				= readInt(ini, mainSection, invertRegexSetting, 0) != 0;
	InclRegexNomatchLines	= readInt(ini, mainSection, inclRegexNomatchLinesSetting, 0) != 0;
	HighlightRegexIgnores	= readInt(ini, mainSection, highlightRegexIgnoresSetting, 0) != 0;

	std::wstring regexBuf = nplx::widen(ini.get(nplx::narrow(mainSection), nplx::narrow(ignoreRegexStrSetting)));
	if (regexBuf.size() > static_cast<size_t>(MaxRegexStrSize()))
		regexBuf.resize(MaxRegexStrSize());
	int maxRegexBufSize = static_cast<int>(regexBuf.size());

	for (size_t i = 0, pos1 = 0, pos2 = regexBuf.find(cRegexEntriesDelimiter);
		pos1 < (size_t)maxRegexBufSize && i < cMaxRegexHistory;
		++i, pos2 = regexBuf.find(cRegexEntriesDelimiter, pos1))
	{
		if (pos2 == std::wstring::npos)
			pos2 = (size_t)maxRegexBufSize;

		if (pos2 - pos1 > cMaxRegexLen)
		{
			--i;
			dirty = true;
		}
		else
		{
			IgnoreRegexStr[i] = std::move(regexBuf.substr(pos1, pos2 - pos1));
		}

		pos1 = pos2 + _countof(cRegexEntriesDelimiter) - 1;
	}

	HideMatches			= readInt(ini, mainSection, hideMatchesSetting, 0) != 0;
	HideNewLines		= readInt(ini, mainSection, hideNewLinesSetting, 0) != 0;
	HideChangedLines	= readInt(ini, mainSection, hideChangedLinesSetting, 0) != 0;
	HideMovedLines		= readInt(ini, mainSection, hideMovedLinesSetting, 0) != 0;
	ShowOnlySelections	= readInt(ini, mainSection, showOnlySelSetting, 1) != 0;

	ShowNavBar			= readInt(ini, mainSection, navBarSetting, 1) != 0;
	BookmarksAsSync		= readInt(ini, mainSection, bookmarksAsSyncSetting, 0) != 0;
	RecompareOnChange	= readInt(ini, mainSection, reCompareOnChangeSetting, 1) != 0;

	StatusInfo = static_cast<StatusType>(readInt(ini, mainSection, statusInfoSetting, DEFAULT_STATUS_INFO));

	if (StatusInfo >= STATUS_TYPE_END)
		StatusInfo = static_cast<StatusType>(DEFAULT_STATUS_INFO);

	colorsLight.added						= readInt(ini, colorsSection, addedColorSetting, DEFAULT_ADDED_COLOR);
	colorsLight.removed						= readInt(ini, colorsSection, removedColorSetting, DEFAULT_REMOVED_COLOR);
	colorsLight.moved						= readInt(ini, colorsSection, movedColorSetting, DEFAULT_MOVED_COLOR);
	colorsLight.changed						= readInt(ini, colorsSection, changedColorSetting, DEFAULT_CHANGED_COLOR);
	colorsLight.added_part					= readInt(ini, colorsSection, addedPartColorSetting, DEFAULT_PART_COLOR);
	colorsLight.removed_part				= readInt(ini, colorsSection, removedPartColorSetting, DEFAULT_PART_COLOR);
	colorsLight.moved_part					= readInt(ini, colorsSection, movedPartColorSetting, DEFAULT_MOVED_PART_COLOR);
	colorsLight.part_transparency			= readInt(ini, colorsSection, partTranspSetting, DEFAULT_PART_TRANSP);
	colorsLight.caret_line_transparency		= readInt(ini, colorsSection, caretLineTranspSetting, DEFAULT_CARET_LINE_TRANSP);

	colorsDark.added						= readInt(ini, colorsSection, addedColorDarkSetting, DEFAULT_ADDED_COLOR_DARK);
	colorsDark.removed						= readInt(ini, colorsSection, removedColorDarkSetting, DEFAULT_REMOVED_COLOR_DARK);
	colorsDark.moved						= readInt(ini, colorsSection, movedColorDarkSetting, DEFAULT_MOVED_COLOR_DARK);
	colorsDark.changed						= readInt(ini, colorsSection, changedColorDarkSetting, DEFAULT_CHANGED_COLOR_DARK);
	colorsDark.added_part					= readInt(ini, colorsSection, addedPartColorDarkSetting, DEFAULT_PART_COLOR_DARK);
	colorsDark.removed_part					= readInt(ini, colorsSection, removedPartColorDarkSetting, DEFAULT_PART_COLOR_DARK);
	colorsDark.moved_part					= readInt(ini, colorsSection, movedPartColorDarkSetting, DEFAULT_MOVED_PART_COLOR_DARK);
	colorsDark.part_transparency			= readInt(ini, colorsSection, highlightTranspDarkSetting, DEFAULT_PART_TRANSP_DARK);
	colorsDark.caret_line_transparency		= readInt(ini, colorsSection, caretLineTranspDarkSetting, DEFAULT_CARET_LINE_TRANSP_DARK);

	ChangedResemblPercent	= readInt(ini, colorsSection, changedResemblSetting, DEFAULT_CHANGED_RESEMBLANCE);

	EnableToolbar		= readInt(ini, toolbarSection, enableToolbarSetting, DEFAULT_ENABLE_TOOLBAR_TB) != 0;
	SetAsFirstTB		= readInt(ini, toolbarSection, setAsFirstTBSetting, DEFAULT_SET_AS_FIRST_TB) != 0;
	CompareTB			= readInt(ini, toolbarSection, compareTBSetting, DEFAULT_COMPARE_TB) != 0;
	CompareSelTB		= readInt(ini, toolbarSection, compareSelTBSetting, DEFAULT_COMPARE_SEL_TB) != 0;
	ClearCompareTB		= readInt(ini, toolbarSection, clearCompareTBSetting, DEFAULT_CLEAR_COMPARE_TB) != 0;
	NavigationTB		= readInt(ini, toolbarSection, navigationTBSetting, DEFAULT_NAVIGATION_TB) != 0;
	CompareOptsTB		= readInt(ini, toolbarSection, compareOptsTBSetting, DEFAULT_COMPARE_OPTS_TB) != 0;
	DiffsFilterTB		= readInt(ini, toolbarSection, diffsFilterTBSetting, DEFAULT_DIFFS_FILTER_TB) != 0;
	NavBarTB			= readInt(ini, toolbarSection, navBarTBSetting, DEFAULT_NAV_BAR_TB) != 0;
}


void UserSettings::save()
{
	if (!dirty)
		return;

	nplx::Settings ini("ComparePlus");

	writeStr(ini, mainSection, firstIsNewSetting, FirstFileIsNew ? L"1" : L"0");
	writeStr(ini, mainSection, newFileViewSetting, NewFileViewId == SUB_VIEW	  ? L"1" : L"0");
	writeStr(ini, mainSection, compareToPrevSetting, CompareToPrev		  ? L"1" : L"0");
	writeStr(ini, mainSection, encodingsCheckSetting, EncodingsCheck		  ? L"1" : L"0");
	writeStr(ini, mainSection, manualSyncCheckSetting, ManualSyncCheck		  ? L"1" : L"0");
	writeStr(ini, mainSection, promptCloseOnMatchSetting, PromptToCloseOnMatch  ? L"1" : L"0");
	writeStr(ini, mainSection, hideMarginSetting, HideMargin	  		  ? L"1" : L"0");
	writeStr(ini, mainSection, markIgnoredLinesSetting, NeverMarkIgnored	  ? L"1" : L"0");
	writeStr(ini, mainSection, followingCaretSetting, FollowingCaret		  ? L"1" : L"0");
	writeStr(ini, mainSection, wrapAroundSetting, WrapAround			  ? L"1" : L"0");
	writeStr(ini, mainSection, noBlinkingSetting, NoBlinking			  ? L"1" : L"0");
	writeStr(ini, mainSection, gotoFirstDiffSetting, GotoFirstDiff		  ? L"1" : L"0");

	writeStr(ini, mainSection, detectMovesSetting, DetectMoves			  ? L"1" : L"0");
	writeStr(ini, mainSection, detectSubBlockDiffsSetting, DetectSubBlockDiffs	  ? L"1" : L"0");
	writeStr(ini, mainSection, detectSubLineMovesSetting, DetectSubLineMoves	  ? L"1" : L"0");
	writeStr(ini, mainSection, detectCharDiffsSetting, DetectCharDiffs		  ? L"1" : L"0");
	writeStr(ini, mainSection, ignoreEmptyLinesSetting, IgnoreEmptyLines	  ? L"1" : L"0");
	writeStr(ini, mainSection, ignoreFoldedLinesSetting, IgnoreFoldedLines	  ? L"1" : L"0");
	writeStr(ini, mainSection, ignoreHiddenLinesSetting, IgnoreHiddenLines	  ? L"1" : L"0");
	writeStr(ini, mainSection, ignoreChangedSpacesSetting, IgnoreChangedSpaces	  ? L"1" : L"0");
	writeStr(ini, mainSection, ignoreAllSpacesSetting, IgnoreAllSpaces		  ? L"1" : L"0");
	writeStr(ini, mainSection, ignoreEOLSetting, IgnoreEOL			  ? L"1" : L"0");
	writeStr(ini, mainSection, ignoreCaseSetting, IgnoreCase			  ? L"1" : L"0");
	writeStr(ini, mainSection, ignoreRegexSetting, IgnoreRegex			  ? L"1" : L"0");
	writeStr(ini, mainSection, invertRegexSetting, InvertRegex			  ? L"1" : L"0");
	writeStr(ini, mainSection, inclRegexNomatchLinesSetting, InclRegexNomatchLines ? L"1" : L"0");
	writeStr(ini, mainSection, highlightRegexIgnoresSetting, HighlightRegexIgnores ? L"1" : L"0");

	{
		std::wstring regexBuf = IgnoreRegexStr[0];

		for (size_t i = 1; i < cMaxRegexHistory && IgnoreRegexStr[i].size(); ++i)
		{
			regexBuf += cRegexEntriesDelimiter;
			regexBuf += IgnoreRegexStr[i];
		}

		writeStr(ini, mainSection, ignoreRegexStrSetting, regexBuf.c_str());
	}

	writeStr(ini, mainSection, hideMatchesSetting, HideMatches			  ? L"1" : L"0");
	writeStr(ini, mainSection, hideNewLinesSetting, HideNewLines		  ? L"1" : L"0");
	writeStr(ini, mainSection, hideChangedLinesSetting, HideChangedLines	  ? L"1" : L"0");
	writeStr(ini, mainSection, hideMovedLinesSetting, HideMovedLines		  ? L"1" : L"0");
	writeStr(ini, mainSection, showOnlySelSetting, ShowOnlySelections	  ? L"1" : L"0");
	writeStr(ini, mainSection, navBarSetting, ShowNavBar			  ? L"1" : L"0");

	writeStr(ini, mainSection, bookmarksAsSyncSetting, BookmarksAsSync		  ? L"1" : L"0");
	writeStr(ini, mainSection, reCompareOnChangeSetting, RecompareOnChange	  ? L"1" : L"0");

	wchar_t buffer[64];

	std::swprintf(buffer, 64, L"%d", static_cast<int>(static_cast<int>(StatusInfo)));
	writeStr(ini, mainSection, statusInfoSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.added));
	writeStr(ini, colorsSection, addedColorSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.removed));
	writeStr(ini, colorsSection, removedColorSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.moved));
	writeStr(ini, colorsSection, movedColorSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.changed));
	writeStr(ini, colorsSection, changedColorSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.added_part));
	writeStr(ini, colorsSection, addedPartColorSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.removed_part));
	writeStr(ini, colorsSection, removedPartColorSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.moved_part));
	writeStr(ini, colorsSection, movedPartColorSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.part_transparency));
	writeStr(ini, colorsSection, partTranspSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsLight.caret_line_transparency));
	writeStr(ini, colorsSection, caretLineTranspSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.added));
	writeStr(ini, colorsSection, addedColorDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.removed));
	writeStr(ini, colorsSection, removedColorDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.moved));
	writeStr(ini, colorsSection, movedColorDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.changed));
	writeStr(ini, colorsSection, changedColorDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.added_part));
	writeStr(ini, colorsSection, addedPartColorDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.removed_part));
	writeStr(ini, colorsSection, removedPartColorDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.moved_part));
	writeStr(ini, colorsSection, movedPartColorDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.part_transparency));
	writeStr(ini, colorsSection, highlightTranspDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(colorsDark.caret_line_transparency));
	writeStr(ini, colorsSection, caretLineTranspDarkSetting, buffer);

	std::swprintf(buffer, 64, L"%d", static_cast<int>(ChangedResemblPercent));
	writeStr(ini, colorsSection, changedResemblSetting, buffer);

	writeStr(ini, toolbarSection, enableToolbarSetting, EnableToolbar	? L"1" : L"0");
	writeStr(ini, toolbarSection, setAsFirstTBSetting, SetAsFirstTB	? L"1" : L"0");
	writeStr(ini, toolbarSection, compareTBSetting, CompareTB		? L"1" : L"0");
	writeStr(ini, toolbarSection, compareSelTBSetting, CompareSelTB	? L"1" : L"0");
	writeStr(ini, toolbarSection, clearCompareTBSetting, ClearCompareTB	? L"1" : L"0");
	writeStr(ini, toolbarSection, navigationTBSetting, NavigationTB	? L"1" : L"0");
	writeStr(ini, toolbarSection, compareOptsTBSetting, CompareOptsTB	? L"1" : L"0");
	writeStr(ini, toolbarSection, diffsFilterTBSetting, DiffsFilterTB	? L"1" : L"0");
	writeStr(ini, toolbarSection, navBarTBSetting, NavBarTB		? L"1" : L"0");

	if (!ini.save())
	{
		wchar_t msg[MAX_PATH + 64];
		_snwprintf_s(msg, MAX_PATH + 64, _TRUNCATE, Strings::get()["CONFIG_WRITE_FAIL"].c_str(), nplx::widen(ini.path()).c_str());
		nplx::messageBox(nplx::narrow(PLUGIN_NAME), nplx::narrow(msg), true);
		return;
	}

	dirty = false;
}


void UserSettings::moveRegexToHistory(std::wstring&& newRegex)
{
	int i = 0;

	for (; i < cMaxRegexHistory && IgnoreRegexStr[i].size() && !(IgnoreRegexStr[i] == newRegex); ++i);

	if (i < cMaxRegexHistory)
		--i;
	else
		i = cMaxRegexHistory - 2;

	for (; i >= 0; --i)
		IgnoreRegexStr[i + 1] = std::move(IgnoreRegexStr[i]);

	IgnoreRegexStr[0] = std::move(newRegex);
}
