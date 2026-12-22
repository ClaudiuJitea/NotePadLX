// This file is part of the NotePadLX port of NppTextFX2 (GPL-3.0).
// NPLX: what TextFX did with Win32 menus, the clipboard, its folders and its Find/Replace dialog template, in Qt.
//   - Menus: upstream moves its items out of the Plugins menu by their prefix: a "TextFX" menu goes on the menu bar
//     before "Plugins" and holds the plain items (quotes, escapes, case, zap) and the submenus Edit, Convert,
//     Insert, Tools, Viz Settings and Settings; "TextFX Quick" and "TextFX Viz" go on the menu bar too, or inside
//     "TextFX" when "Move quick menus out of 'Plugins' menu" is off. Items starting with '!' are hidden and "-"
//     items are separators. The QActions are NotePadLX's own (their data() is the command ID), only moved.
//   - Clipboard: UTF-8 text; a rectangular selection is marked with Scintilla's "text/x-rectangular-marker".
//   - Folders: <plugins config>/NppTextFX.ini (the name of upstream's release DLL), temporary files in
//     <plugins config>/NppTextFX, the data files next to the plugin; CSIDL folders are the XDG ones.
//   - Find/Replace: upstream's REPLACEDLG1 template as a Qt dialog run by upstream's dialog procedure. Its Find and
//     Replace edits are Scintilla views (as upstream); Esc, Tab and Enter in them do what upstream's subclassing
//     did. The dialog keeps its Qt layout (no saved size or maximized state); Load and Save answer "This key doesn't
//     work yet!" as upstream's release build does.

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <cstdlib>
#include <cstring>

#include "NplxPluginKit.h"
#include "upstream/nplx/nplx_dialogs.h"
#include "upstream/poppad/popfindr.h"

namespace Scintilla
{
struct NotificationData;
}

using nplx::host;

// --- the kit's Host, and the export upstream's PluginInterface.h has no slot for ---

extern "C" void nplx_textfx_about(void)
{
	nplx::showAbout(NPLX_PORT_INFO, "Performs a variety of common conversions on selected text.\n"
		"TextFX by Chris Severance, adapted to Notepad++ v8+ and further optimizations by Karlheinz Graf.");
}

extern "C" void nplx_kit_setInfo(NppData data)
{
	host().setInfo(data);
}

NPLX_PLUGIN_EXPORT int getAbiVersion()
{
	return NPLX_PLUGIN_ABI_VERSION;
}

