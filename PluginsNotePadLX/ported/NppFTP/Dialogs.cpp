// NppFTP for NotePadLX: see Dialogs.h. GPL v3 or later.
// After InputDialog.cpp, SettingsDialog.cpp and ProfilesDialog.cpp of the original.

#include "Dialogs.h"

#include "Crypt.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTreeWidget>

namespace nppftp
{
namespace
{
QLabel* wrapped(const QString& text)
{
	auto* l = new QLabel(text);
	l->setWordWrap(true);
	return l;
}

template<class T> T* named(T* w, const char* name)
{
	w->setObjectName(QLatin1String(name));
	return w;
}

class ProfilesDialog : public QDialog
{
public:
	ProfilesDialog(QWidget* parent, Settings& settings, const ProfilePtr& single, std::function<void()> changed)
		: QDialog(parent), _settings(settings), _changed(std::move(changed))
	{
		setObjectName(QStringLiteral("NppFTPProfiles"));
		setWindowTitle(QStringLiteral("Profile settings"));
		auto* grid = new QGridLayout(this);
		_tabs = new QTabWidget;
		_tabs->addTab(connectionPage(), QStringLiteral("Connection"));
		_tabs->addTab(authenticationPage(), QStringLiteral("Authentication"));
		_tabs->addTab(transfersPage(), QStringLiteral("Transfers"));
		_tabs->addTab(ftpPage(), QStringLiteral("FTP Misc."));
		_tabs->addTab(cachePage(), QStringLiteral("Cache"));
		grid->addWidget(_tabs, 0, 1, 2, 1);
		if (!single)
		{
			auto* left = new QVBoxLayout;
			left->addWidget(new QLabel(QStringLiteral("Profiles:")));
			_list = named(new QListWidget, "profiles");
			left->addWidget(_list);
			auto* buttons = new QGridLayout;
			const auto button = [&](const char* text, int row, int col, void (ProfilesDialog::*slot)()) {
				auto* b = new QPushButton(QLatin1String(text));
				b->setAutoDefault(false);
				buttons->addWidget(b, row, col);
				connect(b, &QPushButton::clicked, this, slot);
				return b;
			};
			button("Add new", 0, 0, &ProfilesDialog::addProfile);
			_needProfile = { button("Rename", 0, 1, &ProfilesDialog::renameProfile), button("Copy", 1, 0, &ProfilesDialog::copyProfile), button("Delete", 1, 1, &ProfilesDialog::deleteProfile) };
			left->addLayout(buttons);
			grid->addLayout(left, 0, 0, 2, 1);
			connect(_list, &QListWidget::currentRowChanged, this, [this](int row) {
				if (!_loading)
					select(row >= 0 && row < _settings.profiles.size() ? _settings.profiles[row] : ProfilePtr());
			});
		}
		auto* box = new QDialogButtonBox(QDialogButtonBox::Close);
		connect(box, &QDialogButtonBox::rejected, this, &QDialog::accept);
		grid->addWidget(box, 2, 0, 1, 2);
		select(single ? single : _settings.profiles.value(0));
		if (_list)
			fillList();
	}

private:
	using Text = QString Profile::*;
	using Number = int Profile::*;

	QLineEdit* text(const char* name, Text member, bool password = false)
	{
		auto* e = named(new QLineEdit, name);
		if (password)
			e->setEchoMode(QLineEdit::Password);
		connect(e, &QLineEdit::textEdited, this, [this, member](const QString& v) {
			if (_profile)
				(*_profile).*member = v;
		});
		_loaders += [this, e, member] { e->setText((*_profile).*member); };
		return e;
	}

	QSpinBox* number(const char* name, Number member, int min, int max)
	{
		auto* s = named(new QSpinBox, name);
		s->setRange(min, max);
		s->setButtonSymbols(QAbstractSpinBox::NoButtons);
		connect(s, &QSpinBox::valueChanged, this, [this, member](int v) {
			if (_profile && !_loading)
				(*_profile).*member = v;
		});
		_loaders += [this, s, member] { s->setValue((*_profile).*member); };
		return s;
	}

	QCheckBox* flag(const char* name, const QString& label, bool Profile::*member, QWidget* disables)
	{
		auto* c = named(new QCheckBox(label), name);
		connect(c, &QCheckBox::toggled, this, [this, member, disables](bool on) {
			if (_profile && !_loading)
				(*_profile).*member = on;
			if (disables)
				disables->setEnabled(!on);
		});
		_loaders += [this, c, member] { c->setChecked((*_profile).*member); };
		return c;
	}

