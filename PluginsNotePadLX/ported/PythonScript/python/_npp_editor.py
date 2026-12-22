"""The methods of Editor that send one Scintilla message. Written by generate.py: do not edit."""

from _npp_bridge import _bytes, _colour, _colour_alpha, _rgb, _rgba


class EditorMessages:
	def addText(self, text):
		'Add text to the document at current position.'
		text = _bytes(text)
		return self._send(2001, len(text), text)

	def insertText(self, pos, text):
		'Insert string at a position.'
		text = _bytes(text)
		self._send(2003, pos, text)

	def changeInsertion(self, text):
		'Change the text that is being inserted in response to SC_MOD_INSERTCHECK'
		text = _bytes(text)
		return self._send(2672, len(text), text)

	def clearAll(self):
		'Delete all text in the document.'
		self._send(2004)

	def deleteRange(self, start, lengthDelete):
		'Delete a range of text in the document.'
		self._send(2645, start, lengthDelete)

	def clearDocumentStyle(self):
		'Set all style bytes to 0, remove all folding information.'
		self._send(2005)

	def getLength(self):
		'Returns the number of bytes in the document.'
		return self._send(2006)

	def getCharAt(self, pos):
		'Returns the character byte at the position.'
		return self._send(2007, pos)

	def getCurrentPos(self):
		'Returns the position of the caret.'
		return self._send(2008)

	def getAnchor(self):
		'Returns the position of the opposite end of the selection to the caret.'
		return self._send(2009)

	def getStyleAt(self, pos):
		'Returns the style byte at the position.'
		return self._send(2010, pos)

	def getStyleIndexAt(self, pos):
		'Returns the unsigned style byte at the position.'
		return self._send(2038, pos)

	def redo(self):
		'Redoes the next action on the undo history.'
		self._send(2011)

	def setUndoCollection(self, collectUndo):
		'Choose between collecting actions into the undo\nhistory and discarding them.'
		self._send(2012, collectUndo)

	def selectAll(self):
		'Select all the text in the document.'
		self._send(2013)

	def setSavePoint(self):
		'Remember the current position in the undo history as the position\nat which the document was saved.'
		self._send(2014)

	def canRedo(self):
		'Are there any redoable actions in the undo history?'
		return self._send(2016) != 0

	def markerLineFromHandle(self, markerHandle):
		'Retrieve the line number at which a particular marker is located.'
		return self._send(2017, markerHandle)

	def markerDeleteHandle(self, markerHandle):
		'Delete a marker.'
		self._send(2018, markerHandle)

	def markerHandleFromLine(self, line, which):
		'Retrieve marker handles of a line'
		return self._send(2732, line, which)

	def markerNumberFromLine(self, line, which):
		'Retrieve marker number of a marker handle'
		return self._send(2733, line, which)

	def getUndoCollection(self):
		'Is undo history being collected?'
		return self._send(2019) != 0

	def getViewWS(self):
		'Are white space characters currently visible?\nReturns one of SCWS_* constants.'
		return self._send(2020)

	def setViewWS(self, viewWS):
		'Make white space characters invisible, always visible or visible outside indentation.'
		self._send(2021, viewWS)

	def getTabDrawMode(self):
		'Retrieve the current tab draw mode.\nReturns one of SCTD_* constants.'
		return self._send(2698)

	def setTabDrawMode(self, tabDrawMode):
		'Set how tabs are drawn when visible.'
		self._send(2699, tabDrawMode)

	def positionFromPoint(self, x, y):
		'Find the position from a point within the window.'
		return self._send(2022, x, y)

	def positionFromPointClose(self, x, y):
		'Find the position from a point within the window but return\nINVALID_POSITION if not close to text.'
		return self._send(2023, x, y)

	def gotoLine(self, line):
		'Set caret to start of a line and ensure it is visible.'
		self._send(2024, line)

	def gotoPos(self, caret):
		'Set caret to a position and ensure it is visible.'
		self._send(2025, caret)

	def setAnchor(self, anchor):
		'Set the selection anchor to a position. The anchor is the opposite\nend of the selection from the caret.'
		self._send(2026, anchor)

	def getEndStyled(self):
		'Retrieve the position of the last correctly styled character.'
		return self._send(2028)

	def convertEOLs(self, eolMode):
		'Convert all line endings in the document to one mode.'
		self._send(2029, eolMode)

	def getEOLMode(self):
		'Retrieve the current end of line mode - one of CRLF, CR, or LF.'
		return self._send(2030)

	def setEOLMode(self, eolMode):
		'Set the current end of line mode.'
		self._send(2031, eolMode)

	def startStyling(self, start, unused):
		'Set the current styling position to start.\nThe unused parameter is no longer used and should be set to 0.'
		self._send(2032, start, unused)

	def setStyling(self, length, style):
		'Change style from current styling position for length characters to a style\nand move the current styling position to after this newly styled segment.'
		self._send(2033, length, style)

	def getBufferedDraw(self):
		'Is drawing done first into a buffer or direct to the screen?'
		return self._send(2034) != 0

	def setBufferedDraw(self, buffered):
		'If drawing is buffered then each line of text is drawn into a bitmap buffer\nbefore drawing it to the screen to avoid flicker.'
		self._send(2035, buffered)

	def setTabWidth(self, tabWidth):
		'Change the visible size of a tab to be a multiple of the width of a space character.'
		self._send(2036, tabWidth)

	def getTabWidth(self):
		'Retrieve the visible size of a tab.'
		return self._send(2121)

	def setTabMinimumWidth(self, pixels):
		'Set the minimum visual width of a tab.'
		self._send(2724, pixels)

	def getTabMinimumWidth(self):
		'Get the minimum visual width of a tab.'
		return self._send(2725)

	def clearTabStops(self, line):
		'Clear explicit tabstops on a line.'
		self._send(2675, line)

	def addTabStop(self, line, x):
		'Add an explicit tab stop for a line.'
		self._send(2676, line, x)

	def getNextTabStop(self, line, x):
		'Find the next explicit tab stop position on a line after a position.'
		return self._send(2677, line, x)

	def setCodePage(self, codePage):
		'Set the code page used to interpret the bytes of the document as characters.\nThe SC_CP_UTF8 value can be used to enter Unicode mode.'
		self._send(2037, codePage)

	def setFontLocale(self, localeName):
		'Set the locale for displaying text.'
		localeName = _bytes(localeName)
		self._send(2760, 0, localeName)

	def getFontLocale(self):
		'Get the locale for displaying text.'
		return self._string(2761, 0)

	def getIMEInteraction(self):
		'Is the IME displayed in a window or inline?'
		return self._send(2678)

	def setIMEInteraction(self, imeInteraction):
		'Choose to display the IME in a window or inline.'
		self._send(2679, imeInteraction)

	def markerDefine(self, markerNumber, markerSymbol):
		'Set the symbol used for a particular marker number.'
		self._send(2040, markerNumber, markerSymbol)

	def markerSetFore(self, markerNumber, fore):
		'Set the foreground colour used for a particular marker number.'
		self._send(2041, markerNumber, _rgb(fore))

	def markerSetBack(self, markerNumber, back):
		'Set the background colour used for a particular marker number.'
		self._send(2042, markerNumber, _rgb(back))

	def markerSetBackSelected(self, markerNumber, back):
		'Set the background colour used for a particular marker number when its folding block is selected.'
		self._send(2292, markerNumber, _rgb(back))

	def markerSetForeTranslucent(self, markerNumber, fore):
		'Set the foreground colour used for a particular marker number.'
		self._send(2294, markerNumber, _rgba(fore))

	def markerSetBackTranslucent(self, markerNumber, back):
		'Set the background colour used for a particular marker number.'
		self._send(2295, markerNumber, _rgba(back))

	def markerSetBackSelectedTranslucent(self, markerNumber, back):
		'Set the background colour used for a particular marker number when its folding block is selected.'
		self._send(2296, markerNumber, _rgba(back))

	def markerSetStrokeWidth(self, markerNumber, hundredths):
		'Set the width of strokes used in .01 pixels so 50  = 1/2 pixel width.'
		self._send(2297, markerNumber, hundredths)

	def markerEnableHighlight(self, enabled):
		'Enable/disable highlight for current folding block (smallest one that contains the caret)'
		self._send(2293, enabled)

	def markerAdd(self, line, markerNumber):
		'Add a marker to a line, returning an ID which can be used to find or delete the marker.'
		return self._send(2043, line, markerNumber)

	def markerDelete(self, line, markerNumber):
		'Delete a marker from a line.'
		self._send(2044, line, markerNumber)

	def markerDeleteAll(self, markerNumber):
		'Delete all markers with a particular number from all lines.'
		self._send(2045, markerNumber)

	def markerGet(self, line):
		'Get a bit mask of all the markers set on a line.'
		return self._send(2046, line)

	def markerNext(self, lineStart, markerMask):
		'Find the next line at or after lineStart that includes a marker in mask.\nReturn -1 when no more lines.'
		return self._send(2047, lineStart, markerMask)

	def markerPrevious(self, lineStart, markerMask):
		'Find the previous line before lineStart that includes a marker in mask.'
		return self._send(2048, lineStart, markerMask)

	def markerDefinePixmap(self, markerNumber, pixmap):
		'Define a marker from a pixmap.'
		pixmap = _bytes(pixmap)
		self._send(2049, markerNumber, pixmap)

	def markerAddSet(self, line, markerSet):
		'Add a set of markers to a line.'
		self._send(2466, line, markerSet)

	def markerSetAlpha(self, markerNumber, alpha):
		'Set the alpha used for a marker that is drawn in the text area, not the margin.'
		self._send(2476, markerNumber, alpha)

	def markerGetLayer(self, markerNumber):
		'Get the layer used for a marker that is drawn in the text area, not the margin.'
		return self._send(2734, markerNumber)

	def markerSetLayer(self, markerNumber, layer):
		'Set the layer used for a marker that is drawn in the text area, not the margin.'
		self._send(2735, markerNumber, layer)

	def setMarginTypeN(self, margin, marginType):
		'Set a margin to be either numeric or symbolic.'
		self._send(2240, margin, marginType)

	def getMarginTypeN(self, margin):
		'Retrieve the type of a margin.'
		return self._send(2241, margin)

	def setMarginWidthN(self, margin, pixelWidth):
		'Set the width of a margin to a width expressed in pixels.'
		self._send(2242, margin, pixelWidth)

	def getMarginWidthN(self, margin):
		'Retrieve the width of a margin in pixels.'
		return self._send(2243, margin)

	def setMarginMaskN(self, margin, mask):
		'Set a mask that determines which markers are displayed in a margin.'
		self._send(2244, margin, mask)

	def getMarginMaskN(self, margin):
		'Retrieve the marker mask of a margin.'
		return self._send(2245, margin)

	def setMarginSensitiveN(self, margin, sensitive):
		'Make a margin sensitive or insensitive to mouse clicks.'
		self._send(2246, margin, sensitive)

	def getMarginSensitiveN(self, margin):
		'Retrieve the mouse click sensitivity of a margin.'
		return self._send(2247, margin) != 0

	def setMarginCursorN(self, margin, cursor):
		'Set the cursor shown when the mouse is inside a margin.'
		self._send(2248, margin, cursor)

	def getMarginCursorN(self, margin):
		'Retrieve the cursor shown in a margin.'
		return self._send(2249, margin)

	def setMarginBackN(self, margin, back):
		'Set the background colour of a margin. Only visible for SC_MARGIN_COLOUR.'
		self._send(2250, margin, _rgb(back))

	def getMarginBackN(self, margin):
		'Retrieve the background colour of a margin'
		return _colour(self._send(2251, margin))

	def setMargins(self, margins):
		'Allocate a non-standard number of margins.'
		self._send(2252, margins)

	def getMargins(self):
		'How many margins are there?.'
		return self._send(2253)

	def styleClearAll(self):
		'Clear all the styles and make equivalent to the global default style.'
		self._send(2050)

	def styleSetFore(self, style, fore):
		'Set the foreground colour of a style.'
		self._send(2051, style, _rgb(fore))

	def styleSetBack(self, style, back):
		'Set the background colour of a style.'
		self._send(2052, style, _rgb(back))

	def styleSetBold(self, style, bold):
		'Set a style to be bold or not.'
		self._send(2053, style, bold)

	def styleSetItalic(self, style, italic):
		'Set a style to be italic or not.'
		self._send(2054, style, italic)

	def styleSetSize(self, style, sizePoints):
		'Set the size of characters of a style.'
		self._send(2055, style, sizePoints)

	def styleSetFont(self, style, fontName):
		'Set the font of a style.'
		fontName = _bytes(fontName)
		self._send(2056, style, fontName)

	def styleSetEOLFilled(self, style, eolFilled):
		'Set a style to have its end of line filled or not.'
		self._send(2057, style, eolFilled)

	def styleResetDefault(self):
		'Reset the default style to its state at startup'
		self._send(2058)

	def styleSetUnderline(self, style, underline):
		'Set a style to be underlined or not.'
		self._send(2059, style, underline)

	def styleGetFore(self, style):
		'Get the foreground colour of a style.'
		return _colour(self._send(2481, style))

	def styleGetBack(self, style):
		'Get the background colour of a style.'
		return _colour(self._send(2482, style))

	def styleGetBold(self, style):
		'Get is a style bold or not.'
		return self._send(2483, style) != 0

	def styleGetItalic(self, style):
		'Get is a style italic or not.'
		return self._send(2484, style) != 0

	def styleGetSize(self, style):
		'Get the size of characters of a style.'
		return self._send(2485, style)

	def styleGetFont(self, style):
		'Get the font of a style.\nReturns the length of the fontName\nResult is NUL-terminated.'
		return self._string(2486, style)

	def styleGetEOLFilled(self, style):
		'Get is a style to have its end of line filled or not.'
		return self._send(2487, style) != 0

	def styleGetUnderline(self, style):
		'Get is a style underlined or not.'
		return self._send(2488, style) != 0

	def styleGetCase(self, style):
		'Get is a style mixed case, or to force upper or lower case.'
		return self._send(2489, style)

	def styleGetCharacterSet(self, style):
		'Get the character get of the font in a style.'
		return self._send(2490, style)

	def styleGetVisible(self, style):
		'Get is a style visible or not.'
		return self._send(2491, style) != 0

	def styleGetChangeable(self, style):
		'Get is a style changeable or not (read only).\nExperimental feature, currently buggy.'
		return self._send(2492, style) != 0

	def styleGetHotSpot(self, style):
		'Get is a style a hotspot or not.'
		return self._send(2493, style) != 0

	def styleSetCase(self, style, caseVisible):
		'Set a style to be mixed case, or to force upper or lower case.'
		self._send(2060, style, caseVisible)

	def styleSetSizeFractional(self, style, sizeHundredthPoints):
		'Set the size of characters of a style. Size is in points multiplied by 100.'
		self._send(2061, style, sizeHundredthPoints)

	def styleGetSizeFractional(self, style):
		'Get the size of characters of a style in points multiplied by 100'
		return self._send(2062, style)

	def styleSetWeight(self, style, weight):
		'Set the weight of characters of a style.'
		self._send(2063, style, weight)

	def styleGetWeight(self, style):
		'Get the weight of characters of a style.'
		return self._send(2064, style)

	def styleSetCharacterSet(self, style, characterSet):
		'Set the character set of the font in a style.'
		self._send(2066, style, characterSet)

	def styleSetHotSpot(self, style, hotspot):
		'Set a style to be a hotspot or not.'
		self._send(2409, style, hotspot)

	def styleSetCheckMonospaced(self, style, checkMonospaced):
		'Indicate that a style may be monospaced over ASCII graphics characters which enables optimizations.'
		self._send(2254, style, checkMonospaced)

	def styleGetCheckMonospaced(self, style):
		'Get whether a style may be monospaced.'
		return self._send(2255, style) != 0

	def styleSetStretch(self, style, stretch):
		'Set the stretch of characters of a style.'
		self._send(2258, style, stretch)

	def styleGetStretch(self, style):
		'Get the stretch of characters of a style.'
		return self._send(2259, style)

	def styleSetInvisibleRepresentation(self, style, representation):
		'Set the invisible representation for a style.'
		representation = _bytes(representation)
		self._send(2256, style, representation)

	def styleGetInvisibleRepresentation(self, style):
		'Get the invisible representation for a style.'
		return self._string(2257, style)

	def setElementColour(self, element, colourElement):
		'Set the colour of an element. Translucency (alpha) may or may not be significant\nand this may depend on the platform. The alpha byte should commonly be 0xff for opaque.'
		self._send(2753, element, _rgba(colourElement))

	def getElementColour(self, element):
		'Get the colour of an element.'
		return _colour_alpha(self._send(2754, element))

	def resetElementColour(self, element):
		'Use the default or platform-defined colour for an element.'
		self._send(2755, element)

	def getElementIsSet(self, element):
		'Get whether an element has been set by SetElementColour.\nWhen false, a platform-defined or default colour is used.'
		return self._send(2756, element) != 0

	def getElementAllowsTranslucent(self, element):
		'Get whether an element supports translucency.'
		return self._send(2757, element) != 0

	def getElementBaseColour(self, element):
		'Get the colour of an element.'
		return _colour_alpha(self._send(2758, element))

	def setSelFore(self, useSetting, fore):
		'Set the foreground colour of the main and additional selections and whether to use this setting.'
		self._send(2067, useSetting, _rgb(fore))

	def setSelBack(self, useSetting, back):
		'Set the background colour of the main and additional selections and whether to use this setting.'
		self._send(2068, useSetting, _rgb(back))

	def getSelAlpha(self):
		'Get the alpha of the selection.'
		return self._send(2477)

	def setSelAlpha(self, alpha):
		'Set the alpha of the selection.'
		self._send(2478, alpha)

	def getSelEOLFilled(self):
		'Is the selection end of line filled?'
		return self._send(2479) != 0

	def setSelEOLFilled(self, filled):
		'Set the selection to have its end of line filled or not.'
		self._send(2480, filled)

	def getSelectionLayer(self):
		'Get the layer for drawing selections'
		return self._send(2762)

	def setSelectionLayer(self, layer):
		'Set the layer for drawing selections: either opaquely on base layer or translucently over text'
		self._send(2763, layer)

	def getCaretLineLayer(self):
		'Get the layer of the background of the line containing the caret.'
		return self._send(2764)

	def setCaretLineLayer(self, layer):
		'Set the layer of the background of the line containing the caret.'
		self._send(2765, layer)

	def getCaretLineHighlightSubLine(self):
		'Get only highlighting subline instead of whole line.'
		return self._send(2773) != 0

	def setCaretLineHighlightSubLine(self, subLine):
		'Set only highlighting subline instead of whole line.'
		self._send(2774, subLine)

	def setCaretFore(self, fore):
		'Set the foreground colour of the caret.'
		self._send(2069, _rgb(fore))

	def assignCmdKey(self, keyDefinition, sciCommand):
		'When key+modifier combination keyDefinition is pressed perform sciCommand.'
		self._send(2070, keyDefinition, sciCommand)

	def clearCmdKey(self, keyDefinition):
		'When key+modifier combination keyDefinition is pressed do nothing.'
		self._send(2071, keyDefinition)

	def clearAllCmdKeys(self):
		'Drop all key mappings.'
		self._send(2072)

	def setStylingEx(self, styles):
		'Set the styles for a segment of the document.'
		styles = _bytes(styles)
		return self._send(2073, len(styles), styles)

	def styleSetVisible(self, style, visible):
		'Set a style to be visible or not.'
		self._send(2074, style, visible)

	def getCaretPeriod(self):
		'Get the time in milliseconds that the caret is on and off.'
		return self._send(2075)

	def setCaretPeriod(self, periodMilliseconds):
		'Get the time in milliseconds that the caret is on and off. 0 = steady on.'
		self._send(2076, periodMilliseconds)

	def setWordChars(self, characters):
		'Set the set of characters making up words for when moving or selecting by word.\nFirst sets defaults like SetCharsDefault.'
		characters = _bytes(characters)
		self._send(2077, 0, characters)

	def setCharacterCategoryOptimization(self, countCharacters):
		'Set the number of characters to have directly indexed categories'
		self._send(2720, countCharacters)

	def getCharacterCategoryOptimization(self):
		'Get the number of characters to have directly indexed categories'
		return self._send(2721)

	def beginUndoAction(self):
		'Start a sequence of actions that is undone and redone as a unit.\nMay be nested.'
		self._send(2078)

	def endUndoAction(self):
		'End a sequence of actions that is undone and redone as a unit.'
		self._send(2079)

	def getUndoSequence(self):
		'Is an undo sequence active?'
		return self._send(2799)

	def getUndoActions(self):
		'How many undo actions are in the history?'
		return self._send(2790)

	def setUndoSavePoint(self, action):
		'Set action as the save point'
		self._send(2791, action)

	def getUndoSavePoint(self):
		'Which action is the save point?'
		return self._send(2792)

	def setUndoDetach(self, action):
		'Set action as the detach point'
		self._send(2793, action)

	def getUndoDetach(self):
		'Which action is the detach point?'
		return self._send(2794)

	def setUndoTentative(self, action):
		'Set action as the tentative point'
		self._send(2795, action)

	def getUndoTentative(self):
		'Which action is the tentative point?'
		return self._send(2796)

	def setUndoCurrent(self, action):
		'Set action as the current point'
		self._send(2797, action)

	def getUndoCurrent(self):
		'Which action is the current point?'
		return self._send(2798)

	def pushUndoActionType(self, type, pos):
		'Push one action onto undo history with no text'
		self._send(2800, type, pos)

	def changeLastUndoActionText(self, text):
		'Set the text and length of the most recently pushed action'
		text = _bytes(text)
		return self._send(2801, len(text), text)

	def getUndoActionType(self, action):
		'What is the type of an action?'
		return self._send(2802, action)

	def getUndoActionPosition(self, action):
		'What is the position of an action?'
		return self._send(2803, action)

	def getUndoActionText(self, action):
		'What is the text of an action?'
		return self._string(2804, action)

	def indicSetStyle(self, indicator, indicatorStyle):
		'Set an indicator to plain, squiggle or TT.'
		self._send(2080, indicator, indicatorStyle)

	def indicGetStyle(self, indicator):
		'Retrieve the style of an indicator.'
		return self._send(2081, indicator)

	def indicSetFore(self, indicator, fore):
		'Set the foreground colour of an indicator.'
		self._send(2082, indicator, _rgb(fore))

	def indicGetFore(self, indicator):
		'Retrieve the foreground colour of an indicator.'
		return _colour(self._send(2083, indicator))

	def indicSetUnder(self, indicator, under):
		'Set an indicator to draw under text or over(default).'
		self._send(2510, indicator, under)

	def indicGetUnder(self, indicator):
		'Retrieve whether indicator drawn under or over text.'
		return self._send(2511, indicator) != 0

	def indicSetHoverStyle(self, indicator, indicatorStyle):
		'Set a hover indicator to plain, squiggle or TT.'
		self._send(2680, indicator, indicatorStyle)

	def indicGetHoverStyle(self, indicator):
		'Retrieve the hover style of an indicator.'
		return self._send(2681, indicator)

	def indicSetHoverFore(self, indicator, fore):
		'Set the foreground hover colour of an indicator.'
		self._send(2682, indicator, _rgb(fore))

	def indicGetHoverFore(self, indicator):
		'Retrieve the foreground hover colour of an indicator.'
		return _colour(self._send(2683, indicator))

	def indicSetFlags(self, indicator, flags):
		'Set the attributes of an indicator.'
		self._send(2684, indicator, flags)

	def indicGetFlags(self, indicator):
		'Retrieve the attributes of an indicator.'
		return self._send(2685, indicator)

	def indicSetStrokeWidth(self, indicator, hundredths):
		'Set the stroke width of an indicator in hundredths of a pixel.'
		self._send(2751, indicator, hundredths)

	def indicGetStrokeWidth(self, indicator):
		'Retrieve the stroke width of an indicator.'
		return self._send(2752, indicator)

	def setWhitespaceFore(self, useSetting, fore):
		'Set the foreground colour of all whitespace and whether to use this setting.'
		self._send(2084, useSetting, _rgb(fore))

	def setWhitespaceBack(self, useSetting, back):
		'Set the background colour of all whitespace and whether to use this setting.'
		self._send(2085, useSetting, _rgb(back))

	def setWhitespaceSize(self, size):
		'Set the size of the dots used to mark space characters.'
		self._send(2086, size)

	def getWhitespaceSize(self):
		'Get the size of the dots used to mark space characters.'
		return self._send(2087)

	def setLineState(self, line, state):
		'Used to hold extra styling information for each line.'
		self._send(2092, line, state)

	def getLineState(self, line):
		'Retrieve the extra styling information for a line.'
		return self._send(2093, line)

	def getMaxLineState(self):
		'Retrieve the last line number that has line state.'
		return self._send(2094)

	def getCaretLineVisible(self):
		'Is the background of the line containing the caret in a different colour?'
		return self._send(2095) != 0

	def setCaretLineVisible(self, show):
		'Display the background of the line containing the caret in a different colour.'
		self._send(2096, show)

	def getCaretLineBack(self):
		'Get the colour of the background of the line containing the caret.'
		return _colour(self._send(2097))

	def setCaretLineBack(self, back):
		'Set the colour of the background of the line containing the caret.'
		self._send(2098, _rgb(back))

	def getCaretLineFrame(self):
		'Retrieve the caret line frame width.\nWidth = 0 means this option is disabled.'
		return self._send(2704)

	def setCaretLineFrame(self, width):
		'Display the caret line framed.\nSet width != 0 to enable this option and width = 0 to disable it.'
		self._send(2705, width)

	def styleSetChangeable(self, style, changeable):
		'Set a style to be changeable or not (read only).\nExperimental feature, currently buggy.'
		self._send(2099, style, changeable)

	def autoCShow(self, lengthEntered, itemList):
		'Display a auto-completion list.\nThe lengthEntered parameter indicates how many characters before\nthe caret should be used to provide context.'
		itemList = _bytes(itemList)
		self._send(2100, lengthEntered, itemList)

	def autoCCancel(self):
		'Remove the auto-completion list from the screen.'
		self._send(2101)

	def autoCActive(self):
		'Is there an auto-completion list visible?'
		return self._send(2102) != 0

	def autoCPosStart(self):
		'Retrieve the position of the caret when the auto-completion list was displayed.'
		return self._send(2103)

	def autoCComplete(self):
		'User has selected an item so remove the list and insert the selection.'
		self._send(2104)

	def autoCStops(self, characterSet):
		'Define a set of character that when typed cancel the auto-completion list.'
		characterSet = _bytes(characterSet)
		self._send(2105, 0, characterSet)

	def autoCSetSeparator(self, separatorCharacter):
		'Change the separator character in the string setting up an auto-completion list.\nDefault is space but can be changed if items contain space.'
		self._send(2106, separatorCharacter)

	def autoCGetSeparator(self):
		'Retrieve the auto-completion list separator character.'
		return self._send(2107)

	def autoCSelect(self, select):
		'Select the item in the auto-completion list that starts with a string.'
		select = _bytes(select)
		self._send(2108, 0, select)

	def autoCSetCancelAtStart(self, cancel):
		'Should the auto-completion list be cancelled if the user backspaces to a\nposition before where the box was created.'
		self._send(2110, cancel)

	def autoCGetCancelAtStart(self):
		'Retrieve whether auto-completion cancelled by backspacing before start.'
		return self._send(2111) != 0

	def autoCSetFillUps(self, characterSet):
		'Define a set of characters that when typed will cause the autocompletion to\nchoose the selected item.'
		characterSet = _bytes(characterSet)
		self._send(2112, 0, characterSet)

	def autoCSetChooseSingle(self, chooseSingle):
		'Should a single item auto-completion list automatically choose the item.'
		self._send(2113, chooseSingle)

	def autoCGetChooseSingle(self):
		'Retrieve whether a single item auto-completion list automatically choose the item.'
		return self._send(2114) != 0

	def autoCSetIgnoreCase(self, ignoreCase):
		'Set whether case is significant when performing auto-completion searches.'
		self._send(2115, ignoreCase)

	def autoCGetIgnoreCase(self):
		'Retrieve state of ignore case flag.'
		return self._send(2116) != 0

	def userListShow(self, listType, itemList):
		'Display a list of strings and send notification when user chooses one.'
		itemList = _bytes(itemList)
		self._send(2117, listType, itemList)

	def autoCSetAutoHide(self, autoHide):
		'Set whether or not autocompletion is hidden automatically when nothing matches.'
		self._send(2118, autoHide)

	def autoCGetAutoHide(self):
		'Retrieve whether or not autocompletion is hidden automatically when nothing matches.'
		return self._send(2119) != 0

	def autoCSetOptions(self, options):
		'Set autocompletion options.'
		self._send(2638, options)

	def autoCGetOptions(self):
		'Retrieve autocompletion options.'
		return self._send(2639)

	def autoCSetDropRestOfWord(self, dropRestOfWord):
		'Set whether or not autocompletion deletes any word characters\nafter the inserted text upon completion.'
		self._send(2270, dropRestOfWord)

	def autoCGetDropRestOfWord(self):
		'Retrieve whether or not autocompletion deletes any word characters\nafter the inserted text upon completion.'
		return self._send(2271) != 0

	def registerImage(self, type, xpmData):
		'Register an XPM image for use in autocompletion lists.'
		xpmData = _bytes(xpmData)
		self._send(2405, type, xpmData)

	def clearRegisteredImages(self):
		'Clear all the registered XPM images.'
		self._send(2408)

	def autoCGetTypeSeparator(self):
		'Retrieve the auto-completion list type-separator character.'
		return self._send(2285)

	def autoCSetTypeSeparator(self, separatorCharacter):
		"Change the type-separator character in the string setting up an auto-completion list.\nDefault is '?' but can be changed if items contain '?'."
		self._send(2286, separatorCharacter)

	def autoCSetMaxWidth(self, characterCount):
		'Set the maximum width, in characters, of auto-completion and user lists.\nSet to 0 to autosize to fit longest item, which is the default.'
		self._send(2208, characterCount)

	def autoCGetMaxWidth(self):
		'Get the maximum width, in characters, of auto-completion and user lists.'
		return self._send(2209)

	def autoCSetMaxHeight(self, rowCount):
		'Set the maximum height, in rows, of auto-completion and user lists.\nThe default is 5 rows.'
		self._send(2210, rowCount)

	def autoCGetMaxHeight(self):
		'Set the maximum height, in rows, of auto-completion and user lists.'
		return self._send(2211)

	def autoCSetStyle(self, style):
		'Set the style number used for auto-completion and user lists fonts.'
		self._send(2109, style)

	def autoCGetStyle(self):
		'Get the style number used for auto-completion and user lists fonts.'
		return self._send(2120)

	def autoCSetImageScale(self, scalePercent):
		'Set the scale factor in percent for auto-completion list images.'
		self._send(2815, scalePercent)

	def autoCGetImageScale(self):
		'Get the scale factor in percent for auto-completion list images.'
		return self._send(2816)

	def setIndent(self, indentSize):
		'Set the number of spaces used for one level of indentation.'
		self._send(2122, indentSize)

	def getIndent(self):
		'Retrieve indentation size.'
		return self._send(2123)

	def setUseTabs(self, useTabs):
		'Indentation will only use space characters if useTabs is false, otherwise\nit will use a combination of tabs and spaces.'
		self._send(2124, useTabs)

	def getUseTabs(self):
		'Retrieve whether tabs will be used in indentation.'
		return self._send(2125) != 0

	def setLineIndentation(self, line, indentation):
		'Change the indentation of a line to a number of columns.'
		self._send(2126, line, indentation)

	def getLineIndentation(self, line):
		'Retrieve the number of columns that a line is indented.'
		return self._send(2127, line)

	def getLineIndentPosition(self, line):
		'Retrieve the position before the first non indentation character on a line.'
		return self._send(2128, line)

	def getColumn(self, pos):
		'Retrieve the column number of a position, taking tab width into account.'
		return self._send(2129, pos)

	def countCharacters(self, start, end):
		'Count characters between two positions.'
		return self._send(2633, start, end)

	def countCodeUnits(self, start, end):
		'Count code units between two positions.'
		return self._send(2715, start, end)

	def setHScrollBar(self, visible):
		'Show or hide the horizontal scroll bar.'
		self._send(2130, visible)

	def getHScrollBar(self):
		'Is the horizontal scroll bar visible?'
		return self._send(2131) != 0

	def setIndentationGuides(self, indentView):
		'Show or hide indentation guides.'
		self._send(2132, indentView)

	def getIndentationGuides(self):
		'Are the indentation guides visible?'
		return self._send(2133)

	def setHighlightGuide(self, column):
		'Set the highlighted indentation guide column.\n0 = no highlighted guide.'
		self._send(2134, column)

	def getHighlightGuide(self):
		'Get the highlighted indentation guide column.'
		return self._send(2135)

	def getLineEndPosition(self, line):
		'Get the position after the last visible characters on a line.'
		return self._send(2136, line)

	def getCodePage(self):
		'Get the code page used to interpret the bytes of the document as characters.'
		return self._send(2137)

	def getCaretFore(self):
		'Get the foreground colour of the caret.'
		return _colour(self._send(2138))

	def getReadOnly(self):
		'In read-only mode?'
		return self._send(2140) != 0

	def setCurrentPos(self, caret):
		'Sets the position of the caret.'
		self._send(2141, caret)

	def setSelectionStart(self, anchor):
		'Sets the position that starts the selection - this becomes the anchor.'
		self._send(2142, anchor)

	def getSelectionStart(self):
		'Returns the position at the start of the selection.'
		return self._send(2143)

	def setSelectionEnd(self, caret):
		'Sets the position that ends the selection - this becomes the caret.'
		self._send(2144, caret)

	def getSelectionEnd(self):
		'Returns the position at the end of the selection.'
		return self._send(2145)

	def setEmptySelection(self, caret):
		'Set caret to a position, while removing any existing selection.'
		self._send(2556, caret)

	def setPrintMagnification(self, magnification):
		'Sets the print magnification added to the point size of each style for printing.'
		self._send(2146, magnification)

	def getPrintMagnification(self):
		'Returns the print magnification.'
		return self._send(2147)

	def setPrintColourMode(self, mode):
		'Modify colours when printing for clearer printed text.'
		self._send(2148, mode)

	def getPrintColourMode(self):
		'Returns the print colour mode.'
		return self._send(2149)

	def setChangeHistory(self, changeHistory):
		'Enable or disable change history.'
		self._send(2780, changeHistory)

	def getChangeHistory(self):
		'Report change history status.'
		return self._send(2781)

	def setUndoSelectionHistory(self, undoSelectionHistory):
		'Enable or disable undo selection history.'
		self._send(2782, undoSelectionHistory)

	def getUndoSelectionHistory(self):
		'Report undo selection history status.'
		return self._send(2783)

	def setSelectionSerialized(self, selectionString):
		'Set selection from serialized form.'
		selectionString = _bytes(selectionString)
		self._send(2784, 0, selectionString)

	def getSelectionSerialized(self):
		'Retrieve serialized form of selection.'
		return self._string(2785, 0)

	def getFirstVisibleLine(self):
		'Retrieve the display line at the top of the display.'
		return self._send(2152)

	def getLineCount(self):
		'Returns the number of lines in the document. There is always at least one.'
		return self._send(2154)

	def allocateLines(self, lines):
		'Enlarge the number of lines allocated.'
		self._send(2089, lines)

	def setMarginLeft(self, pixelWidth):
		'Sets the size in pixels of the left margin.'
		self._send(2155, 0, pixelWidth)

	def getMarginLeft(self):
		'Returns the size in pixels of the left margin.'
		return self._send(2156)

	def setMarginRight(self, pixelWidth):
		'Sets the size in pixels of the right margin.'
		self._send(2157, 0, pixelWidth)

	def getMarginRight(self):
		'Returns the size in pixels of the right margin.'
		return self._send(2158)

	def getModify(self):
		'Is the document different from when it was last saved?'
		return self._send(2159) != 0

	def setSel(self, anchor, caret):
		'Select a range of text.'
		self._send(2160, anchor, caret)

	def getSelText(self):
		'Retrieve the selected text.\nReturn the length of the text.\nResult is NUL-terminated.'
		return self._string(2161, 0)

	def hideSelection(self, hide):
		'Draw the selection either highlighted or in normal (non-highlighted) style.'
		self._send(2163, hide)

	def getSelectionHidden(self):
		'Is the selection visible or hidden?'
		return self._send(2088) != 0

	def pointXFromPosition(self, pos):
		'Retrieve the x value of the point in the window where a position is displayed.'
		return self._send(2164, 0, pos)

	def pointYFromPosition(self, pos):
		'Retrieve the y value of the point in the window where a position is displayed.'
		return self._send(2165, 0, pos)

	def lineFromPosition(self, pos):
		'Retrieve the line containing a position.'
		return self._send(2166, pos)

	def positionFromLine(self, line):
		'Retrieve the position at the start of a line.'
		return self._send(2167, line)

	def lineScroll(self, columns, lines):
		'Scroll horizontally and vertically.'
		self._send(2168, columns, lines)

	def scrollVertical(self, docLine, subLine):
		'Scroll vertically with allowance for wrapping.'
		self._send(2817, docLine, subLine)

	def scrollCaret(self):
		'Ensure the caret is visible.'
		self._send(2169)

	def scrollRange(self, secondary, primary):
		'Scroll the argument positions and the range between them into view giving\npriority to the primary position then the secondary position.\nThis may be used to make a search match visible.'
		self._send(2569, secondary, primary)

	def replaceSel(self, text):
		'Replace the selected text with the argument text.'
		text = _bytes(text)
		self._send(2170, 0, text)

	def setReadOnly(self, readOnly):
		'Set to read only or read write.'
		self._send(2171, readOnly)

	def null(self):
		'Null operation.'
		self._send(2172)

	def canPaste(self):
		'Will a paste succeed?'
		return self._send(2173) != 0

	def canUndo(self):
		'Are there any undoable actions in the undo history?'
		return self._send(2174) != 0

	def emptyUndoBuffer(self):
		'Delete the undo history.'
		self._send(2175)

	def undo(self):
		'Undo one action in the undo history.'
		self._send(2176)

	def cut(self):
		'Cut the selection to the clipboard.'
		self._send(2177)

	def copy(self):
		'Copy the selection to the clipboard.'
		self._send(2178)

	def paste(self):
		'Paste the contents of the clipboard into the document replacing the selection.'
		self._send(2179)

	def clear(self):
		'Clear the selection.'
		self._send(2180)

	def setText(self, text):
		'Replace the contents of the document with the argument text.'
		text = _bytes(text)
		self._send(2181, 0, text)

	def getTextLength(self):
		'Retrieve the number of characters in the document.'
		return self._send(2183)

	def getDirectFunction(self):
		'Retrieve a pointer to a function that processes messages for this Scintilla.'
		return self._send(2184)

	def getDirectStatusFunction(self):
		'Retrieve a pointer to a function that processes messages for this Scintilla and returns status.'
		return self._send(2772)

	def getDirectPointer(self):
		'Retrieve a pointer value to use as the first argument when calling\nthe function returned by GetDirectFunction.'
		return self._send(2185)

	def setOvertype(self, overType):
		'Set to overtype (true) or insert mode.'
		self._send(2186, overType)

	def getOvertype(self):
		'Returns true if overtype mode is active otherwise false is returned.'
		return self._send(2187) != 0

	def setCaretWidth(self, pixelWidth):
		'Set the width of the insert mode caret.'
		self._send(2188, pixelWidth)

	def getCaretWidth(self):
		'Returns the width of the insert mode caret.'
		return self._send(2189)

	def setTargetStart(self, start):
		'Sets the position that starts the target which is used for updating the\ndocument without affecting the scroll position.'
		self._send(2190, start)

	def getTargetStart(self):
		'Get the position that starts the target.'
		return self._send(2191)

	def setTargetStartVirtualSpace(self, space):
		'Sets the virtual space of the target start'
		self._send(2728, space)

	def getTargetStartVirtualSpace(self):
		'Get the virtual space of the target start'
		return self._send(2729)

	def setTargetEnd(self, end):
		'Sets the position that ends the target which is used for updating the\ndocument without affecting the scroll position.'
		self._send(2192, end)

	def getTargetEnd(self):
		'Get the position that ends the target.'
		return self._send(2193)

	def setTargetEndVirtualSpace(self, space):
		'Sets the virtual space of the target end'
		self._send(2730, space)

	def getTargetEndVirtualSpace(self):
		'Get the virtual space of the target end'
		return self._send(2731)

	def setTargetRange(self, start, end):
		'Sets both the start and end of the target in one call.'
		self._send(2686, start, end)

	def getTargetText(self):
		'Retrieve the text in the target.'
		return self._string(2687, 0)

	def targetFromSelection(self):
		'Make the target range start and end be the same as the selection range start and end.'
		self._send(2287)

	def targetWholeDocument(self):
		'Sets the target to the whole document.'
		self._send(2690)

	def replaceTarget(self, text):
		'Replace the target text with the argument text.\nText is counted so it can contain NULs.\nReturns the length of the replacement text.'
		text = _bytes(text)
		return self._send(2194, len(text), text)

	def replaceTargetRE(self, text):
		'Replace the target text with the argument text after \\d processing.\nText is counted so it can contain NULs.\nLooks for \\d where d is between 1 and 9 and replaces these with the strings\nmatched in the last search operation which were surrounded by \\( and \\).\nReturns the length of the replacement text including any change\ncaused by processing the \\d patterns.'
		text = _bytes(text)
		return self._send(2195, len(text), text)

	def replaceTargetMinimal(self, text):
		'Replace the target text with the argument text but ignore prefix and suffix that\nare the same as current.'
		text = _bytes(text)
		return self._send(2779, len(text), text)

	def setSearchFlags(self, searchFlags):
		'Set the search flags used by SearchInTarget.'
		self._send(2198, searchFlags)

	def getSearchFlags(self):
		'Get the search flags used by SearchInTarget.'
		return self._send(2199)

	def callTipShow(self, pos, definition):
		'Show a call tip containing a definition near position pos.'
		definition = _bytes(definition)
		self._send(2200, pos, definition)

	def callTipCancel(self):
		'Remove the call tip from the screen.'
		self._send(2201)

	def callTipActive(self):
		'Is there an active call tip?'
		return self._send(2202) != 0

	def callTipPosStart(self):
		'Retrieve the position where the caret was before displaying the call tip.'
		return self._send(2203)

	def callTipSetPosStart(self, posStart):
		'Set the start position in order to change when backspacing removes the calltip.'
		self._send(2214, posStart)

	def callTipSetHlt(self, highlightStart, highlightEnd):
		'Highlight a segment of the definition.'
		self._send(2204, highlightStart, highlightEnd)

	def callTipSetBack(self, back):
		'Set the background colour for the call tip.'
		self._send(2205, _rgb(back))

	def callTipSetFore(self, fore):
		'Set the foreground colour for the call tip.'
		self._send(2206, _rgb(fore))

	def callTipSetForeHlt(self, fore):
		'Set the foreground colour for the highlighted part of the call tip.'
		self._send(2207, _rgb(fore))

	def callTipUseStyle(self, tabSize):
		'Enable use of STYLE_CALLTIP and set call tip tab size in pixels.'
		self._send(2212, tabSize)

	def callTipSetPosition(self, above):
		'Set position of calltip, above or below text.'
		self._send(2213, above)

	def visibleFromDocLine(self, docLine):
		'Find the display line of a document line taking hidden lines into account.'
		return self._send(2220, docLine)

	def docLineFromVisible(self, displayLine):
		'Find the document line of a display line taking hidden lines into account.'
		return self._send(2221, displayLine)

	def wrapCount(self, docLine):
		'The number of display lines needed to wrap a document line'
		return self._send(2235, docLine)

	def setFoldLevel(self, line, level):
		'Set the fold level of a line.\nThis encodes an integer level along with flags indicating whether the\nline is a header and whether it is effectively white space.'
		self._send(2222, line, level)

	def getFoldLevel(self, line):
		'Retrieve the fold level of a line.'
		return self._send(2223, line)

	def getLastChild(self, line, level):
		'Find the last child line of a header line.'
		return self._send(2224, line, level)

	def getFoldParent(self, line):
		'Find the parent line of a child line.'
		return self._send(2225, line)

	def showLines(self, lineStart, lineEnd):
		'Make a range of lines visible.'
		self._send(2226, lineStart, lineEnd)

	def hideLines(self, lineStart, lineEnd):
		'Make a range of lines invisible.'
		self._send(2227, lineStart, lineEnd)

	def getLineVisible(self, line):
		'Is a line visible?'
		return self._send(2228, line) != 0

	def getAllLinesVisible(self):
		'Are all lines visible?'
		return self._send(2236) != 0

	def setFoldExpanded(self, line, expanded):
		'Show the children of a header line.'
		self._send(2229, line, expanded)

	def getFoldExpanded(self, line):
		'Is a header line expanded?'
		return self._send(2230, line) != 0

	def toggleFold(self, line):
		'Switch a header line between expanded and contracted.'
		self._send(2231, line)

	def toggleFoldShowText(self, line, text):
		'Switch a header line between expanded and contracted and show some text after the line.'
		text = _bytes(text)
		self._send(2700, line, text)

	def foldDisplayTextSetStyle(self, style):
		'Set the style of fold display text.'
		self._send(2701, style)

	def foldDisplayTextGetStyle(self):
		'Get the style of fold display text.'
		return self._send(2707)

	def setDefaultFoldDisplayText(self, text):
		'Set the default fold display text.'
		text = _bytes(text)
		self._send(2722, 0, text)

	def getDefaultFoldDisplayText(self):
		'Get the default fold display text.'
		return self._string(2723, 0)

	def foldLine(self, line, action):
		'Expand or contract a fold header.'
		self._send(2237, line, action)

	def foldChildren(self, line, action):
		'Expand or contract a fold header and its children.'
		self._send(2238, line, action)

	def expandChildren(self, line, level):
		"Expand a fold header and all children. Use the level argument instead of the line's current level."
		self._send(2239, line, level)

	def foldAll(self, action):
		'Expand or contract all fold headers.'
		self._send(2662, action)

	def ensureVisible(self, line):
		'Ensure a particular line is visible by expanding any header line hiding it.'
		self._send(2232, line)

	def setAutomaticFold(self, automaticFold):
		'Set automatic folding behaviours.'
		self._send(2663, automaticFold)

	def getAutomaticFold(self):
		'Get automatic folding behaviours.'
		return self._send(2664)

	def setFoldFlags(self, flags):
		'Set some style options for folding.'
		self._send(2233, flags)

	def ensureVisibleEnforcePolicy(self, line):
		'Ensure a particular line is visible by expanding any header line hiding it.\nUse the currently set visibility policy to determine which range to display.'
		self._send(2234, line)

	def setTabIndents(self, tabIndents):
		'Sets whether a tab pressed when caret is within indentation indents.'
		self._send(2260, tabIndents)

	def getTabIndents(self):
		'Does a tab pressed when caret is within indentation indent?'
		return self._send(2261) != 0

	def setBackSpaceUnIndents(self, bsUnIndents):
		'Sets whether a backspace pressed when caret is within indentation unindents.'
		self._send(2262, bsUnIndents)

	def getBackSpaceUnIndents(self):
		'Does a backspace pressed when caret is within indentation unindent?'
		return self._send(2263) != 0

	def setMouseDwellTime(self, periodMilliseconds):
		'Sets the time the mouse must sit still to generate a mouse dwell event.'
		self._send(2264, periodMilliseconds)

	def getMouseDwellTime(self):
		'Retrieve the time the mouse must sit still to generate a mouse dwell event.'
		return self._send(2265)

	def wordStartPosition(self, pos, onlyWordCharacters):
		'Get position of start of word.'
		return self._send(2266, pos, onlyWordCharacters)

	def wordEndPosition(self, pos, onlyWordCharacters):
		'Get position of end of word.'
		return self._send(2267, pos, onlyWordCharacters)

	def isRangeWord(self, start, end):
		'Is the range start..end considered a word?'
		return self._send(2691, start, end) != 0

	def setIdleStyling(self, idleStyling):
		'Sets limits to idle styling.'
		self._send(2692, idleStyling)

	def getIdleStyling(self):
		'Retrieve the limits to idle styling.'
		return self._send(2693)

	def setWrapMode(self, wrapMode):
		'Sets whether text is word wrapped.'
		self._send(2268, wrapMode)

	def getWrapMode(self):
		'Retrieve whether text is word wrapped.'
		return self._send(2269)

	def setWrapVisualFlags(self, wrapVisualFlags):
		'Set the display mode of visual flags for wrapped lines.'
		self._send(2460, wrapVisualFlags)

	def getWrapVisualFlags(self):
		'Retrive the display mode of visual flags for wrapped lines.'
		return self._send(2461)

	def setWrapVisualFlagsLocation(self, wrapVisualFlagsLocation):
		'Set the location of visual flags for wrapped lines.'
		self._send(2462, wrapVisualFlagsLocation)

	def getWrapVisualFlagsLocation(self):
		'Retrive the location of visual flags for wrapped lines.'
		return self._send(2463)

	def setWrapStartIndent(self, indent):
		'Set the start indent for wrapped lines.'
		self._send(2464, indent)

	def getWrapStartIndent(self):
		'Retrive the start indent for wrapped lines.'
		return self._send(2465)

	def setWrapIndentMode(self, wrapIndentMode):
		'Sets how wrapped sublines are placed. Default is fixed.'
		self._send(2472, wrapIndentMode)

	def getWrapIndentMode(self):
		'Retrieve how wrapped sublines are placed. Default is fixed.'
		return self._send(2473)

	def setLayoutCache(self, cacheMode):
		'Sets the degree of caching of layout information.'
		self._send(2272, cacheMode)

	def getLayoutCache(self):
		'Retrieve the degree of caching of layout information.'
		return self._send(2273)

	def setScrollWidth(self, pixelWidth):
		'Sets the document width assumed for scrolling.'
		self._send(2274, pixelWidth)

	def getScrollWidth(self):
		'Retrieve the document width assumed for scrolling.'
		return self._send(2275)

	def setScrollWidthTracking(self, tracking):
		'Sets whether the maximum width line displayed is used to set scroll width.'
		self._send(2516, tracking)

	def getScrollWidthTracking(self):
		'Retrieve whether the scroll width tracks wide lines.'
		return self._send(2517) != 0

	def textWidth(self, style, text):
		'Measure the pixel width of some text in a particular style.\nNUL terminated text argument.\nDoes not handle tab or control characters.'
		text = _bytes(text)
		return self._send(2276, style, text)

	def setEndAtLastLine(self, endAtLastLine):
		'Sets the scroll range so that maximum scroll position has\nthe last line at the bottom of the view (default).\nSetting this to false allows scrolling one page below the last line.'
		self._send(2277, endAtLastLine)

	def getEndAtLastLine(self):
		'Retrieve whether the maximum scroll position has the last\nline at the bottom of the view.'
		return self._send(2278) != 0

	def textHeight(self, line):
		'Retrieve the height of a particular line of text in pixels.'
		return self._send(2279, line)

	def setVScrollBar(self, visible):
		'Show or hide the vertical scroll bar.'
		self._send(2280, visible)

	def getVScrollBar(self):
		'Is the vertical scroll bar visible?'
		return self._send(2281) != 0

	def appendText(self, text):
		'Append a string to the end of the document without changing the selection.'
		text = _bytes(text)
		return self._send(2282, len(text), text)

	def getPhasesDraw(self):
		'How many phases is drawing done in?'
		return self._send(2673)

	def setPhasesDraw(self, phases):
		'In one phase draw, text is drawn in a series of rectangular blocks with no overlap.\nIn two phase draw, text is drawn in a series of lines allowing runs to overlap horizontally.\nIn multiple phase draw, each element is drawn over the whole drawing area, allowing text\nto overlap from one line to the next.'
		self._send(2674, phases)

	def setFontQuality(self, fontQuality):
		'Choose the quality level for text from the FontQuality enumeration.'
		self._send(2611, fontQuality)

	def getFontQuality(self):
		'Retrieve the quality level for text.'
		return self._send(2612)

	def setFirstVisibleLine(self, displayLine):
		'Scroll so that a display line is at the top of the display.'
		self._send(2613, displayLine)

	def setMultiPaste(self, multiPaste):
		'Change the effect of pasting when there are multiple selections.'
		self._send(2614, multiPaste)

	def getMultiPaste(self):
		'Retrieve the effect of pasting when there are multiple selections.'
		return self._send(2615)

	def getTag(self, tagNumber):
		'Retrieve the value of a tag from a regular expression search.\nResult is NUL-terminated.'
		return self._string(2616, tagNumber)

	def linesJoin(self):
		'Join the lines in the target.'
		self._send(2288)

	def linesSplit(self, pixelWidth):
		'Split the lines in the target into lines that are less wide than pixelWidth\nwhere possible.'
		self._send(2289, pixelWidth)

	def setFoldMarginColour(self, useSetting, back):
		'Set one of the colours used as a chequerboard pattern in the fold margin'
		self._send(2290, useSetting, _rgb(back))

	def setFoldMarginHiColour(self, useSetting, fore):
		'Set the other colour used as a chequerboard pattern in the fold margin'
		self._send(2291, useSetting, _rgb(fore))

	def setAccessibility(self, accessibility):
		'Enable or disable accessibility.'
		self._send(2702, accessibility)

	def getAccessibility(self):
		'Report accessibility status.'
		return self._send(2703)

	def lineDown(self):
		'Move caret down one line.'
		self._send(2300)

	def lineDownExtend(self):
		'Move caret down one line extending selection to new caret position.'
		self._send(2301)

	def lineUp(self):
		'Move caret up one line.'
		self._send(2302)

	def lineUpExtend(self):
		'Move caret up one line extending selection to new caret position.'
		self._send(2303)

	def charLeft(self):
		'Move caret left one character.'
		self._send(2304)

	def charLeftExtend(self):
		'Move caret left one character extending selection to new caret position.'
		self._send(2305)

	def charRight(self):
		'Move caret right one character.'
		self._send(2306)

	def charRightExtend(self):
		'Move caret right one character extending selection to new caret position.'
		self._send(2307)

	def wordLeft(self):
		'Move caret left one word.'
		self._send(2308)

	def wordLeftExtend(self):
		'Move caret left one word extending selection to new caret position.'
		self._send(2309)

	def wordRight(self):
		'Move caret right one word.'
		self._send(2310)

	def wordRightExtend(self):
		'Move caret right one word extending selection to new caret position.'
		self._send(2311)

	def home(self):
		'Move caret to first position on line.'
		self._send(2312)

	def homeExtend(self):
		'Move caret to first position on line extending selection to new caret position.'
		self._send(2313)

	def lineEnd(self):
		'Move caret to last position on line.'
		self._send(2314)

	def lineEndExtend(self):
		'Move caret to last position on line extending selection to new caret position.'
		self._send(2315)

	def documentStart(self):
		'Move caret to first position in document.'
		self._send(2316)

	def documentStartExtend(self):
		'Move caret to first position in document extending selection to new caret position.'
		self._send(2317)

	def documentEnd(self):
		'Move caret to last position in document.'
		self._send(2318)

	def documentEndExtend(self):
		'Move caret to last position in document extending selection to new caret position.'
		self._send(2319)

	def pageUp(self):
		'Move caret one page up.'
		self._send(2320)

	def pageUpExtend(self):
		'Move caret one page up extending selection to new caret position.'
		self._send(2321)

	def pageDown(self):
		'Move caret one page down.'
		self._send(2322)

	def pageDownExtend(self):
		'Move caret one page down extending selection to new caret position.'
		self._send(2323)

	def editToggleOvertype(self):
		'Switch from insert to overtype mode or the reverse.'
		self._send(2324)

	def cancel(self):
		'Cancel any modes such as call tip or auto-completion list display.'
		self._send(2325)

	def deleteBack(self):
		'Delete the selection or if no selection, the character before the caret.'
		self._send(2326)

	def tab(self):
		'If selection is empty or all on one line replace the selection with a tab character.\nIf more than one line selected, indent the lines.'
		self._send(2327)

	def lineIndent(self):
		'Indent the current and selected lines.'
		self._send(2813)

	def backTab(self):
		'If selection is empty or all on one line dedent the line if caret is at start, else move caret.\nIf more than one line selected, dedent the lines.'
		self._send(2328)

	def lineDedent(self):
		'Dedent the current and selected lines.'
		self._send(2814)

	def newLine(self):
		'Insert a new line, may use a CRLF, CR or LF depending on EOL mode.'
		self._send(2329)

	def formFeed(self):
		'Insert a Form Feed character.'
		self._send(2330)

	def vCHome(self):
		'Move caret to before first visible character on line.\nIf already there move to first character on line.'
		self._send(2331)

	def vCHomeExtend(self):
		'Like VCHome but extending selection to new caret position.'
		self._send(2332)

	def zoomIn(self):
		'Magnify the displayed text by increasing the sizes by 1 point.'
		self._send(2333)

	def zoomOut(self):
		'Make the displayed text smaller by decreasing the sizes by 1 point.'
		self._send(2334)

	def delWordLeft(self):
		'Delete the word to the left of the caret.'
		self._send(2335)

	def delWordRight(self):
		'Delete the word to the right of the caret.'
		self._send(2336)

	def delWordRightEnd(self):
		'Delete the word to the right of the caret, but not the trailing non-word characters.'
		self._send(2518)

	def lineCut(self):
		'Cut the line containing the caret.'
		self._send(2337)

	def lineDelete(self):
		'Delete the line containing the caret.'
		self._send(2338)

	def lineTranspose(self):
		'Switch the current line with the previous.'
		self._send(2339)

	def lineReverse(self):
		'Reverse order of selected lines.'
		self._send(2354)

	def lineDuplicate(self):
		'Duplicate the current line.'
		self._send(2404)

	def lowerCase(self):
		'Transform the selection to lower case.'
		self._send(2340)

	def upperCase(self):
		'Transform the selection to upper case.'
		self._send(2341)

	def lineScrollDown(self):
		'Scroll the document down, keeping the caret visible.'
		self._send(2342)

	def lineScrollUp(self):
		'Scroll the document up, keeping the caret visible.'
		self._send(2343)

	def deleteBackNotLine(self):
		'Delete the selection or if no selection, the character before the caret.\nWill not delete the character before at the start of a line.'
		self._send(2344)

	def homeDisplay(self):
		'Move caret to first position on display line.'
		self._send(2345)

	def homeDisplayExtend(self):
		'Move caret to first position on display line extending selection to\nnew caret position.'
		self._send(2346)

	def lineEndDisplay(self):
		'Move caret to last position on display line.'
		self._send(2347)

	def lineEndDisplayExtend(self):
		'Move caret to last position on display line extending selection to new\ncaret position.'
		self._send(2348)

	def homeWrap(self):
		'Like Home but when word-wrap is enabled goes first to start of display line\nHomeDisplay, then to start of document line Home.'
		self._send(2349)

	def homeWrapExtend(self):
		'Like HomeExtend but when word-wrap is enabled extends first to start of display line\nHomeDisplayExtend, then to start of document line HomeExtend.'
		self._send(2450)

	def lineEndWrap(self):
		'Like LineEnd but when word-wrap is enabled goes first to end of display line\nLineEndDisplay, then to start of document line LineEnd.'
		self._send(2451)

	def lineEndWrapExtend(self):
		'Like LineEndExtend but when word-wrap is enabled extends first to end of display line\nLineEndDisplayExtend, then to start of document line LineEndExtend.'
		self._send(2452)

	def vCHomeWrap(self):
		'Like VCHome but when word-wrap is enabled goes first to start of display line\nVCHomeDisplay, then behaves like VCHome.'
		self._send(2453)

	def vCHomeWrapExtend(self):
		'Like VCHomeExtend but when word-wrap is enabled extends first to start of display line\nVCHomeDisplayExtend, then behaves like VCHomeExtend.'
		self._send(2454)

	def lineCopy(self):
		'Copy the line containing the caret.'
		self._send(2455)

	def moveCaretInsideView(self):
		"Move the caret inside current view if it's not there already."
		self._send(2401)

	def lineLength(self, line):
		'How many characters are on a line, including end of line characters?'
		return self._send(2350, line)

	def braceHighlight(self, posA, posB):
		'Highlight the characters at two positions.'
		self._send(2351, posA, posB)

	def braceHighlightIndicator(self, useSetting, indicator):
		'Use specified indicator to highlight matching braces instead of changing their style.'
		self._send(2498, useSetting, indicator)

	def braceBadLight(self, pos):
		'Highlight the character at a position indicating there is no matching brace.'
		self._send(2352, pos)

	def braceBadLightIndicator(self, useSetting, indicator):
		'Use specified indicator to highlight non matching brace instead of changing its style.'
		self._send(2499, useSetting, indicator)

	def braceMatch(self, pos, maxReStyle):
		'Find the position of a matching brace or INVALID_POSITION if no match.\nThe maxReStyle must be 0 for now. It may be defined in a future release.'
		return self._send(2353, pos, maxReStyle)

	def braceMatchNext(self, pos, startPos):
		'Similar to BraceMatch, but matching starts at the explicit start position.'
		return self._send(2369, pos, startPos)

	def getViewEOL(self):
		'Are the end of line characters visible?'
		return self._send(2355) != 0

	def setViewEOL(self, visible):
		'Make the end of line characters visible or invisible.'
		self._send(2356, visible)

	def getDocPointer(self):
		'Retrieve a pointer to the document object.'
		return self._send(2357)

	def setModEventMask(self, eventMask):
		'Set which document modification events are sent to the container.'
		self._send(2359, eventMask)

	def getEdgeColumn(self):
		'Retrieve the column number which text should be kept within.'
		return self._send(2360)

	def setEdgeColumn(self, column):
		'Set the column number of the edge.\nIf text goes past the edge then it is highlighted.'
		self._send(2361, column)

	def getEdgeMode(self):
		'Retrieve the edge highlight mode.'
		return self._send(2362)

	def setEdgeMode(self, edgeMode):
		'The edge may be displayed by a line (EDGE_LINE/EDGE_MULTILINE) or by highlighting text that\ngoes beyond it (EDGE_BACKGROUND) or not displayed at all (EDGE_NONE).'
		self._send(2363, edgeMode)

	def getEdgeColour(self):
		'Retrieve the colour used in edge indication.'
		return _colour(self._send(2364))

	def setEdgeColour(self, edgeColour):
		'Change the colour used in edge indication.'
		self._send(2365, _rgb(edgeColour))

	def multiEdgeAddLine(self, column, edgeColour):
		'Add a new vertical edge to the view.'
		self._send(2694, column, _rgb(edgeColour))

	def multiEdgeClearAll(self):
		'Clear all vertical edges.'
		self._send(2695)

	def getMultiEdgeColumn(self, which):
		'Get multi edge positions.'
		return self._send(2749, which)

	def searchAnchor(self):
		'Sets the current caret position to be the search anchor.'
		self._send(2366)

	def searchNext(self, searchFlags, text):
		'Find some text starting at the search anchor.\nDoes not ensure the selection is visible.'
		text = _bytes(text)
		return self._send(2367, searchFlags, text)

	def searchPrev(self, searchFlags, text):
		'Find some text starting at the search anchor and moving backwards.\nDoes not ensure the selection is visible.'
		text = _bytes(text)
		return self._send(2368, searchFlags, text)

	def linesOnScreen(self):
		'Retrieves the number of lines completely visible.'
		return self._send(2370)

	def usePopUp(self, popUpMode):
		'Set whether a pop up menu is displayed automatically when the user presses\nthe wrong mouse button on certain areas.'
		self._send(2371, popUpMode)

	def selectionIsRectangle(self):
		'Is the selection rectangular? The alternative is the more common stream selection.'
		return self._send(2372) != 0

	def setZoom(self, zoomInPoints):
		'Set the zoom level. This number of points is added to the size of all fonts.\nIt may be positive to magnify or negative to reduce.'
		self._send(2373, zoomInPoints)

	def getZoom(self):
		'Retrieve the zoom level.'
		return self._send(2374)

	def createDocument(self, bytes, documentOptions):
		'Create a new document object.\nStarts with reference count of 1 and not selected into editor.'
		return self._send(2375, bytes, documentOptions)

	def addRefDocument(self, doc):
		'Extend life of document.'
		self._send(2376, 0, doc)

	def releaseDocument(self, doc):
		'Release a reference to the document, deleting document if it fades to black.'
		self._send(2377, 0, doc)

	def getDocumentOptions(self):
		'Get which document options are set.'
		return self._send(2379)

	def getModEventMask(self):
		'Get which document modification events are sent to the container.'
		return self._send(2378)

	def setCommandEvents(self, commandEvents):
		'Set whether command events are sent to the container.'
		self._send(2717, commandEvents)

	def getCommandEvents(self):
		'Get whether command events are sent to the container.'
		return self._send(2718) != 0

	def setFocus(self, focus):
		'Change internal focus flag.'
		self._send(2380, focus)

	def getFocus(self):
		'Get internal focus flag.'
		return self._send(2381) != 0

	def setStatus(self, status):
		'Change error status - 0 = OK.'
		self._send(2382, status)

	def getStatus(self):
		'Get error status.'
		return self._send(2383)

	def setMouseDownCaptures(self, captures):
		'Set whether the mouse is captured when its button is pressed.'
		self._send(2384, captures)

	def getMouseDownCaptures(self):
		'Get whether mouse gets captured.'
		return self._send(2385) != 0

	def setMouseWheelCaptures(self, captures):
		'Set whether the mouse wheel can be active outside the window.'
		self._send(2696, captures)

	def getMouseWheelCaptures(self):
		'Get whether mouse wheel can be active outside the window.'
		return self._send(2697) != 0

	def setCursor(self, cursorType):
		'Sets the cursor to one of the SC_CURSOR* values.'
		self._send(2386, cursorType)

	def getCursor(self):
		'Get cursor type.'
		return self._send(2387)

	def setControlCharSymbol(self, symbol):
		'Change the way control characters are displayed:\nIf symbol is < 32, keep the drawn way, else, use the given character.'
		self._send(2388, symbol)

	def getControlCharSymbol(self):
		'Get the way control characters are displayed.'
		return self._send(2389)

	def wordPartLeft(self):
		'Move to the previous change in capitalisation.'
		self._send(2390)

	def wordPartLeftExtend(self):
		'Move to the previous change in capitalisation extending selection\nto new caret position.'
		self._send(2391)

	def wordPartRight(self):
		'Move to the change next in capitalisation.'
		self._send(2392)

	def wordPartRightExtend(self):
		'Move to the next change in capitalisation extending selection\nto new caret position.'
		self._send(2393)

	def setVisiblePolicy(self, visiblePolicy, visibleSlop):
		'Set the way the display area is determined when a particular line\nis to be moved to by Find, FindNext, GotoLine, etc.'
		self._send(2394, visiblePolicy, visibleSlop)

	def delLineLeft(self):
		'Delete back from the current position to the start of the line.'
		self._send(2395)

	def delLineRight(self):
		'Delete forwards from the current position to the end of the line.'
		self._send(2396)

	def setXOffset(self, xOffset):
		'Set the xOffset (ie, horizontal scroll position).'
		self._send(2397, xOffset)

	def getXOffset(self):
		'Get the xOffset (ie, horizontal scroll position).'
		return self._send(2398)

	def chooseCaretX(self):
		'Set the last x chosen value to be the caret x position.'
		self._send(2399)

	def grabFocus(self):
		'Set the focus to this Scintilla widget.'
		self._send(2400)

	def setXCaretPolicy(self, caretPolicy, caretSlop):
		'Set the way the caret is kept visible when going sideways.\nThe exclusion zone is given in pixels.'
		self._send(2402, caretPolicy, caretSlop)

	def setYCaretPolicy(self, caretPolicy, caretSlop):
		'Set the way the line the caret is on is kept visible.\nThe exclusion zone is given in lines.'
		self._send(2403, caretPolicy, caretSlop)

	def setPrintWrapMode(self, wrapMode):
		'Set printing to line wrapped (SC_WRAP_WORD) or not line wrapped (SC_WRAP_NONE).'
		self._send(2406, wrapMode)

	def getPrintWrapMode(self):
		'Is printing line wrapped?'
		return self._send(2407)

	def setHotspotActiveFore(self, useSetting, fore):
		'Set a fore colour for active hotspots.'
		self._send(2410, useSetting, _rgb(fore))

	def getHotspotActiveFore(self):
		'Get the fore colour for active hotspots.'
		return _colour(self._send(2494))

	def setHotspotActiveBack(self, useSetting, back):
		'Set a back colour for active hotspots.'
		self._send(2411, useSetting, _rgb(back))

	def getHotspotActiveBack(self):
		'Get the back colour for active hotspots.'
		return _colour(self._send(2495))

	def setHotspotActiveUnderline(self, underline):
		'Enable / Disable underlining active hotspots.'
		self._send(2412, underline)

	def getHotspotActiveUnderline(self):
		'Get whether underlining for active hotspots.'
		return self._send(2496) != 0

	def setHotspotSingleLine(self, singleLine):
		"Limit hotspots to single line so hotspots on two lines don't merge."
		self._send(2421, singleLine)

	def getHotspotSingleLine(self):
		'Get the HotspotSingleLine property'
		return self._send(2497) != 0

	def paraDown(self):
		'Move caret down one paragraph (delimited by empty lines).'
		self._send(2413)

	def paraDownExtend(self):
		'Extend selection down one paragraph (delimited by empty lines).'
		self._send(2414)

	def paraUp(self):
		'Move caret up one paragraph (delimited by empty lines).'
		self._send(2415)

	def paraUpExtend(self):
		'Extend selection up one paragraph (delimited by empty lines).'
		self._send(2416)

	def positionBefore(self, pos):
		'Given a valid document position, return the previous position taking code\npage into account. Returns 0 if passed 0.'
		return self._send(2417, pos)

	def positionAfter(self, pos):
		'Given a valid document position, return the next position taking code\npage into account. Maximum value returned is the last position in the document.'
		return self._send(2418, pos)

	def positionRelative(self, pos, relative):
		'Given a valid document position, return a position that differs in a number\nof characters. Returned value is always between 0 and last position in document.'
		return self._send(2670, pos, relative)

	def positionRelativeCodeUnits(self, pos, relative):
		'Given a valid document position, return a position that differs in a number\nof UTF-16 code units. Returned value is always between 0 and last position in document.\nThe result may point half way (2 bytes) inside a non-BMP character.'
		return self._send(2716, pos, relative)

	def copyRange(self, start, end):
		'Copy a range of text to the clipboard. Positions are clipped into the document.'
		self._send(2419, start, end)

	def copyText(self, text):
		'Copy argument text to the clipboard.'
		text = _bytes(text)
		return self._send(2420, len(text), text)

	def setSelectionMode(self, selectionMode):
		'Set the selection mode to stream (SC_SEL_STREAM) or rectangular (SC_SEL_RECTANGLE/SC_SEL_THIN) or\nby lines (SC_SEL_LINES).'
		self._send(2422, selectionMode)

	def changeSelectionMode(self, selectionMode):
		'Set the selection mode to stream (SC_SEL_STREAM) or rectangular (SC_SEL_RECTANGLE/SC_SEL_THIN) or\nby lines (SC_SEL_LINES) without changing MoveExtendsSelection.'
		self._send(2659, selectionMode)

	def getSelectionMode(self):
		'Get the mode of the current selection.'
		return self._send(2423)

	def setMoveExtendsSelection(self, moveExtendsSelection):
		'Set whether or not regular caret moves will extend or reduce the selection.'
		self._send(2719, moveExtendsSelection)

	def getMoveExtendsSelection(self):
		'Get whether or not regular caret moves will extend or reduce the selection.'
		return self._send(2706) != 0

	def getLineSelStartPosition(self, line):
		'Retrieve the position of the start of the selection at the given line (INVALID_POSITION if no selection on this line).'
		return self._send(2424, line)

	def getLineSelEndPosition(self, line):
		'Retrieve the position of the end of the selection at the given line (INVALID_POSITION if no selection on this line).'
		return self._send(2425, line)

	def lineDownRectExtend(self):
		'Move caret down one line, extending rectangular selection to new caret position.'
		self._send(2426)

	def lineUpRectExtend(self):
		'Move caret up one line, extending rectangular selection to new caret position.'
		self._send(2427)

	def charLeftRectExtend(self):
		'Move caret left one character, extending rectangular selection to new caret position.'
		self._send(2428)

	def charRightRectExtend(self):
		'Move caret right one character, extending rectangular selection to new caret position.'
		self._send(2429)

	def homeRectExtend(self):
		'Move caret to first position on line, extending rectangular selection to new caret position.'
		self._send(2430)

	def vCHomeRectExtend(self):
		'Move caret to before first visible character on line.\nIf already there move to first character on line.\nIn either case, extend rectangular selection to new caret position.'
		self._send(2431)

	def lineEndRectExtend(self):
		'Move caret to last position on line, extending rectangular selection to new caret position.'
		self._send(2432)

	def pageUpRectExtend(self):
		'Move caret one page up, extending rectangular selection to new caret position.'
		self._send(2433)

	def pageDownRectExtend(self):
		'Move caret one page down, extending rectangular selection to new caret position.'
		self._send(2434)

	def stutteredPageUp(self):
		'Move caret to top of page, or one page up if already at top of page.'
		self._send(2435)

	def stutteredPageUpExtend(self):
		'Move caret to top of page, or one page up if already at top of page, extending selection to new caret position.'
		self._send(2436)

	def stutteredPageDown(self):
		'Move caret to bottom of page, or one page down if already at bottom of page.'
		self._send(2437)

	def stutteredPageDownExtend(self):
		'Move caret to bottom of page, or one page down if already at bottom of page, extending selection to new caret position.'
		self._send(2438)

	def wordLeftEnd(self):
		'Move caret left one word, position cursor at end of word.'
		self._send(2439)

	def wordLeftEndExtend(self):
		'Move caret left one word, position cursor at end of word, extending selection to new caret position.'
		self._send(2440)

	def wordRightEnd(self):
		'Move caret right one word, position cursor at end of word.'
		self._send(2441)

	def wordRightEndExtend(self):
		'Move caret right one word, position cursor at end of word, extending selection to new caret position.'
		self._send(2442)

	def setWhitespaceChars(self, characters):
		'Set the set of characters making up whitespace for when moving or selecting by word.\nShould be called after SetWordChars.'
		characters = _bytes(characters)
		self._send(2443, 0, characters)

	def getWhitespaceChars(self):
		'Get the set of characters making up whitespace for when moving or selecting by word.'
		return self._string(2647, 0)

	def setPunctuationChars(self, characters):
		'Set the set of characters making up punctuation characters\nShould be called after SetWordChars.'
		characters = _bytes(characters)
		self._send(2648, 0, characters)

	def getPunctuationChars(self):
		'Get the set of characters making up punctuation characters'
		return self._string(2649, 0)

	def setCharsDefault(self):
		'Reset the set of characters for whitespace and word characters to the defaults.'
		self._send(2444)

	def autoCGetCurrent(self):
		'Get currently selected item position in the auto-completion list'
		return self._send(2445)

	def autoCGetCurrentText(self):
		'Get currently selected item text in the auto-completion list\nReturns the length of the item text\nResult is NUL-terminated.'
		return self._string(2610, 0)

	def autoCSetCaseInsensitiveBehaviour(self, behaviour):
		'Set auto-completion case insensitive behaviour to either prefer case-sensitive matches or have no preference.'
		self._send(2634, behaviour)

	def autoCGetCaseInsensitiveBehaviour(self):
		'Get auto-completion case insensitive behaviour.'
		return self._send(2635)

	def autoCSetMulti(self, multi):
		'Change the effect of autocompleting when there are multiple selections.'
		self._send(2636, multi)

	def autoCGetMulti(self):
		'Retrieve the effect of autocompleting when there are multiple selections.'
		return self._send(2637)

	def autoCSetOrder(self, order):
		'Set the way autocompletion lists are ordered.'
		self._send(2660, order)

	def autoCGetOrder(self):
		'Get the way autocompletion lists are ordered.'
		return self._send(2661)

	def allocate(self, bytes):
		'Enlarge the document to a particular size of text bytes.'
		self._send(2446, bytes)

	def targetAsUTF8(self):
		'Returns the target converted to UTF8.\nReturn the length in bytes.'
		return self._string(2447, 0)

	def setLengthForEncode(self, bytes):
		'Set the length of the utf8 argument for calling EncodedFromUTF8.\nSet to -1 and the string will be measured to the first nul.'
		self._send(2448, bytes)

	def encodedFromUTF8(self, utf8):
		'Translates a UTF8 string into the document encoding.\nReturn the length of the result in bytes.\nOn error return 0.'
		utf8 = _bytes(utf8)
		return self._string(2449, utf8)

	def findColumn(self, line, column):
		'Find the position of a column on a line taking into account tabs and\nmulti-byte characters. If beyond end of line, return line end position.'
		return self._send(2456, line, column)

	def getCaretSticky(self):
		'Can the caret preferred x position only be changed by explicit movement commands?'
		return self._send(2457)

	def setCaretSticky(self, useCaretStickyBehaviour):
		'Stop the caret preferred x position changing when the user types.'
		self._send(2458, useCaretStickyBehaviour)

	def toggleCaretSticky(self):
		'Switch between sticky and non-sticky: meant to be bound to a key.'
		self._send(2459)

	def setPasteConvertEndings(self, convert):
		'Enable/Disable convert-on-paste for line endings'
		self._send(2467, convert)

	def getPasteConvertEndings(self):
		'Get convert-on-paste setting'
		return self._send(2468) != 0

	def replaceRectangular(self, text):
		'Replace the selection with text like a rectangular paste.'
		text = _bytes(text)
		return self._send(2771, len(text), text)

	def selectionDuplicate(self):
		'Duplicate the selection. If selection empty duplicate the line containing the caret.'
		self._send(2469)

	def setCaretLineBackAlpha(self, alpha):
		'Set background alpha of the caret line.'
		self._send(2470, alpha)

	def getCaretLineBackAlpha(self):
		'Get the background alpha of the caret line.'
		return self._send(2471)

	def setCaretStyle(self, caretStyle):
		'Set the style of the caret to be drawn.'
		self._send(2512, caretStyle)

	def getCaretStyle(self):
		'Returns the current style of the caret.'
		return self._send(2513)

	def setIndicatorCurrent(self, indicator):
		'Set the indicator used for IndicatorFillRange and IndicatorClearRange'
		self._send(2500, indicator)

	def getIndicatorCurrent(self):
		'Get the current indicator'
		return self._send(2501)

	def setIndicatorValue(self, value):
		'Set the value used for IndicatorFillRange'
		self._send(2502, value)

	def getIndicatorValue(self):
		'Get the current indicator value'
		return self._send(2503)

	def indicatorFillRange(self, start, lengthFill):
		'Turn a indicator on over a range.'
		self._send(2504, start, lengthFill)

	def indicatorClearRange(self, start, lengthClear):
		'Turn a indicator off over a range.'
		self._send(2505, start, lengthClear)

	def indicatorAllOnFor(self, pos):
		'Are any indicators present at pos?'
		return self._send(2506, pos)

	def indicatorValueAt(self, indicator, pos):
		'What value does a particular indicator have at a position?'
		return self._send(2507, indicator, pos)

	def indicatorStart(self, indicator, pos):
		'Where does a particular indicator start?'
		return self._send(2508, indicator, pos)

	def indicatorEnd(self, indicator, pos):
		'Where does a particular indicator end?'
		return self._send(2509, indicator, pos)

	def setPositionCache(self, size):
		'Set number of entries in position cache'
		self._send(2514, size)

	def getPositionCache(self):
		'How many entries are allocated to the position cache?'
		return self._send(2515)

	def setLayoutThreads(self, threads):
		'Set maximum number of threads used for layout'
		self._send(2775, threads)

	def getLayoutThreads(self):
		'Get maximum number of threads used for layout'
		return self._send(2776)

	def copyAllowLine(self):
		'Copy the selection, if selection empty copy the line with the caret'
		self._send(2519)

	def cutAllowLine(self):
		'Cut the selection, if selection empty cut the line with the caret'
		self._send(2810)

	def setCopySeparator(self, separator):
		'Set the string to separate parts when copying a multiple selection.'
		separator = _bytes(separator)
		self._send(2811, 0, separator)

	def getCopySeparator(self):
		'Get the string to separate parts when copying a multiple selection.'
		return self._string(2812, 0)

	def getGapPosition(self):
		'Return a position which, to avoid performance costs, should not be within\nthe range of a call to GetRangePointer.'
		return self._send(2644)

	def indicSetAlpha(self, indicator, alpha):
		'Set the alpha fill colour of the given indicator.'
		self._send(2523, indicator, alpha)

	def indicGetAlpha(self, indicator):
		'Get the alpha fill colour of the given indicator.'
		return self._send(2524, indicator)

	def indicSetOutlineAlpha(self, indicator, alpha):
		'Set the alpha outline colour of the given indicator.'
		self._send(2558, indicator, alpha)

	def indicGetOutlineAlpha(self, indicator):
		'Get the alpha outline colour of the given indicator.'
		return self._send(2559, indicator)

	def setExtraAscent(self, extraAscent):
		'Set extra ascent for each line'
		self._send(2525, extraAscent)

	def getExtraAscent(self):
		'Get extra ascent for each line'
		return self._send(2526)

	def setExtraDescent(self, extraDescent):
		'Set extra descent for each line'
		self._send(2527, extraDescent)

	def getExtraDescent(self):
		'Get extra descent for each line'
		return self._send(2528)

	def markerSymbolDefined(self, markerNumber):
		'Which symbol was defined for markerNumber with MarkerDefine'
		return self._send(2529, markerNumber)

	def marginSetText(self, line, text):
		'Set the text in the text margin for a line'
		text = _bytes(text)
		self._send(2530, line, text)

	def marginGetText(self, line):
		'Get the text in the text margin for a line'
		return self._string(2531, line)

	def marginSetStyle(self, line, style):
		'Set the style number for the text margin for a line'
		self._send(2532, line, style)

	def marginGetStyle(self, line):
		'Get the style number for the text margin for a line'
		return self._send(2533, line)

	def marginSetStyles(self, line, styles):
		'Set the style in the text margin for a line'
		styles = _bytes(styles)
		self._send(2534, line, styles)

	def marginGetStyles(self, line):
		'Get the styles in the text margin for a line'
		return self._string(2535, line)

	def marginTextClearAll(self):
		'Clear the margin text on all lines'
		self._send(2536)

	def marginSetStyleOffset(self, style):
		'Get the start of the range of style numbers used for margin text'
		self._send(2537, style)

	def marginGetStyleOffset(self):
		'Get the start of the range of style numbers used for margin text'
		return self._send(2538)

	def setMarginOptions(self, marginOptions):
		'Set the margin options.'
		self._send(2539, marginOptions)

	def getMarginOptions(self):
		'Get the margin options.'
		return self._send(2557)

	def annotationGetText(self, line):
		'Get the annotation text for a line'
		return self._string(2541, line)

	def annotationSetStyle(self, line, style):
		'Set the style number for the annotations for a line'
		self._send(2542, line, style)

	def annotationGetStyle(self, line):
		'Get the style number for the annotations for a line'
		return self._send(2543, line)

	def annotationSetStyles(self, line, styles):
		'Set the annotation styles for a line'
		styles = _bytes(styles)
		self._send(2544, line, styles)

	def annotationGetStyles(self, line):
		'Get the annotation styles for a line'
		return self._string(2545, line)

	def annotationGetLines(self, line):
		'Get the number of annotation lines for a line'
		return self._send(2546, line)

	def annotationClearAll(self):
		'Clear the annotations from all lines'
		self._send(2547)

	def annotationSetVisible(self, visible):
		'Set the visibility for the annotations for a view'
		self._send(2548, visible)

	def annotationGetVisible(self):
		'Get the visibility for the annotations for a view'
		return self._send(2549)

	def annotationSetStyleOffset(self, style):
		'Get the start of the range of style numbers used for annotations'
		self._send(2550, style)

	def annotationGetStyleOffset(self):
		'Get the start of the range of style numbers used for annotations'
		return self._send(2551)

	def releaseAllExtendedStyles(self):
		'Release all extended (>255) style numbers'
		self._send(2552)

	def allocateExtendedStyles(self, numberStyles):
		'Allocate some extended (>255) style numbers and return the start of the range'
		return self._send(2553, numberStyles)

	def addUndoAction(self, token, flags):
		'Add a container action to the undo stack'
		self._send(2560, token, flags)

	def charPositionFromPoint(self, x, y):
		'Find the position of a character from a point within the window.'
		return self._send(2561, x, y)

	def charPositionFromPointClose(self, x, y):
		'Find the position of a character from a point within the window.\nReturn INVALID_POSITION if not close to text.'
		return self._send(2562, x, y)

	def setMouseSelectionRectangularSwitch(self, mouseSelectionRectangularSwitch):
		'Set whether switching to rectangular mode while selecting with the mouse is allowed.'
		self._send(2668, mouseSelectionRectangularSwitch)

	def getMouseSelectionRectangularSwitch(self):
		'Whether switching to rectangular mode while selecting with the mouse is allowed.'
		return self._send(2669) != 0

	def setMultipleSelection(self, multipleSelection):
		'Set whether multiple selections can be made'
		self._send(2563, multipleSelection)

	def getMultipleSelection(self):
		'Whether multiple selections can be made'
		return self._send(2564) != 0

	def setAdditionalSelectionTyping(self, additionalSelectionTyping):
		'Set whether typing can be performed into multiple selections'
		self._send(2565, additionalSelectionTyping)

	def getAdditionalSelectionTyping(self):
		'Whether typing can be performed into multiple selections'
		return self._send(2566) != 0

	def setAdditionalCaretsBlink(self, additionalCaretsBlink):
		'Set whether additional carets will blink'
		self._send(2567, additionalCaretsBlink)

	def getAdditionalCaretsBlink(self):
		'Whether additional carets will blink'
		return self._send(2568) != 0

	def setAdditionalCaretsVisible(self, additionalCaretsVisible):
		'Set whether additional carets are visible'
		self._send(2608, additionalCaretsVisible)

	def getAdditionalCaretsVisible(self):
		'Whether additional carets are visible'
		return self._send(2609) != 0

	def getSelections(self):
		'How many selections are there?'
		return self._send(2570)

	def getSelectionEmpty(self):
		'Is every selected range empty?'
		return self._send(2650) != 0

	def clearSelections(self):
		'Clear selections to a single empty stream selection'
		self._send(2571)

	def setSelection(self, caret, anchor):
		'Set a simple selection'
		self._send(2572, caret, anchor)

	def addSelection(self, caret, anchor):
		'Add a selection'
		self._send(2573, caret, anchor)

	def selectionFromPoint(self, x, y):
		'Find the selection index for a point. -1 when not at a selection.'
		return self._send(2474, x, y)

	def dropSelectionN(self, selection):
		'Drop one selection'
		self._send(2671, selection)

	def setMainSelection(self, selection):
		'Set the main selection'
		self._send(2574, selection)

	def getMainSelection(self):
		'Which selection is the main selection'
		return self._send(2575)

	def setSelectionNCaret(self, selection, caret):
		'Set the caret position of the nth selection.'
		self._send(2576, selection, caret)

	def getSelectionNCaret(self, selection):
		'Return the caret position of the nth selection.'
		return self._send(2577, selection)

	def setSelectionNAnchor(self, selection, anchor):
		'Set the anchor position of the nth selection.'
		self._send(2578, selection, anchor)

	def getSelectionNAnchor(self, selection):
		'Return the anchor position of the nth selection.'
		return self._send(2579, selection)

	def setSelectionNCaretVirtualSpace(self, selection, space):
		'Set the virtual space of the caret of the nth selection.'
		self._send(2580, selection, space)

	def getSelectionNCaretVirtualSpace(self, selection):
		'Return the virtual space of the caret of the nth selection.'
		return self._send(2581, selection)

	def setSelectionNAnchorVirtualSpace(self, selection, space):
		'Set the virtual space of the anchor of the nth selection.'
		self._send(2582, selection, space)

	def getSelectionNAnchorVirtualSpace(self, selection):
		'Return the virtual space of the anchor of the nth selection.'
		return self._send(2583, selection)

	def setSelectionNStart(self, selection, anchor):
		'Sets the position that starts the selection - this becomes the anchor.'
		self._send(2584, selection, anchor)

	def getSelectionNStart(self, selection):
		'Returns the position at the start of the selection.'
		return self._send(2585, selection)

	def getSelectionNStartVirtualSpace(self, selection):
		'Returns the virtual space at the start of the selection.'
		return self._send(2726, selection)

	def setSelectionNEnd(self, selection, caret):
		'Sets the position that ends the selection - this becomes the currentPosition.'
		self._send(2586, selection, caret)

	def getSelectionNEndVirtualSpace(self, selection):
		'Returns the virtual space at the end of the selection.'
		return self._send(2727, selection)

	def getSelectionNEnd(self, selection):
		'Returns the position at the end of the selection.'
		return self._send(2587, selection)

	def setRectangularSelectionCaret(self, caret):
		'Set the caret position of the rectangular selection.'
		self._send(2588, caret)

	def getRectangularSelectionCaret(self):
		'Return the caret position of the rectangular selection.'
		return self._send(2589)

	def setRectangularSelectionAnchor(self, anchor):
		'Set the anchor position of the rectangular selection.'
		self._send(2590, anchor)

	def getRectangularSelectionAnchor(self):
		'Return the anchor position of the rectangular selection.'
		return self._send(2591)

	def setRectangularSelectionCaretVirtualSpace(self, space):
		'Set the virtual space of the caret of the rectangular selection.'
		self._send(2592, space)

	def getRectangularSelectionCaretVirtualSpace(self):
		'Return the virtual space of the caret of the rectangular selection.'
		return self._send(2593)

	def setRectangularSelectionAnchorVirtualSpace(self, space):
		'Set the virtual space of the anchor of the rectangular selection.'
		self._send(2594, space)

	def getRectangularSelectionAnchorVirtualSpace(self):
		'Return the virtual space of the anchor of the rectangular selection.'
		return self._send(2595)

	def setVirtualSpaceOptions(self, virtualSpaceOptions):
		'Set options for virtual space behaviour.'
		self._send(2596, virtualSpaceOptions)

	def getVirtualSpaceOptions(self):
		'Return options for virtual space behaviour.'
		return self._send(2597)

	def setRectangularSelectionModifier(self, modifier):
		'On GTK, allow selecting the modifier key to use for mouse-based\nrectangular selection. Often the window manager requires Alt+Mouse Drag\nfor moving windows.\nValid values are SCMOD_CTRL(default), SCMOD_ALT, or SCMOD_SUPER.'
		self._send(2598, modifier)

	def getRectangularSelectionModifier(self):
		'Get the modifier key used for rectangular selection.'
		return self._send(2599)

	def setAdditionalSelFore(self, fore):
		'Set the foreground colour of additional selections.\nMust have previously called SetSelFore with non-zero first argument for this to have an effect.'
		self._send(2600, _rgb(fore))

	def setAdditionalSelBack(self, back):
		'Set the background colour of additional selections.\nMust have previously called SetSelBack with non-zero first argument for this to have an effect.'
		self._send(2601, _rgb(back))

	def setAdditionalSelAlpha(self, alpha):
		'Set the alpha of the selection.'
		self._send(2602, alpha)

	def getAdditionalSelAlpha(self):
		'Get the alpha of the selection.'
		return self._send(2603)

	def setAdditionalCaretFore(self, fore):
		'Set the foreground colour of additional carets.'
		self._send(2604, _rgb(fore))

	def getAdditionalCaretFore(self):
		'Get the foreground colour of additional carets.'
		return _colour(self._send(2605))

	def rotateSelection(self):
		'Set the main selection to the next selection.'
		self._send(2606)

	def swapMainAnchorCaret(self):
		'Swap that caret and anchor of the main selection.'
		self._send(2607)

	def multipleSelectAddNext(self):
		'Add the next occurrence of the main selection to the set of selections as main.\nIf the current selection is empty then select word around caret.'
		self._send(2688)

	def multipleSelectAddEach(self):
		'Add each occurrence of the main selection in the target to the set of selections.\nIf the current selection is empty then select word around caret.'
		self._send(2689)

	def changeLexerState(self, start, end):
		'Indicate that the internal state of a lexer has changed over a range and therefore\nthere may be a need to redraw.'
		return self._send(2617, start, end)

	def contractedFoldNext(self, lineStart):
		'Find the next line at or after lineStart that is a contracted fold header line.\nReturn -1 when no more lines.'
		return self._send(2618, lineStart)

	def verticalCentreCaret(self):
		'Centre current line in window.'
		self._send(2619)

	def moveSelectedLinesUp(self):
		'Move the selected lines up one line, shifting the line above after the selection'
		self._send(2620)

	def moveSelectedLinesDown(self):
		'Move the selected lines down one line, shifting the line below before the selection'
		self._send(2621)

	def setIdentifier(self, identifier):
		'Set the identifier reported as idFrom in notification messages.'
		self._send(2622, identifier)

	def getIdentifier(self):
		'Get the identifier.'
		return self._send(2623)

	def rGBAImageSetWidth(self, width):
		'Set the width for future RGBA image data.'
		self._send(2624, width)

	def rGBAImageSetHeight(self, height):
		'Set the height for future RGBA image data.'
		self._send(2625, height)

	def rGBAImageSetScale(self, scalePercent):
		'Set the scale factor in percent for future RGBA image data.'
		self._send(2651, scalePercent)

	def markerDefineRGBAImage(self, markerNumber, pixels):
		'Define a marker from RGBA data.\nIt has the width and height from RGBAImageSetWidth/Height'
		pixels = _bytes(pixels)
		self._send(2626, markerNumber, pixels)

	def registerRGBAImage(self, type, pixels):
		'Register an RGBA image for use in autocompletion lists.\nIt has the width and height from RGBAImageSetWidth/Height'
		pixels = _bytes(pixels)
		self._send(2627, type, pixels)

	def scrollToStart(self):
		'Scroll to start of document.'
		self._send(2628)

	def scrollToEnd(self):
		'Scroll to end of document.'
		self._send(2629)

	def setTechnology(self, technology):
		'Set the technology used.'
		self._send(2630, technology)

	def getTechnology(self):
		'Get the tech.'
		return self._send(2631)

	def createLoader(self, bytes, documentOptions):
		'Create an ILoader*.'
		return self._send(2632, bytes, documentOptions)

	def findIndicatorShow(self, start, end):
		'On macOS, show a find indicator.'
		self._send(2640, start, end)

	def findIndicatorFlash(self, start, end):
		'On macOS, flash a find indicator, then fade out.'
		self._send(2641, start, end)

	def findIndicatorHide(self):
		'On macOS, hide the find indicator.'
		self._send(2642)

	def vCHomeDisplay(self):
		'Move caret to before first visible character on display line.\nIf already there move to first character on display line.'
		self._send(2652)

	def vCHomeDisplayExtend(self):
		'Like VCHomeDisplay but extending selection to new caret position.'
		self._send(2653)

	def getCaretLineVisibleAlways(self):
		'Is the caret line always visible?'
		return self._send(2654) != 0

	def setCaretLineVisibleAlways(self, alwaysVisible):
		'Sets the caret line to always visible.'
		self._send(2655, alwaysVisible)

	def setLineEndTypesAllowed(self, lineEndBitSet):
		'Set the line end types that the application wants to use. May not be used if incompatible with lexer or encoding.'
		self._send(2656, lineEndBitSet)

	def getLineEndTypesAllowed(self):
		'Get the line end types currently allowed.'
		return self._send(2657)

	def getLineEndTypesActive(self):
		'Get the line end types currently recognised. May be a subset of the allowed types due to lexer limitation.'
		return self._send(2658)

	def setRepresentation(self, encodedCharacter, representation):
		'Set the way a character is drawn.'
		encodedCharacter = _bytes(encodedCharacter)
		representation = _bytes(representation)
		self._send(2665, encodedCharacter, representation)

	def getRepresentation(self, encodedCharacter):
		'Get the way a character is drawn.\nResult is NUL-terminated.'
		encodedCharacter = _bytes(encodedCharacter)
		return self._string(2666, encodedCharacter)

	def clearRepresentation(self, encodedCharacter):
		'Remove a character representation.'
		encodedCharacter = _bytes(encodedCharacter)
		self._send(2667, encodedCharacter)

	def clearAllRepresentations(self):
		'Clear representations to default.'
		self._send(2770)

	def setRepresentationAppearance(self, encodedCharacter, appearance):
		'Set the appearance of a representation.'
		encodedCharacter = _bytes(encodedCharacter)
		self._send(2766, encodedCharacter, appearance)

	def getRepresentationAppearance(self, encodedCharacter):
		'Get the appearance of a representation.'
		encodedCharacter = _bytes(encodedCharacter)
		return self._send(2767, encodedCharacter)

	def setRepresentationColour(self, encodedCharacter, colour):
		'Set the colour of a representation.'
		encodedCharacter = _bytes(encodedCharacter)
		self._send(2768, encodedCharacter, _rgba(colour))

	def getRepresentationColour(self, encodedCharacter):
		'Get the colour of a representation.'
		encodedCharacter = _bytes(encodedCharacter)
		return _colour_alpha(self._send(2769, encodedCharacter))

	def eOLAnnotationSetText(self, line, text):
		'Set the end of line annotation text for a line'
		text = _bytes(text)
		self._send(2740, line, text)

	def eOLAnnotationGetText(self, line):
		'Get the end of line annotation text for a line'
		return self._string(2741, line)

	def eOLAnnotationSetStyle(self, line, style):
		'Set the style number for the end of line annotations for a line'
		self._send(2742, line, style)

	def eOLAnnotationGetStyle(self, line):
		'Get the style number for the end of line annotations for a line'
		return self._send(2743, line)

	def eOLAnnotationClearAll(self):
		'Clear the end of annotations from all lines'
		self._send(2744)

	def eOLAnnotationSetVisible(self, visible):
		'Set the visibility for the end of line annotations for a view'
		self._send(2745, visible)

	def eOLAnnotationGetVisible(self):
		'Get the visibility for the end of line annotations for a view'
		return self._send(2746)

	def eOLAnnotationSetStyleOffset(self, style):
		'Get the start of the range of style numbers used for end of line annotations'
		self._send(2747, style)

	def eOLAnnotationGetStyleOffset(self):
		'Get the start of the range of style numbers used for end of line annotations'
		return self._send(2748)

	def supportsFeature(self, feature):
		'Get whether a feature is supported'
		return self._send(2750, feature) != 0

	def getLineCharacterIndex(self):
		'Retrieve line character index state.'
		return self._send(2710)

	def allocateLineCharacterIndex(self, lineCharacterIndex):
		'Request line character index be created or its use count increased.'
		self._send(2711, lineCharacterIndex)

	def releaseLineCharacterIndex(self, lineCharacterIndex):
		'Decrease use count of line character index and remove if 0.'
		self._send(2712, lineCharacterIndex)

	def lineFromIndexPosition(self, pos, lineCharacterIndex):
		'Retrieve the document line containing a position measured in index units.'
		return self._send(2713, pos, lineCharacterIndex)

	def indexPositionFromLine(self, line, lineCharacterIndex):
		'Retrieve the position measured in index units at the start of a document line.'
		return self._send(2714, line, lineCharacterIndex)

	def getDragDropEnabled(self):
		'Get whether drag-and-drop is enabled or disabled'
		return self._send(2818) != 0

	def setDragDropEnabled(self, dragDropEnabled):
		'Enable or disable drag-and-drop'
		self._send(2819, dragDropEnabled)

	def startRecord(self):
		'Start notifying the container of all key presses and commands.'
		self._send(3001)

	def stopRecord(self):
		'Stop notifying the container of all key presses and commands.'
		self._send(3002)

	def getLexer(self):
		'Retrieve the lexing language of the document.'
		return self._send(4002)

	def colourise(self, start, end):
		'Colourise a segment of the document using the current lexing language.'
		self._send(4003, start, end)

	def setProperty(self, key, value):
		'Set up a value that may be used by a lexer for some optional feature.'
		key = _bytes(key)
		value = _bytes(value)
		self._send(4004, key, value)

	def setKeyWords(self, keyWordSet, keyWords):
		'Set up the key words used by the lexer.'
		keyWords = _bytes(keyWords)
		self._send(4005, keyWordSet, keyWords)

	def getProperty(self, key):
		'Retrieve a "property" value previously set with SetProperty.\nResult is NUL-terminated.'
		key = _bytes(key)
		return self._string(4008, key)

	def getPropertyExpanded(self, key):
		'Retrieve a "property" value previously set with SetProperty,\nwith "$()" variable replacement on returned buffer.\nResult is NUL-terminated.'
		key = _bytes(key)
		return self._string(4009, key)

	def getPropertyInt(self, key, defaultValue):
		'Retrieve a "property" value previously set with SetProperty,\ninterpreted as an int AFTER any "$()" variable replacement.'
		key = _bytes(key)
		return self._send(4010, key, defaultValue)

	def getLexerLanguage(self):
		'Retrieve the name of the lexer.\nReturn the length of the text.\nResult is NUL-terminated.'
		return self._string(4012, 0)

	def privateLexerCall(self, operation, pointer):
		'For private communication between an application and a known lexer.'
		return self._send(4013, operation, pointer)

	def propertyNames(self):
		"Retrieve a '\n' separated list of properties understood by the current lexer.\nResult is NUL-terminated."
		return self._string(4014, 0)

	def propertyType(self, name):
		'Retrieve the type of a property.'
		name = _bytes(name)
		return self._send(4015, name)

	def describeProperty(self, name):
		'Describe a property.\nResult is NUL-terminated.'
		name = _bytes(name)
		return self._string(4016, name)

	def describeKeyWordSets(self):
		"Retrieve a '\n' separated list of descriptions of the keyword sets understood by the current lexer.\nResult is NUL-terminated."
		return self._string(4017, 0)

	def getLineEndTypesSupported(self):
		'Bit set of LineEndType enumeration for which line ends beyond the standard\nLF, CR, and CRLF are supported by the lexer.'
		return self._send(4018)

	def allocateSubStyles(self, styleBase, numberStyles):
		'Allocate a set of sub styles for a particular base style, returning start of range'
		return self._send(4020, styleBase, numberStyles)

	def getSubStylesStart(self, styleBase):
		'The starting style number for the sub styles associated with a base style'
		return self._send(4021, styleBase)

	def getSubStylesLength(self, styleBase):
		'The number of sub styles associated with a base style'
		return self._send(4022, styleBase)

	def getStyleFromSubStyle(self, subStyle):
		'For a sub style, return the base style, else return the argument.'
		return self._send(4027, subStyle)

	def getPrimaryStyleFromStyle(self, style):
		'For a secondary style, return the primary style, else return the argument.'
		return self._send(4028, style)

	def freeSubStyles(self):
		'Free allocated sub styles'
		self._send(4023)

	def setIdentifiers(self, style, identifiers):
		'Set the identifiers that are shown in a particular style'
		identifiers = _bytes(identifiers)
		self._send(4024, style, identifiers)

	def distanceToSecondaryStyles(self):
		'Where styles are duplicated by a feature such as active/inactive code\nreturn the distance between the two types.'
		return self._send(4025)

	def getSubStyleBases(self):
		'Get the set of base styles that can be extended with sub styles\nResult is NUL-terminated.'
		return self._string(4026, 0)

	def getNamedStyles(self):
		'Retrieve the number of named styles for the lexer.'
		return self._send(4029)

	def nameOfStyle(self, style):
		'Retrieve the name of a style.\nResult is NUL-terminated.'
		return self._string(4030, style)

	def tagsOfStyle(self, style):
		'Retrieve a \' \' separated list of style tags like "literal quoted string".\nResult is NUL-terminated.'
		return self._string(4031, style)

	def descriptionOfStyle(self, style):
		'Retrieve a description of a style.\nResult is NUL-terminated.'
		return self._string(4032, style)

	def setILexer(self, ilexer):
		'Set the lexer from an ILexer*.'
		self._send(4033, 0, ilexer)

	def setScaleTechnique(self, technique):
		'Set the scale technique'
		self._send(2820, technique)

	def getScaleTechnique(self):
		'Get the scale technique'
		return self._send(2821)

	def getBidirectional(self):
		'Retrieve bidirectional text display state.'
		return self._send(2708)

	def setBidirectional(self, bidirectional):
		'Set bidirectional text display state.'
		self._send(2709, bidirectional)
