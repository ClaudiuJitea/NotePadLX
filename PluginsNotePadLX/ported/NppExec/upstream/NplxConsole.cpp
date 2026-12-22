// This file is part of the NotePadLX port of NppExec (GPL-3.0-or-later).
//
// NPLX: the Console dock in Qt. Upstream's console logic (DlgConsole.cpp: input, history, completion, the
// find bar, keys) is kept: the widgets below answer the Win32 messages it sends to its rich edit, its
// find box, check boxes and dialog, and they pass the keys and clicks to it as EN_MSGFILTER does.
// NPLX: positions are UTF-16 code units (a character outside the BMP counts 2, Windows' rich edit too).
// NPLX: a line of the console is a paragraph; wrapped lines are not counted apart.

#include "NppExec.h"
#include "DlgConsole.h"

#include "nplx_qt.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QVBoxLayout>

#include <string>


INT_PTR CALLBACK ConsoleDlgProc(HWND, UINT, WPARAM, LPARAM);
LRESULT nplxConsoleFindKey(HWND hEd, WPARAM vk); // DlgConsole.cpp: the find box's keys


namespace
{

LRESULT sendToDialog(QWidget* dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
	return dlg ? ConsoleDlgProc(dlg, msg, wParam, lParam) : 0;
}


// a Qt key as a Windows virtual key (0: none)
WPARAM vkOf(const QKeyEvent* e)
{
	const int k = e->key();
	if (k >= Qt::Key_A && k <= Qt::Key_Z)
		return static_cast<WPARAM>(k); // 'A'..'Z'
	if (k >= Qt::Key_0 && k <= Qt::Key_9)
		return static_cast<WPARAM>(k);
	if (k >= Qt::Key_F1 && k <= Qt::Key_F12)
		return VK_F1 + static_cast<WPARAM>(k - Qt::Key_F1);
	switch (k)
	{
		case Qt::Key_Backspace: return VK_BACK;
		case Qt::Key_Tab:
		case Qt::Key_Backtab: return VK_TAB;
		case Qt::Key_Return:
		case Qt::Key_Enter: return VK_RETURN;
		case Qt::Key_Shift: return VK_SHIFT;
		case Qt::Key_Control: return VK_CONTROL;
		case Qt::Key_Alt: return VK_MENU;
		case Qt::Key_Pause: return VK_PAUSE;
		case Qt::Key_CapsLock: return VK_CAPITAL;
		case Qt::Key_Escape: return VK_ESCAPE;
		case Qt::Key_Space: return VK_SPACE;
		case Qt::Key_PageUp: return VK_PRIOR;
		case Qt::Key_PageDown: return VK_NEXT;
		case Qt::Key_End: return VK_END;
		case Qt::Key_Home: return VK_HOME;
		case Qt::Key_Left: return VK_LEFT;
		case Qt::Key_Up: return VK_UP;
		case Qt::Key_Right: return VK_RIGHT;
		case Qt::Key_Down: return VK_DOWN;
		case Qt::Key_Insert: return VK_INSERT;
		case Qt::Key_Delete: return VK_DELETE;
		default: return 0;
	}
}


// the WM_CHAR of a key (0: none)
WPARAM charOf(const QKeyEvent* e)
{
	switch (e->key())
	{
		case Qt::Key_Return:
		case Qt::Key_Enter: return '\r';
		case Qt::Key_Tab: return '\t';
		case Qt::Key_Backspace: return '\b';
		case Qt::Key_Escape: return 0x1B;
		default: break;
	}
	const QString t = e->text();
	if (t.isEmpty())
		return 0;
	if (t.size() >= 2 && t[0].isHighSurrogate())
		return static_cast<WPARAM>(QChar::surrogateToUcs4(t[0], t[1]));
	return t[0].unicode();
}


QString fromWin(const wchar_t* s, int len = -1)
{
	QString q = len < 0 ? QString::fromWCharArray(s) : QString::fromWCharArray(s, len);
	q.replace(QLatin1String("\r\n"), QLatin1String("\n"));
	q.replace(QLatin1Char('\r'), QLatin1Char('\n'));
	return q;
}


// text of the document between two positions, line breaks as '\r'
QString textRange(QTextDocument* doc, int from, int to)
{
	QTextCursor c(doc);
	c.setPosition(from);
	c.setPosition(to, QTextCursor::KeepAnchor);
	QString s = c.selectedText();
	s.replace(QChar::ParagraphSeparator, QLatin1Char('\r'));
	s.replace(QChar::LineSeparator, QLatin1Char('\r'));
	return s;
}


int copyToWide(const QString& s, wchar_t* buf, int size, bool terminate)
{
	const std::wstring w = s.toStdWString();
	int n = static_cast<int>(w.size());
	if (terminate)
	{
		if (size <= 0)
			return 0;
		n = std::min(n, size - 1);
		std::wmemcpy(buf, w.data(), static_cast<size_t>(n));
		buf[n] = 0;
	}
	else
	{
		n = std::min(n, size);
		std::wmemcpy(buf, w.data(), static_cast<size_t>(n));
	}
	return n;
}


// ===== the rich edit =====

class RichEdit : public QPlainTextEdit
{
public:
	QPointer<QWidget> dlg;

