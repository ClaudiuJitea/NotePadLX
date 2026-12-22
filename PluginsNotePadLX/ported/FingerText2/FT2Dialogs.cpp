// FingerText2 for NotePadLX (Linux): the dialogs and the Linux side of the Win32 calls (FT2Dialogs.h).
// MIT (upstream FingerText2, Jimmy Pautz).
//
// NPLX: the SnippetDock keeps upstream's two layouts (normal and snippet-editor mode) and its controls; the
//       absolute SetWindowPos placement becomes Qt layouts.
// NPLX: the insertion dialog is a dialog window that closes when it loses focus, as upstream's
//       WM_ACTIVATE does; Tab in its edit box inserts (upstream: WM_KEYUP VK_TAB of the subclassed edit).
// NPLX: the Tab shortcut (Trigger Snippet) fires in the two editors only (TabGuard: elsewhere the focus widget claims
//       Tab); a Tab FingerText2 does not use is sent on to the editor as a key press, not SCI_TAB, so the other
//       plugins that act on Tab still see it.

#include "FT2Dialogs.h"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDate>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QTime>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include "PluginDefinition.h"

extern DockingDlg snippetDock;
extern InsertionDlg insertionDlg;

namespace
{
QWidget* mainWindow()
{
	return static_cast<QWidget*>(nplx::host().data()._nppHandle);
}

QString qs(const wchar_t* s)
{
	return QString::fromStdWString(s ? s : L"");
}

TCHAR* newWide(const QString& s)
{
	const std::wstring w = s.toStdWString();
	auto* buffer = new TCHAR[w.size() + 1];
	std::wcscpy(buffer, w.c_str());
	return buffer;
}

QFont fixedFont()
{
	QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont); // upstream: Consolas
	return f;
}

// ---- SnippetDock (upstream IDD_SNIPPET_DOCK)
bool normalMode = true;
int insertMode = 1;
int selectMode = 1;

