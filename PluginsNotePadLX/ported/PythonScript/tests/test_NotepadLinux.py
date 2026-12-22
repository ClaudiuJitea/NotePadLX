# -*- coding: utf-8 -*-
# The tests of upstream's test_NotepadWrapperTestCase.py that need no Win32 calls, and those of this port.
import os
import tempfile
import unittest
from Npp import (notepad, editor, editor1, editor2, console, Cell, BUFFERENCODING, FORMATTYPE, LANGTYPE, LINENUMWIDTHMODE, MENUCOMMAND,
                 MODIFICATIONFLAGS, SCINTILLANOTIFICATION, WINVER)


class NotepadLinuxTestCase(unittest.TestCase):
    def setUp(self):
        self.files = []

    def tearDown(self):
        notepad.clearCallbacks()
        editor.clearCallbacks()
        for f in self.files:
            os.remove(f)

    def temp(self, text=''):
        handle, name = tempfile.mkstemp()
        os.write(handle, text.encode())
        os.close(handle)
        self.files.append(name)
        return name

    def contents(self, name):
        with open(name, 'rb') as f:
            return f.read()

    def test_encoding_and_format(self):
        notepad.new()
        for e in (BUFFERENCODING.UTF8, BUFFERENCODING.ANSI, BUFFERENCODING.COOKIE):
            self.assertTrue(notepad.setEncoding(e))
            self.assertEqual(notepad.getEncoding(), e)
        self.assertTrue(notepad.setFormatType(FORMATTYPE.MAC))
        self.assertIs(notepad.getFormatType(), FORMATTYPE.MAC)
        notepad.close()

    def test_lang_type_of_buffers(self):
        notepad.new()
        first = notepad.getCurrentBufferID()
        notepad.setLangType(LANGTYPE.C)
        notepad.new()
        second = notepad.getCurrentBufferID()
        notepad.setLangType(LANGTYPE.PHP)
        self.assertEqual(notepad.getLangType(first), LANGTYPE.C)
        self.assertEqual(notepad.getCurrentLang(), LANGTYPE.PHP)
        notepad.close()
        notepad.activateBufferID(first)
        self.assertEqual(notepad.getCurrentBufferID(), first)
        notepad.close()
        with self.assertRaisesRegex(RuntimeError, 'invalid aka unknown bufferID provided'):
            notepad.getLangType(second)
        self.assertEqual((notepad.getLanguageName(LANGTYPE.PYTHON), notepad.getLanguageDesc(LANGTYPE.PYTHON)), ('Python', 'Python file'))

    def test_save(self):
        name = self.temp()
        notepad.new(name)
        editor.write('Hello wörld')
        self.assertTrue(notepad.save())
        copy = self.temp()
        self.assertTrue(notepad.saveAsCopy(copy))
        editor.appendText('!')
        self.assertTrue(notepad.saveFile(name))
        self.assertEqual(notepad.getCurrentFilename(), name)
        notepad.close()
        self.assertEqual(self.contents(name).decode(), 'Hello wörld!')
        self.assertEqual(self.contents(copy).decode(), 'Hello wörld')

    def test_reload(self):
        name = self.temp('one')
        self.assertTrue(notepad.open(name))
        with open(name, 'w') as f:
            f.write('two')
        self.assertTrue(notepad.reloadFile(name, False))
        self.assertEqual(editor.getText(), 'two')
        notepad.close()

    def test_views_and_files(self):
        before = notepad.getFiles()
        self.assertTrue(notepad.isSingleView())
        notepad.new()
        editor.write('View 1')
        first = notepad.getCurrentBufferID()
        notepad.new()
        editor.write('View 2')
        second = notepad.getCurrentBufferID()
        notepad.menuCommand(MENUCOMMAND.VIEW_GOTO_ANOTHER_VIEW)
        self.assertEqual(notepad.getCurrentView(), 1)
        self.assertFalse(notepad.isSingleView())
        self.assertEqual((editor1.getText(), editor2.getText()), ('View 1', 'View 2'))
        self.assertEqual(editor.hwnd, editor2.hwnd)
        files = [f[1:] for f in notepad.getFiles() if f not in before]
        self.assertIn((second, 0, 1), files)
        self.assertIn(first, [f[0] for f in files])
        editor.setSavePoint()
        notepad.close()
        notepad.activateBufferID(first)
        self.assertEqual((notepad.getCurrentView(), editor.getText()), (0, 'View 1'))
        editor.setSavePoint()
        notepad.close()
        self.assertEqual(notepad.getFiles(), before)

    def test_sessions(self):
        files = [self.temp('File 1'), self.temp('File 2')]
        for f in files:
            self.assertTrue(notepad.open(f))
        session, current = self.temp(), self.temp()
        notepad.saveSession(session, files)
        self.assertEqual(notepad.getSessionFiles(session), files)
        notepad.saveCurrentSession(current)
        self.assertLessEqual(set(files), set(notepad.getSessionFiles(current)))
        for f in files:
            self.assertTrue(notepad.activateFile(f))
            notepad.close()
        notepad.loadSession(session)
        for i, f in enumerate(files):
            self.assertTrue(notepad.activateFile(f))
            self.assertEqual(editor.getText(), 'File %d' % (i + 1))
            notepad.close()

    def test_menu_commands(self):
        notepad.new()
        editor.write('abc')
        self.assertTrue(notepad.runMenuCommand('Edit', 'Select All'))
        self.assertEqual(editor.getSelText(), 'abc')
        self.assertFalse(notepad.runMenuCommand('Edit', 'no such command'))
        self.assertFalse(notepad.runPluginCommand('no such plugin', 'About'))
        editor.setSavePoint()
        notepad.close()

    def test_application(self):
        self.assertTrue(notepad.getPluginConfigDir().lower().endswith('plugins/config'))
        self.assertTrue(os.path.isdir(notepad.getNppDir()))
        self.assertTrue(notepad.getCommandLine())
        self.assertGreater(notepad.getVersion(), (8, 5))
        self.assertIsInstance(notepad.getWindowsVersion(), int)
        self.assertIsInstance(notepad.isDarkModeEnabled(), bool)
        for colour in (notepad.getEditorDefaultForegroundColor(), notepad.getEditorDefaultBackgroundColor()):
            self.assertEqual(len(colour), 3)
        for hide, hidden in ((notepad.hideToolBar, notepad.isToolBarHidden), (notepad.hideMenu, notepad.isMenuHidden),
                             (notepad.hideStatusBar, notepad.isStatusBarHidden)):
            was = hidden()
            hide(not was)
            self.assertEqual(hidden(), not was)
            hide(was)
            self.assertEqual(hidden(), was)
        mode = notepad.getLineNumberWidthMode()
        self.assertTrue(notepad.setLineNumberWidthMode(LINENUMWIDTHMODE.CONSTANT))
        self.assertIs(notepad.getLineNumberWidthMode(), LINENUMWIDTHMODE.CONSTANT)
        notepad.setLineNumberWidthMode(mode)
        self.assertIsInstance(notepad.allocateCmdID(2), int)
        self.assertIsInstance(notepad.allocateIndicator(1), int)
        with self.assertRaises(RuntimeError):
            notepad.addModificationFlags(0x1000000)
        self.assertEqual(notepad.setUntitledName(''), False)

    def test_not_in_a_synchronous_callback(self):
        notepad.new()
        errors = []

        def called(args):
            if not args['modificationType'] & MODIFICATIONFLAGS.INSERTTEXT:
                return
            try:
                notepad.new()
            except RuntimeError as e:
                errors.append((args['text'], str(e)[:40]))
        editor.callbackSync(called, [SCINTILLANOTIFICATION.MODIFIED])
        editor.write('x')
        editor.clearCallbacks(called)
        editor.write('y')
        self.assertEqual(errors, [('x', 'new() cannot be called in a synchronous ')])
        editor.setSavePoint()
        notepad.close()

    def test_console(self):
        lines = []
        out = type('Out', (), {'write': lambda self, s: lines.append(s)})()
        self.assertEqual(console.run('echo öne; echo two >&2; exit 3', out), 3)
        self.assertEqual(sorted(''.join(lines).split()), ['two', 'öne'])

    def test_editor_helpers(self):
        notepad.new()
        notepad.setEncoding(BUFFERENCODING.COOKIE)
        editor.setEOLMode(2)
        editor.setText('one\ntwo\nthrée')
        self.assertEqual((editor[1], len(editor), editor.getUserLineSelection(), editor.getUserCharSelection()), ('two\n', 14, (0, 2), (0, 14)))
        with self.assertRaises(IndexError):
            editor[3]
        editor.deleteLine(1)
        editor.replaceLine(1, '3')
        editor.replaceWholeLine(0, 'ONE\n')
        self.assertEqual(editor.getText(), 'ONE\n3')
        editor.forEachLine(lambda text, line, total: editor.replaceLine(line, '%s/%d/%d' % (text.strip(), line, total)))
        self.assertEqual(editor.getText(), 'ONE/0/2\n3/1/2')
        editor.gotoPos(1)
        self.assertEqual((editor.getWord(), editor.getCurrentWord(), editor.getWord(8)), ('ONE', 'ONE', '3'))
        self.assertEqual(editor.findText(0, 0, editor.getLength(), '3/'), (8, 10))
        self.assertIsNone(editor.findText(0, 0, editor.getLength(), 'none'))
        editor.flash(1)
        self.assertRaises(RuntimeError, editor.pyreplace, 'a', 'b')
        self.assertRaisesRegex(RuntimeError, '.', editor.rereplace, '(', 'b')
        editor.setText(b'\xe9')  # not UTF-8
        self.assertEqual((editor.getText(), editor.getText().encode('utf-8', 'surrogateescape')), ('\udce9', b'\xe9'))
        editor.setSavePoint()
        notepad.close()

    def test_enumerations(self):
        self.assertEqual(repr(LANGTYPE.PYTHON), 'Npp.LANGTYPE.PYTHON')
        self.assertIs(LANGTYPE.values[int(LANGTYPE.PHP)], LANGTYPE.names['PHP'])
        self.assertIs(LANGTYPE(int(LANGTYPE.PHP)), LANGTYPE.PHP)
        self.assertEqual(MODIFICATIONFLAGS.INSERTTEXT | MODIFICATIONFLAGS.DELETETEXT, 3)
        self.assertIsInstance(WINVER(12345), int)


suite = unittest.TestLoader().loadTestsFromTestCase(NotepadLinuxTestCase)
