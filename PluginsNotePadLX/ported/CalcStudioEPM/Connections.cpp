// The connections: edit, import, export. GPL v3, see CalcStudioEPM.cpp.

#include "Ui.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "NplxTheme.h"

namespace calc::ui
{

QString describe(const Connection& c)
{
	return QStringLiteral("%1  —  %2  —  %3").arg(blank(c.name) ? QStringLiteral("(unnamed)") : c.name, c.application, c.folder);
}

namespace
{

const QString jsonFilter = QStringLiteral("CalcStudio connections (*.json);;All files (*)");

QString pickFolder(QWidget* parent, const QString& title, const QString& start)
{
	return QFileDialog::getExistingDirectory(parent, title, isDir(start) ? start : QDir::homePath());
}

// ---- export

class ExportWindow : public Window
{
public:
	ExportWindow(QWidget* parent, const QList<Connection>& all, const QString& selected) : Window("ExportConnections", QStringLiteral("CalcStudio — Export Connections"), parent), _all(all)
	{
		auto* v = new QVBoxLayout(this);
		v->addWidget(new QLabel(QStringLiteral("Connections to export:")));
		_list = new QListWidget;
		_list->setObjectName(QStringLiteral("connections"));
		for (const Connection& c : all)
		{
			auto* i = new QListWidgetItem(describe(c), _list);
			i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
			i->setCheckState(selected.isEmpty() || config::sameFolder(c.folder, selected) ? Qt::Checked : Qt::Unchecked);
		}
		v->addWidget(_list, 1);
		auto* form = new QFormLayout;
		_key = new QLineEdit;
		_confirm = new QLineEdit;
		_key->setObjectName(QStringLiteral("key"));
		_confirm->setObjectName(QStringLiteral("confirmKey"));
		_key->setEchoMode(QLineEdit::Password);
		_confirm->setEchoMode(QLineEdit::Password);
		form->addRow(QStringLiteral("Encryption key:"), _key);
		form->addRow(QStringLiteral("Confirm key:"), _confirm);
		v->addLayout(form);
		v->addWidget(wrapped(QStringLiteral("The key encrypts the saved passwords in the file, and is needed again to import them. Leave it empty to export the connections without passwords."), true));
		QPushButton* ok = button(QStringLiteral("Export…"), [this] { write(); }, "ok");
		ok->setDefault(true);
		v->addLayout(buttonRow({ ok, button(QStringLiteral("Cancel"), [this] { reject(); }, "cancel") }));
		initialSize(520, 420);
	}

private:
	void write()
	{
		QList<Connection> chosen;
		for (int i = 0; i < _list->count(); ++i)
			if (_list->item(i)->checkState() == Qt::Checked)
				chosen.append(_all[i]);
		const QString key = _key->text();
		const QString problem = chosen.isEmpty() ? QStringLiteral("Tick at least one connection to export.")
			: key != _confirm->text() ? QStringLiteral("The encryption key and its confirmation are different.")
			: !key.isEmpty() && key.size() < 8 ? QStringLiteral("Use an encryption key of at least 8 characters: it protects real passwords.") : QString();
		if (!problem.isNull())
			return warn(this, windowTitle(), problem);
		QString name = chosen.size() == 1 && !blank(chosen[0].name) ? chosen[0].name + QStringLiteral(" connection.json") : QStringLiteral("CalcStudio connections.json");
		QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export connections"), QDir::home().filePath(name.replace(QLatin1Char('/'), QLatin1Char('_'))), jsonFilter);
		if (path.isEmpty())
			return;
		if (extOf(path).isEmpty())
			path += QStringLiteral(".json");
		try
		{
			const int passwords = transfer::write(path, chosen, key);
			const int saved = int(std::count_if(chosen.begin(), chosen.end(), [](const Connection& c) { return c.savePassword && !c.encryptedPassword.isEmpty(); }));
			const QString pw = key.isEmpty() ? QStringLiteral("without passwords (no encryption key given)")
				: saved == 0 ? QStringLiteral("without passwords (none of them has a saved password)")
				: passwords == saved ? QStringLiteral("with %1 encrypted password(s)").arg(passwords)
				: QStringLiteral("with %1 encrypted password(s); %2 could not be read and were left out").arg(passwords).arg(saved - passwords);
			info(this, windowTitle(), QStringLiteral("Exported %1 connection(s) %2 to:\n\n%3").arg(chosen.size()).arg(pw, path));
			accept();
		}
		catch (const std::exception& e) { error(this, windowTitle(), QStringLiteral("Export failed: ") + messageOf(e)); }
	}

