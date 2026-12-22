"""PythonScript for NotePadLX: the module that scripts import.

	from Npp import editor, notepad, console

editor is the active Scintilla control (editor1 and editor2 are the two views), notepad the application and console the
Python console. The objects, methods and enumerations are those of Python Script for Notepad++
(c) 2010-2026 Dave Brotherstone and the PythonScript team, https://github.com/bruderstein/PythonScript. GPL v2 or later.
"""

import ctypes as _c
import queue as _queue
import sys as _sys
import threading as _threading
import traceback as _traceback

import _npp_bridge as _b
import _npp_enums as _n
from _npp_bridge import _bytes, _text, bridge as _bridge
from _npp_docs import DOCS as _DOCS
from _npp_editor import EditorMessages as _EditorMessages

_main_thread = _threading.get_ident()  # imported on the GUI thread

# ---- the enumerations: classes of int with named members


class _Enum(int):
	names = {}
	values = {}

	def __new__(cls, value):
		return cls.values.get(value) if value in cls.values else int.__new__(cls, value)

	def __repr__(self):
		name = getattr(self, 'name', None)
		return f'Npp.{type(self).__name__}.{name}' if name else f'Npp.{type(self).__name__}({int(self)})'

	def __str__(self):
		return getattr(self, 'name', None) or str(int(self))

	def __reduce__(self):
		return int, (int(self),)


def _make_enums(space):
	for enum, members in _n.ENUMS.items():
		cls = type(enum, (_Enum,), {'names': {}, 'values': {}, '__module__': 'Npp'})
		for name, value in members:
			member = int.__new__(cls, value)
			member.name = name
			cls.names[name] = member
			setattr(cls, name, member)
		cls.values.update({int(m): m for m in reversed(list(cls.names.values()))})
		space[enum] = cls


_make_enums(globals())


# ---- notifications


class _Header(_c.Structure):
	_fields_ = [('hwndFrom', _c.c_void_p), ('idFrom', _c.c_size_t), ('code', _c.c_uint)]


class _Notification(_c.Structure):
	_fields_ = [('nmhdr', _Header), ('position', _c.c_ssize_t), ('ch', _c.c_int), ('modifiers', _c.c_int), ('modificationType', _c.c_int),
		('text', _c.c_void_p), ('length', _c.c_ssize_t), ('linesAdded', _c.c_ssize_t), ('message', _c.c_int), ('wParam', _c.c_size_t),
		('lParam', _c.c_ssize_t), ('line', _c.c_ssize_t), ('foldLevelNow', _c.c_int), ('foldLevelPrev', _c.c_int), ('margin', _c.c_int),
		('listType', _c.c_int), ('x', _c.c_int), ('y', _c.c_int), ('token', _c.c_int), ('annotationLinesAdded', _c.c_ssize_t),
		('updated', _c.c_int), ('listCompletionMethod', _c.c_int), ('characterSource', _c.c_int)]


_ALL = ('position ch modifiers modificationType text length linesAdded message wParam lParam line foldLevelNow foldLevelPrev margin listType'
	' x y token annotationLinesAdded updated listCompletionMethod characterSource')
_FIELDS = {}  # what each Scintilla notification tells
for _names, _fields in {
	'STYLENEEDED CALLTIPCLICK': 'position',
	'CHARADDED': 'ch characterSource',
	'SAVEPOINTREACHED SAVEPOINTLEFT MODIFYATTEMPTRO PAINTED ZOOM AUTOCCANCELLED AUTOCCHARDELETED FOCUSIN FOCUSOUT': '',
	'KEY': 'ch modifiers',
	'DOUBLECLICK': 'position modifiers line',
	'UPDATEUI': 'position updated',
	'MODIFIED': 'position modificationType text length linesAdded line foldLevelNow foldLevelPrev token annotationLinesAdded',
	'MACRORECORD': 'message wParam lParam',
	'MARGINCLICK MARGINRIGHTCLICK': 'margin position modifiers',
	'NEEDSHOWN': 'position length',
	'USERLISTSELECTION': 'position ch text listType listCompletionMethod',
	'URIDROPPED': 'text',
	'DWELLSTART DWELLEND': 'position x y',
	'HOTSPOTCLICK HOTSPOTDOUBLECLICK HOTSPOTRELEASECLICK INDICATORCLICK INDICATORRELEASE': 'position modifiers',
	'AUTOCSELECTION': 'position ch text listCompletionMethod',
	'AUTOCCOMPLETED': 'listCompletionMethod',
	'AUTOCSELECTIONCHANGE': 'position text listType',
}.items():
	for _name in _names.split():
		if _name in SCINTILLANOTIFICATION.names:
			_FIELDS[int(SCINTILLANOTIFICATION.names[_name])] = _fields.split()
_PLAIN = {int(NOTIFICATION.names[n]) for n in 'FILEBEFORELOAD READY SHUTDOWN TBMODIFICATION BEFORESHUTDOWN CANCELSHUTDOWN'.split()}
_BUFFER = {int(NOTIFICATION.names[n]) for n in ('FILEBEFORECLOSE FILEOPENED FILECLOSED FILEBEFOREOPEN FILEBEFORESAVE FILESAVED BUFFERACTIVATED'
	' LANGCHANGED WORDSTYLESUPDATED FILELOADFAILED SNAPSHOTDIRTYFILELOADED FILEBEFORERENAME FILERENAMECANCEL FILERENAMED FILEBEFOREDELETE'
	' FILEDELETEFAILED FILEDELETED').split()}


