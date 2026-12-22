// NppSnippets 1.7.1 - code snippets plug-in, ported to NotePadLX (Linux).
// Copyright (c) Frank Fesevur, GNU GPL v2 (see LICENSE.md). https://www.fesevur.com/nppsnippets
//
// A rewrite of upstream's Win32 code (NppSnippets.cpp, DlgConsole.cpp, the Dlg*.cpp dialogs, Snippets.cpp,
// Library.cpp, SnippetsDB.cpp, SqliteDB.cpp, Options.cpp) on the kit and Qt: the same menu, docked panel (library
// combo, filter, list of snippets, the same context menus), dialogs, messages, NppSnippets.ini [Options] keys
// (Show, ToolbarIcon, Indent, DBFile, Version) and the same SQLite database NppSnippets.sqlite (schema version 3,
// upgrades from 1 and 2, Template.sqlite copied on first use, import/export of libraries).
//
// NPLX: SQLite through Qt SQL (QSQLITE) instead of the bundled sqlite3.c.
// NPLX: the database is looked for at DBFile, then in the plugins config folder; when missing, Template.sqlite from the
//       plugin's folder is copied there (upstream also looks in <Notepad++>\plugins\Config and copies the template
//       from the plugins home or <Notepad++>\plugins\NppSnippets).
// NPLX: a snippet saved with "Use default" as the language of the new document reads back as "Use default"
//       (upstream reads the NULL back as Normal Text).
// NPLX: right-clicking a snippet selects it before the context menu is shown.
// NPLX: the Options dialog warns about the toolbar icon when the toolbar icon option changed (upstream compared the
//       Indent check box).
// NPLX: "Editing the languages requires at least version 5.93 of Notepad++" can not happen: the language messages
//       are always there.
// NPLX: the toolbar icon and the panel's tab icon are snippets.png (upstream's 16x16 bitmap, its background made
//       transparent).

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "menuCmdID.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVariant>

#include <dlfcn.h>

