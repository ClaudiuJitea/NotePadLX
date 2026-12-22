// generated from upstream's manual.txt and changes.txt
#pragma once

constexpr char AP_MANUAL[] =
R"AP(Analyse Plugin for Notepad++                                             DE 2020-01

This Plugin will help you to search for more than one search pattern at a time.

Add the different search patterns to the configuration dialog and press [search]. 
As result you will find all matching lines in the result window and in the main 
window matching lines are marked.
All patterns can have a different search type e.g. regular expression or normal 
text same as the find dialog in NotePad++ (see manual in menu "?")
Additionally you may want to blend out a sub set of a search pattern. For this you
can check the "hide" option which results in hiding of that line or text from the
search result. The text is still there and clipboard copy will still hold all text.
To hint that a line was found once, the line number remains in the result window.
You can also give colours the different searches to better distinguish which line
belongs to which pattern. The colouring is done topline first and bottom line last.
If a pattern is found twice, the lower pattern defines the colour. You can also 
give each line a comment e.g. what this pattern helps to find.
The Analyse Configuration Dialog handles the list of search patterns and save or 
load the list. You can adjust the different search patterns with following buttons:

---- Buttons ----
[Add]       Puts actual setting of the upper part into a new line in the table.
            If a line was marked in the table the line is added underneath.
[Update]    Copies the dialog data into the marked line of the table.
[Delete]    Removes the line actually marked.
[  ^  ]     Moves the selected pattern one step up in the list.
[  v  ]     Moves the selected pattern one step down in the list.
[Order]     Re-orders the list of patterns according the selected column in alpha-
            bethical ordering. The column Order becomes only expanded if at least
            one pattern contains text in Order field. Option "apply order# to list"
            numerates the complete column from top to down with current order
[Clear]     Removes all patterns and search result at once.
[Load]      Allows loading a list of search patterns from disk.
            Prepend / Append allows concatenation of patterns to the current 
            pattern list. Load replaces the current patterns.
[Save]      Allows saving a list of search patterns to disk.
[Search]    Starts the search of all previously changed patterns.
            If no pattern exists the actual settings are made to one line of 
            pattern. If only one line exists and actual settings are different,
            the line is updated before starting the search.

---- Search Options ----
Search Type:    Same as in find dialog; chose the type how to search.
                Here an interesting feature is that \r\n can be used to search for 
                more than one line! Test it with normal find dialog in the editor 
                and use the option "escaped".
                All types are the same in normal NotePad++ find see also the help
                manual in menu "?" of NotePad++. NPP uses regex features that can
                search beyond end of a line. Use rgx_multiline to enable this mode. 
Case:           Same as in find dialog; case sensitive or not.
Whole Word:     Same as in find dialog; search for whole word or parts
Do Search:      Allows to temporarily switching off this pattern
                (remove from search result but not the pattern from config list).
Comment:        Useful for info what this pattern helps to find.

---- Visualization Options ----
These options can be updated without activating a re-search
Hide Text:      If on, the found pattern is made invisible in result line. The text
                is still there but editors hidden attribute is enabled.
Colour FG/BG:   The result window text becomes coloured in foreground
                and background herewith. You can use pre-configured
                colours or select own custom colors from colour config
                dialogue.
                If a result text is catched by several patterns, the
                colour of the last pattern in the list is used.
                The maximum of maintainable colour combinations is 119!
                All further colour pattern will get the default colour.
Selection on:   Decides if the found text or the whole line shall be
                coloured / hidden.

---- Mouse Events ----
 - Configuration table -
Dragging columns:   To configure your personal preferred order and column widths
                    of the configuration table. The values will be persisted in 
                    analyseplugin.ini file. To reset, click the entry 
                    "reset layout..." in context menu below the headine.
Left mouse click:   Copies the actual data of the clicked line into the
                    configuration dialog for editing. Click [update] to put the 
                    changes back to the marked line in the list.
Double click:       Toggles the current line to be searched or not.
Right mouse click:  Opens the context menu.
                    The context menu works on the marked line and has additional
                    entries which refer contextually to this lines data.

 - Result window -
Double click:       Moves the main window cursor position to the corresponding line
                    Via option you ca decide if the text cursor shall be in the
                    edit window or in the search result win.
Right mouse click:  Opens the context menu.
Ctx: Copy           Copies the selected text into clip board in two formats:
                    1. clear text 2. RTF format if a receiving app e.g. WordPad
                    is capable for RTF the text will preserve the fg and bg colors.
Ctx: Select All     Puts the selection on the complete result text.
Ctx: Find...        The find dialog in result window is optimized for the search 
                    patterns. Click on one of the currently defined patterns right
                    to search for exactly this instances here.

Ctx: Save to file...  Binds the result window to a text file as output. Whenever
                    the search result changes it gets written into the text file.