class SnippetDockWidget : public QWidget
{
public:
	SnippetDockWidget()
	{
		setObjectName(QStringLiteral("FingerText2SnippetDock"));
		setWindowTitle(QStringLiteral("FingerText2"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		layout->setSpacing(2);
		auto button = [this](const char* name, const char* text) {
			auto* b = new QPushButton(QString::fromLatin1(text), this);
			b->setObjectName(QString::fromLatin1(name));
			return b;
		};
		auto label = [this](const char* name, const char* text) {
			auto* l = new QLabel(QString::fromLatin1(text), this);
			l->setObjectName(QString::fromLatin1(name));
			return l;
		};
		closeEditorButton = button("closeEditor", "Close Editor");
		openEditorButton = button("openEditor", "Switch To Snippet Editor");
		createSelectionButton = button("createSelection", "Create Snippet From Selection");
		layout->addWidget(closeEditorButton);
		layout->addWidget(openEditorButton);
		layout->addWidget(createSelectionButton);

		managementLabel = label("managementLabel", "Snippet Management");
		layout->addWidget(managementLabel);
		auto* grid = new QGridLayout;
		newButton = button("newSnippet", "New Snippet");
		editButton = button("editSelected", "Edit Selected");
		saveButton = button("saveSnippet", "Save Current Snippet");
		deleteButton = button("deleteSelected", "Delete Selected");
		deleteAllButton = button("deleteAll", "Delete All");
		importFileButton = button("importFile", "Import ftd File");
		importUrlButton = button("importUrl", "Import from URL");
		exportButton = button("exportList", "Export Current List");
		exportAllButton = button("exportAll", "Export All");
		grid->addWidget(newButton, 0, 0);
		grid->addWidget(editButton, 1, 0);
		grid->addWidget(saveButton, 1, 1);
		grid->addWidget(deleteButton, 2, 0);
		grid->addWidget(deleteAllButton, 2, 1);
		grid->addWidget(importFileButton, 3, 0);
		grid->addWidget(importUrlButton, 3, 1);
		grid->addWidget(exportButton, 4, 0);
		grid->addWidget(exportAllButton, 4, 1);
		layout->addLayout(grid);
		hotspotLabel = label("hotspotLabel", "Hotspots and Special Symbols");
		layout->addWidget(hotspotLabel);
		auto* hotspotRow = new QHBoxLayout;
		hotspotButton = button("insertHotspot", "Insert");
		hotspotCombo = new QComboBox(this);
		hotspotCombo->setObjectName(QStringLiteral("hotspotCombo"));
		for (const char* item : { "Final Caret Position $[0[]0]", "Regular Hotspot $[![]!]", "Keyword (key)", "Chain Snippet (cha)",
			"Command (run)", "Option (opt)", "List (lis)", "Evaluation (eva)", "End of Snippet [>END<]" })
			hotspotCombo->addItem(QString::fromLatin1(item));
		hotspotRow->addWidget(hotspotButton);
		hotspotRow->addWidget(hotspotCombo, 1);
		layout->addLayout(hotspotRow);

		layout->addWidget(label("previewLabel", "Preview"));
		previewEdit = new QLineEdit(this);
		previewEdit->setObjectName(QStringLiteral("previewEdit"));
		previewEdit->setReadOnly(true);
		previewEdit->setFocusPolicy(Qt::NoFocus);
		previewEdit->setFont(fixedFont());
		layout->addWidget(previewEdit);
		snipShow = new QPlainTextEdit(this);
		snipShow->setObjectName(QStringLiteral("snippetShow"));
		snipShow->setReadOnly(true);
		snipShow->setFocusPolicy(Qt::NoFocus);
		snipShow->setLineWrapMode(QPlainTextEdit::NoWrap);
		snipShow->setFont(fixedFont());
		snipShow->setFixedHeight(snipShow->fontMetrics().lineSpacing() * 8 + 8);
		layout->addWidget(snipShow);

		auto* filterRow = new QHBoxLayout;
		filterLabel = label("filterLabel", "Filter");
		filterEdit = new QLineEdit(this);
		filterEdit->setObjectName(QStringLiteral("filter"));
		filterRow->addWidget(filterLabel);
		filterRow->addWidget(filterEdit, 1);
		layout->addLayout(filterRow);

		auto* listRow = new QHBoxLayout;
		listRow->addWidget(label("listLabel", "Snippet List"));
		countLabel = label("snippetCount", "");
		listRow->addWidget(countLabel);
		doubleClickLabel = label("doubleClickLabel", "(DoubleClick to Edit)");
		listRow->addWidget(doubleClickLabel);
		listRow->addStretch(1);
		insertRadio = new QRadioButton(QStringLiteral("Insert"), this);
		insertRadio->setObjectName(QStringLiteral("radioInsert"));
		editRadio = new QRadioButton(QStringLiteral("Edit"), this);
		editRadio->setObjectName(QStringLiteral("radioEdit"));
		listRow->addWidget(insertRadio);
		listRow->addWidget(editRadio);
		layout->addLayout(listRow);

		list = new QListWidget(this);
		list->setObjectName(QStringLiteral("snippetList"));
		list->setFont(fixedFont());
		layout->addWidget(list, 1);

		connect(list, &QListWidget::currentRowChanged, this, [this](int row) {
			if (row >= 0)
				selected();
		});
		connect(list, &QListWidget::itemDoubleClicked, this, [] { activate(); });
		connect(filterEdit, &QLineEdit::textEdited, this, [this] { filterChanged(); });
		connect(insertRadio, &QRadioButton::clicked, this, [] { snippetDock.switchInsertMode(1); });
		connect(editRadio, &QRadioButton::clicked, this, [] { snippetDock.switchInsertMode(0); });
		connect(editButton, &QPushButton::clicked, this, [] { editSnippet(); });
		connect(saveButton, &QPushButton::clicked, this, [] { triggerSave(); });
		connect(closeEditorButton, &QPushButton::clicked, this, [] { closeEditor(); });
		connect(openEditorButton, &QPushButton::clicked, this, [] {
			if (selectMode)
				editSnippet();
			else
				selectionToSnippet(true);
		});
		connect(newButton, &QPushButton::clicked, this, [] { selectionToSnippet(true); });
		connect(createSelectionButton, &QPushButton::clicked, this, [] { selectionToSnippet(); });
		connect(deleteButton, &QPushButton::clicked, this, [] { deleteSnippet(); });
		connect(importFileButton, &QPushButton::clicked, this, [] { deferImportSnippets(); });
		connect(exportButton, &QPushButton::clicked, this, [] { exportSnippets(false); });
		connect(exportAllButton, &QPushButton::clicked, this, [] { exportSnippets(true); });
		connect(hotspotButton, &QPushButton::clicked, this, [] { snippetDock.insertHotspot(); });
		// upstream: IDC_IMPORTURL and IDC_DELETEALL do nothing (and are hidden)
	}

	static void activate()
	{
		// upstream LBN_DBLCLK and IDOK
		if (normalMode && insertMode)
			insertSnippet();
		else
			editSnippet();
	}

	void selected()
	{
		// upstream LBN_SETFOCUS / LBN_SELCHANGE
		showPreview();
		openEditorButton->setText(QStringLiteral("Open selected snippet in Editor"));
		selectMode = 1;
		editButton->setEnabled(true);
		deleteButton->setEnabled(true);
	}

	void filterChanged()
	{
		// upstream EN_CHANGE of IDC_FILTER: a leading space anchors the start, a trailing one the end
		const std::string text = filterEdit->text().toStdString();
		if (text.empty())
		{
			updateDockItems(true, false, "%", true, false);
			return;
		}
		std::string buffer = text;
		const bool leadingSpace = buffer.front() == ' ';
		const bool trailingSpace = buffer.back() == ' ';
		std::string key;
		if (leadingSpace)
		{
			if (trailingSpace)
				key = buffer.substr(1, buffer.size() >= 2 ? buffer.size() - 2 : 0);
			else
				key = buffer.substr(1) + "%";
		}
		else
		{
			key = "%";
			if (trailingSpace)
				key += buffer.substr(0, buffer.size() - 1);
			else
				key += buffer + "%";
		}
		updateDockItems(true, false, key.c_str(), true, false, true);
	}

	void keyPressEvent(QKeyEvent* e) override
	{
		if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && list->hasFocus())
		{
			activate(); // upstream IDOK
			return;
		}
		QWidget::keyPressEvent(e);
	}

	QPushButton* closeEditorButton;
	QPushButton* openEditorButton;
	QPushButton* createSelectionButton;
	QLabel* managementLabel;
	QPushButton* newButton;
	QPushButton* editButton;
	QPushButton* saveButton;
	QPushButton* deleteButton;
	QPushButton* deleteAllButton;
	QPushButton* importFileButton;
	QPushButton* importUrlButton;
	QPushButton* exportButton;
	QPushButton* exportAllButton;
	QLabel* hotspotLabel;
	QPushButton* hotspotButton;
	QComboBox* hotspotCombo;
	QLineEdit* previewEdit;
	QPlainTextEdit* snipShow;
	QLabel* filterLabel;
	QLineEdit* filterEdit;
	QLabel* countLabel;
	QLabel* doubleClickLabel;
	QRadioButton* insertRadio;
	QRadioButton* editRadio;
	QListWidget* list;
};

QPointer<SnippetDockWidget> dock;

// ---- insertion dialog (upstream IDD_INSERTION_DLG)
class InsertionWidget : public QDialog
{
public:
	// a dialog window, not Qt::Tool: Qt applies the main window's shortcuts (Tab: Trigger Snippet) in its tool windows
	InsertionWidget() : QDialog(mainWindow(), Qt::Dialog)
	{
		setObjectName(QStringLiteral("FingerText2Insertion"));
		setWindowTitle(QStringLiteral("FingerText2 Snippet Insertion"));
		auto* layout = new QVBoxLayout(this);
		edit = new QLineEdit(this);
		edit->setObjectName(QStringLiteral("insertionEdit"));
		edit->setFont(fixedFont());
		layout->addWidget(edit);
		auto* hintRow = new QHBoxLayout;
		hintRow->setSpacing(0);
		hint = new QLabel(this);
		hint->setObjectName(QStringLiteral("insertionHint"));
		hintHighlight = new QLabel(this);
		hintHighlight->setObjectName(QStringLiteral("insertionHintHighlight"));
		hintPost = new QLabel(this);
		hintPost->setObjectName(QStringLiteral("insertionHintPost"));
		QFont f = fixedFont();
		for (QLabel* l : { hint, hintPost })
		{
			l->setFont(f);
			QPalette p = l->palette();
			p.setColor(QPalette::WindowText, QColor(128, 128, 128)); // upstream WM_CTLCOLORSTATIC
			l->setPalette(p);
		}
		QFont bold = f;
		bold.setBold(true); // upstream FW_BLACK Consolas
		hintHighlight->setFont(bold);
		hintRow->addWidget(hint);
		hintRow->addWidget(hintHighlight);
		hintRow->addWidget(hintPost);
		hintRow->addStretch(1);
		layout->addLayout(hintRow);
		moreButton = new QPushButton(QStringLiteral("more"), this);
		moreButton->setObjectName(QStringLiteral("moreButton"));
		moreButton->setFocusPolicy(Qt::NoFocus);
		moreButton->setAutoDefault(false);
		layout->addWidget(moreButton, 0, Qt::AlignLeft);
		more = new QWidget(this);
		auto* grid = new QGridLayout(more);
		grid->setContentsMargins(0, 0, 0, 0);
		list = new QListWidget(more);
		list->setObjectName(QStringLiteral("insertionList"));
		list->setFont(f);
		list->setSortingEnabled(true); // upstream LBS_SORT
		preview = new QPlainTextEdit(more);
		preview->setObjectName(QStringLiteral("insertionPreview"));
		preview->setReadOnly(true);
		preview->setFocusPolicy(Qt::NoFocus);
		preview->setLineWrapMode(QPlainTextEdit::NoWrap);
		preview->setFont(f);
		description = new QLineEdit(more);
		description->setObjectName(QStringLiteral("insertionDescription"));
		description->setReadOnly(true);
		description->setFocusPolicy(Qt::NoFocus);
		grid->addWidget(list, 0, 0, 2, 1);
		grid->addWidget(preview, 0, 1);
		grid->addWidget(description, 1, 1);
		grid->setColumnStretch(1, 2);
		grid->setColumnStretch(0, 1);
		layout->addWidget(more, 1);
		resize(640, 420);

		edit->installEventFilter(this);
		list->installEventFilter(this);
		connect(list, &QListWidget::currentRowChanged, this, [](int row) {
			if (row >= 0)
				showPreview(false, true); // upstream LBN_SELCHANGE
		});
		connect(moreButton, &QPushButton::clicked, this, [] { insertionDlg.changeExpand(); });
		connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
			// upstream WM_ACTIVATE (deactivated): clear and hide
			if (isVisible() && now && now->window() != this)
				dismiss();
		});
	}

	void dismiss()
	{
		insertionDlg.clearList();
		insertionDlg.clearText();
		hide();
	}

	void activated()
	{
		// upstream WM_ACTIVATE (activated)
		hintHighlight->clear();
		hintPost->clear();
		hint->setText(QStringLiteral("Type the TriggerText of the snippet and press TAB to insert."));
		updateDockItems(true, false, "%", false, true);
	}

	bool eventFilter(QObject* obj, QEvent* e) override
	{
		if (e->type() == QEvent::ShortcutOverride && (obj == edit || obj == list)
			&& static_cast<QKeyEvent*>(e)->key() == Qt::Key_Tab)
		{
			e->accept(); // Tab is the edit box's and the list's, not the Trigger Snippet shortcut's
			return true;
		}
		if (e->type() == QEvent::KeyPress)
		{
			auto* k = static_cast<QKeyEvent*>(e);
			if (obj == edit && k->key() == Qt::Key_Tab)
			{
				triggerDiagInsertion();
				return true;
			}
			if (obj == list && k->key() == Qt::Key_Tab)
			{
				insertionDlg.setTextTarget(true);
				return true;
			}
		}
		else if (e->type() == QEvent::KeyRelease)
		{
			auto* k = static_cast<QKeyEvent*>(e);
			if (obj == edit)
			{
				if (k->key() == Qt::Key_Down)
					insertionDlg.setListTarget();
				else if (k->key() != Qt::Key_Tab)
					insertionDlg.updateInsertionHint();
			}
			else if (obj == list && k->key() == Qt::Key_Up)
				insertionDlg.setTextTarget(false);
		}
		return QDialog::eventFilter(obj, e);
	}

	void accept() override
	{
		// upstream IDOK
		insertionDlg.insertSnippet();
		dismiss();
	}

	void reject() override
	{
		dismiss();
	}

	QLineEdit* edit;
	QLabel* hint;
	QLabel* hintHighlight;
	QLabel* hintPost;
	QPushButton* moreButton;
	QWidget* more;
	QListWidget* list;
	QPlainTextEdit* preview;
	QLineEdit* description;
	bool expanded = true;
};