	QWidget* connectionPage()
	{
		auto* page = new QWidget;
		auto* form = new QFormLayout(page);
		form->addRow(QStringLiteral("Hostname:"), text("hostname", &Profile::host));
		auto* type = named(new QComboBox, "connectionType");
		type->addItems({ QStringLiteral("FTP"), QStringLiteral("FTPES (Explicit)"), QStringLiteral("FTPS (Implicit)"), QStringLiteral("SFTP") });
		form->addRow(QStringLiteral("Connection type:"), type);
		QSpinBox* port = number("port", &Profile::port, 1, 65535);
		form->addRow(QStringLiteral("Port:"), port);
		connect(type, &QComboBox::activated, this, [this, port](int mode) {
			if (!_profile)
				return;
			_profile->security = mode;
			if (_profile->port == 21 || _profile->port == 22 || _profile->port == 990) // otherwise a port of the user's own
				port->setValue(mode == ModeFtps ? 990 : mode == ModeSftp ? 22 : 21);
		});
		_loaders += [this, type] { type->setCurrentIndex(_profile->security); };
		form->addRow(QStringLiteral("Username:"), text("username", &Profile::user));
		QLineEdit* password = text("password", &Profile::password, true);
		form->addRow(QStringLiteral("Password:"), password);
		form->addRow(QString(), flag("askPassword", QStringLiteral("Ask for password"), &Profile::askPassword, password));
		form->addRow(QStringLiteral("Timeout (seconds):"), number("timeout", &Profile::timeout, 1, 3600));
		form->addRow(QStringLiteral("Initial remote directory:"), text("initialDir", &Profile::initialDir));
		form->addRow(QStringLiteral("Keep alive (seconds):"), number("noop", &Profile::noop, 0, 86400));
		form->addRow(wrapped(QStringLiteral("Keep Alive Every X Seconds. Server must support NOOP. Zero for disable.")));
		return page;
	}

	QWidget* authenticationPage()
	{
		auto* page = new QWidget;
		auto* form = new QFormLayout(page);
		const auto method = [&](const char* name, const char* label, int bit) {
			auto* c = named(new QCheckBox(QLatin1String(label)), name);
			connect(c, &QCheckBox::clicked, this, [this, bit](bool on) {
				if (_profile)
					_profile->methods = on ? _profile->methods | bit : _profile->methods & ~bit;
			});
			_loaders += [this, c, bit] { c->setChecked(_profile->methods & bit); };
			form->addRow(c);
		};
		method("useKey", "Try private key file authentication", MethodKey);
		method("usePassword", "Try password authentication", MethodPassword);
		method("useInteractive", "Try keyboard interactive authentication", MethodInteractive);
		QLineEdit* key = text("keyFile", &Profile::keyFile);
		form->addRow(QStringLiteral("Private key file:"), withBrowse(key, [this, key] {
			const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Private key file"), key->text());
			if (!f.isEmpty() && _profile)
			{
				key->setText(f);
				_profile->keyFile = f;
			}
		}));
		QLineEdit* phrase = text("passphrase", &Profile::passphrase, true);
		form->addRow(QStringLiteral("Passphrase:"), phrase);
		form->addRow(QString(), flag("askPassphrase", QStringLiteral("Ask every time"), &Profile::askPassphrase, phrase));
		form->addRow(flag("useAgent", QStringLiteral("Use agent"), &Profile::useAgent, nullptr));
		form->addRow(wrapped(QStringLiteral("Without a key file, ssh uses the keys and the agent of your own ssh configuration.")));
		return page;
	}

	QWidget* withBrowse(QLineEdit* edit, std::function<void()> browse)
	{
		auto* w = new QWidget;
		auto* row = new QHBoxLayout(w);
		row->setContentsMargins(0, 0, 0, 0);
		row->addWidget(edit);
		auto* b = new QPushButton(QStringLiteral("..."));
		b->setAutoDefault(false);
		b->setMaximumWidth(32);
		row->addWidget(b);
		connect(b, &QPushButton::clicked, this, std::move(browse));
		return w;
	}

