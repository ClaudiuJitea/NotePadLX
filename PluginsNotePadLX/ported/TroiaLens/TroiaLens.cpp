// NotePadLX rewrite of TroiaLens 0.1.4.3 by ufukt51 (C# with a WebView2/React panel, MIT),
// https://github.com/ufukt51/TroiaLensPlugin
//
// Analyses Canias ERP "TROIA CODE EXECUTION TRACE" files in a docked panel with the tabs Özet (score, grade, totals,
// trace information, findings), Çağrı ağacı (the method/event scopes with their statements, times and SQL counts),
// SQL (the queries grouped by their normalized text), Tekrarlar (queries and calls repeated in loops), Mesajlar,
// Hata/Uyarı and Dump: clicking a row goes to its line in the editor, moving the caret selects its statement in the
// call tree, and the method of the selected statement is highlighted in the editor (light yellow, the line dark
// yellow). The panel opens by itself for trace documents (".trace", or a ".txt" whose text is a trace) and hides
// for other documents unless opened from the menu; the analysis is redone on save and on a tab switch. Trace text
// is coloured in the editor (durations by slowness, scope lines, database lines, errors on a red background,
// warnings underlined). Double-clicking a word marks it everywhere in pink (again to unmark). Settings in
// <plugins config>/TroiaLens.ini [TroiaLens] as upstream (AutoOpen, AnalyzeOnTabSwitch, RowHighlight, SyntaxColors,
// Extensions). The texts are Turkish, as upstream.
//
// NPLX: the panel is native Qt widgets instead of the React web app (the same parser and analysis, rewritten in
// C++); no slide-over detail panel, parent-view modes, CSV/XLSX dump export, update check or developer tools; the
// detail of a row shows below the tabs.

#include <QApplication>
#include <QClipboard>
#include <QFileInfo>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>
#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "TroiaLensParser.h"

using nplx::host;
using namespace troia;

namespace
{
constexpr const char* kName = "TroiaLens";
constexpr int kLineRole = Qt::UserRole, kStmtRole = Qt::UserRole + 1, kDetailRole = Qt::UserRole + 2;

QString u(const char* s) { return QString::fromUtf8(s); }

// ----------------------------------------------------------------------------------------------- settings

struct Settings
{
	bool autoOpen = true, analyzeOnTabSwitch = true, rowHighlight = true, syntaxColors = true;
	QStringList extensions{ QStringLiteral(".trace") };

	void load()
	{
		nplx::Settings ini("TroiaLens");
		ini.load();
		autoOpen = ini.getBool("TroiaLens", "AutoOpen", true);
		analyzeOnTabSwitch = ini.getBool("TroiaLens", "AnalyzeOnTabSwitch", true);
		rowHighlight = ini.getBool("TroiaLens", "RowHighlight", true);
		syntaxColors = ini.getBool("TroiaLens", "SyntaxColors", true);
		const QString ext = QString::fromStdString(ini.get("TroiaLens", "Extensions", ".trace"));
		extensions.clear();
		for (QString e : ext.split(QRegularExpression(QStringLiteral("[;, ]")), Qt::SkipEmptyParts))
			extensions << (e.startsWith(QLatin1Char('.')) ? e : QLatin1Char('.') + e).toLower();
	}

	void save() const
	{
		nplx::Settings ini("TroiaLens");
		ini.load();
		ini.setBool("TroiaLens", "AutoOpen", autoOpen);
		ini.setBool("TroiaLens", "AnalyzeOnTabSwitch", analyzeOnTabSwitch);
		ini.setBool("TroiaLens", "RowHighlight", rowHighlight);
		ini.setBool("TroiaLens", "SyntaxColors", syntaxColors);
		if (!ini.hasSection("TroiaLens") || ini.get("TroiaLens", "Extensions").empty())
			ini.set("TroiaLens", "Extensions", extensions.join(QLatin1Char(';')).toStdString());
		ini.save();
	}
} g_settings;

FuncItem g_funcs[9];
enum
{
	kPanel,
	kAnalyze,
	kSep1,
	kAutoOpen,
	kTabSwitch,
	kRowHighlight,
	kSyntax,
	kSep2,
	kAbout
};

int g_indMethod = -1, g_indRow = -1, g_indWord = -1, g_indColor = -1, g_indWarn = -1, g_indError = -1;

bool isTraceDocument()
{
	const QString path = QString::fromStdString(host().currentPath()).toLower();
	for (const QString& e : g_settings.extensions)
		if (path.endsWith(e))
			return true;
	const LRESULT len = std::min<LRESULT>(host().sci(SCI_GETLENGTH), 1 << 20);
	if (len <= 0)
		return false;
	const std::string head = host().textRange(0, len);
	return looksLikeTrace(QByteArray::fromStdString(head));
}

void gotoLine(int fileLine, bool focus = false)
{
	if (fileLine <= 0)
		return;
	const LRESULT line = fileLine - 1;
	host().sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(line));
	host().sci(SCI_GOTOLINE, static_cast<WPARAM>(line));
	host().sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(std::max<LRESULT>(0, line - 5)));
	if (focus)
		host().sci(SCI_GRABFOCUS);
}