	QList<Connection> _all;
	QListWidget* _list;
	QLineEdit *_key, *_confirm;
};

// ---- import

class ImportWindow : public Window
{
public:
	QString importedFolder;
	int importedCount = 0;

	ImportWindow(QWidget* parent, const transfer::File& file, const QString& path) : Window("ImportConnections", QStringLiteral("CalcStudio — Import Connections"), parent), _file(file)
	{
		auto* v = new QVBoxLayout(this);
		const QDateTime exported = QDateTime::fromString(file.exportedAt, Qt::ISODate);
		v->addWidget(wrapped(QStringLiteral("%1 connection(s) in %2, exported %3. Tick the ones to import; the local folder can be changed for this computer.")
			.arg(file.connections.size()).arg(nameOf(path), exported.isValid() ? shortDate(exported) : file.exportedAt)));
		// the service URL and the user are shown so that it is clear where a password will be sent
		_grid = grid("connections", { QStringLiteral("Import"), QStringLiteral("Name"), QStringLiteral("Service URL"), QStringLiteral("Username"), QStringLiteral("Application"),
			QStringLiteral("Password"), QStringLiteral("Local Folder") }, { 9, 18, 30, 18, 14, 12, 30 });
		_grid->setRowCount(int(file.connections.size()));
		for (int r = 0; r < file.connections.size(); ++r)
		{
			const transfer::Exported& e = file.connections[r];
			const QStringList cells { QString(), e.connection.name, e.connection.serviceUrl, e.connection.username, e.connection.application,
				e.password.isEmpty() ? QStringLiteral("—") : QStringLiteral("encrypted"), e.connection.folder };
			for (int c = 0; c < cells.size(); ++c)
			{
				auto* i = new QTableWidgetItem(cells[c]);
				if (c == 0)
				{
					i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
					i->setCheckState(Qt::Checked);
				}
				else if (c != Name && c != Folder)
					i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
				_grid->setItem(r, c, i);
			}
		}
		_grid->setCurrentCell(0, Name);
		v->addWidget(_grid, 1);
		v->addLayout(buttonRow({}, { button(QStringLiteral("Change Folder…"), [this] { browse(); }, "browse") }));
		auto* form = new QFormLayout;
		_key = new QLineEdit;
		_key->setObjectName(QStringLiteral("key"));
		_key->setEchoMode(QLineEdit::Password);
		_key->setEnabled(file.hasPasswords());
		form->addRow(QStringLiteral("Encryption key:"), _key);
		v->addLayout(form);
		v->addWidget(wrapped(file.hasPasswords() ? QStringLiteral("Enter the key the file was exported with to import the passwords. Leave it empty to import without passwords: "
			"you will be asked for them when they are needed.") : QStringLiteral("This file has no passwords: you will be asked for them when they are needed."), true));
		v->addLayout(buttonRow({ button(QStringLiteral("Import"), [this] { import(); }, "ok"), button(QStringLiteral("Cancel"), [this] { reject(); }, "cancel") }));
		initialSize(900, 420);
	}

private:
	enum { Tick, Name, Url, User, App, Password, Folder };

	void browse()
	{
		const int row = _grid->currentRow();
		if (row < 0)
			return info(this, windowTitle(), QStringLiteral("Select a connection first."));
		const QString folder = pickFolder(this, QStringLiteral("Local folder for ") + _grid->item(row, Name)->text(), _grid->item(row, Folder)->text());
		if (!folder.isEmpty())
			_grid->item(row, Folder)->setText(folder);
	}