class _ShortcutKey(_c.Structure):
	_fields_ = [('isCtrl', _c.c_bool), ('isAlt', _c.c_bool), ('isShift', _c.c_bool), ('key', _c.c_ubyte)]


def _editor_params(n):
	code = n.nmhdr.code
	params = {'code': code, 'idFrom': n.nmhdr.idFrom, 'hwndFrom': n.nmhdr.hwndFrom or 0}
	for field in _FIELDS.get(code) or (() if code in _FIELDS else _ALL.split()):
		if field == 'text':
			if not n.text:
				params['text'] = ''
			elif code == 2008:  # SCN_MODIFIED: not terminated
				params['text'] = _text(_c.string_at(n.text, n.length))
			else:
				params['text'] = _text(_c.string_at(n.text))
		else:
			params[field] = getattr(n, field)
	return params


def _notepad_params(n):
	h = n.nmhdr
	params = {'code': h.code}
	if h.code in _BUFFER:
		params['bufferID'] = h.idFrom
	elif h.code in _PLAIN:
		pass
	elif h.code == NOTIFICATION.READONLYCHANGED:
		params.update(bufferID=h.hwndFrom or 0, readonly=bool(h.idFrom & 1), dirty=bool(h.idFrom & 2))
	elif h.code == NOTIFICATION.SHORTCUTREMAPPED:
		key = _ShortcutKey.from_address(h.hwndFrom)
		params.update(commandID=h.idFrom, key=key.key, isCtrl=key.isCtrl, isAlt=key.isAlt, isShift=key.isShift)
	elif h.code == NOTIFICATION.DOCORDERCHANGED:
		params.update(newIndex=h.hwndFrom or 0, bufferID=h.idFrom)
	else:
		params.update(idFrom=h.idFrom, hwndFrom=h.hwndFrom or 0)
	return params


class _Callbacks:
	"""The callbacks of one object: (code, function, asynchronous) in the order of their registration."""

	def __init__(self):
		self._list = []
		self._lock = _threading.Lock()
		self._queue = None

	def add(self, function, events, is_async):
		if not callable(function):
			return False
		events = [int(e) for e in list(events)]
		with self._lock:
			for e in events:
				self._list.append((e, function, is_async))
			if is_async and self._queue is None:
				self._queue = _queue.SimpleQueue()
				_threading.Thread(target=self._work, name='PythonScript callbacks', daemon=True).start()
		for e in events:
			_bridge.want(e, 1)
		return True

	def clear(self, *args):
		function = events = None
		for a in args:
			if callable(a):
				function = a
			elif isinstance(a, (list, tuple, set)):
				events = {int(e) for e in a}
			else:
				raise TypeError('clearCallbacks() takes a function and/or a list of notifications')
		if len(args) > 2 or (len(args) == 2 and (function is None or events is None)):
			raise TypeError('clearCallbacks() takes a function and/or a list of notifications')
		with self._lock:
			gone = [c for c in self._list if (function is None or c[1] == function) and (events is None or c[0] in events)]
			self._list = [c for c in self._list if c not in gone]
		for c in gone:
			_bridge.want(c[0], -1)

	def fire(self, code, params):
		with self._lock:
			mine = [(f, a) for c, f, a in self._list if c == code]
		if not mine:
			return
		params = params()
		later = [f for f, a in mine if a]
		if later:
			self._queue.put((later, params))
		for f, a in mine:
			if not a:
				_call(f, params)

	def _work(self):
		while True:
			functions, params = self._queue.get()
			for f in functions:
				_call(f, params)


def _call(function, params):
	try:
		function(params)
	except BaseException:
		_print_error()


def _print_error(skip=1):
	kind, value, tb = _sys.exc_info()
	for _ in range(skip):
		tb = tb.tb_next if tb else None
	text = ''.join(_traceback.format_exception(kind, value, tb))
	try:
		_sys.stderr.write(text)
	except Exception:
		console.writeError(text)


_editor_depth = 0


def _not_in_callback(message):
	if _editor_depth and _threading.get_ident() == _main_thread:
		raise RuntimeError(message)


# ---- Editor


class Cell:
	"""Text with a style for each byte, for addStyledText."""

	def __init__(self, text, styles):
		data = _bytes(text)
		styles = [int(s) & 255 for s in styles] or [0]
		styles += [styles[-1]] * (len(data) - len(styles))
		self._cells = bytes(b for pair in zip(data, styles) for b in pair)


class _CharacterRange(_c.Structure):
	_fields_ = [('cpMin', _c.c_ssize_t), ('cpMax', _c.c_ssize_t)]


class _TextRange(_c.Structure):
	_fields_ = [('chrg', _CharacterRange), ('lpstrText', _c.c_void_p)]


class _TextToFind(_c.Structure):
	_fields_ = [('chrg', _CharacterRange), ('lpstrText', _c.c_char_p), ('chrgText', _CharacterRange)]


_IGNORECASE, _DOTALL, _WHOLEDOC, _LITERAL = 2, 16, 0x10000000, 0x40000000


def _address(x):
	return _c.cast(x, _c.c_void_p).value or 0