	QGroupBox* choice(const QString& title, const char* first, int firstValue, const char* second, int secondValue, Number member)
	{
		auto* g = new QGroupBox(title);
		auto* v = new QVBoxLayout(g);
		for (const auto& [label, value] : { std::pair(first, firstValue), std::pair(second, secondValue) })
		{
			auto* r = new QRadioButton(QLatin1String(label));
			r->setObjectName(QString::fromLatin1(label).toLower());
			v->addWidget(r);
			connect(r, &QRadioButton::clicked, this, [this, member, value] {
				if (_profile)
					(*_profile).*member = value;
			});
			_loaders += [this, r, member, value] { r->setChecked((*_profile).*member == value); };
		}
		return g;
	}

	QWidget* transfersPage()
	{
		auto* page = new QWidget;
		auto* grid = new QGridLayout(page);
		grid->addWidget(choice(QStringLiteral("Connection mode"), "Active", ModeActive, "Passive", ModePassive, &Profile::connection), 0, 0);
		grid->addWidget(choice(QStringLiteral("Transfer mode"), "ASCII", ModeAscii, "Binary", ModeBinary, &Profile::transfer), 0, 1);
		const auto types = [&](int col, const char* title, const char* add, QStringList Profile::*member, const char* name) {
			grid->addWidget(new QLabel(QLatin1String(title)), 1, col);
			auto* list = named(new QListWidget, name);
			list->setMaximumHeight(100);
			list->setToolTip(QStringLiteral("Double-click a type to remove it"));
			grid->addWidget(list, 2, col);
			grid->addWidget(new QLabel(QLatin1String(add)), 3, col);
			auto* edit = new QLineEdit;
			edit->setObjectName(QLatin1String(name) + QStringLiteral("Edit"));
			edit->setPlaceholderText(QStringLiteral(".ext, then Enter"));
			grid->addWidget(edit, 4, col);
			const auto load = [this, list, member] {
				list->clear();
				list->addItems((*_profile).*member);
			};
			_loaders += load;
			connect(edit, &QLineEdit::returnPressed, this, [this, edit, member, load] {
				if (_profile && _profile->addType((*_profile).*member, edit->text()))
				{
					edit->clear();
					load();
				}
				else
					QApplication::beep();
			});
			connect(list, &QListWidget::itemDoubleClicked, this, [this, member, load](QListWidgetItem* item) {
				((*_profile).*member).removeAll(item->text());
				QMetaObject::invokeMethod(this, load, Qt::QueuedConnection);
			});
		};
		types(0, "ASCII types:", "Add ASCII:", &Profile::asciiTypes, "asciiTypes");
		types(1, "Binary types:", "Add Binary:", &Profile::binaryTypes, "binaryTypes");
		auto* range = new QGroupBox(QStringLiteral("Active transfer port range"));
		auto* row = new QGridLayout(range);
		row->addWidget(new QLabel(QStringLiteral("Min port (>1000):")), 0, 0);
		row->addWidget(new QLabel(QStringLiteral("Max port (<65000):")), 0, 1);
		row->addWidget(number("portMin", &Profile::portMin, 1000, 65001), 1, 0);
		row->addWidget(number("portMax", &Profile::portMax, 1000, 65001), 1, 1);
		grid->addWidget(range, 5, 0, 1, 2);
		return page;
	}

	QWidget* ftpPage()
	{
		auto* page = new QWidget;
		auto* form = new QFormLayout(page);
		form->addRow(QStringLiteral("LIST parameters:"), text("listParams", &Profile::listParams));
		form->addRow(wrapped(QStringLiteral("Hint: try \"-al\" to show hidden files")));
		QLineEdit* group = text("groupname", &Profile::parent);
		connect(group, &QLineEdit::editingFinished, this, [this] { _changed(); });
		form->addRow(QStringLiteral("Groupname:"), group);
		form->addRow(wrapped(QStringLiteral("Hint: show entry below this submenu")));
		return page;
	}