QPointer<InsertionWidget> insertion;

InsertionWidget* insertionWidget()
{
	if (!insertion)
		insertion = new InsertionWidget;
	return insertion;
}

QString pluginDir()
{
	Dl_info info{};
	if (dladdr(reinterpret_cast<void*>(&pluginDir), &info) && info.dli_fname)
		return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
	return {};
}

QListWidget* dockList()
{
	return dock ? dock->list : nullptr;
}

int findExact(QListWidget* l, const QString& key)
{
	// LB_FINDSTRINGEXACT: case-insensitive
	if (!l)
		return -1;
	for (int i = 0; i < l->count(); ++i)
		if (l->item(i)->text().compare(key, Qt::CaseInsensitive) == 0)
			return i;
	return -1;
}

Qt::Key qtKey(int vk, Qt::KeyboardModifier& modifier)
{
	modifier = Qt::NoModifier;
	if (vk >= '0' && vk <= '9')
		return static_cast<Qt::Key>(Qt::Key_0 + (vk - '0'));
	if (vk >= 'A' && vk <= 'Z')
		return static_cast<Qt::Key>(Qt::Key_A + (vk - 'A'));
	if (vk >= 0x70 && vk <= 0x87)
		return static_cast<Qt::Key>(Qt::Key_F1 + (vk - 0x70));
	if (vk >= 0x60 && vk <= 0x69)
		return static_cast<Qt::Key>(Qt::Key_0 + (vk - 0x60));
	switch (vk)
	{
		case 0x08: return Qt::Key_Backspace;
		case 0x09: return Qt::Key_Tab;
		case 0x0C: return Qt::Key_Clear;
		case 0x0D: return Qt::Key_Return;
		case 0x10: case 0xA0: case 0xA1: modifier = Qt::ShiftModifier; return Qt::Key_Shift;
		case 0x11: case 0xA2: case 0xA3: modifier = Qt::ControlModifier; return Qt::Key_Control;
		case 0x12: case 0xA4: case 0xA5: modifier = Qt::AltModifier; return Qt::Key_Alt;
		case 0x13: return Qt::Key_Pause;
		case 0x14: return Qt::Key_CapsLock;
		case 0x1B: return Qt::Key_Escape;
		case 0x20: return Qt::Key_Space;
		case 0x21: return Qt::Key_PageUp;
		case 0x22: return Qt::Key_PageDown;
		case 0x23: return Qt::Key_End;
		case 0x24: return Qt::Key_Home;
		case 0x25: return Qt::Key_Left;
		case 0x26: return Qt::Key_Up;
		case 0x27: return Qt::Key_Right;
		case 0x28: return Qt::Key_Down;
		case 0x29: return Qt::Key_Select;
		case 0x2B: return Qt::Key_Execute;
		case 0x2C: return Qt::Key_Print;
		case 0x2D: return Qt::Key_Insert;
		case 0x2E: return Qt::Key_Delete;
		case 0x2F: return Qt::Key_Help;
		case 0x5B: case 0x5C: modifier = Qt::MetaModifier; return Qt::Key_Meta;
		case 0x5D: return Qt::Key_Menu;
		case 0x6A: return Qt::Key_Asterisk;
		case 0x6B: return Qt::Key_Plus;
		case 0x6C: return Qt::Key_Comma;
		case 0x6D: return Qt::Key_Minus;
		case 0x6E: return Qt::Key_Period;
		case 0x6F: return Qt::Key_Slash;
		case 0x90: return Qt::Key_NumLock;
		case 0x91: return Qt::Key_ScrollLock;
		default: return Qt::Key_unknown;
	}
}