namespace
{

QMainWindow* mainWindow()
{
	return qobject_cast<QMainWindow*>(static_cast<QWidget*>(host().data()._nppHandle));
}

// --- menus ---

constexpr const char* kPluginMenuTitle = "TextFX Characters"; // getName()
constexpr const char* kMenuName = "TextFX";

struct MenuMove
{
	int location; // 1: a submenu of "TextFX"; 2: on the menu bar (1 when quick menus are not separated)
	char prefix;
	const char* name;
	QMenu* menu;
};

QAction* actionById(QMenu* menu, int cmdID)
{
	for (QAction* a : menu->actions())
		if (!a->isSeparator() && !a->menu() && a->data().isValid() && a->data().toInt() == cmdID)
			return a;
	return nullptr;
}

bool buildMenus(FuncItem* items, int count, bool separateQuickMenus)
{
	QMainWindow* win = mainWindow();
	if (!win || !win->menuBar())
		return false;
	QMenuBar* bar = win->menuBar();
	QMenu* pluginsMenu = nullptr;
	QMenu* mine = nullptr;
	for (QAction* top : bar->actions())
		if (QMenu* m = top->menu())
			for (QAction* a : m->actions())
				if (a->menu() && a->menu()->title() == QString::fromUtf8(kPluginMenuTitle))
				{
					pluginsMenu = m;
					mine = a->menu();
				}
	if (!mine)
		return false;

	MenuMove moves[] = {
		{ 2, 'Q', "TextFX Quick", nullptr },
		{ 1, 'E', "TextFX Edit", nullptr },
		{ 1, 'C', "TextFX Convert", nullptr },
		{ 1, 'I', "TextFX Insert", nullptr },
		{ 1, 'D', "TextFX HTML Tidy", nullptr },
		{ 1, 'T', "TextFX Tools", nullptr },
		{ 2, 'V', "TextFX Viz", nullptr },
		{ 1, 'W', "TextFX Viz Settings", nullptr },
		{ 1, 'S', "TextFX Settings", nullptr },
	};
	if (!separateQuickMenus)
		for (MenuMove& m : moves)
			if (m.location > 1)
				m.location = 1;

	auto* textfx = new QMenu(QString::fromUtf8(kMenuName), bar);
	textfx->setObjectName(QStringLiteral("TextFXMenu"));
	for (int i = 0; i < count; ++i)
	{
		const char* name = items[i]._itemName;
		QAction* a = actionById(mine, items[i]._cmdID);
		if (!a)
			continue;
		if (name[0] == '!')
		{
			a->setVisible(false);
			continue;
		}
		const bool prefixed = name[0] && name[1] == ':';
		const char* label = prefixed ? name + 2 : name;
		const bool separator = std::strcmp(label, "-") == 0;
		QMenu* target = mine;
		if (prefixed)
		{
			for (MenuMove& m : moves)
				if (m.prefix == name[0])
				{
					if (!m.menu)
					{
						m.menu = new QMenu(QString::fromUtf8(m.name), bar);
						m.menu->setObjectName(QStringLiteral("TextFXMenu_%1").arg(QChar::fromLatin1(m.prefix)));
					}
					target = m.menu;
				}
		}
		if (separator)
		{
			// the item stays (NotePadLX keeps its command), hidden; a separator takes its place
			a->setVisible(false);
			if (target == mine)
				mine->insertSeparator(a);
			else
				target->addSeparator();
			continue;
		}
		a->setText(QString::fromUtf8(label));
		if (label[0] == '+')
		{
			a->setCheckable(true);
			a->setChecked(items[i]._init2Check);
		}
		if (target != mine)
		{
			mine->removeAction(a);
			target->addAction(a);
		}
	}

	// "TextFX" holds the plugin's own menu (the plain items) and the submenus; it and the separate quick menus go on
	// the menu bar before "Plugins"
	pluginsMenu->removeAction(mine->menuAction());
	textfx->addMenu(mine);
	for (MenuMove& m : moves)
		if (m.menu && m.location == 1)
			textfx->addMenu(m.menu);
	QAction* before = pluginsMenu->menuAction();
	bar->insertMenu(before, textfx);
	for (MenuMove& m : moves)
		if (m.menu && m.location == 2)
			bar->insertMenu(before, m.menu);
	return true;
}

// --- the Find/Replace dialog (upstream's REPLACEDLG1 template) ---

class FindReplaceDialog : public QDialog
{
public:
	using QDialog::QDialog;

	void reject() override { nplx::callDialog(this, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0); }

protected:
	void closeEvent(QCloseEvent* e) override
	{
		e->ignore();
		nplx::callDialog(this, WM_CLOSE, 0, 0);
	}
};

// Esc, Tab and Enter in the Scintilla edits, as upstream's ScintillaSubclassProc
class EditKeys : public QObject
{
public:
	EditKeys(QDialog* dlg, int id) : QObject(dlg), _dlg(dlg), _id(id) {}

protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (event->type() != QEvent::KeyPress)
			return QObject::eventFilter(watched, event);
		auto* k = static_cast<QKeyEvent*>(event);
		switch (k->key())
		{
			case Qt::Key_Escape:
				PostMessage(_dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, _id), 0);
				return true;
			case Qt::Key_Tab:
			case Qt::Key_Backtab:
			{
				QWidget* w = static_cast<QWidget*>(watched);
				SetFocus(GetNextDlgTabItem(_dlg, w, (k->key() == Qt::Key_Backtab || (k->modifiers() & Qt::ShiftModifier)) ? TRUE : FALSE));
				return true;
			}
			case Qt::Key_Return:
			case Qt::Key_Enter:
				if (!(k->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier)))
				{
					if (IsWindowEnabled(GetDlgItem(_dlg, IDC_PSHFIND)))
						PostMessage(_dlg, WM_COMMAND, MAKEWPARAM(IDC_PSHFIND, _id), 0);
					return true;
				}
				break;
			default:
				break;
		}
		return QObject::eventFilter(watched, event);
	}

