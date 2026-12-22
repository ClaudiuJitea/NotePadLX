// NppCrypt for NotePadLX: shared helpers of the Qt dialogs and the plugin. GPL-2.0-or-later, like upstream.
// NPLX: upstream's help controls (ctl_help: an icon with a balloon tooltip that opens a URL) are "?"/"!" tool buttons
// NPLX: with a tooltip; the page opens only when the user clicks one.
// NPLX: copyToClipboard sets plain text through QClipboard (no "MSDEVColumnSelect"/length formats on Linux).
#include "Common.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QLineEdit>
#include <QMessageBox>
#include <QToolButton>
#include <QUrl>

#include "NplxPluginKit.h"
#include "Scintilla.h"
#include "help.h"

namespace nppc
{

QWidget* mainWindow()
{
	return static_cast<QWidget*>(nplx::host().data()._nppHandle);
}

void info(QWidget* parent, const char* msg, const char* url, const char* urlCaption)
{
	QMessageBox box(QMessageBox::Information, QStringLiteral("nppcrypt"), q(msg), QMessageBox::Ok, parent);
	box.setObjectName(QStringLiteral("NppCryptMessage"));
	if (url && *url)
	{
		box.setTextFormat(Qt::RichText);
		box.setText(q(msg).toHtmlEscaped() + QStringLiteral("<br><br><a href=\"%1\">%2</a>")
			.arg(q(url).toHtmlEscaped(), q(urlCaption && *urlCaption ? urlCaption : "more information").toHtmlEscaped()));
		box.setTextInteractionFlags(Qt::TextBrowserInteraction);
	}
	box.exec();
}

void error(QWidget* parent, const char* msg)
{
	QMessageBox box(QMessageBox::Critical, QStringLiteral("nppcrypt::error"), q(msg), QMessageBox::Ok, parent);
	box.setObjectName(QStringLiteral("NppCryptMessage"));
	box.exec();
}

bool isCurrent8Bit()
{
	auto& h = nplx::host();
	const LRESULT id = h.npp(NPPM_GETCURRENTBUFFERID);
	const LRESULT enc = h.npp(NPPM_GETBUFFERENCODING, static_cast<WPARAM>(id));
	// uni8Bit, uniUTF8, uniCookie
	return enc == 0 || enc == 1 || enc == 4;
}

bool getSelection(std::string& data, size_t* start)
{
	auto& h = nplx::host();
	const auto selStart = static_cast<size_t>(h.sci(SCI_GETSELECTIONSTART));
	const auto selEnd = static_cast<size_t>(h.sci(SCI_GETSELECTIONEND));
	if (start)
		*start = selStart;
	data.clear();
	if (selEnd <= selStart)
		return false;
	data = h.textRange(static_cast<Sci_Position>(selStart), static_cast<Sci_Position>(selEnd));
	return !data.empty();
}

void replaceSelection(const char* s, size_t len)
{
	auto& h = nplx::host();
	const LRESULT selStart = h.sci(SCI_GETSELECTIONSTART);
	h.sci(SCI_BEGINUNDOACTION);
	h.sci(SCI_TARGETFROMSELECTION);
	h.sci(SCI_REPLACETARGET, len, reinterpret_cast<LPARAM>(s));
	h.sci(SCI_SETSEL, static_cast<WPARAM>(selStart), selStart + static_cast<LPARAM>(len));
	h.sci(SCI_ENDUNDOACTION);
}

void copyToClipboard(const char* s, size_t len)
{
	QGuiApplication::clipboard()->setText(QString::fromUtf8(s, static_cast<qsizetype>(len)));
}

void setupInputEncodingSelect(QComboBox* combo)
{
	combo->addItems({QStringLiteral("utf8"), QStringLiteral("base16"), QStringLiteral("base32"), QStringLiteral("base64")});
	combo->setCurrentIndex(0);
}

void getText(const QLineEdit* edit, nppcrypt::secure_string& s)
{
	const QByteArray utf8 = edit->text().toUtf8();
	s.assign(utf8.constData(), static_cast<size_t>(utf8.size()));
}

void setText(QLineEdit* edit, const nppcrypt::secure_string& s)
{
	edit->setText(QString::fromUtf8(s.c_str(), static_cast<qsizetype>(s.size())));
}

void markInvalid(QLineEdit* edit, bool invalid)
{
	edit->setStyleSheet(invalid ? QStringLiteral("QLineEdit { background: #ff6060; color: black; }") : QString());
	edit->setProperty("invalid", invalid);
}

HelpButton::HelpButton(QWidget* parent) : QToolButton(parent)
{
	setAutoRaise(true);
	setText(QStringLiteral("?"));
	setFocusPolicy(Qt::NoFocus);
	connect(this, &QToolButton::clicked, this, [this] {
		if (!url.isEmpty())
			QDesktopServices::openUrl(QUrl(url));
	});
}

HelpButton* helpButton(QWidget* parent, const char* name)
{
	auto* b = new HelpButton(parent);
	b->setObjectName(q(name));
	return b;
}

void helpSet(HelpButton* b, const char* tooltip, const char* url, bool warning)
{
	if (tooltip)
		b->setToolTip(q(tooltip));
	if (url)
		b->url = q(url);
	b->setText(warning ? QStringLiteral("!") : QStringLiteral("?"));
	b->setStyleSheet(warning ? QStringLiteral("QToolButton { color: #d02020; font-weight: bold; }") : QString());
	b->setProperty("warning", warning);
}

void helpShow(HelpButton* b, bool visible)
{
	b->setVisible(visible);
}

} // namespace nppc

// upstream's help::windows conversions, used by preferences.cpp
namespace help::windows
{
void wchar_to_utf8(const wchar_t* i, int i_len, std::string& o)
{
	o = nplx::narrow(i_len < 0 ? std::wstring(i) : std::wstring(i, static_cast<size_t>(i_len)));
}

void utf8_to_wchar(const char* i, int i_len, std::wstring& o)
{
	o = nplx::widen(i_len < 0 ? std::string(i) : std::string(i, static_cast<size_t>(i_len)));
}
} // namespace help::windows