int allocIndicators()
{
	if (g_indMethod >= 0)
		return g_indMethod;
	int first = 0;
	if (!host().npp(NPPM_ALLOCATEINDICATOR, 6, reinterpret_cast<LPARAM>(&first)))
		first = 20;
	g_indMethod = first;
	g_indRow = first + 1;
	g_indWord = first + 2;
	g_indColor = first + 3;
	g_indWarn = first + 4;
	g_indError = first + 5;
	return first;
}

void styleIndicators()
{
	allocIndicators();
	int dark = static_cast<int>(host().npp(NPPM_ISDARKMODEENABLED));
	auto set = [](int ind, int style, int color, int alpha, bool under) {
		host().sci(SCI_INDICSETSTYLE, static_cast<WPARAM>(ind), style);
		host().sci(SCI_INDICSETFORE, static_cast<WPARAM>(ind), color);
		host().sci(SCI_INDICSETALPHA, static_cast<WPARAM>(ind), alpha);
		host().sci(SCI_INDICSETOUTLINEALPHA, static_cast<WPARAM>(ind), alpha);
		host().sci(SCI_INDICSETUNDER, static_cast<WPARAM>(ind), under);
	};
	// BGR colours
	set(g_indMethod, INDIC_STRAIGHTBOX, dark ? 0x204050 : 0xC0F0FF, 60, true);
	set(g_indRow, INDIC_STRAIGHTBOX, dark ? 0x206080 : 0x40D0FF, 110, true);
	set(g_indWord, INDIC_ROUNDBOX, 0xB469FF, 120, true);
	host().sci(SCI_INDICSETSTYLE, static_cast<WPARAM>(g_indColor), INDIC_TEXTFORE);
	host().sci(SCI_INDICSETFLAGS, static_cast<WPARAM>(g_indColor), SC_INDICFLAG_VALUEFORE);
	set(g_indWarn, INDIC_SQUIGGLE, 0x00A5FF, 255, false);
	set(g_indError, INDIC_STRAIGHTBOX, 0x3030E0, 70, true);
}

// ------------------------------------------------------------------------------------------- syntax colours

