// This file is part of the NotePadLX port of NppTextFX2 (GPL-3.0).
// NPLX: the Win32 functions TextFX calls (nplx_win32.h), in Qt and POSIX terms.
//   - SendMessage: NPPM_* to the main window, SCI_* to a Scintilla view (the editors and the edits of the Find/Replace
//     dialog), and the button, combo box and edit messages to the controls of a dialog made by CreateDialogParamA.
//   - Dialogs: a builder registered for the template name makes the Qt widgets and gives them their IDs; the dialog
//     procedure is upstream's.
//   - Files: CreateFile returns a POSIX file descriptor in a small handle.
//   - The INI functions keep the WritePrivateProfileString format (nplx::Settings reads the same files).
//   - GetKeyState/GetAsyncKeyState know Shift, Ctrl and Alt; Caps Lock reads as off (Qt cannot see it).

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDate>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QRadioButton>
#include <QScreen>
#include <QSpinBox>
#include <QTime>
#include <QTimer>
#include <QUrl>

#include <dlfcn.h>
#include <fcntl.h>
#include <glob.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "nplx_win32.h"
#include "nplx_dialogs.h"

HINSTANCE g_nplxModule = nullptr;

namespace
{

QWidget* mainWindow()
{
	return static_cast<QWidget*>(nplx::host().data()._nppHandle);
}

QString fromUtf8(const char* s)
{
	return QString::fromUtf8(s ? s : "");
}

// copies UTF-8 into a char buffer of size bytes; the length, as GetWindowText returns it
int copyOut(const QByteArray& text, char* buf, int size)
{
	if (!buf || size <= 0)
		return 0;
	const int n = std::min(static_cast<int>(text.size()), size - 1);
	std::memcpy(buf, text.constData(), static_cast<size_t>(n));
	buf[n] = '\0';
	return n;
}

// --- dialogs ---

struct Dialog
{
	QPointer<QDialog> widget;
	DLGPROC proc = nullptr;
	std::map<int, void*> items; // control ID -> a QWidget* control or a Scintilla handle
	bool destroyed = false;
};

std::map<void*, Dialog*> g_dialogs;     // by the dialog's handle (its QDialog*)
std::map<void*, Dialog*> g_controlOwner; // the controls that are QWidgets, by handle
std::map<std::string, nplx::DialogBuilder>& builders()
{
	static std::map<std::string, nplx::DialogBuilder> b;
	return b;
}

Dialog* dialogOf(HWND h)
{
	auto it = g_dialogs.find(h);
	return it == g_dialogs.end() ? nullptr : it->second;
}

QWidget* controlOf(HWND h)
{
	return g_controlOwner.count(h) ? static_cast<QWidget*>(h) : nullptr;
}

// a QWidget of this plugin: a dialog or one of its controls
QWidget* widgetOf(HWND h)
{
	if (dialogOf(h))
		return static_cast<QWidget*>(h);
	return controlOf(h);
}

LRESULT controlMessage(QWidget* w, UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto* combo = qobject_cast<QComboBox*>(w);
	auto* button = qobject_cast<QAbstractButton*>(w);
	switch (msg)
	{
		case BM_GETCHECK:
			return (button && button->isChecked()) ? BST_CHECKED : BST_UNCHECKED;
		case BM_SETCHECK:
			if (button)
			{
				const QSignalBlocker block(button);
				button->setChecked(wParam == BST_CHECKED);
			}
			return 0;
		case CB_ADDSTRING:
			if (!combo)
				return -1;
			{
				const QSignalBlocker block(combo);
				combo->addItem(fromUtf8(reinterpret_cast<const char*>(lParam)));
			}
			return combo->count() - 1;
		case CB_RESETCONTENT:
			if (combo)
			{
				const QSignalBlocker block(combo);
				combo->clear();
			}
			return 0;
		case CB_GETCURSEL:
			return combo ? combo->currentIndex() : -1;
		case CB_SETCURSEL:
			if (combo)
			{
				const QSignalBlocker block(combo);
				combo->setCurrentIndex(static_cast<int>(wParam));
			}
			return combo ? combo->currentIndex() : -1;
		case CB_GETLBTEXTLEN:
			return combo ? combo->itemText(static_cast<int>(wParam)).toUtf8().size() : -1;
		case CB_GETLBTEXT:
		{
			if (!combo)
				return -1;
			const QByteArray t = combo->itemText(static_cast<int>(wParam)).toUtf8();
			char* out = reinterpret_cast<char*>(lParam);
			std::memcpy(out, t.constData(), static_cast<size_t>(t.size()));
			out[t.size()] = '\0';
			return t.size();
		}
		case EM_LIMITTEXT:
			if (auto* edit = qobject_cast<QLineEdit*>(w))
				edit->setMaxLength(wParam ? static_cast<int>(wParam) : 32767);
			return 0;
		case WM_SETREDRAW:
			w->setUpdatesEnabled(wParam != 0);
			return 0;
		default:
			return 0;
	}
}

// --- files ---

constexpr uint32_t kFileMagic = 0x4e504c46; // "NPLF"
struct File
{
	uint32_t magic = kFileMagic;
	int fd = -1;
};

File* fileOf(HANDLE h)
{
	if (!h || h == INVALID_HANDLE_VALUE)
		return nullptr;
	auto* f = static_cast<File*>(h);
	return f->magic == kFileMagic ? f : nullptr;
}
std::set<void*> g_files;

// --- INI files ---

struct Ini
{
	std::vector<std::pair<std::string, std::vector<std::pair<std::string, std::string>>>> sections;
};

std::string trim(const std::string& s)
{
	size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r'))
		++a;
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r'))
		--b;
	return s.substr(a, b - a);
}

bool iequal(const std::string& a, const std::string& b)
{
	return a.size() == b.size() && strncasecmp(a.c_str(), b.c_str(), a.size()) == 0;
}

Ini readIni(const char* path)
{
	Ini ini;
	QFile f(fromUtf8(path));
	if (!f.open(QIODevice::ReadOnly))
		return ini;
	const QList<QByteArray> lines = f.readAll().split('\n');
	for (const QByteArray& raw : lines)
	{
		const std::string line = trim(raw.toStdString());
		if (line.empty() || line[0] == ';')
			continue;
		if (line[0] == '[')
		{
			const size_t end = line.find(']');
			ini.sections.push_back({ line.substr(1, end == std::string::npos ? std::string::npos : end - 1), {} });
			continue;
		}
		const size_t eq = line.find('=');
		if (eq == std::string::npos || ini.sections.empty())
			continue;
		ini.sections.back().second.push_back({ trim(line.substr(0, eq)), trim(line.substr(eq + 1)) });
	}
	return ini;
}

bool writeIni(const char* path, const Ini& ini)
{
	QByteArray out;
	for (const auto& [name, keys] : ini.sections)
	{
		out += "[" + QByteArray::fromStdString(name) + "]\n";
		for (const auto& [k, v] : keys)
			out += QByteArray::fromStdString(k) + "=" + QByteArray::fromStdString(v) + "\n";
	}
	const QString p = fromUtf8(path);
	QDir().mkpath(QFileInfo(p).absolutePath());
	QFile f(p);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return false;
	return f.write(out) == out.size();
}

const std::string* iniFind(const Ini& ini, const char* app, const char* key)
{
	for (const auto& [name, keys] : ini.sections)
		if (iequal(name, app))
			for (const auto& [k, v] : keys)
				if (iequal(k, key))
					return &v;
	return nullptr;
}

} // namespace

