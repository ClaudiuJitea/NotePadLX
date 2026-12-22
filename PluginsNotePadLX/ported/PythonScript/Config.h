// PythonScriptStartup.cnf and the configuration dialog. GPL v2 or later.
#pragma once
#include <map>
#include <string>
#include <vector>

class QWidget;

namespace pyscr
{
struct Config
{
	struct ToolbarItem
	{
		std::string script;
		std::string icon;
	};
	std::vector<std::string> menuItems;     // full paths of scripts
	std::vector<ToolbarItem> toolbarItems;
	std::map<std::string, std::string> settings;

	std::string pluginDir;
	std::string dir;          // <plugins' configuration>/PythonScript
	std::string userScripts;  // dir/scripts
	std::string machineScripts;

	void load();
	bool save() const;
	std::string get(const std::string& name) const;
	bool flag(const std::string& name) const { return get(name) == "1"; }
	int colour(const std::string& name) const; // 0xBBGGRR, -1: the default

private:
	std::string file() const;
	std::string shortPath(const std::string& path) const;
	std::string fullPath(const std::string& path) const;
};
Config& config();

bool showConfiguration(QWidget* parent); // true: saved
}