	QWidget* cachePage()
	{
		auto* page = new QWidget;
		auto* grid = new QGridLayout(page);
		grid->addWidget(new QLabel(QStringLiteral("Profile cache maps:")), 0, 0);
		auto* maps = named(new QTreeWidget, "cacheMaps");
		maps->setRootIsDecorated(false);
		maps->setHeaderLabels({ QStringLiteral("Local path"), QStringLiteral("External path") });
		grid->addWidget(maps, 1, 0, 1, 3);
		auto* local = named(new QLineEdit, "cacheLocal");
		auto* external = named(new QLineEdit, "cacheExternal");
		grid->addWidget(new QLabel(QStringLiteral("Local path:")), 2, 0);
		grid->addWidget(withBrowse(local, [this, local] {
			const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Local path"), local->text());
			if (!d.isEmpty())
				local->setText(d);
		}), 3, 0);
		grid->addWidget(new QLabel(QStringLiteral("External path:")), 4, 0);
		grid->addWidget(external, 5, 0);
		const auto button = [&](const QString& label, int row, int col) {
			auto* b = new QPushButton(label);
			b->setAutoDefault(false);
			grid->addWidget(b, row, col);
			return b;
		};
		QPushButton* add = button(QStringLiteral("Add new"), 3, 1);
		QPushButton* edit = button(QStringLiteral("Edit"), 4, 1);
		QPushButton* remove = button(QStringLiteral("Delete"), 5, 1);
		QPushButton* up = button(QStringLiteral("Up"), 3, 2);
		QPushButton* down = button(QStringLiteral("Down"), 4, 2);
		const auto update = [=] {
			const bool valid = !local->text().trimmed().isEmpty() && external->text().startsWith(QLatin1Char('/'));
			const int row = maps->indexOfTopLevelItem(maps->currentItem());
			add->setEnabled(valid);
			edit->setEnabled(valid && row >= 0);
			remove->setEnabled(row >= 0);
			up->setEnabled(row > 0);
			down->setEnabled(row >= 0 && row + 1 < maps->topLevelItemCount());
		};
		const auto load = [this, maps, update](int row) {
			maps->clear();
			for (const PathMap& m : std::as_const(_profile->cache))
				maps->addTopLevelItem(new QTreeWidgetItem({ m.local, display(m.external) }));
			maps->setCurrentItem(maps->topLevelItem(row));
			maps->resizeColumnToContents(0);
			update();
		};
		_loaders += [local, external, load] {
			local->clear();
			external->clear();
			load(-1);
		};
		connect(local, &QLineEdit::textChanged, this, update);
		connect(external, &QLineEdit::textChanged, this, update);
		connect(maps, &QTreeWidget::currentItemChanged, this, [=](QTreeWidgetItem* item) {
			if (item)
			{
				local->setText(item->text(0));
				external->setText(item->text(1));
			}
			update();
		});
		const auto value = [=] { return PathMap { local->text().trimmed(), external->text().toUtf8() }; };
		const auto current = [=] { return maps->indexOfTopLevelItem(maps->currentItem()); };
		connect(add, &QPushButton::clicked, this, [=, this] {
			_profile->cache += value();
			load(static_cast<int>(_profile->cache.size()) - 1);
		});
		connect(edit, &QPushButton::clicked, this, [=, this] {
			const int row = current();
			_profile->cache[row] = value();
			load(row);
		});
		connect(remove, &QPushButton::clicked, this, [=, this] {
			_profile->cache.removeAt(current());
			load(-1);
		});
		const auto move = [=, this](int by) {
			const int row = current();
			_profile->cache.swapItemsAt(row, row + by);
			load(row + by);
		};
		connect(up, &QPushButton::clicked, this, [move] { move(-1); });
		connect(down, &QPushButton::clicked, this, [move] { move(1); });
		return page;
	}

	void select(const ProfilePtr& profile)
	{
		_loading = true;
		_profile = profile;
		_tabs->setEnabled(profile != nullptr);
		for (QPushButton* b : std::as_const(_needProfile))
			b->setEnabled(profile != nullptr);
		if (profile)
			for (const auto& load : std::as_const(_loaders))
				load();
		_loading = false;
	}

	void fillList()
	{
		_loading = true;
		_list->clear();
		for (const ProfilePtr& p : std::as_const(_settings.profiles))
			_list->addItem(p->name);
		_list->setCurrentRow(static_cast<int>(_settings.profiles.indexOf(_profile)));
		_loading = false;
	}