// --- the dialog builders (nplx_dialogs.h) ---

namespace nplx
{

void registerDialog(const char* templ, DialogBuilder builder)
{
	builders()[templ] = std::move(builder);
}

void setDialogItem(HWND dlg, int id, void* item, bool isControl)
{
	Dialog* d = dialogOf(dlg);
	if (!d)
		return;
	d->items[id] = item;
	if (isControl)
		g_controlOwner[item] = d;
}

LRESULT callDialog(HWND dlg, UINT msg, WPARAM w, LPARAM l)
{
	Dialog* d = dialogOf(dlg);
	return (d && !d->destroyed && d->proc) ? d->proc(dlg, msg, w, l) : 0;
}

} // namespace nplx

HWND CreateDialogParamA(HINSTANCE, const char* templ, HWND owner, DLGPROC proc, LPARAM param)
{
	auto it = builders().find(templ ? templ : "");
	if (it == builders().end() || !proc)
		return nullptr;
	QWidget* parent = owner ? static_cast<QWidget*>(owner) : mainWindow();
	if (!parent || !dialogOf(parent))
		parent = mainWindow();
	auto* d = new Dialog;
	d->proc = proc;
	QDialog* w = it->second(parent, [d](QDialog* dlg) {
		d->widget = dlg;
		g_dialogs[dlg] = d;
	});
	if (!w || !dialogOf(w))
	{
		delete w;
		delete d;
		return nullptr;
	}
	proc(w, WM_INITDIALOG, 0, param);
	return dialogOf(w) ? w : nullptr; // NULL when WM_INITDIALOG destroyed it
}