// the colours of the visible lines (and some around them) of a trace document
void paintSyntax()
{
	if (!g_settings.syntaxColors || !isTraceDocument())
		return;
	styleIndicators();
	const bool dark = host().npp(NPPM_ISDARKMODEENABLED) != 0;
	const LRESULT first = host().sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(host().sci(SCI_GETFIRSTVISIBLELINE)));
	const LRESULT lines = host().sci(SCI_LINESONSCREEN) + 1;
	const LRESULT from = std::max<LRESULT>(0, first - 100), to = std::min(host().sci(SCI_GETLINECOUNT), first + lines + 100);
	const LRESULT start = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(from)), end = host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(to - 1));
	for (int ind : { g_indColor, g_indWarn, g_indError })
	{
		host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(ind));
		host().sci(SCI_INDICATORCLEARRANGE, static_cast<WPARAM>(start), end - start);
	}
	static const QRegularExpression dur(QStringLiteral("^\\s*\\[(\\d+(?:[.,]\\d+)?)\\s*(ms|msec|sec|s|min|us|µs)\\]"), QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression scopeRef(QStringLiteral("\\[(.+?)\\s+(\\d+)\\]\\s*:"));
	auto color = [](LRESULT pos, LRESULT len, int bgr) {
		host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(g_indColor));
		host().sci(SCI_SETINDICATORVALUE, static_cast<WPARAM>(bgr | SC_INDICVALUEBIT));
		host().sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(pos), len);
	};
	const int grey = dark ? 0x909090 : 0x808080, orange = 0x0080E0, red = 0x0000D0, blue = dark ? 0xFFB060 : 0xA05000, purple = dark ? 0xE080D0 : 0x800080,
			  green = dark ? 0x80D080 : 0x308030;
	for (LRESULT l = from; l < to; ++l)
	{
		const LRESULT pos = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(l));
		const std::string raw = host().lineText(l);
		if (raw.size() > 4000)
			continue;
		const QString line = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
		auto bytes = [&](qsizetype i) { return static_cast<LRESULT>(line.left(i).toUtf8().size()); };
		const auto m = dur.match(line);
		if (m.hasMatch())
		{
			QString v = m.captured(1);
			double ms = v.replace(QLatin1Char(','), QLatin1Char('.')).toDouble();
			const QString unit = m.captured(2).toLower();
			if (unit == QLatin1String("s") || unit == QLatin1String("sec"))
				ms *= 1000;
			else if (unit == QLatin1String("min"))
				ms *= 60000;
			color(pos + bytes(m.capturedStart(0)), bytes(m.capturedEnd(0)) - bytes(m.capturedStart(0)), ms >= 1000 ? red : ms >= 200 ? orange : grey);
			const auto s = scopeRef.match(line, m.capturedEnd(0));
			if (s.hasMatch())
				color(pos + bytes(s.capturedStart(1)), bytes(s.capturedEnd(1)) - bytes(s.capturedStart(1)), blue);
			continue;
		}
		const QString t = line.trimmed();
		if (t.endsWith(QChar(0x258E)))
			color(pos, static_cast<LRESULT>(raw.size()), blue);
		else if (t.startsWith(QLatin1String("->DB")))
			color(pos, static_cast<LRESULT>(raw.size()), purple);
		else if (t.startsWith(QLatin1Char('+')) || t.startsWith(QLatin1Char('-')))
			color(pos, static_cast<LRESULT>(raw.size()), green);
		if (t.startsWith(QLatin1String("Error")))
		{
			host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(g_indError));
			host().sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(pos), static_cast<LRESULT>(raw.size()));
		}
		else if (t.startsWith(QLatin1String("Warning")) || t.contains(QLatin1String("!!Missing Parameter!!")))
		{
			host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(g_indWarn));
			host().sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(pos), static_cast<LRESULT>(raw.size()));
		}
	}
}

void clearIndicator(int ind)
{
	if (ind < 0)
		return;
	host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(ind));
	host().sci(SCI_INDICATORCLEARRANGE, 0, host().sci(SCI_GETLENGTH));
}

void fillLines(int ind, int firstLine, int lastLine) // 1-based, inclusive
{
	const LRESULT a = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(firstLine - 1));
	const LRESULT b = host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(lastLine - 1));
	host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(ind));
	host().sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(a), b - a);
}

// ------------------------------------------------------------------------------------------------- the panel

class Panel : public QWidget
{
public:
	QLabel* banner;
	QTabWidget* tabs;
	QTreeWidget *summary, *callTree, *sqlTable, *repeats, *messages, *issues, *dumps;
	QPlainTextEdit* detail;
	std::unique_ptr<Parsed> parsed;
	std::unique_ptr<Analysis> analysis;
	std::vector<QTreeWidgetItem*> stmtItems; // statement id -> call tree item
	std::vector<int> stmtOfLine;			 // file line -> statement id
	bool syncing = false;

