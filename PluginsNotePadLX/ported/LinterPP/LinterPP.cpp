// Linter++ for NotePadLX
// Copyright (c) 2025 Tom Tanner; a fork of the 'linter' plugin by deadem (Vladimir Soshkin) and of jslintnpp
// (Martin Vladic). MIT License (LICENSE, LICENSE.ORIG).
// https://github.com/ThosRTanner/notepad-pp-linter
//
// NPLX: Linter++ for NotePadLX (Linux), rewritten on the plugin kit and Qt with upstream's behaviour:
//  - the configuration <config>/Linter++.xml, same format (README.md): <linters> (<extensions>, <commands> of
//    <command><program/><args/></command> or <cmdline/>), <variables>, <indicator>, <messages>, <shortcuts>, <misc>
//    (<disabled/>, <font>). It is read again when it changes. Upstream validates it with Linter++.xsd through MSXML;
//    here an XML error, a missing element or an unknown value is reported in the System Errors tab instead.
//  - variables: %NAME% as upstream, and $NAME / ${NAME} as in a Linux shell. The predefined LINTER_PLUGIN_DIR,
//    LINTER_CONFIG_DIR, LINTER_TARGET, TARGET, TARGET_DIR, TARGET_EXT, TARGET_FILENAME and the <variables> (the output
//    of their command) go to the linters' environment too. The arguments are split like a shell's, without a shell.
//  - a command whose arguments name %LINTER_TARGET% (or end with %%) gets the text in <file>.linter.tmp<ext>
//    beside the file; the others read it on stdin. The commands run one after another, out of the GUI thread
//    (QProcess), 300 ms after a change, a tab switch or a save.
//  - the checkstyle <error/> found are marked with the configured indicator, and listed in the docked window
//    (Lint Errors / System Errors, sortable, coloured by severity; double click, Show, Copy, Select All); the message
//    at the caret goes to the status bar; Show next / previous message.

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#include <dlfcn.h>