BOOL DestroyWindow(HWND hwnd)
{
	Dialog* d = dialogOf(hwnd);
	if (!d)
		return FALSE;
	if (d->destroyed)
		return TRUE;
	if (d->proc)
		d->proc(hwnd, WM_DESTROY, 0, 0);
	d->destroyed = true;
	for (auto it = g_controlOwner.begin(); it != g_controlOwner.end();)
		it = (it->second == d) ? g_controlOwner.erase(it) : std::next(it);
	g_dialogs.erase(hwnd);
	if (d->widget)
	{
		d->widget->hide();
		d->widget->deleteLater();
	}
	delete d;
	return TRUE;
}

// --- messages ---

LRESULT SendMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (!hWnd)
		return 0;
	const NppData& data = nplx::host().data();
	if (hWnd == data._nppHandle)
		return nplx::host().npp(msg, wParam, lParam);
	if (QWidget* c = controlOf(hWnd))
		return controlMessage(c, msg, wParam, lParam);
	if (dialogOf(hWnd))
		return nplx::callDialog(hWnd, msg, wParam, lParam);
	return nplx::host().sciOn(hWnd, msg, wParam, lParam);
}

BOOL PostMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (dialogOf(hWnd))
	{
		QPointer<QDialog> w = dialogOf(hWnd)->widget;
		nplx::post([w, hWnd, msg, wParam, lParam] {
			if (w && dialogOf(hWnd))
				nplx::callDialog(hWnd, msg, wParam, lParam);
		});
		return TRUE;
	}
	nplx::post([hWnd, msg, wParam, lParam] { SendMessage(hWnd, msg, wParam, lParam); });
	return TRUE;
}

HWND GetDlgItem(HWND dlg, int id)
{
	Dialog* d = dialogOf(dlg);
	if (!d)
		return nullptr;
	auto it = d->items.find(id);
	return it == d->items.end() ? nullptr : it->second;
}

LRESULT SendDlgItemMessage(HWND dlg, int id, UINT msg, WPARAM w, LPARAM l)
{
	HWND item = GetDlgItem(dlg, id);
	return item ? SendMessage(item, msg, w, l) : 0;
}

BOOL CheckRadioButton(HWND dlg, int first, int last, int check)
{
	for (int id = first; id <= last; ++id)
		SendDlgItemMessage(dlg, id, BM_SETCHECK, id == check ? BST_CHECKED : BST_UNCHECKED, 0);
	return TRUE;
}

UINT IsDlgButtonChecked(HWND dlg, int id)
{
	return static_cast<UINT>(SendDlgItemMessage(dlg, id, BM_GETCHECK, 0, 0));
}

BOOL CheckDlgButton(HWND dlg, int id, UINT check)
{
	SendDlgItemMessage(dlg, id, BM_SETCHECK, check, 0);
	return TRUE;
}

static QWidget* anyWidget(HWND h)
{
	if (QWidget* w = widgetOf(h))
		return w;
	// a Scintilla edit of a dialog
	for (const auto& [dlg, d] : g_dialogs)
		for (const auto& [id, item] : d->items)
			if (item == h)
				return static_cast<QWidget*>(h);
	return nullptr;
}

BOOL EnableWindow(HWND hwnd, BOOL enable)
{
	QWidget* w = anyWidget(hwnd);
	if (!w)
		return FALSE;
	const bool was = w->isEnabled();
	w->setEnabled(enable != FALSE);
	return was ? FALSE : TRUE;
}

BOOL IsWindowEnabled(HWND hwnd)
{
	QWidget* w = anyWidget(hwnd);
	return (w && w->isEnabled()) ? TRUE : FALSE;
}

BOOL ShowWindow(HWND hwnd, int cmd)
{
	QWidget* w = anyWidget(hwnd);
	if (!w)
	{
		// the editors: NotePadLX keeps them shown
		return FALSE;
	}
	const bool was = w->isVisible();
	if (cmd == SW_HIDE)
		w->hide();
	else if (cmd == SW_MAXIMIZE)
		w->showMaximized();
	else
		w->show();
	return was ? TRUE : FALSE;
}

BOOL IsWindowVisible(HWND hwnd)
{
	QWidget* w = anyWidget(hwnd);
	return (w && w->isVisible()) ? TRUE : FALSE;
}

BOOL SetWindowText(HWND hwnd, const char* text)
{
	QWidget* w = widgetOf(hwnd);
	if (!w)
		return FALSE;
	const QString t = fromUtf8(text);
	if (auto* l = qobject_cast<QLabel*>(w))
		l->setText(t);
	else if (auto* e = qobject_cast<QLineEdit*>(w))
		e->setText(t);
	else if (auto* s = qobject_cast<QSpinBox*>(w))
		s->setValue(t.toInt());
	else if (auto* b = qobject_cast<QAbstractButton*>(w))
		b->setText(t);
	else
		w->setWindowTitle(t);
	return TRUE;
}

