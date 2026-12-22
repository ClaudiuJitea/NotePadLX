// JavaScript Map Parser 4.2 - the structure of a JavaScript file in a docked tree, for NotePadLX (Linux).
// Copyright (C) 2016 by Oleksandr Boiko, MIT license (see LICENSE). https://github.com/megaboich/js-map-parser
//
// A rewrite in C++/Qt of upstream's C# plugin: the same menu (JavaScript Map Parser, About), the panel with its tree of
// functions and objects, start line numbers, comments as tool tips, colored marks, function search, syntax errors and
// Task List, the same options (menu of the panel and Settings dialog) under upstream's names. JsStructure.cpp parses.
//
// NPLX: upstream keeps its options in .NET's user.config: here they are in JsMapParserSettings.json in the plugins'
//       config folder, by the same names. JsMapParser.json (ShowToolWindow, ToolWindowVisible) is upstream's.
// NPLX: the document's text is parsed as it is in the editor (upstream reads the saved file again), also after a pause
//       in typing (upstream: only when the file is saved or activated).
// NPLX: a first color theme, "NotePadLX", follows the application's theme and is the default; upstream's Light, Dark and
//       Blue and the custom themes (same XML) can be chosen. Mark colors that the background would hide are adjusted.
// NPLX: left out: usage statistics, and the option for Visual Studio's error bar.
// NPLX: Hide Anonymous Functions acts at once (upstream asks to update the document).

#include "JsStructure.h"
#include "NplxPluginKit.h"
#include "NplxTheme.h"
#include "PluginDockingQt.h"

#include <QColorDialog>
#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>
#include <functional>
#include <map>
#include <optional>

using nplx::host;

namespace
{

constexpr int kShowPanel = 0;
constexpr int kAbout = 2;
constexpr int kItemCount = 3;
FuncItem g_items[kItemCount];

// ----------------------------------------------------------------------------------------------------------- themes

enum ThemeColor
{
	ControlBackground, ControlText, GridLines, LineNumbersText, HighlightBackground, HighlightInactiveBackground, HighlightInactiveText,
	HighlightText, MenuBackground, TabText, WindowBackground, WindowText, ThemeColorCount
};

struct ThemeColorName { const char* key; const char* label; };
constexpr ThemeColorName kThemeColors[ThemeColorCount] = {
	{ "ControlBackground", "Control Background" }, { "ControlText", "Control Text" }, { "GridLines", "Grid Lines" },
	{ "LineNumbersText", "Line Numbers Text" }, { "HighlightBackground", "Highlight Background" },
	{ "HighlightInactiveBackground", "Highlight Inactive Bkground" }, { "HighlightInactiveText", "Highlight Inactive Text" },
	{ "HighlightText", "Highlight Text" }, { "MenuBackground", "Menu Background" }, { "TabText", "Tab Text" },
	{ "WindowBackground", "Window Background" }, { "WindowText", "Window Text" } };

struct Theme
{
	QString name;
	bool predefined = false;
	bool application = false; // the colors of NotePadLX's own theme
	std::array<QColor, ThemeColorCount> colors;

	void readApplicationColors()
	{
		const QPalette p = QApplication::palette();
		colors = { p.color(QPalette::Window), p.color(QPalette::WindowText), p.color(QPalette::Mid), QColor(0x80, 0x80, 0x80),
			p.color(QPalette::Highlight), p.color(QPalette::Inactive, QPalette::Highlight), p.color(QPalette::Inactive, QPalette::HighlightedText),
			p.color(QPalette::HighlightedText), p.color(QPalette::Window), p.color(QPalette::WindowText), p.color(QPalette::Base), p.color(QPalette::Text) };
	}
};

void writeTheme(QXmlStreamWriter& xml, const Theme& t)
{
	xml.writeStartElement(QStringLiteral("theme"));
	xml.writeAttribute(QStringLiteral("Name"), t.name);
	xml.writeAttribute(QStringLiteral("Predefined"), t.predefined ? QStringLiteral("true") : QStringLiteral("false"));
	for (int i = 0; i < ThemeColorCount; ++i)
		xml.writeAttribute(QString::fromLatin1(kThemeColors[i].key), t.colors[static_cast<size_t>(i)].name());
	xml.writeEndElement();
}

// at a <theme>; nothing when an attribute is missing
std::optional<Theme> readTheme(const QXmlStreamReader& xml)
{
	const QXmlStreamAttributes a = xml.attributes();
	Theme t;
	t.name = a.value(QLatin1String("Name")).toString();
	t.predefined = a.value(QLatin1String("Predefined")).compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
	for (int i = 0; i < ThemeColorCount; ++i)
	{
		QString value = a.value(QLatin1String(kThemeColors[i].key)).toString();
		const QColor c(value.compare(QLatin1String("LightGrey"), Qt::CaseInsensitive) == 0 ? QStringLiteral("lightgray") : value);
		if (!c.isValid())
			return {};
		t.colors[static_cast<size_t>(i)] = c;
	}
	return t.name.isEmpty() ? std::nullopt : std::optional(t);
}

class ThemeProvider
{
public:
	explicit ThemeProvider(const QString& serialized)
	{
		QXmlStreamReader xml(serialized);
		while (!xml.atEnd())
		{
			xml.readNext();
			if (!xml.isStartElement())
				continue;
			if (xml.name() == QLatin1String("root"))
				current = xml.attributes().value(QLatin1String("Current")).toString();
			else if (xml.name() == QLatin1String("theme"))
				if (const auto t = readTheme(xml))
					themes.push_back(*t);
		}
		std::erase_if(themes, [](const Theme& t) { return t.name == QLatin1String("NotePadLX"); });
		if (themes.empty())
		{
			const auto add = [this](const char* name, std::array<const char*, ThemeColorCount> c) {
				Theme t;
				t.name = QString::fromLatin1(name);
				t.predefined = true;
				std::transform(c.begin(), c.end(), t.colors.begin(), [](const char* s) { return QColor(QLatin1String(s)); });
				themes.push_back(t);
			};
			add("Light", { "#efeff2", "#1e1e1e", "#f0f0f0", "#777777", "#3399ff", "#cccedb", "#1e1e1e", "#ffffff", "#e7e8ec", "#444444", "#f6f6f6", "#1e1e1e" });
			add("Dark", { "#2d2d30", "#f1f1f1", "#000000", "#777777", "#3399ff", "#3f3f46", "#f1f1f1", "#ffffff", "#1b1b1c", "#d0d0d0", "#252526", "#f1f1f1" });
			add("Blue", { "#293955", "#000000", "#f0f0f0", "#808080", "#3399ff", "#b4b4b4", "#000000", "#ffffff", "#e9ecee", "#ffffff", "#ffffff", "#000000" });
		}
		Theme application;
		application.name = QStringLiteral("NotePadLX");
		application.predefined = application.application = true;
		application.readApplicationColors();
		themes.insert(themes.begin(), application);
		if (!find(current))
			current = themes.front().name;
	}