	void import()
	{
		_grid->setCurrentCell(-1, -1); // ends an open cell editor
		const QString key = _key->text();
		if (!key.isEmpty() && !transfer::isKeyCorrect(_file, key))
		{
			warn(this, windowTitle(), QStringLiteral("That is not the key this file was exported with.\n\nCheck it, or leave it empty to import without passwords."));
			_key->setFocus();
			_key->selectAll();
			return;
		}
		QList<Connection> chosen;
		try
		{
			for (int r = 0; r < _grid->rowCount(); ++r)
			{
				if (_grid->item(r, Tick)->checkState() != Qt::Checked)
					continue;
				Connection c = transfer::toConnection(_file, _file.connections[r], key);
				c.name = _grid->item(r, Name)->text().trimmed();
				c.folder = _grid->item(r, Folder)->text().trimmed();
				chosen.append(c);
			}
		}
		catch (const std::exception& e) { return error(this, windowTitle(), QStringLiteral("Could not read the passwords: ") + messageOf(e)); }
		if (chosen.isEmpty())
			return warn(this, windowTitle(), QStringLiteral("Tick at least one connection to import."));

		// the folders: set, not inside or around those of the other connections; the same folder replaces that connection
		const QList<Connection> existing = config::all();
		const auto sameAs = [&existing](const Connection& c) {
			return std::find_if(existing.begin(), existing.end(), [&](const Connection& x) { return config::sameFolder(x.folder, c.folder); });
		};
		QStringList replaced;
		for (qsizetype i = 0; i < chosen.size(); ++i)
		{
			const Connection& c = chosen[i];
			QList<Connection> others = chosen;
			others.removeAt(i);
			QString problem = blank(c.name) ? QStringLiteral("The name is empty.") : blank(c.folder) ? QStringLiteral("The local folder is empty.") : config::folderConflict(c.folder, c.folder, &existing);
			if (problem.isNull())
				problem = config::folderConflict(c.folder, {}, &others);
			if (!problem.isNull())
				return warn(this, windowTitle(), QStringLiteral("Can't import %1:\n\n%2\n\nChange its local folder, or untick it.")
					.arg(blank(c.name) ? QStringLiteral("(unnamed)") : QStringLiteral("'%1'").arg(c.name), problem));
			if (const auto it = sameAs(c); it != existing.end())
				replaced << describe(*it);
		}
		if (!replaced.isEmpty() && !ask(this, windowTitle(), QStringLiteral("These connections use the same local folder and will be replaced:\n\n%1\n\nContinue?").arg(replaced.join(QLatin1Char('\n')))))
			return;
		try
		{
			for (const Connection& c : chosen)
			{
				const auto it = sameAs(c);
				config::upsert(c, it == existing.end() ? QString() : it->folder);
			}
		}
		catch (const std::exception& e) { return error(this, windowTitle(), messageOf(e)); }
		importedCount = int(chosen.size());
		importedFolder = chosen.last().folder;
		accept();
	}