	explicit RichEdit(QWidget* parent) : QPlainTextEdit(parent)
	{
		setObjectName(QStringLiteral("console"));
		setUndoRedoEnabled(false);
		setAcceptDrops(false);
		setLineWrapMode(QPlainTextEdit::NoWrap);
		setContextMenuPolicy(Qt::CustomContextMenu);
		connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
			QMenu menu(this);
			menu.setObjectName(QStringLiteral("NppExecConsoleMenu"));
			QAction* copyAction = menu.addAction(QStringLiteral("Copy"), this, &QPlainTextEdit::copy);
			copyAction->setEnabled(textCursor().hasSelection());
			menu.addAction(QStringLiteral("Select All"), this, &QPlainTextEdit::selectAll);
			menu.exec(viewport()->mapToGlobal(pos));
		});

		nplxRegisterWindow(this, [this](UINT msg, WPARAM wParam, LPARAM lParam) { return handle(msg, wParam, lParam); });
	}

	~RichEdit() override
	{
		nplxUnregisterWindow(this);
	}

	LRESULT handle(UINT msg, WPARAM wParam, LPARAM lParam);

protected:
	void keyPressEvent(QKeyEvent* e) override;
	void keyReleaseEvent(QKeyEvent* e) override;
	void mousePressEvent(QMouseEvent* e) override;
	void mouseReleaseEvent(QMouseEvent* e) override;
	void mouseDoubleClickEvent(QMouseEvent* e) override;

	void focusInEvent(QFocusEvent* e) override
	{
		QPlainTextEdit::focusInEvent(e);
		ConsoleDlg::EnableTransparency(false);
	}

	bool canInsertFromMimeData(const QMimeData*) const override
	{
		// NPLX: pasting goes through the console's keys (Ctrl+V, Shift+Insert): no drops or middle-click paste
		return false;
	}

private:
	// sends EN_MSGFILTER: true when the control must not process the message
	bool filter(UINT msg, WPARAM wParam, LPARAM lParam, WPARAM* newWParam = nullptr)
	{
		if (!(m_eventMask & (ENM_KEYEVENTS | ENM_MOUSEEVENTS)) || !dlg)
			return false;

		MSGFILTER mf {};
		mf.nmhdr.hwndFrom = this;
		mf.nmhdr.idFrom = IDC_RE_CONSOLE;
		mf.nmhdr.code = EN_MSGFILTER;
		mf.msg = msg;
		mf.wParam = wParam;
		mf.lParam = lParam;

		QPointer<RichEdit> self(this);
		const LRESULT r = sendToDialog(dlg, WM_NOTIFY, IDC_RE_CONSOLE, reinterpret_cast<LPARAM>(&mf));
		if (!self)
			return true;
		if (newWParam)
			*newWParam = mf.wParam;
		return r != 0 || mf.msg == 0 || mf.wParam == 0 || mf.wParam != wParam;
	}

	void setSel(LONG cpMin, LONG cpMax)
	{
		const int len = document()->characterCount() - 1;
		m_hasPending = false;
		QTextCursor c = textCursor();
		if (cpMin == -1)
		{
			// deselects (the caret stays)
			c.clearSelection();
			if (cpMax == -1)
				c.movePosition(QTextCursor::End);
			setTextCursor(c);
			return;
		}
		const int a = std::clamp<int>(cpMin, 0, len);
		const int b = cpMax < 0 ? len : std::clamp<int>(cpMax, 0, len);
		c.setPosition(a);
		c.setPosition(b, QTextCursor::KeepAnchor);
		setTextCursor(c);
	}

	int lineFromChar(LPARAM pos) const
	{
		const int len = document()->characterCount() - 1;
		const int p = pos < 0 ? textCursor().selectionStart() : std::min<int>(static_cast<int>(pos), len);
		return document()->findBlock(p).blockNumber();
	}

	void applyCharFormat(WPARAM flags, const CHARFORMATW* cf);
	LRESULT findText(WPARAM flags, const FINDTEXTW* ft);
	LRESULT streamOut(WPARAM format, EDITSTREAM* es);

	DWORD m_eventMask = 0;
	DWORD m_langOptions = 0;
	int m_limit = 32767 * 1024;
	QTextCharFormat m_pending;
	bool m_hasPending = false;
	bool m_wordWrap = false;
};


