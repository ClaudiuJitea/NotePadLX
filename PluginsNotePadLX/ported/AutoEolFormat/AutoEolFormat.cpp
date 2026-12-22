// NotePadLX rewrite of AutoEolFormat 1.0.4 by Andreas Heim (Delphi, GNU GPL v3).
//
// File classes, by filename extensions, each with the EOL (end of line) format its documents are converted to when
// they are activated, loaded, saved or renamed. Converted once per document and file name; not saved.
//
// NPLX: a rewrite in Qt of upstream's Main.pas, DataModule.pas and settings dialog, the settings file kept
// (AutoEolFormat.ini in the plugins' configuration folder: [Groups], a section per file class with EolFormat=<menu command>,
// Ext1=, Ext2=, ...). The extensions are written with their dot (.bat), matched case-insensitively.

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "menuCmdID.h"

using nplx::host;

namespace
{
const char* const kName = "AutoEolFormat";

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

struct Choice
{
	const char* name;
	int command;
};
const Choice kChoices[] = {
	{ "Windows (CR LF)", IDM_FORMAT_TODOS },
	{ "Unix (LF)", IDM_FORMAT_TOUNIX },
	{ "Macintosh (CR)", IDM_FORMAT_TOMAC },
};

struct FileClass
{
	QString name;
	int command = 0;
	int language = -1; // -1: any language (upstream C_NO_LANGUAGE)
	QStringList extensions;
};

QString settingsPath() { return QString::fromStdString(host().pluginsConfigDir()) + QLatin1Char('/') + QLatin1String(kName) + QStringLiteral(".ini"); }

// upstream TSettings: [Header] Version, [Groups] name=active, [name] EolFormat=, Language=, Ext<n>=
std::vector<FileClass> loadClasses()
{
	nplx::Settings ini(std::string(kName) + ".ini");
	std::vector<FileClass> out;
	QFile f(settingsPath());
	if (!f.open(QIODevice::ReadOnly))
		return out;
	// the [Groups] keys in their order
	QString section;
	QStringList groups;
	for (const QByteArray& raw : f.readAll().split('\n'))
	{
		const QString line = QString::fromUtf8(raw).trimmed();
		if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
			section = line.mid(1, line.size() - 2);
		else if (section.compare(QLatin1String("Groups"), Qt::CaseInsensitive) == 0 && line.contains(QLatin1Char('=')))
			if (line.section(QLatin1Char('='), 1).trimmed().compare(QLatin1String("active"), Qt::CaseInsensitive) == 0)
				groups << line.section(QLatin1Char('='), 0, 0).trimmed();
	}
	for (const QString& g : groups)
	{
		FileClass fc;
		fc.name = g;
		const std::string s = g.toStdString();
		fc.command = ini.getInt(s, "EolFormat", IDM_FORMAT_TODOS);
		fc.language = ini.getInt(s, "Language", -1);
		for (int i = 1;; ++i)
		{
			const std::string ext = ini.get(s, "Ext" + std::to_string(i));
			if (ext.empty())
				break;
			fc.extensions << QString::fromStdString(ext);
		}
		out.push_back(fc);
	}
	return out;
}

void saveClasses(const std::vector<FileClass>& classes)
{
	QFile f(settingsPath());
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return;
	QString text = QStringLiteral("[Header]\nVersion=1.0\n\n[Groups]\n");
	for (const FileClass& fc : classes)
		text += fc.name + QStringLiteral("=active\n");
	for (const FileClass& fc : classes)
	{
		text += QStringLiteral("\n[%1]\nEolFormat=%2\n").arg(fc.name).arg(fc.command);
		if (false)
			text += QStringLiteral("Language=%1\n").arg(fc.language);
		for (int i = 0; i < fc.extensions.size(); ++i)
			text += QStringLiteral("Ext%1=%2\n").arg(i + 1).arg(fc.extensions[i]);
	}
	f.write(text.toUtf8());
}

std::vector<FileClass> g_classes;
bool g_loaded = false;
bool g_blockEvents = false;
std::map<UINT_PTR, QString> g_done; // the buffers already switched, with their path (upstream FBuffers)

QString currentExtension()
{
	const QString suffix = QFileInfo(QString::fromStdString(host().currentPath())).suffix();
	return suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix;
}

// upstream GetCurFileClassIdx, MatchLangType
const FileClass* currentClass(bool checkLanguage)
{
	const QString ext = currentExtension();
	if (ext.isEmpty())
		return nullptr;
	for (const FileClass& fc : g_classes)
		for (const QString& e : fc.extensions)
			if (e.compare(ext, Qt::CaseInsensitive) == 0)
			{
				if (checkLanguage && fc.language >= 0 && host().npp(NPPM_GETBUFFERLANGTYPE, host().npp(NPPM_GETCURRENTBUFFERID)) != fc.language)
					return nullptr;
				return &fc;
			}
	return nullptr;
}

UINT_PTR currentBuffer() { return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)); }

