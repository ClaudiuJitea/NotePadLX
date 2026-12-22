// NppMarkdownNext (Kelk Reader Edition) for NotePadLX: the Notepad++ plugin NppMarkdownNext 1.6.0 on the NotePadLX
// plugin kit.
//
// MIT License, Copyright (c) 2026 theneet0 (LICENSE); the Bearded palettes are GPL-3.0, see themes/.
//
// Upstream's Markdown parser, BiDi engine, syntax tokenizer, theme catalog and palettes and its HTML exporter (with the
// offline Kelk reader page that "Save As HTML" writes) are in upstream/, nearly unchanged. Upstream shows the preview
// in WebView2 with the Kelk scripts; NotePadLX has no browser engine, so the reader here is a Qt panel that shows the
// same native HTML, styled from the same palettes (each theme's CSS variables resolved), with its code coloured by
// upstream's tokenizer. Kept: caret sync, double-click to jump to the source line, clickable task boxes that edit the
// document, the outline, in-page search (Ctrl+F), zoom (Ctrl + / - / 0 and Ctrl+wheel), Copy rendered HTML, Save As
// HTML, the themes (Follow, Light, Dark, Sepia, ..., the 64 Bearded variants) and the reading settings, kept in
// <config>/NppMarkdownNext.ini under [Settings] with upstream's keys. Math and Mermaid show as their source.

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextFrame>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "upstream/include/BiDiEngine.h"
#include "upstream/include/Config.h"
#include "upstream/include/HtmlExporter.h"
#include "upstream/include/MarkdownParser.h"
#include "upstream/include/SyntaxHighlighter.h"
#include "upstream/include/ThemeCatalog.h"

// the palettes (upstream's generated CSS)
#include "upstream/src/ThemePalette.inc"

namespace
{
	using nplx::host;

	enum Cmd
	{
		CMD_TOGGLE_PANEL, CMD_SEP1, CMD_SYNC_CARET, CMD_TOGGLE_BIDI, CMD_SEP2, CMD_THEME_FOLLOW_NPP, CMD_THEME_LIGHT, CMD_THEME_DARK, CMD_SEP3,
		CMD_ZOOM_IN, CMD_ZOOM_OUT, CMD_ZOOM_RESET, CMD_SEP4, CMD_COPY_HTML, CMD_SAVE_HTML, CMD_SEP5, CMD_ABOUT, CMD_SETTINGS, NB_CMDS
	};
	FuncItem g_funcs[NB_CMDS];
	ShortcutKey g_toggleKey{ true, false, true, 'M' };

	PluginConfig g_config;
	bool g_ready = false;
	bool g_visible = false;
	bool g_userClosed = false;
	int g_lastCaretLine = -1;

	// ---- the ini (upstream's PluginConfig::Load / Save on GetPrivateProfile*)
	int readingChoice(int v, std::initializer_list<int> choices, int fallback)
	{
		return std::find(choices.begin(), choices.end(), v) != choices.end() ? v : fallback;
	}

	void loadConfig()
	{
		nplx::Settings ini("NppMarkdownNext");
		ini.load();
		const std::string sec = "Settings";
		g_config.isPanelVisible = ini.getInt(sec, "IsPanelVisible", 0) != 0;
		g_config.autoShowPanel = ini.getInt(sec, "AutoShowPanel", 1) != 0;
		g_config.syncWithCaret = ini.getInt(sec, "SyncWithCaret", 1) != 0;
		g_config.showOutline = ini.getInt(sec, "ShowOutline", 0) != 0;
		g_config.darkModeOverride = std::clamp(ini.getInt(sec, "DarkModeOverride", -1), -1, 1);
		g_config.isSmartBiDiEnabled = ini.getInt(sec, "IsSmartBiDiEnabled", 1) != 0;
		const int theme = ini.getInt(sec, "Theme", 0);
		g_config.theme = FindTheme(static_cast<ReaderTheme>(theme)) ? static_cast<ReaderTheme>(theme) : ReaderTheme::FollowNpp;
		g_config.beardedVariant.clear();
		const std::string variant = ini.get(sec, "BeardedVariant", "");
		if (g_config.theme == ReaderTheme::Bearded && !variant.empty())
			g_config.SetThemeId(L"bearded-v-" + QString::fromStdString(variant).toStdWString());
		g_config.zoomLevel = std::clamp(ini.getInt(sec, "ZoomLevelPercent", 100), 50, 300) / 100.0f;
		g_config.contentFontSizePx = readingChoice(ini.getInt(sec, "ContentFontSizePx", 15), { 15, 17, 19 }, 15);
		g_config.contentLineHeightPercent = readingChoice(ini.getInt(sec, "ContentLineHeightPercent", 170), { 150, 170, 190 }, 170);
		g_config.contentMaxWidthPx = readingChoice(ini.getInt(sec, "ContentMaxWidthPx", 860), { 680, 860, 1100 }, 860);
		g_config.supportedExtensions = QString::fromStdString(ini.get(sec, "SupportedExtensions", ".md,.markdown,.mdown,.mkd,.rst")).toStdWString();
	}

	void saveConfig()
	{
		nplx::Settings ini("NppMarkdownNext");
		ini.load();
		const std::string sec = "Settings";
		ini.setInt(sec, "IsPanelVisible", g_config.isPanelVisible ? 1 : 0);
		ini.setInt(sec, "AutoShowPanel", g_config.autoShowPanel ? 1 : 0);
		ini.setInt(sec, "SyncWithCaret", g_config.syncWithCaret ? 1 : 0);
		ini.setInt(sec, "ShowOutline", g_config.showOutline ? 1 : 0);
		ini.setInt(sec, "DarkModeOverride", g_config.darkModeOverride);
		ini.setInt(sec, "IsSmartBiDiEnabled", g_config.isSmartBiDiEnabled ? 1 : 0);
		ini.setInt(sec, "Theme", static_cast<int>(g_config.theme));
		ini.set(sec, "BeardedVariant", QString::fromStdWString(g_config.beardedVariant).toStdString());
		ini.setInt(sec, "ZoomLevelPercent", static_cast<int>(g_config.zoomLevel * 100.0f + 0.5f));
		ini.set(sec, "SupportedExtensions", QString::fromStdWString(g_config.supportedExtensions).toStdString());
		ini.setInt(sec, "ContentFontSizePx", g_config.contentFontSizePx);
		ini.setInt(sec, "ContentLineHeightPercent", g_config.contentLineHeightPercent);
		ini.setInt(sec, "ContentMaxWidthPx", g_config.contentMaxWidthPx);
		ini.save();
	}