	Panel()
	{
		setObjectName(QStringLiteral("TroiaLens"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(2, 2, 2, 2);
		banner = new QLabel(this);
		banner->setObjectName(QStringLiteral("banner"));
		banner->setWordWrap(true);
		banner->hide();
		layout->addWidget(banner);
		auto* split = new QSplitter(Qt::Vertical, this);
		tabs = new QTabWidget(split);
		tabs->setObjectName(QStringLiteral("tabs"));
		auto table = [&](const char* id, const char* title, QStringList headers) {
			auto* t = new QTreeWidget;
			t->setObjectName(QString::fromLatin1(id));
			t->setHeaderLabels(headers);
			t->setRootIsDecorated(QLatin1String(id) == QLatin1String("callTree"));
			t->setUniformRowHeights(true);
			t->header()->setStretchLastSection(true);
			tabs->addTab(t, u(title));
			connect(t, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* i) { onRow(i); });
			connect(t, &QTreeWidget::itemActivated, this, [](QTreeWidgetItem* i) { gotoLine(i->data(0, kLineRole).toInt(), true); });
			return t;
		};
		summary = table("summary", "Özet", { u("Bilgi"), u("Değer") });
		callTree = table("callTree", "Çağrı ağacı", { u("Satır"), u("Süre"), u("Öz süre"), u("SQL") });
		sqlTable = table("sql", "SQL", { u("Sorgu"), u("Adet"), u("Toplam"), u("En uzun"), u("Satır"), u("DB"), u("Önbellek") });
		repeats = table("repeats", "Tekrarlar", { u("Tür"), u("Ne"), u("Tek çalışmada"), u("Toplam"), u("DB"), u("Süre"), u("Döngü") });
		messages = table("messages", "Mesajlar", { u("Tür"), u("Modül"), u("No"), u("Metin"), u("Yer") });
		issues = table("issues", "Hata/Uyarı", { u("Tür"), u("Metin"), u("Yer") });
		dumps = table("dumps", "Dump", { u("Tablo"), u("DB adı"), u("Satır sayısı"), u("Yer") });
		callTree->installEventFilter(this);
		detail = new QPlainTextEdit(split);
		detail->setObjectName(QStringLiteral("detail"));
		detail->setReadOnly(true);
		detail->setLineWrapMode(QPlainTextEdit::WidgetWidth);
		split->setStretchFactor(0, 3);
		split->setStretchFactor(1, 1);
		layout->addWidget(split, 1);
	}

	bool eventFilter(QObject* o, QEvent* e) override
	{
		// Ctrl+C on a call tree row: every line of its method (or block) in the file
		if (o == callTree && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->matches(QKeySequence::Copy) && callTree->currentItem())
		{
			copyBlock(callTree->currentItem());
			return true;
		}
		return QWidget::eventFilter(o, e);
	}

	void copyBlock(QTreeWidgetItem* i)
	{
		int a = 0, b = 0;
		const int stmt = i->data(0, kStmtRole).toInt();
		if (stmt < 0 && parsed && i->data(0, kStmtRole + 3).isValid())
		{
			const Scope& s = parsed->scopes[static_cast<size_t>(i->data(0, kStmtRole + 3).toInt())];
			a = s.startLine;
			b = s.endLine;
		}
		else if (stmt >= 0)
		{
			const Statement& st = parsed->statements[static_cast<size_t>(stmt)];
			a = st.fileLine;
			b = st.fileLine + st.span;
		}
		if (a <= 0)
			return;
		const LRESULT pa = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(a - 1)), pb = host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(b - 1));
		const std::string t = host().textRange(pa, pb);
		QApplication::clipboard()->setText(QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size())));
	}

	static QTreeWidgetItem* row(QTreeWidget* t, const QStringList& cols, int fileLine, const QString& detail, int stmt = -1)
	{
		auto* i = new QTreeWidgetItem(t, cols);
		i->setData(0, kLineRole, fileLine);
		i->setData(0, kStmtRole, stmt);
		i->setData(0, kDetailRole, detail);
		return i;
	}

	QString stmtDetail(const Statement& st) const
	{
		QString d = QStringLiteral("%1 : %2   [%3, öz %4]\n\n%5").arg(parsed->scopes[static_cast<size_t>(st.scopeId)].name).arg(st.srcLine).arg(fmtMs(st.ms), fmtMs(st.exclMs), st.code);
		if (!st.trail.isEmpty())
			d += QStringLiteral("\n: ") + st.trail;
		if (st.sql && !st.sql->resolved.isEmpty())
			d += (st.sql->cached ? u("\n\n->DB CACHE ") : u("\n\n->DB ")) + st.sql->resolved;
		if (st.sql && st.sql->rows)
			d += u("\nSatır sayısı: ") + QString::number(*st.sql->rows);
		if (st.iterations && *st.iterations)
			d += u("\nDöngü: ") + QString::number(*st.iterations) + (st.loopRows ? QStringLiteral(" / ") + QString::number(*st.loopRows) : QString());
		if (!st.details.isEmpty())
			d += QStringLiteral("\n\n") + st.details.join(QLatin1Char('\n'));
		return d;
	}

	void analyzeDocument()
	{
		const std::string text = host().text();
		parsed = std::make_unique<Parsed>(parse(QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()))));
		analysis = std::make_unique<Analysis>(troia::analyze(*parsed));
		fill();
	}

	void showNotTrace()
	{
		banner->setText(u("Bu bir Troia trace dosyası değil"));
		banner->show();
		tabs->setEnabled(false);
	}

	void fill()
	{
		const Parsed& p = *parsed;
		const Analysis& a = *analysis;
		tabs->setEnabled(true);
		banner->setVisible(!p.warnings.isEmpty());
		banner->setText(p.warnings.join(QLatin1Char('\n')));
		for (QTreeWidget* t : { summary, callTree, sqlTable, repeats, messages, issues, dumps })
			t->clear();
		detail->clear();
		// summary
		const Totals& t = a.totals;
		auto sum = [&](const QString& k, const QString& v, int line = 0, const QString& det = QString()) { row(summary, { k, v }, line, det.isEmpty() ? k + QStringLiteral(": ") + v : det); };
		sum(u("Puan"), QStringLiteral("%1 (%2)").arg(a.score).arg(a.grade));
		sum(u("Toplam süre"), fmtMs(t.totalMs));
		sum(u("Satır"), QString::number(t.statements));
		sum(u("Metot / olay"), QString::number(t.scopes));
		sum(u("Derinlik"), QString::number(t.maxDepth));
		sum(u("SQL"), QStringLiteral("%1 (%2 DB, %3 önbellek, %4)").arg(t.sql).arg(t.sqlDb).arg(t.sqlCache).arg(fmtMs(t.sqlMs)));
		sum(u("Döngü"), QString::number(t.loops));
		sum(u("Mesaj"), QStringLiteral("%1 (%2 hata, %3 uyarı)").arg(t.messages).arg(t.errors).arg(t.warnings));
		sum(u("Hata / uyarı"), QStringLiteral("%1 / %2, %3 eksik parametre").arg(t.traceErrors).arg(t.traceWarnings).arg(t.missingParams));
		for (const auto& section : p.meta.sections)
			for (const auto& field : section.second)
				sum(field.first, field.second);
		static const char* const sev[] = { "Kritik", "Uyarı", "Bilgi" };
		for (const Finding& f : a.findings)
		{
			QTreeWidgetItem* i = row(summary, { u(sev[static_cast<int>(f.severity)]), f.title }, f.fileLine, f.title + QStringLiteral("\n\n") + f.detail);
			i->setToolTip(1, f.detail);
			i->setForeground(0, f.severity == Severity::Critical ? QColor(0xd0, 0x30, 0x30) : f.severity == Severity::Warning ? QColor(0xd0, 0x80, 0x00) : palette().color(QPalette::Text));
		}
		// call tree
		stmtItems.assign(p.statements.size(), nullptr);
		stmtOfLine.assign(static_cast<size_t>(p.lineCount) + 2, -1);
		std::function<void(int, QTreeWidgetItem*)> addScope = [&](int id, QTreeWidgetItem* parent) {
			const Scope& s = p.scopes[static_cast<size_t>(id)];
			for (int k : s.kids)
			{
				if (k < 0)
				{
					const Scope& c = p.scopes[static_cast<size_t>(~k)];
					auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(callTree);
					item->setText(0, c.name);
					item->setText(1, fmtMs(c.totalMs));
					item->setText(2, fmtMs(c.selfMs));
					item->setText(3, QString::number(c.totalSqlCount));
					item->setData(0, kLineRole, c.startLine);
					item->setData(0, kStmtRole, -1);
					item->setData(0, kStmtRole + 3, c.id);
					item->setData(0, kDetailRole, QStringLiteral("%1\n%2 – %3\n%4: %5, %6: %7").arg(c.name).arg(c.startLine).arg(c.endLine).arg(u("Süre"), fmtMs(c.totalMs), u("Öz süre"), fmtMs(c.selfMs)));
					QFont f = item->font(0);
					f.setBold(true);
					item->setFont(0, f);
					addScope(c.id, item);
				}
				else
				{
					const Statement& st = p.statements[static_cast<size_t>(k)];
					auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(callTree);
					item->setText(0, QString::number(st.srcLine) + QStringLiteral("  ") + st.code.section(QLatin1Char('\n'), 0, 0).left(200));
					item->setText(1, fmtMs(st.ms));
					item->setText(2, fmtMs(st.exclMs));
					item->setText(3, st.sql ? QStringLiteral("1") : QString());
					item->setData(0, kLineRole, st.fileLine);
					item->setData(0, kStmtRole, st.id);
					if (st.exclMs >= 1000)
						item->setForeground(2, QColor(0xd0, 0x30, 0x30));
					else if (st.exclMs >= 200)
						item->setForeground(2, QColor(0xd0, 0x80, 0x00));
					stmtItems[static_cast<size_t>(st.id)] = item;
					for (int l = st.fileLine; l <= st.fileLine + st.span && l < static_cast<int>(stmtOfLine.size()); ++l)
						stmtOfLine[static_cast<size_t>(l)] = st.id;
				}
			}
		};
		if (!p.scopes.empty())
			addScope(0, nullptr);
		callTree->expandToDepth(1);
		callTree->resizeColumnToContents(0);
		// SQL
		for (const SqlGroup& g : a.sqlGroups)
		{
			const Statement& first = p.statements[static_cast<size_t>(g.stmtIds.front())];
			row(sqlTable,
				{ g.normalized.left(300), QString::number(g.count), fmtMs(g.totalMs), fmtMs(g.maxMs), QString::number(g.rows), QString::number(g.dbHits), QString::number(g.cacheHits) },
				first.fileLine, g.normalized + u("\n\nTablolar: ") + g.tables.join(QStringLiteral(", ")) + u("\nYerler:\n") + g.locations.join(QLatin1Char('\n')), first.id);
		}
		for (const Repeat& r : a.repeats)
			row(repeats, { r.sql ? u("SQL") : u("Çağrı"), r.label.left(300), QString::number(r.maxPerRun), QString::number(r.count), QString::number(r.dbHits), fmtMs(r.totalMs), r.loopCode },
				r.sampleFileLine, r.label + u("\n\nDöngü (satır %1): ").arg(r.loopFileLine) + r.loopCode + u("\nDöngü çalışması: ") + QString::number(r.loopRuns));
		for (int id : a.messages)
		{
			const Statement& st = p.statements[static_cast<size_t>(id)];
			const MessageInfo& m = *st.message;
			row(messages, { m.type, m.module, m.number, m.text.left(300), p.scopes[static_cast<size_t>(st.scopeId)].name + QStringLiteral(" : ") + QString::number(st.srcLine) }, st.fileLine,
				stmtDetail(st), id);
		}
		static const char* const kinds[] = { "Hata", "Uyarı", "Eksik parametre" };
		for (const Issue& i : p.issues)
			row(issues, { u(kinds[static_cast<int>(i.kind)]), issueText(i).left(300), p.scopes[static_cast<size_t>(i.scopeId)].name }, i.fileLine,
				issueText(i) + (i.details.isEmpty() ? QString() : QStringLiteral("\n\n* ") + i.details.join(QStringLiteral("\n* "))), i.stmtId);
		for (const Dump& d : p.dumps)
			row(dumps, { d.name, d.dbName, QString::number(d.rowCount), p.scopes[static_cast<size_t>(d.scopeId)].name }, d.fileLine, d.lines.join(QLatin1Char('\n')));
		tabs->setTabVisible(tabs->indexOf(dumps), !p.dumps.empty());
		for (QTreeWidget* tw : { summary, sqlTable, repeats, messages, issues, dumps })
			for (int c = 0; c < tw->columnCount() - 1; ++c)
				tw->resizeColumnToContents(c);
	}

	void onRow(QTreeWidgetItem* i)
	{
		if (!i || !parsed)
			return;
		const int stmt = i->data(0, kStmtRole).toInt();
		QString d = i->data(0, kDetailRole).toString();
		if (d.isEmpty() && stmt >= 0)
			d = stmtDetail(parsed->statements[static_cast<size_t>(stmt)]);
		detail->setPlainText(d);
		if (syncing)
			return;
		syncing = true;
		gotoLine(i->data(0, kLineRole).toInt());
		highlightMethod(stmt >= 0 ? stmt : -1, i->data(0, kStmtRole + 3).isValid() ? i->data(0, kStmtRole + 3).toInt() : -1);
		syncing = false;
	}

	void highlightMethod(int stmt, int scopeId)
	{
		allocIndicators();
		clearIndicator(g_indMethod);
		clearIndicator(g_indRow);
		if (!g_settings.rowHighlight || !parsed)
			return;
		styleIndicators();
		if (stmt >= 0)
			scopeId = parsed->statements[static_cast<size_t>(stmt)].scopeId;
		if (scopeId > 0)
		{
			const Scope& s = parsed->scopes[static_cast<size_t>(scopeId)];
			fillLines(g_indMethod, s.startLine, std::max(s.startLine, s.endLine));
		}
		if (stmt >= 0)
		{
			const Statement& st = parsed->statements[static_cast<size_t>(stmt)];
			fillLines(g_indRow, st.fileLine, st.fileLine + st.span);
		}
	}

	// the caret moved in the editor: its statement in the call tree
	void followCaret()
	{
		if (syncing || !parsed || stmtOfLine.empty())
			return;
		const int line = static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)))) + 1;
		if (line >= static_cast<int>(stmtOfLine.size()))
			return;
		const int stmt = stmtOfLine[static_cast<size_t>(line)];
		if (stmt < 0 || !stmtItems[static_cast<size_t>(stmt)] || callTree->currentItem() == stmtItems[static_cast<size_t>(stmt)])
			return;
		syncing = true;
		callTree->setCurrentItem(stmtItems[static_cast<size_t>(stmt)]);
		callTree->scrollToItem(stmtItems[static_cast<size_t>(stmt)]);
		highlightMethod(stmt, -1);
		syncing = false;
	}
};