// upstream CheckBufferChanges: switched once per buffer and path
void checkBuffer()
{
	if (!g_loaded || g_blockEvents)
		return;
	const FileClass* fc = currentClass(false);
	if (!fc)
		return;
	const UINT_PTR id = currentBuffer();
	const QString path = QString::fromStdString(host().currentPath());
	const auto it = g_done.find(id);
	if (it != g_done.end() && it->second == path)
		return;
	g_done[id] = path;
	host().npp(NPPM_MENUCOMMAND, 0, fc->command);
}

void reload()
{
	g_classes = loadClasses();
	g_loaded = true;
}

QString languageName(int lang)
{
	if (lang < 0)
		return QStringLiteral("(any language)");
	wchar_t buf[256] = {};
	host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(lang), reinterpret_cast<LPARAM>(buf));
	return QString::fromStdWString(buf);
}

// upstream TfrmSettings: the file classes, their EOL format and extensions
void settingsDialog()
{
	std::vector<FileClass> classes = loadClasses();
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("AutoEolFormatSettings"));
	dlg.setWindowTitle(QStringLiteral("AutoEolFormat Settings"));
	auto* layout = new QHBoxLayout(&dlg);
	auto* left = new QVBoxLayout;
	auto* list = new QListWidget(&dlg);
	list->setObjectName(QStringLiteral("classes"));
	left->addWidget(new QLabel(QStringLiteral("File classes:"), &dlg));
	left->addWidget(list);
	auto* name = new QLineEdit(&dlg);
	name->setObjectName(QStringLiteral("name"));
	name->setPlaceholderText(QStringLiteral("New file class"));
	left->addWidget(name);
	auto* classButtons = new QHBoxLayout;
	auto* add = new QPushButton(QStringLiteral("Add"), &dlg);
	add->setObjectName(QStringLiteral("add"));
	auto* rename = new QPushButton(QStringLiteral("Rename"), &dlg);
	rename->setObjectName(QStringLiteral("rename"));
	auto* remove = new QPushButton(QStringLiteral("Delete"), &dlg);
	remove->setObjectName(QStringLiteral("delete"));
	classButtons->addWidget(add);
	classButtons->addWidget(rename);
	classButtons->addWidget(remove);
	left->addLayout(classButtons);
	layout->addLayout(left);

	auto* right = new QVBoxLayout;
	auto* form = new QFormLayout;
	auto* value = new QComboBox(&dlg);
	value->setObjectName(QStringLiteral("value"));
	for (const Choice& c : kChoices)
		value->addItem(QString::fromUtf8(c.name), c.command);
	form->addRow(QStringLiteral("EOL format to set:"), value);
	auto* language = new QComboBox(&dlg);
	language->setObjectName(QStringLiteral("language"));
	language->addItem(languageName(-1), -1);
	for (int l = 0; l < L_EXTERNAL; ++l)
	{
		const QString n = languageName(l);
		if (!n.isEmpty())
			language->addItem(n, l);
	}
	if (false)
		form->addRow(QStringLiteral("Language:"), language);
	else
		language->hide();
	right->addLayout(form);
	auto* extensions = new QListWidget(&dlg);
	extensions->setObjectName(QStringLiteral("extensions"));
	extensions->setSelectionMode(QAbstractItemView::ExtendedSelection);
	right->addWidget(new QLabel(QStringLiteral("Filename extensions:"), &dlg));
	right->addWidget(extensions);
	auto* extRow = new QHBoxLayout;
	auto* newExt = new QLineEdit(&dlg);
	newExt->setObjectName(QStringLiteral("newExtension"));
	newExt->setPlaceholderText(QStringLiteral(".ext"));
	auto* addExt = new QPushButton(QStringLiteral("Add"), &dlg);
	addExt->setObjectName(QStringLiteral("addExtension"));
	auto* delExt = new QPushButton(QStringLiteral("Delete"), &dlg);
	delExt->setObjectName(QStringLiteral("deleteExtension"));
	extRow->addWidget(newExt);
	extRow->addWidget(addExt);
	extRow->addWidget(delExt);
	right->addLayout(extRow);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	right->addWidget(buttons);
	layout->addLayout(right);

	auto current = [&]() -> FileClass* {
		const int row = list->currentRow();
		return row >= 0 && row < static_cast<int>(classes.size()) ? &classes[static_cast<size_t>(row)] : nullptr;
	};
	auto refreshList = [&] {
		const int row = list->currentRow();
		list->clear();
		for (const FileClass& fc : classes)
			list->addItem(fc.name);
		list->setCurrentRow(std::min(std::max(row, 0), list->count() - 1));
	};
	auto showClass = [&] {
		FileClass* fc = current();
		value->setEnabled(fc);
		language->setEnabled(fc);
		extensions->clear();
		if (!fc)
			return;
		const QSignalBlocker b1(value), b2(language);
		value->setCurrentIndex(std::max(0, value->findData(fc->command)));
		language->setCurrentIndex(std::max(0, language->findData(fc->language)));
		extensions->addItems(fc->extensions);
		name->setText(fc->name);
	};
	QObject::connect(list, &QListWidget::currentRowChanged, &dlg, showClass);
	QObject::connect(value, &QComboBox::currentIndexChanged, &dlg, [&] {
		if (FileClass* fc = current())
			fc->command = value->currentData().toInt();
	});
	QObject::connect(language, &QComboBox::currentIndexChanged, &dlg, [&] {
		if (FileClass* fc = current())
			fc->language = language->currentData().toInt();
	});
	auto validName = [&](const QString& n) {
		if (n.isEmpty() || n.contains(QLatin1Char('[')) || n.contains(QLatin1Char(']')) || n.contains(QLatin1Char('=')))
			return false;
		for (const FileClass& fc : classes)
			if (fc.name.compare(n, Qt::CaseInsensitive) == 0)
				return false;
		return true;
	};
	QObject::connect(add, &QPushButton::clicked, &dlg, [&] {
		const QString n = name->text().trimmed();
		if (!validName(n))
			return;
		FileClass fc;
		fc.name = n;
		fc.command = kChoices[0].command;
		classes.push_back(fc);
		refreshList();
		list->setCurrentRow(list->count() - 1);
	});
	QObject::connect(rename, &QPushButton::clicked, &dlg, [&] {
		const QString n = name->text().trimmed();
		if (FileClass* fc = current(); fc && validName(n))
		{
			fc->name = n;
			refreshList();
		}
	});
	QObject::connect(remove, &QPushButton::clicked, &dlg, [&] {
		const int row = list->currentRow();
		if (row < 0)
			return;
		classes.erase(classes.begin() + row);
		refreshList();
		showClass();
	});
	QObject::connect(addExt, &QPushButton::clicked, &dlg, [&] {
		FileClass* fc = current();
		QString e = newExt->text().trimmed();
		if (!fc || e.isEmpty())
			return;
		if (!e.startsWith(QLatin1Char('.')))
			e.prepend(QLatin1Char('.'));
		// an extension in one file class only
		for (const FileClass& other : classes)
			for (const QString& x : other.extensions)
				if (x.compare(e, Qt::CaseInsensitive) == 0)
					return;
		fc->extensions << e;
		extensions->addItem(e);
		newExt->clear();
	});
	QObject::connect(newExt, &QLineEdit::returnPressed, addExt, &QPushButton::click);
	QObject::connect(delExt, &QPushButton::clicked, &dlg, [&] {
		FileClass* fc = current();
		if (!fc)
			return;
		for (QListWidgetItem* item : extensions->selectedItems())
			fc->extensions.removeAll(item->text());
		showClass();
	});
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	refreshList();
	showClass();
	if (dlg.exec() != QDialog::Accepted)
		return;
	saveClasses(classes);
	reload();
	g_done.clear();
	checkBuffer();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Converts the EOL format of the documents of a file class (filename extensions).\nGNU GPL v3.");
}

