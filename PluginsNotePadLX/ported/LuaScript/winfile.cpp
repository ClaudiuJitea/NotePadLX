// NPLX: a POSIX "winfile" module for the LuaScript port. GPL v2 or later.
//
// Upstream's luawinfile/winfile.c gave scripts UTF-8 file names on Windows (where the C library's are ANSI). On Linux
// file names are UTF-8 already: here the same functions are the POSIX calls, or Lua's own io / os functions, so that
// scripts written for it keep working.

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "lua.hpp"

namespace
{
int pushResult(lua_State *L, bool ok, const char *what) {
	if (ok) {
		lua_pushboolean(L, 1);
		return 1;
	}
	const int err = errno;
	lua_pushnil(L);
	lua_pushfstring(L, "%s: %s", what, std::strerror(err));
	lua_pushinteger(L, err);
	return 3;
}

// calls <library>.<name> with this function's arguments
int forward(lua_State *L, const char *library, const char *name) {
	const int nargs = lua_gettop(L);
	if (library) {
		lua_getglobal(L, library);
		lua_getfield(L, -1, name);
		lua_remove(L, -2);
	}
	else {
		lua_getglobal(L, name);
	}
	lua_insert(L, 1);
	lua_call(L, nargs, LUA_MULTRET);
	return lua_gettop(L);
}

int lshortname(lua_State *L) {
	lua_pushstring(L, luaL_checkstring(L, 1)); // no short (8.3) names here
	return 1;
}

int dirIter(lua_State *L) {
	const lua_Integer n = lua_tointeger(L, lua_upvalueindex(2));
	lua_rawgeti(L, lua_upvalueindex(1), n);
	lua_pushinteger(L, n + 1);
	lua_replace(L, lua_upvalueindex(2));
	return 1; // nil after the last name
}

// an iterator over the names in a folder, "." and ".." included (as FindFirstFile)
int ldir(lua_State *L) {
	const char *path = luaL_checkstring(L, 1);
	DIR *d = opendir(path);
	if (!d) {
		if (errno == ENOENT) {
			lua_newtable(L);
		}
		else {
			return luaL_error(L, "%s: %s", path, std::strerror(errno));
		}
	}
	else {
		lua_newtable(L);
		lua_Integer i = 1;
		while (dirent *e = readdir(d)) {
			lua_pushstring(L, e->d_name);
			lua_rawseti(L, -2, i++);
		}
		closedir(d);
	}
	lua_pushinteger(L, 1);
	lua_pushcclosure(L, dirIter, 2);
	return 1;
}

int lpersonaldir(lua_State *L) {
	const char *home = std::getenv("HOME");
	lua_pushstring(L, home ? home : "");
	return 1;
}

int lcurrentdir(lua_State *L) {
	std::vector<char> buffer(4096);
	if (!getcwd(buffer.data(), buffer.size()))
		return pushResult(L, false, "currentdir");
	lua_pushstring(L, buffer.data());
	return 1;
}

int lchdir(lua_State *L) {
	const char *path = luaL_checkstring(L, 1);
	return pushResult(L, chdir(path) == 0, path);
}

// touch(path [, access time [, modification time]]): the file's times, now by default
int ltouch(lua_State *L) {
	const char *path = luaL_checkstring(L, 1);
	if (lua_isnoneornil(L, 2))
		return pushResult(L, utime(path, nullptr) == 0, path);
	utimbuf times;
	times.actime = static_cast<time_t>(luaL_checkinteger(L, 2));
	times.modtime = static_cast<time_t>(luaL_optinteger(L, 3, times.actime));
	return pushResult(L, utime(path, &times) == 0, path);
}

int lmkdir(lua_State *L) {
	const char *path = luaL_checkstring(L, 1);
	return pushResult(L, mkdir(path, 0777) == 0, path);
}

int lrmdir(lua_State *L) {
	const char *path = luaL_checkstring(L, 1);
	return pushResult(L, rmdir(path) == 0, path);
}

int lremove(lua_State *L) {
	const char *path = luaL_checkstring(L, 1);
	return pushResult(L, std::remove(path) == 0, path);
}

int lrename(lua_State *L) {
	const char *from = luaL_checkstring(L, 1);
	const char *to = luaL_checkstring(L, 2);
	return pushResult(L, std::rename(from, to) == 0, from);
}

const char *modeName(mode_t mode) {
	if (S_ISREG(mode)) return "file";
	if (S_ISDIR(mode)) return "directory";
	if (S_ISLNK(mode)) return "link";
	if (S_ISSOCK(mode)) return "socket";
	if (S_ISFIFO(mode)) return "named pipe";
	if (S_ISCHR(mode)) return "char device";
	if (S_ISBLK(mode)) return "block device";
	return "other";
}

std::string permissions(mode_t mode) {
	std::string p = "---------";
	const char flags[] = "rwxrwxrwx";
	for (int i = 0; i < 9; ++i)
		if (mode & (1 << (8 - i)))
			p[i] = flags[i];
	return p;
}

// attributes(path [, name]): as LuaFileSystem's
int lattributes(lua_State *L) {
	const char *path = luaL_checkstring(L, 1);
	struct stat st;
	if (stat(path, &st) != 0)
		return pushResult(L, false, path);
	struct Field {
		const char *name;
		void (*push)(lua_State *, const struct stat &);
	};
	static const Field fields[] = {
		{ "mode", [](lua_State *l, const struct stat &s) { lua_pushstring(l, modeName(s.st_mode)); } },
		{ "dev", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_dev)); } },
		{ "ino", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_ino)); } },
		{ "nlink", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_nlink)); } },
		{ "uid", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_uid)); } },
		{ "gid", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_gid)); } },
		{ "rdev", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_rdev)); } },
		{ "access", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_atime)); } },
		{ "modification", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_mtime)); } },
		{ "change", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_ctime)); } },
		{ "size", [](lua_State *l, const struct stat &s) { lua_pushinteger(l, static_cast<lua_Integer>(s.st_size)); } },
		{ "permissions", [](lua_State *l, const struct stat &s) { lua_pushstring(l, permissions(s.st_mode).c_str()); } },
	};
	if (lua_isstring(L, 2)) {
		const char *name = lua_tostring(L, 2);
		for (const Field &f : fields)
			if (std::strcmp(f.name, name) == 0) {
				f.push(L, st);
				return 1;
			}
		return luaL_argerror(L, 2, "invalid attribute name");
	}
	if (lua_istable(L, 2))
		lua_settop(L, 2);
	else
		lua_newtable(L);
	for (const Field &f : fields) {
		f.push(L, st);
		lua_setfield(L, -2, f.name);
	}
	return 1;
}