QPointer<Panel> g_panel;
bool g_visible = false, g_manual = false;
QSet<UINT_PTR> g_dismissed; // documents whose panel the user closed
QString g_markedWord;

void ensurePanel()
{
	if (g_panel)
		return;
	g_panel = new Panel;
	static DockedWidgetData dock;
	dock.hClient = g_panel;
	dock.pszName = kName;
	dock.dlgID = kPanel;
	dock.uMask = DWS_DF_CONT_RIGHT;
	dock.pszModuleName = "TroiaLens.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
}

void setVisible(bool visible)
{
	ensurePanel();
	host().npp(visible ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	g_visible = visible;
	host().setMenuCheck(g_funcs[kPanel], visible);
}

void analyzeCurrent()
{
	if (!g_panel)
		return;
	if (isTraceDocument())
		g_panel->analyzeDocument();
	else
		g_panel->showNotTrace();
}

void togglePanel()
{
	if (g_panel && g_visible && !g_panel->isVisible())
		g_visible = false;
	const UINT_PTR buffer = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
	if (g_visible)
	{
		setVisible(false);
		g_manual = false;
		if (isTraceDocument())
			g_dismissed.insert(buffer);
		return;
	}
	g_dismissed.remove(buffer);
	g_manual = true;
	setVisible(true);
	analyzeCurrent();
}

void analyzeCommand()
{
	g_dismissed.remove(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)));
	if (!g_visible)
		setVisible(true);
	analyzeCurrent();
}

