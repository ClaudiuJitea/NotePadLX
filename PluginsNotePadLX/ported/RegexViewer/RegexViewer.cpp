// Datamodder Regex Viewer for NotePadLX: the Notepad++ plugin "Datamodder Regex Viewer" 1.3.1.1 on the NotePadLX
// plugin kit.
//
// MIT License, Copyright (c) 2026 Datamodder; NotePadLX port: Copyright (c) 2026 the NotePadLX authors (see LICENSE).
//
// Upstream's extraction, flavours, parser, explanation and matcher (Boost.Regex, the engine of NotePadLX's own Find)
// are in upstream/, nearly unchanged. Rewritten in Qt: the docked panel (panel.cpp: the paste box, the pattern with
// its groups coloured, the explanation, the list of matches, Replace / Replace all, the split view bar), the worker
// thread, the settings dialog with its profiles (settings_dialog.cpp; <config>/RegexViewer.ini and
// <config>/RegexViewer_profiles/*.json), the about box and the menu (dllmain.cpp). The document is matched on
// wchar_t text as upstream, here whole code points (wchar_t is 32 bits on Linux).

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableView>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "NplxPluginKit.h"
#include "menuCmdID.h"
#include "PluginDockingQt.h"
#include "upstream/encoding.h"
#include "upstream/explain.h"
#include "upstream/extract.h"
#include "upstream/flavor.h"
#include "upstream/matcher.h"
#include "upstream/util.h"

using namespace rv;

namespace
{
	using nplx::host;
	using Pos = Sci_Position;

	const char* const TITLE = "Datamodder Regex Viewer";
	const char* const VERSION = "1.3.1.1";
	constexpr int NGROUP_COLORS = 8;

	// ---- settings.h / settings_dialog.cpp
	enum class MatchLike
	{
		NotepadPP, Source, Fixed
	};
	struct ViewerSettings
	{
		MatchLike match_like = MatchLike::NotepadPP;
		Flavor fixed = Flavor::Python;
		int budget_s = 2;
		int large_mb = 5;
		bool match_box = true;
		int max_list = 10000;
		bool rerun_on_edit = true;
	};
	ViewerSettings g_settings;

	const char* like_key(MatchLike m) { return m == MatchLike::Source ? "source" : m == MatchLike::Fixed ? "fixed" : "npp"; }
	MatchLike like_from(const std::string& s) { return s == "source" ? MatchLike::Source : s == "fixed" ? MatchLike::Fixed : MatchLike::NotepadPP; }

	void clamp(ViewerSettings& s)
	{
		if (s.budget_s < 1)
			s.budget_s = 2;
		if (s.budget_s > 60)
			s.budget_s = 60;
		if (s.large_mb < 1)
			s.large_mb = 5;
		if (s.max_list < 100)
			s.max_list = 10000;
		if (s.fixed == Flavor::NotepadPP)
			s.fixed = Flavor::Python;
	}

	nplx::Settings& ini()
	{
		static nplx::Settings s("RegexViewer");
		return s;
	}

	void save_settings()
	{
		nplx::Settings& f = ini();
		f.set("Matching", "MatchLike", like_key(g_settings.match_like));
		f.set("Matching", "FixedFlavor", flavor_key(g_settings.fixed));
		f.setInt("Matching", "BudgetSeconds", g_settings.budget_s);
		f.setInt("Matching", "LargeFileMB", g_settings.large_mb);
		f.setInt("Highlighting", "MatchBox", g_settings.match_box ? 1 : 0);
		f.setInt("Highlighting", "MaxList", g_settings.max_list);
		f.setInt("General", "RerunOnEdit", g_settings.rerun_on_edit ? 1 : 0);
		f.save();
	}

	void load_settings()
	{
		nplx::Settings& f = ini();
		f.load();
		g_settings.match_like = like_from(f.get("Matching", "MatchLike", "npp"));
		flavor_from_key(f.get("Matching", "FixedFlavor", "python"), g_settings.fixed);
		g_settings.budget_s = f.getInt("Matching", "BudgetSeconds", 2);
		g_settings.large_mb = f.getInt("Matching", "LargeFileMB", 5);
		g_settings.match_box = f.getInt("Highlighting", "MatchBox", 1) != 0;
		g_settings.max_list = f.getInt("Highlighting", "MaxList", 10000);
		g_settings.rerun_on_edit = f.getInt("General", "RerunOnEdit", 1) != 0;
		clamp(g_settings);
	}

	std::string settings_to_json(const ViewerSettings& s)
	{
		std::string j = "{\n";
		j += std::string("  \"match_like\": \"") + like_key(s.match_like) + "\",\n";
		j += std::string("  \"fixed_flavor\": \"") + flavor_key(s.fixed) + "\",\n";
		j += "  \"budget_s\": " + std::to_string(s.budget_s) + ",\n";
		j += "  \"large_mb\": " + std::to_string(s.large_mb) + ",\n";
		j += std::string("  \"match_box\": ") + (s.match_box ? "true" : "false") + ",\n";
		j += "  \"max_list\": " + std::to_string(s.max_list) + ",\n";
		j += std::string("  \"rerun_on_edit\": ") + (s.rerun_on_edit ? "true" : "false") + "\n";
		return j + "}\n";
	}
	std::string jget_str(const std::string& j, const char* key, const std::string& def)
	{
		const std::string pat = std::string("\"") + key + "\": \"";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return def;
		p += pat.size();
		const auto e = j.find('"', p);
		return e == std::string::npos ? def : j.substr(p, e - p);
	}
	int jget_int(const std::string& j, const char* key, int def)
	{
		const std::string pat = std::string("\"") + key + "\": ";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return def;
		p += pat.size();
		return (p < j.size() && (std::isdigit(static_cast<unsigned char>(j[p])) || j[p] == '-')) ? std::atoi(j.c_str() + p) : def;
	}
	bool jget_bool(const std::string& j, const char* key, bool def)
	{
		const std::string pat = std::string("\"") + key + "\": ";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return def;
		p += pat.size();
		if (j.compare(p, 4, "true") == 0)
			return true;
		if (j.compare(p, 5, "false") == 0)
			return false;
		return def;
	}
	ViewerSettings settings_from_json(const std::string& j)
	{
		ViewerSettings s;
		s.match_like = like_from(jget_str(j, "match_like", "npp"));
		flavor_from_key(jget_str(j, "fixed_flavor", "python"), s.fixed);
		s.budget_s = jget_int(j, "budget_s", s.budget_s);
		s.large_mb = jget_int(j, "large_mb", s.large_mb);
		s.match_box = jget_bool(j, "match_box", s.match_box);
		s.max_list = jget_int(j, "max_list", s.max_list);
		s.rerun_on_edit = jget_bool(j, "rerun_on_edit", s.rerun_on_edit);
		return s;
	}

	QString profilesDir() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/RegexViewer_profiles"); }

	// ---- the editor
	NppHandle editor() { return host().currentView(); }
	LRESULT sci(NppHandle h, UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sciOn(h, m, w, l); }
	QWidget* widgetOf(NppHandle h) { return static_cast<QWidget*>(h); }
	bool dark() { return host().npp(NPPM_ISDARKMODEENABLED) != 0; }

	std::wstring thousands(size_t n)
	{
		const std::wstring d = std::to_wstring(n);
		std::wstring o;
		for (size_t i = 0; i < d.size(); ++i)
		{
			if (i && (d.size() - i) % 3 == 0)
				o += L',';
			o += d[i];
		}
		return o;
	}
	QString q(const std::wstring& w) { return QString::fromStdWString(w); }

	// ---- colours / indicators
	const QColor GROUP_COLORS[NGROUP_COLORS] = { QColor(255, 193, 7), QColor(3, 169, 244), QColor(76, 175, 80), QColor(233, 30, 99),
		QColor(156, 39, 176), QColor(255, 87, 34), QColor(0, 150, 136), QColor(205, 220, 57) };
	int bgr(const QColor& c) { return c.red() | (c.green() << 8) | (c.blue() << 16); }

