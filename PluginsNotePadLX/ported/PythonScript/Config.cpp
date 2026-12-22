// GPL v2 or later; see Config.h. Upstream's ConfigFile and ShortcutDlg.
#include "Config.h"

#include "NplxPluginKit.h"
#include "NplxIcons.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <fstream>

using nplx::host;

namespace pyscr
{
Config& config()
{
	static Config c;
	return c;
}

std::string Config::file() const { return host().pluginsConfigDir() + "/PythonScriptStartup.cnf"; }

// scripts of the user are written relative to their folder (NPLX: without a separator in front, which would make an
// absolute path of them here)
std::string Config::shortPath(const std::string& path) const
{
	return path.starts_with(userScripts + "/") ? path.substr(userScripts.size() + 1) : path;
}

std::string Config::fullPath(const std::string& path) const
{
	return path.empty() || path[0] == '/' ? path : userScripts + "/" + path;
}

void Config::load()
{
	menuItems.clear();
	toolbarItems.clear();
	settings = { { "ADDEXTRALINETOOUTPUT", "0" }, { "COLORIZEOUTPUT", "-1" }, { "CUSTOMCONSOLEERRORCOLOR", "-1" }, { "DISABLEPOPUPWARNING", "0" },
		{ "OPENCONSOLEONERROR", "1" }, { "PREFERINSTALLEDPYTHON", "0" }, { "STARTUP", "LAZY" } };
	std::ifstream in(file());
	for (std::string line; std::getline(in, line);)
	{
		if (line.ends_with('\r'))
			line.pop_back();
		if (line.starts_with("ITEM/"))
			menuItems.push_back(fullPath(line.substr(5)));
		else if (line.starts_with("TOOLBAR/"))
		{
			const std::string rest = line.substr(8);
			const size_t end = rest.find(".py/"); // the names have separators too
			if (end == std::string::npos)
				toolbarItems.push_back({ fullPath(rest), {} });
			else
				toolbarItems.push_back({ fullPath(rest.substr(0, end + 3)), fullPath(rest.substr(end + 4)) });
		}
		else if (line.starts_with("SETTING/"))
			if (const size_t sep = line.find('/', 8); sep != std::string::npos)
				settings[line.substr(8, sep - 8)] = line.substr(sep + 1);
	}
}

bool Config::save() const
{
	std::ofstream out(file(), std::ios::trunc);
	for (const auto& i : menuItems)
		out << "ITEM/" << shortPath(i) << "\n";
	for (const auto& t : toolbarItems)
		out << "TOOLBAR/" << shortPath(t.script) << "/" << shortPath(t.icon) << "\n";
	for (const auto& [name, value] : settings)
		out << "SETTING/" << name << "/" << value << "\n";
	out.flush();
	return static_cast<bool>(out);
}

std::string Config::get(const std::string& name) const
{
	const auto it = settings.find(name);
	return it == settings.end() ? std::string() : it->second;
}

int Config::colour(const std::string& name) const
{
	const std::string s = get(name);
	return s.empty() || s[0] == '-' ? -1 : static_cast<int>(QString::fromStdString(s).toLongLong() & 0xffffff);
}

namespace
{
void fill(QTreeWidgetItem* parent, const QString& path)
{
	const QDir dir(path);
	for (const QFileInfo& f : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase))
	{
		if (f.fileName() == QLatin1String("__pycache__"))
			continue;
		auto* item = new QTreeWidgetItem(parent, { f.fileName() });
		fill(item, f.filePath());
	}
	for (const QFileInfo& f : dir.entryInfoList({ QStringLiteral("*.py") }, QDir::Files, QDir::Name | QDir::IgnoreCase))
		(new QTreeWidgetItem(parent, { f.fileName() }))->setData(0, Qt::UserRole, f.filePath());
}

class Dialog : public QDialog
{
public:
	explicit Dialog(QWidget* parent) : QDialog(parent)
	{
		setObjectName(QStringLiteral("PythonScriptConfiguration"));
		setWindowTitle(QStringLiteral("Python Script Configuration"));
		const Config& c = config();

		_machine = new QRadioButton(QStringLiteral("&Machine Scripts"));
		_machine->setObjectName(QStringLiteral("machine"));
		_user = new QRadioButton(QStringLiteral("&User Scripts"));
		_user->setObjectName(QStringLiteral("user"));
		_user->setChecked(true);
		_tree = new QTreeWidget;
		_tree->setObjectName(QStringLiteral("scripts"));
		_tree->setHeaderHidden(true);
		auto* left = new QVBoxLayout;
		left->addWidget(_machine);
		left->addWidget(_user);
		left->addWidget(_tree, 1);
		connect(_user, &QRadioButton::toggled, this, [this] { fillTree(); });

		const auto button = [this](const char* text, const char* name) {
			auto* b = new QPushButton(QString::fromUtf8(text), this);
			b->setObjectName(QString::fromLatin1(name));
			b->setAutoDefault(false);
			return b;
		};
		_menu = new QListWidget;
		_menu->setObjectName(QStringLiteral("menuItems"));
		_toolbar = new QTreeWidget;
		_toolbar->setObjectName(QStringLiteral("toolbarIcons"));
		_toolbar->setRootIsDecorated(false);
		_toolbar->setHeaderLabels({ QStringLiteral("Icon"), QStringLiteral("Script") });
		_toolbar->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
		auto *menuAdd = button("Add", "menuAdd"), *menuRemove = button("Remove", "menuRemove");
		auto *barAdd = button("Add", "toolbarAdd"), *barRemove = button("Remove", "toolbarRemove"), *barIcon = button("Set Icon...", "toolbarIcon");
		const auto group = [](const QString& title, QWidget* list, std::initializer_list<QWidget*> buttons) {
			auto* g = new QGroupBox(title);
			auto* row = new QHBoxLayout(g);
			auto* column = new QVBoxLayout;
			for (QWidget* b : buttons)
				column->addWidget(b);
			column->addStretch(1);
			row->addLayout(column);
			row->addWidget(list, 1);
			return g;
		};
		auto* right = new QVBoxLayout;
		right->addWidget(group(QStringLiteral("Menu items"), _menu, { menuAdd, menuRemove }), 1);
		right->addWidget(group(QStringLiteral("Toolbar icons"), _toolbar, { barAdd, barRemove, barIcon }), 1);
		right->addWidget(new QLabel(QStringLiteral("NotePadLX needs to be restarted for changes of the toolbar to take effect")));

		_startup = new QComboBox;
		_startup->setObjectName(QStringLiteral("initialisation"));
		_startup->addItems({ QStringLiteral("LAZY"), QStringLiteral("ATSTARTUP") });
		_startup->setCurrentText(QString::fromStdString(c.get("STARTUP")));
		const auto check = [&c](const char* text, const char* name, bool on) {
			auto* b = new QCheckBox(QString::fromUtf8(text));
			b->setObjectName(QString::fromLatin1(name));
			b->setChecked(on);
			return b;
		};
		_prefer = check("Prefer installed Python libraries", "preferInstalled", c.flag("PREFERINSTALLEDPYTHON"));
		_prefer->setToolTip(QStringLiteral("The folders of the scripts come after those of Python in sys.path"));
		_extraLine = check("Add extra line to output", "extraLine", c.flag("ADDEXTRALINETOOUTPUT"));
		_openOnError = check("Open console on error", "openOnError", c.flag("OPENCONSOLEONERROR"));
		_noWarning = check("Disable popup warning", "noWarning", c.flag("DISABLEPOPUPWARNING"));
		_outputColour = colourRow(check("Colorize output", "colourOutput", c.colour("COLORIZEOUTPUT") >= 0), c.colour("COLORIZEOUTPUT"), 0x008000, "outputColour");
		_errorColour = colourRow(check("Customize error color", "colourError", c.colour("CUSTOMCONSOLEERRORCOLOR") >= 0), c.colour("CUSTOMCONSOLEERRORCOLOR"), 0x0000fa, "errorColour");

		auto* options = new QGridLayout;
		auto* start = new QHBoxLayout;
		start->addWidget(new QLabel(QStringLiteral("Initialisation:")));
		start->addWidget(_startup, 1);
		options->addLayout(start, 0, 0);
		options->addWidget(_prefer, 1, 0);
		options->addWidget(_extraLine, 0, 1);
		options->addWidget(_openOnError, 1, 1);
		options->addWidget(_noWarning, 2, 0);
		options->addWidget(_outputColour.check, 0, 2);
		options->addWidget(_outputColour.button, 0, 3);
		options->addWidget(_errorColour.check, 1, 2);
		options->addWidget(_errorColour.button, 1, 3);

		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

		auto* top = new QHBoxLayout;
		top->addLayout(left, 2);
		top->addLayout(right, 3);
		auto* all = new QVBoxLayout(this);
		all->addLayout(top, 1);
		all->addLayout(options);
		all->addWidget(buttons);
		resize(820, 560);

		for (const auto& i : c.menuItems)
			addMenuItem(QString::fromStdString(i));
		for (const auto& t : c.toolbarItems)
			addToolbarItem(QString::fromStdString(t.script), QString::fromStdString(t.icon));
		fillTree();

		connect(menuAdd, &QPushButton::clicked, this, [this] { if (const QString s = selected(); !s.isEmpty()) addMenuItem(s); });
		connect(menuRemove, &QPushButton::clicked, this, [this] { delete _menu->currentItem(); });
		connect(barAdd, &QPushButton::clicked, this, [this] { if (const QString s = selected(); !s.isEmpty()) addToolbarItem(s, {}); });
		connect(barRemove, &QPushButton::clicked, this, [this] { delete _toolbar->currentItem(); });
		connect(barIcon, &QPushButton::clicked, this, [this] { setIcon(); });
		connect(_toolbar, &QTreeWidget::itemDoubleClicked, this, [this] { setIcon(); });
		connect(_tree, &QTreeWidget::itemDoubleClicked, this, [this] { if (const QString s = selected(); !s.isEmpty()) addMenuItem(s); });
	}

