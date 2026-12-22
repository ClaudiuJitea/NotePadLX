"""The way from Python to NotePadLX: the table of functions the plugin hands over (see Bridge in Python.cpp). GPL v2 or later."""

import ctypes
from ctypes import CFUNCTYPE, POINTER, c_char_p, c_int, c_size_t, c_ssize_t, c_void_p

_W, _L = c_size_t, c_ssize_t
_SIGNATURES = (  # in the order of the table; ctypes releases the GIL during the calls, which run on the GUI thread
    ('send', CFUNCTYPE(_L, _W, c_int, _W, _L)),             # view (0: the current one, 1, 2 or a handle), message, w, l
    ('npp', CFUNCTYPE(_L, c_int, _W, _L)),
    ('want', CFUNCTYPE(None, c_int, c_int)),                # code, +1 or -1: which notifications are of interest
    ('console', CFUNCTYPE(_L, c_int, c_char_p, _W)),        # what (see _CONSOLE), text, length
    ('message_box', CFUNCTYPE(c_int, c_char_p, c_char_p, c_int)),
    ('prompt', CFUNCTYPE(c_void_p, c_char_p, c_char_p, c_char_p)),
    ('free', CFUNCTYPE(None, c_void_p)),
    ('run_menu', CFUNCTYPE(c_int, c_char_p, c_char_p)),     # the menu (None: any), the item; plugins: "\1" + name
    ('replace_all', CFUNCTYPE(None, _W, c_int, POINTER(_L), c_char_p, POINTER(_L))),
    ('regex_open', CFUNCTYPE(c_void_p, c_char_p, _W, c_char_p, _W, _L, c_int, c_char_p, _W)),
    ('regex_next', CFUNCTYPE(c_int, c_void_p, POINTER(_L), c_int)),
    ('regex_expand', CFUNCTYPE(c_void_p, c_void_p, c_char_p, _W, POINTER(_W))),
    ('regex_group', CFUNCTYPE(c_int, c_void_p, c_char_p)),
    ('regex_close', CFUNCTYPE(None, c_void_p)),
    ('misc', CFUNCTYPE(_L, c_int, _L, _L)),                 # what (see _MISC), two numbers
    ('set_calls', CFUNCTYPE(None, c_void_p, c_void_p)),
)
CONSOLE_WRITE, CONSOLE_ERROR, CONSOLE_CLEAR, CONSOLE_SHOW, CONSOLE_HIDE, CONSOLE_HANDLE = range(6)
MISC_VIEW_HANDLE, MISC_SINGLE_VIEW, MISC_FLASH, MISC_REDRAW = range(4)
WORD = c_size_t(-1).value


class _Bridge:
	pass


bridge = _Bridge()


def attach(address):
	table = (c_void_p * len(_SIGNATURES)).from_address(address)
	for (name, kind), pointer in zip(_SIGNATURES, table):
		setattr(bridge, name, kind(pointer))


def _bytes(o):
	"""The UTF-8 of any object; bytes stay as they are."""
	if isinstance(o, (bytes, bytearray)):
		return bytes(o)
	return str(o).encode('utf-8', 'surrogateescape')


def _text(b):
	"""Bytes that are not UTF-8 (a document in another encoding) survive a round trip."""
	return b.decode('utf-8', 'surrogateescape')


def _rgb(c):
	r, g, b = c
	return (r & 255) | (g & 255) << 8 | (b & 255) << 16


def _rgba(c):
	r, g, b, a = c
	return (r & 255) | (g & 255) << 8 | (b & 255) << 16 | (a & 255) << 24


def _colour(v):
	return v & 255, v >> 8 & 255, v >> 16 & 255


def _colour_alpha(v):
	return v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24 & 255
