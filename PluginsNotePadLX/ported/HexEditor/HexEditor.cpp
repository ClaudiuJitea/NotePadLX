// HEX-Editor for NotePadLX: a port to Linux/Qt of the HEX-Editor Notepad++ plugin, version 0.9.14.
// Copyright (C)2006 Jens Lorenz <jens.plugin.npp@gmx.de>; later versions by Christian Grasser. GPL-2.0, see LICENSE.
//
// From NPP_HexEditor/HexEditor/src: Hex.cpp (the menu, HexEditor.ini, the compare, the auto start and the commands that
// are taken over while the hex view is shown), HEXDialog.cpp (the hex view: drawing, cursor, selection, keys, mouse,
// clipboard, bookmarks, the context menu), UserDlg/* (Go To, Find/Replace, Pattern Replace / Insert Columns, Compare),
// OptionDlg/* (Options, Column Count / Address Width) and misc/MultiTypeCombo.cpp (the hex / ANSI / Unicode boxes).
//
// NPLX: the hex view is a Qt widget laid over the Scintilla view of the document (upstream: a ListView over the view,
//       the Scintilla window hidden). It reads and writes the Scintilla text directly, as upstream, so Undo/Redo work.
// NPLX: upstream subclasses the Notepad++ window to take Cut/Copy/Paste/Delete/Select All, the binary copy/paste,
//       Zoom, Find/Replace/Find Next/Go To and the bookmark commands while the hex view is shown. Here the hex view
//       takes the keyboard shortcuts NotePadLX has for these commands while it has the focus (and the usual keys when
//       a command has none); a click on such an item of the main menu works on the text under the hex view.
// NPLX: the state of each document (layout, cursor, bookmarks) is kept per buffer and view (upstream: per file name).
// NPLX: a compare result is kept in memory (upstream: a .cmp file in plugins/Config/HexEditor/Compare).
// NPLX: on leaving the hex view, the text is encoded back (NPPM_ENCODESCI) only when it was decoded on entering
//       (UTF-8 with BOM, UTF-16); upstream encodes every document.
// NPLX: a document in a character set (Format > Character sets; on Linux every file that is not UTF-8 opens in one,
//       and Scintilla holds its text as UTF-8) is turned into the bytes of its character set on entering and back into
//       text on leaving (NPPM_NPLX_CHARSETBYTES), as upstream decodes UTF-16 documents; so the hex view shows the bytes
//       of the file. Upstream, on Windows, gets the bytes of such files as ANSI text.
// NPLX: "Help..." shows the About box with the help text of upstream's Help dialog (no logo, no e-mail link).
// NPLX: the colors are picked with the desktop's color dialog (upstream: a color combo box).
// NPLX: "Insert Columns..." inserts the columns into every row, the last one too (upstream: all but the last row).
// NPLX: pasting a block (box) at the cursor keeps the following rows aligned (upstream: shifts them by the width).
// NPLX: the NativeLang translations (HexEditor.ini of NativeLang) are not read.

#include <QAbstractScrollArea>
#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollBar>
#include <QSlider>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "NplxPluginKit.h"
#include "menuCmdID.h"
#include "nplx_port_info.h"

namespace
{
using nplx::host;

constexpr const char* PLUGIN_NAME = "HEX-Editor";
constexpr const char* SECTION = "HEX-Editor"; // dlgEditor

enum { HEX_BYTE = 1, HEX_WORD = 2, HEX_DWORD = 4, HEX_LONG = 8 };
const int g_iFontSize[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 22 };
constexpr int G_FONTSIZE_MAX = 10;
constexpr int FONTSIZE_DEFAULT = 6; // 16
constexpr qint64 AUTOSTART_MAX = 1024000;
constexpr int LINE_OFFSET = 1;

// eNppCoding
enum class Coding { Ansi, Utf8, Utf8Bom, Ucs2Be, Ucs2Le };

constexpr quint32 rgb(int r, int g, int b) { return quint32(r) | (quint32(g) << 8) | (quint32(b) << 16); }
QColor color(quint32 c) { return QColor(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff)); }
quint32 colorref(const QColor& c) { return rgb(c.red(), c.green(), c.blue()); }

QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string ss(const QString& s) { return s.toStdString(); }

// tProp: the settings of HexEditor.ini
struct Props
{
	int addWidth = 8;
	int columns = 16;
	int bits = HEX_BYTE;
	bool isBin = false;
	bool isLittle = false;
	QString extensions;
	QString percent;
	quint32 rgbRegTxt = rgb(0x00, 0x00, 0x00);
	quint32 rgbRegBk = rgb(0xFF, 0xFF, 0xFF);
	quint32 rgbSelTxt = rgb(0xFF, 0xFF, 0xFF);
	quint32 rgbSelBk = rgb(0x88, 0x88, 0xff);
	quint32 rgbDiffTxt = rgb(0xFF, 0xFF, 0xFF);
	quint32 rgbDiffBk = rgb(0xff, 0x88, 0x88);
	quint32 rgbBkMkTxt = rgb(0xFF, 0xFF, 0xFF);
	quint32 rgbBkMkBk = rgb(0xFF, 0x00, 0x00);
	quint32 rgbCurLine = rgb(0xDF, 0xDF, 0xDF);
	QString fontName = QStringLiteral("Courier New");
	int fontSizeElem = FONTSIZE_DEFAULT;
	bool isCapital = false;
	bool isBold = false;
	bool isItalic = false;
	bool isUnderline = false;
	bool isFocusRect = false;
};

Props g_prop;
bool g_gotoIsHex = false;
std::unique_ptr<nplx::Settings> g_ini;

void loadSettings()
{
	g_ini = std::make_unique<nplx::Settings>("HexEditor");
	g_ini->load();
	auto i = [](const char* key, long long def) {
		const std::string v = g_ini->get(SECTION, key);
		bool ok = false;
		const long long n = qs(v).trimmed().toLongLong(&ok);
		return ok ? n : def;
	};
	g_prop.addWidth = int(i("Address Width", 8));
	g_prop.columns = int(i("Columns", 16));
	g_prop.bits = int(i("Bits", HEX_BYTE));
	g_prop.isBin = i("Binary", 0) != 0;
	g_prop.isLittle = i("Little", 0) != 0;
	g_prop.extensions = qs(g_ini->get(SECTION, "Extensions"));
	g_prop.percent = qs(g_ini->get(SECTION, "Autostart Percent")).left(3);
	g_prop.rgbRegTxt = quint32(i("RGB Regular Text", rgb(0x00, 0x00, 0x00)));
	g_prop.rgbRegBk = quint32(i("RGB Regular Background", rgb(0xFF, 0xFF, 0xFF)));
	g_prop.rgbSelTxt = quint32(i("RGB Selection Text", rgb(0xFF, 0xFF, 0xFF)));
	g_prop.rgbSelBk = quint32(i("RGB Selection Background", rgb(0x88, 0x88, 0xff)));
	g_prop.rgbDiffTxt = quint32(i("RGB Difference Text", rgb(0xFF, 0xFF, 0xFF)));
	g_prop.rgbDiffBk = quint32(i("RGB Difference Background", rgb(0xff, 0x88, 0x88)));
	g_prop.rgbBkMkTxt = quint32(i("RGB Bookmark Text", rgb(0xFF, 0xFF, 0xFF)));
	g_prop.rgbBkMkBk = quint32(i("RGB Bookmark Background", rgb(0xFF, 0x00, 0x00)));
	g_prop.rgbCurLine = quint32(i("RGB Current Line", rgb(0xDF, 0xDF, 0xDF)));
	g_prop.fontName = qs(g_ini->get(SECTION, "Font Name", "Courier New"));
	g_prop.fontSizeElem = int(i("Font Size", FONTSIZE_DEFAULT));
	if (g_prop.fontSizeElem < 0 || g_prop.fontSizeElem >= G_FONTSIZE_MAX)
		g_prop.fontSizeElem = FONTSIZE_DEFAULT;
	g_prop.isCapital = i("Capitel", 0) != 0;
	g_prop.isBold = i("Bold", 0) != 0;
	g_prop.isItalic = i("Italic", 0) != 0;
	g_prop.isUnderline = i("Underline", 0) != 0;
	g_prop.isFocusRect = i("Focus Rect", 0) != 0;
	g_gotoIsHex = i("GotoIsHex", 0) != 0;
	// sane layout values (upstream trusts the file)
	if (g_prop.bits != HEX_BYTE && g_prop.bits != HEX_WORD && g_prop.bits != HEX_DWORD && g_prop.bits != HEX_LONG)
		g_prop.bits = HEX_BYTE;
	if (g_prop.columns < 1 || g_prop.columns > 128 / g_prop.bits)
		g_prop.columns = 16 / std::min(g_prop.bits, 16);
	if (g_prop.addWidth < 4 || g_prop.addWidth > 16)
		g_prop.addWidth = 8;
}

void saveSettings()
{
	if (!g_ini)
		return;
	auto& s = *g_ini;
	s.setInt(SECTION, "Address Width", g_prop.addWidth);
	s.setInt(SECTION, "Columns", g_prop.columns);
	s.setInt(SECTION, "Bits", g_prop.bits);
	s.setInt(SECTION, "Binary", g_prop.isBin);
	s.setInt(SECTION, "Little", g_prop.isLittle);
	s.set(SECTION, "Extensions", ss(g_prop.extensions));
	s.set(SECTION, "Autostart Percent", ss(g_prop.percent));
	s.set(SECTION, "RGB Regular Text", std::to_string(g_prop.rgbRegTxt));
	s.set(SECTION, "RGB Regular Background", std::to_string(g_prop.rgbRegBk));
	s.set(SECTION, "RGB Selection Text", std::to_string(g_prop.rgbSelTxt));
	s.set(SECTION, "RGB Selection Background", std::to_string(g_prop.rgbSelBk));
	s.set(SECTION, "RGB Difference Text", std::to_string(g_prop.rgbDiffTxt));
	s.set(SECTION, "RGB Difference Background", std::to_string(g_prop.rgbDiffBk));
	s.set(SECTION, "RGB Bookmark Text", std::to_string(g_prop.rgbBkMkTxt));
	s.set(SECTION, "RGB Bookmark Background", std::to_string(g_prop.rgbBkMkBk));
	s.set(SECTION, "RGB Current Line", std::to_string(g_prop.rgbCurLine));
	s.set(SECTION, "Font Name", ss(g_prop.fontName));
	s.setInt(SECTION, "Font Size", g_prop.fontSizeElem);
	s.setInt(SECTION, "Capitel", g_prop.isCapital);
	s.setInt(SECTION, "Bold", g_prop.isBold);
	s.setInt(SECTION, "Italic", g_prop.isItalic);
	s.setInt(SECTION, "Underline", g_prop.isUnderline);
	s.setInt(SECTION, "Focus Rect", g_prop.isFocusRect);
	s.setInt(SECTION, "GotoIsHex", g_gotoIsHex);
	s.save();
}

QString hexByte(unsigned char b)
{
	static const char* lower = "0123456789abcdef";
	static const char* upper = "0123456789ABCDEF";
	const char* d = g_prop.isCapital ? upper : lower;
	return QString(QLatin1Char(d[b >> 4])) + QLatin1Char(d[b & 0x0f]);
}

QString binByte(unsigned char b)
{
	QString s(8, QLatin1Char('0'));
	for (int i = 0; i < 8; ++i)
		if (b & (0x80 >> i))
			s[i] = QLatin1Char('1');
	return s;
}

QChar dumpChar(unsigned char b) { return (b >= 0x20 && b < 0x7f) ? QChar(QLatin1Char(char(b))) : QChar(QLatin1Char('.')); }

int hexValue(QChar c)
{
	const ushort u = c.unicode();
	if (u >= '0' && u <= '9')
		return u - '0';
	if (u >= 'a' && u <= 'f')
		return u - 'a' + 10;
	if (u >= 'A' && u <= 'F')
		return u - 'A' + 10;
	return -1;
}

// ChangeClipboardDataToHex: "41 42 43"
QString bytesToHexText(const QByteArray& bytes)
{
	QStringList parts;
	parts.reserve(bytes.size());
	for (char c : bytes)
		parts << hexByte(static_cast<unsigned char>(c));
	return parts.join(QLatin1Char(' '));
}

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

void littleReplaceError()
{
	nplx::messageBox("Hex-Editor Error",
		"In Little-Endian-Mode the replacing values could only be column\n"
		"wise. For example in 16-bit mode the find length could be 2 and\n"
		"replace length 8 or other way round.",
		true);
}

void littleDeleteError()
{
	nplx::messageBox("Hex-Editor Error", "In Little-Endian-Mode deleting of values could only be column wise.", true);
}

void maxColumnsError(const char* title = "Hex-Editor") { nplx::messageBox(title, "Maximum of 128 bytes can be shown in a row.", true); }

// ---------------------------------------------------------------------------------------------------------------
// the compare result: one flag per column item (bits bytes), shared by the two documents compared

struct CmpResult
{
	std::vector<char> diff;
};

// tHexProp: the state of one document in one view
struct DocState
{
	bool visible = false;
	bool isModified = false;
	bool decoded = false;  // NPPM_DECODESCI was done on entering
	int addWidth = 8;
	int columns = 16;
	int bits = 1;
	bool isBin = false;
	bool isLittle = false;
	int fontZoom = 0;
	qint64 aRow = 0, cRow = 0; // anchor and cursor: row and column (0..VIEW_ROW, VIEW_ROW = the end of the row)
	int aCol = 0, cCol = 0;
	int digit = 0;             // the digit of the byte at the cursor (hex field, no selection)
	bool editHex = true;       // eEdit: HEX_EDIT_HEX or HEX_EDIT_ASCII
	bool block = false;        // eSel: HEX_SEL_BLOCK
	qint64 firstRow = 0;
	Coding codePage = Coding::Ansi;
	int charset = 0;       // the code page of the character set to restore on leaving (NPPM_NPLX_CHARSETBYTES)
	std::vector<qint64> bookmarks; // addresses, sorted
	std::shared_ptr<CmpResult> cmp;
};

DocState newState()
{
	DocState s;
	s.addWidth = g_prop.addWidth;
	s.columns = g_prop.columns;
	s.bits = g_prop.bits;
	s.isBin = g_prop.isBin;
	s.isLittle = g_prop.isLittle && g_prop.bits > HEX_BYTE;
	return s;
}

// the clipboard data of the last Copy (g_clipboard); kept while the clipboard still holds its text
struct HexClipboard
{
	QByteArray bytes;
	bool block = false;
	int stride = 0;
	int items = 0;
	QString text; // what was put on the clipboard
	bool valid() const { return !bytes.isEmpty() && QGuiApplication::clipboard()->text() == text; }
};
HexClipboard g_clipboard;

class HexView;
HexView* g_views[2] = { nullptr, nullptr };
HexView* currentHex();
void updateMenu();
void openFind(bool replace);
void findNextPrev(bool next, bool isVolatile);
void openGoto();

// IDM commands taken over while the hex view has the focus (upstream SubWndProcNotepad)
const int g_takenCommands[] = {
	IDM_EDIT_CUT, IDM_EDIT_COPY, IDM_EDIT_PASTE, IDM_EDIT_DELETE, IDM_EDIT_SELECTALL, IDM_EDIT_COPY_BINARY,
	IDM_EDIT_CUT_BINARY, IDM_EDIT_PASTE_BINARY, IDM_VIEW_ZOOMIN, IDM_VIEW_ZOOMOUT, IDM_VIEW_ZOOMRESTORE,
	IDM_SEARCH_FIND, IDM_SEARCH_REPLACE, IDM_SEARCH_FINDNEXT, IDM_SEARCH_FINDPREV, IDM_SEARCH_VOLATILE_FINDNEXT,
	IDM_SEARCH_VOLATILE_FINDPREV, IDM_SEARCH_GOTOLINE, IDM_SEARCH_NEXT_BOOKMARK, IDM_SEARCH_PREV_BOOKMARK,
	IDM_SEARCH_TOGGLE_BOOKMARK, IDM_SEARCH_CLEAR_BOOKMARKS, IDM_SEARCH_CUTMARKEDLINES, IDM_SEARCH_COPYMARKEDLINES,
	IDM_SEARCH_PASTEMARKEDLINES, IDM_SEARCH_DELETEMARKEDLINES,
	// ignored
	IDM_EDIT_LINE_UP, IDM_EDIT_LINE_DOWN, IDM_EDIT_DUP_LINE, IDM_EDIT_JOIN_LINES, IDM_EDIT_SPLIT_LINES,
	IDM_EDIT_BLOCK_COMMENT, IDM_EDIT_LTR, IDM_EDIT_INS_TAB, IDM_EDIT_RMV_TAB, IDM_EDIT_STREAM_COMMENT,
};

