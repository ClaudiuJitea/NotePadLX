// Datamodder Query Files (https://datamodder.com/utils/query-files), Copyright (c) 2026 Datamodder. MIT License
// (LICENSE).
//
// NPLX: Query Files 1.3.1.4 for NotePadLX (Linux): upstream's SQL-text layer (upstream/sql_text.*: lexer, statement
// splitting, the THIS rewrite, the script and the output parsing) unchanged, and its dllmain.cpp, duck_runner.cpp,
// result_grid.cpp and settings_dialog.cpp rewritten on the plugin kit and Qt with the same menu, behaviour, messages
// and settings (<config>/QueryFiles.ini, profiles in <config>/QueryFiles_profiles/*.json): "duckdb -batch [db]" runs
// with the script on stdin (QProcess, in the background, cancel and timeout); results go to a reused text tab or to a
// docked table panel (sortable, Ctrl+C copies the selected rows with the header, right-click for more). duckdb is
// looked for in Settings, in Datamodder File Tools' setting, on the PATH, then beside this plugin and beside File Tools.

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryFile>
#include <QTimer>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "upstream/sql_text.h"

namespace
{
	const char* const TITLE = "Datamodder Query Files";

	// ---- settings (settings.h)
	enum class ResultView { Text, Table };
	struct QuerySettings
	{
		std::string duckdb_path, db_file, prelude;
		ResultView view = ResultView::Text;
		int max_rows = 1000;
		std::string text_mode = "duckbox";
		int max_output_mb = 50;
		bool reuse_tab = true;
		bool header_line = true;
		std::string null_text = "NULL";
		bool right_align = true;
		int timeout_s = 0;
	} g_settings;

	std::string escape(const std::string& s)
	{
		std::string o;
		for (char c : s)
			if (c == '\\')
				o += "\\\\";
			else if (c == '\n')
				o += "\\n";
			else if (c == '"')
				o += "\\\"";
			else if (c != '\r')
				o += c;
		return o;
	}
	std::string unescape(const std::string& s)
	{
		std::string o;
		for (size_t i = 0; i < s.size(); ++i)
			if (s[i] == '\\' && i + 1 < s.size())
			{
				const char n = s[++i];
				o += n == 'n' ? '\n' : n;
			}
			else
				o += s[i];
		return o;
	}
	const char* viewStr(ResultView v) { return v == ResultView::Table ? "table" : "text"; }
	ResultView viewFrom(const std::string& s) { return s == "table" ? ResultView::Table : ResultView::Text; }

	nplx::Settings& ini()
	{
		static nplx::Settings s("QueryFiles.ini");
		return s;
	}

	void loadSettings()
	{
		nplx::Settings& f = ini();
		f.load();
		g_settings.duckdb_path = f.get("DuckDB", "DuckdbPath");
		g_settings.db_file = f.get("DuckDB", "DatabaseFile");
		g_settings.prelude = unescape(f.get("DuckDB", "Prelude"));
		g_settings.view = viewFrom(f.get("Results", "View", "text"));
		g_settings.max_rows = f.getInt("Results", "MaxRows", 1000);
		g_settings.text_mode = f.get("Results", "TextMode", "duckbox");
		g_settings.max_output_mb = f.getInt("Results", "MaxOutputMB", 50);
		g_settings.reuse_tab = f.getInt("Results", "ReuseTab", 1) != 0;
		g_settings.header_line = f.getInt("Results", "HeaderLine", 1) != 0;
		g_settings.null_text = f.get("Results", "NullText", "NULL");
		g_settings.right_align = f.getInt("Results", "RightAlign", 1) != 0;
		g_settings.timeout_s = f.getInt("General", "TimeoutSeconds", 0);
	}

	void saveSettings()
	{
		nplx::Settings& f = ini();
		f.set("DuckDB", "DuckdbPath", g_settings.duckdb_path);
		f.set("DuckDB", "DatabaseFile", g_settings.db_file);
		f.set("DuckDB", "Prelude", escape(g_settings.prelude));
		f.set("Results", "View", viewStr(g_settings.view));
		f.setInt("Results", "MaxRows", g_settings.max_rows);
		f.set("Results", "TextMode", g_settings.text_mode);
		f.setInt("Results", "MaxOutputMB", g_settings.max_output_mb);
		f.setBool("Results", "ReuseTab", g_settings.reuse_tab);
		f.setBool("Results", "HeaderLine", g_settings.header_line);
		f.set("Results", "NullText", g_settings.null_text);
		f.setBool("Results", "RightAlign", g_settings.right_align);
		f.setInt("General", "TimeoutSeconds", g_settings.timeout_s);
		f.save();
	}

	// profiles: upstream's JSON form
	std::string settingsToJson(const QuerySettings& s)
	{
		auto jstr = [](const char* k, const std::string& v) { return std::string("  \"") + k + "\": \"" + escape(v) + "\""; };
		auto jbool = [](const char* k, bool v) { return std::string("  \"") + k + "\": " + (v ? "true" : "false"); };
		auto jint = [](const char* k, int v) { return std::string("  \"") + k + "\": " + std::to_string(v); };
		const std::vector<std::string> lines = { jstr("duckdb_path", s.duckdb_path), jstr("db_file", s.db_file),
			jstr("prelude", s.prelude), jstr("view", viewStr(s.view)), jint("max_rows", s.max_rows), jstr("text_mode", s.text_mode),
			jint("max_output_mb", s.max_output_mb), jbool("reuse_tab", s.reuse_tab), jbool("header_line", s.header_line),
			jstr("null_text", s.null_text), jbool("right_align", s.right_align), jint("timeout_s", s.timeout_s) };
		std::string j = "{\n";
		for (size_t i = 0; i < lines.size(); ++i)
			j += lines[i] + (i + 1 < lines.size() ? ",\n" : "\n");
		return j + "}\n";
	}
	std::string jsonGetStr(const std::string& j, const char* key, const std::string& def)
	{
		const std::string pat = std::string("\"") + key + "\": \"";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return def;
		p += pat.size();
		std::string raw;
		for (; p < j.size() && j[p] != '"'; ++p)
		{
			if (j[p] == '\\' && p + 1 < j.size())
				raw += j[p++];
			raw += j[p];
		}
		return unescape(raw);
	}
	bool jsonGetBool(const std::string& j, const char* key, bool def)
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
	int jsonGetInt(const std::string& j, const char* key, int def)
	{
		const std::string pat = std::string("\"") + key + "\": ";
		auto p = j.find(pat);
		if (p == std::string::npos)
			return def;
		p += pat.size();
		if (p < j.size() && (std::isdigit(static_cast<unsigned char>(j[p])) || j[p] == '-'))
			return std::atoi(j.c_str() + p);
		return def;
	}
	QuerySettings settingsFromJson(const std::string& j)
	{
		QuerySettings s;
		s.duckdb_path = jsonGetStr(j, "duckdb_path", s.duckdb_path);
		s.db_file = jsonGetStr(j, "db_file", s.db_file);
		s.prelude = jsonGetStr(j, "prelude", s.prelude);
		if (j.find("\"view\": ") != std::string::npos)
			s.view = viewFrom(jsonGetStr(j, "view", "text"));
		s.max_rows = jsonGetInt(j, "max_rows", s.max_rows);
		s.text_mode = jsonGetStr(j, "text_mode", s.text_mode);
		s.max_output_mb = jsonGetInt(j, "max_output_mb", s.max_output_mb);
		s.reuse_tab = jsonGetBool(j, "reuse_tab", s.reuse_tab);
		s.header_line = jsonGetBool(j, "header_line", s.header_line);
		s.null_text = jsonGetStr(j, "null_text", s.null_text);
		s.right_align = jsonGetBool(j, "right_align", s.right_align);
		s.timeout_s = jsonGetInt(j, "timeout_s", s.timeout_s);
		return s;
	}