static QString windowText(QWidget* w)
{
	if (auto* l = qobject_cast<QLabel*>(w))
		return l->text();
	if (auto* e = qobject_cast<QLineEdit*>(w))
		return e->text();
	if (auto* s = qobject_cast<QSpinBox*>(w))
		return QString::number(s->value());
	if (auto* b = qobject_cast<QAbstractButton*>(w))
		return b->text();
	return w->windowTitle();
}

int GetWindowText(HWND hwnd, char* buf, int size)
{
	QWidget* w = widgetOf(hwnd);
	if (!w)
	{
		if (buf && size > 0)
			buf[0] = '\0';
		return 0;
	}
	return copyOut(windowText(w).toUtf8(), buf, size);
}

int GetWindowTextLength(HWND hwnd)
{
	QWidget* w = widgetOf(hwnd);
	return w ? static_cast<int>(windowText(w).toUtf8().size()) : 0;
}

HWND SetFocus(HWND hwnd)
{
	HWND old = GetFocus();
	if (QWidget* w = anyWidget(hwnd))
		w->setFocus(Qt::OtherFocusReason);
	return old;
}

HWND GetFocus()
{
	return QApplication::focusWidget();
}

HWND GetNextDlgTabItem(HWND dlg, HWND ctl, BOOL previous)
{
	QWidget* d = widgetOf(dlg);
	QWidget* w = anyWidget(ctl);
	if (!d || !w)
		return ctl;
	QWidget* next = w;
	do
	{
		next = previous ? next->previousInFocusChain() : next->nextInFocusChain();
	} while (next && next != w && (!next->isEnabled() || !next->isVisible() || !(next->focusPolicy() & Qt::TabFocus) ||
					 !d->isAncestorOf(next)));
	return next;
}

BOOL SetForegroundWindow(HWND hwnd)
{
	QWidget* w = widgetOf(hwnd);
	if (!w && hwnd == nplx::host().data()._nppHandle)
		w = mainWindow();
	if (!w)
		return FALSE;
	w->raise();
	w->activateWindow();
	return TRUE;
}

HWND GetParent(HWND hwnd)
{
	QWidget* w = anyWidget(hwnd);
	return w ? w->parentWidget() : nullptr;
}

BOOL InvalidateRect(HWND hwnd, const RECT*, BOOL)
{
	if (QWidget* w = widgetOf(hwnd))
		w->update();
	return TRUE;
}

BOOL GetWindowRect(HWND hwnd, RECT* rc)
{
	QWidget* w = anyWidget(hwnd);
	if (!w && hwnd == nplx::host().data()._nppHandle)
		w = mainWindow();
	if (!w || !rc)
		return FALSE;
	const QRect r = w->frameGeometry();
	*rc = RECT { r.left(), r.top(), r.right() + 1, r.bottom() + 1 };
	return TRUE;
}

BOOL GetClientRect(HWND hwnd, RECT* rc)
{
	QWidget* w = anyWidget(hwnd);
	if (!w || !rc)
		return FALSE;
	*rc = RECT { 0, 0, w->width(), w->height() };
	return TRUE;
}

BOOL MoveWindow(HWND hwnd, int x, int y, int w, int h, BOOL)
{
	if (QWidget* wd = anyWidget(hwnd))
	{
		wd->setGeometry(x, y, w, h);
		return TRUE;
	}
	return FALSE;
}

BOOL ClientToScreen(HWND hwnd, POINT* pt)
{
	QWidget* w = anyWidget(hwnd);
	if (!w || !pt)
		return FALSE;
	const QPoint p = w->mapToGlobal(QPoint(pt->x, pt->y));
	pt->x = p.x();
	pt->y = p.y();
	return TRUE;
}

BOOL SetRect(RECT* rc, int l, int t, int r, int b)
{
	if (!rc)
		return FALSE;
	*rc = RECT { l, t, r, b };
	return TRUE;
}

int GetSystemMetrics(int index)
{
	const QScreen* s = QGuiApplication::primaryScreen();
	const QRect g = s ? s->geometry() : QRect(0, 0, 1024, 768);
	switch (index)
	{
		case SM_CXSCREEN:
			return g.width();
		case SM_CYSCREEN:
			return g.height();
		default:
			return 16;
	}
}

SHORT GetKeyState(int key)
{
	const Qt::KeyboardModifiers m = QGuiApplication::queryKeyboardModifiers();
	bool down = false;
	switch (key)
	{
		case VK_SHIFT:
		case VK_LSHIFT:
		case VK_RSHIFT:
			down = m & Qt::ShiftModifier;
			break;
		case VK_CONTROL:
			down = m & Qt::ControlModifier;
			break;
		case VK_MENU:
			down = m & Qt::AltModifier;
			break;
		default:
			break;
	}
	return down ? static_cast<SHORT>(0x8000) : 0;
}