Ctx: Save once as Richtext... Saves the current colored results in .rtf format
Ctx: Word Wrap      Enables / disables the word wrap in the result window. This
                    setting get persisted over sessions.
Ctx: Show line numbers Enables / disables the visualization of line numbers. Due to
                    that line numbers are embedded into text it requires a research.
Ctx: Options...     Allows easy access to the AP option dialog.
Ctx: matching patterns  This is a listing section with as many entries of patterns
                    which have been matching on this line in the order as defined
                    in pattern list -> last entry defines the colors

---- Analyse Plugin Options Dialog ----
The Analyse Plugin has an additional dialog for setting the config. All config
data is getting persisted into AnalysePlugin.ini in the plugin-config folder.

The options are:
 - Default Values -      Defines the default values used in the find config 
                         when creating new patterns. Also custom colors in the
                         color picker are stored persistently.
 - Behaviour -
Use Bookmarks in text:   Toggles creation of bookmarks in edit window.
Auto update on modify:   Toggles if changes shall be detected (e.g. in monitored
                         files) and re-run the search.
Synchronize view scrolling: Toggles if scrolling in search or edit window shall
                         be in sync with the other and vice versa.
Dbl-Click jumps to EditView: Toggles if the text input focus shall be moved to 
                         the edit window or stay in search result window.
Action on Enter:         You can decide how the plugin shall react on pressing 
)AP"
R"AP(     the search button (or Enter), when the search text has been modified:
     You may choose either discard the modified text and 'just search'; in this 
     case the modified search text will become replaced with the text of the 
     actually selected line's search text. If you choose 'update line' than the 
     will be copied into the marked line and searched for. If your choice is 
     'add line' the modified search text will be taken as an additional search 
     pattern and is amended to the search list. In this setting changing other 
     options will be treated like update line, as normally it does not make sense 
     to search for the same text twice.
Recently used config files: Controls the max length of the context menu in find 
     pattern configuration list.
Editor context menu [add command]: Is actually not a config in AP but in Notepad++
     The button opens an extra window that describes the proposed content of the 
     context menu config file from Notepad++. Read this automatically opened file 
     to understand more about this Notepad++ feature.

 - Result Window Font -
Name: This combobox allows to explicitly select the font that shall be used for the 
     result window. E.g. select Courier to have the window mono spaced formatting. 
     The default system font is selected if the field is empty. Size Controls the 
     font size for the result window.
Show line numbers in result: Controls if the text in the result window shall
     contain the original line number from the search text.
Word wrap mode in result: Allows to use the same word wrap mode as in edit window.

The [OK] button will take over the values into the different places and stored it 
persistently.

If you have any question, comment or concern, please seek the project discussion 
and ticket lists on https://sourceforge.net/projects/analyseplugin/

Best Regards,
Mattes H. mattesh(at)gmx.net
)AP"
;

constexpr char AP_CHANGES[] =
R"AP(Changes since 1.14
 - #95 fix crash in case of new AP with old NPP in clipboard copy function
 - #94 workaround for black combobox
 - sync with NPP 8.4.8 code
 - #81 Increase the number of supprted styles from ~130 to 247
 - #92 Fixing the bookmark id change in NPP 8.4.6 still maintinaing compatibility 
   with previous versions
Changes since 1.13
 - bugfix #86 regression in 64-bit version
 - update to NPP 8.4.1
 - #49 Drag N Drop files to the patternlist dialog loads them
 - ESC key in patternlist dialog resets edit fields to the selected pattern
 - using cursor up down in pattern list updates content in upper dialog
 - Column Order# for explicit order sorting added
 - sync with NPP 8.1.9
 - #85 Dark Mode support preparation step 1 (new icons added)
 - Caused by update in NPP this splugin is now also GPLv3
 - the result window context menu shows the order number of a pattern if specified
Changes since 1.12
 - bugfix #76, crash at shuttdown of NPP
   since 1.12-preview-3
 - adding feature 51: group attribute to act on multiple elements
 - adding feature 19: show matching patterns in context menu for edit / back match
 - bugfix richtext get black
   since 1.12-preview-2
 - sync with NPP 7.8.2 ++ (includes update to latest Scintilla Version 4.x!)
 - change toolchain to v10.x and compiler to v14.2
 - bugfix Synchronize view scrolling is not working 
 - change loading config from NPPM_GETPLUGINSCONFIGDIR
 - change a "Hits" column gets added to pattern list showing the count of hits
 - change Hits to be empty when a filter is not enabled
 - change clipboard copy of results to also maintain background colors
 - adding feature store result window as rtf to a file
 - adding feature to adjust columns of the search patterns by drag width and order
   since 1.12-preview
 - starting use of lexer, no yet active
 - adding possibility to save the hits into configfile
 - adding feature search results statistic
 - updating copyrights and manual with current features
 - changing dons mail address to don.h@free.fr
 - using NppParameters to detect isLocal config
 - move custom colors to main to allow modifications also from Options dialog
 - enabling finally FEATURE_RESVIEW_POS_KEEP_AT_SEARCH
 - adding Options... to context menus
 - adding feature wordwrap in result window
 - adding context menu for toggeling the linenumber setting
 - adding context for opening options dialog
 - fixing bug 56 (bookmark restore)
 - fixing context menu position when RClick on table head line
 - syncing sources with NPP version 7.6.1
 - ensure build in new directory structure (plugins in subfolder with plugin name)
 - fixing bug #60 Incorrect search results when text file contains a NULL character
 - replacing npp_defines by npp_exceptions
 - add feature custom colors selection and persisting the same is functional now
