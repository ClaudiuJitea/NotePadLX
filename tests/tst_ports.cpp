// NotePadLX: functional tests of the Linux plugin ports (PluginsNotePadLX/ported), run inside NotePadLX.
// Built when NPLX_PORTS_DIR names a PluginsNotePadLX build's plugins folder:
//     cmake -S PluginsNotePadLX -B build-plugins -G Ninja && cmake --build build-plugins -j2
//     cmake -B build -DNPLX_PORTS_DIR=$PWD/build-plugins/plugins && cmake --build build --target tst_ports -j2
// A port that was not built is skipped.

#include <QtTest>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include <QMenuBar>
#include <QTemporaryDir>
#include <QLineEdit>
#include <QTreeWidget>

#include <cstdlib>

#include "Buffer.h"
#include "Notepad_plus.h"
#include "Parameters.h"
#include "PluginsManager.h"
#include "QtUiServices.h"
#include "ScintillaEditView.h"
#include "localization.h"
#include "menuCmdID.h"

namespace
{
	class SilentUiServices : public QtUiServices
	{
	public:
		int messageBox(const std::wstring& message, const std::wstring&, unsigned int type) override
		{
			_messages.push_back(message);
			return (type & 0x0F) == MB_YESNO ? IDNO : IDOK;
		}
		int saveOrNotMultiBox(const std::wstring&, const std::wstring&) override { return IDNO; }
		std::vector<std::wstring> _messages;
	};
}

class TestPorts : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir _tmp;
	SilentUiServices _ui;
	NativeLangSpeaker _nativeLangSpeaker;
	std::unique_ptr<Notepad_plus> _npp;

	ScintillaEditView* view() { return _npp->getActiveEditView(); }
	LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) { return view()->execute(msg, w, l); }
	QString text() { return QString::fromStdString(view()->getText()); }

	bool loaded(const char* module)
	{
		return _npp->pluginsManager() && _npp->pluginsManager()->findPlugin(QString::fromLatin1(module).toStdWString() + L".so");
	}

	QAction* pluginAction(const QString& pluginName, const QString& itemName)
	{
		for (QAction* a : _npp->menuBar()->actions())
		{
			if (!a->menu() || a->menu()->title() != QStringLiteral("&Plugins"))
				continue;
			for (QAction* p : a->menu()->actions())
			{
				if (p->menu() && p->menu()->title() == pluginName)
				{
					for (QAction* item : p->menu()->actions())
					{
						if (item->text() == itemName)
							return item;
					}
				}
			}
		}
		return nullptr;
	}

	QString writeFile(const QString& name, const QByteArray& bytes)
	{
		const QString path = _tmp.filePath(name);
		QFile f(path);
		if (f.open(QIODevice::WriteOnly))
			f.write(bytes);
		return path;
	}

	void open(const QString& path)
	{
		_npp->switchToFile(_npp->doOpen(path.toStdWString()));
		QCoreApplication::processEvents(); // ports apply settings with nplx::post
		QCoreApplication::processEvents();
	}

	void newDocument(const QByteArray& content)
	{
		_npp->command(IDM_FILE_NEW);
		view()->execute(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(content.constData()));
		QCoreApplication::processEvents();
	}

	void selectAll() { sci(SCI_SELECTALL); }