// the command whose NotePadLX shortcut is this key (MapShortCutToMenuId)
int commandOfKey(const QKeyEvent* e)
{
	const QKeySequence seq(e->modifiers() | e->key());
	if (QWidget* w = mainWindow())
	{
		for (QAction* a : w->findChildren<QAction*>())
		{
			bool isInt = false;
			const int id = a->data().toInt(&isInt);
			if (!isInt || a->menu() || std::find(std::begin(g_takenCommands), std::end(g_takenCommands), id) == std::end(g_takenCommands))
				continue;
			for (const QKeySequence& k : a->shortcuts())
				if (k == seq)
					return id;
		}
	}
	// the usual keys, when NotePadLX has no shortcut on them
	if (e->matches(QKeySequence::Copy))
		return IDM_EDIT_COPY;
	if (e->matches(QKeySequence::Cut))
		return IDM_EDIT_CUT;
	if (e->matches(QKeySequence::Paste))
		return IDM_EDIT_PASTE;
	if (e->matches(QKeySequence::SelectAll))
		return IDM_EDIT_SELECTALL;
	if (e->key() == Qt::Key_Delete && e->modifiers() == Qt::NoModifier)
		return IDM_EDIT_DELETE;
	return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// HexEdit: the hex view of one Scintilla view

class HexView : public QAbstractScrollArea
{
public:
	HexView(int index, QAbstractScrollArea* sci);

	int index() const { return _index; }
	NppHandle handle() const { return _handle; }
	QAbstractScrollArea* sciWidget() const { return _sci; }
	UINT_PTR buffer() const { return _buffer; }
	DocState* st() { auto it = _docs.find(_buffer); return it == _docs.end() ? nullptr : &it->second; }
	const DocState* st() const { auto it = _docs.find(_buffer); return it == _docs.end() ? nullptr : &it->second; }
	bool isShown() const { const DocState* s = st(); return s && s->visible && _buffer != 0; }
	DocState* stateOf(UINT_PTR id) { auto it = _docs.find(id); return it == _docs.end() ? nullptr : &it->second; }

	void setBuffer(UINT_PTR id);
	void forget(UINT_PTR id);
	void toggle();
	void applyVisibility();
	void textChanged();
	void settingsChanged();

	LRESULT S(UINT msg, WPARAM w = 0, LPARAM l = 0) const { return host().sciOn(_handle, msg, w, l); }
	qint64 length() const { return S(SCI_GETLENGTH); }
	int viewRow() const { const DocState* s = st(); return s ? s->columns * s->bits : 16; }
	int factor() const { const DocState* s = st(); return (s && s->isBin) ? 8 : 2; }
	unsigned char byteAt(qint64 off) const { return static_cast<unsigned char>(S(SCI_GETCHARAT, static_cast<WPARAM>(off))); }
	QByteArray docRange(qint64 start, qint64 end) const;
	qint64 byteOf(qint64 p) const;  // the document offset shown at display position p (little endian)
	QByteArray displayRange(qint64 start, qint64 end) const;

	// positions (GetAnchor / GetCurrentPos)
	qint64 anchorPos() const { const DocState* s = st(); return s ? s->aRow * viewRow() + s->aCol : 0; }
	qint64 cursorPos() const { const DocState* s = st(); return s ? s->cRow * viewRow() + s->cCol : 0; }
	bool isSel() const { return anchorPos() != cursorPos(); }
	void setSelection(qint64 a, qint64 c, bool block = false, bool isEnd = false);
	void setPosition(qint64 p, int digit = 0);
	void selectAll();
	qint64 rowCount() const;
	qint64 currentLine() const { const DocState* s = st(); return s ? s->cRow : 0; }
	void setCurrentLine(qint64 line);
	void ensureCursorVisible(int where = 0); // 0 nearest, 1 top, 2 middle, 3 bottom

	// edits (replaceLittleToBig): display positions; false and a message on an alignment error in little endian
	enum class Edit { Ok, Start, Stride };
	Edit replaceDisplay(qint64 start, qint64 oldLength, const QByteArray& displayBytes);
	void updateBookmarks(qint64 first, qint64 length);

	void copy();
	void cut();
	void paste();
	void deleteSel();
	void copyBinary();
	void cutBinary();
	void pasteBinary();
	void zoomIn();
	void zoomOut();
	void zoomRestore();
	void toggleBookmark(qint64 row);
	void nextBookmark();
	void prevBookmark();
	void clearBookmarks();
	void copyBookmarkLines(bool cut);
	void pasteBookmarkLines();
	void deleteBookmarkLines();
	bool shouldDeleteCompare();
	void clearCompare();
	void runCommand(int id);
	void setLayout(int columns, int bits, bool isBin, bool isLittle, int addWidth);

	QFont font_() const;

protected:
	bool event(QEvent* e) override;
	bool viewportEvent(QEvent* e) override;
	void keyPressEvent(QKeyEvent* e) override;
	void focusInEvent(QFocusEvent* e) override;
	void focusOutEvent(QFocusEvent* e) override;
	bool eventFilter(QObject* o, QEvent* e) override;
	void scrollContentsBy(int, int) override { viewport()->update(); }
	bool focusNextPrevChild(bool) override { return false; }

private:
	void paint(QPainter& p);
	void metrics();
	void updateScrollBars();
	void place();
	void contextMenu(const QPoint& global);
	void mousePress(QMouseEvent* e);
	void mouseMove(QMouseEvent* e);
	struct Hit
	{
		qint64 row = 0;
		int area = 0;     // 0 address, 1 hex, 2 dump
		int col = 0;      // byte under the mouse (0..VIEW_ROW-1)
		int boundary = 0; // nearest byte boundary (0..VIEW_ROW)
		int digit = 0;    // digit of the byte under the mouse
	};
	Hit hitTest(const QPoint& pos) const;
	bool keyHex(QKeyEvent* e);
	bool keyDump(QKeyEvent* e);
	bool globalKeys(QKeyEvent* e);
	void selectionKeys(QKeyEvent* e);
	void charHex(int value);
	void charDump(unsigned char c);
	void convertSelNppToHex();
	void convertSelHexToNpp();
	bool hasPrimarySel() const;
	void startBlink() { _cursorOn = true; _blink.start(); viewport()->update(); }

	int _index;
	QPointer<QAbstractScrollArea> _sci;
	NppHandle _handle;
	UINT_PTR _buffer = 0;
	std::map<UINT_PTR, DocState> _docs;
	QTimer _blink;
	bool _cursorOn = true;
	bool _lDown = false;
	bool _dragging = false;
	QPoint _downPos;
	// metrics
	int _cw = 8, _rowH = 16, _headerH = 20, _ascent = 12, _wAddr = 80, _wGroup = 24, _xDump = 0, _wDump = 0;
};

HexView::HexView(int index, QAbstractScrollArea* sci)
	: QAbstractScrollArea(sci), _index(index), _sci(sci), _handle(sci)
{
	setObjectName(index == 0 ? QStringLiteral("HexEditorView") : QStringLiteral("HexEditorView2"));
	setFocusPolicy(Qt::StrongFocus);
	setFrameShape(QFrame::NoFrame);
	viewport()->setCursor(Qt::IBeamCursor);
	viewport()->setMouseTracking(false);
	setAttribute(Qt::WA_InputMethodEnabled, false);
	_blink.setInterval(QApplication::cursorFlashTime() > 0 ? QApplication::cursorFlashTime() / 2 : 500);
	connect(&_blink, &QTimer::timeout, this, [this] {
		_cursorOn = !_cursorOn;
		viewport()->update();
	});
	connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int v) {
		if (DocState* s = st())
			s->firstRow = v;
	});
	sci->installEventFilter(this);
	hide();
}

bool HexView::eventFilter(QObject* o, QEvent* e)
{
	if (o == _sci && (e->type() == QEvent::Resize || e->type() == QEvent::Show))
		place();
	else if (o == _sci && e->type() == QEvent::FocusIn && isShown())
	{
		// the text under the hex view got the focus (a document switch, a dialog closed): the hex view takes it
		QTimer::singleShot(0, this, [this] {
			if (isShown() && _sci && _sci->hasFocus())
				setFocus(Qt::OtherFocusReason);
		});
	}
	return QAbstractScrollArea::eventFilter(o, e);
}

void HexView::place()
{
	if (!_sci)
		return;
	setGeometry(_sci->rect());
	raise();
	updateScrollBars();
}

QFont HexView::font_() const
{
	const DocState* s = st();
	QFont f(g_prop.fontName);
	f.setStyleHint(QFont::Monospace);
	f.setFixedPitch(true);
	int size = g_iFontSize[std::clamp(g_prop.fontSizeElem, 0, G_FONTSIZE_MAX - 1)] + (s ? s->fontZoom : 0);
	f.setPointSize(std::max(1, size));
	f.setBold(g_prop.isBold);
	f.setItalic(g_prop.isItalic);
	f.setUnderline(g_prop.isUnderline);
	return f;
}

void HexView::metrics()
{
	const DocState* s = st();
	if (!s)
		return;
	const QFontMetrics fm(font_());
	_cw = std::max(1, fm.horizontalAdvance(QLatin1Char('0')));
	_rowH = fm.height() + 2;
	_ascent = fm.ascent() + 1;
	_headerH = QFontMetrics(QWidget::font()).height() + 6;
	_wAddr = _cw * (s->addWidth + 1) + 6;
	_wGroup = _cw * (factor() * s->bits + 1);
	_xDump = _wAddr + s->columns * _wGroup;
	_wDump = _cw * (viewRow() + 1) + 12;
}

qint64 HexView::rowCount() const
{
	const DocState* s = st();
	const int R = viewRow();
	const qint64 len = length();
	qint64 rows = (len + R - 1) / R;
	if (s)
		rows = std::max(rows, s->cRow + 1);
	return std::max<qint64>(rows, 1);
}

void HexView::updateScrollBars()
{
	if (!st())
		return;
	metrics();
	const int visible = std::max(1, (viewport()->height() - _headerH) / _rowH);
	const qint64 rows = rowCount();
	verticalScrollBar()->setRange(0, int(std::max<qint64>(0, rows - visible)));
	verticalScrollBar()->setPageStep(visible);
	verticalScrollBar()->setSingleStep(1);
	const int total = _xDump + _wDump;
	horizontalScrollBar()->setRange(0, std::max(0, total - viewport()->width()));
	horizontalScrollBar()->setPageStep(viewport()->width());
	horizontalScrollBar()->setSingleStep(_cw);
	viewport()->update();
}

QByteArray HexView::docRange(qint64 start, qint64 end) const
{
	const qint64 len = length();
	start = std::clamp<qint64>(start, 0, len);
	end = std::clamp<qint64>(end, start, len);
	QByteArray buf(int(end - start) + 1, '\0');
	Sci_TextRangeFull tr{ { static_cast<Sci_Position>(start), static_cast<Sci_Position>(end) }, buf.data() };
	S(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));
	buf.chop(1);
	return buf;
}

qint64 HexView::byteOf(qint64 p) const
{
	const DocState* s = st();
	if (!s || !s->isLittle || s->bits == 1)
		return p;
	const qint64 g = p - p % s->bits;
	const qint64 n = std::min<qint64>(s->bits, length() - g);
	const int i = int(p % s->bits);
	if (n <= 0 || i >= n)
		return p;
	return g + (n - 1 - i);
}

// LittleEndianChange: the bytes in the order they are shown
QByteArray HexView::displayRange(qint64 start, qint64 end) const
{
	const DocState* s = st();
	const qint64 len = length();
	start = std::clamp<qint64>(start, 0, len);
	end = std::clamp<qint64>(end, start, len);
	if (!s || !s->isLittle || s->bits == 1)
		return docRange(start, end);
	const qint64 gStart = start - start % s->bits;
	const qint64 gEnd = std::min(len, end % s->bits ? end + s->bits - end % s->bits : end);
	const QByteArray raw = docRange(gStart, gEnd);
	QByteArray out;
	out.reserve(int(end - start));
	for (qint64 p = start; p < end; ++p)
		out.append(raw.at(int(byteOf(p) - gStart)));
	return out;
}

void HexView::setSelection(qint64 a, qint64 c, bool block, bool isEnd)
{
	DocState* s = st();
	if (!s)
		return;
	const qint64 len = length();
	if (a < 0 || c < 0 || a > len || c > len)
		return;
	const int R = viewRow();
	s->block = block;
	s->aRow = a / R;
	s->aCol = int(a % R);
	s->cRow = c / R;
	s->cCol = int(c % R);
	s->digit = 0;
	// correction for cursor view
	if (s->cCol == 0 && isEnd && c > 0)
	{
		s->cRow--;
		s->cCol = R;
	}
	ensureCursorVisible();
	startBlink();
}

// SetPosition / SelectItem / SelectDump: the cursor without a selection
void HexView::setPosition(qint64 p, int digit)
{
	DocState* s = st();
	if (!s)
		return;
	p = std::clamp<qint64>(p, 0, length());
	const int R = viewRow();
	s->cRow = s->aRow = p / R;
	s->cCol = s->aCol = int(p % R);
	s->digit = s->editHex ? std::clamp(digit, 0, factor() - 1) : 0;
	ensureCursorVisible();
	startBlink();
}

void HexView::selectAll()
{
	setSelection(0, length(), false, true);
}

void HexView::setCurrentLine(qint64 line)
{
	setPosition(std::clamp<qint64>(line, 0, rowCount() - 1) * viewRow());
	ensureCursorVisible(1);
}

void HexView::ensureCursorVisible(int where)
{
	DocState* s = st();
	if (!s)
		return;
	updateScrollBars();
	const int visible = std::max(1, (viewport()->height() - _headerH) / _rowH);
	QScrollBar* v = verticalScrollBar();
	const qint64 row = s->cRow;
	switch (where)
	{
	case 1:
		v->setValue(int(row));
		break;
	case 2:
		v->setValue(int(row - visible / 2));
		break;
	case 3:
		v->setValue(int(row - visible + 1));
		break;
	default:
		if (row < v->value())
			v->setValue(int(row));
		else if (row >= v->value() + visible)
			v->setValue(int(row - visible + 1));
		break;
	}
	// horizontal: the cursor column
	const int R = viewRow();
	int x = 0;
	if (s->editHex)
		x = _wAddr + int(std::min(s->cCol, R - 1) / s->bits) * _wGroup;
	else
		x = _xDump + 6 + s->cCol * _cw;
	QScrollBar* h = horizontalScrollBar();
	if (x < h->value() + _wAddr && s->editHex)
		h->setValue(std::max(0, x - _wAddr));
	else if (x + _wGroup > h->value() + viewport()->width())
		h->setValue(x + _wGroup - viewport()->width());
	viewport()->update();
}

// ---------------------------------------------------------------------------------------------------------------
// documents

void HexView::setBuffer(UINT_PTR id)
{
	if (id && _docs.find(id) == _docs.end())
	{
		DocState s = newState();
		// IsExtensionRegistered / IsPercentReached
		const QString file = qs(host().pathOfBuffer(id));
		for (const QString& ext : g_prop.extensions.split(QLatin1Char(' '), Qt::SkipEmptyParts))
			if (file.endsWith(ext, Qt::CaseInsensitive))
				s.visible = true;
		const int percent = g_prop.percent.toInt();
		if (!s.visible && percent >= 1 && percent < 100)
		{
			QFile f(file);
			if (f.open(QIODevice::ReadOnly))
			{
				const QByteArray data = f.read(AUTOSTART_MAX);
				const qint64 max = (AUTOSTART_MAX * percent) / 100;
				const auto b = [&](int i) { return i < data.size() ? static_cast<unsigned char>(data.at(i)) : 0; };
				if (((b(0) != 0xFF) && (b(1) != 0xFE)) && ((b(0) != 0xFE) && (b(1) != 0xFF)) && ((b(0) != 0xEF) && (b(1) != 0xBB) && (b(2) != 0xBF)))
				{
					qint64 count = 0;
					for (char c : data)
					{
						const auto u = static_cast<unsigned char>(c);
						if (u < 0x20 && u != '\t' && u != '\r' && u != '\n')
							++count;
						if (count >= max)
						{
							s.visible = true;
							break;
						}
					}
				}
			}
		}
		const bool autostart = s.visible;
		s.visible = false;
		_docs.emplace(id, s);
		if (autostart)
		{
			// the view is entered as by "View in HEX" (the buffer is the one shown in this view)
			_buffer = id;
			toggle();
			return;
		}
	}
	_buffer = id;
	applyVisibility();
}

void HexView::forget(UINT_PTR id)
{
	auto it = _docs.find(id);
	if (it == _docs.end())
		return;
	if (it->second.cmp)
	{
		const auto cmp = it->second.cmp;
		for (HexView* v : g_views)
			if (v)
				for (auto& kv : v->_docs)
					if (kv.second.cmp == cmp)
						kv.second.cmp.reset();
	}
	_docs.erase(it);
	if (_buffer == id)
		_buffer = 0;
	applyVisibility();
}

void HexView::applyVisibility()
{
	if (isShown())
	{
		place();
		metrics();
		updateScrollBars();
		if (DocState* s = st())
			verticalScrollBar()->setValue(int(s->firstRow));
		show();
		raise();
		startBlink();
	}
	else
	{
		_blink.stop();
		const bool hadFocus = hasFocus();
		hide();
		if (hadFocus && _sci)
			_sci->setFocus();
	}
}

void HexView::textChanged()
{
	if (!isShown())
		return;
	const qint64 len = length();
	if (anchorPos() > len || cursorPos() > len)
		setPosition(len);
	updateScrollBars();
}

void HexView::settingsChanged()
{
	if (isShown())
	{
		metrics();
		updateScrollBars();
	}
}

// doDialog(TRUE)
void HexView::toggle()
{
	DocState* s = st();
	if (!s)
		return;
	s->visible = !s->visible;
	const bool isModified = S(SCI_GETMODIFY) != 0;
	const bool isModifiedBefore = s->isModified;
	if (s->visible)
	{
		s->block = false;
		s->aRow = s->cRow = 0;
		s->aCol = s->cCol = 0;
		s->digit = 0;
		s->editHex = true;
		s->firstRow = 0;
		// GetNppEncoding
		switch (host().npp(NPPM_GETBUFFERENCODING, _buffer, 0))
		{
		case 1: s->codePage = Coding::Utf8Bom; break;   // uniUTF8
		case 2: case 6: s->codePage = Coding::Ucs2Be; break; // uni16BE, uni16BE_NoBOM
		case 3: case 7: s->codePage = Coding::Ucs2Le; break; // uni16LE, uni16LE_NoBOM
		case 4: s->codePage = Coding::Utf8; break;      // uniCookie
		default: s->codePage = Coding::Ansi; break;
		}
		convertSelNppToHex();
	}
	else
		convertSelHexToNpp();
	if (!isModified && !isModifiedBefore)
		S(SCI_SETSAVEPOINT);
	else
		s->isModified = true;
	applyVisibility();
	if (isShown())
	{
		ensureCursorVisible(2);
		setFocus();
	}
	updateMenu();
}