private:
	QDialog* _dlg;
	int _id;
};

// the Scintilla notifications of the edits, as WM_NOTIFY
class EditNotifier : public QObject
{
	Q_OBJECT
public:
	EditNotifier(QDialog* dlg, int id) : QObject(dlg), _dlg(dlg), _id(id) {}
public slots:
	void onNotify(Scintilla::NotificationData* scn)
	{
		nplx::callDialog(_dlg, WM_NOTIFY, static_cast<WPARAM>(_id), reinterpret_cast<LPARAM>(scn));
	}

private:
	QDialog* _dlg;
	int _id;
};

QDialog* buildFindReplace(QWidget* parent, const std::function<void(QDialog*)>& attach)
{
	auto* dlg = new FindReplaceDialog(parent);
	dlg->setObjectName(QStringLiteral("TextFXFindReplace"));
	dlg->setWindowTitle(QStringLiteral("Find/Replace"));
	dlg->setModal(false);
	dlg->setAttribute(Qt::WA_DeleteOnClose, false);
	attach(dlg);

	auto command = [dlg](QWidget* w, int id, WORD code) {
		nplx::callDialog(dlg, WM_COMMAND, MAKEWPARAM(id, code), reinterpret_cast<LPARAM>(w));
	};
	auto control = [dlg](QWidget* w, int id, const char* objectName) {
		w->setObjectName(QString::fromLatin1(objectName));
		nplx::setDialogItem(dlg, id, w, true);
	};
	auto button = [&](const char* text, int id, const char* objectName) {
		auto* b = new QPushButton(QString::fromUtf8(text), dlg);
		b->setAutoDefault(false);
		control(b, id, objectName);
		QObject::connect(b, &QPushButton::clicked, dlg, [=] { command(b, id, BN_CLICKED); });
		return b;
	};
	auto check = [&](const char* text, int id, const char* objectName) {
		auto* c = new QCheckBox(QString::fromUtf8(text), dlg);
		control(c, id, objectName);
		QObject::connect(c, &QCheckBox::clicked, dlg, [=] { command(c, id, BN_CLICKED); });
		return c;
	};
	auto combo = [&](int id, const char* objectName) {
		auto* c = new QComboBox(dlg);
		control(c, id, objectName);
		QObject::connect(c, &QComboBox::activated, dlg, [=] { command(c, id, CBN_SELENDOK); });
		return c;
	};
	auto edit = [&](int id, const char* objectName) -> QWidget* {
		auto* handle = reinterpret_cast<NppHandle>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, reinterpret_cast<LPARAM>(dlg)));
		if (!handle)
			return nullptr;
		auto* w = static_cast<QWidget*>(handle);
		w->setParent(dlg);
		w->setObjectName(QString::fromLatin1(objectName));
		w->setFocusPolicy(Qt::StrongFocus);
		w->setMinimumHeight(48);
		w->show();
		host().sciOn(handle, SCI_SETMARGINWIDTHN, 1, 0);
		host().sciOn(handle, SCI_SETMARGINWIDTHN, 2, 0);
		nplx::setDialogItem(dlg, id, handle, false);
		w->installEventFilter(new EditKeys(dlg, id));
		QObject::connect(w, SIGNAL(notify(Scintilla::NotificationData*)), new EditNotifier(dlg, id),
			SLOT(onNotify(Scintilla::NotificationData*)));
		return w;
	};

	auto* top = new QVBoxLayout(dlg);
	auto* row1 = new QHBoxLayout;
	row1->addWidget(check("&Autograb Find Text", IDC_CHXAUTOGRAB, "autograb"));
	row1->addWidget(combo(IDC_CMBREGEX, "regex"), 1);
	top->addLayout(row1);
	auto* row2 = new QHBoxLayout;
	row2->addWidget(combo(IDC_CMBFINDHISTA, "findHistory"), 1);
	row2->addWidget(combo(IDC_CMBREPLHISTA, "replaceHistory"), 1);
	row2->addWidget(button("&Swap-FR", IDC_PSHSWAP, "swap"));
	top->addLayout(row2);
	if (QWidget* f = edit(IDC_EDTFIND, "find"))
		top->addWidget(f, 1);
	if (QWidget* r = edit(IDC_EDTREPLACE, "replace"))
		top->addWidget(r, 1);

	auto* bottom = new QHBoxLayout;
	auto* left = new QGridLayout;
	QPushButton* find = button("&Find", IDC_PSHFIND, "findButton");
	find->setDefault(true);
	left->addWidget(find, 0, 0);
	left->addWidget(button("Cou&nt", IDC_PSHCOUNT, "count"), 0, 1);
	left->addWidget(button("Repl&&FA&gain", IDC_PSHREPLACEFIND, "replaceFind"), 1, 0);
	auto* times = new QSpinBox(dlg);
	times->setRange(1, 2048576);
	times->setValue(1);
	control(times, IDC_EDTREPLACECT, "replaceCount");
	left->addWidget(times, 1, 1);
	left->addWidget(button("&Replace Rest", IDC_PSHREPLACEREST, "replaceRest"), 2, 0);
	auto* columns = new QLineEdit(QStringLiteral("#-# column"), dlg);
	control(columns, IDC_EDTCOLUMNS, "columns");
	QObject::connect(columns, &QLineEdit::textChanged, dlg, [=] { command(columns, IDC_EDTCOLUMNS, EN_CHANGE); });
	left->addWidget(columns, 2, 1);
	left->addWidget(button("Restore P&os", IDC_PSHRESTOREPOS, "restorePos"), 3, 0);
	left->addWidget(button("Cancel", IDCANCEL, "cancel"), 3, 1);
	auto* loadSave = new QVBoxLayout;
	loadSave->addWidget(button("Load", IDC_PSHLOAD, "load"));
	loadSave->addWidget(button("Save", IDC_PSHSAVE, "save"));
	left->addLayout(loadSave, 4, 0);
	auto* direction = new QGroupBox(QStringLiteral("Direction"), dlg);
	auto* dirLayout = new QVBoxLayout(direction);
	auto radio = [&](const char* text, int id, const char* objectName) {
		auto* r = new QRadioButton(QString::fromUtf8(text), direction);
		r->setAutoExclusive(false); // CheckRadioButton sets both
		control(r, id, objectName);
		QObject::connect(r, &QRadioButton::clicked, dlg, [=] {
			CheckRadioButton(dlg, IDC_RADUP, IDC_RADDOWN, id);
			command(r, id, BN_CLICKED);
		});
		dirLayout->addWidget(r);
	};
	radio("&Up", IDC_RADUP, "up");
	radio("&Down", IDC_RADDOWN, "down");
	left->addWidget(direction, 4, 1);
	bottom->addLayout(left);

	auto* right = new QVBoxLayout;
	right->setSpacing(0);
	right->addWidget(check("Match &case", IDC_CHXMATCHCASE, "matchCase"));
	right->addWidget(check("Whole &word", IDC_CHXWHOLEWORD, "wholeWord"));
	right->addWidget(check("S&tart word", IDC_CHXSTARTWORD, "startWord"));
	right->addWidget(check("Regular E&xpr", IDC_CHXREGEX, "regexCheck"));
	right->addWidget(check("&Incremental", IDC_CHXINCREMENTAL, "incremental"));
	right->addWidget(check("S&election (NR)", IDC_CHXSELECTED, "selection"));
	right->addWidget(check("Wra&p", IDC_CHXWRAP, "wrap"));
	right->addWidget(check("Recurse Rep&l", IDC_CHXRECURSIVE, "recursive"));
	right->addWidget(check("&1 per line", IDC_CHXLINE1ST, "firstOnLine"));
	right->addWidget(check("&Visible Text only", IDC_CHXVISIBLE, "visibleOnly"));
	right->addWidget(check("Repl &match case", IDC_CHXREPLCASE, "replaceCase"));
	right->addStretch(1);
	bottom->addLayout(right);
	top->addLayout(bottom);

	auto* status = new QLabel(dlg);
	status->setFrameShape(QFrame::Panel);
	status->setFrameShadow(QFrame::Sunken);
	status->setTextFormat(Qt::PlainText);
	control(status, stc1, "status");
	top->addWidget(status);

	dlg->resize(380, 560);
	return dlg;
}

