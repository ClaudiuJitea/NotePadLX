// Visual Studio Line Copy for NotePadLX: CopyAllowLine and CutAllowLine, the commands of the Notepad++ plugin of the
// same name (https://sourceforge.net/projects/notepad-visualstudiolinecopy/, Mackenzie Zastrow, Derek Brown).
// NPLX: an independent implementation of its documented behaviour (the upstream source has no licence; none of its
// code is used). GPL v3 or later (see LICENSE).
//
// Upstream binds the commands to Ctrl+C and Ctrl+X. Two Qt actions on one key cancel each other, so here the keys
// are taken by an event filter only when the selection is empty (copy / cut of the whole line); with a selection,
// NotePadLX's own Copy / Cut run as usual. "Use Ctrl+C / Ctrl+X" (on by default) switches that off.

#include <QApplication>
#include <QKeyEvent>
#include <QWidget>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[4];
	bool useKeys = false;
	bool hasFocus = true;
	NppHandle view = nullptr;

	LRESULT call(UINT msg, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sciOn(view ? view : nplx::host().currentView(), msg, w, l); }

	bool isEmptySelection() { return call(SCI_GETSELECTIONSTART) == call(SCI_GETSELECTIONEND); }

	// Copies the selected text if text is selected, or the current line if no text is selected
	void copyAllowLine()
	{
		view = nplx::host().currentView();
		call(SCI_COPYALLOWLINE);
	}

	// Cuts the selected text if text is selected, or the current line if no text is selected
	void cutAllowLine()
	{
		view = nplx::host().currentView();
		if (isEmptySelection())
		{
			call(SCI_COPYALLOWLINE);
			call(SCI_LINEDELETE);
		}
		else
			call(SCI_CUT);
	}

	class KeyFilter : public QObject
	{
	public:
		bool eventFilter(QObject* watched, QEvent* event) override
		{
			const QEvent::Type t = event->type();
			if ((t != QEvent::ShortcutOverride && t != QEvent::KeyPress) || watched != QApplication::focusWidget())
				return false;
			auto* ke = static_cast<QKeyEvent*>(event);
			if (ke->modifiers() != Qt::ControlModifier || (ke->key() != Qt::Key_C && ke->key() != Qt::Key_X))
				return false;
			if (!hasFocus || !view || call(SCI_GETSELECTIONS) > 1 || !isEmptySelection())
				return false;
			if (t == QEvent::ShortcutOverride)
			{
				event->accept();
				return true;
			}
			if (ke->key() == Qt::Key_C)
				call(SCI_COPYALLOWLINE);
			else
			{
				call(SCI_COPYALLOWLINE);
				call(SCI_LINEDELETE);
			}
			return true;
		}
	};

	KeyFilter* keyFilter = nullptr;

	struct UnloadGuard
	{
		~UnloadGuard()
		{
			if (keyFilter && QCoreApplication::instance())
				QCoreApplication::instance()->removeEventFilter(keyFilter);
		}
	} unloadGuard;

	nplx::Settings& settings()
	{
		static nplx::Settings s("VisualStudioLineCopy");
		return s;
	}

	void setUseKeys(bool on)
	{
		useKeys = on;
		if (!keyFilter)
			keyFilter = new KeyFilter;
		if (on)
			qApp->installEventFilter(keyFilter);
		else
			qApp->removeEventFilter(keyFilter);
		nplx::host().setMenuCheck(funcItem[3], on);
	}

	void toggleKeys()
	{
		setUseKeys(!useKeys);
		settings().setBool("Settings", "UseCtrlCX", useKeys);
		settings().save();
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "CopyAllowLine");
			funcItem[0]._pFunc = copyAllowLine;
			nplx::setItemName(funcItem[1], "CutAllowLine");
			funcItem[1]._pFunc = cutAllowLine;
			// funcItem[2]: separator
			nplx::setItemName(funcItem[3], "Use Ctrl+C / Ctrl+X");
			funcItem[3]._pFunc = toggleKeys;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case SCN_FOCUSIN:
				hasFocus = true;
				view = n->nmhdr.hwndFrom;
				break;
			case SCN_FOCUSOUT:
				hasFocus = false;
				break;
			case NPPN_READY:
				view = nplx::host().currentView();
				setUseKeys(settings().getBool("Settings", "UseCtrlCX", true));
				break;
			case NPPN_BUFFERACTIVATED:
				view = nplx::host().currentView();
				break;
			case NPPN_SHUTDOWN:
				if (keyFilter)
				{
					qApp->removeEventFilter(keyFilter);
					delete keyFilter;
					keyFilter = nullptr;
				}
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Visual Studio Line Copy", funcItem, 4, notify, message)