	int g_ind = 0;                    // the match box; the group colours follow
	int g_ncolors = NGROUP_COLORS;    // NPLX: fewer when NotePadLX has not that many indicators left for plugins
	int group_indicator(int g) { return g_ind + 1 + ((g - 1) % g_ncolors); }

	void style_indicators(NppHandle h)
	{
		if (!h || !g_ind)
			return;
		const int alpha = dark() ? 110 : 80;
		sci(h, SCI_INDICSETSTYLE, static_cast<WPARAM>(g_ind), INDIC_STRAIGHTBOX);
		sci(h, SCI_INDICSETFORE, static_cast<WPARAM>(g_ind), dark() ? bgr(QColor(176, 190, 197)) : bgr(QColor(96, 125, 139)));
		sci(h, SCI_INDICSETALPHA, static_cast<WPARAM>(g_ind), 30);
		sci(h, SCI_INDICSETOUTLINEALPHA, static_cast<WPARAM>(g_ind), 200);
		sci(h, SCI_INDICSETUNDER, static_cast<WPARAM>(g_ind), 1);
		for (int k = 0; k < g_ncolors; ++k)
		{
			const WPARAM ind = static_cast<WPARAM>(g_ind + 1 + k);
			sci(h, SCI_INDICSETSTYLE, ind, INDIC_FULLBOX);
			sci(h, SCI_INDICSETFORE, ind, bgr(GROUP_COLORS[k]));
			sci(h, SCI_INDICSETALPHA, ind, alpha);
			sci(h, SCI_INDICSETOUTLINEALPHA, ind, 0);
			sci(h, SCI_INDICSETUNDER, ind, 1);
		}
	}

	void clear_indicators(NppHandle h)
	{
		if (!h || !g_ind)
			return;
		const LRESULT len = sci(h, SCI_GETLENGTH);
		for (int k = 0; k <= g_ncolors; ++k)
		{
			sci(h, SCI_SETINDICATORCURRENT, static_cast<WPARAM>(g_ind + k));
			sci(h, SCI_INDICATORCLEARRANGE, 0, len);
		}
	}
	void clear_both()
	{
		clear_indicators(host().data()._scintillaMainHandle);
		clear_indicators(host().data()._scintillaSecondHandle);
	}

	void fill(NppHandle h, int ind, size_t b, size_t e)
	{
		if (e <= b)
			return;
		sci(h, SCI_SETINDICATORCURRENT, static_cast<WPARAM>(ind));
		sci(h, SCI_INDICATORFILLRANGE, b, static_cast<LPARAM>(e - b));
	}

	// ---- state (panel.cpp)
	struct Result
	{
		int run = 0;
		bool partial = false;
		std::shared_ptr<TextMap> tm;
		MatchRun mr;
		size_t source_count = static_cast<size_t>(-1);
		long ms = 0;
	};

	struct Job
	{
		int run = 0;
		std::string bytes;
		unsigned codepage = SC_CP_UTF8;
		Prepared prep, prep_source;
		bool count_source = false;
		size_t scope_b = 0, scope_e = static_cast<size_t>(-1);
		size_t vis_b = 0, vis_e = static_cast<size_t>(-1);
		bool two_stage = false;
		size_t max_items = 10000;
		unsigned budget_ms = 2000;
		bool with_repl = false;
	};

	std::atomic<int> g_run{ 0 };
	std::vector<Candidate> g_cands;
	int g_cand = -1;
	Prepared g_prep;
	bool g_prep_ok = false;
	std::wstring g_compile_error;
	bool g_repl_user = false;
	int g_like = 0; // 0 Notepad++, 1 the source, 2.. the flavours
	std::shared_ptr<Result> g_res;
	bool g_doc_dirty = false;
	NppHandle g_res_editor = nullptr;
	size_t g_pending_select = static_cast<size_t>(-1);
	bool g_split = false;
	bool g_visible = false;
	std::wstring g_status_extra;

	Flavor effective_flavor()
	{
		if (g_like == 0)
			return Flavor::NotepadPP;
		if (g_like == 1)
			return g_cand >= 0 && g_cands[g_cand].recognised ? g_cands[g_cand].flavor : Flavor::NotepadPP;
		return static_cast<Flavor>(g_like - 1);
	}

	std::wstring cell_text(const std::wstring& t)
	{
		std::wstring o;
		for (wchar_t c : t)
		{
			if (o.size() > 200)
			{
				o += L"...";
				break;
			}
			o += c == L'\n' ? L'\x23CE' : (c == L'\r' || c == L'\t') ? L' ' : c;
		}
		return o;
	}