void HexView::convertSelNppToHex()
{
	DocState* s = st();
	qint64 selStart = S(SCI_GETSELECTIONSTART);
	qint64 selEnd = S(SCI_GETSELECTIONEND);
	const bool unicode = s->codePage == Coding::Ucs2Be || s->codePage == Coding::Ucs2Le;
	// UTF-16 positions: 2 bytes for each UTF-16 unit after the BOM
	const int bom = (unicode && host().npp(NPPM_GETBUFFERENCODING, _buffer, 0) <= 3) ? 2 : 0;
	auto utf16Pos = [&](qint64 pos) {
		const QByteArray text = docRange(0, pos);
		return bom + 2 * qint64(QString::fromUtf8(text).size());
	};
	if (s->codePage == Coding::Utf8Bom || unicode)
	{
		if (unicode)
		{
			selStart = utf16Pos(selStart);
			selEnd = utf16Pos(selEnd);
		}
		else
		{
			selStart += 3;
			selEnd += 3;
		}
		host().npp(NPPM_DECODESCI, static_cast<WPARAM>(_index), 0);
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FORMAT_ANSI);
		s->decoded = true;
	}
	else
	{
		s->decoded = false;
		// the bytes of the file instead of its UTF-8 text (the positions: one byte a character)
		const qint64 rawStart = QString::fromUtf8(docRange(0, selStart)).size();
		const qint64 rawEnd = QString::fromUtf8(docRange(0, selEnd)).size();
		const LRESULT charset = host().npp(NPPM_NPLX_CHARSETBYTES, static_cast<WPARAM>(_index), 0);
		if (charset > 0)
		{
			s->charset = int(charset);
			s->codePage = Coding::Ansi;
			selStart = std::min(rawStart, length());
			selEnd = std::min(rawEnd, length());
		}
	}
	const int R = viewRow();
	if (!s->isLittle || s->bits == HEX_BYTE)
	{
		setSelection(selStart, selEnd, false, selEnd % R == 0 && selStart != selEnd);
		s->firstRow = s->cRow;
	}
	else
	{
		qint64 p = std::min(selStart, selEnd);
		const qint64 offset = p % s->bits;
		p = (p - offset) + (s->bits - offset - 1);
		setPosition(std::min(p, length()));
	}
}

void HexView::convertSelHexToNpp()
{
	DocState* s = st();
	qint64 selStart = byteOf(anchorPos());
	qint64 selEnd = byteOf(cursorPos());
	if (s->isLittle && s->bits > HEX_BYTE)
		selStart = selEnd = std::min(selStart, selEnd);
	if (s->decoded)
	{
		const bool unicode = s->codePage == Coding::Ucs2Be || s->codePage == Coding::Ucs2Le;
		const int bom = (s->codePage == Coding::Utf8Bom) ? 3 : 2;
		// positions in the text before it is encoded back
		const QByteArray raw = docRange(0, length());
		host().npp(NPPM_ENCODESCI, static_cast<WPARAM>(_index), 0);
		s->decoded = false;
		auto back = [&](qint64 pos) -> qint64 {
			if (!unicode)
				return std::max<qint64>(0, pos - 3);
			const bool hasBom = raw.size() >= 2 && ((uchar(raw[0]) == 0xFF && uchar(raw[1]) == 0xFE) || (uchar(raw[0]) == 0xFE && uchar(raw[1]) == 0xFF));
			const qint64 from = hasBom ? bom : 0;
			const qint64 units = std::max<qint64>(0, (pos - from) / 2);
			const qint64 bytes = std::min<qint64>(raw.size(), from + units * 2);
			QByteArray part = raw.mid(int(from), int(bytes - from));
			QString str;
			if (s->codePage == Coding::Ucs2Le)
				str = QString::fromUtf16(reinterpret_cast<const char16_t*>(part.constData()), part.size() / 2);
			else
			{
				for (int i = 0; i + 1 < part.size(); i += 2)
					str.append(QChar(ushort((uchar(part[i]) << 8) | uchar(part[i + 1]))));
			}
			return str.toUtf8().size();
		};
		selStart = back(selStart);
		selEnd = back(selEnd);
		const qint64 len = length();
		selStart = S(SCI_POSITIONBEFORE, static_cast<WPARAM>(S(SCI_POSITIONAFTER, static_cast<WPARAM>(std::min(selStart, len)))));
		selEnd = S(SCI_POSITIONBEFORE, static_cast<WPARAM>(S(SCI_POSITIONAFTER, static_cast<WPARAM>(std::min(selEnd, len)))));
	}
	else if (s->charset)
	{
		const QByteArray raw = docRange(0, length());
		const qint64 start = QString::fromLatin1(raw.left(int(selStart))).toUtf8().size();
		const qint64 end = QString::fromLatin1(raw.left(int(selEnd))).toUtf8().size();
		host().npp(NPPM_NPLX_CHARSETBYTES, static_cast<WPARAM>(_index), s->charset);
		s->charset = 0;
		const qint64 len = length();
		selStart = S(SCI_POSITIONBEFORE, static_cast<WPARAM>(S(SCI_POSITIONAFTER, static_cast<WPARAM>(std::min(start, len)))));
		selEnd = S(SCI_POSITIONBEFORE, static_cast<WPARAM>(S(SCI_POSITIONAFTER, static_cast<WPARAM>(std::min(end, len)))));
	}
	S(SCI_SETSEL, static_cast<WPARAM>(selStart), static_cast<LPARAM>(selEnd));
	S(SCI_SCROLLCARET);
}

// ---------------------------------------------------------------------------------------------------------------
// painting

void HexView::paint(QPainter& p)
{
	DocState* s = st();
	if (!s)
		return;
	metrics();
	const QFont f = font_();
	const int R = viewRow();
	const int F = factor();
	const qint64 len = length();
	const int hx = horizontalScrollBar()->value();
	const qint64 first = verticalScrollBar()->value();
	const int visible = (viewport()->height() - _headerH) / _rowH + 2;
	const QColor regBk = color(g_prop.rgbRegBk), regTxt = color(g_prop.rgbRegTxt);
	const QColor selBk = color(g_prop.rgbSelBk), selTxt = color(g_prop.rgbSelTxt);
	const QColor diffBk = color(g_prop.rgbDiffBk), diffTxt = color(g_prop.rgbDiffTxt);
	const QColor bkBk = color(g_prop.rgbBkMkBk), bkTxt = color(g_prop.rgbBkMkTxt);
	const QColor curLine = color(g_prop.rgbCurLine);
	p.fillRect(viewport()->rect(), regBk);

	// selection
	const qint64 a = anchorPos(), c = cursorPos();
	const bool sel = a != c;
	const qint64 sMin = std::min(a, c), sMax = std::max(a, c);
	const qint64 rMin = std::min(s->aRow, s->cRow), rMax = std::max(s->aRow, s->cRow);
	const int cMin = std::min(s->aCol, s->cCol), cMax = std::max(s->aCol, s->cCol);
	auto selected = [&](qint64 row, int col) {
		if (!sel)
			return false;
		if (s->block)
			return row >= rMin && row <= rMax && col >= cMin && col < cMax;
		const qint64 pos = row * R + col;
		return pos >= sMin && pos < sMax;
	};
	auto diff = [&](qint64 pos) {
		if (!s->cmp)
			return false;
		const qint64 g = pos / s->bits;
		return g >= 0 && g < qint64(s->cmp->diff.size()) && s->cmp->diff[size_t(g)];
	};

	p.setFont(f);
	p.translate(-hx, 0);
	for (int i = 0; i < visible; ++i)
	{
		const qint64 row = first + i;
		if (row >= rowCount())
			break;
		const int y = _headerH + i * _rowH;
		const qint64 rowStart = row * R;
		const QByteArray bytes = displayRange(rowStart, std::min(len, rowStart + R));
		p.fillRect(QRect(0, y, _xDump + _wDump, _rowH), row == s->cRow ? curLine : regBk);
		// address
		QString addr = QString::number(rowStart, 16).rightJustified(s->addWidth, QLatin1Char('0'));
		if (g_prop.isCapital)
			addr = addr.toUpper();
		const bool marked = std::any_of(s->bookmarks.begin(), s->bookmarks.end(), [&](qint64 b) { return b / R == row; });
		if (marked)
			p.fillRect(QRect(3, y, _cw * s->addWidth, _rowH), bkBk);
		p.setPen(marked ? bkTxt : regTxt);
		p.drawText(3, y + _ascent, addr);
		// items and dump
		for (int col = 0; col < bytes.size(); ++col)
		{
			const auto b = static_cast<unsigned char>(bytes.at(col));
			const int g = col / s->bits;
			const int xText = _wAddr + g * _wGroup + _cw / 2 + (col % s->bits) * F * _cw;
			const int xDump = _xDump + 6 + col * _cw;
			const bool isSelected = selected(row, col);
			const bool isDiff = !isSelected && diff(rowStart + col);
			if (isSelected || isDiff)
			{
				const QColor bk = isSelected ? selBk : diffBk;
				int right = xText + F * _cw;
				const bool nextToo = col + 1 < bytes.size() && (isSelected ? selected(row, col + 1) : (!selected(row, col + 1) && diff(rowStart + col + 1)));
				if (nextToo)
					right = _wAddr + ((col + 1) / s->bits) * _wGroup + _cw / 2 + ((col + 1) % s->bits) * F * _cw;
				p.fillRect(QRect(xText, y, right - xText, _rowH), bk);
				p.fillRect(QRect(xDump, y, _cw, _rowH), bk);
			}
			p.setPen(isSelected ? selTxt : isDiff ? diffTxt : regTxt);
			p.drawText(xText, y + _ascent, s->isBin ? binByte(b) : hexByte(b));
			p.drawText(xDump, y + _ascent, QString(dumpChar(b)));
		}
		// cursor
		if (row == s->cRow)
		{
			const int col = s->cCol;
			int xHex = 0;
			if (col >= R)
				xHex = _wAddr + (s->columns - 1) * _wGroup + _cw / 2 + s->bits * F * _cw;
			else if (sel && col % s->bits == 0 && col > 0 && c > a)
				xHex = _wAddr + (col / s->bits - 1) * _wGroup + _cw / 2 + s->bits * F * _cw; // the end of the item before
			else
				xHex = _wAddr + (col / s->bits) * _wGroup + _cw / 2 + ((col % s->bits) * F + (sel ? 0 : s->digit)) * _cw;
			const int xDump = _xDump + 6 + col * _cw;
			const QRect hexRect(xHex, y, sel ? 0 : F * _cw, _rowH);
			const QRect dumpRect(xDump, y, _cw, _rowH);
			const QRect active = s->editHex ? hexRect : dumpRect;
			const QRect mirror = s->editHex ? dumpRect : hexRect;
			if (_cursorOn && hasFocus())
				p.fillRect(QRect(active.left(), y, 2, _rowH), regTxt);
			if (!sel)
			{
				p.setPen(QPen(regTxt, 1, g_prop.isFocusRect ? Qt::DotLine : Qt::SolidLine));
				if (g_prop.isFocusRect)
					p.drawRect(mirror.adjusted(0, 0, -1, -1));
				else
					p.fillRect(QRect(mirror.left(), y + _rowH - 2, mirror.width(), 2), regTxt);
			}
		}
	}
	p.translate(hx, 0);
	// header
	const QPalette& pal = palette();
	p.fillRect(QRect(0, 0, viewport()->width(), _headerH), pal.color(QPalette::Button));
	p.setPen(pal.color(QPalette::Mid));
	p.drawLine(0, _headerH - 1, viewport()->width(), _headerH - 1);
	p.setFont(QWidget::font());
	p.setPen(pal.color(QPalette::ButtonText));
	p.translate(-hx, 0);
	const int ty = 0;
	p.drawText(QRect(3, ty, _wAddr - 3, _headerH), Qt::AlignLeft | Qt::AlignVCenter, s->addWidth < 8 ? QStringLiteral("Add") : QStringLiteral("Address"));
	for (int g = 0; g < s->columns; ++g)
	{
		QString t = QString::number(g * s->bits, 16);
		if (g_prop.isCapital)
			t = t.toUpper();
		p.drawText(QRect(_wAddr + g * _wGroup, ty, _wGroup, _headerH), Qt::AlignCenter, t);
	}
	p.drawText(QRect(_xDump + 6, ty, _wDump, _headerH), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Dump"));
	p.setPen(pal.color(QPalette::Mid));
	for (int g = 0; g <= s->columns; ++g)
		p.drawLine(_wAddr + g * _wGroup, 2, _wAddr + g * _wGroup, _headerH - 3);
	p.translate(hx, 0);
}

bool HexView::viewportEvent(QEvent* e)
{
	switch (e->type())
	{
	case QEvent::Paint:
	{
		QPainter p(viewport());
		paint(p);
		return true;
	}
	case QEvent::Resize:
		updateScrollBars();
		break;
	case QEvent::MouseButtonPress:
	case QEvent::MouseButtonDblClick:
		mousePress(static_cast<QMouseEvent*>(e));
		return true;
	case QEvent::MouseMove:
		mouseMove(static_cast<QMouseEvent*>(e));
		return true;
	case QEvent::MouseButtonRelease:
	{
		auto* me = static_cast<QMouseEvent*>(e);
		if (me->button() == Qt::LeftButton)
			_lDown = _dragging = false;
		else if (me->button() == Qt::RightButton)
			contextMenu(me->globalPosition().toPoint());
		return true;
	}
	case QEvent::Wheel:
	{
		auto* we = static_cast<QWheelEvent*>(e);
		if (we->modifiers() & Qt::ControlModifier)
		{
			if (we->angleDelta().y() > 0)
				zoomIn();
			else if (we->angleDelta().y() < 0)
				zoomOut();
			return true;
		}
		break;
	}
	default:
		break;
	}
	return QAbstractScrollArea::viewportEvent(e);
}

HexView::Hit HexView::hitTest(const QPoint& pos) const
{
	const DocState* s = st();
	Hit h;
	if (!s)
		return h;
	const int R = viewRow();
	const int F = factor();
	const int x = pos.x() + horizontalScrollBar()->value();
	h.row = verticalScrollBar()->value() + std::max(0, pos.y() - _headerH) / _rowH;
	h.row = std::clamp<qint64>(h.row, 0, rowCount() - 1);
	if (x < _wAddr)
		h.area = 0;
	else if (x < _xDump)
	{
		h.area = 1;
		const int g = std::min((x - _wAddr) / _wGroup, s->columns - 1);
		const int textX = _wAddr + g * _wGroup + _cw / 2;
		const int digits = std::clamp((x - textX + _cw / 2) / _cw, 0, F * s->bits); // nearest digit boundary
		const int under = std::clamp((x - textX) / _cw, 0, F * s->bits - 1);
		h.col = g * s->bits + under / F;
		h.digit = under % F;
		h.boundary = g * s->bits + (digits + F / 2) / F;
	}
	else
	{
		h.area = 2;
		const int rel = x - (_xDump + 6);
		h.col = std::clamp(rel / _cw, 0, R - 1);
		h.boundary = std::clamp((rel + _cw / 2) / _cw, 0, R);
	}
	return h;
}

void HexView::mousePress(QMouseEvent* e)
{
	DocState* s = st();
	if (!s)
		return;
	setFocus(Qt::MouseFocusReason);
	if (e->button() == Qt::MiddleButton && (e->modifiers() & Qt::ControlModifier))
	{
		zoomRestore();
		return;
	}
	if (e->button() != Qt::LeftButton)
		return;
	const Hit h = hitTest(e->position().toPoint());
	if (h.area == 0)
	{
		toggleBookmark(h.row);
		return;
	}
	const int R = viewRow();
	const qint64 len = length();
	const bool shift = e->modifiers() & Qt::ShiftModifier;
	const bool alt = e->modifiers() & Qt::AltModifier;
	s->editHex = h.area == 1;
	if (shift)
	{
		const qint64 end = std::min(len, h.row * R + h.boundary);
		setSelection(anchorPos(), end, alt, end % R == 0 && end > anchorPos());
	}
	else if (s->editHex)
	{
		// SelectItem: the item start, the digit when the item was already the cursor's
		const qint64 pos = h.row * R + h.col;
		const bool same = !isSel() && s->cRow == h.row && s->cCol / s->bits == h.col / s->bits;
		if (same)
			setPosition(std::min(len, pos), h.digit);
		else
			setPosition(std::min(len, h.row * R + (h.col - h.col % s->bits)));
	}
	else
		setPosition(std::min(len, h.row * R + h.col));
	_lDown = true;
	_dragging = false;
	_downPos = e->position().toPoint();
}

void HexView::mouseMove(QMouseEvent* e)
{
	DocState* s = st();
	if (!s || !_lDown || !(e->buttons() & Qt::LeftButton))
		return;
	if (!_dragging && (e->position().toPoint() - _downPos).manhattanLength() < 2)
		return;
	const int R = viewRow();
	const qint64 len = length();
	if (!_dragging)
	{
		_dragging = true;
		s->block = e->modifiers() & Qt::AltModifier;
	}
	const Hit h = hitTest(e->position().toPoint());
	if (h.area == 0)
		return;
	const qint64 end = std::min(len, h.row * R + h.boundary);
	const qint64 a = anchorPos();
	setSelection(a, end, s->block, end % R == 0 && end > a);
}

// ---------------------------------------------------------------------------------------------------------------
// keys

bool HexView::event(QEvent* e)
{
	if (e->type() == QEvent::ShortcutOverride && isShown())
	{
		auto* ke = static_cast<QKeyEvent*>(e);
		if (commandOfKey(ke))
		{
			e->accept();
			return true;
		}
		// the moving keys and the plain keys (digits, Tab...) stay with the view; function keys and the other
		// shortcuts go to NotePadLX
		const int k = ke->key();
		const bool moving = k == Qt::Key_Left || k == Qt::Key_Right || k == Qt::Key_Up || k == Qt::Key_Down || k == Qt::Key_Home
			|| k == Qt::Key_End || k == Qt::Key_PageUp || k == Qt::Key_PageDown || k == Qt::Key_Backspace;
		const bool plain = !(ke->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier)) && !(k >= Qt::Key_F1 && k <= Qt::Key_F35);
		if (moving || plain)
		{
			e->accept();
			return true;
		}
	}
	return QAbstractScrollArea::event(e);
}

void HexView::focusInEvent(QFocusEvent* e)
{
	// the view of this hex view becomes NotePadLX's current view (upstream SetFocusNpp)
	if (_sci && host().currentView() != _handle)
	{
		_sci->setFocus(Qt::OtherFocusReason);
		setFocus(Qt::OtherFocusReason);
	}
	startBlink();
	updateMenu();
	QAbstractScrollArea::focusInEvent(e);
}