	// ---- the palettes: each selector's CSS variables, var() resolved
	using Vars = std::map<QString, QString>;
	struct Palette
	{
		std::map<QString, Vars> vars;	   // ":root", "body.dark", "body.<theme id>"
		std::map<QString, Vars> hljs;	   // "body.<theme id>" -> token class -> colour
	};

	const Palette& palette()
	{
		static const Palette p = [] {
			Palette r;
			const QString css = QString::fromUtf8(s_readerPaletteCss);
			static const QRegularExpression rule(QStringLiteral("([^{}]+)\\{([^{}]*)\\}"));
			static const QRegularExpression decl(QStringLiteral("(--[\\w-]+)\\s*:\\s*([^;]+);"));
			static const QRegularExpression color(QStringLiteral("color\\s*:\\s*([^;]+);?"));
			for (auto it = rule.globalMatch(css); it.hasNext();)
			{
				const auto m = it.next();
				QString sel = m.captured(1);
				sel.remove(QRegularExpression(QStringLiteral("/\\*.*\\*/"), QRegularExpression::DotMatchesEverythingOption));
				sel = sel.trimmed();
				const QString body = m.captured(2);
				if (sel == QLatin1String(":root") || (sel.startsWith(QLatin1String("body.")) && !sel.contains(QLatin1Char(' '))))
				{
					Vars& v = r.vars[sel];
					for (auto d = decl.globalMatch(body); d.hasNext();)
					{
						const auto dm = d.next();
						v[dm.captured(1)] = dm.captured(2).trimmed();
					}
				}
				else if (sel.startsWith(QLatin1String("body.")) && sel.contains(QLatin1String(".hljs-")))
				{
					const QString theme = sel.section(QLatin1Char(' '), 0, 0);
					const auto c = color.match(body);
					if (!c.hasMatch())
						continue;
					static const QRegularExpression cls(QStringLiteral("\\.hljs-([\\w-]+)"));
					for (auto k = cls.globalMatch(sel); k.hasNext();)
						r.hljs[theme][k.next().captured(1)] = c.captured(1).trimmed();
				}
			}
			return r;
		}();
		return p;
	}

	bool darkEffective()
	{
		if (g_config.theme != ReaderTheme::FollowNpp)
		{
			const auto* entry = FindTheme(g_config.ThemeId());
			return entry && entry->isDark;
		}
		if (g_config.darkModeOverride >= 0)
			return g_config.darkModeOverride == 1;
		return host().npp(NPPM_ISDARKMODEENABLED) != 0;
	}

	QString themeSelector()
	{
		const QString id = QString::fromStdWString(g_config.ThemeId());
		if (id == QLatin1String("follow") || id == QLatin1String("light") || id == QLatin1String("dark"))
			return darkEffective() ? QStringLiteral("body.dark") : QString();
		return QStringLiteral("body.") + id;
	}

	struct Colors
	{
		QString bg, ink, muted, line, codeBg, codeBorder, quoteBg, quoteBar, tableHeader, tableAlt, link, searchMatch;
		std::map<QString, QString> alertBg, alertBar;
		std::map<QString, QString> token; // keyword, type, string, comment, number, meta, operator
	};

	Colors themeColors()
	{
		const Palette& p = palette();
		Vars v;
		auto overlay = [&](const QString& sel) {
			auto it = p.vars.find(sel);
			if (it != p.vars.end())
				for (const auto& [k, val] : it->second)
					v[k] = val;
		};
		overlay(QStringLiteral(":root"));
		const QString sel = themeSelector();
		if (sel.startsWith(QLatin1String("body.bearded-v-")))
			overlay(QStringLiteral("body.bearded"));
		if (!sel.isEmpty())
			overlay(sel);
		std::function<QString(const QString&, int)> resolve = [&](const QString& value, int depth) -> QString {
			static const QRegularExpression ref(QStringLiteral("var\\((--[\\w-]+)\\s*(?:,\\s*([^)]+))?\\)"));
			QString out = value;
			for (int guard = 0; guard < 8 && depth < 8; ++guard)
			{
				const auto m = ref.match(out);
				if (!m.hasMatch())
					break;
				auto it = v.find(m.captured(1));
				const QString rep = it != v.end() ? resolve(it->second, depth + 1) : m.captured(2).trimmed();
				out.replace(m.capturedStart(), m.capturedLength(), rep);
			}
			return out;
		};
		auto get = [&](const char* name, const char* def) {
			auto it = v.find(QString::fromLatin1(name));
			const QString r = it != v.end() ? resolve(it->second, 0) : QString();
			return r.isEmpty() ? QString::fromLatin1(def) : r;
		};
		Colors c;
		const bool dark = darkEffective();
		c.bg = get("--bg-page", dark ? "#141218" : "#ffffff");
		c.ink = get("--text-primary", dark ? "#e6e0e9" : "#1d1b20");
		c.muted = get("--text-secondary", "#808080");
		c.line = get("--border-color", "#c0c0c0");
		c.codeBg = get("--code-bg", dark ? "#211f26" : "#f1ecf4");
		c.codeBorder = get("--code-border", "#c0c0c0");
		c.quoteBg = get("--quote-bg", dark ? "#1d1b20" : "#f7f2fa");
		c.quoteBar = get("--quote-bar", "#005ac1");
		c.tableHeader = get("--table-header", c.codeBg.toLatin1().constData());
		c.tableAlt = get("--table-alt", c.codeBg.toLatin1().constData());
		c.link = get("--link-color", "#005ac1");
		c.searchMatch = get("--search-match", "#fff59d");
		for (const char* a : { "note", "tip", "important", "warning", "caution" })
		{
			c.alertBg[QString::fromLatin1(a)] = get((std::string("--alert-") + a + "-bg").c_str(), c.quoteBg.toLatin1().constData());
			c.alertBar[QString::fromLatin1(a)] = get((std::string("--alert-") + a + "-bar").c_str(), c.quoteBar.toLatin1().constData());
		}
		// the code colours: the theme's hljs rules, else GitHub's
		const std::map<QString, QString> fallback = dark
			? std::map<QString, QString>{ { "keyword", "#ff7b72" }, { "type", "#ffa657" }, { "string", "#a5d6ff" }, { "comment", "#8b949e" }, { "number", "#79c0ff" }, { "meta", "#d2a8ff" }, { "operator", "#e6edf3" } }
			: std::map<QString, QString>{ { "keyword", "#cf222e" }, { "type", "#953800" }, { "string", "#0a3069" }, { "comment", "#6e7781" }, { "number", "#0550ae" }, { "meta", "#8250df" }, { "operator", "#24292f" } };
		c.token = fallback;
		auto hl = p.hljs.find(sel);
		if (hl == p.hljs.end() && sel.startsWith(QLatin1String("body.bearded-v-")))
			hl = p.hljs.find(QStringLiteral("body.bearded"));
		if (hl != p.hljs.end())
		{
			const auto& h = hl->second;
			auto take = [&](const char* token, const char* cls) {
				auto it = h.find(QString::fromLatin1(cls));
				if (it != h.end())
					c.token[QString::fromLatin1(token)] = it->second;
			};
			take("keyword", "keyword");
			take("type", "type");
			take("string", "string");
			take("comment", "comment");
			take("number", "number");
			take("meta", "meta");
			take("operator", "operator");
		}
		return c;
	}