bool passingTab = false; // ft2ResendTab: the Tab goes on to the editor (and the other plugins' filters)

bool isEditor(const QObject* obj)
{
	return obj && (obj == nppData._scintillaMainHandle || obj == nppData._scintillaSecondHandle);
}

// the Tab shortcut (Trigger Snippet) is FingerText2's in the editors only: elsewhere (line edits, docks, dialogs) and
// while a Tab is passed on, the focus widget claims Tab before the shortcut map sees it
class TabGuard : public QObject
{
public:
	bool eventFilter(QObject* obj, QEvent* e) override
	{
		if (e->type() == QEvent::ShortcutOverride && obj->isWidgetType())
		{
			auto* k = static_cast<QKeyEvent*>(e);
			if (k->key() == Qt::Key_Tab && (passingTab || !isEditor(obj)))
				e->accept();
		}
		return false;
	}
};

class TabHook : public QObject
{
public:
	bool eventFilter(QObject* obj, QEvent* e) override
	{
		if (passingTab || e->type() != QEvent::KeyPress || !isEditor(obj))
			return false;
		auto* k = static_cast<QKeyEvent*>(e);
		if (k->key() != Qt::Key_Tab || (k->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier)))
			return false;
		tabActivate();
		return true;
	}
};

TabHook* tabHook = nullptr;
} // namespace