void RichEdit::keyPressEvent(QKeyEvent* e)
{
	const bool alt = e->modifiers() & Qt::AltModifier;
	const WPARAM vk = vkOf(e);
	const WPARAM ch = charOf(e);

	bool swallowed = false;
	if (vk)
	{
		WPARAM changed = vk;
		swallowed = filter(alt ? WM_SYSKEYDOWN : WM_KEYDOWN, vk, 0, &changed);
		if (swallowed && changed == 0x43 && vk != 0x43 && (e->modifiers() & Qt::ControlModifier))
			copy(); // upstream turns Ctrl+X in the output into Ctrl+C
	}
	if (ch)
	{
		// as Windows' TranslateMessage, the character comes whatever happened to its key
		if (filter(alt ? WM_SYSCHAR : WM_CHAR, ch, 0))
			swallowed = true;
	}

	if (swallowed)
		return;

	if (e->matches(QKeySequence::Undo) || e->matches(QKeySequence::Redo))
		return;

	QPlainTextEdit::keyPressEvent(e);
}


void RichEdit::keyReleaseEvent(QKeyEvent* e)
{
	const WPARAM vk = vkOf(e);
	if (vk && filter((e->modifiers() & Qt::AltModifier) ? WM_SYSKEYUP : WM_KEYUP, vk, 0))
		return;
	QPlainTextEdit::keyReleaseEvent(e);
}


void RichEdit::mousePressEvent(QMouseEvent* e)
{
	if (e->button() == Qt::MiddleButton)
		return;
	if (e->button() == Qt::LeftButton && filter(WM_LBUTTONDOWN, 1, 0))
		return;
	QPlainTextEdit::mousePressEvent(e);
}


void RichEdit::mouseReleaseEvent(QMouseEvent* e)
{
	if (e->button() == Qt::MiddleButton)
		return;
	QPlainTextEdit::mouseReleaseEvent(e);
	if (e->button() == Qt::LeftButton)
		filter(WM_LBUTTONUP, 1, 0);
}


void RichEdit::mouseDoubleClickEvent(QMouseEvent* e)
{
	if (e->button() == Qt::LeftButton && filter(WM_LBUTTONDBLCLK, 1, 0))
		return;
	QPlainTextEdit::mouseDoubleClickEvent(e);
}