void HexView::focusOutEvent(QFocusEvent* e)
{
	_blink.stop();
	_cursorOn = false;
	viewport()->update();
	QAbstractScrollArea::focusOutEvent(e);
}

void HexView::keyPressEvent(QKeyEvent* e)
{
	DocState* s = st();
	if (!s || !isShown())
		return QAbstractScrollArea::keyPressEvent(e);
	if (const int id = commandOfKey(e))
	{
		runCommand(id);
		return;
	}
	if (e->key() == Qt::Key_Tab || e->key() == Qt::Key_Backtab)
	{
		// TabMessage: between the hex and the dump field
		s->editHex = !s->editHex;
		s->digit = 0;
		if (!isSel() && s->cCol >= viewRow())
			setPosition(cursorPos());
		ensureCursorVisible();
		startBlink();
		return;
	}
	if (s->editHex ? !keyHex(e) : !keyDump(e))
		return;
	// WM_CHAR
	if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
		return;
	const QString text = e->text();
	if (text.size() != 1)
		return;
	const QChar ch = text.at(0);
	if (s->editHex)
	{
		int v = -1;
		if (s->isBin)
			v = (ch == QLatin1Char('0')) ? 0 : (ch == QLatin1Char('1')) ? 1 : -1;
		else
			v = hexValue(ch);
		if (v >= 0)
			charHex(v);
	}
	else if (ch.unicode() >= 0x20 && ch.unicode() < 0x100 && ch.unicode() != 0x7f)
		charDump(static_cast<unsigned char>(ch.unicode()));
}

// OnKeyDownItem: false when the key was used
bool HexView::keyHex(QKeyEvent* e)
{
	DocState* s = st();
	const bool shift = e->modifiers() & Qt::ShiftModifier;
	const bool ctrl = e->modifiers() & Qt::ControlModifier;
	const int R = viewRow();
	const qint64 len = length();
	const qint64 c = cursorPos();
	switch (e->key())
	{
	case Qt::Key_Up:
		if (s->cRow != 0)
		{
			if (shift)
				selectionKeys(e);
			else
			{
				const int col = std::min(s->cCol, R - 1);
				setPosition((s->cRow - 1) * R + col - col % s->bits);
			}
		}
		return false;
	case Qt::Key_Down:
		if (s->cRow != len / R)
		{
			if (shift)
				selectionKeys(e);
			else
			{
				const int col = std::min(s->cCol, R - 1);
				setPosition(std::min(len, (s->cRow + 1) * R + col - col % s->bits));
			}
		}
		return false;
	case Qt::Key_Left:
		if (shift)
			selectionKeys(e);
		else if (isSel())
			setPosition(std::min(anchorPos(), c));
		else if (ctrl)
		{
			if (s->digit != 0)
				setPosition(c);
			else if (c > 0)
				setPosition(c - 1);
		}
		else
		{
			if (c % s->bits != 0 || s->digit != 0)
				setPosition(c - c % s->bits);
			else if (c > 0)
				setPosition(c - s->bits);
		}
		return false;
	case Qt::Key_Right:
		if (shift)
			selectionKeys(e);
		else if (isSel())
			setPosition(std::max(anchorPos(), c));
		else if (ctrl)
		{
			if (c + 1 <= len)
				setPosition(c + 1);
		}
		else if (c - c % s->bits + s->bits <= len)
			setPosition(c - c % s->bits + s->bits);
		else if (c < len)
			setPosition(len);
		return false;
	default:
		return globalKeys(e);
	}
}

// OnKeyDownDump
bool HexView::keyDump(QKeyEvent* e)
{
	DocState* s = st();
	const bool shift = e->modifiers() & Qt::ShiftModifier;
	const int R = viewRow();
	const qint64 len = length();
	const qint64 c = cursorPos();
	switch (e->key())
	{
	case Qt::Key_Up:
		if (s->cRow != 0)
		{
			if (shift)
				selectionKeys(e);
			else
				setPosition((s->cRow - 1) * R + std::min(s->cCol, R - 1));
		}
		return false;
	case Qt::Key_Down:
		if (s->cRow != len / R)
		{
			if (shift)
				selectionKeys(e);
			else
				setPosition(std::min(len, (s->cRow + 1) * R + std::min(s->cCol, R - 1)));
		}
		return false;
	case Qt::Key_Left:
		if (shift)
			selectionKeys(e);
		else if (isSel())
			setPosition(std::min(anchorPos(), c));
		else if (c > 0)
			setPosition(c - 1);
		return false;
	case Qt::Key_Right:
		if (shift)
			selectionKeys(e);
		else if (isSel())
			setPosition(std::max(anchorPos(), c));
		else if (c < len)
			setPosition(c + 1);
		return false;
	default:
		return globalKeys(e);
	}
}

// GlobalKeys: false when the key was used
bool HexView::globalKeys(QKeyEvent* e)
{
	DocState* s = st();
	const bool shift = e->modifiers() & Qt::ShiftModifier;
	const bool ctrl = e->modifiers() & Qt::ControlModifier;
	const bool block = e->modifiers() & Qt::AltModifier;
	const int R = viewRow();
	const qint64 len = length();
	const int page = std::max(1, (viewport()->height() - _headerH) / _rowH);
	switch (e->key())
	{
	case Qt::Key_PageUp:
	case Qt::Key_PageDown:
	{
		const qint64 delta = (e->key() == Qt::Key_PageDown ? page : -page);
		if (!shift)
		{
			const int col = std::min(s->cCol, R - 1);
			const qint64 row = std::clamp<qint64>(s->cRow + delta, 0, len / R);
			setPosition(std::min(len, row * R + col), s->digit);
			verticalScrollBar()->setValue(verticalScrollBar()->value() + int(delta));
		}
		else
		{
			const qint64 end = std::clamp<qint64>(cursorPos() + delta * R, 0, len);
			setSelection(anchorPos(), end, block, end % R == 0 && end > anchorPos());
		}
		return false;
	}
	case Qt::Key_Home:
		if (!shift)
		{
			if (ctrl)
				setPosition(0);
			else
				setPosition(s->cRow * R);
		}
		else if (ctrl)
			setSelection(anchorPos(), 0, block);
		else
			setSelection(anchorPos(), s->cRow * R, block, s->aRow < s->cRow);
		return false;
	case Qt::Key_End:
		if (!shift)
		{
			if (ctrl)
				setPosition(len);
			else if (s->cRow != len / R || len % R == 0)
			{
				const qint64 p = s->cRow * R + R - 1;
				setPosition(std::min(p, len));
			}
			else
				setPosition(len);
		}
		else if (ctrl)
			setSelection(anchorPos(), len, block, true);
		else
			setSelection(anchorPos(), std::min(len, (s->cRow + 1) * R), block, s->aRow <= s->cRow);
		return false;
	case Qt::Key_Backspace:
	{
		// moves to the left, as upstream
		QKeyEvent left(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier);
		if (s->editHex && isSel())
			keyHex(&left);
		s->editHex ? keyHex(&left) : keyDump(&left);
		return false;
	}
	case Qt::Key_Return:
	case Qt::Key_Enter:
	case Qt::Key_Escape:
	case Qt::Key_Insert:
		return false;
	default:
		return true;
	}
}

void HexView::selectionKeys(QKeyEvent* e)
{
	DocState* s = st();
	const bool block = e->modifiers() & Qt::AltModifier;
	const bool ctrl = e->modifiers() & Qt::ControlModifier;
	const int R = viewRow();
	const qint64 len = length();
	const qint64 a = anchorPos();
	qint64 c = cursorPos();
	switch (e->key())
	{
	case Qt::Key_Up:
		if (s->cRow > 0)
			setSelection(a, std::max<qint64>(0, c - R), block, c - R > a && (c - R) % R == 0);
		break;
	case Qt::Key_Down:
		c = std::min(len, c + R);
		setSelection(a, c, block, c % R == 0 && c > a);
		break;
	case Qt::Key_Left:
		if (ctrl || !s->editHex)
			c = c - 1;
		else
			c -= (c % s->bits) ? c % s->bits : s->bits;
		c = std::max<qint64>(0, c);
		setSelection(a, c, block, c % R == 0 && a < c);
		break;
	case Qt::Key_Right:
		if (ctrl || !s->editHex)
			c = c + 1;
		else
			c = c - c % s->bits + s->bits;
		c = std::min(len, c);
		setSelection(a, c, block, c % R == 0 && c > a);
		break;
	default:
		break;
	}
}

// OnCharItem
void HexView::charHex(int value)
{
	DocState* s = st();
	if (isSel())
		setPosition(anchorPos());
	const qint64 len = length();
	const qint64 p = cursorPos();
	const int F = factor();
	unsigned char b = 0;
	qint64 off = byteOf(p);
	const bool append = p >= len;
	if (!append)
		b = byteAt(off);
	if (s->isBin)
	{
		const unsigned char mask = static_cast<unsigned char>(0x80 >> s->digit);
		b = value ? (b | mask) : (b & ~mask);
	}
	else if (s->digit == 0)
		b = static_cast<unsigned char>((b & 0x0F) | (value << 4));
	else
		b = static_cast<unsigned char>((b & 0xF0) | value);
	const char ch = static_cast<char>(b);
	S(SCI_BEGINUNDOACTION);
	if (!append)
	{
		S(SCI_SETTARGETRANGE, static_cast<WPARAM>(off), static_cast<LPARAM>(off + 1));
		S(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>(&ch));
	}
	else
	{
		off = (s->isLittle && s->bits > 1) ? len - len % s->bits : len;
		S(SCI_SETTARGETRANGE, static_cast<WPARAM>(off), static_cast<LPARAM>(off));
		S(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>(&ch));
	}
	S(SCI_ENDUNDOACTION);
	if (s->digit + 1 >= F)
		setPosition(p + 1);
	else
		setPosition(p, s->digit + 1);
	updateScrollBars();
}

// OnCharDump
void HexView::charDump(unsigned char c)
{
	DocState* s = st();
	if (isSel())
		setPosition(anchorPos());
	const qint64 len = length();
	const qint64 p = cursorPos();
	const char ch = static_cast<char>(c);
	S(SCI_BEGINUNDOACTION);
	if (p < len)
	{
		const qint64 off = byteOf(p);
		S(SCI_SETTARGETRANGE, static_cast<WPARAM>(off), static_cast<LPARAM>(off + 1));
		S(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>(&ch));
	}
	else
	{
		const qint64 off = (s->isLittle && s->bits > 1) ? len - len % s->bits : len;
		S(SCI_SETTARGETRANGE, static_cast<WPARAM>(off), static_cast<LPARAM>(off));
		S(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>(&ch));
	}
	S(SCI_ENDUNDOACTION);
	setPosition(p + 1);
	updateScrollBars();
}

// ---------------------------------------------------------------------------------------------------------------
// edits

HexView::Edit HexView::replaceDisplay(qint64 start, qint64 oldLength, const QByteArray& displayBytes)
{
	DocState* s = st();
	QByteArray bytes = displayBytes;
	if (s->isLittle && s->bits > 1)
	{
		if (start % s->bits)
			return Edit::Start;
		if (oldLength % s->bits || bytes.size() % s->bits)
			return Edit::Stride;
		for (int g = 0; g < bytes.size(); g += s->bits)
			std::reverse(bytes.begin() + g, bytes.begin() + g + s->bits);
	}
	const qint64 len = length();
	start = std::clamp<qint64>(start, 0, len);
	const qint64 end = std::clamp<qint64>(start + oldLength, start, len);
	S(SCI_SETTARGETRANGE, static_cast<WPARAM>(start), static_cast<LPARAM>(end));
	S(SCI_REPLACETARGET, static_cast<WPARAM>(bytes.size()), reinterpret_cast<LPARAM>(bytes.constData()));
	return Edit::Ok;
}

void HexView::updateBookmarks(qint64 first, qint64 length)
{
	DocState* s = st();
	if (!s || s->bookmarks.empty())
		return;
	std::vector<qint64> out;
	for (qint64 addr : s->bookmarks)
	{
		if (addr == first && length < 0)
			continue;
		if (addr > first)
			addr = std::max(first, addr + length);
		if (out.empty() || out.back() != addr)
			out.push_back(addr);
	}
	std::sort(out.begin(), out.end());
	out.erase(std::unique(out.begin(), out.end()), out.end());
	s->bookmarks = out;
	viewport()->update();
}

void HexView::copy()
{
	DocState* s = st();
	if (!s || !isSel())
		return;
	const int R = viewRow();
	HexClipboard clip;
	clip.block = s->block && s->aRow != s->cRow;
	if (!clip.block)
	{
		const qint64 b = std::min(anchorPos(), cursorPos()), e = std::max(anchorPos(), cursorPos());
		clip.bytes = displayRange(b, e);
	}
	else
	{
		const qint64 first = std::min(s->aRow, s->cRow), last = std::max(s->aRow, s->cRow);
		const int c0 = std::min(s->aCol, s->cCol), c1 = std::max(s->aCol, s->cCol);
		clip.items = int(last - first + 1);
		clip.stride = c1 - c0;
		for (qint64 r = first; r <= last; ++r)
			clip.bytes.append(displayRange(r * R + c0, r * R + c1));
	}
	if (clip.bytes.isEmpty())
		return;
	if (s->editHex)
		clip.text = bytesToHexText(clip.bytes);
	else
	{
		const bool utf8 = S(SCI_GETCODEPAGE) == SC_CP_UTF8;
		const QString asUtf8 = QString::fromUtf8(clip.bytes);
		clip.text = (utf8 && asUtf8.toUtf8() == clip.bytes) ? asUtf8 : QString::fromLatin1(clip.bytes);
	}
	QGuiApplication::clipboard()->setText(clip.text);
	g_clipboard = clip;
}

void HexView::deleteSel()
{
	DocState* s = st();
	if (!s || !isSel())
		return;
	const int R = viewRow();
	const qint64 a = anchorPos(), c = cursorPos();
	const qint64 posBeg = std::min(a, c);
	qint64 count = std::abs(c - a);
	qint64 lines = 0;
	qint64 itr = posBeg;
	if (s->block)
	{
		count = std::abs(s->aCol - s->cCol);
		lines = std::abs(s->aRow - s->cRow);
		itr = std::min(s->aRow, s->cRow) * R + std::min(s->aCol, s->cCol);
	}
	const qint64 begin = itr;
	S(SCI_BEGINUNDOACTION);
	for (qint64 i = 0; i <= lines; ++i)
	{
		if (replaceDisplay(itr, count, {}) != Edit::Ok)
		{
			S(SCI_ENDUNDOACTION);
			littleDeleteError();
			return;
		}
		updateBookmarks(itr, -count);
		itr += R - count;
	}
	S(SCI_ENDUNDOACTION);
	setPosition(begin);
	updateScrollBars();
}

void HexView::cut()
{
	if (!isSel())
		return;
	copy();
	deleteSel();
}

void HexView::paste()
{
	DocState* s = st();
	if (!s)
		return;
	const int R = viewRow();
	qint64 posBeg = std::min(anchorPos(), cursorPos());
	qint64 posEnd = std::max(anchorPos(), cursorPos());
	S(SCI_BEGINUNDOACTION);
	if (!g_clipboard.valid())
	{
		const QString text = QGuiApplication::clipboard()->text();
		if (text.isEmpty())
		{
			S(SCI_ENDUNDOACTION);
			return;
		}
		static const QRegularExpression dumpLine(QStringLiteral("^[0-9a-fA-F]+ "));
		QByteArray data;
		bool ok = true;
		if (dumpLine.match(text).hasMatch())
		{
			// a hex dump: "<address> xx xx xx ..." lines, 16 bytes each
			const QStringList lines = text.split(QRegularExpression(QStringLiteral("\r\n|\r|\n")), Qt::SkipEmptyParts);
			qint64 expLine = 0;
			for (const QString& line : lines)
			{
				const QStringList tokens = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
				bool isHex = false;
				const qint64 address = tokens.value(0).toLongLong(&isHex, 16);
				if (!isHex || address / 0x10 != expLine)
				{
					ok = false;
					break;
				}
				for (int t = 1; t < tokens.size(); ++t)
				{
					const QString& tk = tokens.at(t);
					if (tk.size() != 2 || hexValue(tk.at(0)) < 0 || hexValue(tk.at(1)) < 0)
						break;
					data.append(char(hexValue(tk.at(0)) * 16 + hexValue(tk.at(1))));
				}
				++expLine;
			}
			if (ok)
			{
				replaceDisplay(posBeg, posEnd - posBeg, data);
				updateBookmarks(posBeg, data.size() - (posEnd - posBeg));
			}
		}
		else
		{
			switch (s->codePage)
			{
			case Coding::Ansi: data = text.toLatin1(); break;
			case Coding::Utf8:
			case Coding::Utf8Bom: data = text.toUtf8(); break;
			case Coding::Ucs2Be:
			case Coding::Ucs2Le:
				for (QChar ch : text)
				{
					const char hi = char(ch.unicode() >> 8), lo = char(ch.unicode() & 0xff);
					if (s->codePage == Coding::Ucs2Be)
						data.append(hi).append(lo);
					else
						data.append(lo).append(hi);
				}
				break;
			}
			// a direct replace, as upstream (no little endian conversion)
			S(SCI_SETTARGETRANGE, static_cast<WPARAM>(posBeg), static_cast<LPARAM>(posEnd));
			S(SCI_REPLACETARGET, static_cast<WPARAM>(data.size()), reinterpret_cast<LPARAM>(data.constData()));
			updateBookmarks(posBeg, data.size() - (posEnd - posBeg));
		}
		S(SCI_ENDUNDOACTION);
		if (ok)
			setPosition(posBeg + data.size());
		updateScrollBars();
		return;
	}
	if (!g_clipboard.block)
	{
		updateBookmarks(posBeg, g_clipboard.bytes.size());
		if (replaceDisplay(posBeg, posEnd - posBeg, g_clipboard.bytes) != Edit::Ok)
		{
			S(SCI_ENDUNDOACTION);
			littleDeleteError();
			return;
		}
		S(SCI_ENDUNDOACTION);
		setPosition(posBeg + g_clipboard.bytes.size());
		updateScrollBars();
		return;
	}
	// a block
	int stride = 0;
	int items = 0;
	if (isSel())
	{
		const qint64 first = std::min(s->aRow, s->cRow), last = std::max(s->aRow, s->cRow);
		items = int(last - first + 1);
		stride = std::abs(s->aCol - s->cCol);
		posBeg = first * R + std::min(s->aCol, s->cCol);
		if (stride != g_clipboard.stride || items != g_clipboard.items)
		{
			S(SCI_ENDUNDOACTION);
			nplx::messageBox("Hex-Editor Error", "Clipboard info has not the same width!", true);
			return;
		}
	}
	qint64 pos = posBeg;
	for (int i = 0; i < g_clipboard.items; ++i)
	{
		const QByteArray row = g_clipboard.bytes.mid(i * g_clipboard.stride, g_clipboard.stride);
		updateBookmarks(pos, g_clipboard.stride - stride);
		if (replaceDisplay(pos, stride, row) != Edit::Ok)
		{
			S(SCI_ENDUNDOACTION);
			littleDeleteError();
			return;
		}
		pos += R + g_clipboard.stride - stride;
	}
	S(SCI_ENDUNDOACTION);
	setPosition(pos - R - g_clipboard.stride + stride + g_clipboard.stride);
	updateScrollBars();
}