private slots:
	void initTestCase()
	{
		QVERIFY(_tmp.isValid());
		::setenv("XDG_CONFIG_HOME", (_tmp.path() + "/config").toUtf8().constData(), 1);
		::setenv("XDG_DATA_HOME", (_tmp.path() + "/share").toUtf8().constData(), 1);
		::setenv("NPLX_DATA_DIR", NPLX_TEST_SOURCE_DATA_DIR, 1);
		::setenv("NPLX_PLUGIN_PATH", NPLX_PORTS_DIR, 1);
		::setenv("NPLX_JSONVIEWER_QUIET", "1", 1); // no message boxes

		nplx::setUiServices(&_ui);
		NppParameters& nppParam = NppParameters::getInstance();
		nppParam.load();
		_nativeLangSpeaker.init(nppParam.getNativeLang());
		nppParam.setNativeLangSpeaker(&_nativeLangSpeaker);

		_npp = std::make_unique<Notepad_plus>();
		_npp->init();
		_npp->resize(1100, 700);
		_npp->show();
		QVERIFY(QTest::qWaitForWindowExposed(_npp.get()));
		_npp->notifyReady();
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		_npp.reset();
		nplx::setUiServices(nullptr);
	}

	void autoDetectIndent()
	{
		if (!loaded("AutoDetectIndent"))
			QSKIP("AutoDetectIndent not built");

		open(writeFile("two.py", "def f():\n  if x:\n    return 1\n  return 2\n"));
		QCOMPARE(sci(SCI_GETUSETABS), 0);
		QCOMPARE(sci(SCI_GETINDENT), 2);

		open(writeFile("tabs.c", "int f()\n{\n\tif (x)\n\t\treturn 1;\n\treturn 2;\n}\n"));
		QCOMPARE(sci(SCI_GETUSETABS), 1);

		open(writeFile("four.js", "function f() {\n    if (x) {\n        return 1;\n    }\n}\n"));
		QCOMPARE(sci(SCI_GETUSETABS), 0);
		QCOMPARE(sci(SCI_GETINDENT), 4);

		QVERIFY(pluginAction(QStringLiteral("Auto Detect Indention"), QStringLiteral("Disable plugin")));
	}
	void betterMultiSelection()
	{
		if (!loaded("BetterMultiSelection"))
			QSKIP("BetterMultiSelection not built");

		newDocument("alpha one\nbeta two\ngamma three\n");
		_npp->activateWindow();
		view()->setFocus();
		QTRY_VERIFY(view()->hasFocus());
		// carets after "alpha", "beta", "gamma"
		sci(SCI_SETSELECTION, 5, 5);
		sci(SCI_ADDSELECTION, 14, 14);
		sci(SCI_ADDSELECTION, 24, 24);
		QCOMPARE(sci(SCI_GETSELECTIONS), 3);

		// Ctrl+Right: every caret moves a word (plain Scintilla keeps only the main one)
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Right, Qt::ControlModifier);
		QCOMPARE(sci(SCI_GETSELECTIONS), 3);
		QCOMPARE(sci(SCI_GETSELECTIONNCARET, 0), 6);
		QCOMPARE(sci(SCI_GETSELECTIONNCARET, 1), 15);
		QCOMPARE(sci(SCI_GETSELECTIONNCARET, 2), 25);

		// Shift+End then Ctrl+C: one line per selection, marked as a multi-selection copy
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_End, Qt::ShiftModifier);
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_C, Qt::ControlModifier);
		QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("one\ntwo\nthree\n"));
		QVERIFY(QApplication::clipboard()->mimeData()->hasFormat(QStringLiteral("BMSMultiSelect")));

		// Backspace deletes in every selection, Ctrl+V pastes one line per caret
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backspace);
		QCOMPARE(text(), QStringLiteral("alpha \nbeta \ngamma \n"));
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_V, Qt::ControlModifier);
		QCOMPARE(text(), QStringLiteral("alpha one\nbeta two\ngamma three\n"));

		// Escape leaves the main caret
		QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
		QCOMPARE(sci(SCI_GETSELECTIONS), 1);
	}
	void commentToggler()
	{
		if (!loaded("CommentToggler"))
			QSKIP("CommentToggler not built");
		QAction* toggle = pluginAction(QStringLiteral("Comment Toggler"), QStringLiteral("Toggle comment"));
		QVERIFY(toggle);

		open(writeFile("comment.cpp", "int main()\n{\n\tint x = 1;\n\treturn x;\n}\n"));

		// no selection: a line comment at the indentation, and back
		sci(SCI_GOTOPOS, sci(SCI_POSITIONFROMLINE, 2) + 3);
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\t//int x = 1;\n\treturn x;\n}\n"));
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\tint x = 1;\n\treturn x;\n}\n"));

		// whole lines: a line comment on each, at the smallest indentation
		sci(SCI_SETSELECTION, sci(SCI_POSITIONFROMLINE, 4), sci(SCI_POSITIONFROMLINE, 2));
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\t//int x = 1;\n\t//return x;\n}\n"));
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\tint x = 1;\n\treturn x;\n}\n"));

		// part of a line: a block comment, and back
		const Sci_Position one = sci(SCI_POSITIONFROMLINE, 2) + 9; // "1"
		sci(SCI_SETSELECTION, one + 1, one);
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\tint x = /*1*/;\n\treturn x;\n}\n"));
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("int main()\n{\n\tint x = 1;\n\treturn x;\n}\n"));

		// Python: '#'
		open(writeFile("comment.py", "x = 1\n"));
		sci(SCI_GOTOPOS, 0);
		toggle->trigger();
		QCOMPARE(text(), QStringLiteral("#x = 1\n"));
	}
	void surroundSelection()
	{
		if (!loaded("SurroundSelection"))
			QSKIP("SurroundSelection not built");
		newDocument("one two three");
		QWidget* w = QApplication::focusWidget();
		QVERIFY(w);

		// one selection: ( makes (...), the selection kept inside
		sci(SCI_SETSEL, 4, 7);
		QTest::keyClicks(w, QStringLiteral("("));
		QCOMPARE(text(), QStringLiteral("one (two) three"));
		QCOMPARE(sci(SCI_GETSELECTIONSTART), 5);
		QCOMPARE(sci(SCI_GETSELECTIONEND), 8);
		QTest::keyClicks(w, QStringLiteral("\""));
		QCOMPARE(text(), QStringLiteral("one (\"two\") three"));

		// all selections, one undo step
		sci(SCI_SETSELECTION, 3, 0);
		sci(SCI_ADDSELECTION, 17, 12);
		QTest::keyClicks(w, QStringLiteral("]"));
		QCOMPARE(text(), QStringLiteral("[one] (\"two\") [three]"));
		sci(SCI_UNDO);
		QCOMPARE(text(), QStringLiteral("one (\"two\") three"));

		// no selection: the character is typed
		sci(SCI_SETEMPTYSELECTION, 0);
		QTest::keyClicks(w, QStringLiteral("<"));
		QCOMPARE(text(), QStringLiteral("<one (\"two\") three"));
	}

	void jsonViewer()
	{
		if (!loaded("JSONViewer"))
			QSKIP("JSONViewer not built");
		auto action = [this](const char* name) { return pluginAction(QStringLiteral("JSON Viewer"), QString::fromUtf8(name)); };
		QVERIFY(action("Show &JSON Viewer"));

		// Format: the editor's indentation (4 spaces after AutoDetectIndent sees none) and EOL
		newDocument(R"({"b":1,"a":[true,null,"x"]})");
		sci(SCI_SETUSETABS, 0);
		sci(SCI_SETTABWIDTH, 2);
		sci(SCI_SETEOLMODE, SC_EOL_LF);
		action("&Format JSON")->trigger();
		QCOMPARE(text(), QStringLiteral("{\n  \"b\": 1,\n  \"a\": [\n    true,\n    null,\n    \"x\"\n  ]\n}"));

		// Sort by key, then Compress
		sci(SCI_SETSEL, 0, 0);
		action("Sort by &key (ascending)")->trigger();
		QVERIFY(text().indexOf(QStringLiteral("\"a\"")) < text().indexOf(QStringLiteral("\"b\"")));
		sci(SCI_SETSEL, 0, 0);
		action("&Compress JSON")->trigger();
		QCOMPARE(text(), QStringLiteral(R"({"a":[true,null,"x"],"b":1})"));

		// comments and trailing commas are accepted (default settings)
		newDocument("{\"k\": 2, // note\n}");
		action("&Compress JSON")->trigger();
		QCOMPARE(text(), QStringLiteral(R"({"k":2})"));

		// the panel: the tree, the node path, the search
		newDocument(R"({"name":"nplx","list":[{"id":7}]})");
		action("Show &JSON Viewer")->trigger();
		QTreeWidget* tree = _npp->findChild<QTreeWidget*>();
		QWidget* panel = _npp->findChild<QWidget*>(QStringLiteral("JSONViewerPanel"));
		QVERIFY(panel);
		tree = panel->findChild<QTreeWidget*>();
		QVERIFY(tree);
		QTRY_VERIFY(panel->isVisible());
		QTreeWidgetItem* root = tree->topLevelItem(0);
		QCOMPARE(root->text(0), QStringLiteral("JSON"));
		QCOMPARE(root->childCount(), 2);
		QCOMPARE(root->child(0)->text(0), QStringLiteral("name : \"nplx\""));
		QCOMPARE(root->child(1)->text(0), QStringLiteral("list [1]"));
		QCOMPARE(root->child(1)->child(0)->child(0)->text(0), QStringLiteral("id : 7"));

		QLineEdit* search = nullptr;
		QLineEdit* path = nullptr;
		for (QLineEdit* e : panel->findChildren<QLineEdit*>())
			(e->isReadOnly() ? path : search) = e;
		QVERIFY(search && path);
		search->setText(QStringLiteral("id"));
		QMetaObject::invokeMethod(search, "returnPressed");
		QCOMPARE(tree->currentItem()->text(0), QStringLiteral("id : 7"));
		QCOMPARE(path->text(), QStringLiteral("JSON.list[0].id")); // upstream: the root is part of the path

		// a click moves the editor to the node's line
		tree->setCurrentItem(root->child(0));
		QCOMPARE(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)), 0);
		action("Show &JSON Viewer")->trigger();
		QTRY_VERIFY(!panel->isVisible());
	}
};

QTEST_MAIN(TestPorts)
#include "tst_ports.moc"