	Theme* find(const QString& name)
	{
		const auto it = std::find_if(themes.begin(), themes.end(), [&](const Theme& t) { return t.name == name; });
		return it == themes.end() ? nullptr : &*it;
	}
	Theme& currentTheme() { return *find(current); }

	QString serialize()
	{
		QString s;
		QXmlStreamWriter xml(&s);
		xml.setAutoFormatting(true);
		xml.writeStartElement(QStringLiteral("root"));
		xml.writeAttribute(QStringLiteral("Current"), current);
		for (const Theme& t : themes)
			if (!t.application)
				writeTheme(xml, t);
		xml.writeEndElement();
		return s.trimmed();
	}

	std::vector<Theme> themes;
	QString current;
};

// a color readable on the background: the same hue, lighter or darker
QColor readable(QColor c, const QColor& background)
{
	const auto luma = [](const QColor& x) { return (x.red() * 299 + x.green() * 587 + x.blue() * 114) / 1000; };
	const bool dark = luma(background) < 128;
	for (int i = 0; i < 20 && std::abs(luma(c) - luma(background)) < 90; ++i)
		c = QColor::fromHsl(c.hslHue(), c.hslSaturation(), std::clamp(c.lightness() + (dark ? 12 : -12), 0, 255));
	return c;
}

// --------------------------------------------------------------------------------------------------------- settings

struct Options
{
	bool showToolWindow = false;    // JsMapParser.json
	bool toolWindowVisible = false;

	js::ParserSettings parser;
	QStringList extensions { "js", "html", "htm" };
	int maxParametersLengthInFunctionChain = 25;
	bool sorting = false, showLineNumbers = true, filterByMarks = false, trackActiveItem = true, autoExpandAll = true;
	bool toDoListCollapsed = false;
	int toDoListLastHeight = 200;
	QString treeFont; // QFont::toString, empty: the panel's
	std::array<QString, 5> markColors { "Blue", "Green", "Orange", "Red", "Black" };
	QString themes;
	std::map<QString, std::map<QString, QString>> marks; // file -> node text -> mark

	static QString file(const char* name) { return QString::fromStdString(host().pluginsConfigDir()) + '/' + QLatin1String(name); }

	static QJsonObject read(const char* name)
	{
		QFile f(file(name));
		return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
	}
	static void write(const char* name, const QJsonObject& o)
	{
		QFile f(file(name));
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			f.write(QJsonDocument(o).toJson());
	}
	static QStringList list(const QJsonObject& o, const char* key, const QStringList& def)
	{
		if (!o.value(QLatin1String(key)).isArray())
			return def;
		QStringList r;
		for (const QJsonValue& v : o.value(QLatin1String(key)).toArray())
			r += v.toString();
		return r;
	}

	Options()
	{
		// upstream's defaults (Settings.settings), where they are not the parser's
		parser.scriptStripExtensions = QStringList { "html", "htm" };
		parser.fixAspNetTags = parser.fixRazorSyntax = false;
		parser.toDoKeywords = QStringList { "TODO:", "To Do:" };
	}

	void load()
	{
		const QJsonObject w = read("JsMapParser.json");
		showToolWindow = w.value(QLatin1String("ShowToolWindow")).toBool();
		toolWindowVisible = w.value(QLatin1String("ToolWindowVisible")).toBool();
		const QJsonObject o = read("JsMapParserSettings.json");
		const auto flag = [&](const char* key, bool& v) { v = o.value(QLatin1String(key)).toBool(v); };
		const auto number = [&](const char* key, int& v) { v = o.value(QLatin1String(key)).toInt(v); };
		flag("SortingEnabled", sorting);
		flag("ShowLineNumbersEnabled", showLineNumbers);
		flag("FilterByMarksEnabled", filterByMarks);
		flag("TrackActiveItem", trackActiveItem);
		flag("AutoExpandAll", autoExpandAll);
		flag("HideAnonymousFunctions", parser.hideAnonymousFunctions);
		flag("ToDoListCollapsed", toDoListCollapsed);
		flag("ScriptStripEnabled", parser.scriptStripEnabled);
		flag("FixAspNetTags", parser.fixAspNetTags);
		flag("FixRazorSyntax", parser.fixRazorSyntax);
		number("ToDoListLastHeight", toDoListLastHeight);
		number("MaxParametersLength", parser.maxParametersLength);
		number("MaxParametersLengthInFunctionChain", maxParametersLengthInFunctionChain);
		extensions = list(o, "Extensions", extensions);
		parser.scriptStripExtensions = list(o, "ScriptStripExtensions", parser.scriptStripExtensions);
		parser.fixAspNetTagsExtensions = list(o, "FixAspNetTagsExtensions", QStringList { "asp", "aspx", "ascx", "master" });
		parser.fixRazorSyntaxExtensions = list(o, "FixRazorSyntaxExtensions", parser.fixRazorSyntaxExtensions);
		parser.toDoKeywords = list(o, "ToDoKeywords", parser.toDoKeywords);
		treeFont = o.value(QLatin1String("TreeFont")).toString();
		themes = o.value(QLatin1String("ThemeSettingsSerialized")).toString();
		for (size_t i = 0; i < markColors.size(); ++i)
			markColors[i] = o.value(QStringLiteral("taggedFunction%1Color").arg(i + 2)).toString(markColors[i]);
		const QJsonObject files = o.value(QLatin1String("FileSpecificData")).toObject();
		for (auto f = files.begin(); f != files.end(); ++f)
		{
			const QJsonObject m = f.value().toObject().value(QLatin1String("Marks")).toObject();
			for (auto it = m.begin(); it != m.end(); ++it)
				marks[f.key()][it.key()] = it.value().toString();
		}
	}