// CopyBinary: the selected bytes, as NotePadLX's Copy Binary Content puts them
void HexView::copyBinary()
{
	if (!isSel())
		return;
	const qint64 b = std::min(anchorPos(), cursorPos()), e = std::max(anchorPos(), cursorPos());
	const QByteArray bytes = displayRange(b, e);
	if (bytes.isEmpty())
		return;
	auto* mime = new QMimeData;
	mime->setText(QString::fromUtf8(bytes));
	mime->setData(QStringLiteral("application/x-notepadlx-binary-text"), bytes);
	QGuiApplication::clipboard()->setMimeData(mime);
}

void HexView::cutBinary()
{
	copyBinary();
	deleteSel();
}

void HexView::pasteBinary()
{
	const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
	if (!mime || !mime->hasText())
		return;
	const QByteArray bytes = mime->hasFormat(QStringLiteral("application/x-notepadlx-binary-text"))
		? mime->data(QStringLiteral("application/x-notepadlx-binary-text"))
		: mime->text().toUtf8();
	const qint64 b = std::min(anchorPos(), cursorPos()), e = std::max(anchorPos(), cursorPos());
	S(SCI_BEGINUNDOACTION);
	S(SCI_SETTARGETRANGE, static_cast<WPARAM>(b), static_cast<LPARAM>(e));
	S(SCI_REPLACETARGET, static_cast<WPARAM>(bytes.size()), reinterpret_cast<LPARAM>(bytes.constData()));
	S(SCI_ENDUNDOACTION);
	updateBookmarks(b, bytes.size() - (e - b));
	setPosition(b + bytes.size());
	updateScrollBars();
}

void HexView::zoomIn()
{
	DocState* s = st();
	if (s && g_iFontSize[g_prop.fontSizeElem] + s->fontZoom < g_iFontSize[G_FONTSIZE_MAX - 1])
	{
		s->fontZoom++;
		updateScrollBars();
	}
}

void HexView::zoomOut()
{
	DocState* s = st();
	if (s && g_iFontSize[g_prop.fontSizeElem] + s->fontZoom > 1)
	{
		s->fontZoom--;
		updateScrollBars();
	}
}

void HexView::zoomRestore()
{
	if (DocState* s = st())
	{
		s->fontZoom = 0;
		updateScrollBars();
	}
}

// ---------------------------------------------------------------------------------------------------------------
// bookmarks

void HexView::toggleBookmark(qint64 row)
{
	DocState* s = st();
	if (!s)
		return;
	const int R = viewRow();
	auto it = std::find_if(s->bookmarks.begin(), s->bookmarks.end(), [&](qint64 a) { return a / R == row; });
	if (it != s->bookmarks.end())
		s->bookmarks.erase(it);
	else
	{
		s->bookmarks.push_back(row * R);
		std::sort(s->bookmarks.begin(), s->bookmarks.end());
	}
	viewport()->update();
}

void HexView::nextBookmark()
{
	DocState* s = st();
	if (!s || s->bookmarks.empty())
		return;
	const int R = viewRow();
	qint64 addr = s->bookmarks.front();
	for (qint64 b : s->bookmarks)
		if (b / R > s->cRow)
		{
			addr = b;
			break;
		}
	setPosition(addr);
}

void HexView::prevBookmark()
{
	DocState* s = st();
	if (!s || s->bookmarks.empty())
		return;
	const int R = viewRow();
	qint64 addr = s->bookmarks.back();
	for (auto it = s->bookmarks.rbegin(); it != s->bookmarks.rend(); ++it)
		if (*it / R < s->cRow)
		{
			addr = *it;
			break;
		}
	setPosition(addr);
}

void HexView::clearBookmarks()
{
	if (DocState* s = st())
	{
		s->bookmarks.clear();
		viewport()->update();
	}
}

void HexView::copyBookmarkLines(bool cut)
{
	DocState* s = st();
	if (!s || s->bookmarks.empty())
		return;
	const int R = viewRow();
	std::vector<qint64> rows;
	for (qint64 b : s->bookmarks)
		if (rows.empty() || rows.back() != b / R)
			rows.push_back(b / R);
	HexClipboard clip;
	clip.block = true;
	clip.items = int(rows.size());
	clip.stride = R;
	qint64 deleted = 0;
	if (cut)
		S(SCI_BEGINUNDOACTION);
	for (qint64 row : rows)
	{
		const qint64 off = row * R - deleted;
		const QByteArray line = displayRange(off, off + R);
		clip.bytes.append(line);
		if (cut)
		{
			S(SCI_SETTARGETRANGE, static_cast<WPARAM>(off), static_cast<LPARAM>(off + line.size()));
			S(SCI_REPLACETARGET, 0, reinterpret_cast<LPARAM>(""));
			deleted += R;
		}
	}
	if (cut)
		S(SCI_ENDUNDOACTION);
	clip.text = s->editHex ? bytesToHexText(clip.bytes) : QString::fromLatin1(clip.bytes);
	QGuiApplication::clipboard()->setText(clip.text);
	g_clipboard = clip;
	if (cut)
	{
		clearBookmarks();
		setPosition(std::min(cursorPos(), length()));
		updateScrollBars();
	}
}

void HexView::pasteBookmarkLines()
{
	DocState* s = st();
	if (!s || s->bookmarks.empty())
		return;
	const int R = viewRow();
	QByteArray data;
	if (!g_clipboard.valid())
		data = QGuiApplication::clipboard()->text().toLatin1();
	else if (g_clipboard.stride != R)
	{
		nplx::messageBox("Hex-Editor Error", "Clipboard info has not the same width!", true);
		return;
	}
	else
		data = g_clipboard.bytes;
	S(SCI_BEGINUNDOACTION);
	const std::vector<qint64> marks = s->bookmarks;
	for (qint64 b : marks)
	{
		const qint64 posBeg = (b / R) * R;
		replaceDisplay(posBeg, R, data);
		updateBookmarks(posBeg, data.size() - R);
	}
	S(SCI_ENDUNDOACTION);
	updateScrollBars();
}

void HexView::deleteBookmarkLines()
{
	DocState* s = st();
	if (!s || s->bookmarks.empty())
		return;
	const int R = viewRow();
	qint64 deleted = 0;
	qint64 lastRow = -1;
	S(SCI_BEGINUNDOACTION);
	for (qint64 b : s->bookmarks)
	{
		if (b / R == lastRow)
			continue;
		lastRow = b / R;
		const qint64 posBeg = lastRow * R - deleted;
		S(SCI_SETTARGETRANGE, static_cast<WPARAM>(posBeg), static_cast<LPARAM>(std::min(length(), posBeg + R)));
		S(SCI_REPLACETARGET, 0, reinterpret_cast<LPARAM>(""));
		deleted += R;
	}
	S(SCI_ENDUNDOACTION);
	clearBookmarks();
	setPosition(std::min(cursorPos(), length()));
	updateScrollBars();
}

// ---------------------------------------------------------------------------------------------------------------
// compare

bool HexView::shouldDeleteCompare()
{
	DocState* s = st();
	if (s && s->cmp)
	{
		if (!nplx::askYesNo("Hex-Editor Compare", "Compare results will be cleared! Continue?"))
			return false;
		clearCompare();
	}
	updateMenu();
	return true;
}

void HexView::clearCompare()
{
	DocState* s = st();
	if (!s || !s->cmp)
		return;
	const auto cmp = s->cmp;
	for (HexView* v : g_views)
		if (v)
		{
			for (auto& kv : v->_docs)
				if (kv.second.cmp == cmp)
					kv.second.cmp.reset();
			v->viewport()->update();
		}
	updateMenu();
}

void HexView::setLayout(int columns, int bits, bool isBin, bool isLittle, int addWidth)
{
	DocState* s = st();
	if (!s)
		return;
	const qint64 a = anchorPos(), c = cursorPos();
	const int oldColumns = s->columns;
	const qint64 firstVisRow = verticalScrollBar()->value();
	s->columns = columns;
	s->bits = bits;
	s->isBin = isBin;
	s->isLittle = isLittle && bits > HEX_BYTE;
	s->addWidth = addWidth;
	const int R = viewRow();
	setSelection(a, c, s->block, c % R == 0 && c != a);
	if (a == c)
		setPosition(c);
	updateScrollBars();
	verticalScrollBar()->setValue(int(firstVisRow * oldColumns / std::max(1, s->columns)));
}

void HexView::runCommand(int id)
{
	switch (id)
	{
	case IDM_EDIT_CUT: cut(); break;
	case IDM_EDIT_COPY: copy(); break;
	case IDM_EDIT_PASTE: paste(); break;
	case IDM_EDIT_DELETE: deleteSel(); break;
	case IDM_EDIT_SELECTALL: selectAll(); break;
	case IDM_EDIT_COPY_BINARY: copyBinary(); break;
	case IDM_EDIT_CUT_BINARY: cutBinary(); break;
	case IDM_EDIT_PASTE_BINARY: pasteBinary(); break;
	case IDM_VIEW_ZOOMIN: zoomIn(); break;
	case IDM_VIEW_ZOOMOUT: zoomOut(); break;
	case IDM_VIEW_ZOOMRESTORE: zoomRestore(); break;
	case IDM_SEARCH_FIND: openFind(false); break;
	case IDM_SEARCH_REPLACE: openFind(true); break;
	case IDM_SEARCH_FINDNEXT: findNextPrev(true, false); break;
	case IDM_SEARCH_FINDPREV: findNextPrev(false, false); break;
	case IDM_SEARCH_VOLATILE_FINDNEXT: findNextPrev(true, true); break;
	case IDM_SEARCH_VOLATILE_FINDPREV: findNextPrev(false, true); break;
	case IDM_SEARCH_GOTOLINE: openGoto(); break;
	case IDM_SEARCH_NEXT_BOOKMARK: nextBookmark(); break;
	case IDM_SEARCH_PREV_BOOKMARK: prevBookmark(); break;
	case IDM_SEARCH_TOGGLE_BOOKMARK: toggleBookmark(currentLine()); break;
	case IDM_SEARCH_CLEAR_BOOKMARKS: clearBookmarks(); break;
	case IDM_SEARCH_CUTMARKEDLINES: copyBookmarkLines(true); break;
	case IDM_SEARCH_COPYMARKEDLINES: copyBookmarkLines(false); break;
	case IDM_SEARCH_PASTEMARKEDLINES: pasteBookmarkLines(); break;
	case IDM_SEARCH_DELETEMARKEDLINES: deleteBookmarkLines(); break;
	default: break; // ignored
	}
}

// ---------------------------------------------------------------------------------------------------------------
// ColumnDlg: one number

int askNumber(const QString& title, int value, QWidget* parent)
{
	QDialog dlg(parent);
	dlg.setObjectName(QStringLiteral("HexEditorColumn"));
	dlg.setWindowTitle(title);
	auto* lay = new QHBoxLayout(&dlg);
	auto* edit = new QLineEdit(QString::number(value), &dlg);
	edit->setObjectName(QStringLiteral("Value"));
	edit->setValidator(new QIntValidator(0, 9999, edit));
	edit->setAlignment(Qt::AlignCenter);
	edit->setMaximumWidth(60);
	auto* ok = new QPushButton(QStringLiteral("Ok"), &dlg);
	ok->setObjectName(QStringLiteral("Ok"));
	ok->setDefault(true);
	lay->addWidget(edit);
	lay->addWidget(ok);
	QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
	edit->selectAll();
	if (dlg.exec() != QDialog::Accepted)
		return value;
	return edit->text().toInt();
}

// TrackMenu
void HexView::contextMenu(const QPoint& global)
{
	DocState* s = st();
	if (!s)
		return;
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("HexEditorContextMenu"));
	const bool selOk = isSel() && (!s->block || s->aCol != s->cCol);
	const bool canPaste = !QGuiApplication::clipboard()->text().isEmpty() || g_clipboard.valid();
	QAction* aCut = menu.addAction(QStringLiteral("Cut"));
	QAction* aCopy = menu.addAction(QStringLiteral("Copy"));
	QAction* aPaste = menu.addAction(QStringLiteral("Paste"));
	QAction* aDelete = menu.addAction(QStringLiteral("Delete"));
	menu.addSeparator();
	QAction* aCutBin = menu.addAction(QStringLiteral("Cut Binary Content"));
	QAction* aCopyBin = menu.addAction(QStringLiteral("Copy Binary Content"));
	QAction* aPasteBin = menu.addAction(QStringLiteral("Paste Binary Content"));
	menu.addSeparator();
	QMenu* view = menu.addMenu(QStringLiteral("View in"));
	QAction* a8 = view->addAction(QStringLiteral("8-Bit"));
	QAction* a16 = view->addAction(QStringLiteral("16-Bit"));
	QAction* a32 = view->addAction(QStringLiteral("32-Bit"));
	QAction* a64 = view->addAction(QStringLiteral("64-Bit"));
	for (auto [a, b] : { std::pair{ a8, HEX_BYTE }, std::pair{ a16, HEX_WORD }, std::pair{ a32, HEX_DWORD }, std::pair{ a64, HEX_LONG } })
	{
		a->setCheckable(true);
		a->setChecked(s->bits == b);
	}
	view->addSeparator();
	QAction* aBin = view->addAction(s->isBin ? QStringLiteral("to Hex") : QStringLiteral("to Binary"));
	QAction* aEndian = nullptr;
	if (s->bits > HEX_BYTE)
		aEndian = view->addAction(s->isLittle ? QStringLiteral("to BigEndian") : QStringLiteral("to LittleEndian"));
	menu.addSeparator();
	QAction* aAddWidth = menu.addAction(QStringLiteral("Address Width..."));
	QAction* aColumns = menu.addAction(QStringLiteral("Columns..."));
	for (QAction* a : { aCut, aCopy, aDelete, aCutBin, aCopyBin })
		a->setEnabled(selOk);
	aPaste->setEnabled(canPaste);
	aPasteBin->setEnabled(canPaste);

	QAction* chosen = menu.exec(global);
	if (!chosen)
		return;
	const int R = viewRow();
	int columns = s->columns, bits = s->bits, addWidth = s->addWidth;
	bool isBin = s->isBin, isLittle = s->isLittle;
	if (chosen == aCut)
		cut();
	else if (chosen == aCopy)
		copy();
	else if (chosen == aPaste)
		paste();
	else if (chosen == aDelete)
		deleteSel();
	else if (chosen == aCutBin)
		cutBinary();
	else if (chosen == aCopyBin)
		copyBinary();
	else if (chosen == aPasteBin)
		pasteBinary();
	else
	{
		if (chosen == aAddWidth)
		{
			const int val = askNumber(QStringLiteral("Address Width"), s->addWidth, this);
			if (val < 4 || val > 16)
			{
				nplx::messageBox("Hex-Editor", "Only values between 4 and 16 possible.", true);
				return;
			}
			addWidth = val;
		}
		else if (chosen == aColumns)
		{
			const int val = askNumber(QStringLiteral("Column Count"), s->columns, this);
			if (val <= 0 || val > 128 / s->bits)
			{
				maxColumnsError();
				return;
			}
			columns = val;
		}
		else if (chosen == a8 || chosen == a16 || chosen == a32 || chosen == a64)
		{
			if (!shouldDeleteCompare())
				return;
			bits = chosen == a8 ? HEX_BYTE : chosen == a16 ? HEX_WORD : chosen == a32 ? HEX_DWORD : HEX_LONG;
			columns = R >= bits ? R / bits : 1;
			s->firstRow = 0;
		}
		else if (chosen == aBin)
			isBin = !isBin;
		else if (chosen == aEndian)
			isLittle = !isLittle;
		else
			return;
		if (bits == HEX_BYTE)
			isLittle = false;
		setLayout(columns, bits, isBin, isLittle, addWidth);
	}
}

// ---------------------------------------------------------------------------------------------------------------
// the plugin

enum { CMD_VIEW, CMD_COMPARE, CMD_CLEARCOMPARE, CMD_SEP1, CMD_INSERTCOLUMNS, CMD_PATTERN, CMD_SEP2, CMD_OPTIONS, CMD_HELP, CmdCount };
FuncItem g_funcs[CmdCount];
ShortcutKey g_viewKey{ true, true, true, 0x48 };

HexView* currentHex()
{
	int which = 0;
	host().npp(NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&which));
	return g_views[which == 1 ? 1 : 0];
}

QAction* pluginAction(int index)
{
	auto* plugins = static_cast<QMenu*>(reinterpret_cast<void*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU)));
	if (!plugins)
		return nullptr;
	std::function<QAction*(QMenu*)> search = [&](QMenu* m) -> QAction* {
		for (QAction* a : m->actions())
		{
			if (a->menu())
			{
				if (QAction* found = search(a->menu()))
					return found;
			}
			else if (!a->isSeparator() && a->data().toInt() == g_funcs[index]._cmdID)
				return a;
		}
		return nullptr;
	};
	return search(plugins);
}

