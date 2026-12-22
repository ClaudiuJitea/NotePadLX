// NppFTP for NotePadLX: the dialogs. GPL v3 or later.

#pragma once

#include "Profile.h"

class QWidget;

namespace nppftp
{
// a line of text; false on Cancel
bool askText(QWidget* parent, const QString& title, const QString& comment, QString& value, bool password = false);
void showGlobalSettings(QWidget* parent, Settings& settings);
// the profiles with their list, or only one; changed() after every change that the tree shows
void showProfiles(QWidget* parent, Settings& settings, const ProfilePtr& single, const std::function<void()>& changed);
}