	void save() const
	{
		QJsonObject o { { "SortingEnabled", sorting }, { "ShowLineNumbersEnabled", showLineNumbers }, { "FilterByMarksEnabled", filterByMarks },
			{ "TrackActiveItem", trackActiveItem }, { "AutoExpandAll", autoExpandAll }, { "HideAnonymousFunctions", parser.hideAnonymousFunctions },
			{ "ToDoListCollapsed", toDoListCollapsed }, { "ToDoListLastHeight", toDoListLastHeight }, { "ScriptStripEnabled", parser.scriptStripEnabled },
			{ "FixAspNetTags", parser.fixAspNetTags }, { "FixRazorSyntax", parser.fixRazorSyntax }, { "MaxParametersLength", parser.maxParametersLength },
			{ "MaxParametersLengthInFunctionChain", maxParametersLengthInFunctionChain }, { "Extensions", QJsonArray::fromStringList(extensions) },
			{ "ScriptStripExtensions", QJsonArray::fromStringList(parser.scriptStripExtensions) },
			{ "FixAspNetTagsExtensions", QJsonArray::fromStringList(parser.fixAspNetTagsExtensions) },
			{ "FixRazorSyntaxExtensions", QJsonArray::fromStringList(parser.fixRazorSyntaxExtensions) },
			{ "ToDoKeywords", QJsonArray::fromStringList(parser.toDoKeywords) }, { "TreeFont", treeFont }, { "ThemeSettingsSerialized", themes } };
		for (size_t i = 0; i < markColors.size(); ++i)
			o.insert(QStringLiteral("taggedFunction%1Color").arg(i + 2), markColors[i]);
		QJsonObject files;
		for (const auto& [name, m] : marks)
		{
			QJsonObject nodes;
			for (const auto& [node, mark] : m)
				nodes.insert(node, mark);
			if (!nodes.isEmpty())
				files.insert(name, QJsonObject { { "Marks", nodes } });
		}
		o.insert(QStringLiteral("FileSpecificData"), files);
		write("JsMapParserSettings.json", o);
	}
	void saveWindow() const { write("JsMapParser.json", { { "ShowToolWindow", showToolWindow }, { "ToolWindowVisible", toolWindowVisible } }); }
};

Options& options()
{
	static Options o;
	return o;
}

// ------------------------------------------------------------------------------------------------- settings dialogs

class ColorButton : public QPushButton
{
public:
	explicit ColorButton(const QColor& c, QWidget* parent = nullptr) : QPushButton(parent), _color(c)
	{
		show();
		connect(this, &QPushButton::clicked, this, [this] {
			const QColor chosen = QColorDialog::getColor(_color, this);
			if (chosen.isValid())
				setColor(chosen);
		});
	}
	QColor color() const { return _color; }
	void setColor(const QColor& c)
	{
		_color = c;
		show();
		if (changed)
			changed();
	}
	std::function<void()> changed;

private:
	void show()
	{
		QPixmap p(32, 14);
		p.fill(_color);
		setIcon(p);
		setIconSize(p.size());
		setText(_color.name());
	}
	QColor _color;
};

class ThemeEditor : public QDialog
{
public:
	ThemeEditor(const Theme& theme, ThemeProvider& provider, QWidget* parent) : QDialog(parent), result(theme)
	{
		setObjectName(QStringLiteral("JsMapParserThemeEditor"));
		setWindowTitle(QStringLiteral("Theme Editor"));
		auto* name = new QLineEdit(theme.name);
		name->setObjectName(QStringLiteral("name"));
		auto* form = new QFormLayout;
		form->addRow(QStringLiteral("Theme Name:"), name);
		auto* group = new QGroupBox(QStringLiteral("Colors"));
		auto* colorForm = new QFormLayout(group);
		for (int i = 0; i < ThemeColorCount; ++i)
		{
			_buttons[static_cast<size_t>(i)] = new ColorButton(theme.colors[static_cast<size_t>(i)]);
			colorForm->addRow(QString::fromLatin1(kThemeColors[i].label), _buttons[static_cast<size_t>(i)]);
		}
		auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		auto* exportButton = box->addButton(QStringLiteral("Export"), QDialogButtonBox::ActionRole);
		auto* importButton = box->addButton(QStringLiteral("Import"), QDialogButtonBox::ActionRole);
		auto* layout = new QVBoxLayout(this);
		layout->addLayout(form);
		layout->addWidget(group);
		layout->addWidget(box);
		connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
		connect(box, &QDialogButtonBox::accepted, this, [this, name, &provider] {
			const QString newName = name->text().trimmed();
			for (const Theme& t : provider.themes)
				if (t.name.compare(newName, Qt::CaseInsensitive) == 0 && t.name != result.name)
				{
					nplx::messageBox("ERROR", "Name '" + newName.toStdString() + "' is already used", true);
					return;
				}
			if (newName.isEmpty())
				return;
			result = edited();
			result.name = newName;
			accept();
		});
		connect(exportButton, &QPushButton::clicked, this, [this, name] {
			const QString path = QFileDialog::getSaveFileName(this, {}, name->text() + QStringLiteral(".xml"), QStringLiteral("XML (*.xml);;All files (*)"));
			if (path.isEmpty())
				return;
			QFile f(path);
			if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			{
				nplx::messageBox("ERROR", f.errorString().toStdString(), true);
				return;
			}
			QXmlStreamWriter xml(&f);
			Theme t = edited();
			t.name = name->text();
			writeTheme(xml, t);
		});
		connect(importButton, &QPushButton::clicked, this, [this, name] {
			const QString path = QFileDialog::getOpenFileName(this, {}, {}, QStringLiteral("XML (*.xml);;All files (*)"));
			if (path.isEmpty())
				return;
			QFile f(path);
			std::optional<Theme> t;
			if (f.open(QIODevice::ReadOnly))
			{
				QXmlStreamReader xml(&f);
				if (xml.readNextStartElement())
					t = readTheme(xml);
			}
			if (!t)
			{
				nplx::messageBox("ERROR", "This is not a color theme of JavaScript Map Parser.", true);
				return;
			}
			name->setText(t->name);
			for (size_t i = 0; i < _buttons.size(); ++i)
				_buttons[i]->setColor(t->colors[i]);
		});
	}