void onBufferActivated()
{
	const UINT_PTR buffer = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
	const bool trace = isTraceDocument();
	if (trace && g_settings.autoOpen && !g_dismissed.contains(buffer) && !(g_panel && g_visible && g_panel->isVisible()))
	{
		setVisible(true);
		analyzeCurrent();
	}
	else if (!trace && g_visible && !g_manual)
		setVisible(false);
	else if (g_visible && g_settings.analyzeOnTabSwitch)
		analyzeCurrent();
	if (g_indMethod >= 0)
	{
		clearIndicator(g_indMethod);
		clearIndicator(g_indRow);
	}
	paintSyntax();
}

void toggleSetting(bool& value, int item)
{
	value = !value;
	host().setMenuCheck(g_funcs[item], value);
	g_settings.save();
}
void toggleAutoOpen() { toggleSetting(g_settings.autoOpen, kAutoOpen); }
void toggleTabSwitch() { toggleSetting(g_settings.analyzeOnTabSwitch, kTabSwitch); }
void toggleRowHighlight()
{
	toggleSetting(g_settings.rowHighlight, kRowHighlight);
	if (!g_settings.rowHighlight && g_indMethod >= 0)
	{
		clearIndicator(g_indMethod);
		clearIndicator(g_indRow);
	}
}
void toggleSyntax()
{
	toggleSetting(g_settings.syntaxColors, kSyntax);
	if (g_settings.syntaxColors)
		paintSyntax();
	else
		for (int ind : { g_indColor, g_indWarn, g_indError })
			clearIndicator(ind);
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, (u("Canias ERP Troia trace dosyalarını analiz eder.\nUzantılar: ") + g_settings.extensions.join(QStringLiteral(", ")) + u("\nAyarlar: ") + QString::fromStdString(host().pluginsConfigDir()) + u("/TroiaLens.ini\nMIT lisansı.")).toStdString());
}