struct Registrar
{
	Registrar() { nplx::registerDialog("REPLACEDLG1", buildFindReplace); }
} g_registrar;

} // namespace

extern "C" void nplx_buildmenu(FuncItem* items, int count, BOOL separateQuickMenus)
{
	// the menus may not exist yet when the first notification comes: try again for a few seconds
	auto attempts = std::make_shared<int>(0);
	auto tryBuild = std::make_shared<std::function<void()>>();
	*tryBuild = [=] {
		if (buildMenus(items, count, separateQuickMenus != FALSE) || ++*attempts > 50)
		{
			*tryBuild = nullptr; // breaks the cycle
			return;
		}
		auto again = *tryBuild;
		QTimer::singleShot(100, qApp, again);
	};
	nplx::post(*tryBuild);
}

// --- clipboard ---

extern "C" char* nplx_clip_get(size_t* len, int* rect)
{
	*len = 0;
	*rect = 0;
	const QMimeData* mime = QApplication::clipboard()->mimeData();
	if (!mime)
		return nullptr;
	*rect = mime->hasFormat(QStringLiteral("text/x-rectangular-marker")) ? 1 : 0;
	QByteArray bytes;
	if (mime->hasFormat(QStringLiteral("text/plain;charset=utf-8")))
		bytes = mime->data(QStringLiteral("text/plain;charset=utf-8"));
	else if (mime->hasText())
		bytes = mime->text().toUtf8();
	else
		return nullptr;
	auto* out = static_cast<char*>(std::malloc(static_cast<size_t>(bytes.size()) + 1));
	if (!out)
		return nullptr;
	std::memcpy(out, bytes.constData(), static_cast<size_t>(bytes.size()));
	out[bytes.size()] = '\0';
	*len = static_cast<size_t>(bytes.size());
	return out;
}