	transfer::File _file;
	QTableWidget* _grid;
	QLineEdit* _key;
};

// ---- the list and the fields of one

class ConnectionsWindow : public Window
{
public:
	explicit ConnectionsWindow(QWidget* parent) : Window("Connections", QStringLiteral("CalcStudio — Connections"), parent)
	{
		auto* v = new QVBoxLayout(this);
		auto* top = new QHBoxLayout;
		top->addWidget(new QLabel(QStringLiteral("Connection:")));
		_list = new QComboBox;
		_list->setObjectName(QStringLiteral("connections"));
		_list->setMinimumWidth(200);
		top->addWidget(_list, 1);
		top->addWidget(button(QStringLiteral("New"), [this] { newMode(); _name->setFocus(); }, "new"));
		top->addWidget(_duplicate = button(QStringLiteral("Duplicate"), [this] { duplicate(); }, "duplicate"));
		auto* importButton = button(QStringLiteral("Import…"), {}, "import");
		auto* menu = new QMenu(importButton);
		menu->addAction(QStringLiteral("From an exported connections file…"), this, [this] { importFile(); });
		menu->addAction(QStringLiteral("From a project folder…"), this, [this] { importFolder(); });
		importButton->setMenu(menu);
		top->addWidget(importButton);
		top->addWidget(_export = button(QStringLiteral("Export…"), [this] {
			if (!config::all().isEmpty())
				ExportWindow(this, config::all(), _list->currentIndex() < 0 ? QString() : _connections[_list->currentIndex()].folder).exec();
		}, "export"));
		top->addWidget(_remove = button(QStringLiteral("Remove"), [this] { remove(); }, "remove"));
		v->addLayout(top);
		auto* line = new QFrame;
		line->setFrameShape(QFrame::HLine);
		line->setFrameShadow(QFrame::Plain);
		line->setForegroundRole(QPalette::Mid);
		v->addWidget(line);

		auto* form = new QFormLayout;
		form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		const auto edit = [](const char* name, const char* hint = "") {
			auto* e = new QLineEdit;
			e->setObjectName(QLatin1String(name));
			e->setPlaceholderText(QLatin1String(hint));
			return e;
		};
		const auto check = [](const char* name, const QString& text) {
			auto* c = new QCheckBox(text);
			c->setObjectName(QLatin1String(name));
			return c;
		};
		form->addRow(QStringLiteral("Name:"), _name = edit("name", "e.g. Vision Production"));
		form->addRow(QStringLiteral("Service URL:"), _url = edit("serviceUrl", "https://planning-xxx.pbcs.us2.oraclecloud.com"));
		form->addRow(QStringLiteral("Application:"), _application = edit("application", "Vision"));
		form->addRow(QStringLiteral("Username:"), _user = edit("username"));
		auto* passwordRow = new QHBoxLayout;
		passwordRow->addWidget(_password = edit("password"), 1);
		_password->setEchoMode(QLineEdit::Password);
		passwordRow->addWidget(_savePassword = check("savePassword", QStringLiteral("Save password")));
		QObject::connect(_savePassword, &QCheckBox::toggled, _password, &QLineEdit::setEnabled);
		form->addRow(QStringLiteral("Password:"), passwordRow);
		auto* folderRow = new QHBoxLayout;
		folderRow->addWidget(_folder = edit("localFolder"), 1);
		folderRow->addWidget(button(QStringLiteral("Browse…"), [this] { browse(); }, "browse"));
		form->addRow(QStringLiteral("Local Folder:"), folderRow);
		_method = new QComboBox;
		_method->setObjectName(QStringLiteral("deployMethod"));
		_method->addItems({ deployMethodLong(DeployMethod::CmOnly), deployMethodLong(DeployMethod::CmAndHp) });
		form->addRow(QStringLiteral("Default Deploy Method:"), _method);
		form->addRow(QStringLiteral("Validation:"), _dimensions = check("pullDimensions", QStringLiteral("Download dimensions and members on Pull to check member names")));
		form->addRow(QStringLiteral("Read only:"), _readOnly = check("readOnly", QStringLiteral("Pulled scripts are read-only files, and Deploy is disabled (Pull and Execute still work)")));
		form->addRow(QStringLiteral("IPM:"), _ipm = check("pullIpm", QStringLiteral("Also download IPM configuration (Auto Predict), calendars and events (offered on Pull)")));
		v->addLayout(form);
		_status = wrapped(QString());
		_status->setObjectName(QStringLiteral("status"));
		v->addWidget(_status, 1);
		_test = button(QStringLiteral("Test Connection"), [this] { test(); }, "test");
		v->addLayout(buttonRow({ _test, button(QStringLiteral("Save Connection"), [this] { save(); }, "save"), button(QStringLiteral("Close"), [this] { reject(); }, "close") }));
		initialSize(760, 480);

		QObject::connect(_list, &QComboBox::currentIndexChanged, this, [this](int i) {
			if (i < 0)
				return;
			show(_connections[i]);
			_editing = _connections[i].folder;
			_remove->setEnabled(true);
			_duplicate->setEnabled(true);
			status({});
		});
		const auto active = config::active();
		load(active ? active->folder : QString());
	}

private:
	void status(const QString& text, const QColor& color = grayColor())
	{
		_status->setText(text);
		_status->setStyleSheet(nplx::textColorSheet(color));
	}

	void load(const QString& select)
	{
		{
			const QSignalBlocker block(_list);
			_connections = config::all();
			_list->clear();
			for (const Connection& c : _connections)
				_list->addItem(blank(c.name) ? QStringLiteral("(unnamed) ") + c.folder : c.name);
			_list->setCurrentIndex(-1);
		}
		_export->setEnabled(!_connections.isEmpty());
		if (_connections.isEmpty())
			return newMode();
		int index = 0;
		for (int i = 0; i < _connections.size(); ++i)
			if (!select.isEmpty() && config::sameFolder(_connections[i].folder, select))
				index = i;
		_list->setCurrentIndex(index);
	}

	static Connection fresh() // deployed to Planning too, and with the member names checked
	{
		Connection c;
		c.deployMethod = DeployMethod::CmAndHp;
		c.pullDimensions = true;
		return c;
	}