SHORT GetAsyncKeyState(int key)
{
	return GetKeyState(key);
}

BOOL InitCommonControlsEx(const INITCOMMONCONTROLSEX*)
{
	return TRUE;
}

BOOL EnumChildWindows(HWND, WNDENUMPROC, LPARAM)
{
	return FALSE;
}

// --- menus: HMENU is the menu bar; items are found by their command ID ---

HMENU GetMenu(HWND)
{
	auto* win = qobject_cast<QMainWindow*>(mainWindow());
	return win ? win->menuBar() : nullptr;
}

static QAction* findAction(QWidget* menu, UINT id)
{
	if (!menu)
		return nullptr;
	for (QAction* a : menu->actions())
	{
		if (a->menu())
		{
			if (QAction* found = findAction(a->menu(), id))
				return found;
		}
		else if (!a->isSeparator() && a->data().isValid() && a->data().toUInt() == id)
			return a;
	}
	return nullptr;
}

DWORD CheckMenuItem(HMENU menu, UINT id, UINT flags)
{
	QAction* a = findAction(static_cast<QWidget*>(menu), id);
	if (!a)
		return static_cast<DWORD>(-1);
	const DWORD was = a->isChecked() ? MF_CHECKED : MF_UNCHECKED;
	a->setCheckable(true);
	a->setChecked((flags & MF_CHECKED) != 0);
	return was;
}

BOOL EnableMenuItem(HMENU menu, UINT id, UINT flags)
{
	QAction* a = findAction(static_cast<QWidget*>(menu), id);
	if (!a)
		return static_cast<BOOL>(-1);
	const bool was = a->isEnabled();
	a->setEnabled(!(flags & (MF_GRAYED | MF_DISABLED)));
	return was ? MF_ENABLED : MF_GRAYED;
}

BOOL DrawMenuBar(HWND)
{
	return TRUE;
}

// --- message boxes ---