	Theme result;

private:
	Theme edited() const
	{
		Theme t = result;
		for (size_t i = 0; i < _buttons.size(); ++i)
			t.colors[i] = _buttons[i]->color();
		return t;
	}
	std::array<ColorButton*, ThemeColorCount> _buttons {};
};

class SettingsDialog : public QDialog
{
public:
	SettingsDialog(const QFont& defaultFont, QWidget* parent) : QDialog(parent), _themes(options().themes)
	{
		const Options& o = options();
		setObjectName(QStringLiteral("JsMapParserSettings"));
		setWindowTitle(QStringLiteral("JavaScript Map Parser Settings"));
		auto* tabs = new QTabWidget;
		const auto page = [&](const char* title) {
			auto* w = new QWidget;
			tabs->addTab(w, QString::fromLatin1(title));
			return new QFormLayout(w);
		};
		const auto check = [](const QString& text, bool value, const char* name) {
			auto* c = new QCheckBox(text);
			c->setObjectName(QLatin1String(name));
			c->setChecked(value);
			return c;
		};
		const auto edit = [](const QString& text, const char* name) {
			auto* e = new QLineEdit(text);
			e->setObjectName(QLatin1String(name));
			return e;
		};

		QFormLayout* general = page("General");
		auto* extensions = edit(o.extensions.join(' '), "Extensions");
		general->addRow(new QLabel(QStringLiteral("Extensions for parsing (If list is empty then all file types will be processed):")));
		general->addRow(extensions);
		auto* track = check(QStringLiteral("Automatically track active function in tree"), o.trackActiveItem, "TrackActiveItem");
		general->addRow(track);
		auto* strip = check(QStringLiteral("Process code only in <script>...<script type=\"text/javascript\"> blocks"), o.parser.scriptStripEnabled, "ScriptStripEnabled");
		auto* stripExtensions = edit(o.parser.scriptStripExtensions.join(' '), "ScriptStripExtensions");
		general->addRow(strip);
		general->addRow(QStringLiteral("Extensions:"), stripExtensions);

		QFormLayout* ui = page("UI");
		auto* fontButton = new QPushButton;
		QFont font = defaultFont;
		if (!o.treeFont.isEmpty())
			font.fromString(o.treeFont);
		ui->addRow(QStringLiteral("Tree font:"), fontButton);
		auto* group = new QGroupBox(QStringLiteral("Text style of marked items in tree"));
		auto* marks = new QFormLayout(group);
		std::array<ColorButton*, 5> colors {};
		std::array<QLabel*, 5> labels {};
		for (size_t i = 0; i < colors.size(); ++i)
		{
			labels[i] = new QLabel(QStringLiteral("taggedFunction()"));
			colors[i] = new ColorButton(QColor(o.markColors[i]));
			QLabel* label = labels[i];
			ColorButton* button = colors[i];
			button->changed = [label, button] { label->setStyleSheet(nplx::textColorSheet(readable(button->color(), QApplication::palette().color(QPalette::Window)))); };
			button->changed();
			marks->addRow(labels[i], colors[i]);
		}
		ui->addRow(group);
		const auto showFont = [=](const QFont& f) {
			fontButton->setText(QStringLiteral("%1 (%2)").arg(f.family()).arg(f.pointSizeF()));
			for (QLabel* l : labels)
				l->setFont(f);
		};
		showFont(font);
		auto chosenFont = std::make_shared<QFont>(font);
		auto fontChanged = std::make_shared<bool>(false);
		connect(fontButton, &QPushButton::clicked, this, [=, this] {
			bool ok = false;
			const QFont f = QFontDialog::getFont(&ok, *chosenFont, this);
			if (!ok)
				return;
			*chosenFont = f;
			*fontChanged = true;
			showFont(f);
		});
		_themePicker = new QComboBox;
		_themePicker->setObjectName(QStringLiteral("Theme"));
		auto* add = new QPushButton(QStringLiteral("Add"));
		_edit = new QPushButton(QStringLiteral("Edit"));
		_remove = new QPushButton(QStringLiteral("Remove"));
		add->setObjectName(QStringLiteral("AddTheme"));
		_edit->setObjectName(QStringLiteral("EditTheme"));
		_remove->setObjectName(QStringLiteral("RemoveTheme"));
		auto* themeRow = new QHBoxLayout;
		themeRow->addWidget(_themePicker, 1);
		themeRow->addWidget(add);
		themeRow->addWidget(_edit);
		themeRow->addWidget(_remove);
		ui->addRow(QStringLiteral("Color theme:"), themeRow);
		connect(_themePicker, &QComboBox::currentTextChanged, this, [this](const QString& name) {
			if (_filling || !_themes.find(name))
				return;
			_themes.current = name;
			_edit->setEnabled(!_themes.currentTheme().predefined);
			_remove->setEnabled(!_themes.currentTheme().predefined);
		});
		connect(add, &QPushButton::clicked, this, [this] {
			Theme t = _themes.currentTheme();
			t.predefined = t.application = false;
			t.name = QStringLiteral("New theme");
			for (int n = 2; _themes.find(t.name); ++n)
				t.name = QStringLiteral("New theme %1").arg(n);
			_themes.themes.push_back(t);
			_themes.current = t.name;
			fillThemes();
		});
		connect(_edit, &QPushButton::clicked, this, [this] {
			ThemeEditor editor(_themes.currentTheme(), _themes, this);
			if (editor.exec() != QDialog::Accepted)
				return;
			_themes.currentTheme() = editor.result;
			_themes.current = editor.result.name;
			fillThemes();
		});
		connect(_remove, &QPushButton::clicked, this, [this] {
			std::erase_if(_themes.themes, [this](const Theme& t) { return t.name == _themes.current && !t.predefined; });
			_themes.current = _themes.themes.front().name;
			fillThemes();
		});
		fillThemes();

		QFormLayout* advanced = page("Advanced");
		auto* length = new QSpinBox;
		length->setObjectName(QStringLiteral("MaxParametersLength"));
		length->setRange(0, 1000);
		length->setValue(o.parser.maxParametersLength);
		auto* chain = new QSpinBox;
		chain->setRange(0, 1000);
		chain->setValue(o.maxParametersLengthInFunctionChain);
		advanced->addRow(QStringLiteral("Max. Parameters Length:"), length);
		advanced->addRow(QStringLiteral("Max. Parameters Length In Function Chain:"), chain);
		auto* asp = check(QStringLiteral("Process Asp.Net blocks <%...%> to be correct script"), o.parser.fixAspNetTags, "FixAspNetTags");
		auto* aspExtensions = edit(o.parser.fixAspNetTagsExtensions.join(' '), "FixAspNetTagsExtensions");
		advanced->addRow(asp);
		advanced->addRow(QStringLiteral("Extensions:"), aspExtensions);
		auto* razor = check(QStringLiteral("Process Razor syntax to be correct script"), o.parser.fixRazorSyntax, "FixRazorSyntax");
		auto* razorExtensions = edit(o.parser.fixRazorSyntaxExtensions.join(' '), "FixRazorSyntaxExtensions");
		advanced->addRow(razor);
		advanced->addRow(QStringLiteral("Extensions:"), razorExtensions);
		auto* todo = edit(o.parser.toDoKeywords.join(QStringLiteral(", ")), "ToDoKeywords");
		advanced->addRow(new QLabel(QStringLiteral("Keywords for Task List (separated by comma):")));
		advanced->addRow(todo);
		for (const auto& [box, field] : { std::pair(strip, stripExtensions), std::pair(asp, aspExtensions), std::pair(razor, razorExtensions) })
		{
			field->setEnabled(box->isChecked());
			connect(box, &QCheckBox::toggled, field, &QWidget::setEnabled);
		}

		auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		auto* layout = new QVBoxLayout(this);
		layout->addWidget(tabs);
		layout->addWidget(box);
		connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
		connect(box, &QDialogButtonBox::accepted, this, [=, this] {
			const auto words = [](const QLineEdit* e) {
				QStringList list = e->text().toLower().split(QRegularExpression(QStringLiteral("[ ,;]")), Qt::SkipEmptyParts);
				for (QString& s : list)
					s.remove('.');
				return list;
			};
			Options& to = options();
			to.trackActiveItem = track->isChecked();
			to.extensions = words(extensions);
			to.parser.scriptStripEnabled = strip->isChecked();
			to.parser.scriptStripExtensions = words(stripExtensions);
			if (*fontChanged)
				to.treeFont = chosenFont->toString();
			for (size_t i = 0; i < colors.size(); ++i)
				if (colors[i]->color() != QColor(to.markColors[i]))
					to.markColors[i] = colors[i]->color().name();
			to.parser.maxParametersLength = length->value();
			to.maxParametersLengthInFunctionChain = chain->value();
			to.parser.fixAspNetTags = asp->isChecked();
			to.parser.fixAspNetTagsExtensions = words(aspExtensions);
			to.parser.fixRazorSyntax = razor->isChecked();
			to.parser.fixRazorSyntaxExtensions = words(razorExtensions);
			to.parser.toDoKeywords.clear();
			for (const QString& k : todo->text().split(QRegularExpression(QStringLiteral("[,;]"))))
				if (!k.trimmed().isEmpty())
					to.parser.toDoKeywords += k.trimmed();
			to.themes = _themes.serialize();
			to.save();
			accept();
		});
	}

private:
	void fillThemes()
	{
		_filling = true;
		_themePicker->clear();
		for (const Theme& t : _themes.themes)
			_themePicker->addItem(t.name);
		_filling = false;
		_themePicker->setCurrentText(_themes.current);
		_edit->setEnabled(!_themes.currentTheme().predefined);
		_remove->setEnabled(!_themes.currentTheme().predefined);
	}