// ---- DockingDlg
void DockingDlg::create(tTbData* data)
{
	dock = new SnippetDockWidget;
	data->hClient = dock;
	data->pszName = "FingerText2";
}

bool DockingDlg::isCreated() const
{
	return !dock.isNull();
}

bool DockingDlg::isVisible() const
{
	return dock && dock->isVisible();
}

void DockingDlg::display(bool toShow)
{
	if (!dock)
		return;
	nplx::host().npp(toShow ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(dock.data()));
	if (toShow)
		dock->list->setFocus();
}

void DockingDlg::addDockItem(const wchar_t* dockItem)
{
	if (dock)
		dock->list->insertItem(0, qs(dockItem)); // LB_INSERTSTRING at 0
}

void DockingDlg::clearDock()
{
	if (!dock)
		return;
	dock->list->clear();
	dock->openEditorButton->setText(QStringLiteral("Open Snippet Editor"));
	selectMode = 0;
	dock->editButton->setEnabled(false);
	dock->deleteButton->setEnabled(false);
}

void DockingDlg::setDlgText(int dlg, const TCHAR* showText)
{
	if (!dock)
		return;
	const QString text = qs(showText).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	if (dlg == IDC_PREVIEW_EDIT)
		dock->previewEdit->setText(text);
	else if (dlg == ID_SNIPSHOW_EDIT)
		dock->snipShow->setPlainText(text);
}

void DockingDlg::toggleSave(bool buttonOn)
{
	if (dock)
		dock->saveButton->setEnabled(buttonOn);
}

int DockingDlg::getSelection()
{
	return dock ? dock->list->currentRow() : -1;
}

void DockingDlg::getSelectText(TCHAR*& buffer, int index)
{
	QListWidget* l = dockList();
	if (l && index == -1)
		index = l->currentRow();
	if (!l || index == -1 || l->count() == 0) // LB_ERR
	{
		buffer = newWide(QString());
		return;
	}
	if (index < 0)
		index = 0;
	buffer = newWide(index < l->count() ? l->item(index)->text() : QString());
}

void DockingDlg::switchInsertMode(int insert)
{
	insertMode = insert;
	if (dock)
	{
		dock->insertRadio->setChecked(insert);
		dock->editRadio->setChecked(!insert);
	}
	writeInsertMode(insert);
}

void DockingDlg::updateSnippetCount(const wchar_t* count)
{
	if (dock)
		dock->countLabel->setText(qs(count));
}

void DockingDlg::insertHotspot()
{
	if (!dock)
		return;
	insertTagSign(dock->hotspotCombo->currentIndex());
	if (QWidget* editor = static_cast<QWidget*>(getCurrentScintilla()))
		editor->setFocus();
}