	void add(const ProfilePtr& p)
	{
		_settings.profiles += p;
		_settings.sort();
		select(p);
		fillList();
		_changed();
	}
	void addProfile()
	{
		QString name = QStringLiteral("New profile");
		if (!askText(this, QStringLiteral("Adding profile"), QStringLiteral("Please enter the name of the new profile"), name))
			return;
		auto p = std::make_shared<Profile>();
		p->name = name;
		add(p);
	}
	void copyProfile()
	{
		QString name = QStringLiteral("Copy of ") + _profile->name;
		if (!askText(this, QStringLiteral("Copying profile"), QStringLiteral("Please enter the name of the new profile"), name))
			return;
		auto p = std::make_shared<Profile>(*_profile);
		p->name = name;
		add(p);
	}
	void renameProfile()
	{
		QString name = _profile->name;
		if (!askText(this, QStringLiteral("Renaming profile"), QStringLiteral("Please enter the new name of the profile"), name))
			return;
		_profile->name = name;
		_settings.sort();
		fillList();
		_changed();
	}
	void deleteProfile()
	{
		_settings.profiles.removeAll(_profile);
		select(_settings.profiles.value(0));
		fillList();
		_changed();
	}

	Settings& _settings;
	std::function<void()> _changed;
	ProfilePtr _profile;
	QTabWidget* _tabs = nullptr;
	QListWidget* _list = nullptr;
	QList<QPushButton*> _needProfile;
	QList<std::function<void()>> _loaders;
	bool _loading = false;
};
}

bool askText(QWidget* parent, const QString& title, const QString& comment, QString& value, bool password)
{
	QDialog d(parent);
	d.setObjectName(QStringLiteral("NppFTPInput"));
	d.setWindowTitle(title);
	auto* v = new QVBoxLayout(&d);
	auto* label = wrapped(comment);
	label->setMinimumWidth(320);
	label->setTextFormat(Qt::PlainText);
	v->addWidget(label);
	auto* edit = new QLineEdit(value);
	edit->setObjectName(QStringLiteral("input"));
	if (password)
		edit->setEchoMode(QLineEdit::Password);
	edit->selectAll();
	v->addWidget(edit);
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	QObject::connect(box, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	v->addWidget(box);
	edit->setFocus();
	if (d.exec() != QDialog::Accepted)
		return false;
	value = edit->text();
	return true;
}

void showGlobalSettings(QWidget* parent, Settings& settings)
{
	QDialog d(parent);
	d.setObjectName(QStringLiteral("NppFTPSettings"));
	d.setWindowTitle(QStringLiteral("Global settings"));
	auto* v = new QVBoxLayout(&d);
	v->addWidget(new QLabel(QStringLiteral("Global cache:")));
	auto* cache = named(new QLineEdit(settings.globalCache), "globalCache");
	v->addWidget(cache);
	auto* clear = named(new QCheckBox(QStringLiteral("Clear ENTIRE cache on disconnect (Use with care!)")), "clearCache");
	clear->setChecked(settings.clearCache);
	v->addWidget(clear);
	auto* permanent = named(new QCheckBox(QStringLiteral("Do not use the trash (delete permanently)")), "clearPermanent");
	permanent->setChecked(settings.clearCachePermanent);
	permanent->setEnabled(settings.clearCache);
	QObject::connect(clear, &QCheckBox::toggled, permanent, &QWidget::setEnabled);
	v->addWidget(permanent);
	v->addWidget(new QLabel(QStringLiteral("Master password (max 8 characters):")));
	auto* master = named(new QLineEdit, "masterPassword");
	master->setEchoMode(QLineEdit::Password);
	master->setMaxLength(8);
	if (settings.key != defaultKey())
		master->setText(QString::fromUtf8(settings.key));
	v->addWidget(master);
	v->addWidget(wrapped(QStringLiteral("When this field is left blank, a default string will be used.\nOtherwise, you will be asked for the password on each start of NotePadLX.")));
	auto* debug = named(new QCheckBox(QStringLiteral("Verbose Console (For Debugging)")), "debugMode");
	debug->setChecked(settings.debugMode);
	v->addWidget(debug);
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	QObject::connect(box, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	QObject::connect(box, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	v->addWidget(box);
	if (d.exec() != QDialog::Accepted)
		return;
	settings.globalCache = cache->text().trimmed().isEmpty() ? Settings::defaultCache() : cache->text().trimmed();
	settings.clearCache = clear->isChecked();
	settings.clearCachePermanent = permanent->isChecked();
	settings.debugMode = debug->isChecked();
	settings.key = master->text().isEmpty() ? defaultKey() : master->text().toUtf8().left(8);
	settings.save();
}

void showProfiles(QWidget* parent, Settings& settings, const ProfilePtr& single, const std::function<void()>& changed)
{
	ProfilesDialog(parent, settings, single, changed).exec();
	for (const ProfilePtr& p : std::as_const(settings.profiles))
		p->clamp();
	settings.save();
}
}