class Editor(_EditorMessages):
	WHOLEDOC = _WHOLEDOC

	def __init__(self, view):
		self._view = view
		self._callbacks = _Callbacks()

	def _send(self, message, w=0, l=0):
		keep = w, l
		if w.__class__ is bytes:
			w = _address(w)
		if l.__class__ is bytes:
			l = _address(l)
		result = _bridge.send(self._view, message, w, l)
		del keep
		return result

	def _string(self, message, w=0):
		size = self._send(message, w, 0)
		if size <= 0:
			return ''
		buffer = _c.create_string_buffer(size + 2)
		self._send(message, w, _c.addressof(buffer))
		return _text(buffer.raw[:size].split(b'\0', 1)[0] if message != 2161 else buffer.raw[:size])  # SCI_GETSELTEXT

	@property
	def hwnd(self):
		return _bridge.misc(_b.MISC_VIEW_HANDLE, self._view, 0) if self._view < 3 else self._view

	def write(self, text):
		self.addText(text)

	def flush(self):
		pass

	def __getitem__(self, line):
		return self.getLine(line)

	def __len__(self):
		return self.getLength()

	def __bool__(self):
		return True

	def addStyledText(self, c):
		self._send(2002, len(c._cells), c._cells)

	def getStyledTextFull(self, start, end):
		start, end = min(start, end), max(start, end)
		buffer = _c.create_string_buffer((end - start) * 2 + 2)
		r = _TextRange(_CharacterRange(start, end), _c.addressof(buffer))
		self._send(2778, 0, _c.addressof(r))
		cells = buffer.raw[:(end - start) * 2]
		return _text(cells[::2]), [b - 256 if b > 127 else b for b in cells[1::2]]

	getStyledText = getStyledTextFull

	def getText(self):
		return _text(self._range(0, self.getLength()))

	def getCharacterPointer(self):
		return self.getText()

	def getRangePointer(self, position, rangeLength):
		return _text(self._range(position, position + rangeLength))

	def _range(self, start, end):
		length = self.getLength()
		start, end = max(0, min(start, length)), max(0, min(end, length))
		buffer = _c.create_string_buffer(max(0, end - start) + 1)
		r = _TextRange(_CharacterRange(start, end), _c.addressof(buffer))
		self._send(2039, 0, _c.addressof(r))
		return buffer.raw[:-1]

	def getTextRangeFull(self, start, end):
		if end == -1:
			end = self.getLength()
		return _text(self._range(min(start, end), max(start, end)))

	getTextRange = getTextRangeFull

	def getCurLine(self):
		return self.getLine(self.lineFromPosition(self.getCurrentPos()))

	def getLine(self, line):
		if line < 0 or line >= self.getLineCount():
			raise IndexError('Out of Bounds')
		return _text(self._range(self.positionFromLine(line), self.positionFromLine(line) + self.lineLength(line)))

	def getWordChars(self):
		size = self._send(2646)
		buffer = _c.create_string_buffer(size + 1)
		self._send(2646, 0, _c.addressof(buffer))
		return buffer.raw[:size].decode('latin-1')

	def findTextFull(self, searchFlags, start, end, ft):
		f = _TextToFind(_CharacterRange(start, end), _bytes(ft))
		if self._send(2196, searchFlags, _c.addressof(f)) == -1:
			return None
		return f.chrgText.cpMin, f.chrgText.cpMax

	findText = findTextFull

	def searchInTarget(self, text):
		_not_in_callback('searchInTarget is not allowed in a synchronous callback. Use an asynchronous callback or one of the editor.search(), '
			'editor.research(), editor.replace(), editor.rereplace() methods.')
		text = _bytes(text)
		return self._send(2197, len(text), text)

	def setDocPointer(self, pointer):
		_not_in_callback('setDocPointer is not allowed in a synchronous callback. Use an asynchronous callback, or avoid using SetDocPointer in the callback.')
		self._send(2358, 0, pointer)

	def annotationSetText(self, line, text):
		self._send(2540, line, 0 if text is None else _bytes(text))

	# the helpers of PythonScript

	def callback(self, callable, listOfNotifications):
		return self._callbacks.add(callable, listOfNotifications, True)

	def callbackSync(self, callable, listOfNotifications):
		return self._callbacks.add(callable, listOfNotifications, False)

	def clearCallbacks(self, *args):
		self._callbacks.clear(*args)

	def forEachLine(self, function):
		if not callable(function):
			return
		self.beginUndoAction()
		try:
			line = 0
			while line < (total := self.getLineCount()):
				step = function(self.getLine(line), line, total)
				line += step if isinstance(step, int) else 1
		finally:
			self.endUndoAction()

	def setTarget(self, start, end):
		self.setTargetStart(start)
		self.setTargetEnd(end)

	def deleteLine(self, line):
		self.replaceWholeLine(line, '')

	def replaceLine(self, line, newContents):
		self.setTarget(self.positionFromLine(line), self.getLineEndPosition(line))
		self.replaceTarget(newContents)

	def replaceWholeLine(self, line, newContents):
		end = self.positionFromLine(line + 1) if line + 1 < self.getLineCount() else self.getLength()
		self.setTarget(self.positionFromLine(line), end)
		self.replaceTarget(newContents)

	def getUserLineSelection(self):
		start, end = self.getSelectionStart(), self.getSelectionEnd()
		if start == end:
			return 0, self.getLineCount() - 1
		return self.lineFromPosition(start), self.lineFromPosition(end)

	def getUserCharSelection(self):
		start, end = self.getSelectionStart(), self.getSelectionEnd()
		return (0, self.getLength()) if start == end else (start, end)

	def getWord(self, position=None, useOnlyWordChars=True):
		if position is None:
			position = self.getCurrentPos()
		only = True if useOnlyWordChars is None else bool(useOnlyWordChars)
		return self.getTextRangeFull(self.wordStartPosition(position, only), self.wordEndPosition(position, only))

	def getCurrentWord(self):
		return self.getWord()

	def flash(self, milliseconds=50):
		def swap():
			_bridge.misc(_b.MISC_REDRAW, self.hwnd, 0)
			for style in range(256):
				fore, back = self._send(2481, style), self._send(2482, style)
				self._send(2051, style, back)
				self._send(2052, style, fore)
			_bridge.misc(_b.MISC_REDRAW, self.hwnd, 1)
		import time
		swap()
		time.sleep(milliseconds / 1000)
		swap()

	def _matches(self, pattern, flags, start, end, count):
		needle = b'' if pattern is None else _bytes(pattern)
		if not needle:
			raise TypeError('search parameter must not be none or an empty string')
		length = self.getLength()
		text = self._range(0, end if 0 <= end < length else length)
		start = max(0, start)
		if self.getCodePage() == 65001:
			flags |= 0x20000000
		error = _c.create_string_buffer(500)
		engine = _bridge.regex_open(needle, len(needle), text, len(text), min(start, len(text)), flags & 0x7fffffff, error, len(error))
		if not engine:
			raise RuntimeError(_text(error.value))
		try:
			spans = (_c.c_ssize_t * 2048)()
			while groups := _bridge.regex_next(engine, spans, 1024):
				if groups < 0:
					raise RuntimeError('the expression is too complex for this text')
				match = Match(engine, text, spans[:groups * 2])
				yield match
				match._engine = None
				count -= 1
				if count == 0:
					break
		finally:
			_bridge.regex_close(engine)

	def _replace(self, search, replace, flags, start, end, count):
		if replace is None:
			raise TypeError('replace parameter must not be none')
		spans, pieces, lengths = [], [], []
		for m in self._matches(search, flags, start, end, count):
			piece = _bytes(replace(m) if callable(replace) else _expand(m._engine, _bytes(replace)))
			spans += m.span()
			pieces.append(piece)
			lengths.append(len(piece))
		if pieces:
			n = len(pieces)
			_bridge.replace_all(self._view, n, (_c.c_ssize_t * (2 * n))(*spans), b''.join(pieces), (_c.c_ssize_t * n)(*lengths))

	def replace(self, search, replace, flags=0, startPosition=-1, endPosition=-1, maxCount=0):
		self._replace(search, replace, _LITERAL | flags & _IGNORECASE, startPosition, endPosition, maxCount)

	def rereplace(self, searchRegex, replace, flags=0, startPosition=-1, endPosition=-1, maxCount=0):
		self._replace(searchRegex, replace, int(flags), startPosition, endPosition, maxCount)

	def _search(self, search, handler, flags, start, end, count):
		if not callable(handler):
			raise TypeError('match parameter must be callable, i.e. either a function or a lambda expression')
		for m in self._matches(search, flags, start, end, count):
			if handler(m) is False:
				break

	def search(self, search, handlerFunction, flags=0, startPosition=-1, endPosition=-1, maxCount=0):
		self._search(search, handlerFunction, _LITERAL | flags & _IGNORECASE, startPosition, endPosition, maxCount)

	def research(self, search, handlerFunction, flags=0, startPosition=-1, endPosition=-1, maxCount=0):
		self._search(search, handlerFunction, int(flags), startPosition, endPosition, maxCount)

	def _deprecated(self, *args, **kwargs):
		raise RuntimeError('The pyreplace(), pymlreplace(), pysearch() and pymlsearch() functions have been deprecated.\n'
			'The new replace(), rereplace(), search(), and research() functions have all the same functionality, but are faster, more reliable '
			'and have better support for unicode.')

	pyreplace = pymlreplace = pysearch = pymlsearch = _deprecated