	QString configDir() { return QString::fromStdString(nplx::host().pluginsConfigDir()); }
	QString profilesDir() { return configDir() + QStringLiteral("/QueryFiles_profiles"); }

	QString moduleDir()
	{
		Dl_info info{};
		if (dladdr(reinterpret_cast<void*>(&moduleDir), &info) && info.dli_fname)
			return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
		return {};
	}

	// find_duckdb: own setting, File Tools' setting, PATH, beside this plugin, beside File Tools
	QString findDuckdb(const std::string& ownPath, QString* source = nullptr)
	{
		auto found = [&](const QString& p, const char* why) {
			if (source)
				*source = QString::fromUtf8(why);
			return p;
		};
		auto isExe = [](const QString& p) { return !p.isEmpty() && QFileInfo(p).isFile() && QFileInfo(p).isExecutable(); };
		if (!ownPath.empty() && isExe(QString::fromStdString(ownPath)))
			return found(QString::fromStdString(ownPath), "Query Files' setting");
		{
			nplx::Settings ft("FileTools.ini");
			ft.load();
			const QString p = QString::fromStdString(ft.get("Parquet", "DuckdbPath"));
			if (isExe(p))
				return found(p, "File Tools' setting");
		}
		const QString onPath = QStandardPaths::findExecutable(QStringLiteral("duckdb"));
		if (!onPath.isEmpty())
			return found(onPath, "PATH");
		const QString dir = moduleDir();
		if (isExe(dir + QStringLiteral("/duckdb")))
			return found(dir + QStringLiteral("/duckdb"), "the Query Files plugin folder");
		const QString ft = QFileInfo(dir).absolutePath() + QStringLiteral("/FileTools/duckdb");
		if (isExe(ft))
			return found(ft, "the File Tools plugin folder");
		if (source)
			source->clear();
		return {};
	}

	QString duckdbVersion(const QString& exe)
	{
		QProcess p;
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert(QStringLiteral("DUCKDB_AGENT_MODE"), QStringLiteral("0"));
		p.setProcessEnvironment(env);
		p.setProcessChannelMode(QProcess::MergedChannels);
		p.start(exe, { QStringLiteral("--version") });
		if (!p.waitForFinished(5000))
		{
			p.kill();
			p.waitForFinished(1000);
			return {};
		}
		return QString::fromUtf8(p.readAll()).section(QLatin1Char('\n'), 0, 0).trimmed();
	}