// setMenu
void updateMenu()
{
	HexView* cur = currentHex();
	const bool visible = cur && cur->isShown();
	host().setMenuCheck(g_funcs[CMD_VIEW], visible);
	if (QAction* a = pluginAction(CMD_INSERTCOLUMNS))
		a->setEnabled(visible);
	if (QAction* a = pluginAction(CMD_PATTERN))
		a->setEnabled(visible);
	bool canCompare = false;
	if (g_views[0] && g_views[1] && g_views[0]->isShown() && g_views[1]->isShown())
		canCompare = host().pathOfBuffer(g_views[0]->buffer()) != host().pathOfBuffer(g_views[1]->buffer());
	if (QAction* a = pluginAction(CMD_COMPARE))
		a->setEnabled(canCompare);
	if (QAction* a = pluginAction(CMD_CLEARCOMPARE))
		a->setEnabled(cur && cur->st() && cur->st()->cmp);
}

void syncViews()
{
	for (int i = 0; i < 2; ++i)
	{
		if (!g_views[i])
			continue;
		const LRESULT idx = host().npp(NPPM_GETCURRENTDOCINDEX, 0, i);
		const UINT_PTR id = idx < 0 ? 0 : static_cast<UINT_PTR>(host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(idx), i));
		g_views[i]->setBuffer(id);
	}
	updateMenu();
}

void toggleHexEdit()
{
	if (HexView* v = currentHex())
	{
		if (!v->buffer())
			syncViews();
		v->toggle();
	}
	updateMenu();
}

// DoCompare
void compareHex()
{
	HexView* v1 = g_views[0];
	HexView* v2 = g_views[1];
	if (!v1 || !v2 || !v1->isShown() || !v2->isShown())
		return;
	DocState* p1 = v1->st();
	DocState* p2 = v2->st();
	if (p1->bits != p2->bits || p1->columns != p2->columns || p1->isBin != p2->isBin)
	{
		// CompareDlg: which view's layout both get
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("HexEditorCompare"));
		dlg.setWindowTitle(QStringLiteral("Hex-Editor Compare"));
		auto* lay = new QVBoxLayout(&dlg);
		const bool upDown = v1->sciWidget()->mapToGlobal(QPoint()).x() == v2->sciWidget()->mapToGlobal(QPoint()).x();
		lay->addWidget(new QLabel(upDown ? QStringLiteral("The layout settings are different.\nWould you like to set to top or to bottom view?")
		                                 : QStringLiteral("The layout settings are different.\nWould you like to set to left or to right view?"),
			&dlg));
		auto* row = new QHBoxLayout;
		auto* first = new QPushButton(upDown ? QStringLiteral("Top") : QStringLiteral("Left"), &dlg);
		auto* second = new QPushButton(upDown ? QStringLiteral("Bottom") : QStringLiteral("Right"), &dlg);
		first->setObjectName(QStringLiteral("First"));
		second->setObjectName(QStringLiteral("Second"));
		row->addWidget(first);
		row->addWidget(second);
		lay->addLayout(row);
		const bool mainFirst = upDown ? v1->sciWidget()->mapToGlobal(QPoint()).y() <= v2->sciWidget()->mapToGlobal(QPoint()).y()
		                              : v1->sciWidget()->mapToGlobal(QPoint()).x() <= v2->sciWidget()->mapToGlobal(QPoint()).x();
		int choice = 0;
		QObject::connect(first, &QPushButton::clicked, &dlg, [&] { choice = 1; dlg.accept(); });
		QObject::connect(second, &QPushButton::clicked, &dlg, [&] { choice = 2; dlg.accept(); });
		if ((currentHex() == v1) == mainFirst)
			first->setFocus();
		else
			second->setFocus();
		if (dlg.exec() != QDialog::Accepted || choice == 0)
			return;
		// the chosen view keeps its layout, the other one takes it
		const bool chosenIsMain = (choice == 1) == mainFirst;
		HexView* from = chosenIsMain ? v1 : v2;
		HexView* to = chosenIsMain ? v2 : v1;
		const DocState* f = from->st();
		const DocState* t = to->st();
		to->setLayout(f->columns, f->bits, f->isBin, t->isLittle, t->addWidth);
	}
	const QByteArray b1 = v1->docRange(0, v1->length());
	const QByteArray b2 = v2->docRange(0, v2->length());
	const int bits = v1->st()->bits;
	const qint64 minLength = std::min(b1.size(), b2.size()) + 1;
	const qint64 maxLength = std::max(b1.size(), b2.size()) + 1;
	auto cmp = std::make_shared<CmpResult>();
	bool match = true;
	char val = 0;
	for (qint64 i = 0; i < minLength - 1; ++i)
	{
		if (b1.at(int(i)) != b2.at(int(i)))
		{
			val = 1;
			match = false;
		}
		if ((i + 1) % bits == 0)
		{
			cmp->diff.push_back(val);
			val = 0;
		}
	}
	if (b1.size() != b2.size())
		match = false;
	if (match)
	{
		nplx::messageBox("Hex-Editor Compare", "Files Match.");
		return;
	}
	if ((minLength - 1) % bits)
		cmp->diff.push_back(1);
	for (qint64 i = qint64(cmp->diff.size()); i < maxLength / bits + 1; ++i)
		cmp->diff.push_back(1);
	v1->st()->cmp = cmp;
	v2->st()->cmp = cmp;
	v1->viewport()->update();
	v2->viewport()->update();
	updateMenu();
}

void clearCompare()
{
	if (HexView* v = currentHex())
		v->clearCompare();
	updateMenu();
}

// ---------------------------------------------------------------------------------------------------------------
// MultiTypeCombo: hex / ANSI / Unicode text

enum class DataType { Hex, Ansi, Uni };
const char* g_strCode[] = { "Hexadecimal", "ANSI String", "Unicode String" };

// decode: the bytes of the box text; ok false when nothing to search
QByteArray decodeText(const QString& text, DataType type, Coding doc, bool warnOdd = true)
{
	switch (type)
	{
	case DataType::Ansi:
		return text.toLatin1();
	case DataType::Uni:
		if (doc == Coding::Ucs2Be || doc == Coding::Ucs2Le)
		{
			QByteArray out;
			for (QChar ch : text)
			{
				const char hi = char(ch.unicode() >> 8), lo = char(ch.unicode() & 0xff);
				if (doc == Coding::Ucs2Be)
					out.append(hi).append(lo);
				else
					out.append(lo).append(hi);
			}
			return out;
		}
		return text.toUtf8();
	case DataType::Hex:
	{
		QString digits = text;
		digits.remove(QLatin1Char(' '));
		if (digits.size() & 1)
		{
			if (warnOdd)
				nplx::messageBox("Hex-Editor", "There are odd digits. The data will be truncated!", true);
			digits.chop(1);
		}
		QByteArray out;
		for (int i = 0; i + 1 < digits.size(); i += 2)
		{
			const int h = hexValue(digits.at(i)), l = hexValue(digits.at(i + 1));
			out.append(char(((h < 0 ? 0 : h) << 4) | (l < 0 ? 0 : l)));
		}
		return out;
	}
	}
	return {};
}

QString encodeText(const QByteArray& bytes, DataType type, Coding doc)
{
	switch (type)
	{
	case DataType::Ansi:
		return QString::fromLatin1(bytes);
	case DataType::Uni:
		if (doc == Coding::Ucs2Be || doc == Coding::Ucs2Le)
		{
			QString out;
			for (int i = 0; i + 1 < bytes.size(); i += 2)
			{
				const ushort u = doc == Coding::Ucs2Be ? ushort((uchar(bytes[i]) << 8) | uchar(bytes[i + 1])) : ushort((uchar(bytes[i + 1]) << 8) | uchar(bytes[i]));
				out.append(QChar(u));
			}
			return out;
		}
		return QString::fromUtf8(bytes);
	case DataType::Hex:
		return bytesToHexText(bytes);
	}
	return {};
}

class MultiTypeCombo : public QComboBox
{
public:
	explicit MultiTypeCombo(QWidget* parent) : QComboBox(parent)
	{
		setEditable(true);
		setInsertPolicy(QComboBox::NoInsert);
		setMinimumWidth(260);
		setCodingType(DataType::Hex);
	}
	DataType type() const { return _type; }
	void setCodingType(DataType t)
	{
		_type = t;
		if (t == DataType::Hex)
		{
			static const QRegularExpression rx(QStringLiteral("[0-9a-fA-F ]*"));
			lineEdit()->setValidator(new QRegularExpressionValidator(rx, lineEdit()));
		}
		else
			lineEdit()->setValidator(nullptr);
	}
	// changeCoding: the text and the history in another type
	void changeCoding(DataType t, Coding doc)
	{
		const QByteArray bytes = decodeText(currentText(), _type, doc, false);
		QList<QByteArray> items;
		for (int i = 0; i < count(); ++i)
			items << decodeText(itemText(i), _type, doc, false);
		setCodingType(t);
		clear();
		for (const QByteArray& b : items)
			addItem(encodeText(b, t, doc));
		setEditText(encodeText(bytes, t, doc));
	}
	QByteArray bytes(Coding doc) const { return decodeText(currentText(), _type, doc); }
	void setBytes(const QByteArray& b, Coding doc) { setEditText(encodeText(b, _type, doc)); }
	void addText(Coding doc)
	{
		const QString t = currentText();
		if (t.isEmpty())
			return;
		(void)doc;
		const int i = findText(t);
		if (i >= 0)
			removeItem(i);
		insertItem(0, t);
		setCurrentIndex(0);
		while (count() > 20)
			removeItem(count() - 1);
	}

private:
	DataType _type = DataType::Hex;
};

// ---------------------------------------------------------------------------------------------------------------
// GotoDlg

class GotoDlg : public QDialog
{
public:
	GotoDlg() : QDialog(mainWindow())
	{
		setObjectName(QStringLiteral("HexEditorGoto"));
		setWindowTitle(QStringLiteral("Go To..."));
		auto* grid = new QGridLayout(this);
		grid->addWidget(new QLabel(QStringLiteral("You are here:"), this), 0, 0);
		_here = new QLabel(this);
		_here->setObjectName(QStringLiteral("CurrentLine"));
		grid->addWidget(_here, 0, 1);
		grid->addWidget(new QLabel(QStringLiteral("You want to go:"), this), 1, 0);
		_edit = new QLineEdit(this);
		_edit->setObjectName(QStringLiteral("GotoEdit"));
		grid->addWidget(_edit, 1, 1);
		grid->addWidget(new QLabel(QStringLiteral("You can't go further than:"), this), 2, 0);
		_last = new QLabel(this);
		_last->setObjectName(QStringLiteral("LastLine"));
		grid->addWidget(_last, 2, 1);
		auto* go = new QPushButton(QStringLiteral("&Go !"), this);
		go->setObjectName(QStringLiteral("Go"));
		go->setDefault(true);
		auto* nowhere = new QPushButton(QStringLiteral("I'm going &nowhere"), this);
		nowhere->setObjectName(QStringLiteral("Nowhere"));
		grid->addWidget(go, 1, 2);
		grid->addWidget(nowhere, 2, 2);
		auto* box = new QGroupBox(this);
		auto* boxLay = new QHBoxLayout(box);
		_address = new QRadioButton(QStringLiteral("Address"), box);
		_address->setObjectName(QStringLiteral("Address"));
		_offset = new QRadioButton(QStringLiteral("Offset"), box);
		_offset->setObjectName(QStringLiteral("Offset"));
		_line = new QCheckBox(QStringLiteral("...to Line"), box);
		_line->setObjectName(QStringLiteral("ToLine"));
		boxLay->addWidget(_address);
		boxLay->addWidget(_offset);
		boxLay->addStretch();
		boxLay->addWidget(_line);
		grid->addWidget(box, 3, 0, 1, 3);
		_address->setChecked(true);
		_line->setChecked(!g_gotoIsHex);
		_isHex = g_gotoIsHex;
		connect(go, &QPushButton::clicked, this, [this] { onGo(); });
		connect(nowhere, &QPushButton::clicked, this, &QDialog::hide);
		connect(_line, &QCheckBox::clicked, this, [this] { calcAddress(); });
		connect(_address, &QRadioButton::clicked, this, [this] { calcAddress(); });
		connect(_offset, &QRadioButton::clicked, this, [this] { calcAddress(); });
		setValidator();
	}
	void open_(HexView* v)
	{
		_view = v;
		updateDialog();
		show();
		raise();
		activateWindow();
		_edit->setFocus();
	}

protected:
	void changeEvent(QEvent* e) override
	{
		if (e->type() == QEvent::ActivationChange && isActiveWindow())
			updateDialog();
		QDialog::changeEvent(e);
	}
	void hideEvent(QHideEvent* e) override
	{
		g_gotoIsHex = _isHex;
		saveSettings();
		QDialog::hideEvent(e);
	}

private:
	void setValidator()
	{
		static const QRegularExpression hex(QStringLiteral("[0-9a-fA-F]*")), dec(QStringLiteral("[0-9]*"));
		_edit->setValidator(new QRegularExpressionValidator(_isHex ? hex : dec, _edit));
	}
	void onGo()
	{
		HexView* v = _view;
		if (!v || !v->isShown())
			return hide();
		bool ok = false;
		if (_isHex)
		{
			qint64 pos = _offset->isChecked() ? v->cursorPos() : 0;
			pos += _edit->text().toLongLong(&ok, 16);
			const qint64 max = v->length() - 1;
			pos = std::clamp<qint64>(pos, 0, std::max<qint64>(0, max));
			v->setSelection(pos, pos);
			v->setPosition(pos);
		}
		else
		{
			qint64 pos = _offset->isChecked() ? v->currentLine() + LINE_OFFSET : 0;
			pos += _edit->text().toLongLong(&ok) - LINE_OFFSET;
			const qint64 max = v->rowCount() - 1;
			v->setCurrentLine(std::clamp<qint64>(pos, 0, max));
		}
		hide();
		v->setFocus();
	}
	void calcAddress()
	{
		_isHex = !_line->isChecked();
		HexView* v = _view;
		updateDialog();
		setValidator();
		if (!v || !v->st())
			return;
		const QString temp = _edit->text();
		if (temp.isEmpty())
			return;
		const int R = v->viewRow();
		if (_isHex)
			_edit->setText(QString::number(temp.toLongLong() * R, 16));
		else
		{
			const qint64 n = temp.toLongLong(nullptr, 16) / R;
			_edit->setText(QString::number(_offset->isChecked() ? n : n + 1));
		}
	}
	void updateDialog()
	{
		HexView* v = _view;
		if (!v || !v->st())
			return;
		if (_isHex)
		{
			const qint64 cur = v->cursorPos(), max = v->length() - 1;
			_here->setText(QString::number(cur, 16).toUpper().rightJustified(8, QLatin1Char('0')));
			_last->setText(QString::number(_offset->isChecked() ? max - cur : max, 16).toUpper().rightJustified(8, QLatin1Char('0')));
		}
		else
		{
			const qint64 cur = v->currentLine(), max = v->rowCount() - 1;
			_here->setText(QString::number(cur + LINE_OFFSET));
			_last->setText(QString::number(_offset->isChecked() ? max - cur : max + LINE_OFFSET));
		}
	}

	QPointer<HexView> _view;
	QLabel* _here;
	QLabel* _last;
	QLineEdit* _edit;
	QRadioButton* _address;
	QRadioButton* _offset;
	QCheckBox* _line;
	bool _isHex = false;
};

QPointer<GotoDlg> g_goto;

void openGoto()
{
	HexView* v = currentHex();
	if (!v || !v->isShown())
		return;
	if (!g_goto)
		g_goto = new GotoDlg;
	g_goto->open_(v);
}

// ---------------------------------------------------------------------------------------------------------------
// FindReplaceDlg

