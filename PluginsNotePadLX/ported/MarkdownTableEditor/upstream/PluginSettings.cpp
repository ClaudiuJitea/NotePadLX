// NotePadLX: upstream's PluginSettings.cpp on nplx::Settings in place of GetPrivateProfileInt /
// WritePrivateProfileString (the same file, sections and keys)
#include "PluginSettings.h"

#include "NplxPluginKit.h"

#include <QDir>
#include <QFileInfo>
#include <QString>

#include <tuple>
#include <vector>

namespace MarkdownTablePlugin
{
namespace
{
// the ini of `path` (upstream gets the full path of MarkdownTableEditor.ini)
nplx::Settings settingsFor(const std::wstring &path)
{
	nplx::Settings settings(QFileInfo(QString::fromStdWString(path)).completeBaseName().toStdString());
	settings.load();
	return settings;
}

int profileInt(const std::wstring &path, const char *section, const char *key)
{
	if (path.empty())
		return 0;
	return QString::fromStdString(settingsFor(path).get(section, key, "0")).trimmed().toInt();
}

bool writeProfile(const std::wstring &path, const std::vector<std::tuple<const char *, const char *, const char *>> &values)
{
	if (path.empty())
		return false;
	nplx::Settings settings = settingsFor(path);
	for (const auto &[section, key, value] : values)
		settings.set(section, key, value);
	return settings.save();
}
}

bool PluginSettings::wordWrapAutoFitWarningSuppressed(const std::wstring &path)
{
	if (!warningLoaded_ && !path.empty())
	{
		warningSuppressed_ = profileInt(path, "Warnings", "HideWordWrapAutoFitWarning") != 0;
		warningLoaded_ = true;
	}
	return warningSuppressed_;
}

void PluginSettings::setWordWrapAutoFitWarningSuppressed(const std::wstring &path, bool suppressed)
{
	warningSuppressed_ = suppressed;
	warningLoaded_ = true;
	if (!path.empty())
		writeProfile(path, {{"Warnings", "HideWordWrapAutoFitWarning", suppressed ? "1" : "0"}});
}

bool PluginSettings::autoFitEnabled(const std::wstring &path) const
{
	return !path.empty() && profileInt(path, "AutoFormat", "AutoFit") != 0;
}

bool PluginSettings::autoAlignEnabled(const std::wstring &path) const
{
	return !path.empty() && profileInt(path, "AutoFormat", "AutoAlign") != 0;
}

bool PluginSettings::setAutoFormatEnabled(const std::wstring &path, bool autoFit, bool autoAlign)
{
	if (path.empty())
		return false;
	if (path.find_last_of(L"/") == std::wstring::npos)
		return false; // Require the absolute path provided by Notepad++.
	return writeProfile(path, {{"AutoFormat", "AutoFit", autoFit ? "1" : "0"}, {"AutoFormat", "AutoAlign", autoAlign ? "1" : "0"}});
}

// NPLX: no nativeLang.xml of Notepad++ to read; NPPM_GETNATIVELANGFILENAME gives the language
std::string nativeLangFileNameFromDisk()
{
	return std::string();
}
}