	void newMode(const Connection& c = fresh())
	{
		{
			const QSignalBlocker block(_list);
			_list->setCurrentIndex(-1);
		}
		show(c);
		_editing.clear();
		_remove->setEnabled(false);
		_duplicate->setEnabled(false);
		status({});
	}

	void show(const Connection& c)
	{
		_name->setText(c.name);
		_url->setText(c.serviceUrl);
		_application->setText(c.application);
		_user->setText(c.username);
		_folder->setText(c.folder);
		_method->setCurrentIndex(int(c.deployMethod));
		_dimensions->setChecked(c.pullDimensions);
		_readOnly->setChecked(c.readOnly);
		_ipm->setChecked(c.pullIpm);
		_savePassword->setChecked(c.savePassword);
		_password->setEnabled(c.savePassword);
		_password->clear();
		if (c.savePassword && !c.encryptedPassword.isEmpty())
			try { _password->setText(config::decrypt(c.encryptedPassword)); }
			catch (const std::exception&) {} // it has to be entered again
	}

	void duplicate()
	{
		if (_list->currentIndex() < 0)
			return;
		Connection c = _connections[_list->currentIndex()];
		const QString source = blank(c.name) ? QStringLiteral("the connection") : QStringLiteral("'%1'").arg(c.name);
		c.name += QStringLiteral(" (copy)");
		c.folder.clear();
		newMode(c);
		status(QStringLiteral("Copy of %1: choose its own local folder (not inside or around another connection's), then click Save.").arg(source), warningColor());
		_name->setFocus();
		_name->selectAll();
	}

	void importFile()
	{
		const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import connections"), QDir::homePath(), jsonFilter);
		if (path.isEmpty())
			return;
		transfer::File file;
		try { file = transfer::read(path); }
		catch (const std::exception& e) { return warn(this, windowTitle(), messageOf(e)); }
		if (file.connections.isEmpty())
			return info(this, windowTitle(), QStringLiteral("The file has no connections."));
		ImportWindow d(this, file, path);
		if (d.exec() != Accepted)
			return;
		load(d.importedFolder);
		status(QStringLiteral("Imported %1 connection(s).").arg(d.importedCount), nplx::successColor());
	}

	void importFolder()
	{
		const QString folder = pickFolder(this, QStringLiteral("Select the project folder to import"), {});
		if (folder.isEmpty())
			return;
		for (int i = 0; i < _connections.size(); ++i)
			if (config::sameFolder(_connections[i].folder, folder))
			{
				_list->setCurrentIndex(i);
				return status(QStringLiteral("This folder is already configured — fields loaded from the saved connection."));
			}
		// NPLX: the config.dat of old versions is encrypted for a Windows account, so there is nothing to read from it
		Connection c = fresh();
		c.folder = folder;
		c.name = nameOf(folder);
		newMode(c);
		status(QStringLiteral("No existing configuration found. Fill in the fields and click Save."), warningColor());
	}

	void remove()
	{
		if (_list->currentIndex() < 0)
			return;
		const Connection c = _connections[_list->currentIndex()];
		const QString name = blank(c.name) ? c.folder : QStringLiteral("'%1'").arg(c.name);
		if (!ask(this, windowTitle(), QStringLiteral("Remove connection %1?\n\nThis only removes it from the plugin's connection list — no files on disk are deleted.").arg(name)))
			return;
		try { config::remove(c.folder); }
		catch (const std::exception& e) { return error(this, windowTitle(), messageOf(e)); }
		const auto active = config::active();
		load(active ? active->folder : QString());
		status(QStringLiteral("Connection %1 removed.").arg(name));
	}

	void browse()
	{
		const QString folder = pickFolder(this, QStringLiteral("Select the local working folder for CalcStudio files"), _folder->text());
		if (folder.isEmpty())
			return;
		_folder->setText(folder);
		const QString conflict = config::folderConflict(folder, _editing);
		status(conflict, conflict.isNull() ? grayColor() : nplx::errorColor());
	}