void RichEdit::applyCharFormat(WPARAM flags, const CHARFORMATW* cf)
{
	QTextCharFormat f;
	const DWORD mask = cf->dwMask;
	if (mask & CFM_BOLD)
		f.setFontWeight((cf->dwEffects & CFE_BOLD) ? QFont::Bold : QFont::Normal);
	if (mask & CFM_ITALIC)
		f.setFontItalic(cf->dwEffects & CFE_ITALIC);
	if (mask & CFM_UNDERLINE)
		f.setFontUnderline(cf->dwEffects & CFE_UNDERLINE);
	if (mask & CFM_STRIKEOUT)
		f.setFontStrikeOut(cf->dwEffects & CFE_STRIKEOUT);
	if (mask & CFM_COLOR)
	{
		if (cf->dwEffects & CFE_AUTOCOLOR)
			f.setForeground(palette().color(QPalette::Text));
		else
			f.setForeground(colorOf(cf->crTextColor));
	}

	QFont font = this->font();
	bool fontChanged = false;
	if ((mask & CFM_FACE) && cf->szFaceName[0])
	{
		font.setFamily(QString::fromWCharArray(cf->szFaceName));
		f.setFontFamilies({font.family()});
		fontChanged = true;
	}
	if ((mask & CFM_SIZE) && cf->yHeight > 0)
	{
		font.setPointSizeF(cf->yHeight / 20.0);
		f.setFontPointSize(cf->yHeight / 20.0);
		fontChanged = true;
	}

	if (flags & SCF_ALL)
	{
		if (fontChanged)
		{
			font.setStyleHint(QFont::TypeWriter);
			setFont(font);
			document()->setDefaultFont(font);
		}
		QTextCursor c(document());
		c.select(QTextCursor::Document);
		c.mergeCharFormat(f);
		m_hasPending = false;
		return;
	}

	if (flags & SCF_SELECTION)
	{
		QTextCursor c = textCursor();
		if (c.hasSelection())
		{
			c.mergeCharFormat(f);
		}
		else
		{
			if (!m_hasPending)
				m_pending = c.charFormat();
			m_pending.merge(f);
			m_hasPending = true;
		}
		return;
	}

	// SCF_DEFAULT: the format of new text
	if (fontChanged)
	{
		setFont(font);
		document()->setDefaultFont(font);
	}
	if (mask & CFM_COLOR)
	{
		QPalette p = palette();
		p.setColor(QPalette::Text, f.foreground().color());
		setPalette(p);
	}
}


LRESULT RichEdit::findText(WPARAM flags, const FINDTEXTW* ft)
{
	if (!ft || !ft->lpstrText || !ft->lpstrText[0])
		return -1;

	const QString what = QString::fromWCharArray(ft->lpstrText);
	const int len = document()->characterCount() - 1;
	QTextDocument::FindFlags ff;
	if (flags & FR_MATCHCASE)
		ff |= QTextDocument::FindCaseSensitively;
	if (flags & FR_WHOLEWORD)
		ff |= QTextDocument::FindWholeWords;

	const int from = std::clamp<int>(ft->chrg.cpMin < 0 ? len : ft->chrg.cpMin, 0, len);
	const int to = ft->chrg.cpMax < 0 ? (flags & FR_DOWN ? len : 0) : std::clamp<int>(ft->chrg.cpMax, 0, len);

	if (flags & FR_DOWN)
	{
		const QTextCursor c = document()->find(what, from, ff);
		if (c.isNull() || c.selectionEnd() > std::max(to, from))
			return -1;
		return c.selectionStart();
	}

	// up: a match that starts before 'from'
	const QTextCursor c = document()->find(what, from, ff | QTextDocument::FindBackward);
	if (c.isNull() || c.selectionStart() < to)
		return -1;
	return c.selectionStart();
}


LRESULT RichEdit::streamOut(WPARAM format, EDITSTREAM* es)
{
	if (!es || !es->pfnCallback)
		return 0;

	QString text = textRange(document(), 0, document()->characterCount() - 1);
	text.replace(QLatin1Char('\r'), QLatin1String("\r\n"));

	QByteArray bytes;
	if (format & SF_UNICODE)
	{
		const std::u16string u = text.toStdU16String();
		for (char16_t c : u)
		{
			bytes.append(static_cast<char>(c & 0xFF));
			bytes.append(static_cast<char>((c >> 8) & 0xFF));
		}
	}
	else
	{
		bytes = text.toLocal8Bit();
	}

	LONG total = 0;
	for (qsizetype pos = 0; pos < bytes.size();)
	{
		const LONG chunk = static_cast<LONG>(std::min<qsizetype>(4096, bytes.size() - pos));
		LONG done = 0;
		es->dwError = es->pfnCallback(es->dwCookie, reinterpret_cast<LPBYTE>(bytes.data() + pos), chunk, &done);
		if (es->dwError != 0 || done <= 0)
			break;
		pos += done;
		total += done;
	}
	return total;
}