int MessageBox(HWND hWnd, const char* text, const char* caption, UINT type)
{
	QWidget* parent = widgetOf(hWnd);
	if (!parent)
		parent = mainWindow();
	QMessageBox box(parent);
	box.setObjectName(QStringLiteral("TextFXMessage"));
	box.setWindowTitle(fromUtf8(caption));
	box.setText(fromUtf8(text));
	switch (type & MB_ICONMASK)
	{
		case MB_ICONERROR:
			box.setIcon(QMessageBox::Critical);
			break;
		case MB_ICONWARNING:
			box.setIcon(QMessageBox::Warning);
			break;
		case MB_ICONQUESTION:
			box.setIcon(QMessageBox::Question);
			break;
		case MB_ICONINFORMATION:
			box.setIcon(QMessageBox::Information);
			break;
		default:
			break;
	}
	switch (type & MB_TYPEMASK)
	{
		case MB_OKCANCEL:
			box.setStandardButtons(QMessageBox::Ok | QMessageBox::Cancel);
			break;
		case MB_YESNO:
			box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
			break;
		case MB_YESNOCANCEL:
			box.setStandardButtons(QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
			break;
		case MB_RETRYCANCEL:
			box.setStandardButtons(QMessageBox::Retry | QMessageBox::Cancel);
			break;
		case MB_ABORTRETRYIGNORE:
			box.setStandardButtons(QMessageBox::Abort | QMessageBox::Retry | QMessageBox::Ignore);
			break;
		default:
			box.setStandardButtons(QMessageBox::Ok);
			break;
	}
	switch (box.exec())
	{
		case QMessageBox::Cancel:
			return IDCANCEL;
		case QMessageBox::Yes:
			return IDYES;
		case QMessageBox::No:
			return IDNO;
		case QMessageBox::Retry:
			return 4; // IDRETRY
		case QMessageBox::Abort:
			return IDABORT;
		case QMessageBox::Ignore:
			return 5; // IDIGNORE
		default:
			return IDOK;
	}
}

int MessageBoxW(HWND hWnd, const wchar_t* text, const wchar_t* caption, UINT type)
{
	return MessageBox(hWnd, nplx::narrow(text ? text : L"").c_str(), nplx::narrow(caption ? caption : L"").c_str(), type);
}

BOOL MessageBeep(UINT)
{
	QApplication::beep();
	return TRUE;
}

// --- INI files ---

UINT GetPrivateProfileInt(const char* app, const char* key, int def, const char* file)
{
	const Ini ini = readIni(file);
	const std::string* v = iniFind(ini, app, key);
	if (!v || v->empty())
		return static_cast<UINT>(def);
	return static_cast<UINT>(std::strtol(v->c_str(), nullptr, 10));
}

DWORD GetPrivateProfileString(const char* app, const char* key, const char* def, char* out, DWORD size, const char* file)
{
	if (!out || !size)
		return 0;
	const Ini ini = readIni(file);
	std::string value;
	if (!app || !key)
	{
		// the section or key names, each \0 terminated, then \0
		for (const auto& [name, keys] : ini.sections)
		{
			if (!app)
				value += name + '\0';
			else if (iequal(name, app))
				for (const auto& kv : keys)
					value += kv.first + '\0';
		}
		const DWORD n = std::min<DWORD>(static_cast<DWORD>(value.size()), size > 1 ? size - 2 : 0);
		std::memcpy(out, value.data(), n);
		out[n] = '\0';
		if (n + 1 < size)
			out[n + 1] = '\0';
		return n;
	}
	const std::string* v = iniFind(ini, app, key);
	value = v ? *v : std::string(def ? def : "");
	if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
		value = value.substr(1, value.size() - 2);
	const DWORD n = std::min<DWORD>(static_cast<DWORD>(value.size()), size - 1);
	std::memcpy(out, value.data(), n);
	out[n] = '\0';
	return n;
}

BOOL WritePrivateProfileString(const char* app, const char* key, const char* value, const char* file)
{
	if (!app || !file)
		return FALSE;
	Ini ini = readIni(file);
	auto sec = ini.sections.begin();
	for (; sec != ini.sections.end(); ++sec)
		if (iequal(sec->first, app))
			break;
	if (!key)
	{
		if (sec != ini.sections.end())
			ini.sections.erase(sec);
		return writeIni(file, ini);
	}
	if (sec == ini.sections.end())
	{
		if (!value)
			return TRUE;
		ini.sections.push_back({ app, {} });
		sec = std::prev(ini.sections.end());
	}
	auto& keys = sec->second;
	auto k = keys.begin();
	for (; k != keys.end(); ++k)
		if (iequal(k->first, key))
			break;
	if (!value)
	{
		if (k != keys.end())
			keys.erase(k);
	}
	else if (k != keys.end())
		k->second = value;
	else
		keys.push_back({ key, value });
	return writeIni(file, ini);
}

// --- the process ---

DWORD GetEnvironmentVariable(const char* name, char* buf, DWORD size)
{
	const char* v = name ? std::getenv(name) : nullptr;
	if (!v)
		return 0;
	const DWORD len = static_cast<DWORD>(std::strlen(v));
	if (!buf || size <= len)
		return len + 1; // the size needed, with the \0
	std::memcpy(buf, v, len + 1);
	return len;
}

DWORD GetModuleFileName(HMODULE, char* buf, DWORD size)
{
	Dl_info info {};
	if (!dladdr(reinterpret_cast<void*>(&GetModuleFileName), &info) || !info.dli_fname)
		return 0;
	return static_cast<DWORD>(copyOut(QByteArray(info.dli_fname), buf, static_cast<int>(size)));
}

DWORD GetTickCount()
{
	timespec ts {};
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<DWORD>(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

void GetLocalTime(SYSTEMTIME* st)
{
	const QDateTime now = QDateTime::currentDateTime();
	st->wYear = static_cast<WORD>(now.date().year());
	st->wMonth = static_cast<WORD>(now.date().month());
	st->wDayOfWeek = static_cast<WORD>(now.date().dayOfWeek() % 7);
	st->wDay = static_cast<WORD>(now.date().day());
	st->wHour = static_cast<WORD>(now.time().hour());
	st->wMinute = static_cast<WORD>(now.time().minute());
	st->wSecond = static_cast<WORD>(now.time().second());
	st->wMilliseconds = static_cast<WORD>(now.time().msec());
}

// the system locale's formats (the format pictures of Windows are not used by TextFX)
int GetDateFormat(DWORD, DWORD flags, const SYSTEMTIME* st, const char*, char* out, int size)
{
	const QDate d(st->wYear, st->wMonth, st->wDay);
	const QString s = QLocale::system().toString(d, (flags & DATE_LONGDATE) ? QLocale::LongFormat : QLocale::ShortFormat);
	return copyOut(s.toUtf8(), out, size) + 1;
}

int GetTimeFormat(DWORD, DWORD flags, const SYSTEMTIME* st, const char*, char* out, int size)
{
	const QTime t(st->wHour, st->wMinute, st->wSecond);
	QString s = QLocale::system().toString(t, QLocale::ShortFormat);
	if (!(flags & TIME_NOSECONDS))
		s = QLocale::system().toString(t, QLocale::LongFormat);
	return copyOut(s.toUtf8(), out, size) + 1;
}

BOOL GetVersionEx(OSVERSIONINFO* vi)
{
	if (vi)
		vi->dwPlatformId = VER_PLATFORM_WIN32_NT;
	return TRUE;
}

DWORD GetLastError()
{
	return static_cast<DWORD>(errno);
}

HINSTANCE ShellExecute(HWND, const char*, const char* file, const char*, const char*, int)
{
	if (!file)
		return nullptr;
	const QString f = fromUtf8(file);
	const QUrl url = f.contains(QStringLiteral("://")) ? QUrl(f) : QUrl::fromLocalFile(f);
	return QDesktopServices::openUrl(url) ? reinterpret_cast<HINSTANCE>(static_cast<intptr_t>(33)) : nullptr;
}

// --- files ---

HANDLE CreateFile(const char* name, DWORD access, DWORD, void*, DWORD disposition, DWORD, HANDLE)
{
	if (!name)
		return INVALID_HANDLE_VALUE;
	int flags = 0;
	if ((access & GENERIC_READ) && (access & GENERIC_WRITE))
		flags = O_RDWR;
	else if (access & GENERIC_WRITE)
		flags = O_WRONLY;
	else
		flags = O_RDONLY;
	switch (disposition)
	{
		case CREATE_NEW:
			flags |= O_CREAT | O_EXCL;
			break;
		case CREATE_ALWAYS:
			flags |= O_CREAT | O_TRUNC;
			break;
		case OPEN_ALWAYS:
			flags |= O_CREAT;
			break;
		case TRUNCATE_EXISTING:
			flags |= O_TRUNC;
			break;
		default:
			break;
	}
	const int fd = ::open(name, flags | O_CLOEXEC, 0644);
	if (fd < 0)
		return INVALID_HANDLE_VALUE;
	auto* f = new File;
	f->fd = fd;
	g_files.insert(f);
	return f;
}

BOOL ReadFile(HANDLE h, void* buf, DWORD len, DWORD* read, void*)
{
	File* f = fileOf(h);
	if (read)
		*read = 0;
	if (!f || !g_files.count(f))
		return FALSE;
	const ssize_t n = ::read(f->fd, buf, len);
	if (n < 0)
		return FALSE;
	if (read)
		*read = static_cast<DWORD>(n);
	return TRUE;
}

BOOL WriteFile(HANDLE h, const void* buf, DWORD len, DWORD* written, void*)
{
	File* f = fileOf(h);
	if (written)
		*written = 0;
	if (!f || !g_files.count(f))
		return FALSE;
	const ssize_t n = ::write(f->fd, buf, len);
	if (n < 0)
		return FALSE;
	if (written)
		*written = static_cast<DWORD>(n);
	return TRUE;
}

BOOL CloseHandle(HANDLE h)
{
	// TextFX also closes its "load once" marker with CloseHandle; only files are closed here
	if (!g_files.count(h))
		return TRUE;
	File* f = static_cast<File*>(h);
	g_files.erase(h);
	::close(f->fd);
	delete f;
	return TRUE;
}

DWORD GetFileSize(HANDLE h, DWORD* high)
{
	File* f = g_files.count(h) ? static_cast<File*>(h) : nullptr;
	struct stat sb {};
	if (!f || fstat(f->fd, &sb) != 0)
		return static_cast<DWORD>(-1);
	if (high)
		*high = static_cast<DWORD>(static_cast<uint64_t>(sb.st_size) >> 32);
	return static_cast<DWORD>(sb.st_size);
}

DWORD SetFilePointer(HANDLE h, LONG dist, LONG* high, DWORD method)
{
	File* f = g_files.count(h) ? static_cast<File*>(h) : nullptr;
	if (!f)
		return INVALID_SET_FILE_POINTER;
	off_t off = dist;
	if (high)
		off = static_cast<off_t>((static_cast<uint64_t>(static_cast<uint32_t>(*high)) << 32) | static_cast<uint32_t>(dist));
	const int whence = method == FILE_END ? SEEK_END : method == FILE_CURRENT ? SEEK_CUR : SEEK_SET;
	const off_t r = ::lseek(f->fd, off, whence);
	if (r < 0)
		return INVALID_SET_FILE_POINTER;
	if (high)
		*high = static_cast<LONG>(static_cast<uint64_t>(r) >> 32);
	return static_cast<DWORD>(r);
}

BOOL SetEndOfFile(HANDLE h)
{
	File* f = g_files.count(h) ? static_cast<File*>(h) : nullptr;
	if (!f)
		return FALSE;
	const off_t pos = ::lseek(f->fd, 0, SEEK_CUR);
	return (pos >= 0 && ::ftruncate(f->fd, pos) == 0) ? TRUE : FALSE;
}

BOOL DeleteFile(const char* name)
{
	return (name && ::unlink(name) == 0) ? TRUE : FALSE;
}

// only tells whether a path exists (isFileExist), with its name and size
HANDLE FindFirstFile(const char* name, WIN32_FIND_DATA* data)
{
	struct stat sb {};
	if (!name || ::stat(name, &sb) != 0)
		return INVALID_HANDLE_VALUE;
	if (data)
	{
		std::memset(data, 0, sizeof(*data));
		data->nFileSizeLow = static_cast<DWORD>(sb.st_size);
		data->nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(sb.st_size) >> 32);
		const QByteArray fn = QFileInfo(fromUtf8(name)).fileName().toUtf8();
		copyOut(fn, data->cFileName, MAX_PATH);
	}
	static char marker;
	return &marker;
}

BOOL FindClose(HANDLE)
{
	return TRUE;
}

// --- memory ---

namespace
{
struct GlobalBlock
{
	size_t size;
	alignas(std::max_align_t) unsigned char data[1];
};
} // namespace

HGLOBAL GlobalAlloc(UINT flags, SIZE_T bytes)
{
	auto* b = static_cast<GlobalBlock*>(std::malloc(offsetof(GlobalBlock, data) + std::max<SIZE_T>(bytes, 1)));
	if (!b)
		return nullptr;
	b->size = bytes;
	if (flags & GMEM_ZEROINIT)
		std::memset(b->data, 0, bytes);
	return b;
}

void* GlobalLock(HGLOBAL h)
{
	return h ? static_cast<GlobalBlock*>(h)->data : nullptr;
}

BOOL GlobalUnlock(HGLOBAL)
{
	return TRUE;
}

SIZE_T GlobalSize(HGLOBAL h)
{
	return h ? static_cast<GlobalBlock*>(h)->size : 0;
}

HGLOBAL GlobalFree(HGLOBAL h)
{
	std::free(h);
	return nullptr;
}

BOOL IsBadReadPtr(const void* p, UINT_PTR n)
{
	return (p || !n) ? FALSE : TRUE;
}

BOOL IsBadWritePtr(void* p, UINT_PTR n)
{
	return (p || !n) ? FALSE : TRUE;
}

// --- characters: "ANSI" is UTF-8, so only ASCII letters have a case byte by byte ---

BOOL IsCharUpperA(char c)
{
	return std::isupper(static_cast<unsigned char>(c)) ? TRUE : FALSE;
}

BOOL IsCharLowerA(char c)
{
	return std::islower(static_cast<unsigned char>(c)) ? TRUE : FALSE;
}

BOOL IsCharAlphaA(char c)
{
	return std::isalpha(static_cast<unsigned char>(c)) ? TRUE : FALSE;
}

BOOL IsCharAlphaNumericA(char c)
{
	return std::isalnum(static_cast<unsigned char>(c)) ? TRUE : FALSE;
}

// UTF-16 code units in wchar_t (UniConversion's UCS-2) <-> UTF-8; CP_ACP is UTF-8 too
int WideCharToMultiByte(UINT, DWORD, const wchar_t* s, int n, char* out, int size, const char*, BOOL* used)
{
	if (used)
		*used = FALSE;
	if (!s)
		return 0;
	const bool withNul = n < 0;
	if (n < 0)
		n = static_cast<int>(std::wcslen(s));
	std::u16string u;
	u.reserve(static_cast<size_t>(n));
	for (int i = 0; i < n; ++i)
		u.push_back(static_cast<char16_t>(s[i]));
	QByteArray b = QString::fromUtf16(u.data(), static_cast<qsizetype>(u.size())).toUtf8();
	if (withNul)
		b.append('\0');
	if (!out || size <= 0)
		return static_cast<int>(b.size());
	if (b.size() > size)
		return 0;
	std::memcpy(out, b.constData(), static_cast<size_t>(b.size()));
	return static_cast<int>(b.size());
}

int MultiByteToWideChar(UINT, DWORD, const char* s, int n, wchar_t* out, int size)
{
	if (!s)
		return 0;
	const bool withNul = n < 0;
	const QString q = QString::fromUtf8(s, n < 0 ? -1 : n);
	const int need = static_cast<int>(q.size()) + (withNul ? 1 : 0);
	if (!out || size <= 0)
		return need;
	if (need > size)
		return 0;
	for (qsizetype i = 0; i < q.size(); ++i)
		out[i] = static_cast<wchar_t>(q.at(i).unicode());
	if (withNul)
		out[q.size()] = L'\0';
	return need;
}