	ThemeProvider _themes;
	QComboBox* _themePicker {};
	QPushButton* _edit {};
	QPushButton* _remove {};
	bool _filling = false;
};

// ----------------------------------------------------------------------------------------------------------- editor

void goTo(int line, int column)
{
	const LRESULT lineStart = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(std::max(line - 1, 0)));
	const LRESULT lineEnd = host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(std::max(line - 1, 0)));
	LRESULT pos = host().sci(SCI_POSITIONRELATIVECODEUNITS, static_cast<WPARAM>(lineStart), column);
	if ((pos == 0 && lineStart > 0) || pos > lineEnd)
		pos = lineStart;
	host().sci(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<WPARAM>(std::max(line - 1, 0)));
	host().sci(SCI_GOTOPOS, static_cast<WPARAM>(pos));
	host().sci(SCI_GRABFOCUS);
}

// ------------------------------------------------------------------------------------------------------------ panel

constexpr int kNodeRole = Qt::UserRole;     // the index in Panel::_nodes
constexpr int kMarkRole = Qt::UserRole + 1; // "B", "G", "O", "R" or "S"

QPixmap markPixmap(QChar mark, const std::array<QColor, 5>& colors)
{
	QPixmap p(32, 32);
	p.setDevicePixelRatio(2);
	p.fill(Qt::transparent);
	QPainter g(&p);
	g.setRenderHint(QPainter::Antialiasing);
	if (mark == 'S')
	{
		QPolygonF star;
		for (int i = 0; i < 10; ++i)
		{
			const double r = i % 2 ? 3 : 7;
			const double a = -M_PI / 2 + i * M_PI / 5;
			star << QPointF(8 + r * std::cos(a), 8.5 + r * std::sin(a));
		}
		g.setPen(QPen(QColor(0xb8, 0x86, 0x0b), 1));
		g.setBrush(QColor(0xff, 0xd7, 0x00));
		g.drawPolygon(star);
		return p;
	}
	const QColor c = colors[static_cast<size_t>(std::max<qsizetype>(0, QStringLiteral("BGOR").indexOf(mark)))];
	g.setPen(QPen(QColor(0x88, 0x88, 0x88), 1.5));
	g.drawLine(QPointF(4, 2), QPointF(4, 14));
	g.setPen(Qt::NoPen);
	g.setBrush(c);
	g.drawPolygon(QPolygonF({ { 5, 2.5 }, { 13.5, 5.5 }, { 5, 9 } }));
	return p;
}

QPixmap typePixmap(js::NodeType type, const QColor& text)
{
	QPixmap p(32, 32);
	p.setDevicePixelRatio(2);
	p.fill(Qt::transparent);
	QPainter g(&p);
	QFont f = QApplication::font();
	f.setPixelSize(11);
	f.setBold(true);
	g.setFont(f);
	g.setPen(text);
	g.drawText(QRectF(0, 0, 16, 16), Qt::AlignCenter, type == js::NodeType::Object ? QStringLiteral("{}") : QStringLiteral("()"));
	return p;
}

class Tree : public QTreeWidget
{
public:
	using QTreeWidget::QTreeWidget;
	std::function<void()> entered;

protected:
	void keyPressEvent(QKeyEvent* e) override
	{
		if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && entered)
			entered();
		else
			QTreeWidget::keyPressEvent(e);
	}
};

class Panel;

// the start lines of the visible nodes, left of the tree
class LineNumbers : public QWidget
{
public:
	LineNumbers(Panel* panel) : _panel(panel) { setObjectName(QStringLiteral("JsMapParserLines")); }

protected:
	void paintEvent(QPaintEvent*) override;

private:
	Panel* _panel;
};