def _expand(engine, template):
	size = _c.c_size_t()
	pointer = _bridge.regex_expand(engine, template, len(template), _c.byref(size))
	try:
		return _c.string_at(pointer, size.value)
	finally:
		_bridge.free(pointer)


class Match:
	"""A match of editor.research() or rereplace(), like a match object of the re module."""

	def __init__(self, engine, text, spans):
		self._engine, self._text, self._spans = engine, text, spans

	def _index(self, group):
		if isinstance(group, int):
			index = group
		else:
			if not self._engine:
				raise RuntimeError('the names of groups are only known during the search')
			index = _bridge.regex_group(self._engine, _bytes(group))
		if not 0 <= index < len(self._spans) // 2:
			raise IndexError('no such group')
		return index

	def _get(self, group):
		i = self._index(group)
		start, end = self._spans[2 * i:2 * i + 2]
		return _text(self._text[start:end]) if start >= 0 else ''

	def group(self, *groups):
		if len(groups) < 2:
			return self._get(groups[0] if groups else 0)
		return tuple(self._get(g) for g in groups)

	def groups(self):
		return tuple(self._get(i) for i in range(1, len(self._spans) // 2))

	def span(self, group=0):
		return self.start(group), self.end(group)

	def start(self, group=0):
		try:
			return self._spans[2 * self._index(group)]
		except IndexError:
			return -1

	def end(self, group=0):
		try:
			return self._spans[2 * self._index(group) + 1]
		except IndexError:
			return -1

	@property
	def lastindex(self):
		last = len(self._spans) // 2 - 1
		while last > 0 and self._spans[2 * last] < 0:
			last -= 1
		return last

	def expand(self, template):
		if not self._engine:
			raise RuntimeError('expand() only works during the search')
		return _text(_expand(self._engine, _bytes(template)))

	def _no(self, *args):
		raise RuntimeError('This method or property is not supported under Notepad++ PythonScript')

	groupdict = _no
	re = pos = endpos = string = property(_no)


# ---- Notepad


class _SessionInfo(_c.Structure):
	_fields_ = [('sessionFilePathName', _c.c_wchar_p), ('nbFile', _c.c_int), ('files', _c.POINTER(_c.c_wchar_p))]


_UTF8 = 0x8000  # the messages with char strings (NPPM_UTF8_OFFSET); the others take wchar_t strings


def _npp(message, w=0, l=0):
	keep = w, l
	if isinstance(w, bytes):
		w = _address(w)
	if isinstance(l, bytes):
		l = _address(l)
	result = _bridge.npp(message, w, l)
	del keep
	return result


def _npp_string(message, w=None):
	buffer = _c.create_string_buffer(32768)
	_npp(message, len(buffer) if w is None else w, _c.addressof(buffer))
	return _text(buffer.value)


def _npp_int(message, w=0):
	value = _c.c_int(-1)
	return bool(_npp(message, w, _c.addressof(value))), value.value


def _path(name):
	import os
	name = _text(_bytes(name))
	return _bytes(os.path.abspath(os.path.expanduser(name)) if '/' in name or os.path.exists(name) else name)


def _wide(text):
	return _c.create_unicode_buffer(_text(_bytes(text)))


def _callback_message(name):
	return (f'{name}() cannot be called in a synchronous editor callback. '
		f'Use an asynchronous callback, or avoid using {name}() in the callback handler')


class Notepad:
	def __init__(self):
		self._callbacks = _Callbacks()

	@property
	def hwnd(self):
		return _bridge.misc(_b.MISC_VIEW_HANDLE, 3, 0)

	def new(self, filename=None):
		_not_in_callback(_callback_message('new'))
		_npp(_n.NPPM_MENUCOMMAND, 0, MENUCOMMAND.FILE_NEW)
		if filename is not None:
			return self.saveAs(filename)

	def save(self):
		return bool(_npp(_n.NPPM_SAVECURRENTFILE))

	def saveAs(self, filename):
		return bool(_npp(_n.NPPM_SAVECURRENTFILEAS + _UTF8, 0, _path(filename)))

	def saveAsCopy(self, filename):
		return bool(_npp(_n.NPPM_SAVECURRENTFILEAS + _UTF8, 1, _path(filename)))

	def open(self, filename):
		_not_in_callback(_callback_message('open'))
		return bool(_npp(_n.NPPM_DOOPEN + _UTF8, 0, _path(filename)))

	def activateFile(self, filename):
		_not_in_callback(_callback_message('activateFile'))
		return bool(_npp(_n.NPPM_SWITCHTOFILE + _UTF8, 0, _path(filename)) or _npp(_n.NPPM_SWITCHTOFILE + _UTF8, 0, _bytes(filename)))

	def reloadFile(self, filename, alertUser):
		return bool(_npp(_n.NPPM_RELOADFILE + _UTF8, int(bool(alertUser)), _path(filename)))

	def saveFile(self, filename):
		return bool(_npp(_n.NPPM_SAVEFILE + _UTF8, 0, _path(filename)))

	def saveAllFiles(self):
		return bool(_npp(_n.NPPM_SAVEALLFILES))

	def getCurrentView(self):
		return _npp_int(_n.NPPM_GETCURRENTSCINTILLA)[1]

	def getCurrentLang(self):
		return LANGTYPE(_npp_int(_n.NPPM_GETCURRENTLANGTYPE)[1])

	def isSingleView(self):
		return bool(_bridge.misc(_b.MISC_SINGLE_VIEW, 0, 0))

	def getFiles(self):
		files = []
		for view in ([self.getCurrentView()] if self.isSingleView() else [0, 1]):
			for index in range(_npp(_n.NPPM_GETNBOPENFILES, 0, 2 if view else 1)):
				buffer = _npp(_n.NPPM_GETBUFFERIDFROMPOS, index, view)
				if buffer:
					files.append((self.getBufferFilename(buffer), buffer, index, view))
		return files

	def loadSession(self, sessionFileName):
		_not_in_callback(_callback_message('loadSession'))
		_npp(_n.NPPM_LOADSESSION + _UTF8, 0, _path(sessionFileName))

	def getSessionFiles(self, sessionFileName):
		name = _wide(_path(sessionFileName))
		count = _npp(_n.NPPM_GETNBSESSIONFILES, 0, _c.addressof(name))
		if count <= 0:
			return []
		buffers = [_c.create_unicode_buffer(4096) for _ in range(count)]
		names = (_c.c_void_p * count)(*[_c.addressof(b) for b in buffers])
		if not _npp(_n.NPPM_GETSESSIONFILES, _c.addressof(names), _c.addressof(name)):
			return []
		return [b.value for b in buffers]

	def saveSession(self, sessionFileName, listOfFileNames):
		files = [_text(_path(f)) for f in listOfFileNames]
		info = _SessionInfo(_text(_path(sessionFileName)), len(files), (_c.c_wchar_p * len(files))(*files))
		_npp(_n.NPPM_SAVESESSION, 0, _c.addressof(info))

	def saveCurrentSession(self, sessionFileName):
		name = _wide(_path(sessionFileName))
		_npp(_n.NPPM_SAVECURRENTSESSION, 0, _c.addressof(name))

	def createScintilla(self):
		_not_in_callback('createScintilla() is not allowed in a synchronous editor callback.  Use an asynchronous callback, or avoid calling '
			'createScintilla() in the callback handler.')
		return Editor(_npp(_n.NPPM_CREATESCINTILLAHANDLE) & _b.WORD)

	def destroyScintilla(self, editor):
		if not isinstance(editor, Editor) or editor._view < 3:
			raise TypeError('destroyScintilla() takes an object made by createScintilla()')
		_not_in_callback('destroyScintilla() is not allowed in a synchronous editor callback.  Use an asynchronous callback, or avoid calling '
			'destroyScintilla() in the callback handler.')
		_npp(_n.NPPM_DESTROYSCINTILLAHANDLE_DEPRECATED, 0, editor._view)
		editor._view = 3  # nobody

	def getCurrentDocIndex(self, view):
		return _npp(_n.NPPM_GETCURRENTDOCINDEX, 0, view)

	def setStatusBar(self, section, text):
		_npp(_n.NPPM_SETSTATUSBAR + _UTF8, section, _bytes(text))

	def getPluginMenuHandle(self):
		return _npp(_n.NPPM_GETMENUHANDLE)

	def getMenuHandle(self, menu=0):
		return _npp(_n.NPPM_GETMENUHANDLE, menu)

	def activateIndex(self, view, index):
		_npp(_n.NPPM_ACTIVATEDOC, view, index)

	def activateBufferID(self, bufferID):
		_not_in_callback(_callback_message('activateBufferID'))
		index = _npp(_n.NPPM_GETPOSFROMBUFFERID, bufferID, self.getCurrentView())
		if index != -1:
			_npp(_n.NPPM_ACTIVATEDOC, (index & 0xC0000000) >> 30, index & 0x3FFFFFFF)

	def getPluginConfigDir(self):
		return _npp_string(_n.NPPM_GETPLUGINSCONFIGDIR + _UTF8)

	def getPluginHomePath(self):
		return _npp_string(_n.NPPM_GETPLUGINHOMEPATH + _UTF8)

	def getSettingsOnCloudPath(self):
		return _npp_string(_n.NPPM_GETSETTINGSONCLOUDPATH + _UTF8)

	def getSettingsDirPath(self):
		return _npp_string(_n.NPPM_GETNPPSETTINGSDIRPATH + _UTF8)

	def getNppDir(self):
		return _npp_string(_n.NPPM_GETNPPDIRECTORY + _UTF8)

	def getCommandLine(self):
		import shlex
		try:
			with open('/proc/self/cmdline', 'rb') as f:
				return shlex.join(_text(a) for a in f.read().rstrip(b'\0').split(b'\0'))
		except OSError:
			return ''

	def getNativeLangFileName(self):
		return _npp_string(_n.NPPM_GETNATIVELANGFILENAME)

	def getLanguageName(self, langType):
		return _npp_string(_n.NPPM_GETLANGUAGENAME + _UTF8, langType)

	def getLanguageDesc(self, langType):
		return _npp_string(_n.NPPM_GETLANGUAGEDESC + _UTF8, langType)

	def getBookMarkID(self):
		return _npp(_n.NPPM_GETBOOKMARKID)

	def menuCommand(self, commandID):
		_npp(_n.NPPM_MENUCOMMAND, 0, commandID)

	def getVersion(self):
		v = _npp(_n.NPPM_GETNPPVERSION)
		return (v >> 16 & 0xffff, *[int(d) for d in str(v & 0xffff)][:3])

	def getPluginVersion(self):
		return PLUGIN_VERSION

	def hideTabBar(self):
		return bool(_npp(_n.NPPM_HIDETABBAR, 0, 1))

	def showTabBar(self):
		return bool(_npp(_n.NPPM_HIDETABBAR, 0, 0))

	def isTabBarHidden(self):
		return bool(_npp(_n.NPPM_ISTABBARHIDDEN))

	def hideToolBar(self, boolean):
		return bool(_npp(_n.NPPM_HIDETOOLBAR, 0, bool(boolean)))

	def isToolBarHidden(self):
		return bool(_npp(_n.NPPM_ISTOOLBARHIDDEN))

	def hideMenu(self, boolean):
		return bool(_npp(_n.NPPM_HIDEMENU, 0, bool(boolean)))

	def isMenuHidden(self):
		return bool(_npp(_n.NPPM_ISMENUHIDDEN))

	def hideStatusBar(self, boolean):
		return bool(_npp(_n.NPPM_HIDESTATUSBAR, 0, bool(boolean)))

	def isStatusBarHidden(self):
		return bool(_npp(_n.NPPM_ISSTATUSBARHIDDEN))

	def getCurrentBufferID(self):
		return _npp(_n.NPPM_GETCURRENTBUFFERID)

	def _buffer(self, bufferID):
		if bufferID is None:
			return self.getCurrentBufferID()
		if _npp(_n.NPPM_GETPOSFROMBUFFERID, bufferID) == -1:
			raise RuntimeError('invalid aka unknown bufferID provided')
		return bufferID

	def reloadBuffer(self, bufferID, withAlert):
		_npp(_n.NPPM_RELOADBUFFERID, self._buffer(bufferID), bool(withAlert))

	def reloadCurrentDocument(self):
		_npp(_n.NPPM_MENUCOMMAND, 0, MENUCOMMAND.FILE_RELOAD)

	def getLangType(self, bufferID=None):
		return LANGTYPE(_npp(_n.NPPM_GETBUFFERLANGTYPE, self._buffer(bufferID)))

	def setLangType(self, langType, bufferID=None):
		if bufferID is None:
			_npp(_n.NPPM_SETCURRENTLANGTYPE, 0, langType)
		else:
			_npp(_n.NPPM_SETBUFFERLANGTYPE, bufferID, langType)

	def getEncoding(self, bufferID=None):
		return BUFFERENCODING(_npp(_n.NPPM_GETBUFFERENCODING, self._buffer(bufferID)))

	def setEncoding(self, encoding, bufferID=None):
		return bool(_npp(_n.NPPM_SETBUFFERENCODING, self.getCurrentBufferID() if bufferID is None else bufferID, encoding))

	def getFormatType(self, bufferID=None):
		return FORMATTYPE(_npp(_n.NPPM_GETBUFFERFORMAT, self._buffer(bufferID)))

	def setFormatType(self, formatType, bufferID=None):
		return bool(_npp(_n.NPPM_SETBUFFERFORMAT, self.getCurrentBufferID() if bufferID is None else bufferID, formatType))

	def getBufferFilename(self, bufferID):
		size = _npp(_n.NPPM_GETFULLPATHFROMBUFFERID + _UTF8, bufferID, 0)
		if size <= 0:
			return ''
		buffer = _c.create_string_buffer(size + 1)
		_npp(_n.NPPM_GETFULLPATHFROMBUFFERID + _UTF8, bufferID, _c.addressof(buffer))
		return _text(buffer.value)

	def getCurrentFilename(self):
		return self.getBufferFilename(self.getCurrentBufferID())

	def callback(self, callable, listOfNotifications):
		return self._callbacks.add(callable, listOfNotifications, False)

	def clearCallbacks(self, *args):
		self._callbacks.clear(*args)

	def close(self):
		_not_in_callback(_callback_message('close'))
		_npp(_n.NPPM_MENUCOMMAND, 0, MENUCOMMAND.FILE_CLOSE)

	def closeAll(self):
		_not_in_callback(_callback_message('closeAll'))
		_npp(_n.NPPM_MENUCOMMAND, 0, MENUCOMMAND.FILE_CLOSEALL)

	def closeAllButCurrent(self):
		_not_in_callback(_callback_message('closeAllButCurrent'))
		_npp(_n.NPPM_MENUCOMMAND, 0, MENUCOMMAND.FILE_CLOSEALL_BUT_CURRENT)

	def messageBox(self, message, title='Python Script for NotePadLX', flags=0):
		return MESSAGEBOXFLAGS(_bridge.message_box(_bytes(message), _bytes(title), int(flags)))

	def prompt(self, prompt, title, defaultText=''):
		pointer = _bridge.prompt(*[b'' if t is None else _bytes(t) for t in (prompt, title, defaultText)])
		if not pointer:
			return None
		try:
			return _text(_c.string_at(pointer))
		finally:
			_bridge.free(pointer)

	def runMenuCommand(self, menuName, optionName, refreshMenuItemCache=False):
		return bool(_bridge.run_menu(_bytes(menuName), _bytes(optionName)))

	def runPluginCommand(self, pluginName, optionName, refreshMenuItemCache=False):
		return bool(_bridge.run_menu(b'\1' + _bytes(pluginName), _bytes(optionName)))

	def allocateSupported(self):
		return True

	def _allocate(self, message, quantity):
		done, first = _npp_int(message, quantity)
		return first if done else None

	def allocateCmdID(self, quantity):
		return self._allocate(_n.NPPM_ALLOCATECMDID, quantity)

	def allocateMarker(self, quantity):
		return self._allocate(_n.NPPM_ALLOCATEMARKER, quantity)

	def allocateIndicator(self, quantity):
		return self._allocate(_n.NPPM_ALLOCATEINDICATOR, quantity)

	def outputDebugString(self, text):
		_sys.__stderr__ and _sys.__stderr__.write(str(text))

	def showDocSwitcher(self, boolean):
		_npp(_n.NPPM_SHOWDOCLIST, 0, bool(boolean))

	def isDocSwitcherShown(self):
		return bool(_npp(_n.NPPM_ISDOCLISTSHOWN))

	def docSwitcherDisableExtColumn(self, boolean):
		_npp(_n.NPPM_DOCLISTDISABLEEXTCOLUMN, 0, bool(boolean))

	def docSwitcherDisablePathColumn(self, boolean):
		_npp(_n.NPPM_DOCLISTDISABLEPATHCOLUMN, 0, bool(boolean))

	def isDarkModeEnabled(self):
		return bool(_npp(_n.NPPM_ISDARKMODEENABLED))

	def getCurrentNativeLangEncoding(self):
		return _npp(_n.NPPM_GETCURRENTNATIVELANGENCODING)

	def getAppdataPluginsAllowed(self):
		return bool(_npp(_n.NPPM_GETAPPDATAPLUGINSALLOWED))

	def getEditorDefaultForegroundColor(self):
		return _b._colour(_npp(_n.NPPM_GETEDITORDEFAULTFOREGROUNDCOLOR))

	def getEditorDefaultBackgroundColor(self):
		return _b._colour(_npp(_n.NPPM_GETEDITORDEFAULTBACKGROUNDCOLOR))

	def setSmoothFont(self, boolean):
		_npp(_n.NPPM_SETSMOOTHFONT, 0, bool(boolean))

	def setEditorBorderEdge(self, boolean):
		_npp(_n.NPPM_SETEDITORBORDEREDGE, 0, bool(boolean))

	def getNbUserLang(self):
		return _npp(_n.NPPM_GETNBUSERLANG)

	def encodeSci(self, view):
		return _npp(_n.NPPM_ENCODESCI, view)

	def decodeSci(self, view):
		return _npp(_n.NPPM_DECODESCI, view)

	def launchFindInFilesDlg(self, dir2Search, filter):
		_npp(_n.NPPM_LAUNCHFINDINFILESDLG + _UTF8, _bytes(dir2Search), _bytes(filter))

	def getWindowsVersion(self):
		return WINVER(_npp(_n.NPPM_GETWINDOWSVERSION))

	def makeCurrentBufferDirty(self):
		return bool(_npp(_n.NPPM_MAKECURRENTBUFFERDIRTY))

	def getEnableThemeTextureFunc(self):
		return False

	def triggerTabbarContextMenu(self, view, index2Activate):
		_npp(_n.NPPM_TRIGGERTABBARCONTEXTMENU, view, index2Activate)

	def disableAutoUpdate(self):
		_npp(_n.NPPM_DISABLEAUTOUPDATE)

	def setUntitledName(self, newName, bufferID=0):
		return bool(_npp(_n.NPPM_SETUNTITLEDNAME + _UTF8, bufferID, _bytes(newName))) if newName else False

	def getTabColorID(self, view=-1, tabIndex=-1):
		return _npp(_n.NPPM_GETTABCOLORID, view, tabIndex)

	def getToolBarIconSetChoice(self):
		return _npp(_n.NPPM_GETTOOLBARICONSETCHOICE)

	def getLineNumberWidthMode(self):
		return LINENUMWIDTHMODE(_npp(_n.NPPM_GETLINENUMBERWIDTHMODE))

	def setLineNumberWidthMode(self, widthMode):
		return bool(_npp(_n.NPPM_SETLINENUMBERWIDTHMODE, 0, widthMode))

	def getExternalLexerAutoIndentMode(self, externalLexerName):
		value, name = _c.c_int(-1), _wide(externalLexerName)
		if _npp(_n.NPPM_GETEXTERNALLEXERAUTOINDENTMODE, _c.addressof(name), _c.addressof(value)):
			return AUTOINDENTMODE(value.value)

	def setExternalLexerAutoIndentMode(self, externalLexerName, indentMode):
		name = _wide(externalLexerName)
		return bool(_npp(_n.NPPM_SETEXTERNALLEXERAUTOINDENTMODE, _c.addressof(name), indentMode))

	def isAutoIndention(self):
		return bool(_npp(_n.NPPM_ISAUTOINDENTON))

	def addModificationFlags(self, flags):
		if flags & ~MODIFICATIONFLAGS.MODEVENTMASKALL:
			raise RuntimeError('Provided flags value is not a valid MODIFICATION enum value.')
		return bool(_npp(_n.NPPM_ADDSCNMODIFIEDFLAGS, 0, flags))

	def flashWindow(self, count, milliseconds):
		_bridge.misc(_b.MISC_FLASH, count, milliseconds)


# ---- Console


class Console:
	encoding = 'utf-8'

	def __init__(self):
		self._editor = None

	def _write(self, what, text):
		data = _bytes(text)
		_bridge.console(what, data, len(data))

	def write(self, text):
		self._write(_b.CONSOLE_WRITE, text)

	def writeError(self, text):
		self._write(_b.CONSOLE_ERROR, text)

	def flush(self):
		pass

	def isatty(self):
		return False

	def clear(self):
		self._write(_b.CONSOLE_CLEAR, '')

	def show(self):
		self._write(_b.CONSOLE_SHOW, '')

	def hide(self):
		self._write(_b.CONSOLE_HIDE, '')

	@property
	def editor(self):
		if self._editor is None:
			self._editor = Editor(_bridge.console(_b.CONSOLE_HANDLE, None, 0) & _b.WORD)
		return self._editor

	def run(self, command, stdout=None, stderr=None):
		"""Runs a command line with the shell; its output goes to the write() of the given objects (default: the console)."""
		import codecs
		import subprocess
		out = {1: stdout or self, 2: stderr or stdout or self}
		process = subprocess.Popen(_text(_bytes(command)), shell=True, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
		lines = _queue.SimpleQueue()  # written by this thread: the readers must not wait for the GUI

		def read(stream, target):
			decoder = codecs.getincrementaldecoder('utf-8')('replace')
			while data := stream.read1(8192):
				lines.put((target, decoder.decode(data)))
			lines.put((target, None))
		for stream, target in ((process.stdout, 1), (process.stderr, 2)):
			_threading.Thread(target=read, args=(stream, target), daemon=True).start()
		ends = 0
		while ends < 2:
			target, text = lines.get()
			if text is None:
				ends += 1
			elif text:
				out[target].write(text)
		return process.wait()


for _cls in (Editor, Notepad, Console, Match):
	for _name, _doc in _DOCS[_cls.__name__].items():
		if (_f := _cls.__dict__.get(_name)) is not None and hasattr(_f, '__code__') and not _f.__doc__:
			_f.__doc__ = _doc

editor, editor1, editor2 = Editor(0), Editor(1), Editor(2)
notepad = Notepad()
console = Console()
PLUGIN_VERSION = ''

__all__ = ['editor', 'editor1', 'editor2', 'notepad', 'console', 'Editor', 'Notepad', 'Console', 'Cell', 'Match', *_n.ENUMS]