void DockingDlg::switchDock(bool toNormal)
{
	normalMode = toNormal;
	if (!dock)
		return;
	SnippetDockWidget* d = dock;
	for (QWidget* w : { static_cast<QWidget*>(d->createSelectionButton), static_cast<QWidget*>(d->openEditorButton),
		static_cast<QWidget*>(d->editRadio), static_cast<QWidget*>(d->insertRadio) })
		w->setVisible(toNormal);
	for (QWidget* w : { static_cast<QWidget*>(d->managementLabel), static_cast<QWidget*>(d->closeEditorButton),
		static_cast<QWidget*>(d->newButton), static_cast<QWidget*>(d->editButton), static_cast<QWidget*>(d->saveButton),
		static_cast<QWidget*>(d->deleteButton), static_cast<QWidget*>(d->importFileButton), static_cast<QWidget*>(d->exportButton),
		static_cast<QWidget*>(d->exportAllButton), static_cast<QWidget*>(d->filterEdit), static_cast<QWidget*>(d->filterLabel),
		static_cast<QWidget*>(d->doubleClickLabel), static_cast<QWidget*>(d->hotspotLabel), static_cast<QWidget*>(d->hotspotButton),
		static_cast<QWidget*>(d->hotspotCombo) })
		w->setVisible(!toNormal);
	d->importUrlButton->hide(); // upstream: always hidden
	d->deleteAllButton->hide();
}

void DockingDlg::selectSnippetList(int selection)
{
	if (dock)
		dock->list->setCurrentRow(selection);
}

int DockingDlg::searchSnippetList(const wchar_t* key)
{
	return findExact(dockList(), qs(key));
}

int DockingDlg::getTopIndex()
{
	QListWidget* l = dockList();
	if (!l || l->count() == 0)
		return 0;
	const QModelIndex top = l->indexAt(QPoint(2, 2));
	return top.isValid() ? top.row() : 0;
}

void DockingDlg::setTopIndex(int index)
{
	QListWidget* l = dockList();
	if (l && index >= 0 && index < l->count())
		l->scrollToItem(l->item(index), QAbstractItemView::PositionAtTop);
}

// ---- InsertionDlg
void InsertionDlg::doDialog(int initialState)
{
	InsertionWidget* w = insertionWidget();
	static bool created = false;
	if (!created)
	{
		created = true;
		w->expanded = initialState != 1; // changeExpand flips it
		changeExpand();
	}
	QWidget* parent = mainWindow();
	w->adjustSize();
	if (parent)
		w->move(parent->geometry().center() - QPoint(w->width() / 2, w->height() / 2));
	w->show();
	w->raise();
	w->activateWindow();
	w->edit->setFocus();
	w->activated();
}

void InsertionDlg::changeExpand()
{
	InsertionWidget* w = insertionWidget();
	w->expanded = !w->expanded;
	w->more->setVisible(w->expanded);
	w->moreButton->setText(w->expanded ? QStringLiteral("less") : QStringLiteral("more"));
	setInsertionDialogState(w->expanded ? 1 : 0);
	w->adjustSize();
	if (!w->expanded)
		w->resize(w->width(), w->minimumSizeHint().height());
	w->edit->setFocus();
}

void InsertionDlg::display(bool toShow)
{
	if (insertion)
		insertion->setVisible(toShow);
}

bool InsertionDlg::isVisible() const
{
	return insertion && insertion->isVisible();
}

void InsertionDlg::addDockItem(const wchar_t* dockItem)
{
	insertionWidget()->list->addItem(qs(dockItem));
}

void InsertionDlg::clearList()
{
	if (insertion)
		insertion->list->clear();
}

void InsertionDlg::clearText()
{
	if (!insertion)
		return;
	insertion->edit->clear();
	insertion->preview->clear();
}

int InsertionDlg::getEditPos()
{
	return insertion ? insertion->edit->cursorPosition() : 0;
}

TCHAR* InsertionDlg::getEditText()
{
	return newWide(insertion ? insertion->edit->text() : QString());
}

bool InsertionDlg::insertSnippet()
{
	TCHAR* bufferWide = getEditText();
	char* buffer = toCharArray(bufferWide);
	const bool retVal = diagActivate(buffer);
	delete[] buffer;
	delete[] bufferWide;
	return retVal;
}

void InsertionDlg::setDlgText(int dlg, const TCHAR* showText)
{
	InsertionWidget* w = insertionWidget();
	const QString text = qs(showText).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	switch (dlg)
	{
		case IDC_INSERTION_EDIT: w->edit->setText(text); break;
		case IDC_INSERTION_HINT: w->hint->setText(text); break;
		case IDC_INSERTION_HINT_HIGHLIGHT: w->hintHighlight->setText(text); break;
		case IDC_INSERTION_HINT_POST: w->hintPost->setText(text); break;
		case IDC_INSERTION_PREVIEW: w->preview->setPlainText(text); break;
		case IDC_INSERTION_DES: w->description->setText(text); break;
		default: break;
	}
}

