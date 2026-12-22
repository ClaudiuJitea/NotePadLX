// NppTags 0.9.1 - Universal Ctags plug-in, ported to NotePadLX (Linux).
// Copyright (c) Frank Fesevur, GNU GPL v2 (see LICENSE.md). https://www.fesevur.com/npptags
//
// A rewrite of upstream's Win32 code (NppTags.cpp, DlgTree.cpp, DlgSelectTag.cpp, DlgOptions.cpp, TagsDatabase.cpp,
// Tag.cpp, TreeBuilder*.cpp, Options.cpp) on the kit and Qt: the same menu (Jump to Tag Alt+Q, Jump Back Ctrl+Alt+Q,
// Generate tags database, Show Tags Tree, Focus on Tags Tree Alt+Shift+Q, Options, Open Online Manual, About) and
// toolbar buttons, the same docked tree with its language tree builders (generic, C/C++, C#, Java, reStructuredText,
// SQL) and context menu, the same dialogs and messages, the same tags.sqlite database (schema version 1) next to the
// sources, found up to Depth folders up, and the same NppTags.ini [Options]/[Debug] keys. ctags is run with upstream's
// arguments and its tags file is read with upstream's readtags.c (upstream/).
//
// NPLX: SQLite through Qt SQL (QSQLITE) instead of the bundled sqlite3.c.
// NPLX: ctags is CtagsPath when set, else a ctags next to the plugin, else ctags (Universal Ctags) from the PATH
//       (upstream: ctags.exe in the plugin's folder).
// NPLX: upstream's "*" argument (expanded by ctags.exe on Windows) is expanded here to the folder's entries that do
//       not start with a dot, as a shell does.
// NPLX: a ctags that fails to start or the "Something went wrong generating tags file!" error is shown in a message
//       (upstream throws it out of the menu command).
// NPLX: the toolbar icons are upstream's 16x16 bitmaps with their background made transparent, the same for the
//       dark mode; the tree's tab icon is the Show Tags Tree one.
// NPLX: Jump to Tag finds a tag's pattern with a target search (upstream: SCI_FINDTEXT), the same match.

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include "upstream/readtags.h"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <functional>

#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

namespace
{
	using nplx::host;

