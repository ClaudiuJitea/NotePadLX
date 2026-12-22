// This file is part of the NotePadLX port of ComparePlus (GPL-3.0-or-later).
// NPLX: the ComparePlus dialogs in Qt (upstream: Win32 dialog resources of Compare.rc), with upstream's controls,
// their rules and their localization keys. Each dialog is modal on NotePadLX's window; doDialog returns IDOK or
// IDCANCEL as upstream's.

#pragma once

#include <string>

#include "compat.h"
#include "UserSettings.h"


class CompareOptionsDialog
{
public:
	UINT doDialog(UserSettings* settings);
};


class VisualFiltersDialog
{
public:
	UINT doDialog(UserSettings* settings);
};


class SettingsDialog
{
public:
	UINT doDialog(UserSettings* settings);
};


class GitCommitDialog
{
public:
	UINT doDialog(std::string& commit);
};


class AboutDialog
{
public:
	AboutDialog(const std::wstring& libGit2Ver, const std::wstring& sqlite3Ver) :
		_libGit2Ver(libGit2Ver), _sqlite3Ver(sqlite3Ver) {}

	UINT doDialog();

private:
	std::wstring _libGit2Ver;
	std::wstring _sqlite3Ver;
};