int lloadfile(lua_State *L) { return forward(L, nullptr, "loadfile"); }
int ldofile(lua_State *L) { return forward(L, nullptr, "dofile"); }
int lopen(lua_State *L) { return forward(L, "io", "open"); }
int lpopen(lua_State *L) { return forward(L, "io", "popen"); }
int lexecute(lua_State *L) { return forward(L, "os", "execute"); }
int lgetenv(lua_State *L) { return forward(L, "os", "getenv"); }

int ldrives(lua_State *L) {
	lua_newtable(L);
	lua_pushliteral(L, "/");
	lua_rawseti(L, -2, 1);
	return 1;
}
}

int luaopen_winfile(lua_State *L) {
	const luaL_Reg l[] = {
		{ "shortname", lshortname },
		{ "personaldir", lpersonaldir },
		{ "dir", ldir },
		{ "currentdir", lcurrentdir },
		{ "chdir", lchdir },
		{ "touch", ltouch },
		{ "mkdir", lmkdir },
		{ "rmdir", lrmdir },
		{ "attributes", lattributes },
		{ "remove", lremove },
		{ "rename", lrename },
		{ "loadfile", lloadfile },
		{ "dofile", ldofile },
		{ "open", lopen },
		{ "execute", lexecute },
		{ "getenv", lgetenv },
		{ "popen", lpopen },
		{ "drives", ldrives },
		{ nullptr, nullptr },
	};
	luaL_newlib(L, l);
	return 1;
}
