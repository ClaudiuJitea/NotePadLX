// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NPLX: the dialogs of upstream's Dialogs.h, in Qt, with the same entry points (a QWidget parent, no HINSTANCE).

#pragma once

#include <string>

class QWidget;

namespace npps3 {

// Modal profile management dialog (list + editor + connection test).
// Returns true when the user double-clicked a profile to connect to it.
bool ShowProfilesDialog(QWidget* parent, std::string* connectProfileId);

// Modal general-settings dialog (UI language, local cache policy).
void ShowSettingsDialog(QWidget* parent);

struct UploadDialogResult
{
    std::string profileId;
    std::string bucket;
    std::string key;
    std::string contentType;
};

bool ShowUploadDialog(QWidget* parent, const std::wstring& fileName, UploadDialogResult& out);

// Generic one-line text prompt. Returns false on cancel/empty.
bool ShowInputDialog(QWidget* parent, const wchar_t* title, const wchar_t* label, std::wstring& value);

// Folder chooser used by "download folder". Returns false on cancel.
bool ShowFolderPicker(QWidget* parent, const wchar_t* title, std::wstring& path);

enum class ConflictChoice { Overwrite, DownloadRemote, Cancel };

// Save-time conflict prompt. remoteGone: the object vanished remotely.
ConflictChoice ShowConflictDialog(QWidget* parent, const std::wstring& key, bool remoteGone);

} // namespace npps3