class Panel : public QWidget
{
public:
	Panel()
	{
		setObjectName(QStringLiteral("JsMapParserPanel"));
		setWindowTitle(QStringLiteral("JavaScript Map Parser"));
		setAutoFillBackground(true);
		Options& o = options();

		_menuButton = new QToolButton;
		_menuButton->setObjectName(QStringLiteral("options"));
		_menuButton->setText(QStringLiteral("☰"));
		_menuButton->setToolTip(QStringLiteral("Options"));
		_menuButton->setPopupMode(QToolButton::InstantPopup);
		_menuButton->setAutoRaise(true);
		auto* menu = new QMenu(_menuButton);
		const auto flag = [&](const char* text, bool& value) {
			QAction* a = menu->addAction(QString::fromLatin1(text));
			a->setCheckable(true);
			a->setChecked(value);
			connect(a, &QAction::triggered, this, [this, &value](bool on) {
				value = on;
				options().save();
				if (&value == &options().parser.hideAnonymousFunctions)
					parse(true);
				else
					refresh();
			});
		};
		flag("Expand All By Default", o.autoExpandAll);
		menu->addAction(QStringLiteral("Expand All Nodes"), this, [this] { tree->expandAll(); });
		menu->addAction(QStringLiteral("Collapse All Nodes"), this, [this] { tree->collapseAll(); });
		menu->addSeparator();
		flag("Sort Items Alphabetically", o.sorting);
		flag("Show Line Numbers", o.showLineNumbers);
		flag("Filter By Marks", o.filterByMarks);
		flag("Hide Anonymous Functions", o.parser.hideAnonymousFunctions);
		menu->addSeparator();
		menu->addAction(QStringLiteral("Settings..."), this, [this] {
			SettingsDialog dialog(font(), this);
			if (dialog.exec() == QDialog::Accepted)
			{
				applySettings();
				parse(true);
			}
		});
		_menuButton->setMenu(menu);
		auto* find = new QToolButton;
		find->setObjectName(QStringLiteral("find"));
		find->setText(QStringLiteral("Find function"));
		find->setAutoRaise(true);
		connect(find, &QToolButton::clicked, this, [this] { this->find(); });
		errors = new QToolButton;
		errors->setObjectName(QStringLiteral("errors"));
		errors->setText(QStringLiteral("⚠ Errors"));
		errors->setPopupMode(QToolButton::InstantPopup);
		errors->setAutoRaise(true);
		errors->setMenu(new QMenu(errors));
		errors->hide();
		auto* bar = new QHBoxLayout;
		bar->setContentsMargins(2, 2, 2, 0);
		bar->addWidget(_menuButton);
		bar->addWidget(find);
		bar->addWidget(errors);
		bar->addStretch();

		tree = new Tree;
		tree->setObjectName(QStringLiteral("JsMapParserTree"));
		tree->setHeaderHidden(true);
		tree->setIndentation(14);
		tree->setExpandsOnDoubleClick(false);
		tree->setFrameShape(QFrame::NoFrame);
		tree->setUniformRowHeights(true);
		tree->setContextMenuPolicy(Qt::CustomContextMenu);
		tree->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
		tree->header()->setStretchLastSection(false);
		tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
		tree->entered = [this] { goToNode(tree->currentItem()); };
		connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i) { goToNode(i); });
		connect(tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
			if (QTreeWidgetItem* i = tree->itemAt(p))
			{
				tree->setCurrentItem(i);
				if (QMenu* m = markMenu(i))
				{
					m->setAttribute(Qt::WA_DeleteOnClose);
					m->popup(tree->viewport()->mapToGlobal(p));
				}
			}
		});
		const auto expansion = [this](QTreeWidgetItem* i, bool on) {
			if (!_filling)
				_expanded[_file][key(i)] = on;
			_lines->update();
		};
		connect(tree, &QTreeWidget::itemExpanded, this, [expansion](QTreeWidgetItem* i) { expansion(i, true); });
		connect(tree, &QTreeWidget::itemCollapsed, this, [expansion](QTreeWidgetItem* i) { expansion(i, false); });
		connect(tree->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { _lines->update(); });

		_lines = new LineNumbers(this);
		auto* top = new QWidget;
		auto* topLayout = new QHBoxLayout(top);
		topLayout->setContentsMargins(0, 0, 0, 0);
		topLayout->setSpacing(0);
		topLayout->addWidget(_lines);
		topLayout->addWidget(tree, 1);

		_taskPanel = new QWidget;
		_toggle = new QToolButton;
		_toggle->setObjectName(QStringLiteral("toggleTasks"));
		_toggle->setAutoRaise(true);
		_toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		connect(_toggle, &QToolButton::clicked, this, [this] {
			Options& opt = options();
			if (!opt.toDoListCollapsed)
				opt.toDoListLastHeight = std::max(60, _splitter->sizes().value(1));
			opt.toDoListCollapsed = !opt.toDoListCollapsed;
			showTasks();
		});
		tasks = new QTreeWidget;
		tasks->setObjectName(QStringLiteral("JsMapParserTasks"));
		tasks->setFrameShape(QFrame::NoFrame);
		tasks->setHeaderHidden(true);
		tasks->setRootIsDecorated(false);
		tasks->setColumnCount(3);
		tasks->header()->setStretchLastSection(false);
		tasks->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
		tasks->header()->setSectionResizeMode(1, QHeaderView::Stretch);
		connect(tasks, &QTreeWidget::itemClicked, this, [](QTreeWidgetItem* i) { goTo(i->text(2).toInt(), 0); });
		auto* taskLayout = new QVBoxLayout(_taskPanel);
		taskLayout->setContentsMargins(0, 0, 0, 0);
		taskLayout->setSpacing(0);
		taskLayout->addWidget(_toggle);
		taskLayout->addWidget(tasks, 1);
		_taskPanel->hide();

		_splitter = new QSplitter(Qt::Vertical);
		_splitter->addWidget(top);
		_splitter->addWidget(_taskPanel);
		_splitter->setStretchFactor(0, 1);
		_splitter->setChildrenCollapsible(false);
		connect(_splitter, &QSplitter::splitterMoved, this, [this] {
			if (!options().toDoListCollapsed)
				options().toDoListLastHeight = _splitter->sizes().value(1);
		});
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(2);
		layout->addLayout(bar);
		layout->addWidget(_splitter, 1);

		_typing.setSingleShot(true);
		_typing.setInterval(600);
		connect(&_typing, &QTimer::timeout, this, [this] { parse(); });
		applySettings();
	}

	Tree* tree {};
	QTreeWidget* tasks {};
	QToolButton* errors {};

	const Theme& theme() const { return _theme; }

	void applySettings()
	{
		if (_applying)
			return;
		_applying = true;
		ThemeProvider themes(options().themes);
		_theme = themes.currentTheme();
		QFont f = font();
		if (!options().treeFont.isEmpty())
			f.fromString(options().treeFont);
		tree->setFont(f);
		tasks->setFont(f);
		const auto name = [this](ThemeColor c) { return _theme.colors[static_cast<size_t>(c)].name(); };
		if (_theme.application)
			setStyleSheet({}); // the application's own style
		else
			setStyleSheet(QStringLiteral("#JsMapParserPanel { background: %1; color: %2; } QToolButton { background: %3; color: %4; }"
				"QTreeWidget { background: %5; color: %6; } QTreeWidget::item:selected:active { background: %7; color: %8; }"
				"QTreeWidget::item:selected:!active { background: %9; color: %10; }")
				.arg(name(ControlBackground), name(ControlText), name(MenuBackground), readable(_theme.colors[TabText], _theme.colors[MenuBackground]).name(), name(WindowBackground),
					name(WindowText), name(HighlightBackground), name(HighlightText), name(HighlightInactiveBackground)).arg(name(HighlightInactiveText)));
		_applying = false;
		refresh();
	}

	// parses the current document; the tree stays when its text did not change
	void parse(bool force = false)
	{
		_typing.stop();
		const QString file = QString::fromStdString(host().currentPath());
		if (!processed(file))
		{
			clear();
			return;
		}
		const std::string text = host().text();
		if (!force && file == _file && text == _text)
			return;
		_file = file;
		_text = text;
		_result = js::parse(QString::fromStdString(text), file, options().parser);
		refresh();
	}

	void typed()
	{
		if (!_file.isEmpty())
			_typing.start();
	}

	void clear()
	{
		_file.clear();
		_text.clear();
		_result = {};
		refresh();
	}

	// the deepest node around the caret
	void track()
	{
		if (!options().trackActiveItem || _file.isEmpty() || _nodes.empty() || tree->hasFocus() || _file != QString::fromStdString(host().currentPath()))
			return;
		const LRESULT pos = host().sci(SCI_GETCURRENTPOS);
		const LRESULT line0 = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos));
		const int line = static_cast<int>(line0) + 1;
		const int column = static_cast<int>(host().sci(SCI_COUNTCODEUNITS, static_cast<WPARAM>(host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line0))), pos));
		QTreeWidgetItem* best = nullptr;
		int bestLevel = -1;
		const std::function<void(QTreeWidgetItem*, int)> scan = [&](QTreeWidgetItem* i, int level) {
			const js::CodeNode& n = *_nodes[static_cast<size_t>(i->data(0, kNodeRole).toInt())];
			const bool inside = n.startLine <= line && line <= n.endLine && (n.startLine != n.endLine || (n.startColumn <= column && column <= n.endColumn));
			if (inside && level >= bestLevel)
			{
				best = i;
				bestLevel = level;
			}
			for (int c = 0; c < i->childCount(); ++c)
				scan(i->child(c), level + 1);
		};
		for (int i = 0; i < tree->topLevelItemCount(); ++i)
			scan(tree->topLevelItem(i), 0);
		if (best && best != tree->currentItem())
			tree->setCurrentItem(best);
	}

	void refresh()
	{
		_filling = true;
		tree->clear();
		_nodes.clear();
		_icons = { typePixmap(js::NodeType::Object, _theme.colors[WindowText]), typePixmap(js::NodeType::AnonymousFunction, _theme.colors[WindowText]) };
		fill(_result.root, tree->invisibleRootItem());
		if (options().filterByMarks)
			hideUnmarked(tree->invisibleRootItem());
		_filling = false;

		int last = 0;
		for (const js::CodeNode* n : _nodes)
			last = std::max(last, n->startLine);
		_lines->setFixedWidth(QFontMetrics(tree->font()).horizontalAdvance(QString::number(last)) + 6);
		_lines->setVisible(options().showLineNumbers);
		_lines->update();

		errors->menu()->clear();
		for (const js::Error& e : _result.errors)
			errors->menu()->addAction(js::splitWordsByCamelCase(e.message), this, [e] { goTo(e.startLine, e.startColumn); });
		errors->setVisible(!_result.errors.empty());
		tasks->clear();
		int number = 0;
		for (const js::TaskItem& t : _result.tasks)
			new QTreeWidgetItem(tasks, { QString::number(++number), t.description, QString::number(t.startLine) });
		showTasks();
	}

	QTreeWidgetItem* itemOf(const js::CodeNode* node) const
	{
		for (QTreeWidgetItemIterator it(tree); *it; ++it)
			if (_nodes[static_cast<size_t>((*it)->data(0, kNodeRole).toInt())] == node)
				return *it;
		return nullptr;
	}

	const js::CodeNode* nodeOf(const QTreeWidgetItem* i) const { return _nodes[static_cast<size_t>(i->data(0, kNodeRole).toInt())]; }

	QMenu* markMenu(QTreeWidgetItem* item)
	{
		auto* menu = new QMenu(tree);
		menu->setObjectName(QStringLiteral("JsMapParserMarks"));
		static const std::pair<const char*, const char*> marks[] = { { "Blue mark", "B" }, { "Green mark", "G" }, { "Orange mark", "O" }, { "Red mark", "R" }, { "Star mark", "S" } };
		const QString now = item->data(0, kMarkRole).toString();
		for (const auto& [text, mark] : marks)
		{
			const QString m = QString::fromLatin1(mark);
			QAction* a = menu->addAction(markPixmap(m[0], markColors()), QString::fromLatin1(text), this, [this, item, m] { setMark(item, m); });
			a->setCheckable(true);
			a->setChecked(now == m);
		}
		menu->addSeparator();
		menu->addAction(QStringLiteral("Reset mark"), this, [this, item] { setMark(item, {}); })->setEnabled(!now.isEmpty());
		menu->addAction(QStringLiteral("Reset all marks"), this, [this] {
			options().marks.erase(_file);
			options().save();
			refresh();
		});
		return menu;
	}

	void find();

	int lineNumberTop(const QTreeWidgetItem* i) const { return tree->visualItemRect(i).top(); }