	// ---- the editor (dllmain.cpp helpers)
	enum
	{
		F_RUN, F_QUERY_THIS, F_CANCEL, F_SEP1, F_DESCRIBE, F_SUMMARIZE, F_SEP2, F_AS_TABLE, F_SHOW_PANEL, F_SEP3, F_SETTINGS,
		F_HELP, F_ABOUT, NFUNCS
	};
	FuncItem g_funcs[NFUNCS];
	std::map<UINT_PTR, UINT_PTR> g_bind; // SQL tab -> its data tab ("Query this file")
	UINT_PTR g_resultBuf = 0;            // the reused text result tab

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }
	UINT_PTR currentBuffer() { return static_cast<UINT_PTR>(nplx::host().npp(NPPM_GETCURRENTBUFFERID)); }
	QString bufferPath(UINT_PTR buf) { return QString::fromStdString(nplx::host().pathOfBuffer(buf)); }
	bool bufferOpen(UINT_PTR buf) { return buf && nplx::host().npp(NPPM_GETPOSFROMBUFFERID, buf) != -1; }
	bool activateBuffer(UINT_PTR buf)
	{
		const LRESULT pos = nplx::host().npp(NPPM_GETPOSFROMBUFFERID, buf);
		if (pos == -1)
			return false;
		nplx::host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(pos >> 30), pos & 0x3FFFFFFF);
		return true;
	}
	// the text and the modified flag of any open buffer: one not shown is shown for a moment
	bool readBuffer(UINT_PTR buf, std::string& text, bool& modified)
	{
		const nplx::Host& h = nplx::host();
		const LRESULT pos = h.npp(NPPM_GETPOSFROMBUFFERID, buf);
		if (pos == -1)
			return false;
		const int view = static_cast<int>(pos >> 30), idx = static_cast<int>(pos & 0x3FFFFFFF);
		if (static_cast<int>(h.npp(NPPM_GETCURRENTDOCINDEX, 0, view)) == idx)
		{
			NppHandle v = view ? h.data()._scintillaSecondHandle : h.data()._scintillaMainHandle;
			text.assign(static_cast<size_t>(h.sciOn(v, SCI_GETLENGTH)) + 1, '\0');
			h.sciOn(v, SCI_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()));
			text.pop_back();
			modified = h.sciOn(v, SCI_GETMODIFY) != 0;
			return true;
		}
		const UINT_PTR back = currentBuffer();
		h.npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(view), idx);
		text = h.text();
		modified = sci(SCI_GETMODIFY) != 0;
		activateBuffer(back);
		return true;
	}
	void msg(const QString& w, bool warning = false) { nplx::messageBox(TITLE, w.toStdString(), warning); }
	QString lowerExt(const QString& p)
	{
		const QString name = QFileInfo(p).fileName();
		const int dot = name.lastIndexOf(QLatin1Char('.'));
		return dot < 0 ? QString() : name.mid(dot).toLower();
	}
	bool isDataExt(const QString& e)
	{
		for (const char* x : { ".csv", ".tsv", ".tab", ".txt", ".parquet", ".json", ".ndjson", ".jsonl", ".xlsx" })
			if (e == QLatin1String(x))
				return true;
		return false;
	}
	bool isBinaryExt(const QString& e) { return e == QLatin1String(".parquet") || e == QLatin1String(".xlsx"); }
	bool fileExists(const QString& p) { return !p.isEmpty() && QFileInfo(p).isFile(); }

	void focusEditor() { static_cast<QWidget*>(nplx::host().currentView())->setFocus(); }

	void showTextResult(const std::string& text)
	{
		const nplx::Host& h = nplx::host();
		if (!(g_settings.reuse_tab && bufferOpen(g_resultBuf) && activateBuffer(g_resultBuf)))
		{
			h.npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
			h.npp(NPPM_MENUCOMMAND, 0, IDM_FORMAT_AS_UTF_8);
			g_resultBuf = currentBuffer();
		}
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
		sci(SCI_EMPTYUNDOBUFFER);
		sci(SCI_SETSAVEPOINT); // closing it asks nothing
		sci(SCI_DOCUMENTSTART);
		focusEditor();
	}

	void openCsvTab(const std::string& csv)
	{
		const nplx::Host& h = nplx::host();
		h.npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		h.npp(NPPM_MENUCOMMAND, 0, IDM_FORMAT_AS_UTF_8);
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(csv.c_str()));
		sci(SCI_DOCUMENTSTART);
		focusEditor();
	}

	// ---- the table view (result_grid.cpp)
	struct GridPage
	{
		QString title;
		qf::Table table;
		bool capped = false;
	};

	class ResultPanel : public QWidget
	{
	public:
		ResultPanel()
		{
			setObjectName(QStringLiteral("QueryFilesResults"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			_status = new QLabel(this);
			_status->setObjectName(QStringLiteral("status"));
			_stack = new QStackedWidget(this);
			_tabs = new QTabWidget(_stack);
			_tabs->setObjectName(QStringLiteral("tabs"));
			_tabs->setDocumentMode(true);
			_message = new QPlainTextEdit(_stack);
			_message->setObjectName(QStringLiteral("message"));
			_message->setReadOnly(true);
			_stack->addWidget(_tabs);
			_stack->addWidget(_message);
			layout->addWidget(_status);
			layout->addWidget(_stack, 1);
		}

		void showResults(std::vector<GridPage>&& pages, const QString& status)
		{
			_status->setText(status);
			while (_tabs->count())
				delete _tabs->widget(0);
			for (GridPage& page : pages)
				_tabs->addTab(makeTable(page), page.title + (page.capped ? QStringLiteral(" (first %1 rows)").arg(page.table.rows.size()) : QString()));
			_tabs->tabBar()->setVisible(_tabs->count() > 1);
			_tabs->setCurrentIndex(_tabs->count() - 1);
			_stack->setCurrentWidget(_tabs);
			if (auto* t = currentTable())
			{
				t->setFocus();
				if (t->rowCount())
					t->setCurrentCell(0, 0);
			}
		}

		void showMessage(const QString& status, const QString& text)
		{
			_status->setText(status);
			_message->setPlainText(text);
			_stack->setCurrentWidget(_message);
			_message->setFocus();
		}

		QTableWidget* currentTable() const { return qobject_cast<QTableWidget*>(_tabs->currentWidget()); }

	private:
		static bool looksNumeric(const std::string& s)
		{
			if (s.empty())
				return false;
			bool ok = false;
			QString::fromStdString(s).toDouble(&ok);
			return ok;
		}

		QTableWidget* makeTable(const GridPage& page)
		{
			auto* t = new QTableWidget(static_cast<int>(page.table.rows.size()), static_cast<int>(page.table.cols.size()));
			t->setObjectName(QStringLiteral("table"));
			QStringList headers;
			for (const std::string& c : page.table.cols)
				headers << QString::fromStdString(c);
			t->setHorizontalHeaderLabels(headers);
			t->setEditTriggers(QAbstractItemView::NoEditTriggers);
			t->setSelectionBehavior(QAbstractItemView::SelectRows);
			t->verticalHeader()->setDefaultSectionSize(t->fontMetrics().height() + 4);
			// numeric columns right-aligned: every non-NULL cell a number
			std::vector<bool> numeric(page.table.cols.size(), g_settings.right_align);
			for (const auto& row : page.table.rows)
				for (size_t c = 0; c < row.size() && c < numeric.size(); ++c)
					if (numeric[c] && !qf::is_null_cell(row[c]) && !looksNumeric(row[c]))
						numeric[c] = false;
			for (size_t r = 0; r < page.table.rows.size(); ++r)
				for (size_t c = 0; c < page.table.rows[r].size() && c < page.table.cols.size(); ++c)
				{
					const std::string& cell = page.table.rows[r][c];
					const bool isNull = qf::is_null_cell(cell);
					auto* item = new QTableWidgetItem(isNull ? QString::fromStdString(g_settings.null_text) : QString::fromStdString(cell));
					if (isNull)
						item->setForeground(t->palette().color(QPalette::Disabled, QPalette::Text));
					else if (numeric[c])
					{
						item->setData(Qt::EditRole, QString::fromStdString(cell).toDouble());
						item->setData(Qt::DisplayRole, QString::fromStdString(cell));
					}
					item->setData(Qt::UserRole, isNull);
					if (numeric[c])
						item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
					t->setItem(static_cast<int>(r), static_cast<int>(c), item);
				}
			// DuckDB's order until a header is clicked
			t->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
			t->setSortingEnabled(true);
			t->horizontalHeader()->setSortIndicatorShown(true);
			t->resizeColumnsToContents();
			t->setContextMenuPolicy(Qt::CustomContextMenu);
			QObject::connect(t, &QWidget::customContextMenuRequested, t, [this, t](const QPoint& p) { contextMenu(t, p); });
			auto* copy = new QAction(t);
			copy->setShortcut(QKeySequence::Copy);
			copy->setShortcutContext(Qt::WidgetShortcut);
			QObject::connect(copy, &QAction::triggered, t, [t] { copyRows(t, true); });
			t->addAction(copy);
			return t;
		}

		static QString cellText(QTableWidget* t, int r, int c)
		{
			QTableWidgetItem* it = t->item(r, c);
			if (!it)
				return {};
			return it->data(Qt::UserRole).toBool() ? QString() : it->text();
		}

		static void copyRows(QTableWidget* t, bool header)
		{
			QStringList lines;
			if (header)
			{
				QStringList h;
				for (int c = 0; c < t->columnCount(); ++c)
					h << t->horizontalHeaderItem(c)->text();
				lines << h.join(QLatin1Char('\t'));
			}
			for (int r = 0; r < t->rowCount(); ++r)
			{
				if (!t->selectionModel()->isRowSelected(r, QModelIndex()))
					continue;
				QStringList cells;
				for (int c = 0; c < t->columnCount(); ++c)
					cells << cellText(t, r, c);
				lines << cells.join(QLatin1Char('\t'));
			}
			QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')) + QLatin1Char('\n'));
		}

		static std::string csvOf(QTableWidget* t)
		{
			auto quote = [](const QString& s) {
				if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"')) || s.contains(QLatin1Char('\n')))
					return QLatin1Char('"') + QString(s).replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
				return s;
			};
			QStringList lines, h;
			for (int c = 0; c < t->columnCount(); ++c)
				h << quote(t->horizontalHeaderItem(c)->text());
			lines << h.join(QLatin1Char(','));
			for (int r = 0; r < t->rowCount(); ++r)
			{
				QStringList cells;
				for (int c = 0; c < t->columnCount(); ++c)
					cells << quote(cellText(t, r, c));
				lines << cells.join(QLatin1Char(','));
			}
			return (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toStdString();
		}

		void contextMenu(QTableWidget* t, const QPoint& p)
		{
			QMenu m(t);
			const QModelIndex at = t->indexAt(p);
			m.addAction(QStringLiteral("Copy\tCtrl+C"), [t] { copyRows(t, true); });
			m.addAction(QStringLiteral("Copy without header"), [t] { copyRows(t, false); });
			QAction* cell = m.addAction(QStringLiteral("Copy cell"), [t, at] { QApplication::clipboard()->setText(cellText(t, at.row(), at.column())); });
			cell->setEnabled(at.isValid());
			m.addSeparator();
			m.addAction(QStringLiteral("Select all\tCtrl+A"), [t] { t->selectAll(); });
			m.addSeparator();
			m.addAction(QStringLiteral("Open as CSV in a new tab"), [t] { openCsvTab(csvOf(t)); });
			m.exec(t->viewport()->mapToGlobal(p));
		}

		QLabel* _status;
		QStackedWidget* _stack;
		QTabWidget* _tabs;
		QPlainTextEdit* _message;
	};

	QPointer<ResultPanel> g_panel;

	ResultPanel* panel()
	{
		if (!g_panel)
		{
			g_panel = new ResultPanel;
			static DockedWidgetData data;
			data.hClient = g_panel;
			data.pszName = "Query Files";
			data.dlgID = F_SHOW_PANEL;
			data.uMask = DWS_DF_CONT_BOTTOM;
			data.pszModuleName = "QueryFiles.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		nplx::host().setMenuCheck(g_funcs[F_SHOW_PANEL], true);
		return g_panel;
	}

	void showNotice(const QString& status, const std::string& text)
	{
		if (g_settings.view == ResultView::Table)
			panel()->showMessage(status, QString::fromStdString(text));
		else
			showTextResult("-- " + status.toStdString() + "\n\n" + text);
	}

	// ---- running a query (dllmain.cpp start / finish_job; duck_runner.cpp)
	struct Job
	{
		QString exe, db, script, cwd;
		qint64 cap = 0;
		QStringList temps;
		bool grid = false;
		std::vector<qf::Stmt> stmts;
		int base_line = 0;
		QString this_label;
		size_t max_rows = 1000;
		// the run
		int exit_code = -1;
		std::string out;
		bool truncated = false, cancelled = false;
		qint64 ms = 0;
	};

	QPointer<QProcess> g_proc;
	std::unique_ptr<Job> g_job;
	bool g_timedOut = false;
	QElapsedTimer g_clock;
	QPointer<QTimer> g_timeoutTimer;

	void setStatusBar(const QString& s) { nplx::host().setStatus(s.toStdString()); }

	QString runStatus(const Job& j)
	{
		QString s = QStringLiteral("Query Files");
		if (!j.this_label.isEmpty())
			s += QStringLiteral("  \u00B7  THIS = ") + j.this_label;
		return s + QStringLiteral("  \u00B7  ") + QString::number(j.ms / 1000.0, 'f', 2) + QStringLiteral(" s");
	}

	std::string oneLine(const std::string& s, size_t max)
	{
		std::string o;
		bool space = false;
		for (char c : s)
		{
			if (c == '\n' || c == '\r' || c == '\t' || c == ' ')
			{
				space = true;
				continue;
			}
			if (space && !o.empty())
				o += ' ';
			space = false;
			o += c;
			if (o.size() > max)
			{
				o.resize(max);
				o += "...";
				break;
			}
		}
		return o;
	}

	void finishJob()
	{
		std::unique_ptr<Job> j = std::move(g_job);
		if (!j)
			return;
		if (g_timeoutTimer)
			g_timeoutTimer->stop();
		for (const QString& t : j->temps)
			QFile::remove(t);
		QString status = runStatus(*j);
		const std::vector<qf::Section> secs = qf::split_output(j->out);
		const bool failed = j->exit_code != 0 && !j->truncated && !j->cancelled;
		std::string error;
		if (j->cancelled)
			error = g_timedOut ? "Query stopped: it ran longer than the timeout (Settings \xE2\x86\x92 Behavior)." : "Query cancelled.";
		else if (failed)
		{
			const qf::Section& last = secs.back();
			std::string where;
			if (last.stmt < 0)
				where = j->this_label.isEmpty() ? "Error before the first statement (prelude SQL from Settings?)"
												: "Error while reading THIS (" + j->this_label.toStdString() + ")";
			else
			{
				const int l = qf::error_line(last.body);
				const int docLine = j->base_line + j->stmts[static_cast<size_t>(last.stmt)].first_line + (l > 0 ? l : 1);
				where = "Error in statement " + std::to_string(last.stmt + 1) + ", line " + std::to_string(docLine);
			}
			error = where + ":\n\n" + qf::unalias_error(last.body);
			if (j->exit_code == -1)
				error = j->out;
		}
		g_timedOut = false;
		setStatusBar(j->cancelled ? QStringLiteral("Query Files: cancelled") : failed ? QStringLiteral("Query Files: error") : QStringLiteral("Query Files: done"));
		if (j->grid)
		{
			if (!error.empty())
			{
				panel()->showMessage(status, QString::fromStdString(error));
				return;
			}
			std::vector<GridPage> pages;
			for (const qf::Section& s : secs)
			{
				if (s.stmt < 0)
					continue;
				GridPage gp;
				gp.table = qf::parse_csv(s.body, j->max_rows, gp.capped);
				if (gp.table.cols.empty())
					continue; // no result set
				pages.push_back(std::move(gp));
			}
			for (size_t i = 0; i < pages.size(); ++i)
				pages[i].title = QStringLiteral("Result %1").arg(i + 1);
			if (j->truncated)
				status += QStringLiteral("  \u00B7  output stopped at %1 MB").arg(g_settings.max_output_mb);
			if (pages.empty())
				panel()->showMessage(status, QStringLiteral("Done. The statements returned no result set."));
			else
				panel()->showResults(std::move(pages), status);
			return;
		}
		std::string out;
		if (g_settings.header_line)
			out += "-- " + status.toStdString() + "  \xC2\xB7  " + QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")).toStdString() + "\n\n";
		int withOutput = 0;
		for (const qf::Section& s : secs)
			if (s.stmt >= 0 && !s.body.empty())
				++withOutput;
		for (size_t i = 0; i < secs.size(); ++i)
		{
			const qf::Section& s = secs[i];
			if (failed && i + 1 == secs.size())
				break; // the error, below
			if (s.body.empty())
				continue;
			if (s.stmt >= 0 && withOutput > 1)
				out += "-- [" + std::to_string(s.stmt + 1) + "] " + oneLine(qf::unalias_this(j->stmts[static_cast<size_t>(s.stmt)].text, false), 80) + "\n";
			out += qf::unalias_this(qf::clean_text_output(s.body), true) + "\n";
		}
		if (!error.empty())
			out += "-- " + error + "\n";
		if (j->truncated)
			out += "\n-- Output stopped at " + std::to_string(g_settings.max_output_mb) + " MB (Settings \xE2\x86\x92 Results).\n";
		if (out.empty() || (g_settings.header_line && withOutput == 0 && error.empty()))
			out += "-- Done. The statements returned no result set.\n";
		showTextResult(out);
	}

	void cancelDuckdb()
	{
		if (g_proc && g_proc->state() != QProcess::NotRunning && g_job)
		{
			g_job->cancelled = true;
			g_proc->kill();
		}
	}

	// a fresh temp file path with the extension
	QString tempPath(const QString& ext)
	{
		QTemporaryFile t(QDir::tempPath() + QStringLiteral("/qf_XXXXXX") + ext);
		t.setAutoRemove(false);
		if (!t.open())
			return {};
		return t.fileName();
	}

	bool writeFile(const QString& path, const std::string& bytes)
	{
		QFile f(path);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		return f.write(bytes.data(), static_cast<qint64>(bytes.size())) == static_cast<qint64>(bytes.size());
	}

	enum class Kind { Run, Describe, Summarize };

	void start(Kind kind)
	{
		if (g_job)
		{
			if (nplx::askYesNo(TITLE, "A query is still running. Cancel it?"))
				cancelDuckdb();
			return;
		}
		const QString exe = findDuckdb(g_settings.duckdb_path);
		if (exe.isEmpty())
		{
			msg(QStringLiteral("duckdb not found.\n\nPut it on your PATH or next to the plugin (plugins/QueryFiles/duckdb), or set "
							   "its location in Settings. If Datamodder File Tools already uses DuckDB, that one is picked up "
							   "automatically.\n\nDownload: https://duckdb.org/"),
				true);
			return;
		}
		const UINT_PTR cur = currentBuffer();
		const QString curPath = bufferPath(cur);
		const QString curExt = lowerExt(curPath);
		const std::string doc = nplx::host().text();
		std::string sql;
		int baseLine = 0;
		if (kind == Kind::Run)
		{
			const Sci_Position ss = sci(SCI_GETSELECTIONSTART), se = sci(SCI_GETSELECTIONEND);
			if (ss != se && se <= static_cast<Sci_Position>(doc.size()))
			{
				sql = doc.substr(static_cast<size_t>(ss), static_cast<size_t>(se - ss));
				baseLine = static_cast<int>(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(ss)));
			}
			else
				sql = doc;
		}
		else
			sql = kind == Kind::Describe ? "describe this;" : "summarize this;";

		// where THIS comes from
		UINT_PTR srcBuf = 0;
		QString srcPath;
		auto b = g_bind.find(cur);
		const std::string header = qf::this_header_path(doc);
		if (b != g_bind.end() && bufferOpen(b->second))
			srcBuf = b->second;
		else if (!header.empty())
		{
			QString p = QString::fromStdString(header);
			if (QFileInfo(p).isRelative()) // relative to the SQL file
				p = QFileInfo(curPath).absolutePath() + QLatin1Char('/') + p;
			srcPath = p;
		}
		else if (kind != Kind::Run)
			srcBuf = cur; // Describe / Summarize on a data tab
		else if (isDataExt(curExt) && curExt != QLatin1String(".txt"))
		{
			msg(QStringLiteral("This tab is a data file. Use \"Query this file\" to open a SQL tab for it, or Describe / Summarize THIS."));
			return;
		}

		std::vector<qf::Stmt> stmts = qf::split_statements(sql);
		if (stmts.empty())
			return;
		bool usesThis = false;
		for (qf::Stmt& s : stmts)
		{
			if (s.dot)
				continue;
			qf::ThisRewrite r = qf::rewrite_this(s.text);
			if (!r.ok)
			{
				const int line = baseLine + s.first_line + r.line + 1;
				showNotice(QStringLiteral("Query Files  \u00B7  not run"),
					"THIS is reserved by Query Files for the bound data file and can't be used as a name (line " + std::to_string(line)
						+ ").\n\nTHIS is read-only: use it in FROM, JOIN, DESCRIBE, COPY ... TO, but not as an alias, CTE, table or view "
						  "name, or as the target of INSERT / UPDATE / DELETE. For a column called \"this\", write it with double quotes.");
				return;
			}
			usesThis |= r.uses_this;
			s.text = r.text;
		}
		auto j = std::make_unique<Job>();
		j->exe = exe;
		j->db = QString::fromStdString(g_settings.db_file);
		j->grid = g_settings.view == ResultView::Table;
		j->max_rows = static_cast<size_t>(g_settings.max_rows);
		j->cap = static_cast<qint64>(g_settings.max_output_mb) << 20;
		j->base_line = baseLine;

		qf::ScriptOptions o;
		QString thisPath;
		if (usesThis)
		{
			if (!srcBuf && srcPath.isEmpty())
			{
				msg(QStringLiteral("THIS is not bound to a file.\n\nUse \"Query this file\" from a data tab, add a line\n-- this: <path to the file>\n"
								   "at the top of this SQL, or name the file in the query: from 'orders.csv'."));
				return;
			}
			if (srcBuf)
			{
				const QString p = bufferPath(srcBuf);
				const QString ext = lowerExt(p);
				j->this_label = QFileInfo(p).fileName();
				if (isBinaryExt(ext))
					thisPath = p;
				else
				{
					std::string text;
					bool modified = false;
					readBuffer(srcBuf, text, modified);
					if (!modified && fileExists(p))
						thisPath = p; // read from disk
					else
					{
						thisPath = tempPath(ext.isEmpty() || ext == QLatin1String(".txt") ? QStringLiteral(".csv") : ext);
						writeFile(thisPath, text);
						j->temps << thisPath;
						if (modified)
							j->this_label += QStringLiteral(" (unsaved changes)");
					}
				}
			}
			else
			{
				thisPath = srcPath;
				j->this_label = QFileInfo(thisPath).fileName();
			}
			if (!fileExists(thisPath))
			{
				msg(QStringLiteral("The file for THIS was not found:\n\n") + thisPath, true);
				return;
			}
			o.this_reader = qf::reader_sql(thisPath.toStdString(), lowerExt(thisPath).toStdString());
		}
		o.grid = j->grid;
		o.text_mode = g_settings.text_mode;
		o.max_rows = g_settings.max_rows;
		o.prelude = g_settings.prelude;
		j->stmts = stmts;
		j->script = tempPath(QStringLiteral(".sql"));
		if (j->script.isEmpty() || !writeFile(j->script, qf::build_script(o, stmts)))
		{
			msg(QStringLiteral("Could not write the query script to the temp folder."), true);
			return;
		}
		j->temps << j->script;
		// relative paths in the query: next to the SQL file
		if (fileExists(curPath))
			j->cwd = QFileInfo(curPath).absolutePath();
		else if (!thisPath.isEmpty() && j->temps.size() == 1)
			j->cwd = QFileInfo(thisPath).absolutePath();
		else
			j->cwd = QDir::homePath();

		auto* proc = new QProcess(qApp);
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert(QStringLiteral("DUCKDB_AGENT_MODE"), QStringLiteral("0"));
		proc->setProcessEnvironment(env);
		proc->setProcessChannelMode(QProcess::MergedChannels);
		proc->setWorkingDirectory(j->cwd);
		proc->setStandardInputFile(j->script);
		QStringList args{ QStringLiteral("-batch") };
		if (!j->db.isEmpty())
			args << j->db;
		g_job = std::move(j);
		g_proc = proc;
		g_timedOut = false;
		g_clock.start();
		QObject::connect(proc, &QProcess::readyRead, proc, [proc] {
			if (!g_job || g_job->truncated)
			{
				proc->readAll();
				return;
			}
			const QByteArray chunk = proc->readAll();
			g_job->out.append(chunk.constData(), static_cast<size_t>(chunk.size()));
			if (static_cast<qint64>(g_job->out.size()) > g_job->cap)
			{
				g_job->out.resize(static_cast<size_t>(g_job->cap));
				g_job->truncated = true;
				proc->kill();
			}
		});
		QObject::connect(proc, &QProcess::finished, proc, [proc](int code, QProcess::ExitStatus st) {
			if (g_job)
			{
				const QByteArray rest = proc->readAll();
				if (!g_job->truncated)
					g_job->out.append(rest.constData(), static_cast<size_t>(rest.size()));
				g_job->exit_code = st == QProcess::NormalExit ? code : 1;
				g_job->ms = g_clock.elapsed();
				finishJob();
			}
			proc->deleteLater();
		});
		QObject::connect(proc, &QProcess::errorOccurred, proc, [proc](QProcess::ProcessError e) {
			if (e != QProcess::FailedToStart || !g_job)
				return;
			g_job->exit_code = -1;
			g_job->out = ("Could not start " + g_job->exe + ": " + proc->errorString()).toStdString();
			finishJob();
			proc->deleteLater();
		});
		setStatusBar(QStringLiteral("Query Files: running...  (Plugins \u2192 Datamodder Query Files \u2192 Cancel query)"));
		if (g_settings.timeout_s > 0)
		{
			if (!g_timeoutTimer)
			{
				g_timeoutTimer = new QTimer(qApp);
				g_timeoutTimer->setSingleShot(true);
				QObject::connect(g_timeoutTimer, &QTimer::timeout, [] {
					g_timedOut = true;
					cancelDuckdb();
				});
			}
			g_timeoutTimer->start(g_settings.timeout_s * 1000);
		}
		proc->start(g_job->exe, args);
	}

	// ---- commands
	void cmdRun() { start(Kind::Run); }
	void cmdDescribe() { start(Kind::Describe); }
	void cmdSummarize() { start(Kind::Summarize); }
	void cmdCancel()
	{
		if (g_job)
			cancelDuckdb();
		else
			msg(QStringLiteral("No query is running."));
	}

	void cmdQueryThis()
	{
		const UINT_PTR data = currentBuffer();
		const QString p = bufferPath(data);
		if (lowerExt(p) == QLatin1String(".sql"))
		{
			msg(QStringLiteral("Open a data file first (CSV, Parquet, JSON, Excel ...), then choose Query this file."));
			return;
		}
		const std::string head = fileExists(p) ? "-- this: " + p.toStdString() + "\n" : "-- THIS = " + QFileInfo(p).fileName().toStdString() + " (unsaved tab)\n";
		const std::string text = head + "select *\nfrom this\nlimit 100;\n";
		const nplx::Host& h = nplx::host();
		h.npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		h.npp(NPPM_MENUCOMMAND, 0, IDM_FORMAT_AS_UTF_8);
		h.npp(NPPM_SETCURRENTLANGTYPE, 0, L_SQL);
		g_bind[currentBuffer()] = data;
		sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
		sci(SCI_EMPTYUNDOBUFFER);
		sci(SCI_DOCUMENTEND);
		focusEditor();
	}

	void updateViewCheck() { nplx::host().setMenuCheck(g_funcs[F_AS_TABLE], g_settings.view == ResultView::Table); }

	void cmdToggleView()
	{
		g_settings.view = g_settings.view == ResultView::Table ? ResultView::Text : ResultView::Table;
		saveSettings();
		updateViewCheck();
	}

	void cmdShowPanel()
	{
		if (g_panel && g_panel->isVisible())
		{
			nplx::host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
			nplx::host().setMenuCheck(g_funcs[F_SHOW_PANEL], false);
		}
		else
			panel();
	}

	// ---- Settings (settings_dialog.cpp)
	struct ModeChoice
	{
		const char* mode;
		const char* label;
	};
	const ModeChoice MODES[] = { { "duckbox", "Box with column types (duckbox)" }, { "box", "Box" }, { "table", "ASCII table" },
		{ "markdown", "Markdown" }, { "csv", "CSV" }, { "json", "JSON" }, { "line", "One value per line" } };

	class SettingsDialog : public QDialog
	{
	public:
		explicit SettingsDialog(QWidget* parent) : QDialog(parent)
		{
			setObjectName(QStringLiteral("QueryFilesSettings"));
			setWindowTitle(QStringLiteral("Query Files Settings"));
			auto* layout = new QVBoxLayout(this);
			auto* tabs = new QTabWidget(this);
			layout->addWidget(tabs);

			// DuckDB
			auto* duck = new QWidget(tabs);
			auto* df = new QFormLayout(duck);
			_exe = new QLineEdit(duck);
			_exe->setObjectName(QStringLiteral("duckdbPath"));
			_exe->setPlaceholderText(QStringLiteral("automatic"));
			auto* browseExe = new QPushButton(QStringLiteral("Browse..."), duck);
			auto* exeRow = new QHBoxLayout;
			exeRow->addWidget(_exe, 1);
			exeRow->addWidget(browseExe);
			df->addRow(QStringLiteral("duckdb:"), exeRow);
			_inUse = new QLabel(duck);
			_inUse->setObjectName(QStringLiteral("inUse"));
			_inUse->setWordWrap(true);
			_inUse->setTextInteractionFlags(Qt::TextSelectableByMouse);
			df->addRow(QString(), _inUse);
			_db = new QLineEdit(duck);
			_db->setObjectName(QStringLiteral("databaseFile"));
			_db->setPlaceholderText(QStringLiteral("in memory"));
			auto* browseDb = new QPushButton(QStringLiteral("Browse..."), duck);
			auto* dbRow = new QHBoxLayout;
			dbRow->addWidget(_db, 1);
			dbRow->addWidget(browseDb);
			df->addRow(QStringLiteral("Database file:"), dbRow);
			_prelude = new QPlainTextEdit(duck);
			_prelude->setObjectName(QStringLiteral("prelude"));
			df->addRow(QStringLiteral("SQL run before every query:"), _prelude);
			tabs->addTab(duck, QStringLiteral("DuckDB"));
			connect(browseExe, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("duckdb"));
				if (!f.isEmpty())
					_exe->setText(f);
			});
			connect(browseDb, &QPushButton::clicked, this, [this] {
				const QString f = QFileDialog::getSaveFileName(this, QStringLiteral("Database file"), QString(), QStringLiteral("DuckDB (*.duckdb *.db);;All files (*)"),
					nullptr, QFileDialog::DontConfirmOverwrite);
				if (!f.isEmpty())
					_db->setText(f);
			});
			connect(_exe, &QLineEdit::editingFinished, this, [this] { refreshInUse(); });

			// Results
			auto* res = new QWidget(tabs);
			auto* rf = new QFormLayout(res);
			_view = new QComboBox(res);
			_view->setObjectName(QStringLiteral("view"));
			_view->addItems({ QStringLiteral("Text in a tab"), QStringLiteral("Table in a docked panel") });
			rf->addRow(QStringLiteral("Show results as:"), _view);
			_maxRows = new QSpinBox(res);
			_maxRows->setRange(1, 10000000);
			rf->addRow(QStringLiteral("Maximum rows:"), _maxRows);
			_mode = new QComboBox(res);
			for (const ModeChoice& m : MODES)
				_mode->addItem(QString::fromUtf8(m.label), QString::fromUtf8(m.mode));
			rf->addRow(QStringLiteral("Text format:"), _mode);
			_maxMb = new QSpinBox(res);
			_maxMb->setRange(1, 4096);
			_maxMb->setSuffix(QStringLiteral(" MB"));
			rf->addRow(QStringLiteral("Maximum output:"), _maxMb);
			_reuse = new QCheckBox(QStringLiteral("Reuse the result tab"), res);
			_header = new QCheckBox(QStringLiteral("Header line with THIS and the run time"), res);
			rf->addRow(_reuse);
			rf->addRow(_header);
			_nullText = new QLineEdit(res);
			rf->addRow(QStringLiteral("Table: NULL shown as:"), _nullText);
			_right = new QCheckBox(QStringLiteral("Table: numbers right-aligned"), res);
			rf->addRow(_right);
			tabs->addTab(res, QStringLiteral("Results"));

			// Behavior
			auto* beh = new QWidget(tabs);
			auto* bf = new QFormLayout(beh);
			_timeout = new QSpinBox(beh);
			_timeout->setRange(0, 86400);
			_timeout->setSpecialValueText(QStringLiteral("none"));
			_timeout->setSuffix(QStringLiteral(" s"));
			bf->addRow(QStringLiteral("Timeout:"), _timeout);
			tabs->addTab(beh, QStringLiteral("Behavior"));

			// Profiles
			auto* prof = new QWidget(tabs);
			auto* pl = new QVBoxLayout(prof);
			_profiles = new QComboBox(prof);
			_profiles->setObjectName(QStringLiteral("profiles"));
			pl->addWidget(new QLabel(QStringLiteral("Saved settings:"), prof));
			pl->addWidget(_profiles);
			auto* prow = new QHBoxLayout;
			auto* load = new QPushButton(QStringLiteral("Load"), prof);
			auto* save = new QPushButton(QStringLiteral("Save as..."), prof);
			auto* del = new QPushButton(QStringLiteral("Delete"), prof);
			prow->addWidget(load);
			prow->addWidget(save);
			prow->addWidget(del);
			pl->addLayout(prow);
			pl->addStretch(1);
			tabs->addTab(prof, QStringLiteral("Profiles"));
			connect(load, &QPushButton::clicked, this, [this] {
				QFile f(profilesDir() + QLatin1Char('/') + _profiles->currentText() + QStringLiteral(".json"));
				if (!_profiles->currentText().isEmpty() && f.open(QIODevice::ReadOnly))
					toUi(settingsFromJson(f.readAll().toStdString()));
			});
			connect(save, &QPushButton::clicked, this, [this] {
				const QString name = QInputDialog::getText(this, QStringLiteral("Save profile"), QStringLiteral("Name:")).trimmed();
				if (name.isEmpty() || name.contains(QLatin1Char('/')))
					return;
				QDir().mkpath(profilesDir());
				writeFile(profilesDir() + QLatin1Char('/') + name + QStringLiteral(".json"), settingsToJson(fromUi()));
				refreshProfiles();
				_profiles->setCurrentText(name);
			});
			connect(del, &QPushButton::clicked, this, [this] {
				if (_profiles->currentText().isEmpty())
					return;
				QFile::remove(profilesDir() + QLatin1Char('/') + _profiles->currentText() + QStringLiteral(".json"));
				refreshProfiles();
			});

			auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
			layout->addWidget(buttons);
			connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
			connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
			toUi(g_settings);
			refreshProfiles();
		}

		void toUi(const QuerySettings& s)
		{
			_exe->setText(QString::fromStdString(s.duckdb_path));
			_db->setText(QString::fromStdString(s.db_file));
			_prelude->setPlainText(QString::fromStdString(s.prelude));
			_view->setCurrentIndex(s.view == ResultView::Table ? 1 : 0);
			_maxRows->setValue(s.max_rows);
			const int m = _mode->findData(QString::fromStdString(s.text_mode));
			_mode->setCurrentIndex(m < 0 ? 0 : m);
			_maxMb->setValue(s.max_output_mb);
			_reuse->setChecked(s.reuse_tab);
			_header->setChecked(s.header_line);
			_nullText->setText(QString::fromStdString(s.null_text));
			_right->setChecked(s.right_align);
			_timeout->setValue(s.timeout_s);
			refreshInUse();
		}

		QuerySettings fromUi() const
		{
			QuerySettings s;
			s.duckdb_path = _exe->text().trimmed().toStdString();
			s.db_file = _db->text().trimmed().toStdString();
			s.prelude = _prelude->toPlainText().toStdString();
			s.view = _view->currentIndex() == 1 ? ResultView::Table : ResultView::Text;
			s.max_rows = _maxRows->value();
			s.text_mode = _mode->currentData().toString().toStdString();
			s.max_output_mb = _maxMb->value();
			s.reuse_tab = _reuse->isChecked();
			s.header_line = _header->isChecked();
			s.null_text = _nullText->text().toStdString();
			s.right_align = _right->isChecked();
			s.timeout_s = _timeout->value();
			return s;
		}

	private:
		void refreshInUse()
		{
			QString source;
			const QString exe = findDuckdb(_exe->text().trimmed().toStdString(), &source);
			if (exe.isEmpty())
				_inUse->setText(QStringLiteral("duckdb not found. Download it from https://duckdb.org/ and put it on your PATH or next to the plugin, or browse to it above."));
			else
			{
				QString text = QStringLiteral("In use (from %1):  %2").arg(source, exe);
				const QString ver = duckdbVersion(exe);
				if (!ver.isEmpty())
					text += QStringLiteral("\nVersion: ") + ver;
				_inUse->setText(text);
			}
		}

		void refreshProfiles()
		{
			_profiles->clear();
			for (const QString& f : QDir(profilesDir()).entryList({ QStringLiteral("*.json") }, QDir::Files, QDir::Name))
				_profiles->addItem(f.chopped(5));
		}

		QLineEdit *_exe, *_db, *_nullText;
		QLabel* _inUse;
		QPlainTextEdit* _prelude;
		QComboBox *_view, *_mode, *_profiles;
		QSpinBox *_maxRows, *_maxMb, *_timeout;
		QCheckBox *_reuse, *_header, *_right;
	};

	void cmdSettings()
	{
		SettingsDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		if (dlg.exec() == QDialog::Accepted)
		{
			g_settings = dlg.fromUi();
			saveSettings();
		}
		updateViewCheck();
	}

	void cmdAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Query CSV, JSON and Parquet files with SQL.\nCopyright (c) 2026 Datamodder. MIT License.");
	}

	void cmdHelp()
	{
		const std::string p = (moduleDir() + QStringLiteral("/help.txt")).toStdString();
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
	}

	struct Init
	{
		Init()
		{
			const char* names[NFUNCS] = { "Run query", "Query this file", "Cancel query", "", "Describe THIS", "Summarize THIS", "",
				"Results as table", "Show result panel", "", "Settings...", "Help", "About" };
			PFUNCPLUGINCMD actions[NFUNCS] = { cmdRun, cmdQueryThis, cmdCancel, nullptr, cmdDescribe, cmdSummarize, nullptr,
				cmdToggleView, cmdShowPanel, nullptr, cmdSettings, cmdHelp, cmdAbout };
			for (int i = 0; i < NFUNCS; i++)
			{
				nplx::setItemName(g_funcs[i], names[i]);
				g_funcs[i]._pFunc = actions[i];
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadSettings();
				updateViewCheck();
				break;
			case NPPN_FILECLOSED:
			{
				const UINT_PTR buf = static_cast<UINT_PTR>(n->nmhdr.idFrom);
				for (auto it = g_bind.begin(); it != g_bind.end();)
					it = (it->first == buf || it->second == buf) ? g_bind.erase(it) : std::next(it);
				if (buf == g_resultBuf)
					g_resultBuf = 0;
				break;
			}
			case NPPN_SHUTDOWN:
				if (g_proc)
				{
					g_job.reset();
					g_proc->kill();
					g_proc->waitForFinished(2000);
				}
				g_panel = nullptr;
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Datamodder Query Files", g_funcs, NFUNCS, notify, message)