#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace
{
	using nplx::host;

	const QString PLUGIN_NAME = QStringLiteral("Snippets");
	const char* VERSION = "1.7.1";
	constexpr int nbFunc = 11;
	FuncItem g_funcItem[nbFunc];
	LangType g_currentLang = L_TEXT; // the language of the current document

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	QString pluginDir()
	{
		Dl_info info {};
		if (!dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return QString();
		return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
	}

	void MsgBox(const QString& msg)
	{
		QMessageBox box(QMessageBox::NoIcon, PLUGIN_NAME, msg, QMessageBox::Ok, mainWindow());
		box.setObjectName(QStringLiteral("SnippetsMessage"));
		box.exec();
	}

	bool MsgBoxYesNo(const QString& msg)
	{
		QMessageBox box(QMessageBox::NoIcon, PLUGIN_NAME, msg, QMessageBox::Yes | QMessageBox::No, mainWindow());
		box.setObjectName(QStringLiteral("SnippetsQuestion"));
		return box.exec() == QMessageBox::Yes;
	}

	struct WaitCursor
	{
		explicit WaitCursor(bool show = true)
		{
			if (show)
				Show();
		}
		void Show()
		{
			if (!_shown)
				QApplication::setOverrideCursor(Qt::WaitCursor);
			_shown = true;
		}
		~WaitCursor()
		{
			if (_shown)
				QApplication::restoreOverrideCursor();
		}
		bool _shown = false;
	};

	LRESULT SendMsg(UINT msg, WPARAM w = 0, LPARAM l = 0) { return host().sci(msg, w, l); }

	// the text with the line endings of the current document (or of toLineEnding)
	QString ConvertLineEnding(const QString& from, int toLineEnding = -1)
	{
		if (toLineEnding < 0)
			toLineEnding = static_cast<int>(SendMsg(SCI_GETEOLMODE));
		QString lineend = QStringLiteral("\r\n");
		if (toLineEnding == SC_EOL_CR)
			lineend = QStringLiteral("\r");
		else if (toLineEnding == SC_EOL_LF)
			lineend = QStringLiteral("\n");
		QString to;
		const qsizetype len = from.size();
		for (qsizetype i = 0; i < len; i++)
		{
			if (from[i] == QLatin1Char('\r') && i + 1 < len)
			{
				if (from[i + 1] == QLatin1Char('\n'))
					i++;
				to += lineend;
				continue;
			}
			if (from[i] == QLatin1Char('\n'))
			{
				to += lineend;
				continue;
			}
			to += from[i];
		}
		return to;
	}

	// ---- options (NppSnippets.ini) ----

	struct Options
	{
		bool toolbarIcon = true;
		bool indentSnippet = true;
		bool showConsoleDlg = true;
		QString prevVersion;
		QString DBFile;
		bool loaded = false;

		nplx::Settings& ini()
		{
			static nplx::Settings s("NppSnippets.ini");
			return s;
		}
		void Read()
		{
			if (loaded)
				return;
			loaded = true;
			nplx::Settings& s = ini();
			s.load();
			showConsoleDlg = s.getBool("Options", "Show", true);
			toolbarIcon = s.getBool("Options", "ToolbarIcon", true);
			indentSnippet = s.getBool("Options", "Indent", true);
			prevVersion = QString::fromStdString(s.get("Options", "Version", ""));
			DBFile = QString::fromStdString(s.get("Options", "DBFile", ""));
		}
		void Write()
		{
			if (!loaded)
				return;
			nplx::Settings& s = ini();
			s.load();
			s.setBool("Options", "Show", showConsoleDlg);
			s.setBool("Options", "ToolbarIcon", toolbarIcon);
			s.setBool("Options", "Indent", indentSnippet);
			s.set("Options", "DBFile", DBFile.toStdString());
			s.set("Options", "Version", VERSION);
			s.save();
		}
	};
	Options& options()
	{
		static Options o;
		o.Read();
		return o;
	}

	// ---- the database (SqliteDB.cpp, SnippetsDB.cpp) ----

	struct SqliteException : std::runtime_error
	{
		using std::runtime_error::runtime_error;
	};

	// upstream's statements name their parameters @name; Qt binds :name
	QString qtSql(const char* sql)
	{
		QString s = QString::fromUtf8(sql);
		s.replace(QLatin1Char('@'), QLatin1Char(':'));
		return s;
	}

	class Statement
	{
	public:
		Statement(QSqlDatabase db, const char* sql = nullptr) : _query(db)
		{
			if (sql)
				Prepare(sql);
		}
		void Prepare(const char* sql)
		{
			_query.setForwardOnly(true);
			if (!_query.prepare(qtSql(sql)))
				throw SqliteException(_query.lastError().text().toStdString());
		}
		void Bind(const char* param, const QVariant& val) { _query.bindValue(QString::fromLatin1(param).replace(QLatin1Char('@'), QLatin1Char(':')), val); }
		void BindNull(const char* param) { Bind(param, QVariant()); }
		void SaveRecord()
		{
			if (!_query.exec())
				throw SqliteException(_query.lastError().text().toStdString());
		}
		bool GetNextRecord()
		{
			if (!_executed)
			{
				SaveRecord();
				_executed = true;
			}
			return _query.next();
		}
		QVariant Column(const char* name) const { return _query.value(QString::fromLatin1(name)); }
		QVariant Column(int col) const { return _query.value(col); }
		int GetIntColumn(const char* name) const { return Column(name).toInt(); }
		QString GetTextColumn(const char* name) const { return Column(name).toString(); }
		int GetColumnCount() const { return _query.record().count(); }
		void Finalize()
		{
			_query.finish();
			_executed = false;
		}

	private:
		QSqlQuery _query;
		bool _executed = false;
	};

	class SnippetsDB
	{
	public:
		~SnippetsDB() { Close(); }

		void SetFilename(const QString& file)
		{
			if (file != _dbFile)
				Close();
			_dbFile = file;
		}
		QString GetFilename() const { return _dbFile; }

		void Open()
		{
			if (_db.isValid() && _db.isOpen())
				return;
			if (_dbFile.isEmpty())
				throw SqliteException("Filename not set!");
			_connection = QStringLiteral("NppSnippets-%1").arg(++_connections);
			_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), _connection);
			_db.setDatabaseName(_dbFile);
			if (!_db.open())
			{
				const std::string error = _db.lastError().text().toStdString();
				Close();
				throw SqliteException(error);
			}
			// Make sure the database has the right version
			if (!CheckDBVersion())
			{
				Close();
				throw SqliteException("Database has wrong version, please regenerate!");
			}
			EnableForeignKeys();
		}

		void Close()
		{
			if (_connection.isEmpty())
				return;
			_db.close();
			_db = QSqlDatabase();
			QSqlDatabase::removeDatabase(_connection);
			_connection.clear();
		}

		QSqlDatabase db() const { return _db; }

		void Execute(const char* sql)
		{
			QSqlQuery q(_db);
			if (!q.exec(QString::fromUtf8(sql)))
				throw SqliteException(q.lastError().text().toStdString());
		}
		void BeginTransaction() { Execute("BEGIN TRANSACTION;"); }
		void CommitTransaction() { Execute("COMMIT TRANSACTION;"); }
		void RollbackTransaction()
		{
			QSqlQuery q(_db);
			q.exec(QStringLiteral("ROLLBACK TRANSACTION;"));
		}
		void EnableForeignKeys() { Execute("PRAGMA foreign_keys = ON;"); }
		void Vacuum() { Execute("VACUUM;"); }

		void Attach(const QString& file, const char* alias)
		{
			QSqlQuery q(_db);
			q.prepare(QStringLiteral("ATTACH DATABASE :file AS %1").arg(QString::fromLatin1(alias)));
			q.bindValue(QStringLiteral(":file"), file);
			if (!q.exec())
				throw SqliteException(q.lastError().text().toStdString());
		}
		void Detach(const char* alias) { Execute(QStringLiteral("DETACH DATABASE %1").arg(QString::fromLatin1(alias)).toUtf8().constData()); }

		long GetUserVersion(const char* dbname = nullptr)
		{
			QSqlQuery q(_db);
			if (!q.exec(QStringLiteral("PRAGMA %1user_version").arg(dbname ? QString::fromLatin1(dbname) + QLatin1Char('.') : QString())) || !q.next())
				return 0;
			return q.value(0).toInt();
		}
		void SetUserVersion(long version, const char* dbname = nullptr)
		{
			Execute(QStringLiteral("PRAGMA %1user_version = %2").arg(dbname ? QString::fromLatin1(dbname) + QLatin1Char('.') : QString()).arg(version).toUtf8().constData());
		}

		QString SqliteVersion()
		{
			QSqlDatabase mem = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("NppSnippets-version"));
			mem.setDatabaseName(QStringLiteral(":memory:"));
			QString v;
			if (mem.open())
			{
				QSqlQuery q(mem);
				if (q.exec(QStringLiteral("SELECT sqlite_version()")) && q.next())
					v = q.value(0).toString();
			}
			mem = QSqlDatabase();
			QSqlDatabase::removeDatabase(QStringLiteral("NppSnippets-version"));
			return v;
		}

		void CreateExportDB();
		void ImportLibrary(const QString& db, int orgLibID);

	private:
		bool CheckDBVersion()
		{
			WaitCursor wait(false);
			switch (GetUserVersion())
			{
				case 0:
					// Database probably not found
					return false;
				case 1:
					wait.Show();
					UpgradeDatabase_1_2();
					[[fallthrough]];
				case 2:
					wait.Show();
					UpgradeDatabase_2_3();
					Vacuum();
					[[fallthrough]];
				case 3:
					// The right version!
					return true;
				default:
					// Running with an newer database!
					return false;
			}
		}
		void UpgradeDatabase_1_2();
		void UpgradeDatabase_2_3();
		void ImportSnippets(int orgLibID, int newLibID);
		void ImportLanguages(int orgLibID, int newLibID);

		QString _dbFile;
		QString _connection;
		QSqlDatabase _db;
		static inline int _connections = 0;
	};

	SnippetsDB* g_db = nullptr;

	// ---- Snippet, Library ----

	struct Snippet
	{
		int SnippetID = 0;
		int LibraryID = 0;
		QString Name; // null when not set
		QString BeforeSelection;
		QString AfterSelection;
		bool ReplaceSelection = false;
		bool NewDocument = false;
		int NewDocumentLang = L_EXTERNAL;
		int Sort = 0;

		void Set(const Statement& stmt)
		{
			SnippetID = stmt.GetIntColumn("SnippetID");
			LibraryID = stmt.GetIntColumn("LibraryID");
			Name = stmt.GetTextColumn("Name");
			BeforeSelection = stmt.GetTextColumn("BeforeSelection");
			AfterSelection = stmt.GetTextColumn("AfterSelection");
			ReplaceSelection = stmt.GetIntColumn("ReplaceSelection") != 0;
			NewDocument = stmt.GetIntColumn("NewDocument") != 0;
			Sort = stmt.GetIntColumn("Sort");
			const QVariant lang = stmt.Column("NewDocumentLang");
			NewDocumentLang = lang.isNull() ? L_EXTERNAL : lang.toInt();
		}

		void SaveToDB()
		{
			g_db->Open();
			Statement stmt(g_db->db());
			bool adding = false;
			if (SnippetID == 0)
			{
				adding = true;
				// Determine the last used SnippetID
				Statement stmt2(g_db->db(), "SELECT MAX(SnippetID) AS MaxID FROM Snippets");
				stmt2.GetNextRecord();
				SnippetID = stmt2.GetIntColumn("MaxID") + 1;
				stmt2.Finalize();
				stmt.Prepare("INSERT INTO Snippets(SnippetID, LibraryID, Name, BeforeSelection, AfterSelection, ReplaceSelection, NewDocument, NewDocumentLang, Sort) VALUES (@id, @libid, @name, @before, @after, @replace, @newdoc, @newdoclang, @sort)");
			}
			else
				stmt.Prepare("UPDATE Snippets SET Name = @name, BeforeSelection = @before, AfterSelection = @after, ReplaceSelection = @replace, NewDocument = @newdoc, NewDocumentLang = @newdoclang, Sort = @sort WHERE SnippetID = @id");
			stmt.Bind("@id", SnippetID);
			if (adding)
				stmt.Bind("@libid", LibraryID);
			stmt.Bind("@name", Name);
			stmt.Bind("@before", BeforeSelection);
			stmt.Bind("@after", AfterSelection.isEmpty() ? QVariant() : QVariant(AfterSelection));
			stmt.Bind("@replace", ReplaceSelection ? 1 : 0);
			stmt.Bind("@newdoc", NewDocument ? 1 : 0);
			stmt.Bind("@newdoclang", NewDocumentLang == L_EXTERNAL ? QVariant() : QVariant(NewDocumentLang));
			stmt.Bind("@sort", Sort == 0 ? QVariant() : QVariant(Sort));
			stmt.SaveRecord();
			stmt.Finalize();
		}

		void DeleteFromDB()
		{
			g_db->Open();
			Statement stmt(g_db->db(), "DELETE FROM Snippets WHERE SnippetID = @id");
			stmt.Bind("@id", SnippetID);
			stmt.SaveRecord();
			stmt.Finalize();
		}

		// the first line with text, at most 50 characters
		void GuessName()
		{
			if (!Name.isNull() || BeforeSelection.isNull())
				return;
			qsizetype start = -1, p = 0;
			for (; p < BeforeSelection.size(); p++)
			{
				const QChar c = BeforeSelection[p];
				if (c.isSpace())
				{
					if (start >= 0 && (c == QLatin1Char('\r') || c == QLatin1Char('\n')))
						break;
				}
				else if (start < 0)
					start = p;
			}
			if (start < 0)
				return;
			Name = BeforeSelection.mid(start, std::min<qsizetype>(p - start, 50));
		}
	};

	struct Library
	{
		int LibraryID = 0;
		QString Name;
		QString CreatedBy;
		QString Comments;
		bool SortAlphabetic = true;

		void Set(const Statement& stmt)
		{
			LibraryID = stmt.GetIntColumn("LibraryID");
			Name = stmt.GetTextColumn("Name");
			CreatedBy = stmt.GetTextColumn("CreatedBy");
			Comments = stmt.GetTextColumn("Comments");
			SortAlphabetic = stmt.GetIntColumn("SortBy") == 0;
		}

		void SaveToDB()
		{
			g_db->Open();
			Statement stmt(g_db->db());
			if (LibraryID == 0)
			{
				Statement stmt2(g_db->db(), "SELECT MAX(LibraryID) AS MaxID FROM Library");
				stmt2.GetNextRecord();
				LibraryID = stmt2.GetIntColumn("MaxID") + 1;
				stmt2.Finalize();
				stmt.Prepare("INSERT INTO Library(LibraryID, Name, CreatedBy, Comments, SortBy) VALUES (@id, @name, @createdby, @comments, @sortby)");
			}
			else
				stmt.Prepare("UPDATE Library SET Name = @name, CreatedBy = @createdby, Comments = @comments, SortBy = @sortby WHERE LibraryID = @id");
			stmt.Bind("@id", LibraryID);
			stmt.Bind("@name", Name);
			stmt.Bind("@createdby", CreatedBy.isEmpty() ? QVariant() : QVariant(CreatedBy));
			stmt.Bind("@comments", Comments.isEmpty() ? QVariant() : QVariant(Comments));
			stmt.Bind("@sortby", SortAlphabetic ? 0 : 1);
			stmt.SaveRecord();
			stmt.Finalize();
		}

		void DeleteFromDB()
		{
			g_db->Open();
			Statement stmt(g_db->db(), "DELETE FROM Library WHERE LibraryID = @id");
			stmt.Bind("@id", LibraryID);
			stmt.SaveRecord();
			stmt.Finalize();
		}

		void AddLanguageToDB(int lang)
		{
			g_db->Open();
			Statement stmt(g_db->db(), "INSERT INTO LibraryLang(LibraryID, Lang) VALUES (@id, @lang)");
			stmt.Bind("@id", LibraryID);
			stmt.Bind("@lang", lang);
			stmt.SaveRecord();
			stmt.Finalize();
		}

		void ExportTo(const QString& filename)
		{
			// Create the tables in the new database (or the existing one)
			g_db->Open();
			g_db->Attach(filename, "export");
			g_db->CreateExportDB();
			g_db->Detach("export");
			g_db->Close();

			// Use that database as the "base" database and import the current library into it
			const QString orgFile = g_db->GetFilename();
			g_db->SetFilename(filename);
			try
			{
				g_db->Open();
				g_db->ImportLibrary(orgFile, LibraryID);
			}
			catch (...)
			{
				g_db->SetFilename(orgFile);
				throw;
			}
			g_db->SetFilename(orgFile);
		}
	};

	void SnippetsDB::ImportLibrary(const QString& db, int orgLibID)
	{
		Attach(db, "Import");
		Statement stmt(_db, "SELECT * FROM Import.Library WHERE LibraryID = @id");
		stmt.Bind("@id", orgLibID);
		if (stmt.GetNextRecord())
		{
			Library lib;
			lib.Set(stmt);
			stmt.Finalize();
			lib.LibraryID = 0;
			lib.SaveToDB();
			ImportSnippets(orgLibID, lib.LibraryID);
			ImportLanguages(orgLibID, lib.LibraryID);
		}
		stmt.Finalize();
		Detach("Import");
	}

	void SnippetsDB::ImportSnippets(int orgLibID, int newLibID)
	{
		std::vector<Snippet> snippets;
		{
			Statement stmt(_db, "SELECT * FROM Import.Snippets WHERE LibraryID = @libid");
			stmt.Bind("@libid", orgLibID);
			while (stmt.GetNextRecord())
			{
				Snippet snip;
				snip.Set(stmt);
				snippets.push_back(snip);
			}
			stmt.Finalize();
		}
		for (Snippet& snip : snippets)
		{
			snip.SnippetID = 0;
			snip.LibraryID = newLibID;
			snip.SaveToDB();
		}
	}

	void SnippetsDB::ImportLanguages(int orgLibID, int newLibID)
	{
		std::vector<int> langs;
		{
			Statement stmtSelect(_db, "SELECT Lang FROM Import.LibraryLang WHERE LibraryID = @libid");
			stmtSelect.Bind("@libid", orgLibID);
			while (stmtSelect.GetNextRecord())
				langs.push_back(stmtSelect.Column(0).toInt());
			stmtSelect.Finalize();
		}
		Statement stmtInsert(_db, "INSERT INTO LibraryLang(LibraryID, Lang) VALUES (@libid, @lang)");
		for (int lang : langs)
		{
			stmtInsert.Bind("@libid", newLibID);
			stmtInsert.Bind("@lang", lang);
			stmtInsert.SaveRecord();
		}
		stmtInsert.Finalize();
	}

	void SnippetsDB::CreateExportDB()
	{
		BeginTransaction();
		Execute("CREATE TABLE IF NOT EXISTS Export.Library(LibraryID INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL, Name TEXT NOT NULL, CreatedBy TEXT, Comments TEXT, SortBy INTEGER NOT NULL DEFAULT 0);");
		Execute("CREATE TABLE IF NOT EXISTS Export.LibraryLang(LibraryID INTEGER NOT NULL REFERENCES Library(LibraryID) ON DELETE CASCADE ON UPDATE CASCADE, Lang INTEGER NOT NULL, PRIMARY KEY (LibraryID, Lang));");
		Execute("CREATE TABLE IF NOT EXISTS Export.Snippets(SnippetID INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL, LibraryID INTEGER NOT NULL REFERENCES Library(LibraryID) ON DELETE CASCADE ON UPDATE CASCADE, Name TEXT NOT NULL, BeforeSelection TEXT NOT NULL, AfterSelection TEXT, ReplaceSelection BOOL NOT NULL DEFAULT 0, NewDocument BOOL NOT NULL DEFAULT 0, NewDocumentLang INTEGER, Sort INTEGER);");
		Execute("CREATE INDEX IF NOT EXISTS Export.SnipName ON Snippets(LibraryID, Name, Sort);");
		Execute("CREATE INDEX IF NOT EXISTS Export.SnipSort ON Snippets(LibraryID, Sort, Name);");
		Execute("CREATE TABLE IF NOT EXISTS Export.LangLastUsed(Lang INTEGER PRIMARY KEY NOT NULL, LibraryID INTEGER NOT NULL REFERENCES Library(LibraryID) ON DELETE CASCADE ON UPDATE CASCADE);");
		CommitTransaction();
		// We are at schema version 3
		SetUserVersion(3, "Export");
	}

	void SnippetsDB::UpgradeDatabase_1_2()
	{
		BeginTransaction();
		Execute("CREATE TABLE LibraryLang(LibraryID INTEGER NOT NULL REFERENCES Library(LibraryID) ON DELETE CASCADE ON UPDATE CASCADE,Lang INTEGER NOT NULL,LastUsed BOOL NOT NULL DEFAULT 0,PRIMARY KEY (LibraryID, Lang));");
		Execute("INSERT INTO LibraryLang SELECT LibraryID, Lang, LastUsed FROM Library;");
		CommitTransaction();

		BeginTransaction();
		Execute("DROP INDEX LibLang;");
		Execute("CREATE TEMPORARY TABLE Library_backup(LibraryID INTEGER,Name TEXT,CreatedBy TEXT,Comments TEXT,SortBy INTEGER);");
		Execute("INSERT INTO Library_backup SELECT LibraryID,Name,CreatedBy,Comments,SortBy FROM Library;");
		Execute("DROP TABLE Library;");
		Execute("CREATE TABLE Library (LibraryID INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,Name TEXT NOT NULL,CreatedBy TEXT,Comments TEXT,SortBy INTEGER NOT NULL DEFAULT 0);");
		Execute("INSERT INTO Library SELECT LibraryID,Name,CreatedBy,Comments,SortBy FROM Library_backup;");
		Execute("DROP TABLE Library_backup;");
		CommitTransaction();

		Execute("DROP INDEX SnipName;");
		Execute("DROP INDEX SnipSort;");

		BeginTransaction();
		Execute("CREATE TEMPORARY TABLE Snippets_backup(LibraryID INTEGER,Name TEXT,BeforeSelection TEXT,AfterSelection TEXT,ReplaceSelection BOOL,NewDocument BOOL,NewDocumentLang INTEGER,Sort INTEGER);");
		Execute("INSERT INTO Snippets_backup SELECT LibraryID,Name,BeforeSelection,AfterSelection,ReplaceSelection,NewDocument,NewDocumentLang,Sort FROM Snippets;");
		Execute("DROP TABLE Snippets;");
		Execute("CREATE TABLE Snippets(SnippetID INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,LibraryID INTEGER NOT NULL REFERENCES Library(LibraryID) ON DELETE CASCADE ON UPDATE CASCADE,Name TEXT NOT NULL,BeforeSelection TEXT NOT NULL,AfterSelection TEXT,ReplaceSelection BOOL NOT NULL DEFAULT 0,NewDocument BOOL NOT NULL DEFAULT 0,NewDocumentLang INTEGER,Sort INTEGER);");
		Execute("INSERT INTO Snippets(LibraryID,Name,BeforeSelection,AfterSelection,ReplaceSelection,NewDocument,NewDocumentLang,Sort) SELECT LibraryID,Name,BeforeSelection,AfterSelection,ReplaceSelection,NewDocument,NewDocumentLang,Sort FROM Snippets_backup;");
		Execute("DROP TABLE Snippets_backup;");
		CommitTransaction();

		Execute("CREATE INDEX SnipName ON Snippets(LibraryID, Name, Sort);");
		Execute("CREATE INDEX SnipSort ON Snippets(LibraryID, Sort, Name);");
		SetUserVersion(2);
	}

	void SnippetsDB::UpgradeDatabase_2_3()
	{
		BeginTransaction();
		Execute("CREATE TABLE LangLastUsed(Lang INTEGER PRIMARY KEY NOT NULL,LibraryID INTEGER NOT NULL REFERENCES Library(LibraryID) ON DELETE CASCADE ON UPDATE CASCADE);");
		Execute("INSERT INTO LangLastUsed SELECT Lang,LibraryID FROM LibraryLang WHERE LastUsed = 1;");
		CommitTransaction();

		BeginTransaction();
		Execute("CREATE TEMPORARY TABLE LibraryLang_backup(LibraryID INTEGER,Lang INTEGER);");
		Execute("INSERT INTO LibraryLang_backup SELECT LibraryID, Lang FROM LibraryLang;");
		Execute("DROP TABLE LibraryLang;");
		Execute("CREATE TABLE LibraryLang(LibraryID INTEGER NOT NULL REFERENCES Library(LibraryID) ON DELETE CASCADE ON UPDATE CASCADE,Lang INTEGER NOT NULL,PRIMARY KEY (LibraryID, Lang));");
		Execute("INSERT INTO LibraryLang SELECT LibraryID, Lang FROM LibraryLang_backup;");
		Execute("DROP TABLE LibraryLang_backup;");
		CommitTransaction();
		SetUserVersion(3);
	}

	QString languageText(int msg, int lang)
	{
		char buffer[512] {};
		if (host().npp(msg, static_cast<WPARAM>(lang), 0) < static_cast<LRESULT>(sizeof(buffer)))
			host().npp(msg, static_cast<WPARAM>(lang), reinterpret_cast<LPARAM>(buffer));
		return QString::fromUtf8(buffer);
	}

	// ---- dialogs ----

	QDialogButtonBox* okCancel(QDialog* dialog, const QString& okText = QStringLiteral("OK"))
	{
		auto* buttons = new QDialogButtonBox;
		QPushButton* ok = buttons->addButton(okText, QDialogButtonBox::AcceptRole);
		ok->setObjectName(QStringLiteral("okButton"));
		ok->setDefault(true);
		QPushButton* cancel = buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
		cancel->setObjectName(QStringLiteral("cancelButton"));
		QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
		return buttons;
	}

	// multi-line edits show the text with \n; the database keeps upstream's \r\n
	QString toEdit(const QString& s) { return ConvertLineEnding(s, SC_EOL_LF); }
	QString fromEdit(const QString& s) { return ConvertLineEnding(s, SC_EOL_CRLF); }

	bool ShowEditSnippetDlg(Snippet& snip)
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("SnippetsEditSnippet"));
		dlg.setWindowTitle(QStringLiteral("Edit Snippet"));
		auto* grid = new QGridLayout(&dlg);
		auto* name = new QLineEdit(snip.Name);
		name->setObjectName(QStringLiteral("snippetName"));
		auto* replaceSel = new QCheckBox(QStringLiteral("Replace &selection"));
		replaceSel->setObjectName(QStringLiteral("replaceSelection"));
		replaceSel->setChecked(snip.ReplaceSelection);
		auto* beforeTxt = new QLabel;
		auto* before = new QPlainTextEdit(toEdit(snip.BeforeSelection));
		before->setObjectName(QStringLiteral("beforeSelection"));
		before->setLineWrapMode(QPlainTextEdit::NoWrap);
		beforeTxt->setBuddy(before);
		auto* afterTxt = new QLabel;
		auto* after = new QPlainTextEdit(toEdit(snip.AfterSelection));
		after->setObjectName(QStringLiteral("afterSelection"));
		after->setLineWrapMode(QPlainTextEdit::NoWrap);
		after->setMaximumHeight(110);
		afterTxt->setBuddy(after);
		auto* newDoc = new QCheckBox(QStringLiteral("Start &new document"));
		newDoc->setObjectName(QStringLiteral("newDocument"));
		newDoc->setChecked(snip.NewDocument);
		auto* langLabel = new QLabel(QStringLiteral("&Language for doc:"));
		auto* lang = new QComboBox;
		lang->setObjectName(QStringLiteral("newDocumentLang"));
		langLabel->setBuddy(lang);
		for (int langid = L_TEXT; langid <= L_EXTERNAL; langid++)
		{
			lang->addItem(langid != L_EXTERNAL ? languageText(NPPM_GETLANGUAGENAME_UTF8, langid) : QStringLiteral("Use default"), langid);
			if (langid == snip.NewDocumentLang)
				lang->setCurrentIndex(lang->count() - 1);
		}
		auto* nameLabel = new QLabel(QStringLiteral("Snippet &name:"));
		nameLabel->setBuddy(name);
		grid->addWidget(nameLabel, 0, 0);
		grid->addWidget(name, 0, 1, 1, 2);
		grid->addWidget(replaceSel, 0, 3);
		grid->addWidget(beforeTxt, 1, 0, Qt::AlignTop);
		grid->addWidget(before, 1, 1, 1, 3);
		grid->addWidget(afterTxt, 2, 0, Qt::AlignTop);
		grid->addWidget(after, 2, 1, 1, 3);
		grid->addWidget(newDoc, 3, 1);
		grid->addWidget(langLabel, 3, 2, Qt::AlignRight);
		grid->addWidget(lang, 3, 3);
		QDialogButtonBox* buttons = okCancel(&dlg);
		grid->addWidget(buttons, 4, 0, 1, 4, Qt::AlignCenter);
		dlg.resize(760, 520);

		auto onReplaceSelClick = [&] {
			if (replaceSel->isChecked())
			{
				beforeTxt->setText(QStringLiteral("&Replace with:"));
				afterTxt->setText(QStringLiteral("&After selection:"));
				after->setEnabled(false);
			}
			else
			{
				beforeTxt->setText(QStringLiteral("Befo&re cursor:"));
				afterTxt->setText(QStringLiteral("&After cursor:"));
				after->setEnabled(true);
			}
		};
		auto onNewDocumentClick = [&] { lang->setEnabled(newDoc->isChecked()); };
		QObject::connect(replaceSel, &QCheckBox::toggled, &dlg, onReplaceSelClick);
		QObject::connect(newDoc, &QCheckBox::toggled, &dlg, onNewDocumentClick);
		onReplaceSelClick();
		onNewDocumentClick();

		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			if (name->text().isEmpty())
			{
				MsgBox(QStringLiteral("Name needs to be entered!"));
				return;
			}
			if (before->toPlainText().isEmpty())
			{
				MsgBox(QStringLiteral("Before Selection needs to be entered!"));
				return;
			}
			snip.Name = name->text();
			snip.BeforeSelection = fromEdit(before->toPlainText());
			snip.AfterSelection = fromEdit(after->toPlainText());
			snip.ReplaceSelection = replaceSel->isChecked();
			snip.NewDocument = newDoc->isChecked();
			snip.NewDocumentLang = lang->currentData().toInt();
			try
			{
				WaitCursor wait;
				snip.SaveToDB();
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QStringLiteral("Failed to save the snippet to the database!\n\n") + QString::fromStdString(ex.what()));
			}
			dlg.accept();
		});
		return dlg.exec() == QDialog::Accepted;
	}

	bool ShowEditLibraryDlg(Library& lib)
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("SnippetsEditLibrary"));
		dlg.setWindowTitle(QStringLiteral("Edit library"));
		auto* form = new QFormLayout(&dlg);
		auto* name = new QLineEdit(lib.Name);
		name->setObjectName(QStringLiteral("libraryName"));
		auto* created = new QLineEdit(lib.CreatedBy);
		created->setObjectName(QStringLiteral("createdBy"));
		auto* comments = new QPlainTextEdit(toEdit(lib.Comments));
		comments->setObjectName(QStringLiteral("comments"));
		comments->setMaximumHeight(90);
		auto* sort = new QCheckBox(QStringLiteral("Sort &alphabetic"));
		sort->setObjectName(QStringLiteral("sortAlphabetic"));
		sort->setChecked(lib.SortAlphabetic);
		form->addRow(QStringLiteral("Library &name:"), name);
		form->addRow(QStringLiteral("&Created by:"), created);
		form->addRow(QStringLiteral("C&omments:"), comments);
		form->addRow(QString(), sort);
		QDialogButtonBox* buttons = okCancel(&dlg);
		form->addRow(buttons);
		dlg.resize(420, dlg.sizeHint().height());
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			if (name->text().isEmpty())
			{
				MsgBox(QStringLiteral("Name needs to be entered!"));
				return;
			}
			lib.Name = name->text();
			lib.CreatedBy = created->text();
			lib.Comments = fromEdit(comments->toPlainText());
			lib.SortAlphabetic = sort->isChecked();
			try
			{
				WaitCursor wait;
				lib.SaveToDB();
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QStringLiteral("Failed to save the library to the database!\n\n") + QString::fromStdString(ex.what()));
			}
			dlg.accept();
		});
		return dlg.exec() == QDialog::Accepted;
	}

	bool ShowEditLanguagesDlg(const Library& lib)
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("SnippetsEditLanguages"));
		dlg.setWindowTitle(QStringLiteral("Edit langauges"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* form = new QFormLayout;
		auto* nameLabel = new QLabel(lib.Name);
		nameLabel->setObjectName(QStringLiteral("libraryName"));
		form->addRow(QStringLiteral("Library &name:"), nameLabel);
		layout->addLayout(form);
		auto* list = new QTreeWidget;
		list->setObjectName(QStringLiteral("languageList"));
		list->setRootIsDecorated(false);
		list->setHeaderLabels({ QStringLiteral("Language"), QStringLiteral("Description") });
		list->header()->resizeSection(0, 160);
		auto addItem = [&](int id, const QString& name, const QString& descr) {
			auto* item = new QTreeWidgetItem(list, { name, descr });
			item->setData(0, Qt::UserRole, id);
			item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
			item->setCheckState(0, Qt::Unchecked);
		};
		WaitCursor wait;
		addItem(-2, QStringLiteral("All"), QStringLiteral("All languages"));
		addItem(-1, QStringLiteral("No Lib for lang"), QStringLiteral("No other library for this language"));
		for (int langid = L_TEXT; langid < L_EXTERNAL; langid++)
			addItem(langid, languageText(NPPM_GETLANGUAGENAME_UTF8, langid), languageText(NPPM_GETLANGUAGEDESC_UTF8, langid));
		try
		{
			g_db->Open();
			Statement stmt(g_db->db(), "SELECT Lang FROM LibraryLang WHERE LibraryID = @langid ORDER BY Lang");
			stmt.Bind("@langid", lib.LibraryID);
			while (stmt.GetNextRecord())
			{
				const int langid = stmt.GetIntColumn("Lang");
				for (int i = 0; i < list->topLevelItemCount(); i++)
					if (list->topLevelItem(i)->data(0, Qt::UserRole).toInt() == langid)
					{
						list->topLevelItem(i)->setCheckState(0, Qt::Checked);
						break;
					}
			}
			stmt.Finalize();
		}
		catch (const SqliteException& ex)
		{
			MsgBox(QString::fromStdString(ex.what()));
		}
		layout->addWidget(list);
		QDialogButtonBox* buttons = okCancel(&dlg);
		layout->addWidget(buttons);
		dlg.resize(460, 560);
		QApplication::restoreOverrideCursor();
		wait._shown = false;

		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			std::vector<int> checked;
			bool negative = false;
			for (int i = 0; i < list->topLevelItemCount(); i++)
				if (list->topLevelItem(i)->checkState(0) == Qt::Checked)
				{
					checked.push_back(list->topLevelItem(i)->data(0, Qt::UserRole).toInt());
					if (checked.back() < 0)
						negative = true;
				}
			if (checked.empty())
			{
				MsgBox(QStringLiteral("No language selected"));
				return;
			}
			if (negative && checked.size() > 1)
			{
				MsgBox(QStringLiteral("A general language has been choosen,\nbut there is more then one language selected."));
				return;
			}
			try
			{
				WaitCursor busy;
				g_db->Open();
				g_db->BeginTransaction();
				try
				{
					Statement stmt(g_db->db(), "DELETE FROM LibraryLang WHERE LibraryID = @libid");
					stmt.Bind("@libid", lib.LibraryID);
					stmt.SaveRecord();
					stmt.Finalize();
					stmt.Prepare("INSERT INTO LibraryLang(LibraryID, Lang) VALUES (@libid, @lang)");
					for (int lang : checked)
					{
						stmt.Bind("@libid", lib.LibraryID);
						stmt.Bind("@lang", lang);
						stmt.SaveRecord();
					}
					stmt.Finalize();
					g_db->CommitTransaction();
				}
				catch (const SqliteException&)
				{
					g_db->RollbackTransaction();
				}
			}
			catch (const SqliteException&)
			{
			}
			dlg.accept();
		});
		return dlg.exec() == QDialog::Accepted;
	}

	bool ImportLibraryDlg(const QString& databaseFile)
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("SnippetsImportLibrary"));
		dlg.setWindowTitle(QStringLiteral("Import library"));
		auto* form = new QFormLayout(&dlg);
		auto* combo = new QComboBox;
		combo->setObjectName(QStringLiteral("libraryName"));
		form->addRow(QStringLiteral("Library &name:"), combo);
		QDialogButtonBox* buttons = okCancel(&dlg, QStringLiteral("&Import"));
		form->addRow(buttons);
		try
		{
			WaitCursor wait;
			g_db->Open();
			g_db->Attach(databaseFile, "Import");
			{
				Statement stmt(g_db->db(), "SELECT * FROM Import.Library ORDER BY Name");
				while (stmt.GetNextRecord())
					combo->addItem(stmt.GetTextColumn("Name"), stmt.GetIntColumn("LibraryID"));
				stmt.Finalize();
			}
			g_db->Detach("Import");
		}
		catch (const SqliteException& ex)
		{
			MsgBox(QString::fromStdString(ex.what()));
			return false;
		}
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			if (combo->currentIndex() < 0)
			{
				MsgBox(QStringLiteral("No library selected"));
				return;
			}
			try
			{
				WaitCursor wait;
				g_db->Open();
				g_db->ImportLibrary(databaseFile, combo->currentData().toInt());
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
			dlg.accept();
		});
		return dlg.exec() == QDialog::Accepted;
	}

	void ShowOptionsDlg()
	{
		Options& o = options();
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("SnippetsOptions"));
		dlg.setWindowTitle(QStringLiteral("Options"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* toolbar = new QCheckBox(QStringLiteral("Show &Toolbox icon"));
		toolbar->setObjectName(QStringLiteral("toolbarIcon"));
		toolbar->setChecked(o.toolbarIcon);
		auto* indent = new QCheckBox(QStringLiteral("&Indent snippet"));
		indent->setObjectName(QStringLiteral("indentSnippet"));
		indent->setChecked(o.indentSnippet);
		layout->addWidget(toolbar);
		layout->addWidget(indent);
		layout->addSpacing(8);
		auto* dbLabel = new QLabel(QStringLiteral("Path to &database:"));
		layout->addWidget(dbLabel);
		auto* row = new QHBoxLayout;
		auto* dbFile = new QLineEdit(o.DBFile);
		dbFile->setObjectName(QStringLiteral("dbFile"));
		dbFile->setMinimumWidth(320);
		dbLabel->setBuddy(dbFile);
		auto* browse = new QPushButton(QStringLiteral("..."));
		browse->setObjectName(QStringLiteral("browseButton"));
		browse->setFixedWidth(32);
		row->addWidget(dbFile);
		row->addWidget(browse);
		layout->addLayout(row);
		QDialogButtonBox* buttons = okCancel(&dlg);
		layout->addWidget(buttons);
		QObject::connect(browse, &QPushButton::clicked, &dlg, [&] {
			const QString file = QFileDialog::getOpenFileName(&dlg, QString(), QString(),
				QStringLiteral("NppSnippets.sqlite (NppSnippets.sqlite);;All SQLite databases (*.sqlite)"));
			if (!file.isEmpty())
				dbFile->setText(file);
		});
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			if (toolbar->isChecked() != o.toolbarIcon)
				MsgBox(QStringLiteral("Note that changing the toolbar icon only takes effect after restarting NotePadLX"));
			o.toolbarIcon = toolbar->isChecked();
			o.indentSnippet = indent->isChecked();
			o.DBFile = dbFile->text();
			o.Write();
			dlg.accept();
		});
		dlg.exec();
	}

	void ShowAboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, ("Code Snippets plug-in.\nUsing SQLite: " + (g_db ? g_db->SqliteVersion() : QString()) + "\nLicence: GPL-2").toStdString(), mainWindow());
	}

	// ---- the panel (DlgConsole.cpp) ----

	class Console;
	QPointer<Console> s_console;
	bool s_bConsoleInitialized = false;
	int s_curLang = -1; // the LangType of the currently selected library

	void UpdateSnippetsList();

	class Console : public QWidget
	{
	public:
		Console()
		{
			setObjectName(QStringLiteral("SnippetsConsole"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			layout->setSpacing(4);
			combo = new QComboBox;
			combo->setObjectName(QStringLiteral("snippetsLibrary"));
			combo->setContextMenuPolicy(Qt::CustomContextMenu);
			filter = new QLineEdit;
			filter->setObjectName(QStringLiteral("snippetsFilter"));
			filter->installEventFilter(this);
			list = new QListWidget;
			list->setObjectName(QStringLiteral("snippetsList"));
			list->setContextMenuPolicy(Qt::CustomContextMenu);
			list->installEventFilter(this);
			layout->addWidget(combo);
			layout->addWidget(filter);
			layout->addWidget(list, 1);
			UpdateColors();

			connect(combo, &QComboBox::activated, this, [this] { OnSelChange_Combo(); });
			connect(filter, &QLineEdit::textEdited, this, [this] { OnChange_Filter(); });
			connect(list, &QListWidget::itemDoubleClicked, this, [this] { OnSnippetInsert(); });
			connect(combo, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) { ShowLibraryMenu(combo->mapToGlobal(pos)); });
			connect(list, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
				if (QListWidgetItem* item = list->itemAt(pos))
					list->setCurrentItem(item);
				ShowSnippetMenu(list->viewport()->mapToGlobal(pos));
			});
		}

		// the colours of the editor's default style
		void UpdateColors()
		{
			const auto bgr = [](LRESULT c) { return QColor(static_cast<int>(c & 0xFF), static_cast<int>((c >> 8) & 0xFF), static_cast<int>((c >> 16) & 0xFF)); };
			QPalette p = list->palette();
			p.setColor(QPalette::Text, bgr(SendMsg(SCI_STYLEGETFORE, STYLE_DEFAULT)));
			p.setColor(QPalette::Base, bgr(SendMsg(SCI_STYLEGETBACK, STYLE_DEFAULT)));
			list->setPalette(p);
		}

		bool eventFilter(QObject* watched, QEvent* event) override
		{
			if (event->type() != QEvent::KeyPress)
				return QWidget::eventFilter(watched, event);
			const int key = static_cast<QKeyEvent*>(event)->key();
			if (watched == list && (key == Qt::Key_Return || key == Qt::Key_Enter))
			{
				OnSnippetInsert();
				return true;
			}
			if (watched == filter)
			{
				if (key == Qt::Key_Up)
				{
					int item = list->currentRow();
					if (item < 0)
						item = 0;
					else if (item > 0)
						item--;
					list->setCurrentRow(item);
					return true;
				}
				if (key == Qt::Key_Down)
				{
					int item = list->currentRow();
					if (item < 0)
						item = 0;
					else if (item < list->count() - 1)
						item++;
					list->setCurrentRow(item);
					return true;
				}
				if (key == Qt::Key_Return || key == Qt::Key_Enter)
				{
					OnSnippetInsert();
					return true;
				}
			}
			return QWidget::eventFilter(watched, event);
		}

		Library* curLibrary()
		{
			const int i = combo->currentIndex();
			return i >= 0 && i < static_cast<int>(libraries.size()) ? &libraries[static_cast<size_t>(i)] : nullptr;
		}
		Snippet* curSnippet()
		{
			const int i = list->currentRow();
			return i >= 0 && i < static_cast<int>(snippets.size()) ? &snippets[static_cast<size_t>(i)] : nullptr;
		}

		bool AddLibsToCombo(int lang)
		{
			int lastUsed = -1;
			Statement stmt(g_db->db(), "SELECT LibraryID FROM LangLastUsed WHERE Lang = @langid");
			stmt.Bind("@langid", lang);
			if (stmt.GetNextRecord())
				lastUsed = stmt.GetIntColumn("LibraryID");
			stmt.Finalize();

			Statement libs(g_db->db(), "SELECT Library.*, LibraryLang.Lang FROM Library INNER JOIN LibraryLang ON Library.LibraryID = LibraryLang.LibraryID WHERE (LibraryLang.Lang = @langid OR LibraryLang.Lang = -2) ORDER BY Library.Name");
			libs.Bind("@langid", lang);
			bool first = true, firstLanguage = false, selectedUsersChoice = false;
			int select = -1;
			while (libs.GetNextRecord())
			{
				Library lib;
				lib.Set(libs);
				libraries.push_back(lib);
				combo->addItem(lib.Name);
				bool selectThisLib = first;
				if (!selectedUsersChoice)
				{
					if (lib.LibraryID == lastUsed)
					{
						selectedUsersChoice = true;
						selectThisLib = true;
					}
					else if (!firstLanguage && libs.Column("Lang").toInt() >= 0)
					{
						firstLanguage = true;
						selectThisLib = true;
					}
				}
				if (selectThisLib)
					select = combo->count() - 1;
				first = false;
			}
			libs.Finalize();
			if (select >= 0)
				combo->setCurrentIndex(select);
			return !first;
		}

		void AddComboItems()
		{
			if (AddLibsToCombo(g_currentLang))
				s_curLang = g_currentLang;
			else
			{
				AddLibsToCombo(-1);
				s_curLang = -1;
			}
		}

		void AddListItems()
		{
			const Library* lib = curLibrary();
			if (!lib)
				return;
			std::string sql = "SELECT * FROM Snippets WHERE LibraryID = @libid AND Name LIKE @filter ORDER BY ";
			sql += lib->SortAlphabetic ? "Name,Sort" : "Sort,Name";
			Statement stmt(g_db->db(), sql.c_str());
			stmt.Bind("@libid", lib->LibraryID);
			stmt.Bind("@filter", QStringLiteral("%") + filter->text() + QStringLiteral("%"));
			while (stmt.GetNextRecord())
			{
				Snippet snip;
				snip.Set(stmt);
				snippets.push_back(snip);
				list->addItem(snip.Name);
			}
			stmt.Finalize();
		}

		void ClearComboItems()
		{
			combo->clear();
			libraries.clear();
			filter->clear();
		}
		void ClearListItems()
		{
			list->clear();
			snippets.clear();
		}

		void OnSelChange_Combo()
		{
			const Library* lib = curLibrary();
			if (!lib || lib->LibraryID == shownLibrary)
				return;
			filter->clear();
			try
			{
				g_db->Open();
				Statement del(g_db->db(), "DELETE FROM LangLastUsed WHERE Lang = @lang");
				del.Bind("@lang", s_curLang);
				del.SaveRecord();
				del.Finalize();
				Statement ins(g_db->db(), "INSERT INTO LangLastUsed(Lang,LibraryID) VALUES(@lang,@libid)");
				ins.Bind("@lang", s_curLang);
				ins.Bind("@libid", lib->LibraryID);
				ins.SaveRecord();
				ins.Finalize();
				ClearListItems();
				AddListItems();
				shownLibrary = lib->LibraryID;
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
		}

		void OnChange_Filter()
		{
			WaitCursor wait;
			ClearListItems();
			try
			{
				g_db->Open();
				AddListItems();
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
		}

		void Update()
		{
			WaitCursor wait;
			ClearComboItems();
			ClearListItems();
			shownLibrary = 0;
			try
			{
				g_db->Open();
				AddComboItems();
				AddListItems();
				if (const Library* lib = curLibrary())
					shownLibrary = lib->LibraryID;
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
		}

		// ---- context menus ----

		void ShowSnippetMenu(const QPoint& pos)
		{
			Library* lib = curLibrary();
			if (!lib)
				return;
			QMenu menu(this);
			menu.setObjectName(QStringLiteral("snippetsSnippetMenu"));
			QAction* insert = menu.addAction(QStringLiteral("&Insert"));
			menu.addSeparator();
			QAction* add = menu.addAction(QStringLiteral("&Add..."));
			QAction* edit = menu.addAction(QStringLiteral("&Edit..."));
			QAction* del = menu.addAction(QStringLiteral("&Delete..."));
			QAction* dup = menu.addAction(QStringLiteral("Dup&licate..."));
			menu.addSeparator();
			QAction* addSel = menu.addAction(QStringLiteral("Add from &selection..."));
			QAction* addClip = menu.addAction(QStringLiteral("Add from &clipboard..."));
			menu.addSeparator();
			QAction* up = menu.addAction(QStringLiteral("Move &up..."));
			QAction* down = menu.addAction(QStringLiteral("Move d&own..."));
			up->setEnabled(!lib->SortAlphabetic);
			down->setEnabled(!lib->SortAlphabetic);
			addClip->setEnabled(!QApplication::clipboard()->text().isNull());
			addSel->setEnabled(SendMsg(SCI_GETSELECTIONEND) != SendMsg(SCI_GETSELECTIONSTART));
			QAction* chosen = menu.exec(pos);
			if (!chosen)
				return;
			if (chosen == insert)
				OnSnippetInsert();
			else if (chosen == add)
				OnSnippetAdd();
			else if (chosen == edit)
				OnSnippetEdit();
			else if (chosen == del)
				OnSnippetDelete();
			else if (chosen == dup)
				OnSnippetDuplicate();
			else if (chosen == addSel)
				OnSnippetAddSelection();
			else if (chosen == addClip)
				OnSnippetAddClipboard();
			else if (chosen == up)
				OnSnippetMove(-1);
			else if (chosen == down)
				OnSnippetMove(1);
		}

		void ShowLibraryMenu(const QPoint& pos)
		{
			QMenu menu(this);
			menu.setObjectName(QStringLiteral("snippetsLibraryMenu"));
			QAction* add = menu.addAction(QStringLiteral("&New library..."));
			QAction* edit = menu.addAction(QStringLiteral("&Edit library..."));
			QAction* del = menu.addAction(QStringLiteral("&Delete library..."));
			menu.addSeparator();
			QAction* langs = menu.addAction(QStringLiteral("&Languages..."));
			menu.addSeparator();
			QAction* import = menu.addAction(QStringLiteral("&Import library..."));
			QAction* exportLib = menu.addAction(QStringLiteral("&Export library..."));
			const bool hasLib = curLibrary() != nullptr;
			edit->setEnabled(hasLib);
			del->setEnabled(hasLib);
			langs->setEnabled(hasLib);
			exportLib->setEnabled(hasLib);
			QAction* chosen = menu.exec(pos);
			if (!chosen)
				return;
			if (chosen == add)
				OnLibraryNew();
			else if (chosen == edit)
				OnLibraryEdit();
			else if (chosen == del)
				OnLibraryDelete();
			else if (chosen == langs)
				OnLibraryLanguages();
			else if (chosen == import)
				OnLibraryImport();
			else if (chosen == exportLib)
				OnLibraryExport();
		}

		// ---- snippets ----

		static void SetFocusOnEditor()
		{
			if (auto* w = static_cast<QWidget*>(host().currentView()))
				w->setFocus();
		}

		static void StartNewDocument(int lang)
		{
			if (SendMsg(SCI_GETLENGTH) > 0)
				host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
			if (lang != L_EXTERNAL)
				host().npp(NPPM_SETCURRENTLANGTYPE, 0, lang);
			SetFocusOnEditor();
		}

		static void IndentSnippet(Sci_Position firstLine, Sci_Position lastLine)
		{
			if (firstLine == lastLine || !options().indentSnippet)
				return;
			const int tabWidth = static_cast<int>(SendMsg(SCI_GETTABWIDTH));
			for (Sci_Position line = firstLine; line <= lastLine; line++)
			{
				const Sci_Position foldParent = SendMsg(SCI_GETFOLDPARENT, static_cast<WPARAM>(line));
				if (foldParent < 0)
					continue;
				const int parentIndent = static_cast<int>(SendMsg(SCI_GETLINEINDENTATION, static_cast<WPARAM>(foldParent)));
				const Sci_Position lastChild = SendMsg(SCI_GETLASTCHILD, static_cast<WPARAM>(foldParent), static_cast<LPARAM>(-1));
				if (foldParent == 0)
					SendMsg(SCI_SETLINEINDENTATION, static_cast<WPARAM>(line), 0);
				else if (line == lastChild)
					SendMsg(SCI_SETLINEINDENTATION, static_cast<WPARAM>(line), parentIndent);
				else
					SendMsg(SCI_SETLINEINDENTATION, static_cast<WPARAM>(line), parentIndent + tabWidth);
			}
		}

		void OnSnippetInsert()
		{
			const Snippet* current = curSnippet();
			if (!current)
				return;
			const Snippet snip = *current;
			if (snip.NewDocument)
				StartNewDocument(snip.NewDocumentLang);
			SendMsg(SCI_BEGINUNDOACTION);
			const std::string selected = host().selectedText();
			SendMsg(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(ConvertLineEnding(snip.BeforeSelection).toUtf8().constData()));
			const Sci_Position beforeSel = SendMsg(SCI_GETCURRENTPOS);
			const Sci_Position beforeSelLine = SendMsg(SCI_LINEFROMPOSITION, static_cast<WPARAM>(beforeSel));
			if (!selected.empty() && !snip.ReplaceSelection)
				SendMsg(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(selected.c_str()));
			const Sci_Position afterSel = SendMsg(SCI_GETCURRENTPOS);
			if (!snip.AfterSelection.isEmpty())
				SendMsg(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(ConvertLineEnding(snip.AfterSelection).toUtf8().constData()));
			const Sci_Position position = SendMsg(SCI_GETCURRENTPOS);
			const Sci_Position afterInsertLine = SendMsg(SCI_LINEFROMPOSITION, static_cast<WPARAM>(position));
			SendMsg(SCI_SETANCHOR, static_cast<WPARAM>(beforeSel));
			SendMsg(SCI_SETCURRENTPOS, static_cast<WPARAM>(afterSel));
			IndentSnippet(beforeSelLine, afterInsertLine);
			SendMsg(SCI_ENDUNDOACTION);
			SetFocusOnEditor();
		}

		int GetMaxSort() const
		{
			int maxSort = 0;
			for (const Snippet& s : snippets)
				maxSort = std::max(maxSort, s.Sort);
			return maxSort;
		}

		void AddNew(const QString& before)
		{
			const Library* lib = curLibrary();
			if (!lib)
				return;
			Snippet snip;
			snip.LibraryID = lib->LibraryID;
			snip.Sort = GetMaxSort() + 1;
			if (!before.isNull())
			{
				snip.BeforeSelection = before;
				snip.GuessName();
			}
			if (ShowEditSnippetDlg(snip))
				UpdateSnippetsList();
		}

		void OnSnippetAdd() { AddNew(QString()); }

		void OnSnippetEdit()
		{
			Snippet* snip = curSnippet();
			if (!snip)
				return;
			const int row = list->currentRow();
			if (ShowEditSnippetDlg(*snip))
			{
				list->item(row)->setText(snip->Name);
				list->setCurrentRow(row);
			}
		}

		void OnSnippetDelete()
		{
			Snippet* snip = curSnippet();
			if (!snip)
				return;
			if (!MsgBoxYesNo(QStringLiteral("Are you sure you want to delete the snippet:\n") + snip->Name))
				return;
			try
			{
				snip->DeleteFromDB();
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
				return;
			}
			const int row = list->currentRow();
			snippets.erase(snippets.begin() + row);
			delete list->takeItem(row);
		}

		void OnSnippetDuplicate()
		{
			Snippet* snip = curSnippet();
			if (!snip)
				return;
			if (!MsgBoxYesNo(QStringLiteral("Are you sure you want to duplicate the snippet:\n") + snip->Name))
				return;
			Snippet copy = *snip;
			copy.SnippetID = 0;
			copy.Name = snip->Name + QStringLiteral(" - Dup");
			try
			{
				copy.SaveToDB();
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
			UpdateSnippetsList();
		}

		void OnSnippetAddClipboard()
		{
			const QString text = QApplication::clipboard()->text();
			if (text.isNull())
				return;
			AddNew(ConvertLineEnding(text, SC_EOL_CRLF));
		}

		void OnSnippetAddSelection()
		{
			if (SendMsg(SCI_GETSELECTIONEND) == SendMsg(SCI_GETSELECTIONSTART))
			{
				MsgBox(QStringLiteral("No selection found"));
				return;
			}
			AddNew(ConvertLineEnding(QString::fromStdString(host().selectedText()), SC_EOL_CRLF));
		}

		void UpdateSortInDB()
		{
			try
			{
				g_db->Open();
				g_db->BeginTransaction();
				Statement stmt(g_db->db(), "UPDATE Snippets SET Sort = @sort WHERE SnippetID = @id");
				for (size_t item = 0; item < snippets.size(); item++)
				{
					snippets[item].Sort = static_cast<int>(item) + 1;
					stmt.Bind("@id", snippets[item].SnippetID);
					stmt.Bind("@sort", snippets[item].Sort);
					try
					{
						stmt.SaveRecord();
					}
					catch (const SqliteException&)
					{
						g_db->RollbackTransaction();
						return;
					}
				}
				stmt.Finalize();
				g_db->CommitTransaction();
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
		}

		void OnSnippetMove(int delta)
		{
			const Library* lib = curLibrary();
			if (!lib || lib->SortAlphabetic)
				return;
			const int item = list->currentRow();
			const int to = item + delta;
			if (item < 0 || to < 0 || to >= list->count())
				return;
			WaitCursor wait;
			std::swap(snippets[static_cast<size_t>(item)], snippets[static_cast<size_t>(to)]);
			QListWidgetItem* moved = list->takeItem(item);
			list->insertItem(to, moved);
			list->setCurrentRow(to);
			UpdateSortInDB();
		}

		// ---- libraries ----

		void OnLibraryNew()
		{
			Library lib;
			if (!ShowEditLibraryDlg(lib))
				return;
			try
			{
				lib.AddLanguageToDB(s_curLang);
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
			libraries.push_back(lib);
			combo->addItem(lib.Name);
		}

		void OnLibraryEdit()
		{
			Library* lib = curLibrary();
			if (lib && ShowEditLibraryDlg(*lib))
				UpdateSnippetsList();
		}

		void OnLibraryDelete()
		{
			Library* lib = curLibrary();
			if (!lib)
				return;
			if (!MsgBoxYesNo(QStringLiteral("Are you sure you want to delete the library:\n") + lib->Name))
				return;
			try
			{
				lib->DeleteFromDB();
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
			UpdateSnippetsList();
		}

		void OnLibraryLanguages()
		{
			Library* lib = curLibrary();
			if (lib && ShowEditLanguagesDlg(*lib))
				UpdateSnippetsList();
		}

		void OnLibraryImport()
		{
			const QString file = QFileDialog::getOpenFileName(mainWindow(), QString(), QString(), QStringLiteral("SQLite databases (*.sqlite);;All Files (*)"));
			if (!file.isEmpty() && ImportLibraryDlg(file))
				UpdateSnippetsList();
		}

		void OnLibraryExport()
		{
			Library* lib = curLibrary();
			if (!lib)
				return;
			QFileDialog dialog(mainWindow());
			dialog.setAcceptMode(QFileDialog::AcceptSave);
			dialog.setNameFilters({ QStringLiteral("SQLite databases (*.sqlite)"), QStringLiteral("All Files (*)") });
			dialog.setDefaultSuffix(QStringLiteral("sqlite"));
			dialog.setOption(QFileDialog::DontConfirmOverwrite); // an existing database gets the library added
			if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
				return;
			try
			{
				WaitCursor wait;
				lib->ExportTo(dialog.selectedFiles().first());
			}
			catch (const SqliteException& ex)
			{
				MsgBox(QString::fromStdString(ex.what()));
			}
		}

		QComboBox* combo {};
		QLineEdit* filter {};
		QListWidget* list {};
		std::vector<Library> libraries;
		std::vector<Snippet> snippets;
		int shownLibrary = 0;
	};

	void UpdateSnippetsList()
	{
		if (s_console && s_console->isVisible())
			s_console->Update();
	}

	// the database: DBFile, the plugins config folder, or the template copied there
	bool GetDatabaseFile()
	{
		const QString dbFile = options().DBFile;
		if (!dbFile.isEmpty() && QFileInfo::exists(dbFile))
		{
			g_db->SetFilename(dbFile);
			return true;
		}
		const QString configDb = QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/NppSnippets.sqlite");
		if (QFileInfo::exists(configDb))
		{
			g_db->SetFilename(configDb);
			return true;
		}
		const QString templateDb = pluginDir() + QStringLiteral("/Template.sqlite");
		if (QFileInfo::exists(templateDb))
		{
			QDir().mkpath(QFileInfo(configDb).absolutePath());
			if (QFile::copy(templateDb, configDb))
			{
				QFile(configDb).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
				g_db->SetFilename(configDb);
				return true;
			}
		}
		return false;
	}

	void SnippetsConsole()
	{
		if (!g_db)
			g_db = new SnippetsDB;
		Options& o = options();
		if (s_console && s_console->isVisible())
		{
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(s_console.data()));
			host().setMenuCheck(g_funcItem[0], false);
			o.showConsoleDlg = false;
			return;
		}
		if (!GetDatabaseFile())
		{
			MsgBox(QStringLiteral("Unable to find the database, check your installation!"));
			return;
		}
		if (!s_bConsoleInitialized)
		{
			s_console = new Console;
			static const std::string icon = (pluginDir() + QStringLiteral("/snippets.png")).toStdString();
			static DockedWidgetData tbd;
			tbd.hClient = s_console.data();
			tbd.pszName = "Snippets";
			tbd.dlgID = 0;
			tbd.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
			tbd.pszIconTab = icon.c_str();
			tbd.pszModuleName = "Snippets.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&tbd));
			s_bConsoleInitialized = true;
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(s_console.data()));
		host().setMenuCheck(g_funcItem[0], true);
		o.showConsoleDlg = true;
		UpdateSnippetsList();
		Console::SetFocusOnEditor();
	}

	void FocusSnippetsList()
	{
		if (s_console)
			s_console->list->setFocus();
	}
	void FocusLibraryCombo()
	{
		if (s_console)
			s_console->combo->setFocus();
	}
	void FocusFilterSnippets()
	{
		if (s_console)
		{
			s_console->filter->setFocus();
			s_console->filter->selectAll();
		}
	}
	void OpenOnlineManual() { nplx::openUrl("https://nppsnippets.readthedocs.io"); }

	struct Init
	{
		Init()
		{
			int index = 0;
			auto add = [&](const char* name, PFUNCPLUGINCMD fn) {
				nplx::setItemName(g_funcItem[index], name);
				g_funcItem[index]._pFunc = fn;
				index++;
			};
			add("Snippets", SnippetsConsole);
			add("", nullptr);
			add("Focus List of Libraries", FocusLibraryCombo);
			add("Focus Filter Snippets", FocusFilterSnippets);
			add("Focus List of Snippets", FocusSnippetsList);
			add("", nullptr);
			add("Options...", ShowOptionsDlg);
			add("", nullptr);
			add("Open Online Manual", OpenOnlineManual);
			add("", nullptr);
			add("About...", ShowAboutDlg);
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_TBMODIFICATION:
				if (options().toolbarIcon)
				{
					static std::string icon;
					icon = (pluginDir() + QStringLiteral("/snippets.png")).toStdString();
					toolbarIconsWithDarkMode tbi { nullptr, icon.c_str(), icon.c_str() };
					host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcItem[0]._cmdID), reinterpret_cast<LPARAM>(&tbi));
				}
				break;
			case NPPN_READY:
				if (!g_db)
					g_db = new SnippetsDB;
				if (options().showConsoleDlg && !(s_console && s_console->isVisible()))
					SnippetsConsole();
				break;
			case NPPN_LANGCHANGED:
			case NPPN_BUFFERACTIVATED:
			{
				LangType current = L_TEXT;
				host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&current));
				if (g_currentLang != current)
				{
					g_currentLang = current;
					UpdateSnippetsList();
				}
				break;
			}
			case NPPN_WORDSTYLESUPDATED:
				if (s_console)
					s_console->UpdateColors();
				break;
			case NPPN_SHUTDOWN:
				if (s_console)
					options().showConsoleDlg = s_console->isVisible();
				options().Write();
				delete g_db;
				g_db = nullptr;
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Snippets", g_funcItem, nbFunc, notify, message)