	bool valid(bool needsFolder)
	{
		const QUrl url(_url->text().trimmed());
		const QString problem = blank(_name->text()) ? QStringLiteral("Name is required.")
			: blank(_url->text()) ? QStringLiteral("Service URL is required.")
			: !url.isValid() || url.scheme().toLower() != QLatin1String("https") || url.host().isEmpty()
				? QStringLiteral("Service URL must be a valid HTTPS address.\n\nExample:\nhttps://planning-xxx.pbcs.us2.oraclecloud.com")
			: blank(_application->text()) ? QStringLiteral("Application is required.")
			: blank(_user->text()) ? QStringLiteral("Username is required.")
			: _savePassword->isChecked() && blank(_password->text()) ? QStringLiteral("Password is required.")
			: needsFolder && blank(_folder->text()) ? QStringLiteral("Local Folder is required.") : QString();
		if (!problem.isNull())
			warn(this, windowTitle(), problem);
		return problem.isNull();
	}

	Connection fields() const
	{
		Connection c;
		c.name = _name->text().trimmed();
		c.serviceUrl = trimEndOf(_url->text().trimmed(), "/");
		c.application = _application->text().trimmed();
		c.username = _user->text().trimmed();
		c.savePassword = _savePassword->isChecked();
		c.encryptedPassword = c.savePassword ? config::encrypt(_password->text()) : QString();
		c.folder = _folder->text().trimmed();
		c.deployMethod = DeployMethod(qMax(0, _method->currentIndex()));
		c.pullDimensions = _dimensions->isChecked();
		c.readOnly = _readOnly->isChecked();
		c.pullIpm = _ipm->isChecked();
		return c;
	}

	void save()
	{
		if (!valid(true))
			return;
		try
		{
			const Connection c = fields();
			const QString conflict = config::folderConflict(c.folder, _editing);
			if (!conflict.isNull())
			{
				status(conflict, nplx::errorColor());
				return warn(this, windowTitle(), conflict + QStringLiteral("\n\nChoose another local folder."));
			}
			if (!_editing.isEmpty() && !config::sameFolder(_editing, c.folder)
				&& !ask(this, windowTitle(), QStringLiteral("Move this connection from\n%1\nto\n%2?\n\nFiles in the old folder are not moved. (To keep both, use Duplicate instead.)").arg(_editing, c.folder)))
				return;
			bool wasReadOnly = false;
			for (const Connection& x : config::all())
				if (!_editing.isEmpty() && config::sameFolder(x.folder, _editing))
					wasReadOnly = x.readOnly;
			config::upsert(c, _editing);
			QString note;
			if (c.readOnly != wasReadOnly)
				if (const int n = readOnlyScripts::apply(readOnlyScripts::pulledDir(c), c.readOnly); n > 0)
					note = c.readOnly ? QStringLiteral(" %1 pulled files marked read-only.").arg(n) : QStringLiteral(" %1 pulled files made editable again.").arg(n);
			load(c.folder);
			status(QStringLiteral("Connection saved and set as active.") + note, nplx::successColor());
		}
		catch (const std::exception& e) { error(this, windowTitle(), QStringLiteral("Failed to save: ") + messageOf(e)); }
	}

	void test()
	{
		if (!valid(false))
			return;
		_test->setEnabled(false);
		status(QStringLiteral("Testing connection…"));
		try
		{
			Connection c = fields();
			if (!ensurePassword(this, c, false)) // for this test only, or for the session
				status({});
			else if (tasks::wait([c] { EpmClient(c).test(); }, 180000))
				status(QStringLiteral("Connection successful!"), nplx::successColor());
			else
				throw EpmException(QStringLiteral("EPM took too long to answer."));
		}
		catch (const std::exception& e)
		{
			status(QStringLiteral("Failed: ") + oneLine(messageOf(e)), nplx::errorColor());
			error(this, QStringLiteral("Connection Failed"), messageOf(e));
		}
		_test->setEnabled(true);
		credentials::endAction();
	}

	QList<Connection> _connections;
	QString _editing;                            // the folder of the saved connection in the fields, empty for a new one
	QComboBox *_list, *_method;
	QPushButton *_duplicate, *_export, *_remove, *_test;
	QLineEdit *_name, *_url, *_application, *_user, *_password, *_folder;
	QCheckBox *_savePassword, *_dimensions, *_readOnly, *_ipm;
	QLabel* _status;
};

} // namespace

void connections(QWidget* parent) { ConnectionsWindow(parent).exec(); }

} // namespace calc::ui