	// the matches, as many rows as there are, made when shown
	class MatchModel : public QAbstractTableModel
	{
	public:
		void reset(std::vector<QString> columns)
		{
			beginResetModel();
			_columns = std::move(columns);
			endResetModel();
		}
		int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() || !g_res ? 0 : static_cast<int>(g_res->mr.items.size()); }
		int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(_columns.size()); }
		QVariant headerData(int section, Qt::Orientation o, int role) const override
		{
			if (o == Qt::Horizontal && role == Qt::DisplayRole && section >= 0 && section < static_cast<int>(_columns.size()))
				return _columns[section];
			return {};
		}
		QVariant data(const QModelIndex& index, int role) const override
		{
			if (role != Qt::DisplayRole || !g_res || index.row() >= static_cast<int>(g_res->mr.items.size()))
				return {};
			const MatchItem& m = g_res->mr.items[index.row()];
			const std::wstring& text = g_res->tm->text();
			const int col = index.column();
			if (col == 0)
				return index.row() + 1;
			if (col == 1)
				return g_doc_dirty ? QVariant() : QVariant(static_cast<qlonglong>(sci(g_res_editor, SCI_LINEFROMPOSITION, g_res->tm->to_byte(m.groups[0].start)) + 1));
			if (col == 2)
				return q(cell_text(text.substr(m.groups[0].start, m.groups[0].end - m.groups[0].start)));
			const size_t g = static_cast<size_t>(col) - 2;
			if (g < m.groups.size())
				return m.groups[g].start >= 0 ? q(cell_text(text.substr(m.groups[g].start, m.groups[g].end - m.groups[g].start))) : QStringLiteral("\u2014");
			return q(cell_text(m.replaced));
		}

	private:
		std::vector<QString> _columns;
	};

	// ---- the panel
	class Panel;
	QPointer<Panel> g_panel;
	void start_run();
	void schedule_run(int delay = 250);
	void prepare_current();
	void select_candidate(int k);
	void go(int dir);
	void replace_current();
	void replace_all();
	void copy_for_find();
	void close_second_view();
	void do_extract();
	void select_match(const MatchItem& m, bool focus_editor);

	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("RegexViewerPanel"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(6, 6, 6, 6);
			layout->setSpacing(4);

			auto* top = new QHBoxLayout;
			top->addWidget(new QLabel(QStringLiteral("Paste the regex, or the code / AI answer that contains it:")), 1);
			auto* pasteBtn = button(QStringLiteral("Paste"), QStringLiteral("pasteButton"));
			auto* clearBtn = button(QStringLiteral("Clear"), QStringLiteral("clearButton"));
			top->addWidget(pasteBtn);
			top->addWidget(clearBtn);
			layout->addLayout(top);

			paste = new QPlainTextEdit;
			paste->setObjectName(QStringLiteral("paste"));
			paste->setFixedHeight(70);
			paste->setFont(mono());
			layout->addWidget(paste);

			auto* foundRow = new QHBoxLayout;
			found = new QLabel;
			found->setObjectName(QStringLiteral("found"));
			found->setTextFormat(Qt::PlainText);
			candidates = new QComboBox;
			candidates->setObjectName(QStringLiteral("candidates"));
			candidates->setMaximumWidth(320);
			candidates->hide();
			foundRow->addWidget(found, 1);
			foundRow->addWidget(candidates);
			layout->addLayout(foundRow);

			auto* patternRow = new QHBoxLayout;
			auto* pl = new QLabel(QStringLiteral("Pattern:"));
			pl->setFixedWidth(86);
			pattern = new QTextBrowser;
			pattern->setObjectName(QStringLiteral("pattern"));
			pattern->setFixedHeight(26);
			pattern->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			pattern->setLineWrapMode(QTextEdit::NoWrap);
			pattern->setFont(mono());
			patternRow->addWidget(pl);
			patternRow->addWidget(pattern, 1);
			layout->addLayout(patternRow);

			auto* replRow = new QHBoxLayout;
			auto* rl = new QLabel(QStringLiteral("Replace with:"));
			rl->setFixedWidth(86);
			replace = new QLineEdit;
			replace->setObjectName(QStringLiteral("replace"));
			replNpp = new QLabel;
			replNpp->setObjectName(QStringLiteral("replNpp"));
			replNpp->setTextFormat(Qt::PlainText);
			btnReplace = button(QStringLiteral("Replace"), QStringLiteral("replaceButton"));
			btnReplaceAll = button(QStringLiteral("Replace all"), QStringLiteral("replaceAllButton"));
			replRow->addWidget(rl);
			replRow->addWidget(replace, 1);
			replRow->addWidget(replNpp, 1);
			replRow->addWidget(btnReplace);
			replRow->addWidget(btnReplaceAll);
			layout->addLayout(replRow);

			middle = new QStackedWidget;
			auto* split = new QSplitter(Qt::Horizontal);
			explanation = new QTextBrowser;
			explanation->setObjectName(QStringLiteral("explanation"));
			explanation->setLineWrapMode(QTextEdit::NoWrap);
			explanation->setFont(mono());
			list = new QTableView;
			list->setObjectName(QStringLiteral("matches"));
			list->setModel(&model);
			list->setSelectionBehavior(QAbstractItemView::SelectRows);
			list->setSelectionMode(QAbstractItemView::SingleSelection);
			list->verticalHeader()->hide();
			list->horizontalHeader()->setStretchLastSection(true);
			split->addWidget(explanation);
			split->addWidget(list);
			split->setStretchFactor(0, 45);
			split->setStretchFactor(1, 55);
			middle->addWidget(split);
			auto* bar = new QWidget;
			auto* barLayout = new QHBoxLayout(bar);
			auto* barText = new QLabel(QStringLiteral("  Regex Viewer doesn't work with a split view. Close the second view (or move its tabs back) to continue."));
			barText->setWordWrap(true);
			bar->setStyleSheet(QStringLiteral("background-color: rgb(198,40,40); color: white;"));
			auto* closeView = button(QStringLiteral("Close second view"), QStringLiteral("closeViewButton"));
			barLayout->addWidget(barText, 1);
			barLayout->addWidget(closeView, 0, Qt::AlignTop);
			auto* barPage = new QWidget;
			auto* barPageLayout = new QVBoxLayout(barPage);
			barPageLayout->setContentsMargins(0, 0, 0, 0);
			barPageLayout->addWidget(bar);
			barPageLayout->addStretch();
			middle->addWidget(barPage);
			layout->addWidget(middle, 1);

			auto* bottom = new QHBoxLayout;
			like = new QComboBox;
			like->setObjectName(QStringLiteral("like"));
			like->addItem(QStringLiteral("Match like Notepad++"));
			like->addItem(QStringLiteral("Match like the source"));
			for (int f = 1; f < static_cast<int>(Flavor::Count); ++f)
				like->addItem(QStringLiteral("Match like ") + q(flavor_name(static_cast<Flavor>(f))));
			g_like = g_settings.match_like == MatchLike::Source ? 1 : g_settings.match_like == MatchLike::Fixed ? static_cast<int>(g_settings.fixed) + 1 : 0;
			like->setCurrentIndex(g_like);
			bottom->addWidget(like);
			for (auto [box, text] : { std::pair{ &flagI, "i" }, { &flagM, "m" }, { &flagS, "s" }, { &flagX, "x" } })
			{
				*box = new QCheckBox(QString::fromLatin1(text));
				(*box)->setObjectName(QStringLiteral("flag") + QString::fromLatin1(text).toUpper());
				bottom->addWidget(*box);
				connect(*box, &QCheckBox::clicked, this, [] { prepare_current(); });
			}
			scope = new QComboBox;
			scope->setObjectName(QStringLiteral("scope"));
			scope->addItems({ QStringLiteral("Document"), QStringLiteral("Selection") });
			bottom->addWidget(scope);
			bottom->addStretch();
			auto* copy = button(QStringLiteral("Copy for Notepad++ Find"), QStringLiteral("copyButton"));
			auto* prev = button(QStringLiteral("\u25C0"), QStringLiteral("prevButton"));
			auto* next = button(QStringLiteral("\u25B6"), QStringLiteral("nextButton"));
			bottom->addWidget(copy);
			bottom->addWidget(prev);
			bottom->addWidget(next);
			layout->addLayout(bottom);

			status = new QLabel;
			status->setObjectName(QStringLiteral("status"));
			status->setTextFormat(Qt::PlainText);
			layout->addWidget(status);

			extractTimer.setSingleShot(true);
			extractTimer.setInterval(250);
			runTimer.setSingleShot(true);
			connect(&extractTimer, &QTimer::timeout, this, [] { do_extract(); });
			connect(&runTimer, &QTimer::timeout, this, [] { start_run(); });
			connect(paste, &QPlainTextEdit::textChanged, this, [this] {
				if (!_settingPaste)
					extractTimer.start();
			});
			connect(pasteBtn, &QPushButton::clicked, this, [] {
				g_panel->setPaste(QApplication::clipboard()->text());
			});
			connect(clearBtn, &QPushButton::clicked, this, [this] {
				paste->clear();
				paste->setFocus();
			});
			connect(candidates, &QComboBox::activated, this, [](int k) { select_candidate(k); });
			connect(like, &QComboBox::activated, this, [](int k) {
				g_like = k;
				prepare_current();
			});
			connect(scope, &QComboBox::activated, this, [] { schedule_run(0); });
			connect(replace, &QLineEdit::textEdited, this, [] {
				if (g_cand >= 0)
				{
					g_repl_user = true;
					prepare_current();
				}
			});
			connect(btnReplace, &QPushButton::clicked, this, [] { replace_current(); });
			connect(btnReplaceAll, &QPushButton::clicked, this, [] { replace_all(); });
			connect(copy, &QPushButton::clicked, this, [] { copy_for_find(); });
			connect(prev, &QPushButton::clicked, this, [] { go(-1); });
			connect(next, &QPushButton::clicked, this, [] { go(+1); });
			connect(closeView, &QPushButton::clicked, this, [] { close_second_view(); });
			connect(list, &QTableView::activated, this, [](const QModelIndex& i) {
				if (g_res && !g_doc_dirty && i.row() < static_cast<int>(g_res->mr.items.size()))
					select_match(g_res->mr.items[i.row()], true);
			});
			connect(list->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex& i) {
				if (!_selecting && g_res && !g_doc_dirty && i.isValid() && i.row() < static_cast<int>(g_res->mr.items.size()))
					select_match(g_res->mr.items[i.row()], false);
			});
		}

		void setPaste(const QString& text)
		{
			_settingPaste = true;
			paste->setPlainText(text);
			_settingPaste = false;
			extractTimer.stop();
			do_extract();
			paste->setFocus();
		}

		Flags flags() const
		{
			Flags f;
			f.i = flagI->isChecked();
			f.m = flagM->isChecked();
			f.s = flagS->isChecked();
			f.x = flagX->isChecked();
			return f;
		}
		void setFlags(const Flags& f)
		{
			flagI->setChecked(f.i);
			flagM->setChecked(f.m);
			flagS->setChecked(f.s);
			flagX->setChecked(f.x);
		}
		void selectRow(int k)
		{
			_selecting = true;
			list->selectRow(k);
			list->scrollTo(model.index(k, 0));
			_selecting = false;
		}

		QPlainTextEdit* paste;
		QLabel *found, *replNpp, *status;
		QComboBox *candidates, *like, *scope;
		QTextBrowser *pattern, *explanation;
		QLineEdit* replace;
		QPushButton *btnReplace, *btnReplaceAll;
		QStackedWidget* middle;
		QTableView* list;
		MatchModel model;
		QCheckBox *flagI, *flagM, *flagS, *flagX;
		QTimer extractTimer, runTimer;

	private:
		static QFont mono()
		{
			QFont f(QStringLiteral("monospace"));
			f.setStyleHint(QFont::TypeWriter);
			return f;
		}
		QPushButton* button(const QString& text, const QString& name)
		{
			auto* b = new QPushButton(text);
			b->setObjectName(name);
			return b;
		}
		bool _settingPaste = false;
		bool _selecting = false;
	};

	void set_status(const std::wstring& s)
	{
		if (g_panel)
			g_panel->status->setText(q(s));
	}

	std::wstring doc_name()
	{
		char name[4096] = {};
		host().npp(NPPM_GETFILENAME_UTF8, sizeof name, reinterpret_cast<LPARAM>(name));
		return widen(name);
	}

	std::wstring like_text() { return L"matching like " + std::wstring(flavor_name(effective_flavor())); }

	// ---- highlighting in the editor (the visible part only)
	void paint_visible()
	{
		const NppHandle ed = editor();
		clear_both();
		if (!g_visible || g_split || !g_res || g_doc_dirty || ed != g_res_editor)
			return;
		const auto& items = g_res->mr.items;
		if (items.empty())
			return;
		const TextMap& tm = *g_res->tm;
		const LRESULT first = sci(ed, SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(sci(ed, SCI_GETFIRSTVISIBLELINE)));
		const LRESULT lines = sci(ed, SCI_LINESONSCREEN);
		const LRESULT count = sci(ed, SCI_GETLINECOUNT);
		const LRESULT la = std::max<LRESULT>(0, first - 100), lb = std::min<LRESULT>(count, first + lines + 100);
		const size_t ba = static_cast<size_t>(sci(ed, SCI_POSITIONFROMLINE, static_cast<WPARAM>(la)));
		const size_t bb = lb >= count ? static_cast<size_t>(sci(ed, SCI_GETLENGTH)) : static_cast<size_t>(sci(ed, SCI_POSITIONFROMLINE, static_cast<WPARAM>(lb)));
		const size_t ua = tm.to_unit(ba), ub = tm.to_unit(bb);
		auto it = std::partition_point(items.begin(), items.end(), [&](const MatchItem& m) { return static_cast<size_t>(m.groups[0].end) < ua; });
		for (; it != items.end() && static_cast<size_t>(it->groups[0].start) <= ub; ++it)
		{
			const MatchItem& m = *it;
			if (g_settings.match_box)
				fill(ed, g_ind, tm.to_byte(m.groups[0].start), tm.to_byte(m.groups[0].end));
			for (size_t g = 1; g < m.groups.size(); ++g)
				if (m.groups[g].start >= 0)
					fill(ed, group_indicator(static_cast<int>(g)), tm.to_byte(m.groups[g].start), tm.to_byte(m.groups[g].end));
		}
	}

	// ---- the explanation and the pattern
	QString groupSpan(const QString& text, int group)
	{
		const QColor c = GROUP_COLORS[(group - 1) % g_ncolors];
		return QStringLiteral("<span style=\"background-color: rgba(%1,%2,%3,%4);\">%5</span>")
			.arg(c.red())
			.arg(c.green())
			.arg(c.blue())
			.arg(dark() ? 0.45 : 0.35)
			.arg(text.toHtmlEscaped().replace(QLatin1Char(' '), QStringLiteral("&nbsp;")));
	}
	QString plain(const QString& text) { return text.toHtmlEscaped().replace(QLatin1Char(' '), QStringLiteral("&nbsp;")); }

	void render_explanation()
	{
		if (!g_panel)
			return;
		QString html;
		const QString warn = dark() ? QStringLiteral("#ffb74d") : QStringLiteral("#b06000");
		const QString err = dark() ? QStringLiteral("#ef9a9a") : QStringLiteral("#c62828");
		bool any = false;
		auto add_line = [&](const std::wstring& w, int style) {
			const QString t = plain(q(w));
			if (style == 1)
				html += QStringLiteral("<span style=\"color:%1\">%2</span><br>").arg(warn, t);
			else if (style == 2)
				html += QStringLiteral("<b style=\"color:%1\">%2</b><br>").arg(err, t);
			else
				html += t + QStringLiteral("<br>");
			any = any || style;
		};

		if (g_cand < 0)
			add_line(L"Paste a regex above - on its own, or inside the code you got it in.", 0);
		else if (!g_compile_error.empty())
		{
			add_line(L"\x2716 " + g_compile_error, 2);
			for (auto& w : g_prep.warnings)
				add_line(L"\x26A0 " + w, 1);
		}
		else
		{
			if (g_prep.rejected)
				add_line(L"\x2716 " + g_prep.reject_reason, 2);
			for (auto& n : g_cands[g_cand].notes)
				add_line(L"\x26A0 " + n, 1);
			for (auto& w : g_prep.warnings)
				add_line(L"\x26A0 " + w, 1);
			if (g_res && g_prep.anchors_differ && g_res->source_count != static_cast<size_t>(-1) && g_res->source_count != g_res->mr.total)
				add_line(L"\x26A0 In " + std::wstring(flavor_name(g_prep.source)) + L" (without the multiline flag) ^ and $ only match at the start and end of the text: "
						+ thousands(g_res->source_count) + (g_res->source_count == 1 ? L" match" : L" matches") + L" instead of " + thousands(g_res->mr.total) + L".",
					1);
			if (any)
				html += QStringLiteral("<br>");
			ExplainContext ctx;
			ctx.multiline_anchors = g_prep.multiline_anchors();
			ctx.dot_all = g_prep.dot_all();
			for (const ExplainLine& l : explain(g_prep.parse_pattern, g_prep.parse, ctx))
			{
				const QString indent(2 * l.depth, QLatin1Char(' '));
				const QString code = q(l.code);
				const int cols = indent.size() + code.size();
				const QString pad = cols < 28 ? QString(28 - cols, QLatin1Char(' ')) : QStringLiteral("  ");
				html += plain(indent) + (l.group ? groupSpan(code, l.group) : plain(code)) + plain(pad) + plain(q(l.text)) + QStringLiteral("<br>");
			}
		}
		g_panel->explanation->setHtml(QStringLiteral("<div style=\"white-space:pre; font-family:monospace;\">") + html + QStringLiteral("</div>"));
	}

	void render_pattern()
	{
		if (!g_panel)
			return;
		if (g_cand < 0)
		{
			g_panel->pattern->clear();
			return;
		}
		const std::wstring& pat = g_prep.npp_pattern;
		const size_t prefix = g_prep.npp_pattern.size() - g_prep.parse_pattern.size();
		// the group of each character: the innermost group colours it
		std::vector<int> owner(pat.size(), 0);
		for (const GroupSpan& gs : g_prep.parse.groups)
		{
			if (gs.close == std::wstring::npos)
				continue;
			for (size_t i = prefix + gs.open; i <= prefix + gs.close && i < pat.size(); ++i)
				owner[i] = gs.group;
		}
		QString html;
		size_t i = 0;
		while (i < pat.size())
		{
			size_t j = i;
			while (j < pat.size() && owner[j] == owner[i])
				++j;
			const QString part = q(pat.substr(i, j - i));
			html += owner[i] ? groupSpan(part, owner[i]) : plain(part);
			i = j;
		}
		g_panel->pattern->setHtml(QStringLiteral("<div style=\"white-space:pre; font-family:monospace;\">") + html + QStringLiteral("</div>"));
	}

	void update_replacement_label()
	{
		if (!g_panel)
			return;
		const bool has = !g_panel->replace->text().isEmpty() || (g_cand >= 0 && g_cands[g_cand].has_replacement && !g_repl_user);
		g_panel->replNpp->setText(has && g_cand >= 0 ? QStringLiteral("Notepad++: ") + q(g_prep.npp_replacement) : QString());
		const bool on = has && g_prep_ok && !g_prep.rejected;
		g_panel->btnReplace->setEnabled(on);
		g_panel->btnReplaceAll->setEnabled(on);
	}

	void schedule_run(int delay)
	{
		if (g_panel)
			g_panel->runTimer.start(delay);
	}

	void prepare_current()
	{
		if (!g_panel)
			return;
		g_prep_ok = false;
		g_compile_error.clear();
		if (g_cand < 0)
		{
			g_res.reset();
			render_pattern();
			render_explanation();
			update_replacement_label();
			return;
		}
		const Candidate& c = g_cands[g_cand];
		const std::wstring repl = g_panel->replace->text().toStdWString();
		const bool has_repl = !repl.empty();
		g_prep = prepare(c.pattern, has_repl ? &repl : nullptr, c.recognised ? c.flavor : Flavor::NotepadPP, effective_flavor(), g_panel->flags());
		int pos = -1;
		g_compile_error = check_pattern(g_prep, &pos);
		if (!g_compile_error.empty() && pos >= 0)
			g_compile_error += L" (at position " + std::to_wstring(pos + 1) + L")";
		g_prep_ok = g_compile_error.empty();
		std::wstring found = L"Found: " + c.source;
		if (g_cands.size() > 1)
			found += L"   (" + std::to_wstring(g_cands.size()) + L" regexes in the paste; pick one on the right)";
		g_panel->found->setText(q(found));
		render_pattern();
		render_explanation();
		update_replacement_label();
		schedule_run(0);
	}

	void select_candidate(int k)
	{
		g_cand = k;
		g_repl_user = false;
		if (k >= 0 && g_panel)
		{
			g_panel->setFlags(g_cands[k].flags);
			g_panel->replace->setText(g_cands[k].has_replacement ? q(g_cands[k].replacement) : QString());
		}
		prepare_current();
	}

	void do_extract()
	{
		if (!g_panel)
			return;
		g_cands = extract(g_panel->paste->toPlainText().toStdWString());
		QComboBox* cb = g_panel->candidates;
		cb->clear();
		for (size_t k = 0; k < g_cands.size(); ++k)
		{
			std::wstring p = g_cands[k].pattern;
			if (p.size() > 60)
				p = p.substr(0, 57) + L"...";
			cb->addItem(QString::number(k + 1) + QStringLiteral(". ") + q(p));
		}
		cb->setVisible(g_cands.size() > 1);
		if (g_cands.empty())
			g_panel->found->clear();
		select_candidate(g_cands.empty() ? -1 : 0);
	}

	// ---- running
	void on_result(Result* raw);

	void worker(std::unique_ptr<Job> job)
	{
		using clock = std::chrono::steady_clock;
		auto tm = std::make_shared<TextMap>();
		tm->build(job->bytes.data(), job->bytes.size(), job->codepage);
		job->bytes.clear();
		job->bytes.shrink_to_fit();
		const std::wstring& text = tm->text();

		RunOptions ro;
		ro.budget_ms = job->budget_ms;
		ro.max_items = job->max_items;
		ro.with_replacement = job->with_repl;
		ro.cancel_token = &g_run;
		ro.cancel_value = job->run;
		const size_t sb = job->scope_b == 0 ? 0 : tm->to_unit(job->scope_b);
		const size_t se = job->scope_e == static_cast<size_t>(-1) ? text.size() : tm->to_unit(job->scope_e);

		auto post = [&](Result* r) {
			if (g_run.load() != job->run)
			{
				delete r;
				return;
			}
			QMetaObject::invokeMethod(qApp, [r] { on_result(r); }, Qt::QueuedConnection);
		};

		if (job->two_stage)
		{
			auto* r = new Result;
			r->run = job->run;
			r->partial = true;
			r->tm = tm;
			const auto t0 = clock::now();
			RunOptions r1 = ro;
			r1.begin = std::max(sb, tm->to_unit(job->vis_b));
			r1.end = std::min(se, tm->to_unit(job->vis_e));
			r->mr = run_matches(job->prep, text, r1);
			r->ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t0).count());
			post(r);
			if (g_run.load() != job->run)
				return;
		}

		auto* r = new Result;
		r->run = job->run;
		r->tm = tm;
		const auto t0 = clock::now();
		ro.begin = sb;
		ro.end = se;
		r->mr = run_matches(job->prep, text, ro);
		if (job->count_source && r->mr.compiled && !r->mr.too_slow)
		{
			RunOptions rs = ro;
			rs.max_items = 0;
			rs.with_replacement = false;
			const MatchRun m2 = run_matches(job->prep_source, text, rs);
			if (!m2.too_slow && !m2.timed_out)
				r->source_count = m2.total;
		}
		r->ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t0).count());
		post(r);
	}

	bool split_view()
	{
		QWidget* a = widgetOf(host().data()._scintillaMainHandle);
		QWidget* b = widgetOf(host().data()._scintillaSecondHandle);
		return a && b && a->isVisible() && b->isVisible();
	}

	void show_split_bar(bool split)
	{
		g_split = split;
		if (g_panel)
			g_panel->middle->setCurrentIndex(split ? 1 : 0);
	}

	void setup_columns()
	{
		std::vector<QString> cols = { QStringLiteral("#"), QStringLiteral("Line"), QStringLiteral("Match") };
		const int groups = g_cand >= 0 ? g_prep.parse.group_count : 0;
		for (int g = 1; g <= groups; ++g)
		{
			QString n = QStringLiteral("Group %1").arg(g);
			for (auto& gs : g_prep.parse.groups)
				if (gs.group == g && !gs.name.empty())
					n = q(gs.name);
			cols.push_back(n);
		}
		if (g_prep.has_replacement)
			cols.push_back(QStringLiteral("Result"));
		g_panel->model.reset(std::move(cols));
	}

	void clear_list()
	{
		if (g_panel)
			g_panel->model.reset({ QStringLiteral("#"), QStringLiteral("Line"), QStringLiteral("Match") });
	}

	unsigned codepageOf(NppHandle ed) { return sci(ed, SCI_GETCODEPAGE) == SC_CP_UTF8 ? SC_CP_UTF8 : 1252; }

	void start_run()
	{
		if (!g_panel)
			return;
		g_panel->runTimer.stop();
		if (!g_visible)
			return;
		const bool split = split_view();
		show_split_bar(split);
		if (split)
		{
			g_run++;
			g_res.reset();
			clear_both();
			clear_list();
			set_status(L"Regex Viewer is paused: split view.");
			return;
		}
		if (g_cand < 0 || !g_prep_ok || g_prep.rejected)
		{
			g_run++;
			g_res.reset();
			paint_visible();
			clear_list();
			set_status(L"on: " + doc_name() + L"  \x00B7  " + like_text());
			return;
		}
		const NppHandle ed = editor();
		auto job = std::make_unique<Job>();
		job->run = ++g_run;
		const char* p = reinterpret_cast<const char*>(sci(ed, SCI_GETCHARACTERPOINTER));
		const size_t len = static_cast<size_t>(sci(ed, SCI_GETLENGTH));
		job->bytes.assign(p ? p : "", p ? len : 0);
		job->codepage = codepageOf(ed);
		job->prep = g_prep;
		job->max_items = static_cast<size_t>(g_settings.max_list);
		job->budget_ms = static_cast<unsigned>(g_settings.budget_s) * 1000;
		job->with_repl = g_prep.has_replacement;
		if (g_prep.anchors_differ)
		{
			job->count_source = true;
			job->prep_source = prepare(g_cands[g_cand].pattern, nullptr, g_prep.source, g_prep.source, g_prep.flags);
		}
		if (g_panel->scope->currentIndex() == 1)
		{
			const size_t a = static_cast<size_t>(sci(ed, SCI_GETSELECTIONSTART)), b = static_cast<size_t>(sci(ed, SCI_GETSELECTIONEND));
			if (b > a)
			{
				job->scope_b = a;
				job->scope_e = b;
			}
		}
		if (len > static_cast<size_t>(g_settings.large_mb) * 1024 * 1024)
		{
			job->two_stage = true;
			const LRESULT first = sci(ed, SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(sci(ed, SCI_GETFIRSTVISIBLELINE)));
			const LRESULT count = sci(ed, SCI_GETLINECOUNT);
			const LRESULT la = std::max<LRESULT>(0, first - 2000), lb = std::min<LRESULT>(count, first + 2000);
			job->vis_b = static_cast<size_t>(sci(ed, SCI_POSITIONFROMLINE, static_cast<WPARAM>(la)));
			job->vis_e = lb >= count ? len : static_cast<size_t>(sci(ed, SCI_POSITIONFROMLINE, static_cast<WPARAM>(lb)));
		}
		g_res_editor = ed;
		set_status(L"on: " + doc_name() + L"  \x00B7  " + like_text() + L"  \x00B7  matching...");
		std::thread(worker, std::move(job)).detach();
	}

	void select_match(const MatchItem& m, bool focus_editor)
	{
		if (!g_res)
			return;
		const NppHandle ed = editor();
		const size_t b = g_res->tm->to_byte(m.groups[0].start), e = g_res->tm->to_byte(m.groups[0].end);
		sci(ed, SCI_ENSUREVISIBLE, static_cast<WPARAM>(sci(ed, SCI_LINEFROMPOSITION, b)));
		sci(ed, SCI_SETSEL, b, static_cast<LPARAM>(e));
		sci(ed, SCI_SCROLLCARET);
		if (focus_editor)
		{
			widgetOf(ed)->setFocus();
			sci(ed, SCI_GRABFOCUS);
		}
	}

	void on_result(Result* raw)
	{
		std::shared_ptr<Result> r(raw);
		if (!g_panel || r->run != g_run.load())
			return;
		g_res = r;
		g_doc_dirty = false;
		const MatchRun& mr = r->mr;

		std::wstring st = L"on: " + doc_name() + L"  \x00B7  " + like_text() + L"  \x00B7  ";
		st += thousands(mr.total) + (mr.total == 1 ? L" match" : L" matches");
		if (r->partial)
			st += L" in view so far \x2026 counting";
		else
			st += L"  \x00B7  " + QString::number(r->ms / 1000.0, 'f', 2).toStdWString() + L" s";
		if (mr.capped)
			st += L"  \x00B7  first " + thousands(mr.items.size()) + L" listed";
		if (mr.too_slow || mr.timed_out)
		{
			const size_t line = static_cast<size_t>(sci(g_res_editor, SCI_LINEFROMPOSITION, r->tm->to_byte(mr.stopped_at))) + 1;
			st += mr.too_slow ? L"  \x00B7  stopped: this regex is too slow on line " + thousands(line)
							  : L"  \x00B7  stopped after " + std::to_wstring(g_settings.budget_s) + L" s near line " + thousands(line);
		}
		if (r->tm->had_invalid_utf8())
			st += L"  \x00B7  contains invalid UTF-8; those bytes are ignored";
		set_status(st + g_status_extra);
		g_status_extra.clear();

		setup_columns();
		if (g_prep.anchors_differ)
			render_explanation();
		paint_visible();

		if (!r->partial && g_pending_select != static_cast<size_t>(-1))
		{
			const size_t from = r->tm->to_unit(g_pending_select);
			g_pending_select = static_cast<size_t>(-1);
			for (const MatchItem& m : mr.items)
				if (static_cast<size_t>(m.groups[0].start) >= from)
				{
					select_match(m, false);
					break;
				}
		}
	}

	// the match at or after the caret (dir +1), or before it (dir -1)
	int match_from_caret(int dir)
	{
		if (!g_res || g_res->mr.items.empty())
			return -1;
		const NppHandle ed = editor();
		const auto& items = g_res->mr.items;
		const size_t sel_b = g_res->tm->to_unit(static_cast<size_t>(sci(ed, SCI_GETSELECTIONSTART)));
		const size_t sel_e = g_res->tm->to_unit(static_cast<size_t>(sci(ed, SCI_GETSELECTIONEND)));
		if (dir > 0)
		{
			for (size_t k = 0; k < items.size(); ++k)
				if (static_cast<size_t>(items[k].groups[0].start) > sel_b || (static_cast<size_t>(items[k].groups[0].start) == sel_b && sel_b == sel_e))
					return static_cast<int>(k);
			return 0;
		}
		for (size_t k = items.size(); k-- > 0;)
			if (static_cast<size_t>(items[k].groups[0].start) < sel_b)
				return static_cast<int>(k);
		return static_cast<int>(items.size()) - 1;
	}

	void go(int dir)
	{
		if (!g_res || g_doc_dirty)
		{
			start_run();
			return;
		}
		const int k = match_from_caret(dir);
		if (k < 0)
			return;
		select_match(g_res->mr.items[k], true);
		g_panel->selectRow(k);
	}

	void replace_current()
	{
		if (!g_res || g_doc_dirty || !g_prep.has_replacement)
		{
			start_run();
			return;
		}
		const NppHandle ed = editor();
		const size_t sb = static_cast<size_t>(sci(ed, SCI_GETSELECTIONSTART)), se = static_cast<size_t>(sci(ed, SCI_GETSELECTIONEND));
		for (const MatchItem& m : g_res->mr.items)
		{
			const size_t b = g_res->tm->to_byte(m.groups[0].start), e = g_res->tm->to_byte(m.groups[0].end);
			if (b == sb && e == se)
			{
				const std::string rep = narrow(m.replaced);
				sci(ed, SCI_SETTARGETRANGE, b, static_cast<LPARAM>(e));
				sci(ed, SCI_REPLACETARGET, rep.size(), reinterpret_cast<LPARAM>(rep.c_str()));
				sci(ed, SCI_SETSEL, b + rep.size(), static_cast<LPARAM>(b + rep.size()));
				g_pending_select = b + rep.size();
				g_doc_dirty = true;
				start_run();
				return;
			}
		}
		go(+1); // like Notepad++'s Replace: the first click selects the next match
	}

	void replace_all()
	{
		if (g_cand < 0 || !g_prep_ok || !g_prep.has_replacement || g_split)
			return;
		const NppHandle ed = editor();
		const char* p = reinterpret_cast<const char*>(sci(ed, SCI_GETCHARACTERPOINTER));
		const size_t len = static_cast<size_t>(sci(ed, SCI_GETLENGTH));
		TextMap tm;
		tm.build(p ? p : "", p ? len : 0, codepageOf(ed));
		RunOptions ro;
		ro.max_items = static_cast<size_t>(-1);
		ro.count_limit = static_cast<size_t>(-1);
		ro.budget_ms = 30000;
		ro.with_replacement = true;
		if (g_panel->scope->currentIndex() == 1)
		{
			const size_t a = static_cast<size_t>(sci(ed, SCI_GETSELECTIONSTART)), b = static_cast<size_t>(sci(ed, SCI_GETSELECTIONEND));
			if (b > a)
			{
				ro.begin = tm.to_unit(a);
				ro.end = tm.to_unit(b);
			}
		}
		QApplication::setOverrideCursor(Qt::WaitCursor);
		const MatchRun mr = run_matches(g_prep, tm.text(), ro);
		QApplication::restoreOverrideCursor();
		if (mr.too_slow || mr.timed_out)
		{
			nplx::messageBox(TITLE, "Replace all stopped: the regex is too slow on this document. Nothing was replaced.", true);
			return;
		}
		if (mr.items.empty())
		{
			set_status(L"Replace all: no matches.");
			return;
		}
		if (mr.items.size() > 1000 && !nplx::askYesNo(TITLE, narrow(L"Replace all " + thousands(mr.items.size()) + L" matches?")))
			return;
		sci(ed, SCI_BEGINUNDOACTION);
		for (size_t k = mr.items.size(); k-- > 0;)
		{
			const MatchItem& m = mr.items[k];
			const size_t b = tm.to_byte(m.groups[0].start), e = tm.to_byte(m.groups[0].end);
			const std::string rep = narrow(m.replaced);
			sci(ed, SCI_SETTARGETRANGE, b, static_cast<LPARAM>(e));
			sci(ed, SCI_REPLACETARGET, rep.size(), reinterpret_cast<LPARAM>(rep.c_str()));
		}
		sci(ed, SCI_ENDUNDOACTION);
		g_status_extra = L"  \x00B7  replaced " + thousands(mr.items.size()) + L" (one undo step)";
		g_doc_dirty = true;
		start_run();
	}

	void close_second_view()
	{
		for (int guard = 0; guard < 500 && widgetOf(host().data()._scintillaSecondHandle)->isVisible(); ++guard)
		{
			host().npp(NPPM_ACTIVATEDOC, 1, 0);
			host().npp(NPPM_MENUCOMMAND, 0, IDM_VIEW_GOTO_ANOTHER_VIEW);
		}
		schedule_run(0);
	}

	void copy_for_find()
	{
		if (g_cand < 0)
			return;
		QApplication::clipboard()->setText(q(g_prep.npp_pattern));
		const std::wstring s = g_panel->status->text().toStdWString();
		set_status(s + L"  \x00B7  copied for Notepad++ Find" + (g_prep.has_replacement ? L" (replacement: " + g_prep.npp_replacement + L")" : L""));
	}

	// ---- the menu (dllmain.cpp)
	enum
	{
		F_SHOW, F_PASTE, F_EXPLAIN_SEL, F_SEP1, F_NEXT, F_PREV, F_REPLACE, F_REPLACE_ALL, F_CLEAR, F_SEP2, F_SETTINGS, F_HELP, F_ABOUT, NFUNCS
	};
	FuncItem g_funcs[NFUNCS];

	// the panel closed by its own close button
	class CloseWatch : public QObject
	{
	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			if (e->type() == QEvent::Hide && o == g_panel.data())
			{
				g_visible = false;
				g_run++;
				clear_both();
				host().setMenuCheck(g_funcs[F_SHOW], false);
			}
			return false;
		}
	};

	void ensure_created()
	{
		if (g_panel)
			return;
		if (!g_ind)
		{
			// NPLX: upstream took 9 (overlapping others) when the 9 indicators were not free; here fewer colours, cycled
			for (int n = NGROUP_COLORS; n >= 1 && !g_ind; --n)
			{
				int start = 0;
				if (host().npp(NPPM_ALLOCATEINDICATOR, n + 1, reinterpret_cast<LPARAM>(&start)) && start > 0)
				{
					g_ind = start;
					g_ncolors = n;
				}
			}
			if (!g_ind)
			{
				g_ind = 9;
				g_ncolors = NGROUP_COLORS;
			}
			style_indicators(host().data()._scintillaMainHandle);
			style_indicators(host().data()._scintillaSecondHandle);
		}
		g_panel = new Panel;
		static CloseWatch watch;
		g_panel->installEventFilter(&watch);
		static DockedWidgetData dock;
		dock.hClient = g_panel;
		dock.pszName = "Regex Viewer";
		dock.dlgID = F_SHOW;
		dock.uMask = DWS_DF_CONT_BOTTOM;
		dock.pszModuleName = "RegexViewer.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		render_explanation();
		update_replacement_label();
	}

	void panel_show()
	{
		ensure_created();
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		host().setMenuCheck(g_funcs[F_SHOW], true);
		g_visible = true;
		schedule_run(0);
		g_panel->paste->setFocus();
	}

	void panel_set_paste(const QString& text)
	{
		panel_show();
		g_panel->setPaste(text);
	}

	void cmd_explain_selection()
	{
		const std::string sel = host().selectedText();
		if (sel.empty())
		{
			nplx::messageBox(TITLE, "Select a regex first - on its own, or a line of code that contains one.");
			return;
		}
		panel_set_paste(QString::fromStdString(sel));
	}

	void panel_clear_highlights()
	{
		g_run++;
		g_res.reset();
		clear_both();
		clear_list();
	}

	void panel_on_dark_mode()
	{
		if (g_ind)
		{
			style_indicators(host().data()._scintillaMainHandle);
			style_indicators(host().data()._scintillaSecondHandle);
		}
		if (!g_panel)
			return;
		render_pattern();
		render_explanation();
		paint_visible();
	}

	// ---- the settings dialog
	class SettingsDialog : public QDialog
	{
	public:
		SettingsDialog()
			: QDialog(QApplication::activeWindow())
		{
			setObjectName(QStringLiteral("RegexViewerSettings"));
			setWindowTitle(QStringLiteral("Datamodder Regex Viewer - Settings"));
			auto* layout = new QVBoxLayout(this);
			auto* tabs = new QTabWidget;
			layout->addWidget(tabs);

			auto* matching = new QWidget;
			auto* ml = new QVBoxLayout(matching);
			auto* likeBox = new QGroupBox(QStringLiteral("Match like"));
			auto* ll = new QVBoxLayout(likeBox);
			_npp = new QRadioButton(QStringLiteral("Notepad++  (what Find/Replace will do with the regex)"));
			_source = new QRadioButton(QStringLiteral("The source language  (detected from what you paste)"));
			_fixedRadio = new QRadioButton(QStringLiteral("Always this flavour:"));
			_fixed = new QComboBox;
			for (int f = 1; f < static_cast<int>(Flavor::Count); ++f)
				_fixed->addItem(q(flavor_name(static_cast<Flavor>(f))));
			auto* fixedRow = new QHBoxLayout;
			fixedRow->addWidget(_fixedRadio);
			fixedRow->addWidget(_fixed);
			fixedRow->addStretch();
			auto* example = new QLabel(QStringLiteral("Example: in Python without re.MULTILINE, ^ matches only at the start of the file; in Notepad++ it matches at every line."));
			example->setWordWrap(true);
			ll->addWidget(_npp);
			ll->addWidget(_source);
			ll->addLayout(fixedRow);
			ll->addWidget(example);
			ml->addWidget(likeBox);
			auto* limits = new QGroupBox(QStringLiteral("Limits"));
			auto* lf = new QGridLayout(limits);
			_budget = spin(1, 60);
			_large = spin(1, 100000);
			lf->addWidget(new QLabel(QStringLiteral("Stop a run after (seconds):")), 0, 0);
			lf->addWidget(_budget, 0, 1);
			lf->addWidget(new QLabel(QStringLiteral("Large file: show the visible part first above (MB):")), 1, 0);
			lf->addWidget(_large, 1, 1);
			ml->addWidget(limits);
			ml->addStretch();
			tabs->addTab(matching, QStringLiteral("Matching"));

			auto* hl = new QWidget;
			auto* hll = new QGridLayout(hl);
			_box = new QCheckBox(QStringLiteral("Draw a box around each whole match  (groups are always coloured)"));
			_maxList = spin(100, 10000000);
			hll->addWidget(_box, 0, 0, 1, 2);
			hll->addWidget(new QLabel(QStringLiteral("Max. matches in the list:")), 1, 0);
			hll->addWidget(_maxList, 1, 1);
			hll->setRowStretch(2, 1);
			tabs->addTab(hl, QStringLiteral("Highlighting"));

			auto* beh = new QWidget;
			auto* bl = new QVBoxLayout(beh);
			_rerun = new QCheckBox(QStringLiteral("Run again when the document changes"));
			bl->addWidget(_rerun);
			bl->addWidget(new QLabel(QStringLiteral("Profiles:")));
			auto* profRow = new QHBoxLayout;
			_profiles = new QListWidget;
			_profiles->setObjectName(QStringLiteral("profiles"));
			auto* profButtons = new QVBoxLayout;
			auto* load = new QPushButton(QStringLiteral("Load"));
			auto* del = new QPushButton(QStringLiteral("Delete"));
			profButtons->addWidget(load);
			profButtons->addWidget(del);
			profButtons->addStretch();
			profRow->addWidget(_profiles, 1);
			profRow->addLayout(profButtons);
			bl->addLayout(profRow);
			auto* saveRow = new QHBoxLayout;
			_profileName = new QLineEdit;
			auto* saveProfile = new QPushButton(QStringLiteral("Save"));
			saveRow->addWidget(new QLabel(QStringLiteral("Name:")));
			saveRow->addWidget(_profileName, 1);
			saveRow->addWidget(saveProfile);
			bl->addLayout(saveRow);
			auto* ioRow = new QHBoxLayout;
			auto* exportBtn = new QPushButton(QStringLiteral("Export to JSON..."));
			auto* importBtn = new QPushButton(QStringLiteral("Import from JSON..."));
			ioRow->addWidget(exportBtn);
			ioRow->addWidget(importBtn);
			bl->addLayout(ioRow);
			tabs->addTab(beh, QStringLiteral("Behavior"));

			auto* buttons = new QDialogButtonBox;
			buttons->addButton(QStringLiteral("Save"), QDialogButtonBox::AcceptRole);
			buttons->addButton(QDialogButtonBox::Cancel);
			layout->addWidget(buttons);
			connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
			connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

			connect(load, &QPushButton::clicked, this, [this] {
				QListWidgetItem* it = _profiles->currentItem();
				if (!it)
					return;
				toUi(settings_from_json(read_file((profilesDir() + QLatin1Char('/') + it->text() + QStringLiteral(".json")).toStdWString())));
				QMessageBox::information(this, QString::fromUtf8(TITLE), QStringLiteral("Profile '%1' loaded.").arg(it->text()));
			});
			connect(del, &QPushButton::clicked, this, [this] {
				QListWidgetItem* it = _profiles->currentItem();
				if (!it || QMessageBox::question(this, QString::fromUtf8(TITLE), QStringLiteral("Delete profile \"%1\"?").arg(it->text())) != QMessageBox::Yes)
					return;
				QFile::remove(profilesDir() + QLatin1Char('/') + it->text() + QStringLiteral(".json"));
				refreshProfiles();
			});
			connect(saveProfile, &QPushButton::clicked, this, [this] {
				const QString name = _profileName->text().trimmed();
				if (name.isEmpty())
					return;
				QDir().mkpath(profilesDir());
				write_file((profilesDir() + QLatin1Char('/') + name + QStringLiteral(".json")).toStdWString(), settings_to_json(fromUi()));
				refreshProfiles();
			});
			connect(exportBtn, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getSaveFileName(this, QStringLiteral("Export to JSON"), QStringLiteral("RegexViewer.json"), QStringLiteral("JSON (*.json)"));
				if (!f.isEmpty())
					write_file(f.toStdWString(), settings_to_json(fromUi()));
			});
			connect(importBtn, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Import from JSON"), QString(), QStringLiteral("JSON (*.json)"));
				if (!f.isEmpty())
					toUi(settings_from_json(read_file(f.toStdWString())));
			});
			toUi(g_settings);
			refreshProfiles();
		}

		ViewerSettings fromUi() const
		{
			ViewerSettings s;
			s.match_like = _source->isChecked() ? MatchLike::Source : _fixedRadio->isChecked() ? MatchLike::Fixed : MatchLike::NotepadPP;
			s.fixed = static_cast<Flavor>(_fixed->currentIndex() + 1);
			s.budget_s = _budget->value();
			s.large_mb = _large->value();
			s.match_box = _box->isChecked();
			s.max_list = _maxList->value();
			s.rerun_on_edit = _rerun->isChecked();
			clamp(s);
			return s;
		}

	private:
		static QSpinBox* spin(int lo, int hi)
		{
			auto* s = new QSpinBox;
			s->setRange(lo, hi);
			return s;
		}
		void toUi(const ViewerSettings& s)
		{
			_npp->setChecked(s.match_like == MatchLike::NotepadPP);
			_source->setChecked(s.match_like == MatchLike::Source);
			_fixedRadio->setChecked(s.match_like == MatchLike::Fixed);
			_fixed->setCurrentIndex(std::max(0, static_cast<int>(s.fixed) - 1));
			_budget->setValue(s.budget_s);
			_large->setValue(s.large_mb);
			_box->setChecked(s.match_box);
			_maxList->setValue(s.max_list);
			_rerun->setChecked(s.rerun_on_edit);
		}
		void refreshProfiles()
		{
			_profiles->clear();
			for (const QString& f : QDir(profilesDir()).entryList({ QStringLiteral("*.json") }, QDir::Files, QDir::Name))
				_profiles->addItem(f.chopped(5));
		}

		QRadioButton *_npp, *_source, *_fixedRadio;
		QComboBox* _fixed;
		QSpinBox *_budget, *_large, *_maxList;
		QCheckBox *_box, *_rerun;
		QListWidget* _profiles;
		QLineEdit* _profileName;
	};

	void cmd_settings()
	{
		SettingsDialog d;
		if (d.exec() == QDialog::Accepted)
		{
			g_settings = d.fromUi();
			save_settings();
		}
		panel_on_dark_mode();
	}

	void cmd_about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Paste a regex the way you got it - inside Python, JavaScript, C#, Java, PHP, Go, PowerShell or a sed/grep command - and see what it does in the open document.\nFeatures:\n- Every match highlighted, each group in its own colour\n- The regex explained in plain language\n- Match like Notepad++, like the source language, or a fixed flavour\n- Converted for Notepad++'s Find, with Replace and Replace all\nThis plugin is distributed under the MIT license.");
	}

	std::string moduleDir()
	{
		Dl_info info{};
		dladdr(reinterpret_cast<void*>(&moduleDir), &info);
		return info.dli_fname ? QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath().toStdString() : std::string();
	}

	void cmd_help()
	{
		const std::string p = moduleDir() + "/help.txt";
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
	}

	struct Init
	{
		Init()
		{
			const struct
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			} items[NFUNCS] = { { "Show Regex Viewer", panel_show }, { "Paste regex from clipboard", [] { panel_set_paste(QApplication::clipboard()->text()); } },
				{ "Explain selection as regex", cmd_explain_selection }, { "", nullptr }, { "Next match", [] { g_visible ? go(+1) : panel_show(); } },
				{ "Previous match", [] { g_visible ? go(-1) : panel_show(); } }, { "Replace", [] { g_visible ? replace_current() : panel_show(); } },
				{ "Replace all", [] { g_visible ? replace_all() : panel_show(); } }, { "Clear highlights", panel_clear_highlights }, { "", nullptr },
				{ "Settings...", cmd_settings }, { "Help", cmd_help }, { "About", cmd_about } };
			for (int i = 0; i < NFUNCS; ++i)
			{
				nplx::setItemName(g_funcs[i], items[i].name);
				g_funcs[i]._pFunc = items[i].fn;
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		const void* from = n->nmhdr.hwndFrom;
		if (from == host().data()._scintillaMainHandle || from == host().data()._scintillaSecondHandle)
		{
			if (!g_visible || !g_panel)
				return;
			if (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
			{
				if (from != editor())
					return;
				g_doc_dirty = true;
				if (g_settings.rerun_on_edit)
					schedule_run();
			}
			else if (n->nmhdr.code == SCN_UPDATEUI && (n->updated & SC_UPDATE_V_SCROLL) && from == editor())
				paint_visible();
			return;
		}
		switch (n->nmhdr.code)
		{
			case NPPN_READY: load_settings(); break;
			case NPPN_BUFFERACTIVATED:
				if (!g_visible || !g_panel)
					break;
				g_res.reset();
				g_doc_dirty = true;
				clear_both();
				schedule_run(0);
				break;
			case NPPN_DARKMODECHANGED: panel_on_dark_mode(); break;
			case NPPN_SHUTDOWN:
				g_run++;
				g_visible = false;
				break;
			default: break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// for the tests: the first indicator (the match box; the group colours follow)
NPLX_PLUGIN_EXPORT int nplxRegexViewerIndicator() { return g_ind; }
NPLX_PLUGIN_EXPORT int nplxRegexViewerColors() { return g_ncolors; }

NPLX_PLUGIN_ENTRY_POINTS(TITLE, g_funcs, NFUNCS, notify, message)
