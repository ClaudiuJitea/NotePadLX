/*
 * This file is part of ComparePlus plugin for Notepad++
 * Copyright (C)2013 Jean-Sebastien Leroy (jean.sebastien.leroy@gmail.com)
 * Copyright (C)2017-2025 Pavel Nedev (pg.nedev@gmail.com)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

// NPLX: SVN through the system's SQLite library, loaded when needed (libsqlite3.so.0; upstream loads sqlite3.dll),
// and Git through the git command (upstream: libgit2, which is not part of most Linux systems): the index version of
// a file is "git cat-file --filters :./<file>" (with the repository's filters, as upstream's git_blob_filter), the
// version of a commit, branch or tag "git cat-file blob <commit>:./<file>". Both run in the file's folder, without a
// shell, and only touch the local repository.

#include <cstring>
#include <dlfcn.h>

#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

#include "Compare.h"
#include "LibHelpers.h"
#include "Tools.h"
#include "Strings.h"


namespace // anonymous namespace
{

// --- SQLite, loaded at run time ---

struct sqlite3;
struct sqlite3_stmt;

constexpr int SQLITE_OK				= 0;
constexpr int SQLITE_ROW			= 100;
constexpr int SQLITE_OPEN_READONLY	= 0x00000001;

struct SQLiteLib
{
	int (*open_v2)(const char*, sqlite3**, int, const char*) = nullptr;
	int (*prepare_v2)(sqlite3*, const char*, int, sqlite3_stmt**, const char**) = nullptr;
	int (*bind_text)(sqlite3_stmt*, int, const char*, int, void (*)(void*)) = nullptr;
	int (*step)(sqlite3_stmt*) = nullptr;
	const unsigned char* (*column_text)(sqlite3_stmt*, int) = nullptr;
	int (*finalize)(sqlite3_stmt*) = nullptr;
	int (*close)(sqlite3*) = nullptr;
	const char* (*libversion)() = nullptr;

	bool loaded = false;
};


const SQLiteLib& sqlite()
{
	static SQLiteLib lib;
	static bool tried = false;

	if (tried)
		return lib;

	tried = true;

	void* h = dlopen("libsqlite3.so.0", RTLD_NOW | RTLD_LOCAL);
	if (!h)
		h = dlopen("libsqlite3.so", RTLD_NOW | RTLD_LOCAL);
	if (!h)
		return lib;

	auto sym = [h](auto& fn, const char* name) {
		fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(h, name));
		return fn != nullptr;
	};

	lib.loaded = sym(lib.open_v2, "sqlite3_open_v2") && sym(lib.prepare_v2, "sqlite3_prepare_v2") &&
			sym(lib.bind_text, "sqlite3_bind_text") && sym(lib.step, "sqlite3_step") &&
			sym(lib.column_text, "sqlite3_column_text") && sym(lib.finalize, "sqlite3_finalize") &&
			sym(lib.close, "sqlite3_close") && sym(lib.libversion, "sqlite3_libversion");

	return lib;
}


// --- git ---

QString gitExecutable()
{
	return QStandardPaths::findExecutable(QStringLiteral("git"));
}


// runs git in dir; the output or nothing when it fails
bool runGit(const QString& dir, const QStringList& args, QByteArray& out)
{
	const QString git = gitExecutable();
	if (git.isEmpty())
		return false;

	QProcess proc;
	proc.setWorkingDirectory(dir);
	proc.setProgram(git);
	proc.setArguments(args);
	proc.setStandardInputFile(QProcess::nullDevice());
	proc.start();

	if (!proc.waitForStarted(5000) || !proc.waitForFinished(30000))
	{
		proc.kill();
		proc.waitForFinished(1000);
		return false;
	}

	if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0)
		return false;

	out = proc.readAllStandardOutput();
	return true;
}


// Search recursively upwards for the dirName folder
bool LocateDirUp(const QString& dirName, const QString& currentDir, QString& fullDirPath)
{
	QFileInfo dir(currentDir);

	while (true)
	{
		if (QFileInfo(dir.absoluteFilePath() + QLatin1Char('/') + dirName).isDir())
		{
			fullDirPath = dir.absoluteFilePath();
			return true;
		}

		const QString parent = dir.absolutePath();
		if (dir.isRoot() || parent == dir.absoluteFilePath())
			break;

		dir = QFileInfo(parent);
	}

	return false;
}

} // anonymous namespace


bool isSQLlibFound()
{
	return sqlite().loaded;
}


bool isGITlibFound()
{
	return !gitExecutable().isEmpty();
}


bool GetSvnFile(const wchar_t* fullFilePath, wchar_t* svnFile, unsigned svnFileSize)
{
	const QFileInfo file(QString::fromWCharArray(fullFilePath));

	QString svnTop;
	bool ret = LocateDirUp(QStringLiteral(".svn"), file.absolutePath(), svnTop);

	if (ret)
	{
		ret = false;

		const QString dotSvn = svnTop + QStringLiteral("/.svn");
		const QString wcDb = dotSvn + QStringLiteral("/wc.db");

		// is it SVN 1.7 or above?
		if (QFileInfo::exists(wcDb))
		{
			const SQLiteLib& lib = sqlite();

			if (!lib.loaded)
			{
				nplxMessageBox(Strings::get()["SQLITE_FAIL"].c_str(), PLUGIN_NAME, MB_OK);
				return false;
			}

			sqlite3* ppDb = nullptr;

			if (lib.open_v2(wcDb.toUtf8().constData(), &ppDb, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK)
			{
				const QString relPath = file.absoluteFilePath().mid(svnTop.size() + 1);
				const QByteArray relPathUtf8 = relPath.toUtf8();

				sqlite3_stmt* pStmt = nullptr;

				if (lib.prepare_v2(ppDb, "SELECT checksum FROM nodes_current WHERE local_relpath=?;", -1, &pStmt,
						nullptr) == SQLITE_OK)
				{
					lib.bind_text(pStmt, 1, relPathUtf8.constData(), static_cast<int>(relPathUtf8.size()),
							reinterpret_cast<void (*)(void*)>(-1)); // SQLITE_TRANSIENT

					if (lib.step(pStmt) == SQLITE_ROW)
					{
						const char* checksum = reinterpret_cast<const char*>(lib.column_text(pStmt, 0));

						// "$sha1$<hash>"
						if (checksum && std::strlen(checksum) > 8)
						{
							const QString hash = QString::fromUtf8(checksum + 6);
							const QString pristine = dotSvn + QStringLiteral("/pristine/") + hash.left(2) +
									QLatin1Char('/') + hash + QStringLiteral(".svn-base");

							if (QFileInfo::exists(pristine))
							{
								wcscpy_s(svnFile, svnFileSize, pristine.toStdWString().c_str());
								ret = true;
							}
						}
					}

					lib.finalize(pStmt);
				}

				lib.close(ppDb);
			}
		}
		else
		{
			// Is it an old SVN version?
			const QString textBase = dotSvn + QStringLiteral("/text-base/") + file.fileName() +
					QStringLiteral(".svn-base");

			if (QFileInfo::exists(textBase))
			{
				wcscpy_s(svnFile, svnFileSize, textBase.toStdWString().c_str());
				ret = true;
			}
		}
	}

	if (!ret)
		nplxMessageBox(Strings::get()["NO_SVN"].c_str(), PLUGIN_NAME, MB_OK);

	return ret;
}


std::vector<char> GetGitFileContent(const wchar_t* fullFilePath, const char* gitObjName)
{
	std::vector<char> gitFileContent;

	if (!isGITlibFound())
	{
		nplxMessageBox(Strings::get()["LIBGIT_FAIL"].c_str(), PLUGIN_NAME, MB_OK);
		return gitFileContent;
	}

	const QFileInfo file(QString::fromWCharArray(fullFilePath));
	const QString dir = file.absolutePath();
	const QString relName = QStringLiteral(":./") + file.fileName();

	QByteArray out;
	bool found = false;

	if (gitObjName)
	{
		QByteArray commit;

		if (runGit(dir, { QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
				QStringLiteral("--end-of-options"), QString::fromUtf8(gitObjName) + QStringLiteral("^{commit}") },
				commit))
		{
			found = runGit(dir, { QStringLiteral("cat-file"), QStringLiteral("blob"),
					QString::fromUtf8(commit.trimmed()) + relName }, out);
		}
	}
	else
	{
		found = runGit(dir, { QStringLiteral("cat-file"), QStringLiteral("--filters"), relName }, out);
	}

	if (found)
	{
		gitFileContent.resize(static_cast<size_t>(out.size()) + 1, 0);
		std::memcpy(gitFileContent.data(), out.constData(), static_cast<size_t>(out.size()));
	}

	if (gitFileContent.empty())
		nplxMessageBox(Strings::get()["NO_GIT"].c_str(), PLUGIN_NAME, MB_OK);

	return gitFileContent;
}


// NPLX: the version of the git command (upstream: of libgit2)
std::wstring GetLibGit2Ver()
{
	static std::wstring version;
	static bool tried = false;

	if (!tried)
	{
		tried = true;

		QByteArray out;
		if (runGit(QString(), { QStringLiteral("--version") }, out))
			version = QString::fromUtf8(out).trimmed().remove(QStringLiteral("git version ")).toStdWString();
	}

	return version;
}


std::wstring GetSQLite3Ver()
{
	if (!sqlite().loaded)
		return {};

	const char* sqlite3Ver = sqlite().libversion();

	return MBtoWC(sqlite3Ver, static_cast<int>(strlen(sqlite3Ver)));
}