#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	using nplx::host;

	int Error_Indicator = INDIC_CONTAINER + 2; // NPLX: allocated with NPPM_ALLOCATEINDICATOR when first needed
	bool indicatorAllocated = false;
	// the indicators are few (12 shared by every plugin): one is taken when there is something to mark
	void allocateIndicator()
	{
		if (indicatorAllocated)
			return;
		indicatorAllocated = true;
		int id = -1;
		if (host().npp(NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&id)) && id >= 0)
			Error_Indicator = id;
	}

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sci(m, w, l); }

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		return std::filesystem::path(info.dli_fname).parent_path().string();
	}

	// ---- a small DOM (in place of upstream's MSXML Dom_Document / Dom_Node)
	struct Node
	{
		QString name, text;
		std::vector<std::unique_ptr<Node>> children;
		const Node* child(const QString& n) const
		{
			for (const auto& c : children)
				if (c->name == n)
					return c.get();
			return nullptr;
		}
		// every descendant of that name, in document order (upstream ".//name")
		void descendants(const QString& n, std::vector<const Node*>& out) const
		{
			for (const auto& c : children)
			{
				if (c->name == n)
					out.push_back(c.get());
				c->descendants(n, out);
			}
		}
		std::vector<const Node*> all(const QString& n) const
		{
			std::vector<const Node*> out;
			descendants(n, out);
			return out;
		}
		const Node* first(const QString& n) const
		{
			const auto v = all(n);
			return v.empty() ? nullptr : v.front();
		}
		QString value() const { return text.trimmed(); }
	};

	struct XmlError
	{
		QString message;
		int line = 0, column = 0;
	};

	std::unique_ptr<Node> parseXml(const QByteArray& data)
	{
		QXmlStreamReader xml(data);
		auto root = std::make_unique<Node>();
		std::vector<Node*> stack{ root.get() };
		while (!xml.atEnd())
		{
			switch (xml.readNext())
			{
				case QXmlStreamReader::StartElement:
				{
					auto n = std::make_unique<Node>();
					n->name = xml.name().toString();
					for (const QXmlStreamAttribute& a : xml.attributes())
					{
						auto attr = std::make_unique<Node>();
						attr->name = QLatin1Char('@') + a.name().toString();
						attr->text = a.value().toString();
						n->children.push_back(std::move(attr));
					}
					Node* raw = n.get();
					stack.back()->children.push_back(std::move(n));
					stack.push_back(raw);
					break;
				}
				case QXmlStreamReader::EndElement: stack.pop_back(); break;
				case QXmlStreamReader::Characters: stack.back()->text += xml.text(); break;
				default: break;
			}
		}
		if (xml.hasError())
			throw XmlError{ xml.errorString(), static_cast<int>(xml.lineNumber()), static_cast<int>(xml.columnNumber()) };
		return root;
	}

	QString attr(const Node* n, const char* name)
	{
		const Node* a = n->child(QLatin1Char('@') + QLatin1String(name));
		return a ? a->text : QString();
	}

	// ---- Error_Info
	struct Error_Info
	{
		enum Mode
		{
			Standard,       // detected by a linter
			Bad_Linter_XML, // couldn't parse Linter++.xml
			Bad_Output,     // couldn't parse a linter's output
			Stderr_Found,   // information found in stderr
			Exception,      // unexpected failure processing the file
			Other
		};
		QString message;
		QString severity = QStringLiteral("error");
		QString tool, command;
		QByteArray stdout_, stderr_;
		Mode mode = Standard;
		int line = 0, column = 0;
		int result = 0;
	};

	// ---- Settings (upstream Settings.cpp, Indicator.cpp)
	struct Command
	{
		QString program, args;
		bool use_stdin = false;
	};

	// colours are BGR (Windows COLORREF, as Scintilla takes them)
	uint32_t rgb(int r, int g, int b) { return static_cast<uint32_t>(r | (g << 8) | (b << 16)); }

	struct Settings
	{
		struct Linter
		{
			QString extension;
			Command command;
		};
		std::vector<Linter> linters;
		std::vector<std::pair<QString, Command>> variables;
		std::unordered_map<std::string, uint32_t> message_colours;
		std::map<std::string, ShortcutKey> shortcuts;
		std::map<int, int> indicator; // Scintilla message -> value
		bool colour_as_message = false;
		bool enabled = true;
		std::optional<QFont> font;
		QDateTime lastUpdate;
		std::optional<XmlError> error;

		Settings() { reset(); }

		void reset()
		{
			linters.clear();
			variables.clear();
			message_colours = { { "default", rgb(0, 255, 255) }, { "error", rgb(255, 0, 0) }, { "warning", rgb(255, 127, 0) } };
			shortcuts.clear();
			enabled = true;
			font.reset();
			readIndicator(nullptr);
		}

		static QString file() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/Linter++.xml"); }

		uint32_t colour(const QString& severity) const
		{
			auto it = message_colours.find(severity.toStdString());
			if (it == message_colours.end())
				it = message_colours.find("default");
			return it->second;
		}

		// the children of a colour node, in order (red, green, blue)
		static uint32_t readColour(const Node* node)
		{
			uint32_t bgr = 0;
			for (const auto& c : node->children)
				if (!c->name.startsWith(QLatin1Char('@')))
					bgr = (bgr >> 8) | (c->value().toUInt() << 16);
			return bgr;
		}

		// read again when it changed; returns true when it was read
		bool refresh()
		{
			const QFileInfo fi(file());
			if (!fi.exists())
				return false;
			if (fi.lastModified() == lastUpdate)
				return false;
			lastUpdate = fi.lastModified();
			read();
			return true;
		}

		void read()
		{
			error.reset();
			QFile f(file());
			if (!f.open(QIODevice::ReadOnly))
			{
				error = XmlError{ QStringLiteral("Can't read ") + file() };
				return;
			}
			std::unique_ptr<Node> doc;
			try
			{
				doc = parseXml(f.readAll());
				reset();
				readIndicator(doc->first(QStringLiteral("indicator")));
				readMessages(doc->first(QStringLiteral("messages")));
				readShortcuts(doc->first(QStringLiteral("shortcuts")));
				readLinters(*doc);
				readVariables(*doc);
				readMisc(*doc);
			}
			catch (const XmlError& e)
			{
				error = e;
			}
		}

		void readIndicator(const Node* node)
		{
			indicator.clear();
			indicator[SCI_INDICSETSTYLE] = INDIC_FULLBOX;
			indicator[SCI_INDICSETFORE] = 0x0000ff;
			indicator[SCI_INDICSETFLAGS] = 0;
			indicator[SCI_INDICSETALPHA] = 30;
			indicator[SCI_INDICSETOUTLINEALPHA] = 50;
			indicator[SCI_INDICSETUNDER] = 0;
			indicator[SCI_INDICSETSTROKEWIDTH] = 100;
			colour_as_message = false;
			if (!node)
			{
				indicator[SCI_INDICSETHOVERSTYLE] = indicator[SCI_INDICSETSTYLE];
				indicator[SCI_INDICSETHOVERFORE] = indicator[SCI_INDICSETFORE];
				return;
			}
			static const std::unordered_map<std::string, int> styles = { { "box", INDIC_BOX }, { "compositionthick", INDIC_COMPOSITIONTHICK },
				{ "compositionthin", INDIC_COMPOSITIONTHIN }, { "dash", INDIC_DASH }, { "diagonal", INDIC_DIAGONAL }, { "dotbox", INDIC_DOTBOX },
				{ "dots", INDIC_DOTS }, { "explorerlink", INDIC_EXPLORERLINK }, { "fullbox", INDIC_FULLBOX }, { "gradient", INDIC_GRADIENT },
				{ "gradientcentre", INDIC_GRADIENTCENTRE }, { "hidden", INDIC_HIDDEN }, { "plain", INDIC_PLAIN }, { "point", INDIC_POINT },
				{ "point_top", INDIC_POINT_TOP }, { "pointcharacter", INDIC_POINTCHARACTER }, { "roundbox", INDIC_ROUNDBOX }, { "squiggle", INDIC_SQUIGGLE },
				{ "squigglelow", INDIC_SQUIGGLELOW }, { "squigglepixmap", INDIC_SQUIGGLEPIXMAP }, { "straightbox", INDIC_STRAIGHTBOX },
				{ "strike", INDIC_STRIKE }, { "textfore", INDIC_TEXTFORE }, { "tt", INDIC_TT } };
			auto style = [&](const Node* n) {
				const auto it = styles.find(n->value().toLower().toStdString());
				if (it == styles.end())
					throw XmlError{ QStringLiteral("Unknown indicator style '%1'").arg(n->value()) };
				return it->second;
			};
			if (const Node* s = node->child(QStringLiteral("style")))
				indicator[SCI_INDICSETSTYLE] = style(s);
			if (const Node* c = node->child(QStringLiteral("colour")))
			{
				if (const Node* shade = c->child(QStringLiteral("shade")))
					indicator[SCI_INDICSETFORE] = static_cast<int>(readColour(shade));
				if (c->child(QStringLiteral("as_message")))
				{
					indicator[SCI_INDICSETFLAGS] = SC_INDICFLAG_VALUEFORE;
					colour_as_message = true;
				}
			}
			if (const Node* o = node->child(QStringLiteral("fill_opacity")))
				indicator[SCI_INDICSETALPHA] = o->value().toInt();
			if (const Node* o = node->child(QStringLiteral("outline_opacity")))
				indicator[SCI_INDICSETOUTLINEALPHA] = o->value().toInt();
			if (node->child(QStringLiteral("draw_under")))
				indicator[SCI_INDICSETUNDER] = 1;
			if (const Node* w = node->child(QStringLiteral("stroke_width")))
				indicator[SCI_INDICSETSTROKEWIDTH] = static_cast<int>(w->value().toDouble() * 100 + 0.5);
			const Node* hover = node->child(QStringLiteral("hover"));
			const Node* hs = hover ? hover->child(QStringLiteral("style")) : nullptr;
			const Node* hc = hover ? hover->child(QStringLiteral("colour")) : nullptr;
			indicator[SCI_INDICSETHOVERSTYLE] = hs ? style(hs) : indicator[SCI_INDICSETSTYLE];
			indicator[SCI_INDICSETHOVERFORE] = hc ? static_cast<int>(readColour(hc)) : indicator[SCI_INDICSETFORE];
		}

		void readMessages(const Node* node)
		{
			if (!node)
				return;
			for (const auto& c : node->children)
				if (!c->name.startsWith(QLatin1Char('@')))
					message_colours[c->name.toStdString()] = readColour(c.get());
		}

		void readShortcuts(const Node* node)
		{
			if (!node)
				return;
			static const std::unordered_map<std::string, int> keys = { { "F1", 0x70 }, { "F2", 0x71 }, { "F3", 0x72 }, { "F4", 0x73 }, { "F5", 0x74 },
				{ "F6", 0x75 }, { "F7", 0x76 }, { "F8", 0x77 }, { "F9", 0x78 }, { "F10", 0x79 }, { "F11", 0x7A }, { "F12", 0x7B }, { "NUMPAD0", 0x60 },
				{ "NUMPAD1", 0x61 }, { "NUMPAD2", 0x62 }, { "NUMPAD3", 0x63 }, { "NUMPAD4", 0x64 }, { "NUMPAD5", 0x65 }, { "NUMPAD6", 0x66 },
				{ "NUMPAD7", 0x67 }, { "NUMPAD8", 0x68 }, { "NUMPAD9", 0x69 }, { "INSERT", 0x2D }, { "DELETE", 0x2E }, { "HOME", 0x24 }, { "END", 0x23 },
				{ "PAGE UP", 0x21 }, { "PAGE DOWN", 0x22 } };
			for (const auto& entry : node->children)
			{
				if (entry->name.startsWith(QLatin1Char('@')))
					continue;
				ShortcutKey key{};
				key._isCtrl = entry->child(QStringLiteral("ctrl")) != nullptr;
				key._isAlt = entry->child(QStringLiteral("alt")) != nullptr;
				key._isShift = entry->child(QStringLiteral("shift")) != nullptr;
				const Node* k = entry->child(QStringLiteral("key"));
				const QString name = k ? k->value() : entry->value();
				if (name.size() == 1)
					key._key = static_cast<unsigned char>(name.toUpper().at(0).toLatin1());
				else
				{
					const auto it = keys.find(name.toUpper().toStdString());
					if (it == keys.end())
						throw XmlError{ QStringLiteral("Unknown shortcut key '%1'").arg(name) };
					key._key = static_cast<unsigned char>(it->second);
				}
				shortcuts[entry->name.toStdString()] = key;
			}
		}

		static Command readCommand(const Node* node)
		{
			Command cmd;
			if (const Node* c = node->first(QStringLiteral("cmdline")))
				cmd.args = c->value();
			else
			{
				const Node* p = node->first(QStringLiteral("program"));
				const Node* a = node->first(QStringLiteral("args"));
				if (!p || !a)
					throw XmlError{ QStringLiteral("A <command> needs a <program> and <args> (or a <cmdline>)") };
				cmd.program = p->value();
				cmd.args = a->value();
			}
			cmd.args = cmd.args.simplified();
			if (cmd.args.endsWith(QStringLiteral("%%")))
				cmd.args = cmd.args.left(cmd.args.size() - 2) + QStringLiteral("\"%LINTER_TARGET%\"");
			return cmd;
		}

		void readLinters(const Node& doc)
		{
			for (const Node* linter : doc.all(QStringLiteral("linter")))
			{
				std::vector<QString> extensions;
				for (const Node* e : linter->all(QStringLiteral("extension")))
					extensions.push_back(e->value());
				for (const Node* c : linter->all(QStringLiteral("command")))
				{
					Command cmd = readCommand(c);
					cmd.use_stdin = !cmd.args.contains(QStringLiteral("%LINTER_TARGET%"));
					for (const QString& e : extensions)
						linters.push_back({ e, cmd });
				}
			}
		}

		void readVariables(const Node& doc)
		{
			for (const Node* v : doc.all(QStringLiteral("variable")))
			{
				const Node* name = v->first(QStringLiteral("name"));
				const Node* command = v->first(QStringLiteral("command"));
				if (!name || !command)
					throw XmlError{ QStringLiteral("A <variable> needs a <name> and a <command>") };
				variables.emplace_back(name->value(), readCommand(command));
			}
		}

		void readMisc(const Node& doc)
		{
			enabled = doc.first(QStringLiteral("disabled")) == nullptr;
			const Node* f = doc.first(QStringLiteral("font"));
			if (!f)
				return;
			QFont qf = QApplication::font();
			if (const Node* t = f->child(QStringLiteral("typeface")))
				qf.setFamily(t->value());
			if (const Node* h = f->child(QStringLiteral("height")))
			{
				const int px = std::abs(h->value().toInt());
				if (px > 0)
					qf.setPixelSize(px);
			}
			if (const Node* w = f->child(QStringLiteral("weight")))
			{
				static const std::unordered_map<std::string, int> weights = { { "thin", 100 }, { "ultralight", 200 }, { "light", 300 },
					{ "regular", 400 }, { "medium", 500 }, { "semibold", 600 }, { "bold", 700 }, { "ultrabold", 800 }, { "black", 900 } };
				const auto it = weights.find(w->value().toLower().toStdString());
				const int weight = it != weights.end() ? it->second : w->value().toInt();
				if (weight > 0)
					qf.setWeight(static_cast<QFont::Weight>(std::clamp(weight, 1, 1000)));
			}
			qf.setItalic(f->child(QStringLiteral("italic")) != nullptr);
			qf.setUnderline(f->child(QStringLiteral("underline")) != nullptr);
			qf.setStrikeOut(f->child(QStringLiteral("strikethrough")) != nullptr);
			if (const Node* s = f->child(QStringLiteral("style")))
				for (const auto& st : s->children)
				{
					if (st->name == QLatin1String("monospace") || st->name == QLatin1String("modern"))
						qf.setStyleHint(QFont::Monospace);
					else if (st->name == QLatin1String("roman"))
						qf.setStyleHint(QFont::Serif);
					else if (st->name == QLatin1String("swiss") || st->name == QLatin1String("proportional"))
						qf.setStyleHint(QFont::SansSerif);
					else if (st->name == QLatin1String("script"))
						qf.setStyleHint(QFont::Cursive);
					else if (st->name == QLatin1String("decorative"))
						qf.setStyleHint(QFont::Decorative);
				}
			font = qf;
		}
	} settings;

	// ---- Encoding::utfOffset: the byte offset in a line after `chars` characters
	int utfOffset(const std::string& utf8, int chars)
	{
		size_t i = 0;
		while (chars > 0 && i < utf8.size() && utf8[i] != '\r' && utf8[i] != '\n')
		{
			++i;
			while (i < utf8.size() && (static_cast<unsigned char>(utf8[i]) & 0xC0) == 0x80)
				++i;
			--chars;
		}
		return static_cast<int>(i);
	}

	// ---- Checkstyle_Parser
	std::vector<Error_Info> checkstyleErrors(const QByteArray& output)
	{
		const std::unique_ptr<Node> doc = parseXml(output);
		if (doc->children.empty())
			throw XmlError{ QStringLiteral("No XML output") };
		std::vector<Error_Info> errors;
		for (const Node* n : doc->all(QStringLiteral("error")))
		{
			Error_Info e;
			QString tool = attr(n, "source");
			const int dot = tool.indexOf(QLatin1Char('.'));
			if (dot >= 0)
				tool.truncate(dot);
			e.tool = tool;
			e.message = attr(n, "message");
			e.severity = attr(n, "severity");
			e.line = attr(n, "line").toInt();
			e.column = attr(n, "column").toInt();
			errors.push_back(e);
		}
		return errors;
	}

	// ---- variables: %NAME% (upstream, ExpandEnvironmentStrings: unknown ones stay), $NAME and ${NAME}
	QString expand(const QString& text, const QProcessEnvironment& env)
	{
		static const QRegularExpression re(QStringLiteral(R"(%([A-Za-z_][A-Za-z0-9_()]*)%|\$\{([A-Za-z_][A-Za-z0-9_]*)\}|\$([A-Za-z_][A-Za-z0-9_]*))"));
		QString out;
		qsizetype last = 0;
		auto it = re.globalMatch(text);
		while (it.hasNext())
		{
			const QRegularExpressionMatch m = it.next();
			out += text.mid(last, m.capturedStart() - last);
			const QString name = !m.captured(1).isEmpty() ? m.captured(1) : (!m.captured(2).isEmpty() ? m.captured(2) : m.captured(3));
			if (env.contains(name))
				out += env.value(name);
			else if (!m.captured(1).isEmpty())
				out += m.captured(0);
			last = m.capturedEnd();
		}
		return out + text.mid(last);
	}

	// ---- the dock (upstream Output_Dialogue)
	enum Column
	{
		Column_Line,
		Column_Position,
		Column_Tool,
		Column_Message
	};
	enum Tab
	{
		Lint_Error,
		System_Error
	};

	struct Row : QTreeWidgetItem
	{
		explicit Row(const Error_Info& e) : err(e) {}
		Error_Info err;
		bool operator<(const QTreeWidgetItem& other) const override
		{
			const Error_Info& a = err;
			const Error_Info& b = static_cast<const Row&>(other).err;
			int res = 0;
			switch (treeWidget() ? treeWidget()->sortColumn() : Column_Line)
			{
				case Column_Position: res = a.column - b.column; break;
				case Column_Tool: res = a.tool.compare(b.tool); break;
				case Column_Message: res = a.message.compare(b.message); break;
				default: break;
			}
			if (res == 0)
				res = a.line != b.line ? a.line - b.line : a.column - b.column;
			return res < 0;
		}
	};

	QColor qcolour(uint32_t bgr) { return QColor(bgr & 0xFF, (bgr >> 8) & 0xFF, (bgr >> 16) & 0xFF); }

	void showSelected(const Error_Info& err, Tab tab);

	class OutputDialogue : public QWidget
	{
	public:
		OutputDialogue()
		{
			setObjectName(QStringLiteral("LinterPPOutput"));
			auto* v = new QVBoxLayout(this);
			v->setContentsMargins(0, 0, 0, 0);
			tabs = new QTabWidget;
			tabs->setObjectName(QStringLiteral("tabs"));
			v->addWidget(tabs);
			for (int t = 0; t < 2; ++t)
			{
				auto* list = new QTreeWidget;
				list->setObjectName(t == Lint_Error ? QStringLiteral("lints") : QStringLiteral("systemErrors"));
				list->setColumnCount(4);
				list->setHeaderLabels({ QStringLiteral("Line"), QStringLiteral("Col"), QStringLiteral("Tool"), QStringLiteral("Reason") });
				list->setRootIsDecorated(false);
				list->setUniformRowHeights(true);
				list->setSelectionMode(QAbstractItemView::ExtendedSelection);
				list->setSortingEnabled(true);
				list->sortByColumn(Column_Line, Qt::AscendingOrder);
				list->setContextMenuPolicy(Qt::CustomContextMenu);
				list->installEventFilter(this);
				connect(list, &QTreeWidget::itemDoubleClicked, this, [this, t](QTreeWidgetItem* item) { showSelected(static_cast<Row*>(item)->err, static_cast<Tab>(t)); });
				connect(list, &QWidget::customContextMenuRequested, this, [this, list](const QPoint& p) { contextMenu(list, list->viewport()->mapToGlobal(p)); });
				lists[t] = list;
				tabs->addTab(list, tabName(static_cast<Tab>(t)));
			}
		}

		static QString tabName(Tab t) { return t == Lint_Error ? QStringLiteral("Lint Errors") : QStringLiteral("System Errors"); }

		QTreeWidget* current() const { return lists[tabs->currentIndex()]; }
		Tab currentTab() const { return static_cast<Tab>(tabs->currentIndex()); }

		void clear()
		{
			for (QTreeWidget* l : lists)
				l->clear();
			updateCounts();
		}

		void addErrors(Tab tab, const std::vector<Error_Info>& errs)
		{
			QTreeWidget* list = lists[tab];
			list->setSortingEnabled(false);
			for (const Error_Info& e : errs)
			{
				auto* row = new Row(e);
				row->setText(Column_Line, QString::number(e.line));
				row->setText(Column_Position, QString::number(e.column));
				row->setText(Column_Tool, e.tool);
				row->setText(Column_Message, e.message);
				row->setTextAlignment(Column_Line, Qt::AlignRight | Qt::AlignVCenter);
				row->setTextAlignment(Column_Position, Qt::AlignRight | Qt::AlignVCenter);
				row->setForeground(Column_Message, qcolour(settings.colour(e.severity)));
				list->addTopLevelItem(row);
			}
			list->setSortingEnabled(true);
			for (int c = 0; c < 3; ++c)
				list->resizeColumnToContents(c);
			updateCounts();
		}

		void addSystemError(const Error_Info& e) { addErrors(System_Error, { e }); }

		void updateCounts()
		{
			for (int t = 0; t < 2; ++t)
			{
				const int rows = lists[t]->topLevelItemCount();
				tabs->setTabText(t, rows > 0 ? QStringLiteral("%1 (%2)").arg(tabName(static_cast<Tab>(t))).arg(rows) : tabName(static_cast<Tab>(t)));
			}
		}

		void applyFont()
		{
			for (QTreeWidget* l : lists)
				l->setFont(settings.font ? *settings.font : QApplication::font());
		}

		// upstream select_lint: move the selection by n rows (wrapping), and show it
		void selectLint(int n)
		{
			QTreeWidget* list = current();
			const int rows = list->topLevelItemCount();
			if (rows == 0)
			{
				sci(SCI_GRABFOCUS);
				return;
			}
			QTreeWidgetItem* cur = list->currentItem();
			int index = cur && cur->isSelected() ? list->indexOfTopLevelItem(cur) : (n > 0 ? -1 : rows);
			index = ((index + n) % rows + rows) % rows;
			QTreeWidgetItem* item = list->topLevelItem(index);
			list->clearSelection();
			list->setCurrentItem(item);
			item->setSelected(true);
			list->scrollToItem(item);
			showSelected(static_cast<Row*>(item)->err, currentTab());
		}

		void copySelected()
		{
			QString str;
			bool first = true;
			const QTreeWidget* list = current();
			for (int i = 0; i < list->topLevelItemCount(); ++i)
			{
				const auto* row = static_cast<const Row*>(list->topLevelItem(i));
				if (!row->isSelected())
					continue;
				if (!first)
					str += QLatin1Char('\n');
				first = false;
				str += QStringLiteral("Line %1, column %2: \n\t%3\n").arg(row->err.line).arg(row->err.column).arg(row->err.message);
			}
			if (!str.isEmpty())
				QApplication::clipboard()->setText(str);
		}

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			if (e->type() == QEvent::KeyPress)
			{
				auto* k = static_cast<QKeyEvent*>(e);
				if (k->matches(QKeySequence::Copy))
				{
					copySelected();
					return true;
				}
				if (k->matches(QKeySequence::SelectAll))
				{
					static_cast<QTreeWidget*>(o)->selectAll();
					return true;
				}
			}
			return QWidget::eventFilter(o, e);
		}

	private:
		void contextMenu(QTreeWidget* list, const QPoint& at)
		{
			QMenu menu;
			const auto selected = list->selectedItems();
			if (!selected.isEmpty())
			{
				menu.addAction(QStringLiteral("Show"), this, [this, list] {
					if (QTreeWidgetItem* item = list->currentItem())
						showSelected(static_cast<Row*>(item)->err, currentTab());
				});
				menu.addSeparator();
				menu.addAction(QStringLiteral("Copy"), this, [this] { copySelected(); });
			}
			menu.addAction(QStringLiteral("Select All"), list, &QTreeWidget::selectAll);
			menu.exec(at);
		}

	public:
		QTabWidget* tabs;
		QTreeWidget* lists[2];
	};

	QPointer<OutputDialogue> g_output;
	bool g_dockRegistered = false;

	OutputDialogue* output()
	{
		if (!g_output)
			g_output = new OutputDialogue();
		return g_output;
	}

	void appendText(const std::string& text) { sci(SCI_APPENDTEXT, text.size(), reinterpret_cast<LPARAM>(text.data())); }
	void appendStyled(const std::string& text, int style)
	{
		const auto old = sci(SCI_GETTEXTLENGTH);
		appendText(text);
		sci(SCI_STARTSTYLING, static_cast<WPARAM>(old));
		sci(SCI_SETSTYLING, text.size(), style);
	}

	// upstream show_selected_lint
	void showSelected(const Error_Info& err, Tab tab)
	{
		int line = std::max(err.line - 1, 0);
		const int column = std::max(err.column - 1, 0);
		if (tab == System_Error)
		{
			if (err.mode == Error_Info::Bad_Linter_XML)
			{
				const std::string p = Settings::file().toStdString();
				host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
			}
			else
			{
				host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
				sci(SCI_SETILEXER, 0, 0);
				constexpr int style = STYLE_LASTPREDEFINED + 1;
				sci(SCI_STYLESETUNDERLINE, style, 1);
				appendStyled("Command:", style);
				appendText("\n\n" + err.command.toStdString() + "\n\n");
				appendStyled("Return code: ", style);
				appendText(std::to_string(err.result) + "\n\n");
				appendStyled("Output:", style);
				appendText("\n\n");
				line = static_cast<int>(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETTEXTLENGTH))));
				appendText(err.stdout_.toStdString() + "\n\n");
				appendStyled("Error:", style);
				appendText("\n\n" + err.stderr_.toStdString());
			}
		}
		sci(SCI_GOTOLINE, static_cast<WPARAM>(line));
		for (;;)
		{
			sci(SCI_CHARRIGHT);
			const auto curPos = sci(SCI_GETCURRENTPOS);
			const auto curLine = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(curPos));
			if (curLine > line)
			{
				sci(SCI_CHARLEFT);
				break;
			}
			const auto curCol = sci(SCI_GETCOLUMN, static_cast<WPARAM>(curPos));
			if (curCol > column)
			{
				sci(SCI_CHARLEFT);
				break;
			}
			if (curCol == column)
				break;
			if (curPos >= sci(SCI_GETLENGTH))
				break;
		}
		sci(SCI_GRABFOCUS);
	}

	// ---- the editor marks (upstream Linter.cpp)
	std::vector<Error_Info> errors;
	std::map<Sci_Position, QString> errorsByPosition;
	bool enabled = true;
	bool ready = false, fileChanged = false;

	void clearErrorHighlights()
	{
		if (!indicatorAllocated)
		{
			sci(SCI_ANNOTATIONCLEARALL);
			return; // nothing marked yet
		}
		const auto old = sci(SCI_GETINDICATORCURRENT);
		sci(SCI_SETINDICATORCURRENT, Error_Indicator);
		sci(SCI_INDICATORCLEARRANGE, 0, sci(SCI_GETLENGTH));
		sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(old));
		sci(SCI_ANNOTATIONCLEARALL);
	}

	void setupErrorIndicator()
	{
		for (const auto& [msg, value] : settings.indicator)
			sci(static_cast<UINT>(msg), Error_Indicator, value);
	}

	void highlightErrors()
	{
		clearErrorHighlights();
		if (!errors.empty())
			allocateIndicator();
		errorsByPosition.clear();
		if (!errors.empty())
			setupErrorIndicator();
		const auto old = sci(SCI_GETINDICATORCURRENT);
		sci(SCI_SETINDICATORCURRENT, Error_Indicator);
		for (const Error_Info& e : errors)
		{
			const Sci_Position l = e.line - 1;
			if (l < 0 || l >= sci(SCI_GETLINECOUNT))
				continue;
			const Sci_Position pos = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(l)) + utfOffset(host().lineText(l), e.column - 1);
			errorsByPosition[pos] = e.message;
			if (settings.colour_as_message)
				sci(SCI_SETINDICATORVALUE, SC_INDICVALUEBIT | settings.colour(e.severity));
			sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(pos), 1);
		}
		sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(old));
	}

	// NPLX: the text upstream leaves in the status bar (" - ", again at every move of the caret) is replaced by the language
	void showLanguage()
	{
		int type = 0;
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&type));
		char text[512] = {};
		nplx::host().npp(NPPM_GETLANGUAGEDESC_UTF8, static_cast<WPARAM>(type), reinterpret_cast<LPARAM>(text));
		nplx::host().setStatus(text);
	}

	bool statusShown = false;
	void showTooltip(const QString& message = QString())
	{
		const auto it = errorsByPosition.find(sci(SCI_GETCURRENTPOS));
		QString text;
		if (it != errorsByPosition.end())
			text = QStringLiteral(" - ") + it->second;
		else if (!message.isEmpty())
			text = message;
		else if (statusShown)
		{
			statusShown = false;
			showLanguage();
		}
		if (text.isEmpty())
			return;
		host().setStatus(text.toStdString());
		statusShown = text.startsWith(QStringLiteral(" - "));
	}

	// ---- one run (upstream apply_linters, File_Linter): variables, then the commands, one QProcess after another
	struct Step
	{
		enum Kind
		{
			Variable,
			Lint
		} kind;
		QString name; // the variable
		Command command;
	};

	struct Run
	{
		std::deque<Step> steps;
		QProcessEnvironment env;
		QString target, tempFile, dir;
		QByteArray text;
		bool tempWritten = false;
		std::vector<Error_Info> found;
		UINT_PTR buffer = 0;
	};
	std::unique_ptr<Run> g_run;
	QPointer<QProcess> g_proc;

	void relint();

	void finishRun()
	{
		std::unique_ptr<Run> r = std::move(g_run);
		if (r->tempWritten)
			QFile::remove(r->tempFile);
		if (static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)) == r->buffer)
		{
			errors = std::move(r->found);
			highlightErrors();
		}
		else
			fileChanged = true;
		output()->applyFont();
		if (enabled)
			relint();
	}

	// the program and its arguments, the variables expanded (upstream execute)
	QStringList commandLine(const Command& c, const QProcessEnvironment& env, QString* shown)
	{
		QStringList args = QProcess::splitCommand(expand(c.args, env));
		if (!c.program.isEmpty())
			args.prepend(expand(c.program, env));
		if (shown)
			*shown = args.join(QLatin1Char(' '));
		return args;
	}

	void runNextStep()
	{
		Run& r = *g_run;
		if (r.steps.empty())
		{
			finishRun();
			return;
		}
		Step step = r.steps.front();
		r.steps.pop_front();
		QString shown;
		QStringList args = commandLine(step.command, r.env, &shown);
		const QString tool = QFileInfo(step.command.program.isEmpty() ? (args.isEmpty() ? QString() : args.first()) : step.command.program).completeBaseName();
		if (step.kind == Step::Lint && !step.command.use_stdin && !r.tempWritten)
		{
			QFile f(r.tempFile);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			{
				f.write(r.text);
				r.tempWritten = true;
			}
		}
		if (args.isEmpty())
		{
			runNextStep();
			return;
		}
		const QString program = args.takeFirst();
		auto* proc = new QProcess(qApp);
		g_proc = proc;
		proc->setProcessEnvironment(r.env);
		proc->setWorkingDirectory(r.dir);
		auto failed = std::make_shared<bool>(false);
		QObject::connect(proc, &QProcess::errorOccurred, proc, [proc, failed, shown, tool, step](QProcess::ProcessError e) {
			if (e != QProcess::FailedToStart || !g_run)
				return;
			*failed = true;
			proc->deleteLater();
			Error_Info err;
			err.message = QStringLiteral("Can't execute command: ") + shown + QStringLiteral(" (") + proc->errorString() + QLatin1Char(')');
			err.tool = step.kind == Step::Variable ? step.name : tool;
			err.mode = Error_Info::Exception;
			output()->addSystemError(err);
			showTooltip(err.message);
			runNextStep();
		});
		QObject::connect(proc, &QProcess::finished, proc, [proc, failed, shown, tool, step](int exitCode, QProcess::ExitStatus) {
			if (*failed)
				return;
			proc->deleteLater();
			if (!g_run)
				return;
			Run& run = *g_run;
			const QByteArray out = proc->readAllStandardOutput();
			const QByteArray err = proc->readAllStandardError();
			if (step.kind == Step::Variable)
			{
				if (!err.isEmpty())
					output()->addSystemError({ QStringLiteral("Variable '%1' command produced stderr output %2").arg(step.name, QString::fromUtf8(err)),
						QStringLiteral("warning"), QString(), shown, out, err, Error_Info::Stderr_Found });
				if (exitCode != 0)
					output()->addSystemError({ QStringLiteral("Variable '%1' command returned non-zero exit code: %2").arg(step.name).arg(exitCode),
						QStringLiteral("warning"), QString(), shown, out, err, Error_Info::Stderr_Found });
				QString value = QString::fromUtf8(out);
				if (value.endsWith(QLatin1Char('\n')))
					value.chop(1);
				run.env.insert(step.name, value);
				runNextStep();
				return;
			}
			Error_Info base;
			base.tool = tool;
			base.command = shown;
			base.stdout_ = out;
			base.stderr_ = err;
			base.result = exitCode;
			if (out.isEmpty() && !err.isEmpty())
			{
				Error_Info e = base;
				e.message = QString::fromUtf8(err);
				e.mode = Error_Info::Stderr_Found;
				output()->addSystemError(e);
			}
			else
			{
				try
				{
					const std::vector<Error_Info> detected = checkstyleErrors(out);
					run.found.insert(run.found.end(), detected.begin(), detected.end());
					output()->addErrors(Lint_Error, detected);
					if (!err.isEmpty())
					{
						Error_Info e = base;
						e.message = QString::fromUtf8(err);
						e.severity = QStringLiteral("warning");
						e.mode = Error_Info::Stderr_Found;
						output()->addSystemError(e);
					}
				}
				catch (const XmlError& x)
				{
					Error_Info e = base;
					e.message = x.message;
					e.mode = Error_Info::Bad_Output;
					e.line = x.line;
					e.column = x.column;
					output()->addSystemError(e);
				}
			}
			runNextStep();
		});
		proc->start(program, args);
		if (step.kind == Step::Lint && step.command.use_stdin)
			proc->write(r.text);
		proc->closeWriteChannel();
	}

	void applyLinters()
	{
		errors.clear();
		output()->clear();
		if (!enabled)
		{
			Error_Info e;
			e.message = QStringLiteral("Linting disabled");
			e.severity = QStringLiteral("warning");
			output()->addSystemError(e);
			output()->addErrors(Lint_Error, { e });
			highlightErrors();
			return;
		}
		settings.refresh();
		if (settings.error)
		{
			Error_Info e;
			e.message = settings.error->message;
			e.mode = Error_Info::Bad_Linter_XML;
			e.line = settings.error->line;
			e.column = settings.error->column;
			output()->addSystemError(e);
			showTooltip(e.message);
			highlightErrors();
			return;
		}
		const QString path = QString::fromStdString(host().currentPath());
		const QFileInfo fi(path);
		const QString name = fi.fileName();
		const int dot = name.lastIndexOf(QLatin1Char('.'));
		const QString ext = dot <= 0 ? QString() : name.mid(dot);
		auto run = std::make_unique<Run>();
		for (const auto& l : settings.linters)
			if (l.extension == ext)
				run->steps.push_back({ Step::Lint, QString(), l.command });
		if (run->steps.empty())
		{
			highlightErrors();
			return;
		}
		for (auto it = settings.variables.rbegin(); it != settings.variables.rend(); ++it)
			run->steps.push_front({ Step::Variable, it->first, it->second });
		run->target = path;
		run->dir = fi.isAbsolute() ? fi.absolutePath() : QDir::homePath();
		run->tempFile = (fi.isAbsolute() ? path : run->dir + QLatin1Char('/') + name) + QStringLiteral(".linter.tmp") + ext;
		run->text = QByteArray::fromStdString(host().text());
		run->buffer = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert(QStringLiteral("LINTER_TARGET"), run->tempFile);
		env.insert(QStringLiteral("LINTER_PLUGIN_DIR"), QString::fromStdString(pluginDir()));
		env.insert(QStringLiteral("LINTER_CONFIG_DIR"), QString::fromStdString(host().pluginsConfigDir()));
		env.insert(QStringLiteral("TARGET"), path);
		env.insert(QStringLiteral("TARGET_DIR"), run->dir);
		env.insert(QStringLiteral("TARGET_EXT"), ext);
		env.insert(QStringLiteral("TARGET_FILENAME"), name);
		run->env = env;
		g_run = std::move(run);
		fileChanged = false;
		runNextStep();
	}

	QTimer* relintTimer()
	{
		static QTimer* t = nullptr;
		if (!t)
		{
			t = new QTimer(qApp);
			t->setSingleShot(true);
			QObject::connect(t, &QTimer::timeout, t, [] {
				if (g_run || !ready)
					return;
				fileChanged = false;
				applyLinters();
			});
		}
		return t;
	}

	void relint()
	{
		if (fileChanged && !g_run)
			relintTimer()->start(300);
	}

	void markFileChanged()
	{
		fileChanged = true;
		relint();
	}

	// ---- the menu
	enum Menu_Entry
	{
		Edit_Config,
		Separator_1,
		Show_Results,
		Show_Previous_Lint,
		Show_Next_Lint,
		Separator_2,
		Toggle_Enabled,
		Separator_3,
		About,
		Help,
		Menu_Count
	};
	FuncItem funcItems[Menu_Count];
	ShortcutKey shortcutKeys[Menu_Count];

	void editConfig()
	{
		const QString path = Settings::file();
		if (!QFileInfo::exists(path) || QFileInfo(path).size() == 0)
		{
			QDir().mkpath(QFileInfo(path).absolutePath());
			QFile f(path);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				f.write(R"(<?xml version="1.0" encoding="utf-8" ?>
<!-- Linter++ configuration -->
<LinterPP>
  <!-- Note: The order of the sections is not important.
       All sections apart from the 'linters' section are optional.
  -->
  <linters>
    <!-- You must specify at least one linter.
         Read the documentation for more details!
    -->
    <linter>
      <extensions>
        <extension>.ext</extension>
      </extensions>
      <commands>
        <command>
          <program>/path/to/my_linter</program>
          <args>--option1=value1 --etc %%</args>
        </command>
      </commands>
    </linter>
  </linters>
  <!-- indicator section -->
  <!-- messages section -->
  <!-- misc section -->
  <!-- shortcuts section -->
  <!-- variables section -->
</LinterPP>
)");
		}
		const std::string p = path.toStdString();
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
	}

	void showResults()
	{
		OutputDialogue* dlg = output();
		static DockedWidgetData dock;
		if (!g_dockRegistered)
		{
			g_dockRegistered = true;
			dock.hClient = dlg;
			dock.pszName = "Linter++";
			dock.dlgID = Show_Results;
			dock.uMask = DWS_DF_CONT_BOTTOM;
			dock.pszModuleName = "LinterPP.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(dlg));
		dlg->tabs->setFocus();
	}

	void selectNextLint()
	{
		if (enabled)
			output()->selectLint(1);
	}
	void selectPreviousLint()
	{
		if (enabled)
			output()->selectLint(-1);
	}

	void toggleEnable()
	{
		enabled = !enabled;
		host().setMenuCheck(funcItems[Toggle_Enabled], enabled);
		markFileChanged();
	}

	void showAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Realtime code checks of a file with any checkstyle-compatible linter: jshint, eslint, jscs, phpcs, csslint, etc.\nA fork of the 'linter' plugin by deadem and of jslintnpp by Martin Vladic.\nMIT License, (c) 2025 Tom Tanner.");
	}

	void showHelp() { nplx::openUrl("https://thosrtanner.github.io/notepad-pp-linter/"); }

	// upstream reads its settings in its constructor, so the shortcuts of <shortcuts> are in the menu
	FuncItem* menuItems()
	{
		static bool built = false;
		if (built)
			return funcItems;
		built = true;
		settings.refresh();
		enabled = settings.enabled;
		struct Entry
		{
			Menu_Entry id;
			const char *name, *element;
			void (*fn)();
		};
		const Entry entries[] = { { Edit_Config, "Edit config", "edit", editConfig }, { Separator_1, "-", nullptr, nullptr },
			{ Show_Results, "Show linter results", "show", showResults }, { Show_Previous_Lint, "Show previous message", "previous", selectPreviousLint },
			{ Show_Next_Lint, "Show next message", "next", selectNextLint }, { Separator_2, "-", nullptr, nullptr },
			{ Toggle_Enabled, "Enabled", "enabled", toggleEnable }, { Separator_3, "-", nullptr, nullptr }, { About, "About...", "about", showAbout },
			{ Help, "Help", "help", showHelp } };
		for (const Entry& e : entries)
		{
			nplx::setItemName(funcItems[e.id], e.name);
			funcItems[e.id]._pFunc = e.fn;
			funcItems[e.id]._init2Check = e.id == Toggle_Enabled && enabled;
			if (e.element)
			{
				const auto it = settings.shortcuts.find(e.element);
				if (it != settings.shortcuts.end())
				{
					shortcutKeys[e.id] = it->second;
					funcItems[e.id]._pShKey = &shortcutKeys[e.id];
				}
			}
		}
		return funcItems;
	}

	void onNotify(SCNotification* n)
	{
		if (n->nmhdr.code != NPPN_READY && !ready)
			return;
		constexpr int Modification_Flags = SC_MOD_DELETETEXT | SC_MOD_INSERTTEXT;
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
			{
				host().npp(NPPM_ADDSCNMODIFIEDFLAGS, 0, Modification_Flags);
				ready = true;
				markFileChanged();
				break;
			}
			case NPPN_BUFFERACTIVATED:
				statusShown = false; // the application has written the language
				[[fallthrough]];
			case NPPN_FILESAVED: markFileChanged(); break;
			case SCN_MODIFIED:
				if (n->modificationType & Modification_Flags)
					markFileChanged();
				break;
			case SCN_UPDATEUI: showTooltip(); break;
			case NPPN_SHUTDOWN:
				ready = false;
				g_run.reset();
				if (g_proc)
				{
					g_proc->kill();
					g_proc->waitForFinished(1000);
				}
				break;
			default: break;
		}
	}

	LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Linter++", menuItems(), Menu_Count, onNotify, onMessage)

// for the tests: the indicator, and whether a run is going on
NPLX_PLUGIN_EXPORT int nplxLinterPPIndicator() { return indicatorAllocated ? Error_Indicator : -1; }
NPLX_PLUGIN_EXPORT bool nplxLinterPPBusy() { return g_run != nullptr || relintTimer()->isActive(); }