LRESULT RichEdit::handle(UINT msg, WPARAM wParam, LPARAM lParam)
{
	QTextDocument* doc = document();
	const int len = doc->characterCount() - 1;

	switch (msg)
	{
		case EM_EXGETSEL:
		{
			auto* cr = reinterpret_cast<CHARRANGE*>(lParam);
			cr->cpMin = textCursor().selectionStart();
			cr->cpMax = textCursor().selectionEnd();
			return 0;
		}

		case EM_EXSETSEL:
		{
			const auto* cr = reinterpret_cast<const CHARRANGE*>(lParam);
			setSel(cr->cpMin, cr->cpMax);
			return textCursor().selectionEnd();
		}

		case EM_GETSEL:
		{
			const int a = textCursor().selectionStart();
			const int b = textCursor().selectionEnd();
			if (wParam)
				*reinterpret_cast<DWORD*>(wParam) = static_cast<DWORD>(a);
			if (lParam)
				*reinterpret_cast<DWORD*>(lParam) = static_cast<DWORD>(b);
			return MAKELONG(a, b);
		}

		case EM_SETSEL:
			setSel(static_cast<LONG>(wParam), static_cast<LONG>(lParam));
			return 0;

		case EM_EXLIMITTEXT:
		case EM_LIMITTEXT:
			m_limit = lParam > 0 ? static_cast<int>(lParam) : (msg == EM_LIMITTEXT && wParam > 0 ? static_cast<int>(wParam) : 32767 * 1024);
			return 0;

		case EM_EXLINEFROMCHAR:
			return lineFromChar(lParam);

		case EM_LINEFROMCHAR:
			return lineFromChar(static_cast<LPARAM>(static_cast<INT_PTR>(wParam)));

		case EM_GETEVENTMASK:
			return m_eventMask;

		case EM_SETEVENTMASK:
		{
			const DWORD prev = m_eventMask;
			m_eventMask = static_cast<DWORD>(lParam);
			return prev;
		}

		case EM_GETLINE:
		{
			auto* buf = reinterpret_cast<wchar_t*>(lParam);
			const int size = *reinterpret_cast<WORD*>(buf);
			const QTextBlock b = doc->findBlockByNumber(static_cast<int>(wParam));
			if (!b.isValid())
				return 0;
			QString t = b.text();
			if (b.next().isValid())
				t += QLatin1Char('\r');
			return copyToWide(t, buf, size, false);
		}

		case EM_GETLINECOUNT:
			return doc->blockCount();

		case EM_GETMODIFY:
			return doc->isModified() ? TRUE : FALSE;

		case EM_SETMODIFY:
			doc->setModified(wParam != 0);
			return 0;

		case EM_GETTEXTRANGE:
		{
			auto* tr = reinterpret_cast<TEXTRANGEW*>(lParam);
			const int a = std::clamp<int>(tr->chrg.cpMin, 0, len);
			const int b = tr->chrg.cpMax < 0 ? len : std::clamp<int>(tr->chrg.cpMax, a, len);
			const QString t = textRange(doc, a, b);
			return copyToWide(t, tr->lpstrText, static_cast<int>(t.size()) + 1, true);
		}

		case EM_GETTEXTLENGTHEX:
			return len;

		case EM_LINEINDEX:
		{
			const int line = static_cast<int>(static_cast<INT_PTR>(wParam));
			const QTextBlock b = line < 0 ? textCursor().block() : doc->findBlockByNumber(line);
			return b.isValid() ? b.position() : -1;
		}

		case EM_LINELENGTH:
		{
			const INT_PTR pos = static_cast<INT_PTR>(wParam);
			const QTextBlock b = doc->findBlock(pos < 0 ? textCursor().position() : std::min<int>(static_cast<int>(pos), len));
			return b.isValid() ? b.length() - 1 : 0;
		}

		case EM_LINESCROLL:
		{
			QScrollBar* sb = verticalScrollBar();
			sb->setValue(sb->value() + static_cast<int>(lParam));
			return TRUE;
		}

		case EM_GETFIRSTVISIBLELINE:
			return firstVisibleBlock().blockNumber();

		case EM_REPLACESEL:
		{
			QString text = fromWin(reinterpret_cast<const wchar_t*>(lParam));
			QTextCursor c = textCursor();
			const int room = m_limit - (len - (c.selectionEnd() - c.selectionStart()));
			if (room <= 0)
				return 0;
			if (text.size() > room)
				text.truncate(room);
			if (m_hasPending)
				c.insertText(text, m_pending);
			else
				c.insertText(text);
			setTextCursor(c);
			return 0;
		}

		case EM_SCROLLCARET:
			ensureCursorVisible();
			return 0;

		case EM_SETCHARFORMAT:
			applyCharFormat(wParam, reinterpret_cast<const CHARFORMATW*>(lParam));
			return TRUE;

		case EM_GETCHARFORMAT:
		{
			auto* cf = reinterpret_cast<CHARFORMATW*>(lParam);
			const QTextCharFormat f = textCursor().charFormat();
			const QFont font = f.font();
			cf->dwMask = CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE | CFM_COLOR | CFM_FACE | CFM_SIZE;
			cf->dwEffects = (font.bold() ? CFE_BOLD : 0) | (font.italic() ? CFE_ITALIC : 0) |
					(font.underline() ? CFE_UNDERLINE : 0);
			cf->crTextColor = colorRefOf(f.foreground().style() == Qt::NoBrush ? palette().color(QPalette::Text) : f.foreground().color());
			cf->yHeight = static_cast<LONG>(this->font().pointSizeF() * 20);
			const std::wstring face = this->font().family().toStdWString();
			wcsncpy_s(cf->szFaceName, LF_FACESIZE, face.c_str(), _TRUNCATE);
			return cf->dwMask;
		}

		case EM_SETBKGNDCOLOR:
		{
			QPalette p = palette();
			const QColor prev = p.color(QPalette::Base);
			p.setColor(QPalette::Base, wParam ? QApplication::palette().color(QPalette::Base) : colorOf(static_cast<COLORREF>(lParam)));
			setPalette(p);
			return colorRefOf(prev);
		}

		case EM_STREAMOUT:
			return streamOut(wParam, reinterpret_cast<EDITSTREAM*>(lParam));

		case EM_SETLANGOPTIONS:
			m_langOptions = static_cast<DWORD>(lParam);
			return TRUE;

		case EM_GETLANGOPTIONS:
			return m_langOptions;

		case EM_SETTEXTMODE:
			return 0;

		case EM_SETTARGETDEVICE:
			// as upstream uses it: line width 0 wraps, 1 does not
			m_wordWrap = (lParam == 0);
			setLineWrapMode(m_wordWrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
			return TRUE;

		case EM_FINDTEXT:
		case EM_FINDTEXTW:
			return findText(wParam, reinterpret_cast<const FINDTEXTW*>(lParam));

		case EM_SETREADONLY:
			setReadOnly(wParam != 0);
			return TRUE;

		case WM_SETTEXT:
			m_hasPending = false;
			setPlainText(fromWin(reinterpret_cast<const wchar_t*>(lParam)));
			return TRUE;

		case WM_GETTEXT:
			return copyToWide(textRange(doc, 0, len), reinterpret_cast<wchar_t*>(lParam), static_cast<int>(wParam), true);

		case WM_GETTEXTLENGTH:
			return len;

		case WM_SETREDRAW:
			setUpdatesEnabled(wParam != 0);
			if (wParam)
				viewport()->update();
			return 0;

		case WM_SETFOCUS:
			setFocus();
			return 0;

		case WM_SETFONT:
			if (wParam)
				setFont(fontFromLogFont(*reinterpret_cast<const LOGFONTW*>(wParam)));
			return 0;

		default:
			return 0;
	}
}


// ===== the find box, the check boxes and the close button =====

class FindEdit : public QLineEdit
{
public:
	explicit FindEdit(QWidget* parent) : QLineEdit(parent)
	{
		setObjectName(QStringLiteral("find"));
		nplxRegisterWindow(this, [this](UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
			switch (msg)
			{
				case WM_GETTEXT:
					return copyToWide(text(), reinterpret_cast<wchar_t*>(lParam), static_cast<int>(wParam), true);
				case WM_GETTEXTLENGTH:
					return text().toStdWString().size();
				case WM_SETTEXT:
					setText(QString::fromWCharArray(reinterpret_cast<const wchar_t*>(lParam)));
					return TRUE;
				case WM_SETFOCUS:
					setFocus();
					return 0;
				default:
					return 0;
			}
		});
	}

	~FindEdit() override
	{
		nplxUnregisterWindow(this);
	}

protected:
	void keyPressEvent(QKeyEvent* e) override
	{
		const int k = e->key();
		if (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_F3 || k == Qt::Key_Escape)
		{
			if (nplxConsoleFindKey(this, vkOf(e)))
				return;
		}
		QLineEdit::keyPressEvent(e);
	}
};


class CheckBox : public QCheckBox
{
public:
	CheckBox(const QString& text, const char* name, int id, QWidget* dlgWidget) : QCheckBox(text, dlgWidget)
	{
		setObjectName(QLatin1String(name));
		nplxRegisterWindow(this, [this](UINT msg, WPARAM wParam, LPARAM) -> LRESULT {
			switch (msg)
			{
				case BM_GETCHECK:
					return isChecked() ? BST_CHECKED : BST_UNCHECKED;
				case BM_SETCHECK:
				{
					const QSignalBlocker blocker(this);
					setChecked(wParam == BST_CHECKED);
					return 0;
				}
				case WM_SETFOCUS:
					setFocus();
					return 0;
				default:
					return 0;
			}
		});
		connect(this, &QCheckBox::clicked, this, [this, id, dlgWidget] {
			sendToDialog(dlgWidget, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(this));
		});
	}

	~CheckBox() override
	{
		nplxUnregisterWindow(this);
	}
};


// ===== the dialog =====

class ConsoleWidget : public QWidget
{
public:
	RichEdit* edit;
	QWidget* findBar;

	ConsoleWidget()
	{
		setObjectName(QStringLiteral("NppExecConsole"));
		setFocusPolicy(Qt::StrongFocus);

		edit = new RichEdit(this);
		edit->dlg = this;

		findBar = new QWidget(this);
		findBar->setObjectName(QStringLiteral("findBar"));
		auto* btClose = new QPushButton(QStringLiteral("X"), findBar);
		btClose->setObjectName(QStringLiteral("findClose"));
		btClose->setFixedWidth(btClose->fontMetrics().horizontalAdvance(QStringLiteral("XX")) + 12);
		btClose->setFocusPolicy(Qt::TabFocus);
		auto* find = new FindEdit(findBar);
		auto* chCase = new CheckBox(QStringLiteral("Match &case"), "matchCase", IDC_CH_CASE, this);
		auto* chWrap = new CheckBox(QStringLiteral("Word &wrap"), "wordWrap", IDC_CH_WORDWRAP, this);
		auto* chHide = new CheckBox(QStringLiteral("Hide &toggled Console"), "hideToggled", IDC_CH_HIDETOGGLED, this);
		auto* chTab = new CheckBox(QStringLiteral("Tab = \\t"), "tabAsChar", IDC_CH_TABASCHAR, this);
		for (QWidget* w : std::initializer_list<QWidget*> {chCase, chWrap, chHide, chTab})
			w->setParent(findBar);

		connect(btClose, &QPushButton::clicked, this, [this] {
			sendToDialog(this, WM_COMMAND, MAKEWPARAM(IDC_BT_FINDCLOSE, BN_CLICKED), 0);
		});
		nplxRegisterWindow(btClose, [](UINT, WPARAM, LPARAM) -> LRESULT { return 0; });

		auto* row = new QHBoxLayout(findBar);
		row->setContentsMargins(2, 2, 2, 2);
		row->addWidget(btClose);
		row->addWidget(find, 1);
		row->addWidget(chCase);
		row->addWidget(chWrap);
		row->addWidget(chHide);
		row->addWidget(chTab);

		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		layout->addWidget(edit, 1);
		layout->addWidget(findBar);

		nplxSetDlgItem(this, IDC_RE_CONSOLE, edit);
		nplxSetDlgItem(this, IDC_ED_FIND, find);
		nplxSetDlgItem(this, IDC_CH_CASE, chCase);
		nplxSetDlgItem(this, IDC_BT_FINDCLOSE, btClose);
		nplxSetDlgItem(this, IDC_CH_WORDWRAP, chWrap);
		nplxSetDlgItem(this, IDC_CH_HIDETOGGLED, chHide);
		nplxSetDlgItem(this, IDC_CH_TABASCHAR, chTab);
		m_closeButton = btClose;

		// the find bar's widgets are shown and hidden one by one (enableFindControls): the bar follows them
		find->installEventFilter(this);

		nplxRegisterWindow(this, [this](UINT msg, WPARAM wParam, LPARAM lParam) -> LRESULT {
			if (msg == WM_SETFOCUS)
			{
				edit->setFocus();
				return 0;
			}
			if (msg == WM_SETTEXT)
			{
				setWindowTitle(QString::fromWCharArray(reinterpret_cast<const wchar_t*>(lParam)));
				return TRUE;
			}
			return sendToDialog(this, msg, wParam, lParam);
		});
	}

	~ConsoleWidget() override
	{
		sendToDialog(this, WM_DESTROY, 0, 0);
		nplxUnregisterWindow(m_closeButton);
		nplxUnregisterWindow(this);
		for (int id : {IDC_RE_CONSOLE, IDC_ED_FIND, IDC_CH_CASE, IDC_BT_FINDCLOSE, IDC_CH_WORDWRAP, IDC_CH_HIDETOGGLED, IDC_CH_TABASCHAR})
			nplxSetDlgItem(this, id, nullptr);
	}

protected:
	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (e->type() == QEvent::ShowToParent || e->type() == QEvent::HideToParent)
			findBar->setVisible(static_cast<QWidget*>(o)->isVisibleTo(findBar));
		return QWidget::eventFilter(o, e);
	}

	void showEvent(QShowEvent* e) override
	{
		QWidget::showEvent(e);
		watchDock();
		if (!e->spontaneous())
			sendToDialog(this, WM_SHOWWINDOW, TRUE, 0);
	}

	void hideEvent(QHideEvent* e) override
	{
		QWidget::hideEvent(e);
		if (e->spontaneous())
			return;

		// NPLX: closing the dock is upstream's DMN_CLOSE (when NppExec did not hide it itself)
		QDockWidget* dock = dockOf();
		if (dock && dock->isHidden() && Runtime::GetNppExec()._consoleIsVisible && !m_closing)
		{
			m_closing = true;
			::SetWindowLongPtr(this, DWLP_MSGRESULT, 0);
			NMHDR nmh {};
			nmh.hwndFrom = this;
			nmh.code = DMN_CLOSE;
			sendToDialog(this, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&nmh));
			m_closing = false;
			if (::GetWindowLongPtr(this, DWLP_MSGRESULT) == 1)
			{
				// upstream does not close the Console now (a script is still running, it asks first)
				QPointer<ConsoleWidget> self(this);
				QMetaObject::invokeMethod(this, [self] {
					if (self)
						Runtime::GetNppExec().SendNppMsg(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(self.data()));
				}, Qt::QueuedConnection);
			}
		}
	}