// double click: the word marked everywhere, again to unmark
void markWord()
{
	allocIndicators();
	styleIndicators();
	const LRESULT pos = host().sci(SCI_GETCURRENTPOS);
	const LRESULT a = host().sci(SCI_WORDSTARTPOSITION, static_cast<WPARAM>(pos), 1), b = host().sci(SCI_WORDENDPOSITION, static_cast<WPARAM>(pos), 1);
	const QString word = QString::fromStdString(host().textRange(a, b));
	clearIndicator(g_indWord);
	if (word.isEmpty() || word == g_markedWord)
	{
		g_markedWord.clear();
		return;
	}
	g_markedWord = word;
	const QByteArray w = word.toUtf8();
	host().sci(SCI_SETSEARCHFLAGS, SCFIND_MATCHCASE | SCFIND_WHOLEWORD);
	host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(g_indWord));
	LRESULT from = 0;
	const LRESULT len = host().sci(SCI_GETLENGTH);
	for (int n = 0; n < 100000; ++n)
	{
		host().sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(from), len);
		const LRESULT f = host().sci(SCI_SEARCHINTARGET, static_cast<WPARAM>(w.size()), reinterpret_cast<LPARAM>(w.constData()));
		if (f < 0)
			break;
		const LRESULT e = host().sci(SCI_GETTARGETEND);
		host().sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(f), e - f);
		from = std::max(e, f + 1);
	}
}