void InsertionDlg::getSelectText(TCHAR*& buffer, int)
{
	// upstream: "if (index = -1)" always takes the current item, else the first
	QListWidget* l = insertion ? insertion->list : nullptr;
	int index = l ? l->currentRow() : -1;
	if (index <= 0)
		index = 0;
	buffer = newWide(l && index < l->count() ? l->item(index)->text() : QString());
}

bool InsertionDlg::completeSnippets()
{
	InsertionWidget* w = insertionWidget();
	if (w->list->count() > 0)
		w->list->setCurrentRow(0);
	showPreview(false, true);
	w->edit->setCursorPosition(static_cast<int>(w->edit->text().size()));
	return false;
}

void InsertionDlg::setTextTarget(bool fromTab)
{
	InsertionWidget* w = insertionWidget();
	if (fromTab || w->list->currentRow() == 0)
	{
		w->edit->setFocus();
		w->edit->setCursorPosition(static_cast<int>(w->edit->text().size()));
	}
}

void InsertionDlg::setListTarget()
{
	InsertionWidget* w = insertionWidget();
	if (w->list->count() > 0)
	{
		w->list->setFocus();
		w->list->setCurrentRow(0);
	}
}

void InsertionDlg::updateInsertionHint()
{
	InsertionWidget* w = insertionWidget();
	if (!w->edit->hasFocus())
		return;
	const std::string text = w->edit->text().toStdString();
	if (!text.empty())
	{
		std::vector<std::string> vs = toVectorString(text.c_str(), '(', 2);
		std::string key = vs[0] + "%";
		updateDockItems(true, false, key.c_str(), false, true);
	}
	else
	{
		updateDockItems(true, false, "%", false, true);
		w->hintHighlight->clear();
		w->hintPost->clear();
		w->hint->setText(QStringLiteral("Type the TriggerText of the snippet and press TAB to insert."));
	}
}

// ---- AboutDlg (upstream IDD_ABOUT_DLG)
void AboutDlg::doDialog()
{
	nplx::showAbout(NPLX_PORT_INFO, std::string(DATE_TEXT "\n" COPYRIGHT_TEXT), mainWindow());
}

// ---- the Linux side of the Win32 calls
bool ft2ReadPluginFile(const char* relativePath, std::string& out)
{
	QString rel = QString::fromUtf8(relativePath);
	rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
	QFile f(pluginDir() + QLatin1Char('/') + rel);
	if (!f.open(QIODevice::ReadOnly))
		return false;
	out = f.readAll().toStdString();
	return true;
}

std::string ft2RunCommand(const char* command, bool silent)
{
	const QString cmd = QString::fromUtf8(command);
	if (silent)
	{
		QProcess::startDetached(QStringLiteral("/bin/sh"), { QStringLiteral("-c"), cmd });
		return {};
	}
	QProcess p;
	p.setProcessChannelMode(QProcess::MergedChannels); // upstream: stdout and stderr on the same pipe
	p.start(QStringLiteral("/bin/sh"), { QStringLiteral("-c"), cmd });
	if (!p.waitForStarted())
		return {};
	p.closeWriteChannel();
	p.waitForFinished(-1);
	return p.readAll().toStdString();
}

std::string ft2DateTime(const char* format, bool date, bool longDate)
{
	const QLocale locale = QLocale::system();
	const QDateTime now = QDateTime::currentDateTime();
	if (!format)
	{
		if (date)
			return locale.toString(now.date(), longDate ? QLocale::LongFormat : QLocale::ShortFormat).toStdString();
		QString f = locale.timeFormat(QLocale::LongFormat);
		f.remove(QLatin1Char('t')).replace(QStringLiteral("  "), QStringLiteral(" ")); // no time zone, as on Windows
		return locale.toString(now.time(), f.trimmed()).toStdString();
	}
	QString f = QString::fromUtf8(format);
	if (!date)
	{
		// Windows tt/t (AM/PM, A/P) are Qt AP/A
		f.replace(QStringLiteral("tt"), QStringLiteral("AP"));
		f.replace(QLatin1Char('t'), QLatin1Char('A'));
		return locale.toString(now.time(), f).toStdString();
	}
	return locale.toString(now.date(), f).toStdString();
}

bool ft2FileDialog(bool save, wchar_t* fileName, size_t size)
{
	const QString filter = QStringLiteral("FingerText2 Datafiles (*.ftd)");
	const QString path = save ? QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Save As"), QString(), filter)
							  : QFileDialog::getOpenFileName(mainWindow(), QStringLiteral("Open"), QString(), filter);
	if (path.isEmpty())
		return false;
	const std::wstring w = path.toStdWString();
	std::wcsncpy(fileName, w.c_str(), size - 1);
	fileName[size - 1] = 0;
	return true;
}

