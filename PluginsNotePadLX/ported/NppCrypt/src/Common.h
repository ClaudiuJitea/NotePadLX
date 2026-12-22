// NppCrypt for NotePadLX: what the Qt dialogs and the plugin share (the parts of upstream's help.h, messagebox.h and
// modaldialog.h that are not Win32). GPL-2.0-or-later, like upstream.
#pragma once

#include <string>

#include <QString>
#include <QToolButton>

#include "crypt.h"

class QComboBox;
class QLineEdit;
class QWidget;

namespace nppc
{

// the main window, parent of the dialogs
QWidget* mainWindow();

// upstream's msgbox::info (with an optional "more information" link) and msgbox::error
void info(QWidget* parent, const char* msg, const char* url = nullptr, const char* urlCaption = nullptr);
void error(QWidget* parent, const char* msg);

// the current document
bool isCurrent8Bit();
// the selection's bytes; false when nothing is selected
bool getSelection(std::string& data, size_t* start = nullptr);
void replaceSelection(const char* s, size_t len);
void copyToClipboard(const char* s, size_t len);

// upstream's setupInputEncodingSelect: utf8, base16, base32, base64 (the index is a nppcrypt::Encoding)
void setupInputEncodingSelect(QComboBox* combo);
// the text of an edit as a secure string, and the reverse
void getText(const QLineEdit* edit, nppcrypt::secure_string& s);
void setText(QLineEdit* edit, const nppcrypt::secure_string& s);
// the red background upstream gives to invalid input
void markInvalid(QLineEdit* edit, bool invalid);

// a "?" (or "!" for a warning) button with a tooltip that opens a help page when clicked
class HelpButton : public QToolButton
{
public:
	explicit HelpButton(QWidget* parent);
	QString url;
};
HelpButton* helpButton(QWidget* parent, const char* name);
void helpSet(HelpButton* b, const char* tooltip, const char* url, bool warning = false);
void helpShow(HelpButton* b, bool visible);

inline QString q(const char* s) { return QString::fromUtf8(s ? s : ""); }

} // namespace nppc