FuncItem* menuItems()
{
	static bool built = false;
	if (!built)
	{
		built = true;
		g_settings.load();
		struct Item
		{
			const char* name;
			PFUNCPLUGINCMD f;
			char key;
		};
		const Item items[] = { { "TroiaLens paneli", togglePanel, 'T' }, { "Aktif dosyayı analiz et", analyzeCommand, 'Y' }, { nullptr, nullptr, 0 },
			{ "Trace dosyalarında paneli otomatik aç", toggleAutoOpen, 'O' }, { "Sekme değişince yeniden analiz et", toggleTabSwitch, 'E' },
			{ "Seçili satırın kod bloğunu renklendir", toggleRowHighlight, 'V' }, { "Sözdizimi renkleri", toggleSyntax, 'S' }, { nullptr, nullptr, 0 }, { "Hakkında", about, 0 } };
		static ShortcutKey keys[9];
		for (int i = 0; i < 9; ++i)
		{
			if (!items[i].name)
				continue;
			nplx::setItemName(g_funcs[i], items[i].name);
			g_funcs[i]._pFunc = items[i].f;
			if (items[i].key)
			{
				keys[i] = ShortcutKey{ true, true, true, static_cast<unsigned char>(items[i].key) };
				g_funcs[i]._pShKey = &keys[i];
			}
		}
		g_funcs[kAutoOpen]._init2Check = g_settings.autoOpen;
		g_funcs[kTabSwitch]._init2Check = g_settings.analyzeOnTabSwitch;
		g_funcs[kRowHighlight]._init2Check = g_settings.rowHighlight;
		g_funcs[kSyntax]._init2Check = g_settings.syntaxColors;
	}
	return g_funcs;
}

bool g_ready = false;

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			g_ready = true;
			onBufferActivated();
			break;
		case NPPN_BUFFERACTIVATED:
			if (g_ready)
				onBufferActivated();
			break;
		case NPPN_FILESAVED:
			if (g_visible && g_panel && isTraceDocument())
				g_panel->analyzeDocument();
			break;
		case NPPN_FILECLOSED:
			g_dismissed.remove(static_cast<UINT_PTR>(n->nmhdr.idFrom));
			break;
		case NPPN_DARKMODECHANGED:
		case NPPN_WORDSTYLESUPDATED:
			if (g_ready)
				paintSyntax();
			break;
		case SCN_UPDATEUI:
			if (!g_ready || n->nmhdr.hwndFrom != host().currentView())
				break;
			if (n->updated & (SC_UPDATE_V_SCROLL | SC_UPDATE_CONTENT))
				paintSyntax();
			if ((n->updated & SC_UPDATE_SELECTION) && g_panel && g_visible)
				g_panel->followCaret();
			break;
		case SCN_DOUBLECLICK:
			if (g_ready && n->nmhdr.hwndFrom == host().currentView() && isTraceDocument())
				markWord();
			break;
		case NPPN_SHUTDOWN:
			g_panel = nullptr; // NotePadLX owns the docked widget
			g_visible = false;
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 9, onNotify, onMessage)

// NPLX: for the tests: the panel; the parser and analysis on a text: statements, scopes, sql groups, score
NPLX_PLUGIN_EXPORT void* nplxTroiaLensWidget() { return static_cast<QWidget*>(g_panel.data()); }
NPLX_PLUGIN_EXPORT void nplxTroiaLensAnalyze(const char* text, int* out)
{
	const Parsed p = parse(QString::fromUtf8(text));
	const Analysis a = analyze(p);
	out[0] = static_cast<int>(p.statements.size());
	out[1] = static_cast<int>(p.scopes.size()) - 1;
	out[2] = static_cast<int>(a.sqlGroups.size());
	out[3] = a.score;
	out[4] = static_cast<int>(a.repeats.size());
	out[5] = static_cast<int>(p.issues.size());
	out[6] = static_cast<int>(std::llround(a.totals.totalMs));
}