protected:
	void changeEvent(QEvent* e) override
	{
		if (e->type() == QEvent::PaletteChange && !_applying)
			nplx::post([p = QPointer<Panel>(this)] { if (p) p->applySettings(); });
		QWidget::changeEvent(e);
	}

private:
	static bool processed(const QString& file)
	{
		const QStringList& list = options().extensions;
		const qsizetype dot = file.lastIndexOf('.');
		return !file.isEmpty() && (list.isEmpty() || (dot > file.lastIndexOf('/') && list.contains(file.mid(dot + 1), Qt::CaseInsensitive)));
	}

	QString key(const QTreeWidgetItem* i) const { return QStringLiteral("%1_(%2)").arg(nodeOf(i)->startLine).arg(i->text(0)); }

	std::array<QColor, 5> markColors() const
	{
		std::array<QColor, 5> c;
		for (size_t i = 0; i < c.size(); ++i)
			c[i] = readable(QColor(options().markColors[i]), _theme.colors[WindowBackground]);
		return c;
	}

	void showMark(QTreeWidgetItem* i)
	{
		const QString mark = i->data(0, kMarkRole).toString();
		const js::NodeType type = nodeOf(i)->type;
		QPixmap typeIcon = type == js::NodeType::Object ? _icons[0] : type == js::NodeType::AnonymousFunction ? _icons[1] : QPixmap();
		i->setIcon(0, mark.isEmpty() ? QIcon(typeIcon) : QIcon(markPixmap(mark[0], markColors())));
		const qsizetype index = mark.isEmpty() ? -1 : QStringLiteral("BGORS").indexOf(mark[0]);
		i->setForeground(0, index < 0 ? QBrush() : QBrush(markColors()[static_cast<size_t>(index)]));
	}

	void setMark(QTreeWidgetItem* i, const QString& mark)
	{
		i->setData(0, kMarkRole, mark);
		showMark(i);
		auto& marks = options().marks[_file];
		if (mark.isEmpty())
			marks.erase(i->text(0));
		else
			marks[i->text(0)] = mark;
		options().save();
	}

	void fill(js::CodeNode& from, QTreeWidgetItem* to)
	{
		std::vector<js::CodeNode*> children;
		for (js::CodeNode& c : from.children)
			children.push_back(&c);
		if (options().sorting)
			std::stable_sort(children.begin(), children.end(), [](const js::CodeNode* a, const js::CodeNode* b) { return a->alias.compare(b->alias, Qt::CaseInsensitive) < 0; });
		const auto marks = options().marks.find(_file);
		for (js::CodeNode* n : children)
		{
			auto* i = new QTreeWidgetItem(to, { QString(n->alias).replace('\n', ' ') });
			i->setData(0, kNodeRole, static_cast<int>(_nodes.size()));
			_nodes.push_back(n);
			if (!n->comment.isEmpty())
				i->setToolTip(0, js::formatComment(n->comment).toHtmlEscaped().prepend(QStringLiteral("<pre>")).append(QStringLiteral("</pre>")));
			if (marks != options().marks.end())
				if (const auto m = marks->second.find(i->text(0)); m != marks->second.end())
					i->setData(0, kMarkRole, m->second);
			showMark(i);
			fill(*n, i);
			const auto& states = _expanded[_file];
			const auto state = states.find(key(i));
			i->setExpanded(state != states.end() ? state->second : options().autoExpandAll);
		}
	}

	static bool hideUnmarked(QTreeWidgetItem* parent)
	{
		bool any = false;
		for (int c = 0; c < parent->childCount(); ++c)
		{
			QTreeWidgetItem* i = parent->child(c);
			const bool marked = !i->data(0, kMarkRole).toString().isEmpty(); // all of its children stay
			const bool keep = marked || hideUnmarked(i);
			i->setHidden(!keep);
			any = any || keep;
		}
		return any;
	}

	void goToNode(const QTreeWidgetItem* i)
	{
		if (i)
			goTo(nodeOf(i)->startLine, nodeOf(i)->startColumn);
	}

	void showTasks()
	{
		const Options& o = options();
		_toggle->setIcon({});
		_toggle->setText(QStringLiteral("%1 Task List: %2 items").arg(o.toDoListCollapsed ? QStringLiteral("▸") : QStringLiteral("▾")).arg(_result.tasks.size()));
		_taskPanel->setVisible(!_result.tasks.empty());
		tasks->setVisible(!o.toDoListCollapsed);
		_taskPanel->setMaximumHeight(o.toDoListCollapsed ? _toggle->sizeHint().height() : QWIDGETSIZE_MAX);
		const int height = std::max(_splitter->height(), 200);
		const int list = std::min(std::max(100, o.toDoListLastHeight), height / 2);
		if (!o.toDoListCollapsed)
			_splitter->setSizes({ height - list, list });
	}

	QToolButton* _menuButton {};
	QToolButton* _toggle {};
	LineNumbers* _lines {};
	QWidget* _taskPanel {};
	QSplitter* _splitter {};
	QTimer _typing;
	Theme _theme;
	QString _file;
	std::string _text;
	js::Result _result;
	std::vector<const js::CodeNode*> _nodes; // of _result
	std::map<QString, std::map<QString, bool>> _expanded; // file -> node -> state
	std::array<QPixmap, 2> _icons;
	bool _filling = false;
	bool _applying = false;

	friend class FindDialog;
};

