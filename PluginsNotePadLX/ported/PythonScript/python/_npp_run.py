"""Runs the scripts and the statements of the console for the plugin. GPL v2 or later."""

import ctypes
import os
import sys
import threading

import _npp_bridge
from _npp_bridge import bridge

_running = {}  # 0: the script, 1: the statement of the console -> its thread
_console = None


class _Script:
	def __init__(self, which):
		self.which = which

	def __enter__(self):
		self.before = _running.get(self.which)
		_running[self.which] = threading.get_ident()

	def __exit__(self, *args):
		_running[self.which] = self.before


def run_file(path):
	"""True: it ran to its end. SystemExit ends the script, not the application."""
	import Npp
	path = os.fsdecode(path)
	space = sys.modules['__main__'].__dict__
	try:
		with _Script(0):
			with open(path, 'rb') as f:
				code = compile(f.read(), path, 'exec')
			space['__file__'] = path
			exec(code, space)
	except SystemExit:
		pass
	except BaseException:
		Npp._print_error()
		return False
	return True


def run_statement(text):
	import Npp
	try:
		with _Script(0):
			exec(compile(text.decode('utf-8', 'replace') + '\n', '<string>', 'exec'), sys.modules['__main__'].__dict__)
	except SystemExit:
		pass
	except BaseException:
		Npp._print_error()
		return False
	return True


def push(line):
	"""A line of the console: 1 when the statement goes on."""
	global _console
	import Npp
	if _console is None:
		import code
		space = sys.modules['__main__'].__dict__
		space.setdefault('code', code)
		_console = code.InteractiveConsole(space)
	old, sys.stdout = sys.stdout, Npp.console
	try:
		with _Script(1):
			return bool(_console.push(line.decode('utf-8', 'replace')))
	except SystemExit:
		return False
	except BaseException:
		Npp._print_error()
		return False
	finally:
		sys.stdout = old


def _run(what, text):
	if what == 0:
		return run_file(text)
	if what == 1:
		return run_statement(text)
	if what == 2:
		return push(text)
	if what == 3:  # stop
		thread = _running.get(int(text))
		if thread:
			ctypes.pythonapi.PyThreadState_SetAsyncExc(ctypes.c_ulong(thread), ctypes.py_object(KeyboardInterrupt))
	elif what == 4:  # NotePadLX closes
		import atexit
		atexit._run_exitfuncs()
	return 0


def _notify(kind, address):
	import Npp
	n = Npp._Notification.from_address(address)
	code = n.nmhdr.code
	if kind == 0:
		Npp.notepad._callbacks.fire(code, lambda: Npp._notepad_params(n))
		return
	Npp._editor_depth += 1
	try:
		params = lambda: Npp._editor_params(n)
		Npp.editor._callbacks.fire(code, params)
		(Npp.editor1 if kind == 1 else Npp.editor2)._callbacks.fire(code, params)
	finally:
		Npp._editor_depth -= 1


_calls = (  # kept alive for the plugin
	ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_int, ctypes.c_char_p)(_run),
	ctypes.CFUNCTYPE(None, ctypes.c_int, ctypes.c_void_p)(_notify),
)


def start(table, version, arguments, folders, first):
	_npp_bridge.attach(table)
	import Npp
	Npp.PLUGIN_VERSION = version
	sys.argv = arguments
	sys.stdin = None  # input() has nobody to ask
	name = os.path.join(sys.base_prefix, 'bin', 'python%d.%d' % sys.version_info[:2])
	if os.access(name, os.X_OK):  # for multiprocessing, subprocess and pip
		sys.executable = sys._base_executable = name
	if first:
		sys.path[:0] = folders
	else:
		sys.path += folders
	sys.stdout = sys.stderr = Npp.console
	bridge.set_calls(*[ctypes.cast(c, ctypes.c_void_p) for c in _calls])