private:
	QDockWidget* dockOf() const
	{
		for (QWidget* p = parentWidget(); p; p = p->parentWidget())
		{
			if (auto* d = qobject_cast<QDockWidget*>(p))
				return d;
		}
		return nullptr;
	}

	void watchDock()
	{
		QDockWidget* dock = dockOf();
		if (!dock || dock == m_dock)
			return;
		m_dock = dock;
		connect(dock, &QDockWidget::topLevelChanged, this, [this](bool floating) {
			NMHDR nmh {};
			nmh.hwndFrom = this;
			nmh.code = floating ? DMN_FLOAT : DMN_DOCK;
			sendToDialog(this, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&nmh));
		});
		NMHDR nmh {};
		nmh.hwndFrom = this;
		nmh.code = dock->isFloating() ? DMN_FLOAT : DMN_DOCK;
		sendToDialog(this, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&nmh));
	}

	QPointer<QDockWidget> m_dock;
	QWidget* m_closeButton = nullptr;
	bool m_closing = false;
};

} // anonymous namespace


// creates the Console (upstream: CreateDialog(IDD_CONSOLE, ConsoleDlgProc))
HWND nplxCreateConsoleDialog()
{
	HWND h = nullptr;
	nplxCallOnGui([&] {
		auto* w = new ConsoleWidget;
		w->setWindowTitle(QStringLiteral("Console"));
		h = w;
		ConsoleDlgProc(w, WM_INITDIALOG, 0, 0);
	});
	return h;
}


// "Hide toggled Console": a floating Console fades while the editor has the focus
bool nplxSetConsoleTransparency(HWND hDlg, bool bTransparent)
{
	auto* w = static_cast<QWidget*>(hDlg);
	if (!w)
		return false;
	QWidget* top = w->window();
	if (top == w || !top->isWindow() || top->inherits("QMainWindow"))
		return false;
	const qreal opacity = bTransparent ? 48 / 255.0 : 1.0;
	if (qFuzzyCompare(top->windowOpacity(), opacity))
		return false;
	top->setWindowOpacity(opacity);
	return true;
}