void LineNumbers::paintEvent(QPaintEvent*)
{
	QPainter g(this);
	g.fillRect(rect(), _panel->theme().colors[ControlBackground]);
	g.setPen(_panel->theme().colors[LineNumbersText]);
	g.setFont(_panel->tree->font());
	for (const QTreeWidgetItem* i = _panel->tree->itemAt(1, 1); i; i = _panel->tree->itemBelow(i))
	{
		const QRect r = _panel->tree->visualItemRect(i);
		if (r.top() > height())
			break;
		g.drawText(QRect(0, r.top(), width() - 3, r.height()), Qt::AlignRight | Qt::AlignVCenter, QString::number(_panel->nodeOf(i)->startLine));
	}
}

// "Enter symbol name:": the best matches while typing; Enter or a click goes to one
class FindDialog : public QDialog
{
public:
	explicit FindDialog(Panel* panel) : QDialog(panel)
	{
		setObjectName(QStringLiteral("JsMapParserFind"));
		setWindowTitle(QStringLiteral("Find function"));
		_edit = new QLineEdit;
		_edit->setObjectName(QStringLiteral("symbol"));
		_list = new QListWidget;
		_list->setObjectName(QStringLiteral("matches"));
		auto* layout = new QVBoxLayout(this);
		layout->addWidget(new QLabel(QStringLiteral("Enter symbol name:")));
		layout->addWidget(_edit);
		layout->addWidget(_list, 1);
		resize(420, 320);
		connect(_edit, &QLineEdit::textChanged, this, [this, panel](const QString& text) {
			_list->clear();
			_matches.clear();
			if (text.size() < 2)
			{
				_edit->setStyleSheet({});
				return;
			}
			const QStringList input = js::splitFunctionName(text);
			for (const js::CodeNode* n : panel->_nodes)
				if (const int count = js::compareEntities(input, js::splitFunctionName(n->alias)))
					_matches.push_back({ count, n });
			std::stable_sort(_matches.begin(), _matches.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
			if (_matches.size() > 30)
				_matches.resize(30);
			for (const auto& [count, n] : _matches)
				_list->addItem(QStringLiteral("%1    :%2").arg(QString(n->alias).replace('\n', ' ')).arg(n->startLine));
			_list->setCurrentRow(0);
			_edit->setStyleSheet(_matches.empty() ? nplx::textColorSheet(nplx::errorColor()) : QString());
		});
		connect(_edit, &QLineEdit::returnPressed, this, [this] { choose(); });
		connect(_list, &QListWidget::itemClicked, this, [this] { choose(); });
		_edit->installEventFilter(this);
	}

	const js::CodeNode* chosen = nullptr;

protected:
	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (e->type() == QEvent::KeyPress)
		{
			const int key = static_cast<QKeyEvent*>(e)->key();
			if ((key == Qt::Key_Down || key == Qt::Key_Up) && _list->count() > 0)
			{
				_list->setCurrentRow(std::clamp(_list->currentRow() + (key == Qt::Key_Down ? 1 : -1), 0, _list->count() - 1));
				return true;
			}
		}
		return QDialog::eventFilter(o, e);
	}

private:
	void choose()
	{
		const int row = _list->currentRow();
		if (row < 0 || row >= static_cast<int>(_matches.size()))
			return;
		chosen = _matches[static_cast<size_t>(row)].second;
		accept();
	}

	QLineEdit* _edit;
	QListWidget* _list;
	std::vector<std::pair<int, const js::CodeNode*>> _matches;
};

void Panel::find()
{
	FindDialog dialog(this);
	if (dialog.exec() != QDialog::Accepted || !dialog.chosen)
		return;
	if (QTreeWidgetItem* i = itemOf(dialog.chosen); i && !i->isHidden())
		tree->setCurrentItem(i);
	goTo(dialog.chosen->startLine, dialog.chosen->startColumn);
}

QPointer<Panel> g_panel;

bool panelVisible() { return g_panel && g_panel->isVisible(); }

void showPanel()
{
	Options& o = options();
	if (panelVisible())
	{
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		host().setMenuCheck(g_items[kShowPanel], false);
		o.showToolWindow = false;
		return;
	}
	if (!g_panel)
	{
		g_panel = new Panel;
		static DockedWidgetData data;
		data.hClient = g_panel.data();
		data.pszName = "JavaScript Map Parser";
		data.dlgID = kShowPanel;
		data.uMask = DWS_DF_CONT_RIGHT;
		data.pszModuleName = "JsMapParser.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
	}
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	host().setMenuCheck(g_items[kShowPanel], true);
	o.showToolWindow = true;
	g_panel->parse(true);
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Shows the functions and objects of a JavaScript file in a tree. MIT license.");
}

const bool g_init = [] {
	nplx::setItemName(g_items[kShowPanel], "JavaScript Map Parser");
	g_items[kShowPanel]._pFunc = showPanel;
	nplx::setItemName(g_items[kAbout], "About");
	g_items[kAbout]._pFunc = about;
	return true;
}();

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			options().load();
			if (options().showToolWindow && !panelVisible())
				nplx::post([] {
					if (!panelVisible())
						showPanel();
				});
			break;
		case NPPN_FILESAVED:
		case NPPN_BUFFERACTIVATED:
			if (g_panel && g_panel->isVisible())
				g_panel->parse();
			break;
		case SCN_MODIFIED:
			if ((n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && g_panel && g_panel->isVisible())
				g_panel->typed();
			break;
		case SCN_UPDATEUI:
			if ((n->updated & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT)) && g_panel && g_panel->isVisible())
				g_panel->track();
			break;
		case NPPN_SHUTDOWN:
			options().toolWindowVisible = panelVisible();
			options().saveWindow();
			if (g_panel)
				options().save();
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return 1; }

}

NPLX_PLUGIN_ENTRY_POINTS("JavaScript Map Parser", g_items, kItemCount, onNotify, onMessage)