Changes since 1.11
 - bugfix positioning ColorPopup on left side multi screen (negative coordinates)
 - bugfix scrambling with "Toggle this" context menu option
 - bugfix small correction in xsd to reflect current status
 - bugfix assertion when Options dialog is opened before findDlg docking window
 - added version information in Windows properties dialog
 - synced with source from Notepad++ v7.4.1
 - added package for both systems 32/64 in one 
Changes since 1.11-preview
 - added 64bit support and package for both systems 32/64 in one 
Changes since 1.10
 - bugfix ensure stop of searching if max length of scintilla search window reached
 - bugfix ensure color pop up is fully visible on top left corner
 - bugfix white spaces got removed if 1st char in search pattern
 - ConfigDialog: avoid selected items to be added at top of combo boxes
 - bugfix ConfigDialog: re-enable vscrollbar in font name selection
 - ensure also autoSearch puts focus back to edit window
 - sync with NPP files to version 6.9.2
 - bugfix avoid synced scroll in case of scroll different file in main window
 - bugfix window position jumping if moving from findresults window
 - bugfix for default pattern from OptionsDlg into findDlg window
 - feature colorized find patterns in result window search function
 - bugifx create findDlg before updating it at startup
 - bugfix redo search when line number-display in changed
 - feature synced scrolling from both sides result <-> main
 - adding handling for errors in scintilla
 - bugfix avoid jumping cursor by replacing gotoline to main window 
 - rename rgx_dotnewln to rgx_multiline
 - bugfix redraw after ColorPicker is closed
 - adding menu entry "Search now" to allow short cut setting for this function
 - adding feature of synced scrolling between result and search text
 - sync with NPP files version 6.8.8
 - splitting Scintilla -SearchView and -EditView for better takeover from NPP
 - ensure result and main window to go to next found line from current position
 - updating to Visual Studio 2013
Changes since 1.10-preview
 - adding feature to separately handle visibility of result window at startup
 - bugfix color setting in config dialog 
 - clean up mCmbColor
 - change context menu names to Prepend / Append 
 - bugfix headline count with regard to line numbers visibility 
 - adding feature save current pattern list and restore at startup 
 - bugfix remove setting *.xml into wrong file 
 - some preparations for tagged markup displaying 
 - removal of old unnecessary HEADLINE sections 
 - adding feature "add selection to patterns" 
 - adding feature persistent last config files context menu 
 - adding configuration to select count of entries in the pattern list context menu 
 - adding dialog for clip board copy of context menu editing
 - adding rgx_multiline in the search type list (even if not functional in NPP)
 - changing combobox from add string to insert string to keep order always the same 
 - adding clearSelection() in cmbbox to avoid inserting an empty line 
 - add displaying of config and search file names in title bars of docking wnds 
 - rename initial title of config docking wnd 
 - align sources with Notepad++ v6.5.5 
 - add displaying of config and search file names in title bars of docking wnds...
 - adding assert header as assert() is used 
 - adding COMP name in debug macros 
 - bugfix using _countof instead "/ 1" 
 - adopting the documentation
Changes since 1.9
 - bugfix for SCI_SEARCHINTARGET problem
 - adding feature coloring in the pattern list
Changes since 1.8
 - sync with additional files from NPP 6.2.3
 - add feature coloring the pattern list 
Changes since 1.7
 - add additional files from NPP 5.9.6.2
 - bug fix search working also on sub view
 - new feature OnAutoUpdate search
     When a recently searched file changes in the edit window the search becomes
     repeated. Unfortunately this causes a full re-searching. If you don't like
     this feature, it can be deactivated in AnalysePlugin Options.
 - feature useBookmark config switch added
 - bugfix MY_STYLE_MAX increased to 7 bit
 - bugfix default patten also in find result search dialog
 - feature find result search dialog resizeable
 - bugfix search patterns in find result search dialog on load
 - bugfix reading pipe sign in search text and comment from ini-file
 - adding please wiat popup to allow user to cancel long lasting searches
 - progress bar added
 - bugfix unwanted end of window and line number coloring avoided
 - bugfix ensuring maximum 119 colors working as expected
 - feature context menu added to pattern list table
 - sync with npp 5.9.8 files
)AP"
;