	const QString PLUGIN_NAME = QStringLiteral("NppTags");
	const char* VERSION = "0.9.1";
	constexpr int nbFunc = 11;
	FuncItem g_funcItem[nbFunc];
	int s_iJumpToTagIndex = 0, s_iJumpBackIndex = 1, s_iRefreshTagsIndex = 2, g_iShowTagsIndex = 4;
	ShortcutKey s_keyJumpToTag { false, true, false, 'Q' };
	ShortcutKey s_keyJumpBack { true, true, false, 'Q' };
	ShortcutKey s_keyFocusTree { false, true, true, 'Q' };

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
		box.setObjectName(QStringLiteral("NppTagsMessage"));
		box.exec();
	}

	struct WaitCursor
	{
		WaitCursor() { QApplication::setOverrideCursor(Qt::WaitCursor); }
		~WaitCursor() { QApplication::restoreOverrideCursor(); }
	};

	LRESULT SendMsg(UINT msg, WPARAM w = 0, LPARAM l = 0) { return host().sci(msg, w, l); }

	QString nppString(UINT msg)
	{
		std::vector<char> buffer(4096);
		host().npp(msg, buffer.size(), reinterpret_cast<LPARAM>(buffer.data()));
		return QString::fromUtf8(buffer.data());
	}

	// ---- options (NppTags.ini) ----

	struct Options
	{
		bool showTreeDlg = true;
		int maxDepth = 3;
		int jumpBackStack = 4;
		QString ctagsPath;
		QString prevVersion;
		bool deleteTagsFile = true;
		bool overwriteExistingTagsFile = true;
		bool ctagsVerbose = false;
		bool loaded = false;

		nplx::Settings& ini()
		{
			static nplx::Settings s("NppTags.ini");
			return s;
		}
		void Read()
		{
			if (loaded)
				return;
			loaded = true;
			nplx::Settings& s = ini();
			s.load();
			showTreeDlg = s.getBool("Options", "Show", true);
			maxDepth = s.getInt("Options", "Depth", 3);
			jumpBackStack = s.getInt("Options", "JumpBackStack", 4);
			prevVersion = QString::fromStdString(s.get("Options", "Version", ""));
			ctagsPath = QString::fromStdString(s.get("Options", "CtagsPath", ""));
			overwriteExistingTagsFile = s.getBool("Debug", "OverwriteTags", true);
			deleteTagsFile = overwriteExistingTagsFile ? s.getBool("Debug", "DelTags", true) : false;
			ctagsVerbose = s.getBool("Debug", "CtagsVerbose", false);
		}
		void Write()
		{
			if (!loaded)
				return;
			nplx::Settings& s = ini();
			s.load();
			s.setBool("Options", "Show", showTreeDlg);
			s.setInt("Options", "Depth", maxDepth);
			s.setInt("Options", "JumpBackStack", jumpBackStack);
			s.set("Options", "CtagsPath", ctagsPath.toStdString());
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

	// ---- SQLite (SqliteDB.cpp) ----

	struct SqliteException : std::runtime_error
	{
		using std::runtime_error::runtime_error;
	};

	// upstream binds an empty text as NULL
	QVariant text(const std::string& s) { return s.empty() ? QVariant() : QVariant(QString::fromStdString(s)); }

	class Statement
	{
	public:
		explicit Statement(QSqlDatabase db, const char* sql = nullptr) : _query(db)
		{
			if (sql)
				Prepare(sql);
		}
		void Prepare(const char* sql)
		{
			_query.setForwardOnly(true);
			if (!_query.prepare(QString::fromUtf8(sql).replace(QLatin1Char('@'), QLatin1Char(':'))))
				throw SqliteException(_query.lastError().text().toStdString());
			_executed = false;
		}
		void Bind(const char* param, const QVariant& val) { _query.bindValue(QString::fromLatin1(param).replace(QLatin1Char('@'), QLatin1Char(':')), val); }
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
		std::string GetTextColumn(const char* name) const { return _query.value(QString::fromLatin1(name)).toString().toStdString(); }
		QString GetQTextColumn(int col) const { return _query.value(col).toString(); }
		int GetIntColumn(const char* name) const { return _query.value(QString::fromLatin1(name)).toInt(); }
		int GetIntColumn(int col) const { return _query.value(col).toInt(); }
		void Finalize()
		{
			_query.finish();
			_executed = false;
		}

	private:
		QSqlQuery _query;
		bool _executed = false;
	};

	// ---- Tag (Tag.cpp) ----

	enum MemberOf
	{
		NOT_MEMBER_OF = 0,
		MEMBER_OF_CLASS = 1,
		MEMBER_OF_STRUCT,
		MEMBER_OF_UNION,
		MEMBER_OF_ENUM,
		MEMBER_OF_INTERFACE,
		MEMBER_OF_NAMESPACE,
		MEMBER_OF_CHAPTER,
		MEMBER_OF_SECTION,
		MEMBER_OF_SUBSECTION,
		MEMBER_OF_TABLE
	};
	const std::pair<const char*, int> memberOfPairs[] = { { "class", MEMBER_OF_CLASS }, { "struct", MEMBER_OF_STRUCT }, { "union", MEMBER_OF_UNION },
		{ "enum", MEMBER_OF_ENUM }, { "interface", MEMBER_OF_INTERFACE }, { "namespace", MEMBER_OF_NAMESPACE }, { "chapter", MEMBER_OF_CHAPTER },
		{ "section", MEMBER_OF_SECTION }, { "subsection", MEMBER_OF_SUBSECTION }, { "table", MEMBER_OF_TABLE } };

	struct Tag
	{
		int idx = 0;
		std::string tag, file;
		int line = 0;
		std::string pattern, type, language, memberOf;
		int memberOfType = NOT_MEMBER_OF;
		std::string inherits, signature, access, implementation;
		bool thisFileOnly = false;
		std::string unrecognized;

		std::string getFullTag() const { return tag + signature; }

		void setFromEntry(const tagEntry& entry)
		{
			*this = Tag();
			tag = entry.name ? entry.name : "";
			file = entry.file ? entry.file : "";
			line = static_cast<int>(entry.address.lineNumber);
			if (line == 0 && entry.address.pattern)
			{
				pattern = entry.address.pattern;
				TrimPattern();
			}
			type = entry.kind ? entry.kind : "";
			thisFileOnly = entry.fileScope != 0;
			for (int i = 0; i < entry.fields.count; i++)
			{
				const std::string key = entry.fields.list[i].key;
				const std::string value = entry.fields.list[i].value ? entry.fields.list[i].value : "";
				if (key == "language")
				{
					language = value;
					if (language == "C" || language == "C++")
						language = "C/C++";
					continue;
				}
				bool member = false;
				for (const auto& [name, type] : memberOfPairs)
					if (key == name)
					{
						memberOf = value;
						memberOfType = type;
						member = true;
						break;
					}
				if (member)
					continue;
				if (key == "inherits")
					inherits = value;
				else if (key == "signature")
					signature = value;
				else if (key == "access")
					access = value;
				else if (key == "implementation")
					implementation = value;
				else
				{
					if (!unrecognized.empty())
						unrecognized += ' ';
					unrecognized += key + ": " + value;
				}
			}
		}

		std::string getDetails() const
		{
			std::string ret, sep;
			if (!memberOf.empty() && memberOfType > 0 && memberOfType <= MEMBER_OF_TABLE)
			{
				ret += std::string(memberOfPairs[memberOfType - 1].first) + ":" + memberOf;
				sep = " ";
			}
			if (!inherits.empty())
			{
				ret += sep + "inherits:" + inherits;
				sep = " ";
			}
			if (thisFileOnly)
			{
				ret += sep + "file:";
				sep = " ";
			}
			if (!access.empty())
			{
				ret += sep + "access:" + access;
				sep = " ";
			}
			if (!implementation.empty())
			{
				ret += sep + "implementation:" + implementation;
				sep = " ";
			}
			if (!unrecognized.empty())
				ret += sep + unrecognized;
			return ret;
		}

		void SaveToDB(Statement& stmt, const QString& curDir) const
		{
			const QString f = QString::fromStdString(file);
			const QString fullPath = QDir::isAbsolutePath(f) ? f : curDir + QLatin1Char('/') + f;
			stmt.Bind("@tag", text(tag));
			stmt.Bind("@file", fullPath);
			stmt.Bind("@line", line == 0 ? QVariant() : QVariant(line));
			stmt.Bind("@pattern", text(pattern));
			stmt.Bind("@type", text(type));
			stmt.Bind("@language", text(language));
			stmt.Bind("@memberof", text(memberOf));
			stmt.Bind("@memberoftype", memberOfType == NOT_MEMBER_OF ? QVariant() : QVariant(memberOfType));
			stmt.Bind("@inherits", text(inherits));
			stmt.Bind("@signature", text(signature));
			stmt.Bind("@access", text(access));
			stmt.Bind("@implementation", text(implementation));
			stmt.Bind("@thisfileonly", thisFileOnly ? 1 : 0);
			stmt.Bind("@unrecognized", text(unrecognized));
			stmt.SaveRecord();
		}

		void SetFromDB(const Statement& stmt)
		{
			*this = Tag();
			idx = stmt.GetIntColumn("Idx");
			tag = stmt.GetTextColumn("Tag");
			file = stmt.GetTextColumn("File");
			line = stmt.GetIntColumn("Line");
			pattern = stmt.GetTextColumn("Pattern");
			type = stmt.GetTextColumn("Type");
			language = stmt.GetTextColumn("Language");
			memberOf = stmt.GetTextColumn("MemberOf");
			memberOfType = stmt.GetIntColumn("MemberOfType");
			inherits = stmt.GetTextColumn("Inherits");
			signature = stmt.GetTextColumn("Signature");
			access = stmt.GetTextColumn("Access");
			implementation = stmt.GetTextColumn("Implementation");
			thisFileOnly = stmt.GetIntColumn("ThisFileOnly") != 0;
			unrecognized = stmt.GetTextColumn("Unrecognized");
		}

		// ctags' /^...$/ to the text of the line
		void TrimPattern()
		{
			if (pattern.size() < 4)
			{
				pattern.clear();
				return;
			}
			pattern.erase(0, 2);
			pattern.erase(pattern.size() - 2);
			std::string::size_type pos = 0;
			while ((pos = pattern.find("\\/", pos)) != std::string::npos)
			{
				pattern.replace(pos, 2, "/");
				pos += 1;
			}
			const std::string whiteSpaces(" \f\n\r\t\v");
			pos = pattern.find_last_not_of(whiteSpaces);
			pattern.erase(pos == std::string::npos ? 0 : pos + 1);
			pos = pattern.find_first_not_of(whiteSpaces);
			pattern.erase(0, pos == std::string::npos ? pattern.size() : pos);
		}
	};

	void UpdateTagsTree();

	// ---- the tags database (TagsDatabase.cpp) ----

	class TagsDatabase
	{
	public:
		~TagsDatabase() { Close(); }

		QString GetFilename() const { return _dbFile; }
		QSqlDatabase db() const { return _db; }
		bool IsOpen() const { return !_connection.isEmpty(); }

		void Open()
		{
			if (IsOpen())
				return;
			if (_dbFile.isEmpty())
				throw SqliteException("Filename not set!");
			_connection = QStringLiteral("NppTags-%1").arg(++_connections);
			_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), _connection);
			_db.setDatabaseName(_dbFile);
			if (!_db.open())
			{
				const std::string error = _db.lastError().text().toStdString();
				Close();
				throw SqliteException(error);
			}
			const int dbVersion = GetUserVersion();
			if (dbVersion == _dbVersion)
				return;
			if (dbVersion == 0)
			{
				Init();
				return;
			}
			Close();
			throw SqliteException("Database has wrong version, please regenerate!");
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

		void Execute(const char* sql)
		{
			QSqlQuery q(_db);
			if (!q.exec(QString::fromUtf8(sql)))
				throw SqliteException(q.lastError().text().toStdString());
		}

		void Generate()
		{
			if (_dbFile.isEmpty() && !GetTagsFilename(false))
				return;
			if (!GenerateTagsFile())
			{
				MsgBox(QStringLiteral("Something went wrong generating tags file!"));
				return;
			}
			if (!ImportTags())
				return;
			if (options().deleteTagsFile)
				QFile::remove(_tagsFile);
			UpdateTagsTree();
		}

		void UpdateFilename()
		{
			if (GetTagsFilename(true))
				UpdateTagsTree();
		}

		QString SqliteVersion()
		{
			QSqlDatabase mem = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("NppTags-version"));
			mem.setDatabaseName(QStringLiteral(":memory:"));
			QString v;
			if (mem.open())
			{
				QSqlQuery q(mem);
				if (q.exec(QStringLiteral("SELECT sqlite_version()")) && q.next())
					v = q.value(0).toString();
			}
			mem = QSqlDatabase();
			QSqlDatabase::removeDatabase(QStringLiteral("NppTags-version"));
			return v;
		}

	private:
		int GetUserVersion()
		{
			QSqlQuery q(_db);
			if (!q.exec(QStringLiteral("PRAGMA user_version")) || !q.next())
				return 0;
			return q.value(0).toInt();
		}

		void Init()
		{
			Execute("BEGIN TRANSACTION;");
			Execute("CREATE TABLE Tags(Idx INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL, Tag TEXT NOT NULL, File TEXT NOT NULL, Line INTEGER, Pattern TEXT, Type TEXT, Language TEXT, MemberOf TEXT, MemberOfType INTEGER, Inherits TEXT, Signature TEXT, Access TEXT, Implementation TEXT, ThisFileOnly INTEGER, Unrecognized TEXT);");
			Execute("CREATE INDEX TagsName ON Tags(Tag);");
			Execute("CREATE INDEX TagsLangType ON Tags(Language, Type);");
			Execute("CREATE INDEX TagsType ON Tags(Type);");
			Execute("CREATE INDEX TagsLangMember ON Tags(Language, MemberOf);");
			Execute("CREATE TABLE Settings(Key TEXT PRIMARY KEY, Value TEXT);");
			Execute("COMMIT TRANSACTION;");
			Execute(QStringLiteral("PRAGMA user_version = %1").arg(_dbVersion).toUtf8().constData());
		}

		void SetTagsFile(const QString& tagsPath)
		{
			Close();
			_dbFile = tagsPath + QStringLiteral("/tags.sqlite");
			_curDir = tagsPath;
			_tagsFile = tagsPath + QStringLiteral("/tags");
		}

		// the database in the current folder or up to Depth folders up
		bool GetTagsFilename(bool mustExist)
		{
			const QString curPath = nppString(NPPM_GETCURRENTDIRECTORY_UTF8);
			if (curPath.isEmpty())
				return false;
			if (!mustExist)
			{
				SetTagsFile(curPath);
				return true;
			}
			QString tagsDir = curPath;
			QString tagsDB = tagsDir + QStringLiteral("/tags.sqlite");
			int curDepth = options().maxDepth;
			while (!QFileInfo(tagsDB).isFile())
			{
				if (curDepth == 0)
					break;
				curDepth--;
				tagsDir = QDir::cleanPath(tagsDir + QStringLiteral("/.."));
				tagsDB = tagsDir + QStringLiteral("/tags.sqlite");
			}
			if (!QFileInfo(tagsDB).isFile())
				return false;
			if (tagsDB == _dbFile)
				return false;
			SetTagsFile(tagsDir);
			return true;
		}

		QString ctagsProgram() const
		{
			if (!options().ctagsPath.isEmpty())
				return options().ctagsPath;
			const QString own = pluginDir() + QStringLiteral("/ctags");
			if (QFileInfo(own).isExecutable())
				return own;
			const QString found = QStandardPaths::findExecutable(QStringLiteral("ctags"));
			return found.isEmpty() ? QStringLiteral("ctags") : found;
		}

		bool GenerateTagsFile()
		{
			if (!options().overwriteExistingTagsFile && QFileInfo(_tagsFile).isFile())
				return true;
			QStringList args;
			if (options().ctagsVerbose)
				args << QStringLiteral("-V");
			if (options().maxDepth > 0)
				args << QStringLiteral("-R");
			if (options().deleteTagsFile)
				args << QStringLiteral("-u");
			args << QStringLiteral("--fields=+iKSlma");
			// "*"
			args << QDir(_curDir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System, QDir::Name);

			WaitCursor wait;
			QProcess process;
			process.setWorkingDirectory(_curDir);
			if (options().ctagsVerbose)
			{
				process.setStandardOutputFile(_curDir + QStringLiteral("/tags.stdout"));
				process.setStandardErrorFile(_curDir + QStringLiteral("/tags.stderr"));
			}
			else
				process.setProcessChannelMode(QProcess::ForwardedChannels);
			QEventLoop loop;
			QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
			QObject::connect(&process, &QProcess::errorOccurred, &loop, &QEventLoop::quit);
			process.start(ctagsProgram(), args);
			if (!process.waitForStarted(10000))
				return false;
			if (process.state() != QProcess::NotRunning)
				loop.exec(QEventLoop::ExcludeUserInputEvents);
			return process.error() != QProcess::FailedToStart;
		}

		bool ImportTags()
		{
			tagFileInfo info {};
			const QByteArray path = QFile::encodeName(_tagsFile);
			tagFile* const file = tagsOpen(path.constData(), &info);
			if (!file)
			{
				MsgBox(QStringLiteral("Something went wrong opening generated tags file"));
				return false;
			}
			try
			{
				Close();
				QFile::remove(_dbFile);
				Open();
				Execute("PRAGMA synchronous = OFF");
				Execute("PRAGMA journal_mode = MEMORY");
				Execute("PRAGMA temp_store = MEMORY");
				Statement stmt(_db, "INSERT INTO Tags(Tag, File, Line, Pattern, Type, Language, MemberOf, MemberOfType, Inherits, Signature, Access, Implementation, ThisFileOnly, Unrecognized) VALUES (@tag, @file, @line, @pattern, @type, @language, @memberof, @memberoftype, @inherits, @signature, @access, @implementation, @thisfileonly, @unrecognized)");
				Execute("BEGIN TRANSACTION;");
				Tag tag;
				tagEntry entry {};
				while (tagsNext(file, &entry) == TagSuccess)
				{
					tag.setFromEntry(entry);
					if (tag.pattern.empty() && tag.line == 0)
						continue;
					// Very long JavaScript patterns are (minimized) junk
					if (tag.language == "JavaScript" && tag.pattern.size() >= 260)
						continue;
					tag.SaveToDB(stmt, _curDir);
				}
				stmt.Finalize();
				Execute("COMMIT TRANSACTION;");
				Close();
			}
			catch (const SqliteException& e)
			{
				tagsClose(file);
				Close();
				MsgBox(QStringLiteral("Something went wrong convert tags file to database!\n") + QString::fromStdString(e.what()));
				return false;
			}
			tagsClose(file);
			return true;
		}

		QString _dbFile;
		QString _curDir;
		QString _tagsFile;
		QString _connection;
		QSqlDatabase _db;
		const int _dbVersion = 1;
		static inline int _connections = 0;
	};

	TagsDatabase* g_DB = nullptr;

	// ---- jumping (NppTags.cpp) ----

	std::vector<Tag> s_JumpBackStack;

	void StoreCurrentPosition()
	{
		const Sci_Position pos = SendMsg(SCI_GETCURRENTPOS);
		const Sci_Position line = SendMsg(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos));
		if (line == 0)
			return;
		const std::string curFile = host().currentPath();
		if (curFile.empty())
			return;
		Tag tag;
		tag.line = static_cast<int>(line) + 1; // Line number from Scintilla is 0-based
		tag.file = curFile;
		s_JumpBackStack.push_back(tag);
		if (static_cast<int>(s_JumpBackStack.size()) > options().jumpBackStack)
			s_JumpBackStack.erase(s_JumpBackStack.begin());
	}

	void JumpToTag(const Tag& tag, bool storeCurPos = true)
	{
		if (storeCurPos)
			StoreCurrentPosition();
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(tag.file.c_str()));
		if (tag.line != 0)
			SendMsg(SCI_GOTOLINE, static_cast<WPARAM>(tag.line - 1));
		else
		{
			SendMsg(SCI_SETTARGETRANGE, 0, static_cast<LPARAM>(SendMsg(SCI_GETLENGTH)));
			SendMsg(SCI_SETSEARCHFLAGS, SCFIND_MATCHCASE);
			const LRESULT pos = SendMsg(SCI_SEARCHINTARGET, tag.pattern.size(), reinterpret_cast<LPARAM>(tag.pattern.c_str()));
			if (pos >= 0)
				SendMsg(SCI_GOTOPOS, static_cast<WPARAM>(pos));
		}
		// Show the line a quarter from the top
		const Sci_Position currPos = SendMsg(SCI_GETCURRENTPOS);
		Sci_Position line = SendMsg(SCI_LINEFROMPOSITION, static_cast<WPARAM>(currPos));
		SendMsg(SCI_ENSUREVISIBLE, static_cast<WPARAM>(line));
		const Sci_Position nrLines = SendMsg(SCI_LINESONSCREEN);
		line = SendMsg(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(line)) - nrLines / 4;
		if (line < 0)
			line = 0;
		SendMsg(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(line));
	}

	void JumpBack()
	{
		if (s_JumpBackStack.empty())
			return;
		const Tag tag = s_JumpBackStack.back();
		s_JumpBackStack.pop_back();
		JumpToTag(tag, false);
	}

	void SetFocusOnEditor()
	{
		if (auto* w = static_cast<QWidget*>(host().currentView()))
			w->setFocus();
	}

	// ---- the select tag dialog (DlgSelectTag.cpp) ----

	bool ShowSelectTagDlg(const std::vector<Tag>& foundTags)
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("NppTagsSelectTag"));
		dlg.setWindowTitle(QStringLiteral("Select Tag"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* list = new QTreeWidget;
		list->setObjectName(QStringLiteral("tagList"));
		list->setRootIsDecorated(false);
		list->setHeaderLabels({ QStringLiteral("Tag"), QStringLiteral("File"), QStringLiteral("Type"), QStringLiteral("Details"), QStringLiteral("Language") });
		list->header()->setSectionsClickable(false);
		const std::string curPath = host().currentPath();
		int selItem = -1;
		for (size_t i = 0; i < foundTags.size(); i++)
		{
			const Tag& t = foundTags[i];
			new QTreeWidgetItem(list,
				{ QString::fromStdString(t.getFullTag()), QString::fromStdString(t.file), QString::fromStdString(t.type), QString::fromStdString(t.getDetails()),
					QString::fromStdString(t.language) });
			if (selItem < 0 && t.file == curPath)
				selItem = static_cast<int>(i);
		}
		for (int col = 0; col < 5; col++)
			list->resizeColumnToContents(col);
		if (selItem < 0)
			selItem = 0;
		list->setCurrentItem(list->topLevelItem(selItem));
		layout->addWidget(list);
		auto* buttons = new QDialogButtonBox;
		QPushButton* go = buttons->addButton(QStringLiteral("&Goto"), QDialogButtonBox::AcceptRole);
		go->setObjectName(QStringLiteral("gotoButton"));
		go->setDefault(true);
		QPushButton* cancel = buttons->addButton(QStringLiteral("&Cancel"), QDialogButtonBox::RejectRole);
		cancel->setObjectName(QStringLiteral("cancelButton"));
		layout->addWidget(buttons);
		dlg.resize(720, 300);
		auto onOK = [&] {
			const int item = list->currentItem() ? list->indexOfTopLevelItem(list->currentItem()) : -1;
			if (item < 0)
			{
				MsgBox(QStringLiteral("Nothing selected!"));
				return;
			}
			JumpToTag(foundTags[static_cast<size_t>(item)]);
			dlg.accept();
		};
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, onOK);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		QObject::connect(list, &QTreeWidget::itemDoubleClicked, &dlg, onOK);
		return dlg.exec() == QDialog::Accepted;
	}

	void JumpToTagCmd()
	{
		if (!g_DB || g_DB->GetFilename().isEmpty())
		{
			MsgBox(QStringLiteral("Tags database not found!"));
			return;
		}
		const QString curWord = nppString(NPPM_GETCURRENTWORD_UTF8);
		if (curWord.isEmpty())
		{
			MsgBox(QStringLiteral("No current word selected!"));
			return;
		}
		std::vector<Tag> foundTags;
		try
		{
			g_DB->Open();
			Statement stmt(g_DB->db(), "SELECT * FROM Tags WHERE Tag = @tag");
			stmt.Bind("@tag", curWord);
			Tag tag;
			while (stmt.GetNextRecord())
			{
				tag.SetFromDB(stmt);
				foundTags.push_back(tag);
			}
			stmt.Finalize();
			g_DB->Close();
		}
		catch (const SqliteException& e)
		{
			g_DB->Close();
			MsgBox(QStringLiteral("Error searching tag in database\n") + QString::fromStdString(e.what()));
			return;
		}
		if (foundTags.empty())
		{
			MsgBox(QStringLiteral("Tag '") + curWord + QStringLiteral("' not found!"));
			return;
		}
		if (foundTags.size() == 1)
			JumpToTag(foundTags[0]);
		else
			ShowSelectTagDlg(foundTags);
	}

	// ---- the tree (DlgTree.cpp, TreeBuilder*.cpp) ----

	enum class Kind { Generic, Cpp, CSharp, Java, Rst, Sql };

	struct TreeBuilder
	{
		Kind kind = Kind::Generic;
		std::string lang;
		int depth = 0;
		std::unique_ptr<Tag> tag;
		bool table = false; // SQL
		bool tableHasIndexes = false;
		QTreeWidgetItem* item = nullptr;
	};

	class TagsPanel;
	QPointer<TagsPanel> s_panel;
	std::vector<std::unique_ptr<TreeBuilder>> s_Builders;

	bool TagLangEqualsNppLang(const std::string& lang)
	{
		static const std::map<int, std::string> langLang = { { L_ADA, "Ada" }, { L_ASM, "Asm" }, { L_ASP, "Asp" }, { L_BASH, "Sh" }, { L_BATCH, "DosBatch" },
			{ L_C, "C/C++" }, { L_CAML, "OCaml" }, { L_COBOL, "Cobol" }, { L_COFFEESCRIPT, "CoffeeScript" }, { L_CPP, "C/C++" }, { L_CS, "C#" }, { L_CSS, "CSS" },
			{ L_D, "D" }, { L_FLASH, "Flex" }, { L_FORTRAN, "Fortran" }, { L_FORTRAN_77, "Fortran" }, { L_HTML, "HTML" }, { L_JAVA, "Java" },
			{ L_JS_EMBEDDED, "JavaScript" }, { L_JAVASCRIPT, "JavaScript" }, { L_JSON, "JSON" }, { L_LISP, "Lisp" }, { L_LUA, "Lua" }, { L_MAKEFILE, "Make" },
			{ L_MATLAB, "MatLab" }, { L_OBJC, "ObjectiveC" }, { L_PASCAL, "Pascal" }, { L_PERL, "Perl" }, { L_PHP, "PHP" }, { L_PYTHON, "Python" }, { L_R, "R" },
			{ L_RC, "WindRes" }, { L_RUBY, "Ruby" }, { L_SCHEME, "Scheme" }, { L_SQL, "SQL" }, { L_TCL, "Tcl" }, { L_TEX, "Tex" }, { L_VB, "Basic" },
			{ L_VERILOG, "Verilog" }, { L_VHDL, "VHDL" } };
		LangType currentLang = L_TEXT;
		host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&currentLang));
		const auto it = langLang.find(currentLang);
		return it != langLang.end() && it->second == lang;
	}

	class TagsPanel : public QWidget
	{
	public:
		TagsPanel()
		{
			setObjectName(QStringLiteral("NppTagsTree"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 4, 0, 0);
			tree = new QTreeWidget;
			tree->setObjectName(QStringLiteral("tagsTree"));
			tree->setHeaderHidden(true);
			tree->setExpandsOnDoubleClick(false);
			tree->setContextMenuPolicy(Qt::CustomContextMenu);
			tree->installEventFilter(this);
			layout->addWidget(tree);
			MatchTreeViewColorsWithTheme();
			connect(tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) { OnItemExpanding(item); });
			connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
				if (!OnDblClk_Tree())
					item->setExpanded(!item->isExpanded());
			});
			connect(tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
				if (QTreeWidgetItem* item = tree->itemAt(pos))
					tree->setCurrentItem(item);
				ShowContextMenu(tree->viewport()->mapToGlobal(pos));
			});
		}

		bool eventFilter(QObject* watched, QEvent* event) override
		{
			if (watched == tree && event->type() == QEvent::KeyPress)
			{
				const int key = static_cast<QKeyEvent*>(event)->key();
				if (key == Qt::Key_Return || key == Qt::Key_Enter)
				{
					OnDblClk_Tree();
					return true;
				}
			}
			return QWidget::eventFilter(watched, event);
		}

		void MatchTreeViewColorsWithTheme()
		{
			const auto bgr = [](LRESULT c) { return QColor(static_cast<int>(c & 0xFF), static_cast<int>((c >> 8) & 0xFF), static_cast<int>((c >> 16) & 0xFF)); };
			QPalette p = tree->palette();
			p.setColor(QPalette::Text, bgr(host().npp(NPPM_GETEDITORDEFAULTFOREGROUNDCOLOR)));
			p.setColor(QPalette::Base, bgr(host().npp(NPPM_GETEDITORDEFAULTBACKGROUNDCOLOR)));
			tree->setPalette(p);
		}

		void ClearTree()
		{
			tree->clear();
			s_Builders.clear();
		}

		void InsertTextItem(const QString& txt) { new QTreeWidgetItem(tree, { txt }); }

		static TreeBuilder* builderOf(QTreeWidgetItem* item)
		{
			return item ? reinterpret_cast<TreeBuilder*>(item->data(0, Qt::UserRole).value<quintptr>()) : nullptr;
		}

		// a language (depth 1)
		TreeBuilder* AddRoot(Kind kind, const std::string& lang)
		{
			auto builder = std::make_unique<TreeBuilder>();
			builder->kind = kind;
			builder->lang = lang;
			builder->depth = 1;
			builder->item = new QTreeWidgetItem(tree, { QString::fromStdString(lang) });
			builder->item->setData(0, Qt::UserRole, QVariant::fromValue(reinterpret_cast<quintptr>(builder.get())));
			builder->item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
			s_Builders.push_back(std::move(builder));
			return s_Builders.back().get();
		}

		// a child of parent
		TreeBuilder* New(TreeBuilder* parent, std::unique_ptr<Tag> tag = nullptr)
		{
			auto builder = std::make_unique<TreeBuilder>();
			builder->kind = parent->kind;
			builder->lang = parent->lang;
			builder->depth = parent->depth + 1;
			builder->tag = std::move(tag);
			s_Builders.push_back(std::move(builder));
			return s_Builders.back().get();
		}

		void InsertItem(TreeBuilder* parent, TreeBuilder* builder, const QString& txt, bool members)
		{
			builder->item = new QTreeWidgetItem(parent->item, { txt });
			builder->item->setData(0, Qt::UserRole, QVariant::fromValue(reinterpret_cast<quintptr>(builder)));
			if (members)
				builder->item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
		}
		void InsertItem(TreeBuilder* parent, TreeBuilder* builder, bool members)
		{
			InsertItem(parent, builder, QString::fromStdString(builder->tag->getFullTag()), members);
		}

		bool AddTextsFromStmt(TreeBuilder* parent, Statement& stmt, bool members = true, const std::function<void(TreeBuilder*)>& callback = nullptr)
		{
			std::vector<QString> texts;
			while (stmt.GetNextRecord())
				texts.push_back(stmt.GetQTextColumn(0));
			stmt.Finalize();
			for (const QString& txt : texts)
			{
				TreeBuilder* builder = New(parent);
				if (callback)
					callback(builder);
				InsertItem(parent, builder, txt, members);
			}
			return !texts.empty();
		}

		bool AddTagsFromStmt(TreeBuilder* parent, Statement& stmt, bool members = true, const std::function<void(TreeBuilder*)>& callback = nullptr)
		{
			std::vector<Tag> tags;
			while (stmt.GetNextRecord())
			{
				Tag tag;
				tag.SetFromDB(stmt);
				tags.push_back(tag);
			}
			stmt.Finalize();
			for (const Tag& t : tags)
			{
				TreeBuilder* builder = New(parent, std::make_unique<Tag>(t));
				if (callback)
					callback(builder);
				InsertItem(parent, builder, members);
			}
			return !tags.empty();
		}

		static bool TypeHasMembers(const TreeBuilder* b, const QString& type)
		{
			switch (b->kind)
			{
				case Kind::Cpp:
					return type.compare(QLatin1String("class"), Qt::CaseInsensitive) == 0 || type.compare(QLatin1String("struct"), Qt::CaseInsensitive) == 0
						|| type.compare(QLatin1String("union"), Qt::CaseInsensitive) == 0 || type.compare(QLatin1String("enum"), Qt::CaseInsensitive) == 0;
				case Kind::Sql:
					return false;
				default:
					return type.compare(QLatin1String("class"), Qt::CaseInsensitive) == 0 && b->lang != "CSS";
			}
		}

		// TreeBuilder::AddTypeMembers
		bool AddTypeMembers(TreeBuilder* b)
		{
			const QString type = b->item->text(0);
			const bool members = TypeHasMembers(b, type);
			std::string sql = "SELECT * FROM Tags WHERE Type = @type AND Language = @lang ";
			if (!members)
				sql += "AND MemberOf IS NULL ";
			sql += "ORDER BY Tag, Signature";
			Statement stmt(g_DB->db(), sql.c_str());
			stmt.Bind("@type", type);
			stmt.Bind("@lang", QString::fromStdString(b->lang));
			return AddTagsFromStmt(b, stmt, members);
		}

		// TreeBuilder::AddMembers
		bool AddMembers(TreeBuilder* b)
		{
			Statement stmt(g_DB->db(), "SELECT * FROM Tags WHERE MemberOf = @memberof AND Language = @lang ORDER BY Tag, Signature");
			stmt.Bind("@memberof", QString::fromStdString(b->tag->tag));
			stmt.Bind("@lang", QString::fromStdString(b->lang));
			return AddTagsFromStmt(b, stmt, false);
		}

		bool ExpandGeneric(TreeBuilder* b)
		{
			if (b->depth == 1)
			{
				Statement stmt(g_DB->db(), "SELECT DISTINCT Type FROM Tags WHERE Language = @lang ORDER BY Type");
				stmt.Bind("@lang", QString::fromStdString(b->lang));
				return AddTextsFromStmt(b, stmt);
			}
			if (b->depth == 2)
				return AddTypeMembers(b);
			return AddMembers(b);
		}

		bool ExpandCpp(TreeBuilder* b)
		{
			switch (b->depth)
			{
				case 1:
				{
					bool added = false;
					for (const char* type : { "class", "function", "struct", "union", "enum", "variable", "macro", "typedef" })
					{
						Statement stmt(g_DB->db(), "SELECT Count(*) FROM Tags WHERE Language = @lang and Type = @type");
						stmt.Bind("@lang", QString::fromStdString(b->lang));
						stmt.Bind("@type", QString::fromLatin1(type));
						int count = 0;
						if (stmt.GetNextRecord())
							count = stmt.GetIntColumn(0);
						stmt.Finalize();
						if (count > 0)
						{
							InsertItem(b, New(b), QString::fromLatin1(type), true);
							added = true;
						}
					}
					return added;
				}
				case 2:
					return AddTypeMembers(b);
				case 3:
					return AddMembers(b);
				default:
					return false;
			}
		}

		bool ExpandCSharp(TreeBuilder* b)
		{
			switch (b->depth)
			{
				case 1:
				{
					Statement stmt(g_DB->db(), "SELECT DISTINCT Tag FROM Tags WHERE Type = 'namespace' AND Language = @lang ORDER BY Tag");
					stmt.Bind("@lang", QString::fromStdString(b->lang));
					return AddTextsFromStmt(b, stmt);
				}
				case 2:
				{
					Statement stmt(g_DB->db(), "SELECT * FROM Tags WHERE (Type = 'class' or Type = 'interface') AND Language = @lang AND MemberOf = @member ORDER BY Tag, Signature");
					stmt.Bind("@lang", QString::fromStdString(b->lang));
					stmt.Bind("@member", b->item->text(0));
					return AddTagsFromStmt(b, stmt);
				}
				case 3:
				{
					Statement stmt(g_DB->db(), "SELECT * FROM Tags WHERE MemberOf = @memberof AND Language = @lang ORDER BY Tag, Signature");
					stmt.Bind("@memberof", QString::fromStdString(b->tag->memberOf + "." + b->tag->tag));
					stmt.Bind("@lang", QString::fromStdString(b->lang));
					return AddTagsFromStmt(b, stmt, false);
				}
				default:
					return false;
			}
		}

		bool ExpandJava(TreeBuilder* b)
		{
			switch (b->depth)
			{
				case 1:
				{
					Statement stmt(g_DB->db(), "SELECT DISTINCT Tag FROM Tags WHERE Language = @lang AND Type = 'package' ORDER BY Tag");
					stmt.Bind("@lang", QString::fromStdString(b->lang));
					return AddTextsFromStmt(b, stmt);
				}
				case 2:
				{
					Statement stmt(g_DB->db(),
						"SELECT * FROM Tags WHERE (Type = 'class' or Type = 'interface') AND File IN ( SELECT File FROM Tags WHERE Type = 'package' AND Tag = @tag AND Language = @lang ) ORDER BY Tag");
					stmt.Bind("@lang", QString::fromStdString(b->lang));
					stmt.Bind("@tag", b->item->text(0));
					return AddTagsFromStmt(b, stmt);
				}
				case 3:
				{
					Statement stmt(g_DB->db(), "SELECT * FROM Tags WHERE Language = @lang AND memberof = @memberof AND File = @file ORDER BY Type, Tag, Signature");
					stmt.Bind("@lang", QString::fromStdString(b->lang));
					stmt.Bind("@memberof", QString::fromStdString(b->tag->tag));
					stmt.Bind("@file", QString::fromStdString(b->tag->file));
					return AddTagsFromStmt(b, stmt, false);
				}
				default:
					return false;
			}
		}

		bool ExpandRst(TreeBuilder* b)
		{
			static const char* const levels[][2] = { { "chapter", "section" }, { "section", "subsection" }, { "subsection", "subsubsection" } };
			if (b->depth < 1 || b->depth > 3)
				return false;
			const char* type = levels[b->depth - 1][0];
			const char* subtype = levels[b->depth - 1][1];
			std::string sql = "SELECT * FROM Tags WHERE Language = @lang AND Type = @type ";
			if (b->depth > 1)
				sql += "AND MemberOf = @member ";
			sql += "ORDER BY Tag";
			Statement stmt(g_DB->db(), sql.c_str());
			stmt.Bind("@lang", QString::fromStdString(b->lang));
			stmt.Bind("@type", QString::fromLatin1(type));
			if (b->depth > 1)
				stmt.Bind("@member", QString::fromStdString(b->tag->tag));
			std::vector<Tag> tags;
			while (stmt.GetNextRecord())
			{
				Tag tag;
				tag.SetFromDB(stmt);
				tags.push_back(tag);
			}
			stmt.Finalize();
			for (const Tag& t : tags)
			{
				Statement sub(g_DB->db(), "SELECT COUNT(*) FROM Tags WHERE Type = @type AND Language = @lang AND MemberOf = @member");
				sub.Bind("@type", QString::fromLatin1(subtype));
				sub.Bind("@member", QString::fromStdString(t.tag));
				sub.Bind("@lang", QString::fromStdString(b->lang));
				bool members = false;
				if (sub.GetNextRecord())
					members = sub.GetIntColumn(0) > 0;
				sub.Finalize();
				InsertItem(b, New(b, std::make_unique<Tag>(t)), members);
			}
			return !tags.empty();
		}

		bool ExpandSql(TreeBuilder* b)
		{
			const QString lang = QString::fromStdString(b->lang);
			if (b->depth == 1)
			{
				Statement stmt(g_DB->db(), "SELECT DISTINCT Type FROM Tags WHERE Language = @lang AND Type NOT IN ('field', 'index') ORDER BY Type");
				stmt.Bind("@lang", lang);
				std::vector<QString> types;
				while (stmt.GetNextRecord())
					types.push_back(stmt.GetQTextColumn(0));
				stmt.Finalize();
				for (const QString& type : types)
				{
					TreeBuilder* builder = New(b);
					builder->table = type == QLatin1String("table");
					InsertItem(b, builder, type, true);
				}
				return !types.empty();
			}
			if (!b->table)
				return AddTypeMembers(b);
			if (b->depth == 2)
			{
				// the tables
				Statement stmt(g_DB->db(), "SELECT * FROM Tags WHERE Language = @lang AND Type = 'table' ORDER BY Tag");
				stmt.Bind("@lang", lang);
				return AddTagsFromStmt(b, stmt, true, [&](TreeBuilder* builder) {
					builder->table = true;
					Statement count(g_DB->db(), "SELECT COUNT(*) FROM Tags WHERE Type = 'index' AND Language = @lang AND MemberOf = @member");
					count.Bind("@member", QString::fromStdString(builder->tag->tag));
					count.Bind("@lang", lang);
					builder->tableHasIndexes = count.GetNextRecord() && count.GetIntColumn(0) > 0;
					count.Finalize();
				});
			}
			if (b->depth == 3)
			{
				if (!b->tableHasIndexes)
					return AddMembers(b);
				// the types of a table's members (field, index)
				Statement stmt(g_DB->db(), "SELECT DISTINCT Type FROM Tags WHERE Language = @lang AND MemberOf = @memberof ORDER BY Type");
				stmt.Bind("@lang", lang);
				stmt.Bind("@memberof", QString::fromStdString(b->tag->tag));
				return AddTextsFromStmt(b, stmt, true, [&](TreeBuilder* builder) {
					builder->tag = std::make_unique<Tag>(*b->tag);
					builder->table = true;
				});
			}
			// the members of a table of one type
			Statement stmt(g_DB->db(), "SELECT * FROM Tags WHERE Language = @lang AND MemberOf = @memberof AND Type = @type ORDER BY Tag");
			stmt.Bind("@lang", lang);
			stmt.Bind("@memberof", QString::fromStdString(b->tag->tag));
			stmt.Bind("@type", b->item->text(0));
			return AddTagsFromStmt(b, stmt, false);
		}

		void OnItemExpanding(QTreeWidgetItem* item)
		{
			TreeBuilder* b = builderOf(item);
			if (!b || item->data(0, Qt::UserRole + 1).toBool()) // expanded once
				return;
			item->setData(0, Qt::UserRole + 1, true);
			bool added = false;
			try
			{
				WaitCursor wait;
				const bool opened = !g_DB->IsOpen();
				g_DB->Open();
				switch (b->kind)
				{
					case Kind::Cpp:
						added = ExpandCpp(b);
						break;
					case Kind::CSharp:
						added = ExpandCSharp(b);
						break;
					case Kind::Java:
						added = ExpandJava(b);
						break;
					case Kind::Rst:
						added = ExpandRst(b);
						break;
					case Kind::Sql:
						added = ExpandSql(b);
						break;
					default:
						added = ExpandGeneric(b);
						break;
				}
				if (opened)
					g_DB->Close();
			}
			catch (const SqliteException&)
			{
				g_DB->Close();
			}
			if (!added)
				item->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicator);
		}

		void Update()
		{
			WaitCursor wait;
			ClearTree();
			if (g_DB->GetFilename().isEmpty())
			{
				InsertTextItem(QStringLiteral("Tags database not found"));
				return;
			}
			try
			{
				g_DB->Open();
				std::vector<std::string> langs;
				{
					Statement stmt(g_DB->db(), "SELECT DISTINCT Language FROM Tags ORDER BY Language");
					while (stmt.GetNextRecord())
						langs.push_back(stmt.GetTextColumn("Language"));
					stmt.Finalize();
				}
				std::vector<TreeBuilder*> expand;
				for (const std::string& lang : langs)
				{
					Kind kind = Kind::Generic;
					if (lang == "C/C++")
						kind = Kind::Cpp;
					else if (lang == "C#")
						kind = Kind::CSharp;
					else if (lang == "Java")
						kind = Kind::Java;
					else if (lang == "ReStructuredText")
						kind = Kind::Rst;
					else if (lang == "SQL")
						kind = Kind::Sql;
					TreeBuilder* builder = AddRoot(kind, lang);
					if (TagLangEqualsNppLang(lang))
						expand.push_back(builder);
				}
				for (TreeBuilder* b : expand)
					b->item->setExpanded(true);
				g_DB->Close();
			}
			catch (const SqliteException&)
			{
				g_DB->Close();
				InsertTextItem(QStringLiteral("Error building tree"));
			}
			if (tree->topLevelItemCount() == 0)
				InsertTextItem(QStringLiteral("No tags found in database"));
		}

		Tag* selectedTag()
		{
			TreeBuilder* b = builderOf(tree->currentItem());
			return b ? b->tag.get() : nullptr;
		}

		bool OnDblClk_Tree()
		{
			Tag* tag = selectedTag();
			if (!tag)
				return false;
			const Tag copy = *tag;
			JumpToTag(copy);
			SetFocusOnEditor();
			return true;
		}

		void ShowTagsProperties()
		{
			const Tag* tag = selectedTag();
			if (!tag)
				return;
			std::string str = "Tag Name: " + tag->getFullTag();
			str += "\nLanguage: " + tag->language;
			str += "\nType: " + tag->type;
			str += "\nFile: " + tag->file;
			if (!tag->memberOf.empty())
				str += "\nMember of: " + tag->memberOf;
			if (!tag->getDetails().empty())
				str += "\nDetails: " + tag->getDetails();
			MsgBox(QString::fromStdString(str));
		}

		void ShowContextMenu(const QPoint& pos)
		{
			QMenu menu(this);
			menu.setObjectName(QStringLiteral("tagsTreeMenu"));
			QAction* jump = menu.addAction(QStringLiteral("&Jump to Tag"));
			menu.addSeparator();
			QAction* refresh = menu.addAction(QStringLiteral("&Generate tags database"));
			menu.addSeparator();
			QAction* dbOptions = menu.addAction(QStringLiteral("&Database options..."));
			menu.addSeparator();
			QAction* props = menu.addAction(QStringLiteral("&Tag properties..."));
			QAction* chosen = menu.exec(pos);
			if (!chosen)
				return;
			if (chosen == jump)
				OnDblClk_Tree();
			else if (chosen == refresh)
				g_DB->Generate();
			else if (chosen == dbOptions)
				MsgBox(QStringLiteral("Not implemented yet!"));
			else if (chosen == props)
				ShowTagsProperties();
		}

		QTreeWidget* tree {};
	};

	void UpdateTagsTree()
	{
		if (s_panel && s_panel->isVisible())
			s_panel->Update();
	}

	void TagsTree()
	{
		if (!g_DB)
			g_DB = new TagsDatabase;
		Options& o = options();
		if (s_panel && s_panel->isVisible())
		{
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(s_panel.data()));
			host().setMenuCheck(g_funcItem[g_iShowTagsIndex], false);
			o.showTreeDlg = false;
			return;
		}
		if (!s_panel)
		{
			s_panel = new TagsPanel;
			static const std::string icon = (pluginDir() + QStringLiteral("/ShowTags.png")).toStdString();
			static DockedWidgetData tbd;
			tbd.hClient = s_panel.data();
			tbd.pszName = "Tags";
			tbd.dlgID = g_iShowTagsIndex;
			tbd.uMask = DWS_DF_CONT_LEFT | DWS_ICONTAB;
			tbd.pszIconTab = icon.c_str();
			tbd.pszModuleName = "NppTags.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&tbd));
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(s_panel.data()));
		host().setMenuCheck(g_funcItem[g_iShowTagsIndex], true);
		o.showTreeDlg = true;
		UpdateTagsTree();
		SetFocusOnEditor();
	}

	void GenerateTagsDB()
	{
		if (!g_DB)
			g_DB = new TagsDatabase;
		g_DB->Generate();
	}

	void FocusOnTagsTree()
	{
		if (s_panel)
			s_panel->tree->setFocus();
	}

	void OpenOnlineManual() { nplx::openUrl("https://npptags.readthedocs.io"); }

	void ShowOptionsDlg()
	{
		Options& o = options();
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("NppTagsOptions"));
		dlg.setWindowTitle(QStringLiteral("Options"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* form = new QFormLayout;
		auto* depth = new QLineEdit(QString::number(o.maxDepth));
		depth->setObjectName(QStringLiteral("depth"));
		depth->setValidator(new QIntValidator(0, 999, depth));
		depth->setMaximumWidth(60);
		auto* jumpBack = new QLineEdit(QString::number(o.jumpBackStack));
		jumpBack->setObjectName(QStringLiteral("jumpBack"));
		jumpBack->setValidator(new QIntValidator(0, 999, jumpBack));
		jumpBack->setMaximumWidth(60);
		form->addRow(QStringLiteral("Maximum &depth:"), depth);
		form->addRow(QStringLiteral("&Jump back stack size:"), jumpBack);
		layout->addLayout(form);
		auto* ctagsLabel = new QLabel(QStringLiteral("Path to &ctags:"));
		layout->addWidget(ctagsLabel);
		auto* row = new QHBoxLayout;
		auto* ctags = new QLineEdit(o.ctagsPath);
		ctags->setObjectName(QStringLiteral("ctagsPath"));
		ctags->setMinimumWidth(300);
		ctagsLabel->setBuddy(ctags);
		auto* browse = new QPushButton(QStringLiteral("..."));
		browse->setObjectName(QStringLiteral("browseButton"));
		browse->setFixedWidth(32);
		row->addWidget(ctags);
		row->addWidget(browse);
		layout->addLayout(row);
		auto* buttons = new QDialogButtonBox;
		QPushButton* ok = buttons->addButton(QStringLiteral("OK"), QDialogButtonBox::AcceptRole);
		ok->setObjectName(QStringLiteral("okButton"));
		ok->setDefault(true);
		buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole)->setObjectName(QStringLiteral("cancelButton"));
		layout->addWidget(buttons);
		QObject::connect(browse, &QPushButton::clicked, &dlg, [&] {
			const QString file = QFileDialog::getOpenFileName(&dlg, QString(), QString(), QStringLiteral("ctags (ctags);;All Files (*)"));
			if (!file.isEmpty())
				ctags->setText(file);
		});
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			const int d = depth->text().toInt();
			if (d < 1 || d > 15)
			{
				MsgBox(QStringLiteral("Depth must be between 1 and 15"));
				return;
			}
			const int j = jumpBack->text().toInt();
			if (j < 1 || j > 15)
			{
				MsgBox(QStringLiteral("Jump back stack must be between 1 and 15"));
				return;
			}
			o.maxDepth = d;
			o.jumpBackStack = j;
			o.ctagsPath = ctags->text();
			o.Write();
			dlg.accept();
		});
		dlg.exec();
	}

	void ShowAboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, ("Universal CTags plug-in.\nUsing SQLite: " + (g_DB ? g_DB->SqliteVersion() : QString()) + "\nLicence: GPL-2").toStdString(), mainWindow());
	}

	struct Init
	{
		Init()
		{
			int index = 0;
			auto add = [&](const char* name, PFUNCPLUGINCMD fn, ShortcutKey* key = nullptr) {
				nplx::setItemName(g_funcItem[index], name);
				g_funcItem[index]._pFunc = fn;
				g_funcItem[index]._pShKey = key;
				index++;
			};
			add("Jump to Tag", JumpToTagCmd, &s_keyJumpToTag);
			add("Jump Back", JumpBack, &s_keyJumpBack);
			add("Generate tags database", GenerateTagsDB);
			add("", nullptr);
			add("Show Tags Tree", TagsTree);
			add("Focus on Tags Tree", FocusOnTagsTree, &s_keyFocusTree);
			add("", nullptr);
			add("Options...", ShowOptionsDlg);
			add("", nullptr);
			add("Open Online Manual", OpenOnlineManual);
			add("About...", ShowAboutDlg);
		}
	} init;

	void addToolbarButton(int index, const char* file)
	{
		static std::vector<std::string> icons;
		icons.push_back((pluginDir() + QLatin1Char('/') + QString::fromLatin1(file)).toStdString());
		toolbarIconsWithDarkMode tbi { nullptr, icons.back().c_str(), icons.back().c_str() };
		host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcItem[index]._cmdID), reinterpret_cast<LPARAM>(&tbi));
	}

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_TBMODIFICATION:
				addToolbarButton(g_iShowTagsIndex, "ShowTags.png");
				addToolbarButton(s_iJumpToTagIndex, "JumpToTag.png");
				addToolbarButton(s_iJumpBackIndex, "JumpBack.png");
				addToolbarButton(s_iRefreshTagsIndex, "RefreshTags.png");
				break;
			case NPPN_READY:
				if (!g_DB)
					g_DB = new TagsDatabase;
				if (options().showTreeDlg)
				{
					g_DB->UpdateFilename();
					if (!(s_panel && s_panel->isVisible()))
						TagsTree();
				}
				break;
			case NPPN_BUFFERACTIVATED:
				if (g_DB)
					g_DB->UpdateFilename();
				break;
			case NPPN_WORDSTYLESUPDATED:
				if (s_panel)
					s_panel->MatchTreeViewColorsWithTheme();
				break;
			case NPPN_SHUTDOWN:
				if (s_panel)
					options().showTreeDlg = s_panel->isVisible();
				options().Write();
				delete g_DB;
				g_DB = nullptr;
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppTags", g_funcItem, nbFunc, notify, message)