class FindReplaceDlg : public QDialog
{
public:
	FindReplaceDlg() : QDialog(mainWindow())
	{
		setObjectName(QStringLiteral("HexEditorFindReplace"));
		auto* lay = new QVBoxLayout(this);
		_tabs = new QTabBar(this);
		_tabs->setObjectName(QStringLiteral("Switch"));
		_tabs->addTab(QStringLiteral("Find"));
		_tabs->addTab(QStringLiteral("Replace"));
		lay->addWidget(_tabs);
		auto* grid = new QGridLayout;
		lay->addLayout(grid);
		grid->addWidget(new QLabel(QStringLiteral("Find what :"), this), 0, 0);
		_find = new MultiTypeCombo(this);
		_find->setObjectName(QStringLiteral("FindCombo"));
		grid->addWidget(_find, 0, 1, 1, 2);
		_replaceLabel = new QLabel(QStringLiteral("Re&place with :"), this);
		grid->addWidget(_replaceLabel, 1, 0);
		_replace = new MultiTypeCombo(this);
		_replace->setObjectName(QStringLiteral("ReplaceCombo"));
		_replaceLabel->setBuddy(_replace);
		grid->addWidget(_replace, 1, 1, 1, 2);
		auto* typeLabel = new QLabel(QStringLiteral("Data &type :"), this);
		grid->addWidget(typeLabel, 2, 0);
		_type = new QComboBox(this);
		_type->setObjectName(QStringLiteral("DataType"));
		for (const char* c : g_strCode)
			_type->addItem(QString::fromLatin1(c));
		typeLabel->setBuddy(_type);
		grid->addWidget(_type, 2, 1);
		_inSel = new QCheckBox(QStringLiteral("In &selection"), this);
		_inSel->setObjectName(QStringLiteral("InSelection"));
		_inSel->setEnabled(false);
		grid->addWidget(_inSel, 2, 2);

		auto* buttons = new QVBoxLayout;
		_findNext = new QPushButton(QStringLiteral("Find Next"), this);
		_findNext->setObjectName(QStringLiteral("FindNext"));
		_findNext->setDefault(true);
		_count = new QPushButton(QStringLiteral("&Count"), this);
		_count->setObjectName(QStringLiteral("Count"));
		_replaceBtn = new QPushButton(QStringLiteral("&Replace"), this);
		_replaceBtn->setObjectName(QStringLiteral("Replace"));
		_replaceAll = new QPushButton(QStringLiteral("Replace &All"), this);
		_replaceAll->setObjectName(QStringLiteral("ReplaceAll"));
		auto* close = new QPushButton(QStringLiteral("Close"), this);
		close->setObjectName(QStringLiteral("Close"));
		for (QPushButton* b : { _findNext, _count, _replaceBtn, _replaceAll, close })
			buttons->addWidget(b);
		buttons->addStretch();
		grid->addLayout(buttons, 0, 3, 5, 1);

		auto* options = new QHBoxLayout;
		auto* left = new QVBoxLayout;
		_wrap = new QCheckBox(QStringLiteral("Wrap ar&ound"), this);
		_wrap->setObjectName(QStringLiteral("Wrap"));
		_wrap->setChecked(true);
		_matchCase = new QCheckBox(QStringLiteral("Match &case"), this);
		_matchCase->setObjectName(QStringLiteral("MatchCase"));
		auto* transRow = new QHBoxLayout;
		_trans = new QCheckBox(QStringLiteral("Transparency"), this);
		_trans->setObjectName(QStringLiteral("Transparency"));
		_slider = new QSlider(Qt::Horizontal, this);
		_slider->setObjectName(QStringLiteral("TransparencySlider"));
		_slider->setRange(20, 225);
		_slider->setValue(200);
		_slider->setVisible(false);
		transRow->addWidget(_trans);
		transRow->addWidget(_slider);
		left->addWidget(_wrap);
		left->addWidget(_matchCase);
		left->addStretch();
		left->addLayout(transRow);
		options->addLayout(left);
		auto* dirBox = new QGroupBox(QStringLiteral("Direction"), this);
		auto* dirLay = new QVBoxLayout(dirBox);
		_up = new QRadioButton(QStringLiteral("&Up"), dirBox);
		_up->setObjectName(QStringLiteral("DirUp"));
		_down = new QRadioButton(QStringLiteral("&Down"), dirBox);
		_down->setObjectName(QStringLiteral("DirDown"));
		_down->setChecked(true);
		dirLay->addWidget(_up);
		dirLay->addWidget(_down);
		auto* posBox = new QGroupBox(QStringLiteral("Display Position"), this);
		auto* posLay = new QVBoxLayout(posBox);
		_top = new QRadioButton(QStringLiteral("Top"), posBox);
		_top->setObjectName(QStringLiteral("PosTop"));
		_middle = new QRadioButton(QStringLiteral("Middle"), posBox);
		_middle->setObjectName(QStringLiteral("PosMiddle"));
		_bottom = new QRadioButton(QStringLiteral("Bottom"), posBox);
		_bottom->setObjectName(QStringLiteral("PosBottom"));
		_bottom->setChecked(true);
		posLay->addWidget(_top);
		posLay->addWidget(_middle);
		posLay->addWidget(_bottom);
		auto* boxes = new QVBoxLayout;
		boxes->addWidget(dirBox);
		boxes->addWidget(posBox);
		options->addLayout(boxes);
		options->addStretch();
		grid->addLayout(options, 3, 0, 2, 3);

		connect(_tabs, &QTabBar::currentChanged, this, [this](int i) {
			_isReplace = i == 1;
			updateDialog();
		});
		connect(_findNext, &QPushButton::clicked, this, [this] { onFind(false); });
		connect(_replaceBtn, &QPushButton::clicked, this, [this] { onReplace(); });
		connect(_count, &QPushButton::clicked, this, [this] { processAll(false); });
		connect(_replaceAll, &QPushButton::clicked, this, [this] { processAll(true); });
		connect(close, &QPushButton::clicked, this, [this] {
			hide();
			if (_view)
				_view->setFocus();
		});
		connect(_type, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
			const Coding doc = docCoding();
			_find->changeCoding(DataType(i), doc);
			_replace->changeCoding(DataType(i), doc);
		});
		connect(_trans, &QCheckBox::toggled, this, [this] { setTrans(); });
		connect(_slider, &QSlider::valueChanged, this, [this] { setTrans(); });
	}

	void open_(HexView* v, bool replace)
	{
		_view = v;
		_isReplace = replace;
		show();
		raise();
		activateWindow();
		updateDialog();
		_find->setFocus();
		_find->lineEdit()->selectAll();
	}

	// findNext / findPrev (F3, Shift+F3; isVolatile: Ctrl+F3, the selection)
	void findNextPrev(HexView* v, bool next, bool isVolatile)
	{
		_view = v;
		const bool down = _down->isChecked();
		_down->setChecked(next);
		_up->setChecked(!next);
		onFind(isVolatile);
		_down->setChecked(down);
		_up->setChecked(!down);
	}

protected:
	void changeEvent(QEvent* e) override
	{
		if (e->type() == QEvent::ActivationChange && isActiveWindow() && _view && _view->st())
			_inSel->setEnabled(_view->isSel());
		QDialog::changeEvent(e);
	}

private:
	Coding docCoding() const { return (_view && _view->st()) ? _view->st()->codePage : Coding::Ansi; }
	int displayMode() const { return _top->isChecked() ? 1 : _middle->isChecked() ? 2 : 3; }
	void setTrans()
	{
		_slider->setVisible(_trans->isChecked());
		setWindowOpacity(_trans->isChecked() ? _slider->value() / 255.0 : 1.0);
	}
	void updateDialog()
	{
		_tabs->blockSignals(true);
		_tabs->setCurrentIndex(_isReplace ? 1 : 0);
		_tabs->blockSignals(false);
		setWindowTitle(_isReplace ? QStringLiteral("Replace") : QStringLiteral("Find"));
		_count->setVisible(!_isReplace);
		_replaceBtn->setVisible(_isReplace);
		_replaceLabel->setVisible(_isReplace);
		_replace->setVisible(_isReplace);
		_replaceAll->setVisible(_isReplace);
		_inSel->setVisible(_isReplace);
		// getSelText: the selection, in the box
		const QByteArray sel = selText();
		if (!sel.isEmpty())
			_find->setBytes(sel, docCoding());
		_inSel->setEnabled(!sel.isEmpty());
	}
	QByteArray selText() const
	{
		HexView* v = _view;
		if (!v || !v->st() || !v->isSel() || v->st()->block)
			return {};
		const qint64 b = std::min(v->anchorPos(), v->cursorPos()), e = std::max(v->anchorPos(), v->cursorPos());
		if (e - b > 1024)
			return {};
		return v->displayRange(b, e);
	}
	bool matches(const QByteArray& data, qint64 at, const QByteArray& what) const
	{
		if (at < 0 || at + what.size() > data.size())
			return false;
		if (_matchCase->isChecked())
			return std::equal(what.begin(), what.end(), data.begin() + at);
		for (int i = 0; i < what.size(); ++i)
		{
			const auto x = static_cast<unsigned char>(data.at(int(at + i))), y = static_cast<unsigned char>(what.at(i));
			if (x != y && QChar::toLower(uint(x)) != QChar::toLower(uint(y)))
				return false;
		}
		return true;
	}
	qint64 search(const QByteArray& data, const QByteArray& what, qint64 from, qint64 to, bool down) const
	{
		if (what.isEmpty())
			return -1;
		if (down)
		{
			for (qint64 i = std::max<qint64>(0, from); i + what.size() <= std::min<qint64>(to, data.size()); ++i)
				if (matches(data, i, what))
					return i;
		}
		else
		{
			for (qint64 i = std::min<qint64>(from, data.size()) - what.size(); i >= std::max<qint64>(0, to); --i)
				if (matches(data, i, what))
					return i;
		}
		return -1;
	}
	void cantFind()
	{
		nplx::messageBox(_isReplace ? "Replace" : "Find", "Can't find");
	}
	void onFind(bool isVolatile)
	{
		HexView* v = _view;
		if (!v || !v->isShown())
			return;
		QByteArray what;
		if (!isVolatile)
		{
			what = _find->bytes(docCoding());
			if (what.isEmpty())
				return;
		}
		else
		{
			what = selText();
			if (what.isEmpty())
			{
				nplx::messageBox("Hex-Editor", "Select something in the text!");
				return;
			}
		}
		const QByteArray data = v->displayRange(0, v->length());
		const qint64 posBeg = std::min(v->anchorPos(), v->cursorPos());
		const qint64 posEnd = std::max(v->anchorPos(), v->cursorPos());
		const bool down = _down->isChecked();
		qint64 found = down ? search(data, what, posEnd, data.size(), true) : search(data, what, posBeg, 0, false);
		if (found < 0 && _wrap->isChecked())
			found = down ? search(data, what, 0, posBeg + what.size() - 1, true) : search(data, what, data.size(), posEnd - what.size() + 1, false);
		if (found < 0)
		{
			cantFind();
			return;
		}
		const int R = v->viewRow();
		const qint64 e = found + what.size();
		v->setSelection(found, e, false, e % R == 0 && e != found);
		v->ensureCursorVisible(displayMode());
		if (!isVisible())
			v->setFocus();
		if (!isVolatile)
			_find->addText(docCoding());
	}
	void onReplace()
	{
		HexView* v = _view;
		if (!v || !v->isShown())
			return;
		const QByteArray what = _find->bytes(docCoding());
		const QByteArray with = _replace->bytes(docCoding());
		const qint64 posBeg = std::min(v->anchorPos(), v->cursorPos());
		const qint64 posEnd = std::max(v->anchorPos(), v->cursorPos());
		HexView::Edit isRep = HexView::Edit::Ok;
		if (!what.isEmpty() && posEnd - posBeg == what.size())
		{
			const QByteArray current = v->displayRange(posBeg, posEnd);
			if (matches(current, 0, what))
			{
				v->S(SCI_BEGINUNDOACTION);
				isRep = v->replaceDisplay(posBeg, what.size(), with);
				v->S(SCI_ENDUNDOACTION);
				if (isRep == HexView::Edit::Ok)
				{
					v->setPosition(posBeg + with.size());
					_find->addText(docCoding());
					_replace->addText(docCoding());
				}
			}
		}
		if (isRep == HexView::Edit::Ok)
			onFind(false);
		else
			littleReplaceError();
	}
	void processAll(bool replaceAll)
	{
		HexView* v = _view;
		if (!v || !v->isShown())
			return;
		const QByteArray what = _find->bytes(docCoding());
		const QByteArray with = _replace->bytes(docCoding());
		int cnt = 0;
		int cntError = 0;
		if (!what.isEmpty())
		{
			qint64 from = 0;
			qint64 to = v->length();
			if (replaceAll && _inSel->isChecked() && _inSel->isEnabled())
			{
				from = std::min(v->anchorPos(), v->cursorPos());
				to = std::max(v->anchorPos(), v->cursorPos());
			}
			if (replaceAll)
				v->S(SCI_BEGINUNDOACTION);
			QByteArray data = v->displayRange(0, v->length());
			qint64 pos = from;
			while (true)
			{
				const qint64 found = search(data, what, pos, to, true);
				if (found < 0)
					break;
				if (!replaceAll)
				{
					++cnt;
					pos = found + what.size();
					continue;
				}
				const HexView::Edit r = v->replaceDisplay(found, what.size(), with);
				if (r == HexView::Edit::Stride)
				{
					v->S(SCI_ENDUNDOACTION);
					littleReplaceError();
					return;
				}
				if (r == HexView::Edit::Ok)
				{
					++cnt;
					data = v->displayRange(0, v->length());
					to += with.size() - what.size();
					pos = found + with.size();
				}
				else
				{
					++cntError;
					pos = found + what.size();
				}
			}
			if (replaceAll)
			{
				v->S(SCI_ENDUNDOACTION);
				v->setPosition(std::min(v->cursorPos(), v->length()));
				v->textChanged();
			}
		}
		if (cnt == 0)
		{
			nplx::messageBox("Find", "Can't find");
			return;
		}
		if (!replaceAll)
		{
			nplx::messageBox("Count", ss(QStringLiteral("%1 tokens are found.").arg(cnt)));
			_find->addText(docCoding());
		}
		else
		{
			QString text = QStringLiteral("%1 tokens are replaced.\n").arg(cnt);
			if (cntError)
				text += QStringLiteral("%1 tokens are skipped, because of alignment error.\n").arg(cntError);
			nplx::messageBox("Replace", ss(text));
			_find->addText(docCoding());
			_replace->addText(docCoding());
		}
	}

	QPointer<HexView> _view;
	bool _isReplace = false;
	QTabBar* _tabs;
	MultiTypeCombo* _find;
	MultiTypeCombo* _replace;
	QLabel* _replaceLabel;
	QComboBox* _type;
	QCheckBox* _inSel;
	QPushButton* _findNext;
	QPushButton* _count;
	QPushButton* _replaceBtn;
	QPushButton* _replaceAll;
	QCheckBox* _wrap;
	QCheckBox* _matchCase;
	QCheckBox* _trans;
	QSlider* _slider;
	QRadioButton* _up;
	QRadioButton* _down;
	QRadioButton* _top;
	QRadioButton* _middle;
	QRadioButton* _bottom;
};

QPointer<FindReplaceDlg> g_find;

void openFind(bool replace)
{
	HexView* v = currentHex();
	if (!v || !v->isShown())
		return;
	if (!g_find)
		g_find = new FindReplaceDlg;
	g_find->open_(v, replace);
}

void findNextPrev(bool next, bool isVolatile)
{
	HexView* v = currentHex();
	if (!v || !v->isShown())
		return;
	if (!g_find)
		g_find = new FindReplaceDlg;
	g_find->findNextPrev(v, next, isVolatile);
}

// ---------------------------------------------------------------------------------------------------------------
// PatternDlg: Pattern Replace and Insert Columns

class PatternDlg : public QDialog
{
public:
	PatternDlg() : QDialog(mainWindow())
	{
		setObjectName(QStringLiteral("HexEditorPattern"));
		auto* grid = new QGridLayout(this);
		grid->addWidget(new QLabel(QStringLiteral("Hex pattern:"), this), 0, 0);
		_pattern = new MultiTypeCombo(this);
		_pattern->setObjectName(QStringLiteral("PatternCombo"));
		grid->addWidget(_pattern, 0, 1, 1, 4);
		_colLabel = new QLabel(QStringLiteral("At column:"), this);
		grid->addWidget(_colLabel, 1, 0);
		_col = new QLineEdit(this);
		_col->setObjectName(QStringLiteral("Column"));
		_col->setValidator(new QIntValidator(0, 999, _col));
		_col->setMaximumWidth(50);
		grid->addWidget(_col, 1, 1);
		_countLabel = new QLabel(QStringLiteral("Count:"), this);
		grid->addWidget(_countLabel, 1, 2);
		_count = new QLineEdit(this);
		_count->setObjectName(QStringLiteral("Count"));
		_count->setValidator(new QIntValidator(0, 999, _count));
		_count->setMaximumWidth(50);
		grid->addWidget(_count, 1, 3);
		auto* buttons = new QHBoxLayout;
		auto* ok = new QPushButton(QStringLiteral("Ok"), this);
		ok->setObjectName(QStringLiteral("Ok"));
		ok->setDefault(true);
		auto* cancel = new QPushButton(QStringLiteral("Cancel"), this);
		cancel->setObjectName(QStringLiteral("Cancel"));
		buttons->addWidget(ok);
		buttons->addWidget(cancel);
		grid->addLayout(buttons, 1, 4);
		connect(cancel, &QPushButton::clicked, this, &QDialog::hide);
		connect(ok, &QPushButton::clicked, this, [this] {
			HexView* v = _view;
			if (!v || !v->isShown())
				return hide();
			v->S(SCI_BEGINUNDOACTION);
			const bool ret = _isReplace ? onReplace() : onInsert();
			v->S(SCI_ENDUNDOACTION);
			v->textChanged();
			if (ret)
				hide();
		});
	}
	void open_(HexView* v, bool replace)
	{
		_view = v;
		_isReplace = replace;
		setWindowTitle(replace ? QStringLiteral("Pattern Replace") : QStringLiteral("Insert Columns"));
		for (QWidget* w : std::initializer_list<QWidget*>{ _colLabel, _col, _countLabel, _count })
			w->setVisible(!replace);
		show();
		raise();
		activateWindow();
		_pattern->setFocus();
	}

private:
	Coding doc() const { return (_view && _view->st()) ? _view->st()->codePage : Coding::Ansi; }
	bool onInsert()
	{
		HexView* v = _view;
		const QByteArray pattern = _pattern->bytes(doc());
		if (pattern.isEmpty())
		{
			nplx::messageBox("Hex-Editor", "Pattern is not set!");
			return false;
		}
		DocState* s = v->st();
		const int count = _count->text().toInt();
		if (count == 0 || count + s->columns > 128 / s->bits)
		{
			maxColumnsError();
			return false;
		}
		int pos = _col->text().toInt();
		if (pos > s->columns)
		{
			nplx::messageBox("Hex-Editor", ss(QStringLiteral("Only column position between 0 and %1 possible.").arg(s->columns)), true);
			return false;
		}
		pos *= s->bits;
		const int R = v->viewRow();
		const qint64 lines = (v->length() + R - 1) / R;
		// the pattern repeated to a multiple of the inserted width
		QByteArray pat;
		do
			pat.append(pattern);
		while (pat.size() % (count * s->bits));
		const int width = count * s->bits;
		const int newColumns = count + s->columns;
		qint64 at = pos;
		int cntPat = 0;
		for (qint64 i = 0; i < lines; ++i)
		{
			const QByteArray part = pat.mid(cntPat, width);
			if (v->replaceDisplay(std::min(at, v->length()), 0, part) != HexView::Edit::Ok)
			{
				littleReplaceError();
				return false;
			}
			v->updateBookmarks(at, width);
			at += qint64(newColumns) * s->bits;
			cntPat += width;
			if (cntPat >= pat.size())
				cntPat = 0;
		}
		v->setLayout(newColumns, s->bits, s->isBin, s->isLittle, s->addWidth);
		_pattern->addText(doc());
		return true;
	}
	bool onReplace()
	{
		HexView* v = _view;
		DocState* s = v->st();
		qint64 posBeg = v->anchorPos();
		qint64 posEnd = v->cursorPos();
		if (posBeg == posEnd)
		{
			nplx::messageBox("Hex-Editor", "Select something in the text!");
			return false;
		}
		const QByteArray pattern = _pattern->bytes(doc());
		if (pattern.isEmpty())
		{
			nplx::messageBox("Hex-Editor", "Pattern is not set!");
			return false;
		}
		const int R = v->viewRow();
		bool ok = true;
		if (!s->block)
		{
			const qint64 length = std::abs(posEnd - posBeg);
			QByteArray pat;
			for (qint64 rest = length; rest > 0; rest -= pattern.size())
				pat.append(rest >= pattern.size() ? pattern : pattern.left(int(rest)));
			if (v->replaceDisplay(std::min(posBeg, posEnd), length, pat) != HexView::Edit::Ok)
			{
				littleReplaceError();
				ok = false;
			}
		}
		else
		{
			const int length = std::abs(s->aCol - s->cCol);
			const qint64 lines = std::abs(s->aRow - s->cRow);
			if (length == 0)
			{
				nplx::messageBox("Hex-Editor", "Select something in the text!");
				return false;
			}
			QByteArray pat;
			do
				pat.append(pattern);
			while (pat.size() % length);
			posBeg = std::min(s->aRow, s->cRow) * R + std::min(s->aCol, s->cCol);
			for (qint64 i = 0; i <= lines; ++i)
			{
				if (v->replaceDisplay(posBeg, length, pat.left(length)) != HexView::Edit::Ok)
				{
					littleReplaceError();
					return false;
				}
				posBeg += R;
			}
			v->setPosition(posBeg - R + length);
		}
		if (ok)
			_pattern->addText(doc());
		return ok;
	}