	Colors g_colors;

	// upstream's tokenizer, as coloured spans
	std::wstring codeLineHtml(const std::wstring& line, const std::wstring& language)
	{
		const auto tokens = SyntaxHighlighter::Tokenize(line, language);
		std::wstring out;
		size_t pos = 0;
		for (const HighlightToken& t : tokens)
		{
			if (t.start < pos || t.start + t.length > line.size())
				continue;
			out += HtmlExporter::EscapeHtml(line.substr(pos, t.start - pos));
			const char* name = nullptr;
			switch (t.type)
			{
				case HighlightTokenType::Keyword: name = "keyword"; break;
				case HighlightTokenType::Type: name = "type"; break;
				case HighlightTokenType::String: name = "string"; break;
				case HighlightTokenType::Comment: name = "comment"; break;
				case HighlightTokenType::Number: name = "number"; break;
				case HighlightTokenType::Preprocessor: name = "meta"; break;
				case HighlightTokenType::Operator: name = "operator"; break;
				default: break;
			}
			const std::wstring text = HtmlExporter::EscapeHtml(line.substr(t.start, t.length));
			if (name)
			{
				const QString color = g_colors.token[QString::fromLatin1(name)];
				out += L"<span style=\"color:" + color.toStdWString() + (t.type == HighlightTokenType::Comment ? L"; font-style:italic" : L"") + L"\">" + text + L"</span>";
			}
			else
				out += text;
			pos = t.start + t.length;
		}
		out += HtmlExporter::EscapeHtml(line.substr(std::min(pos, line.size())));
		return out;
	}