FuncItem g_menu[2];

FuncItem* menuItems()
{
	nplx::setItemName(g_menu[0], "Settings");
	g_menu[0]._pFunc = settingsDialog;
	nplx::setItemName(g_menu[1], "About");
	g_menu[1]._pFunc = about;
	return g_menu;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
		return;
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			reload();
			checkBuffer();
			break;
		case NPPN_FILEBEFORELOAD:
		case NPPN_FILEBEFORESAVE:
		case NPPN_BEFORESHUTDOWN:
			g_blockEvents = true;
			break;
		case NPPN_FILELOADFAILED:
		case NPPN_FILEOPENED:
		case NPPN_CANCELSHUTDOWN:
			g_blockEvents = false;
			break;
		case NPPN_BUFFERACTIVATED:
			checkBuffer();
			break;
		case NPPN_FILESAVED:
			g_blockEvents = false;
			checkBuffer();
			break;
		case NPPN_LANGCHANGED:
		case NPPN_FILERENAMED:
			if (!g_blockEvents && !currentClass(false))
				g_done.erase(currentBuffer());
			else
				checkBuffer();
			break;
		case NPPN_FILEBEFORECLOSE:
			g_done.erase(static_cast<UINT_PTR>(n->nmhdr.idFrom));
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests
NPLX_PLUGIN_EXPORT void nplxAutoEolFormatReload() { reload(); g_done.clear(); }

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 2, onNotify, onMessage)