	QPointer<HexView> _view;
	bool _isReplace = false;
	MultiTypeCombo* _pattern;
	QLabel* _colLabel;
	QLineEdit* _col;
	QLabel* _countLabel;
	QLineEdit* _count;
};

QPointer<PatternDlg> g_pattern;

void insertColumnsDlg()
{
	HexView* v = currentHex();
	if (!v || !v->isShown())
		return;
	if (!g_pattern)
		g_pattern = new PatternDlg;
	g_pattern->open_(v, false);
}

void replacePatternDlg()
{
	HexView* v = currentHex();
	if (!v || !v->isShown())
		return;
	if (!g_pattern)
		g_pattern = new PatternDlg;
	g_pattern->open_(v, true);
}

// ---------------------------------------------------------------------------------------------------------------
// OptionDlg

class ColorButton : public QPushButton
{
public:
	ColorButton(const QString& name, quint32 value, QWidget* parent) : QPushButton(parent), _value(value)
	{
		setObjectName(name);
		setFixedWidth(48);
		refresh();
		connect(this, &QPushButton::clicked, this, [this] {
			const QColor c = QColorDialog::getColor(color(_value), this);
			if (c.isValid())
			{
				_value = colorref(c);
				refresh();
			}
		});
	}
	quint32 value() const { return _value; }
	void setValue(quint32 v) { _value = v; refresh(); }

private:
	void refresh()
	{
		QPixmap pm(28, 12);
		pm.fill(color(_value));
		setIcon(QIcon(pm));
		setIconSize(pm.size());
		setToolTip(color(_value).name());
	}
	quint32 _value;
};

class OptionDlg : public QDialog
{
public:
	OptionDlg() : QDialog(mainWindow())
	{
		setObjectName(QStringLiteral("HexEditorOptions"));
		setWindowTitle(QStringLiteral("Hex-Editor Options"));
		auto* lay = new QVBoxLayout(this);
		_tabs = new QTabWidget(this);
		_tabs->setObjectName(QStringLiteral("Tabs"));
		lay->addWidget(_tabs);

		// Start Layout
		auto* view = new QWidget(_tabs);
		auto* vg = new QGridLayout(view);
		const std::pair<int, const char*> bitsList[] = { { HEX_BYTE, "8-Bit" }, { HEX_WORD, "16-Bit" }, { HEX_DWORD, "32-Bit" }, { HEX_LONG, "64-Bit" } };
		int row = 0;
		for (const auto& [b, name] : bitsList)
		{
			auto* r = new QRadioButton(QString::fromLatin1(name), view);
			r->setObjectName(QStringLiteral("Bits%1").arg(b * 8));
			_bits.addButton(r, b);
			vg->addWidget(r, row++, 0);
		}
		_hex = new QRadioButton(QStringLiteral("Hexadecimal"), view);
		_hex->setObjectName(QStringLiteral("Hex"));
		_bin = new QRadioButton(QStringLiteral("Binary"), view);
		_bin->setObjectName(QStringLiteral("Bin"));
		auto* g2 = new QButtonGroup(view);
		g2->addButton(_hex);
		g2->addButton(_bin);
		vg->addWidget(_hex, 0, 1);
		vg->addWidget(_bin, 1, 1);
		_big = new QRadioButton(QStringLiteral("Big-Endian"), view);
		_big->setObjectName(QStringLiteral("BigEndian"));
		_little = new QRadioButton(QStringLiteral("Little-Endian"), view);
		_little->setObjectName(QStringLiteral("LittleEndian"));
		auto* g3 = new QButtonGroup(view);
		g3->addButton(_big);
		g3->addButton(_little);
		vg->addWidget(_big, 0, 2);
		vg->addWidget(_little, 1, 2);
		vg->addWidget(new QLabel(QStringLiteral("Column Count:"), view), 2, 1);
		_columns = new QLineEdit(view);
		_columns->setObjectName(QStringLiteral("Columns"));
		_columns->setValidator(new QIntValidator(0, 999, _columns));
		vg->addWidget(_columns, 2, 2);
		vg->addWidget(new QLabel(QStringLiteral("Address Width:"), view), 3, 1);
		_addWidth = new QLineEdit(view);
		_addWidth->setObjectName(QStringLiteral("AddressWidth"));
		_addWidth->setValidator(new QIntValidator(0, 99, _addWidth));
		vg->addWidget(_addWidth, 3, 2);
		_tabs->addTab(view, QStringLiteral("Start Layout"));

		// Startup
		auto* startup = new QWidget(_tabs);
		auto* sl = new QVBoxLayout(startup);
		sl->addWidget(new QLabel(QStringLiteral("Extensions:                    e.g.: .dat .exe"), startup));
		_ext = new QLineEdit(startup);
		_ext->setObjectName(QStringLiteral("Extensions"));
		sl->addWidget(_ext);
		auto* pr = new QHBoxLayout;
		pr->addWidget(new QLabel(QStringLiteral("Control char count in %"), startup));
		_percent = new QLineEdit(startup);
		_percent->setObjectName(QStringLiteral("Percent"));
		_percent->setMaxLength(3);
		_percent->setValidator(new QIntValidator(0, 999, _percent));
		_percent->setMaximumWidth(60);
		pr->addWidget(_percent);
		sl->addLayout(pr);
		sl->addStretch();
		_tabs->addTab(startup, QStringLiteral("Startup"));

		// Colors
		auto* colors = new QWidget(_tabs);
		auto* cg = new QGridLayout(colors);
		cg->addWidget(new QLabel(QStringLiteral("Text"), colors), 0, 1, Qt::AlignCenter);
		cg->addWidget(new QLabel(QStringLiteral("Back"), colors), 0, 2, Qt::AlignCenter);
		auto addRow = [&](int r, const char* label, const char* txtName, const char* bkName) {
			cg->addWidget(new QLabel(QString::fromLatin1(label), colors), r, 0);
			auto* t = new ColorButton(QString::fromLatin1(txtName), 0, colors);
			cg->addWidget(t, r, 1);
			ColorButton* b = nullptr;
			if (bkName)
			{
				b = new ColorButton(QString::fromLatin1(bkName), 0, colors);
				cg->addWidget(b, r, 2);
			}
			return std::pair{ t, b };
		};
		std::tie(_regTxt, _regBk) = addRow(1, "Regular Text:", "RegularText", "RegularBackground");
		std::tie(_selTxt, _selBk) = addRow(2, "Selection:", "SelectionText", "SelectionBackground");
		std::tie(_diffTxt, _diffBk) = addRow(3, "Compare:", "DifferenceText", "DifferenceBackground");
		std::tie(_bkTxt, _bkBk) = addRow(4, "Bookmark:", "BookmarkText", "BookmarkBackground");
		cg->addWidget(new QLabel(QStringLiteral("Current Line:"), colors), 5, 0);
		_curLine = new ColorButton(QStringLiteral("CurrentLine"), 0, colors);
		cg->addWidget(_curLine, 5, 2);
		_tabs->addTab(colors, QStringLiteral("Colors"));

		// Font
		auto* font = new QWidget(_tabs);
		auto* fg = new QGridLayout(font);
		fg->addWidget(new QLabel(QStringLiteral("Font Name:"), font), 0, 0);
		_fontName = new QComboBox(font);
		_fontName->setObjectName(QStringLiteral("FontName"));
		QStringList families = QFontDatabase::families();
		families.sort(Qt::CaseInsensitive);
		_fontName->addItems(families);
		fg->addWidget(_fontName, 0, 1, 1, 2);
		fg->addWidget(new QLabel(QStringLiteral("Font Size:"), font), 1, 0);
		_fontSize = new QComboBox(font);
		_fontSize->setObjectName(QStringLiteral("FontSize"));
		for (int sz : g_iFontSize)
			_fontSize->addItem(QString::number(sz));
		fg->addWidget(_fontSize, 1, 1);
		_capital = new QCheckBox(QStringLiteral("Capital letters mode"), font);
		_capital->setObjectName(QStringLiteral("Capital"));
		_focusRect = new QCheckBox(QStringLiteral("Mirror of Cursor is Rect"), font);
		_focusRect->setObjectName(QStringLiteral("FocusRect"));
		_bold = new QCheckBox(QStringLiteral("Bold"), font);
		_bold->setObjectName(QStringLiteral("Bold"));
		_italic = new QCheckBox(QStringLiteral("Italic"), font);
		_italic->setObjectName(QStringLiteral("Italic"));
		_underline = new QCheckBox(QStringLiteral("Underline"), font);
		_underline->setObjectName(QStringLiteral("Underline"));
		fg->addWidget(_capital, 2, 0, 1, 2);
		fg->addWidget(_focusRect, 3, 0, 1, 2);
		fg->addWidget(_bold, 1, 2);
		fg->addWidget(_italic, 2, 2);
		fg->addWidget(_underline, 3, 2);
		_tabs->addTab(font, QStringLiteral("Font"));

		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
		buttons->setObjectName(QStringLiteral("Buttons"));
		lay->addWidget(buttons);
		connect(buttons, &QDialogButtonBox::accepted, this, [this] {
			if (getParams())
				accept();
		});
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
		setParams();
	}

private:
	void setParams()
	{
		_columns->setText(QString::number(g_prop.columns));
		_addWidth->setText(QString::number(g_prop.addWidth));
		if (QAbstractButton* b = _bits.button(g_prop.bits))
			b->setChecked(true);
		(g_prop.isLittle ? _little : _big)->setChecked(true);
		(g_prop.isBin ? _bin : _hex)->setChecked(true);
		_ext->setText(g_prop.extensions);
		_percent->setText(g_prop.percent);
		int i = _fontName->findText(g_prop.fontName);
		if (i < 0)
		{
			_fontName->insertItem(0, g_prop.fontName);
			i = 0;
		}
		_fontName->setCurrentIndex(i);
		_fontSize->setCurrentIndex(g_prop.fontSizeElem);
		_bold->setChecked(g_prop.isBold);
		_italic->setChecked(g_prop.isItalic);
		_underline->setChecked(g_prop.isUnderline);
		_capital->setChecked(g_prop.isCapital);
		_focusRect->setChecked(g_prop.isFocusRect);
		_regTxt->setValue(g_prop.rgbRegTxt);
		_regBk->setValue(g_prop.rgbRegBk);
		_selTxt->setValue(g_prop.rgbSelTxt);
		_selBk->setValue(g_prop.rgbSelBk);
		_diffTxt->setValue(g_prop.rgbDiffTxt);
		_diffBk->setValue(g_prop.rgbDiffBk);
		_bkTxt->setValue(g_prop.rgbBkMkTxt);
		_bkBk->setValue(g_prop.rgbBkMkBk);
		_curLine->setValue(g_prop.rgbCurLine);
	}
	bool getParams()
	{
		const int add = _addWidth->text().toInt();
		const int col = _columns->text().toInt();
		const int bits = std::max(1, _bits.checkedId());
		if (col <= 0 || col > 128 / bits)
		{
			maxColumnsError("Hex-Editor: Column Count");
			_tabs->setCurrentIndex(0);
			return false;
		}
		if (add < 4 || add > 16)
		{
			nplx::messageBox("Hex-Editor: Address Width", "Only values between 4 and 16 possible.", true);
			_tabs->setCurrentIndex(0);
			return false;
		}
		g_prop.addWidth = add;
		g_prop.columns = col;
		g_prop.bits = bits;
		g_prop.isLittle = _little->isChecked();
		g_prop.isBin = _bin->isChecked();
		g_prop.extensions = _ext->text();
		g_prop.percent = _percent->text();
		g_prop.fontName = _fontName->currentText();
		g_prop.fontSizeElem = std::max(0, _fontSize->currentIndex());
		g_prop.isBold = _bold->isChecked();
		g_prop.isItalic = _italic->isChecked();
		g_prop.isUnderline = _underline->isChecked();
		g_prop.isCapital = _capital->isChecked();
		g_prop.isFocusRect = _focusRect->isChecked();
		g_prop.rgbRegTxt = _regTxt->value();
		g_prop.rgbRegBk = _regBk->value();
		g_prop.rgbSelTxt = _selTxt->value();
		g_prop.rgbSelBk = _selBk->value();
		g_prop.rgbDiffTxt = _diffTxt->value();
		g_prop.rgbDiffBk = _diffBk->value();
		g_prop.rgbBkMkTxt = _bkTxt->value();
		g_prop.rgbBkMkBk = _bkBk->value();
		g_prop.rgbCurLine = _curLine->value();
		return true;
	}

	QTabWidget* _tabs;
	QButtonGroup _bits;
	QRadioButton* _hex;
	QRadioButton* _bin;
	QRadioButton* _big;
	QRadioButton* _little;
	QLineEdit* _columns;
	QLineEdit* _addWidth;
	QLineEdit* _ext;
	QLineEdit* _percent;
	ColorButton* _regTxt;
	ColorButton* _regBk;
	ColorButton* _selTxt;
	ColorButton* _selBk;
	ColorButton* _diffTxt;
	ColorButton* _diffBk;
	ColorButton* _bkTxt;
	ColorButton* _bkBk;
	ColorButton* _curLine;
	QComboBox* _fontName;
	QComboBox* _fontSize;
	QCheckBox* _capital;
	QCheckBox* _focusRect;
	QCheckBox* _bold;
	QCheckBox* _italic;
	QCheckBox* _underline;
};

void openPropDlg()
{
	OptionDlg dlg;
	if (dlg.exec() == QDialog::Accepted)
	{
		saveSettings();
		for (HexView* v : g_views)
			if (v)
				v->settingsChanged();
	}
}

void openHelpDlg()
{
	nplx::showAbout(NPLX_PORT_INFO,
		"Menu entries:\n"
		"View in HEX\t\tSwaps between Hex and ANSI view.\n"
		"Compare HEX\t\tCompares two files and marks the difference.\n"
		"Clear Compare Result\tRemoves the marked difference.\n"
		"Insert Columns...\tGives the possibility to add columns filled with a pattern.\n"
		"Pattern Replace...\tReplace a box selection with pattern.\n"
		"Options...\t\tChange here the properties of Hex-Editor.\n\n"
		"At first, I would like to thank Don for his great program and his support to create this plugin. "
		"Also I would like to thank Vitaliy and Richard Mant for their support. (Jens Lorenz)",
		mainWindow());
}

FuncItem* funcs()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		const struct { const char* name; PFUNCPLUGINCMD fn; } items[CmdCount] = {
			{ "View in &HEX", toggleHexEdit },
			{ "&Compare HEX", compareHex },
			{ "Clear Compare &Result", clearCompare },
			{ "", nullptr },
			{ "&Insert Columns...", insertColumnsDlg },
			{ "&Pattern Replace...", replacePatternDlg },
			{ "", nullptr },
			{ "&Options...", openPropDlg },
			{ "&Help...", openHelpDlg },
		};
		for (int i = 0; i < CmdCount; ++i)
		{
			nplx::setItemName(g_funcs[i], items[i].name);
			g_funcs[i]._pFunc = items[i].fn;
		}
		g_funcs[CMD_VIEW]._pShKey = &g_viewKey;
	}
	return g_funcs;
}

void onReady()
{
	loadSettings();
	const NppData& d = host().data();
	for (int i = 0; i < 2; ++i)
	{
		auto* sci = qobject_cast<QAbstractScrollArea*>(static_cast<QWidget*>(i == 0 ? d._scintillaMainHandle : d._scintillaSecondHandle));
		if (sci && !g_views[i])
			g_views[i] = new HexView(i, sci);
	}
	syncViews();
}

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
	case NPPN_READY:
		onReady();
		break;
	case NPPN_BUFFERACTIVATED:
		if (g_views[0])
			syncViews();
		break;
	case NPPN_FILECLOSED:
		for (HexView* v : g_views)
			if (v)
				v->forget(n->nmhdr.idFrom);
		if (g_views[0])
			syncViews();
		break;
	case SCN_MODIFIED:
		if (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
			for (HexView* v : g_views)
				if (v && v->handle() == n->nmhdr.hwndFrom)
					v->textChanged();
		break;
	case NPPN_SHUTDOWN:
		saveSettings();
		for (HexView*& v : g_views)
			v = nullptr; // the views go with their Scintilla widgets
		break;
	default:
		break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM)
{
	return TRUE;
}

} // namespace

NPLX_PLUGIN_ENTRY_POINTS(PLUGIN_NAME, funcs(), CmdCount, onNotify, onMessage)