extern "C" BOOL nplx_clip_set(const char* data, size_t len, int rect)
{
	auto* mime = new QMimeData;
	const QByteArray bytes(data, static_cast<qsizetype>(len));
	mime->setText(QString::fromUtf8(bytes));
	mime->setData(QStringLiteral("text/plain;charset=utf-8"), bytes); // with any NULs
	if (rect)
		mime->setData(QStringLiteral("text/x-rectangular-marker"), QByteArray());
	QApplication::clipboard()->setMimeData(mime);
	return TRUE;
}

// --- folders ---

namespace
{
QString pluginDir()
{
	Dl_info info {};
	if (dladdr(reinterpret_cast<void*>(&nplx_clip_set), &info) && info.dli_fname)
		return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
	return {};
}
} // namespace

extern "C" unsigned nplx_folder(int nFolder, char* szPath, unsigned uPathSz)
{
	const QString config = QString::fromStdString(host().pluginsConfigDir());
	QString path;
	switch (nFolder)
	{
		case 0xFA: // CSIDLX_TEXTFXINIFILE
			if (!config.isEmpty())
				path = config + QStringLiteral("/NppTextFX.ini");
			break;
		case 0xFB: // CSIDLX_TEXTFXTEMP
			if (!config.isEmpty())
			{
				path = config + QStringLiteral("/NppTextFX");
				QDir().mkpath(path);
			}
			break;
		case 0xFE: // CSIDLX_TEXTFXDATA
			path = pluginDir();
			break;
		case 0x05: // CSIDL_PERSONAL
			path = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
			break;
		case 0x10: // CSIDL_DESKTOPDIRECTORY
		case 0x19: // CSIDL_COMMON_DESKTOPDIRECTORY
			path = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
			break;
		case 0x1a: // CSIDL_APPDATA
			path = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
			break;
		case 0x23: // CSIDL_COMMON_APPDATA
			path = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
			break;
		case 0x20: // CSIDL_INTERNET_CACHE
		case 0x21: // CSIDL_COOKIES
			path = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
			break;
		case 0x06: // CSIDL_FAVORITES
		case 0x1f: // CSIDL_COMMON_FAVORITES
		case 0x15: // CSIDL_TEMPLATES
			path = QDir::homePath();
			break;
		default:
			break;
	}
	const QByteArray b = path.toUtf8();
	if (b.isEmpty() || static_cast<unsigned>(b.size()) >= uPathSz)
		return 0;
	std::memcpy(szPath, b.constData(), static_cast<size_t>(b.size()) + 1);
	return static_cast<unsigned>(b.size());
}

#include "NplxTextFX.moc"