bool ft2HttpToFile(const std::string& server, const std::string& request, const std::string& type, const std::string& path, std::string& error)
{
	const QString url = QStringLiteral("http://") + QString::fromStdString(server) + QString::fromStdString(request);
	if (!nplx::askYesNo("FingerText2", "A snippet asks to send an HTTP " + type + " request to\n\n" + url.toStdString()
		+ "\n\nand to write the answer to\n" + path + "\n\nSend it?"))
	{
		error = "The HTTP request was not sent.";
		return false;
	}
	QNetworkAccessManager manager;
	QNetworkRequest req{ QUrl(url) };
	QNetworkReply* reply = manager.sendCustomRequest(req, QByteArray::fromStdString(type));
	QEventLoop loop;
	QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
	loop.exec(QEventLoop::ExcludeUserInputEvents);
	const QByteArray body = reply->readAll();
	const bool ok = reply->error() == QNetworkReply::NoError;
	if (!ok)
		error = reply->errorString().toStdString();
	reply->deleteLater();
	QFile f(QString::fromStdString(path));
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		f.write(body);
	return ok;
}

HWND ft2MainWindow()
{
	return mainWindow();
}

HWND ft2FindWindow(const std::string& key, HWND parent)
{
	const QString k = QString::fromStdString(key);
	if (!parent)
	{
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->isVisible() && w->windowTitle().contains(k))
				return w;
		return nullptr;
	}
	for (QWidget* w : static_cast<QWidget*>(parent)->findChildren<QWidget*>())
	{
		QString text = w->windowTitle();
		if (auto* b = qobject_cast<QAbstractButton*>(w))
			text += QLatin1Char('\n') + b->text();
		else if (auto* l = qobject_cast<QLabel*>(w))
			text += QLatin1Char('\n') + l->text();
		text += QLatin1Char('\n') + w->accessibleName();
		if (text.contains(k))
			return w;
	}
	return nullptr;
}

void ft2FocusWindow(HWND window)
{
	auto* w = static_cast<QWidget*>(window);
	if (!w)
		return;
	w->window()->raise();
	w->window()->activateWindow();
	if (!w->isWindow())
		w->setFocus();
}

void ft2SendKey(HWND window, int vk, bool down)
{
	static Qt::KeyboardModifiers held;
	Qt::KeyboardModifier modifier = Qt::NoModifier;
	const Qt::Key key = qtKey(vk, modifier);
	if (key == Qt::Key_unknown)
		return;
	if (modifier != Qt::NoModifier)
		held.setFlag(modifier, down);
	QWidget* target = QApplication::focusWidget();
	if (!target)
		target = static_cast<QWidget*>(window);
	if (!target)
		return;
	QString text;
	if (down && modifier == Qt::NoModifier && !(held & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
	{
		if (vk >= 'A' && vk <= 'Z')
			text = QChar(held & Qt::ShiftModifier ? vk : vk + 32);
		else if (vk >= '0' && vk <= '9')
			text = QChar(vk);
		else if (vk >= 0x60 && vk <= 0x69)
			text = QChar('0' + vk - 0x60);
		else if (key == Qt::Key_Space)
			text = QStringLiteral(" ");
		else if (key == Qt::Key_Return)
			text = QStringLiteral("\r");
		else if (key == Qt::Key_Tab)
			text = QStringLiteral("\t");
	}
	QKeyEvent e(down ? QEvent::KeyPress : QEvent::KeyRelease, key, held, text);
	QApplication::sendEvent(target, &e);
}

void ft2GuardTab(bool on)
{
	static TabGuard* guard = nullptr;
	if (on && !guard)
	{
		guard = new TabGuard;
		qApp->installEventFilter(guard);
	}
	else if (!on && guard)
	{
		qApp->removeEventFilter(guard);
		delete guard;
		guard = nullptr;
	}
}

void ft2ResendTab()
{
	QWidget* editor = QApplication::focusWidget();
	if (!isEditor(editor))
		editor = static_cast<QWidget*>(nplx::host().currentView());
	passingTab = true;
	QKeyEvent press(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
	QApplication::sendEvent(editor, &press);
	QKeyEvent release(QEvent::KeyRelease, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
	QApplication::sendEvent(editor, &release);
	passingTab = false;
}

void ft2SetTabHook(bool on)
{
	if (on && !tabHook)
	{
		tabHook = new TabHook;
		qApp->installEventFilter(tabHook);
	}
	else if (!on && tabHook)
	{
		qApp->removeEventFilter(tabHook);
		delete tabHook;
		tabHook = nullptr;
	}
}

void ft2PassTab()
{
	if (QWidget* w = QApplication::focusWidget())
	{
		if (auto* edit = qobject_cast<QPlainTextEdit*>(w); edit && !edit->isReadOnly() && edit->tabChangesFocus() == false)
		{
			edit->insertPlainText(QStringLiteral("\t"));
			return;
		}
		if (QWidget* next = w->nextInFocusChain())
			next->setFocus(Qt::TabFocusReason);
	}
}