	// ---- the document
	NppHandle editor() { return host().currentView(); }
	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sci(m, w, l); }

	std::string editorText()
	{
		return host().text();
	}

	bool isMarkdownBuffer()
	{
		const std::string path = host().currentPath();
		if (path.empty() || path.find('/') == std::string::npos)
			return true; // "new 1"
		const auto dot = path.find_last_of('.');
		if (dot == std::string::npos || dot < path.find_last_of('/'))
			return false;
		return g_config.IsExtensionSupported(QString::fromStdString(path.substr(dot)).toStdWString());
	}

	std::wstring docTitle()
	{
		const QString name = QFileInfo(QString::fromStdString(host().currentPath())).fileName();
		return name.isEmpty() ? std::wstring(L"Markdown Reader") : name.toStdWString();
	}

	MarkdownDocument parseCurrent()
	{
		return MarkdownParser::Parse(QString::fromStdString(editorText()).toStdWString());
	}

	// ---- the reader panel
	class Reader;
	QPointer<Reader> g_reader;
	void jumpToLine(int line);
	void toggleTask(int line, char state);
	void copyHtml();
	void saveAsHtml();
	void zoomBy(float delta);
	void zoomReset();
	void openSettings();
	void syncMenuChecks();

	class View : public QTextBrowser
	{
	public:
		std::function<void(QContextMenuEvent*)> onMenu;
		std::function<void(int)> onZoom;

	protected:
		void mouseDoubleClickEvent(QMouseEvent* e) override
		{
			QTextBrowser::mouseDoubleClickEvent(e);
			QTextBlock b = cursorForPosition(e->position().toPoint()).block();
			for (; b.isValid(); b = b.previous())
				for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it)
					for (const QString& name : it.fragment().charFormat().anchorNames())
						if (name.startsWith(QLatin1Char('L')))
						{
							jumpToLine(name.mid(1).toInt());
							return;
						}
		}
		void wheelEvent(QWheelEvent* e) override
		{
			if (e->modifiers() & Qt::ControlModifier)
			{
				if (onZoom)
					onZoom(e->angleDelta().y() > 0 ? 1 : -1);
				e->accept();
				return;
			}
			QTextBrowser::wheelEvent(e);
		}
		void contextMenuEvent(QContextMenuEvent* e) override
		{
			if (onMenu)
				onMenu(e);
		}
		void resizeEvent(QResizeEvent* e) override
		{
			QTextBrowser::resizeEvent(e);
			applyWidth();
		}

	public:
		int maxWidth = 860;
		void applyWidth()
		{
			QTextFrameFormat f = document()->rootFrame()->frameFormat();
			const qreal side = std::max<qreal>(16, (viewport()->width() - maxWidth) / 2.0);
			if (qAbs(f.leftMargin() - side) < 1)
				return;
			f.setLeftMargin(side);
			f.setRightMargin(side);
			f.setTopMargin(12);
			f.setBottomMargin(24);
			document()->rootFrame()->setFrameFormat(f);
		}
	};

	class Reader : public QWidget
	{
	public:
		Reader()
		{
			setObjectName(QStringLiteral("NppMarkdownNextReader"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			layout->setSpacing(0);

			split = new QSplitter(Qt::Horizontal);
			outline = new QListWidget;
			outline->setObjectName(QStringLiteral("outline"));
			view = new View;
			view->setObjectName(QStringLiteral("reader"));
			view->setOpenLinks(false);
			view->setFrameShape(QFrame::NoFrame);
			split->addWidget(outline);
			split->addWidget(view);
			split->setStretchFactor(0, 0);
			split->setStretchFactor(1, 1);
			split->setSizes({ 200, 600 });
			layout->addWidget(split, 1);

			searchBar = new QWidget;
			auto* sl = new QHBoxLayout(searchBar);
			sl->setContentsMargins(6, 3, 6, 3);
			search = new QLineEdit;
			search->setObjectName(QStringLiteral("search"));
			search->setPlaceholderText(QStringLiteral("Find in preview"));
			searchInfo = new QLabel;
			auto* prev = new QToolButton;
			prev->setText(QStringLiteral("\u25B2"));
			auto* next = new QToolButton;
			next->setText(QStringLiteral("\u25BC"));
			auto* close = new QToolButton;
			close->setText(QStringLiteral("\u2715"));
			sl->addWidget(search, 1);
			sl->addWidget(searchInfo);
			sl->addWidget(prev);
			sl->addWidget(next);
			sl->addWidget(close);
			searchBar->hide();
			layout->addWidget(searchBar);

			connect(view, &QTextBrowser::anchorClicked, this, [](const QUrl& url) {
				if (url.scheme() == QLatin1String("task"))
				{
					const QStringList parts = url.path().split(QLatin1Char(':'));
					if (parts.size() == 2)
						toggleTask(parts[0].toInt(), parts[1] == QLatin1String("x") ? 'x' : ' ');
				}
				else if (url.hasFragment() && url.path().isEmpty())
					g_reader->view->scrollToAnchor(url.fragment());
				else if (url.isRelative() || url.isLocalFile())
				{
					const QString base = QFileInfo(QString::fromStdString(host().currentPath())).absolutePath();
					const QString path = url.isLocalFile() ? url.toLocalFile() : QDir(base).absoluteFilePath(url.path());
					if (g_config.IsExtensionSupported((QLatin1Char('.') + QFileInfo(path).suffix()).toStdWString()) || QFileInfo(path).suffix().isEmpty())
						host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.toUtf8().constData()));
					else
						QDesktopServices::openUrl(QUrl::fromLocalFile(path));
				}
				else
					QDesktopServices::openUrl(url);
			});
			connect(outline, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) { view->scrollToAnchor(it->data(Qt::UserRole).toString()); });
			connect(outline, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) { view->scrollToAnchor(it->data(Qt::UserRole).toString()); });
			connect(search, &QLineEdit::textChanged, this, [this] { find(true, true); });
			connect(search, &QLineEdit::returnPressed, this, [this] { find(true, false); });
			connect(next, &QToolButton::clicked, this, [this] { find(true, false); });
			connect(prev, &QToolButton::clicked, this, [this] { find(false, false); });
			connect(close, &QToolButton::clicked, this, [this] { closeSearch(); });

			auto* findKey = new QShortcut(QKeySequence::Find, this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
			connect(findKey, &QShortcut::activated, this, [this] {
				searchBar->show();
				search->setFocus();
				search->selectAll();
			});
			auto* esc = new QShortcut(QKeySequence(Qt::Key_Escape), this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
			connect(esc, &QShortcut::activated, this, [this] { closeSearch(); });
			for (auto [keys, delta] : { std::pair{ QKeySequence(QStringLiteral("Ctrl++")), 1 }, { QKeySequence(QStringLiteral("Ctrl+=")), 1 }, { QKeySequence(QStringLiteral("Ctrl+-")), -1 },
					 { QKeySequence(QStringLiteral("Ctrl+0")), 0 } })
			{
				auto* sc = new QShortcut(keys, view, nullptr, nullptr, Qt::WidgetShortcut);
				connect(sc, &QShortcut::activated, this, [d = delta] { d ? zoomBy(0.1f * d) : zoomReset(); });
			}
			view->onZoom = [](int d) { zoomBy(0.1f * d); };
			view->onMenu = [this](QContextMenuEvent* e) {
				QMenu* menu = view->createStandardContextMenu(e->pos());
				menu->addSeparator();
				menu->addAction(QStringLiteral("Find..."), QKeySequence::Find, [this] {
					searchBar->show();
					search->setFocus();
				});
				menu->addAction(QStringLiteral("Copy rendered HTML"), [] { copyHtml(); });
				menu->addAction(QStringLiteral("Save As HTML..."), [] { saveAsHtml(); });
				menu->addSeparator();
				menu->addAction(QStringLiteral("Zoom In"), [] { zoomBy(0.1f); });
				menu->addAction(QStringLiteral("Zoom Out"), [] { zoomBy(-0.1f); });
				menu->addAction(QStringLiteral("Reset Zoom (100%)"), [] { zoomReset(); });
				QAction* ol = menu->addAction(QStringLiteral("Outline"));
				ol->setCheckable(true);
				ol->setChecked(g_config.showOutline);
				connect(ol, &QAction::toggled, ol, [](bool on) {
					g_config.showOutline = on;
					saveConfig();
					g_reader->applyStyle();
				});
				menu->addAction(QStringLiteral("Settings..."), [] { openSettings(); });
				menu->exec(e->globalPos());
				delete menu;
			};

			renderTimer.setSingleShot(true);
			connect(&renderTimer, &QTimer::timeout, this, [this] { render(false); });
		}

		void closeSearch()
		{
			searchBar->hide();
			view->setExtraSelections({});
			view->setFocus();
		}

		void find(bool forward, bool fromStart)
		{
			const QString needle = search->text();
			QList<QTextEdit::ExtraSelection> marks;
			int count = 0;
			if (!needle.isEmpty())
			{
				QTextCursor c(view->document());
				QTextCharFormat f;
				f.setBackground(QColor(g_colors.searchMatch));
				while (!(c = view->document()->find(needle, c)).isNull())
				{
					marks.push_back({ c, f });
					++count;
				}
			}
			view->setExtraSelections(marks);
			searchInfo->setText(needle.isEmpty() ? QString() : count ? QStringLiteral("%1 found").arg(count) : QStringLiteral("not found"));
			if (needle.isEmpty() || !count)
				return;
			if (fromStart)
				view->moveCursor(QTextCursor::Start);
			if (!view->find(needle, forward ? QTextDocument::FindFlags() : QTextDocument::FindBackward))
			{
				view->moveCursor(forward ? QTextCursor::Start : QTextCursor::End);
				view->find(needle, forward ? QTextDocument::FindFlags() : QTextDocument::FindBackward);
			}
		}

		QString styleSheet() const
		{
			const Colors& c = g_colors;
			const int px = static_cast<int>(g_config.contentFontSizePx * g_config.zoomLevel + 0.5f);
			QString css;
			css += QStringLiteral("body { color:%1; font-size:%2px; }\n").arg(c.ink).arg(px);
			css += QStringLiteral("p, li { line-height:%1%; }\n").arg(g_config.contentLineHeightPercent);
			css += QStringLiteral("a { color:%1; text-decoration:none; }\n").arg(c.link);
			css += QStringLiteral("a.task { text-decoration:none; color:%1; font-size:%2px; }\n").arg(c.ink).arg(px + 2);
			css += QStringLiteral("h1, h2 { margin-top:18px; margin-bottom:8px; }\nh1 { font-size:%1px; } h2 { font-size:%2px; } h3 { font-size:%3px; } h4 { font-size:%4px; } "
								  "h5, h6 { font-size:%5px; }\n")
					   .arg(px * 2)
					   .arg(px * 3 / 2)
					   .arg(px * 5 / 4)
					   .arg(px * 9 / 8)
					   .arg(px);
			css += QStringLiteral("pre { background-color:%1; font-family:monospace; font-size:%2px; padding:10px; }\n").arg(c.codeBg).arg(px - 1);
			css += QStringLiteral("code { background-color:%1; font-family:monospace; }\n").arg(c.codeBg);
			css += QStringLiteral("mark { background-color:%1; color:%2; }\n").arg(c.searchMatch, c.ink);
			css += QStringLiteral("blockquote { color:%1; background-color:%2; margin-left:12px; padding:6px; }\n").arg(c.muted, c.quoteBg);
			css += QStringLiteral("th { background-color:%1; padding:5px 10px; font-weight:600; }\ntd { padding:5px 10px; }\n").arg(c.tableHeader);
			css += QStringLiteral("table { border-color:%1; border-collapse:collapse; margin-top:8px; margin-bottom:8px; }\n").arg(c.line);
			css += QStringLiteral(".code-block, .math, .mermaid { background-color:%1; font-family:monospace; }\n").arg(c.codeBg);
			css += QStringLiteral("hr { color:%1; }\n").arg(c.line);
			return css;
		}

		void applyStyle()
		{
			g_colors = themeColors();
			QPalette pal = view->palette();
			pal.setColor(QPalette::Base, QColor(g_colors.bg));
			pal.setColor(QPalette::Text, QColor(g_colors.ink));
			pal.setColor(QPalette::Link, QColor(g_colors.link));
			view->setPalette(pal);
			view->viewport()->setAutoFillBackground(true);
			view->document()->setDefaultStyleSheet(styleSheet());
			view->maxWidth = static_cast<int>(g_config.contentMaxWidthPx * g_config.zoomLevel);
			outline->setVisible(g_config.showOutline);
			_lastSource.clear(); // re-render
			render(true);
		}

		// upstream's native HTML, adapted to QTextDocument: anchors for the source lines, task boxes as links, the
		// alerts and math/mermaid blocks as tables (QTextDocument draws no block borders), BiDi as upstream's toggle
		QString adapt(const std::string& bodyUtf8, const MarkdownDocument& doc)
		{
			QString h = QString::fromStdString(bodyUtf8);
			static const QRegularExpression checkbox(QStringLiteral("<input type=\"checkbox\" class=\"task-checkbox\" data-line=\"(\\d+)\" (checked)?>"));
			h.replace(checkbox, QStringLiteral("<a class=\"task\" href=\"task:\\1:\\2\">\\2</a>"));
			h.replace(QStringLiteral(":checked\">checked</a>"), QStringLiteral(":x\">\u2611</a>"));
			h.replace(QStringLiteral(":\"></a>"), QStringLiteral(": \">\u2610</a>"));
			// anchors: inside the paragraph-like elements, before the others
			static const QRegularExpression inner(QStringLiteral("(<(?:h[1-6]|p|li|blockquote)\\b[^>]*data-source-line=\"(\\d+)\"[^>]*>)"));
			h.replace(inner, QStringLiteral("\\1<a name=\"L\\2\">\u200B</a>"));
			static const QRegularExpression outer(QStringLiteral("(<(?:table|hr|div)\\b[^>]*data-source-line=\"(\\d+)\"[^>]*>)"));
			h.replace(outer, QStringLiteral("<a name=\"L\\2\">\u200B</a>\\1"));
			// the alerts
			const Colors& c = g_colors;
			static const QRegularExpression alert(QStringLiteral("<div class=\"alert-callout alert-(\\w+)\"([^>]*)>\\s*<div class=\"alert-content\">(.*?)</div>\\s*</div>"),
				QRegularExpression::DotMatchesEverythingOption);
			QString out;
			qsizetype last = 0;
			for (auto it = alert.globalMatch(h); it.hasNext();)
			{
				const auto m = it.next();
				const QString kind = m.captured(1);
				const QString bar = c.alertBar.count(kind) ? c.alertBar.at(kind) : c.quoteBar;
				const QString bg = c.alertBg.count(kind) ? c.alertBg.at(kind) : c.quoteBg;
				QString title = kind;
				title[0] = title[0].toUpper();
				out += h.mid(last, m.capturedStart() - last);
				out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"8\" style=\"margin-top:6px; margin-bottom:6px;\"><tr><td width=\"4\" bgcolor=\"%1\"></td>"
									  "<td bgcolor=\"%2\"%3><p style=\"color:%1; font-weight:600;\">%4</p><p>%5</p></td></tr></table>")
						   .arg(bar, bg, m.captured(2), title, m.captured(3));
				last = m.capturedEnd();
			}
			out += h.mid(last);
			h = out;
			// the blockquotes: a bar on the left
			static const QRegularExpression quote(QStringLiteral("<blockquote([^>]*)>(.*?)</blockquote>"), QRegularExpression::DotMatchesEverythingOption);
			h.replace(quote,
				QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"6\" style=\"margin-top:4px; margin-bottom:4px;\"><tr><td width=\"4\" bgcolor=\"%1\"></td><td "
							   "bgcolor=\"%2\"\\1>\\2</td></tr></table>")
					.arg(c.quoteBar, c.quoteBg));
			// math and mermaid: their source, as code
			static const QRegularExpression block(QStringLiteral("<div class=\"(mermaid|kelk-math math-block)\"[^>]*>(.*?)</div>"), QRegularExpression::DotMatchesEverythingOption);
			h.replace(block, QStringLiteral("<pre>\\2</pre>"));
			static const QRegularExpression inlineMath(QStringLiteral("<span class=\"kelk-math katex-inline\"[^>]*>"));
			h.replace(inlineMath, QStringLiteral("<span style=\"font-family:monospace;\">"));
			h.remove(QStringLiteral("<bdi dir=\"ltr\">")).remove(QStringLiteral("<bdi dir=\"rtl\">")).remove(QStringLiteral("</bdi>"));
			// the table borders
			h.replace(QStringLiteral("<table data-source-line"), QStringLiteral("<table border=\"1\" cellspacing=\"0\" data-source-line"));
			if (!g_config.isSmartBiDiEnabled)
				h.remove(QStringLiteral(" dir=\"rtl\"")).remove(QStringLiteral(" dir=\"ltr\""));
			(void)doc;
			return h;
		}

		void render(bool force)
		{
			if (!g_visible)
				return;
			const std::string source = editorText();
			const std::string path = host().currentPath();
			if (!force && source == _lastSource && path == _lastPath)
				return;
			const bool samePath = path == _lastPath;
			const int scroll = view->verticalScrollBar()->value();
			_lastSource = source;
			_lastPath = path;

			const MarkdownDocument doc = MarkdownParser::Parse(QString::fromStdString(source).toStdWString());
			g_nplxCodeLineHtml = codeLineHtml;
			const PreviewComponents pc = HtmlExporter::GeneratePreviewComponents(doc, docTitle(), g_config.theme, g_config.zoomLevel, g_config.syncWithCaret,
				g_config.darkModeOverride, g_config.beardedVariant);
			g_nplxCodeLineHtml = nullptr;

			lines.clear();
			for (const MarkdownBlock& b : doc.blocks)
				lines.push_back(b.sourceLineStart);
			std::sort(lines.begin(), lines.end());
			lines.erase(std::unique(lines.begin(), lines.end()), lines.end());

			const QString base = QFileInfo(QString::fromStdString(path)).absolutePath();
			view->document()->setBaseUrl(QUrl::fromLocalFile(base + QLatin1Char('/')));
			view->setSearchPaths({ base });
			view->setHtml(QStringLiteral("<html><body>") + adapt(pc.bodyHtml, doc) + QStringLiteral("</body></html>"));
			view->applyWidth();

			outline->clear();
			static const QRegularExpression toc(QStringLiteral("<a href=\"#([^\"]+)\" class=\"toc-item toc-l(\\d)\"[^>]*>(.*?)</a>"));
			for (auto it = toc.globalMatch(QString::fromStdString(pc.tocHtml)); it.hasNext();)
			{
				const auto m = it.next();
				QTextDocument plain;
				plain.setHtml(m.captured(3));
				auto* item = new QListWidgetItem(QString((m.captured(2).toInt() - 1) * 2, QLatin1Char(' ')) + plain.toPlainText());
				item->setData(Qt::UserRole, m.captured(1));
				outline->addItem(item);
			}

			if (samePath)
				view->verticalScrollBar()->setValue(scroll);
			else
				view->verticalScrollBar()->setValue(0);
			if (g_config.syncWithCaret)
			{
				g_lastCaretLine = -1;
				scrollToCaret();
			}
			if (searchBar->isVisible())
				find(true, true);
		}

		void scrollToCaret()
		{
			const int line = static_cast<int>(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS))));
			if (line == g_lastCaretLine)
				return;
			g_lastCaretLine = line;
			scrollToLine(line);
		}

		void scrollToLine(int line)
		{
			auto it = std::upper_bound(lines.begin(), lines.end(), line);
			if (it == lines.begin())
			{
				view->verticalScrollBar()->setValue(0);
				return;
			}
			--it;
			// the block near the top third, as upstream's reader does
			view->scrollToAnchor(QStringLiteral("L%1").arg(*it));
			QScrollBar* sb = view->verticalScrollBar();
			sb->setValue(std::max(0, sb->value() - view->viewport()->height() / 3));
		}

		QSplitter* split;
		QListWidget* outline;
		View* view;
		QWidget* searchBar;
		QLineEdit* search;
		QLabel* searchInfo;
		QTimer renderTimer;
		std::vector<int> lines;

	private:
		std::string _lastSource, _lastPath;
	};

	// ---- commands
	class HideWatch : public QObject
	{
	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			if (o == g_reader.data() && e->type() == QEvent::Hide && g_visible && !g_reader->isVisible())
			{
				g_visible = false;
				g_userClosed = true;
				host().setMenuCheck(g_funcs[CMD_TOGGLE_PANEL], false);
			}
			return false;
		}
	};

	void ensurePanel()
	{
		if (g_reader)
			return;
		g_reader = new Reader;
		static HideWatch watch;
		g_reader->installEventFilter(&watch);
		static DockedWidgetData dock;
		dock.hClient = g_reader;
		dock.pszName = "Markdown Reader";
		dock.dlgID = CMD_TOGGLE_PANEL;
		dock.uMask = DWS_DF_CONT_RIGHT;
		dock.pszModuleName = "NppMarkdownNext.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
	}

	void setPanelVisible(bool visible)
	{
		if (!visible && !g_reader)
			return;
		ensurePanel();
		g_visible = visible;
		g_config.isPanelVisible = visible;
		host().npp(visible ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_reader.data()));
		host().setMenuCheck(g_funcs[CMD_TOGGLE_PANEL], visible);
		if (visible)
			g_reader->applyStyle();
		else
			g_reader->renderTimer.stop();
	}

	void togglePanel()
	{
		const bool show = !g_reader || !g_visible;
		g_userClosed = !show;
		setPanelVisible(show);
		saveConfig();
	}

	void applyAutoShow()
	{
		if (!g_config.autoShowPanel)
			return;
		if (host().currentPath().find('/') == std::string::npos)
		{
			if (sci(SCI_GETLENGTH) == 0)
				setPanelVisible(false);
			return;
		}
		const bool md = isMarkdownBuffer();
		if (md && !g_visible && !g_userClosed)
			setPanelVisible(true);
		else if (!md && g_visible)
		{
			setPanelVisible(false);
			g_userClosed = false;
		}
	}

	void requestRender(int delay = 300)
	{
		if (g_visible && g_reader)
			g_reader->renderTimer.start(delay);
	}

	void jumpToLine(int line)
	{
		const NppHandle ed = editor();
		const LRESULT pos = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
		sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(line));
		sci(SCI_GOTOPOS, static_cast<WPARAM>(pos));
		sci(SCI_SCROLLCARET);
		static_cast<QWidget*>(ed)->setFocus();
		sci(SCI_GRABFOCUS);
	}

	// upstream's IsTaskMarker / HandleCheckboxToggle
	void toggleTask(int line, char state)
	{
		if (sci(SCI_GETREADONLY) || line < 0 || line >= sci(SCI_GETLINECOUNT))
			return;
		std::string text = host().lineText(line);
		while (!text.empty() && (text.back() == '\r' || text.back() == '\n'))
			text.pop_back();
		static const QRegularExpression task(QStringLiteral("^\\s*(?:>\\s*)*(?:[-*+]|\\d+[.)])\\s+(\\[([ xX])\\])"));
		const QString q = QString::fromStdString(text);
		const auto m = task.match(q);
		if (!m.hasMatch())
		{
			requestRender(0);
			return;
		}
		const bool checked = m.captured(2) != QLatin1String(" ");
		if (checked != (state == 'x'))
		{
			requestRender(0);
			return;
		}
		const LRESULT start = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)) + q.left(m.capturedStart(1)).toUtf8().size();
		sci(SCI_SETSEL, static_cast<WPARAM>(start), start + 3);
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(checked ? "[ ]" : "[x]"));
		requestRender(0);
	}

	void copyHtml()
	{
		const MarkdownDocument doc = parseCurrent();
		const PreviewComponents pc = HtmlExporter::GeneratePreviewComponents(doc, docTitle(), g_config.theme, 1.0f, false, 0, g_config.beardedVariant);
		auto* mime = new QMimeData;
		mime->setHtml(QString::fromStdString(pc.bodyHtml));
		mime->setText(QString::fromStdWString(HtmlExporter::DocumentToPlainText(doc)));
		QApplication::clipboard()->setMimeData(mime);
		host().setStatus("Markdown Reader: rendered HTML copied");
	}

	void saveAsHtml()
	{
		const QString src = QString::fromStdString(host().currentPath());
		QFileInfo fi(src);
		const QString suggested = (fi.absolutePath().isEmpty() || !src.contains(QLatin1Char('/')) ? QDir::homePath() : fi.absolutePath()) + QLatin1Char('/')
			+ (fi.completeBaseName().isEmpty() ? QStringLiteral("document") : fi.completeBaseName()) + QStringLiteral(".html");
		const QString file = QFileDialog::getSaveFileName(QApplication::activeWindow(), QStringLiteral("Save As HTML"), suggested, QStringLiteral("HTML files (*.html *.htm)"));
		if (file.isEmpty())
			return;
		const std::string html = HtmlExporter::GeneratePreviewHtml(parseCurrent(), docTitle(), g_config.theme, 1.0f, false, 0, g_config.beardedVariant);
		QSaveFile out(file); // NPLX: upstream's WriteHtmlAtomically
		if (!out.open(QIODevice::WriteOnly) || out.write(html.data(), static_cast<qint64>(html.size())) != static_cast<qint64>(html.size()) || !out.commit())
			nplx::messageBox("Save As HTML", "The HTML file could not be saved:\n" + out.errorString().toStdString(), true);
	}

	void zoomBy(float delta)
	{
		g_config.zoomLevel = std::clamp(g_config.zoomLevel + delta, 0.5f, 3.0f);
		saveConfig();
		if (g_reader)
			g_reader->applyStyle();
	}
	void zoomReset()
	{
		g_config.zoomLevel = 1.0f;
		saveConfig();
		if (g_reader)
			g_reader->applyStyle();
	}

	void syncMenuChecks()
	{
		host().setMenuCheck(g_funcs[CMD_SYNC_CARET], g_config.syncWithCaret);
		host().setMenuCheck(g_funcs[CMD_TOGGLE_BIDI], g_config.isSmartBiDiEnabled);
		host().setMenuCheck(g_funcs[CMD_THEME_FOLLOW_NPP], g_config.theme == ReaderTheme::FollowNpp);
		host().setMenuCheck(g_funcs[CMD_THEME_LIGHT], g_config.theme == ReaderTheme::Light);
		host().setMenuCheck(g_funcs[CMD_THEME_DARK], g_config.theme == ReaderTheme::Dark);
	}

	void setTheme(ReaderTheme t)
	{
		g_config.theme = t;
		g_config.beardedVariant.clear();
		saveConfig();
		syncMenuChecks();
		if (g_reader && g_visible)
			g_reader->applyStyle();
	}

	// upstream's gear menu, as a dialog
	void openSettings()
	{
		QDialog d(QApplication::activeWindow());
		d.setObjectName(QStringLiteral("NppMarkdownNextSettings"));
		d.setWindowTitle(QStringLiteral("NppMarkdownNext - Settings"));
		auto* form = new QFormLayout(&d);
		auto* theme = new QComboBox;
		theme->setObjectName(QStringLiteral("theme"));
		for (const auto& e : kThemeCatalog)
		{
			QString label = QString::fromStdWString(std::wstring(e.label));
			if (e.id.starts_with(L"bearded-v-"))
				label = QStringLiteral("Bearded: ") + label;
			theme->addItem(label, QString::fromStdWString(std::wstring(e.id)));
		}
		theme->setCurrentIndex(std::max(0, theme->findData(QString::fromStdWString(g_config.ThemeId()))));
		auto* dark = new QComboBox;
		dark->addItems({ QStringLiteral("Follow Notepad++"), QStringLiteral("Light"), QStringLiteral("Dark") });
		dark->setCurrentIndex(g_config.darkModeOverride + 1);
		auto* font = new QComboBox;
		auto* height = new QComboBox;
		auto* width = new QComboBox;
		for (int v : { 15, 17, 19 })
			font->addItem(QStringLiteral("%1 px").arg(v), v);
		for (int v : { 150, 170, 190 })
			height->addItem(QStringLiteral("%1%").arg(v), v);
		for (int v : { 680, 860, 1100 })
			width->addItem(QStringLiteral("%1 px").arg(v), v);
		font->setCurrentIndex(font->findData(g_config.contentFontSizePx));
		height->setCurrentIndex(height->findData(g_config.contentLineHeightPercent));
		width->setCurrentIndex(width->findData(g_config.contentMaxWidthPx));
		auto* sync = new QCheckBox(QStringLiteral("Synchronize reader with caret position"));
		sync->setChecked(g_config.syncWithCaret);
		auto* outline = new QCheckBox(QStringLiteral("Show the outline"));
		outline->setChecked(g_config.showOutline);
		auto* bidi = new QCheckBox(QStringLiteral("Smart BiDi (Persian/Arabic RTL)"));
		bidi->setChecked(g_config.isSmartBiDiEnabled);
		auto* autoShow = new QCheckBox(QStringLiteral("Show the reader for Markdown files"));
		autoShow->setChecked(g_config.autoShowPanel);
		auto* ext = new QLineEdit(QString::fromStdWString(g_config.supportedExtensions));
		form->addRow(QStringLiteral("Theme:"), theme);
		form->addRow(QStringLiteral("Follow Notepad++ as:"), dark);
		form->addRow(QStringLiteral("Font size:"), font);
		form->addRow(QStringLiteral("Line height:"), height);
		form->addRow(QStringLiteral("Content width:"), width);
		form->addRow(sync);
		form->addRow(outline);
		form->addRow(bidi);
		form->addRow(autoShow);
		form->addRow(QStringLiteral("Markdown extensions:"), ext);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		form->addRow(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		if (d.exec() != QDialog::Accepted)
			return;
		g_config.SetThemeId(theme->currentData().toString().toStdWString());
		g_config.darkModeOverride = dark->currentIndex() - 1;
		g_config.contentFontSizePx = font->currentData().toInt();
		g_config.contentLineHeightPercent = height->currentData().toInt();
		g_config.contentMaxWidthPx = width->currentData().toInt();
		g_config.syncWithCaret = sync->isChecked();
		g_config.showOutline = outline->isChecked();
		g_config.isSmartBiDiEnabled = bidi->isChecked();
		g_config.autoShowPanel = autoShow->isChecked();
		if (!ext->text().trimmed().isEmpty())
			g_config.supportedExtensions = ext->text().trimmed().toStdWString();
		saveConfig();
		syncMenuChecks();
		if (g_reader && g_visible)
			g_reader->applyStyle();
	}

	void showAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Kelk Reader Edition: an ultra-lightweight native Markdown live reader panel based on Kelk.\nFeatures:\n\u2022 Pure Kelk Markdown Reader Core (GFM Tables, Task Lists, Code Blocks)\n\u2022 Kelk BiDiCore: Right-to-Left (Persian, Arabic, Urdu, Hebrew)\n\u2022 Light / Dark mode sync with Notepad++\n\u2022 Interactive Task Checkboxes & Caret Sync\n\u2022 Double-click to jump to editor line\n\u2022 100% Offline with zero external dependencies\nLicensed under the MIT License\n.: the reader is a Qt panel (no browser engine); Save As HTML writes the full Kelk reader page.");
	}

	struct Init
	{
		Init()
		{
			const struct
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			} items[NB_CMDS] = { { "Toggle Markdown Reader (Kelk)", togglePanel }, { "", nullptr },
				{ "Synchronize reader with caret position",
					[] {
						g_config.syncWithCaret = !g_config.syncWithCaret;
						saveConfig();
						syncMenuChecks();
						g_lastCaretLine = -1;
					} },
				{ "Smart BiDi (Persian/Arabic RTL)",
					[] {
						g_config.isSmartBiDiEnabled = !g_config.isSmartBiDiEnabled;
						saveConfig();
						syncMenuChecks();
						if (g_reader && g_visible)
							g_reader->applyStyle();
					} },
				{ "", nullptr }, { "Theme: Follow Notepad++", [] { setTheme(ReaderTheme::FollowNpp); } }, { "Theme: Light", [] { setTheme(ReaderTheme::Light); } },
				{ "Theme: Dark", [] { setTheme(ReaderTheme::Dark); } }, { "", nullptr }, { "Zoom In", [] { zoomBy(0.1f); } }, { "Zoom Out", [] { zoomBy(-0.1f); } },
				{ "Reset Zoom (100%)", zoomReset }, { "", nullptr }, { "Copy rendered HTML to clipboard", copyHtml }, { "Save As HTML...", saveAsHtml }, { "", nullptr },
				{ "About Markdown Reader...", showAbout }, { "Settings...", openSettings } };
			for (int i = 0; i < NB_CMDS; ++i)
			{
				nplx::setItemName(g_funcs[i], items[i].name);
				g_funcs[i]._pFunc = items[i].fn;
			}
			g_funcs[CMD_TOGGLE_PANEL]._pShKey = &g_toggleKey;
		}
	} init;

	void notify(SCNotification* n)
	{
		const void* from = n->nmhdr.hwndFrom;
		if (from == host().data()._scintillaMainHandle || from == host().data()._scintillaSecondHandle)
		{
			if (!g_ready || !g_visible || from != editor())
				return;
			if (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
			{
				if (isMarkdownBuffer())
					requestRender();
			}
			else if (n->nmhdr.code == SCN_UPDATEUI && g_config.syncWithCaret && g_reader)
				g_reader->scrollToCaret();
			return;
		}
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadConfig();
				g_ready = true;
				syncMenuChecks();
				if (g_config.isPanelVisible)
					setPanelVisible(true);
				applyAutoShow();
				break;
			case NPPN_BUFFERACTIVATED:
				if (!g_ready)
					break;
				applyAutoShow();
				g_lastCaretLine = -1;
				requestRender(0);
				break;
			case NPPN_FILESAVED:
			case NPPN_FILERENAMED:
				if (g_ready)
				{
					applyAutoShow();
					requestRender(0);
				}
				break;
			case NPPN_DARKMODECHANGED:
				if (g_reader && g_visible)
					g_reader->applyStyle();
				break;
			case NPPN_SHUTDOWN:
				if (g_ready)
				{
					g_config.isPanelVisible = g_visible;
					saveConfig();
				}
				g_ready = false;
				break;
			default: break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppMarkdownNext", g_funcs, NB_CMDS, notify, message)