	void store() const
	{
		Config& c = config();
		c.menuItems.clear();
		for (int i = 0; i < _menu->count(); ++i)
			c.menuItems.push_back(_menu->item(i)->data(Qt::UserRole).toString().toStdString());
		c.toolbarItems.clear();
		for (int i = 0; i < _toolbar->topLevelItemCount(); ++i)
		{
			const QTreeWidgetItem* t = _toolbar->topLevelItem(i);
			c.toolbarItems.push_back({ t->data(1, Qt::UserRole).toString().toStdString(), t->data(0, Qt::UserRole).toString().toStdString() });
		}
		const auto set = [&c](const char* name, const QCheckBox* b) { c.settings[name] = b->isChecked() ? "1" : "0"; };
		c.settings["STARTUP"] = _startup->currentText().toStdString();
		set("PREFERINSTALLEDPYTHON", _prefer);
		set("ADDEXTRALINETOOUTPUT", _extraLine);
		set("OPENCONSOLEONERROR", _openOnError);
		set("DISABLEPOPUPWARNING", _noWarning);
		c.settings["COLORIZEOUTPUT"] = std::to_string(_outputColour.check->isChecked() ? _outputColour.value() : -1);
		c.settings["CUSTOMCONSOLEERRORCOLOR"] = std::to_string(_errorColour.check->isChecked() ? _errorColour.value() : -1);
	}

private:
	struct Colour
	{
		QCheckBox* check = nullptr;
		QPushButton* button = nullptr;
		int value() const { return button->property("colour").toInt(); }
	};
	Colour colourRow(QCheckBox* check, int value, int def, const char* name)
	{
		auto* b = new QPushButton;
		b->setObjectName(QString::fromLatin1(name));
		b->setAutoDefault(false);
		b->setEnabled(check->isChecked());
		const auto show = [b](int v) {
			b->setProperty("colour", v);
			QPixmap p(32, 14);
			p.fill(QColor(v & 255, v >> 8 & 255, v >> 16 & 255));
			b->setIcon(p);
			b->setIconSize(p.size());
		};
		show(value >= 0 ? value : def);
		connect(check, &QCheckBox::toggled, b, &QPushButton::setEnabled);
		connect(b, &QPushButton::clicked, this, [this, b, show] {
			const int v = b->property("colour").toInt();
			if (const QColor c = QColorDialog::getColor(QColor(v & 255, v >> 8 & 255, v >> 16 & 255), this); c.isValid())
				show(c.red() | c.green() << 8 | c.blue() << 16);
		});
		return { check, b };
	}
	void fillTree()
	{
		_tree->clear();
		fill(_tree->invisibleRootItem(), QString::fromStdString(_user->isChecked() ? config().userScripts : config().machineScripts));
	}
	QString selected() const { return _tree->currentItem() ? _tree->currentItem()->data(0, Qt::UserRole).toString() : QString(); }
	void addMenuItem(const QString& script)
	{
		auto* i = new QListWidgetItem(QFileInfo(script).completeBaseName(), _menu);
		i->setData(Qt::UserRole, script);
		i->setToolTip(script);
	}
	void addToolbarItem(const QString& script, const QString& icon)
	{
		auto* i = new QTreeWidgetItem(_toolbar, { QString(), QFileInfo(script).completeBaseName() });
		i->setData(1, Qt::UserRole, script);
		i->setToolTip(1, script);
		showIcon(i, icon);
	}
	static void showIcon(QTreeWidgetItem* i, const QString& icon)
	{
		i->setData(0, Qt::UserRole, icon);
		i->setIcon(0, icon.isEmpty() ? nplx::icon(QStringLiteral("script")) : QIcon(icon));
	}
	void setIcon()
	{
		QTreeWidgetItem* i = _toolbar->currentItem();
		if (!i)
			return;
		QString dir = i->data(0, Qt::UserRole).toString();
		if (dir.isEmpty())
			dir = QString::fromStdString(config().dir) + QStringLiteral("/icons");
		const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Set Icon"), dir,
			QStringLiteral("Icons (*.svg *.png *.ico *.bmp);;All Files (*)"));
		if (!f.isEmpty())
			showIcon(i, f);
	}

	QRadioButton* _machine;
	QRadioButton* _user;
	QTreeWidget* _tree;
	QListWidget* _menu;
	QTreeWidget* _toolbar;
	QComboBox* _startup;
	QCheckBox *_prefer, *_extraLine, *_openOnError, *_noWarning;
	Colour _outputColour, _errorColour;
};
}

bool showConfiguration(QWidget* parent)
{
	Dialog d(parent);
	if (d.exec() != QDialog::Accepted)
		return false;
	d.store();
	if (!config().save())
		nplx::messageBox("Python Script", "The configuration could not be saved.", true);
	return true;
}
}
