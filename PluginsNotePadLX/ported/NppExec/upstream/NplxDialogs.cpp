// This file is part of the NotePadLX port of NppExec (GPL-3.0-or-later).
// Copyright (C) 2006-2026 DV <dvv81 (at) ukr (dot) net>, port by the NotePadLX authors.
//
// NPLX: Qt versions of NppExec's dialogs: Execute (with the script name box), Advanced Options,
// Console Filters, Console Encoding, InputBox and Help/About. They keep upstream's behaviour and
// write the same options; their Win32 originals were DlgDoExec.cpp, DlgAdvancedOptions.cpp,
// DlgConsoleOutputFilter.cpp, DlgConsoleEncoding.cpp, DlgInputBox.cpp and DlgHelpAbout.cpp.
// NPLX: ANSI and OEM console encodings are the system locale's (the choice "UTF-8" is the default).

#include "NppExec.h"
#include "NplxPluginKit.h"
#include "DlgAdvancedOptions.h"
#include "DlgConsole.h"
#include "DlgConsoleEncoding.h"
#include "DlgConsoleOutputFilter.h"
#include "DlgDoExec.h"
#include "DlgHelpAbout.h"
#include "DlgInputBox.h"
#include "CPopupListBox.h"
#include "cpp/StrSplitT.h"
#include "c_base/str2int.h"
#include "c_base/str_func.h"

#include "nplx_qt.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <array>
#include <functional>


extern COLORREF g_colorTextNorm;
extern COLORREF g_colorTextErr;
extern COLORREF g_colorTextMsg;
extern COLORREF g_colorBkgnd;
extern TCHAR EXECUTE_DLG_TITLE[];
extern const TCHAR MACRO_INPUT[];
extern TCHAR SCRIPTFILE_TEMP[];
extern TCHAR SCRIPTFILE_SAVED[];
extern TCHAR CMDHISTORY_FILENAME[];

const TCHAR* const cszUserMenuItemSep = _T(" :: ");
const TCHAR* const cszUserMenuSeparator = _T("---- <menu separator> ----");
extern const TCHAR TEMP_SCRIPT_NAME[] = _T(" <temporary script>");

CConsoleOutputFilterDlg ConsoleOutputFilterDlg;
CConsoleEncodingDlg ConsoleEncodingDlg;
CInputBoxDlg InputBoxDlg;


// ===== helpers =====

QFont fontFromLogFont(const LOGFONTW& lf)
{
	QFont f(QString::fromWCharArray(lf.lfFaceName));
	int px = lf.lfHeight < 0 ? -lf.lfHeight : lf.lfHeight;
	if (px == 0)
		px = 15;
	f.setPointSizeF(px * 72.0 / 96.0);
	f.setBold(lf.lfWeight >= FW_BOLD);
	f.setItalic(lf.lfItalic != 0);
	f.setUnderline(lf.lfUnderline != 0);
	f.setStyleHint(QFont::TypeWriter);
	return f;
}


LOGFONTW logFontFromFont(const QFont& font)
{
	LOGFONTW lf {};
	const double pt = font.pointSizeF() > 0 ? font.pointSizeF() : 10.0;
	lf.lfHeight = -static_cast<LONG>(pt * 96.0 / 72.0 + 0.5);
	lf.lfWeight = font.bold() ? FW_BOLD : FW_NORMAL;
	lf.lfItalic = font.italic() ? 1 : 0;
	lf.lfUnderline = font.underline() ? 1 : 0;
	lf.lfCharSet = DEFAULT_CHARSET;
	const std::wstring face = font.family().toStdWString();
	wcsncpy_s(lf.lfFaceName, LF_FACESIZE, face.c_str(), _TRUNCATE);
	return lf;
}


QWidget* nplxDialogParent()
{
	if (QWidget* w = QApplication::activeModalWidget())
		return w;
	if (QWidget* w = QApplication::activeWindow())
		return w;
	for (QWidget* w : QApplication::topLevelWidgets())
	{
		if (w->inherits("QMainWindow"))
			return w;
	}
	return nullptr;
}


namespace
{

// a button that shows a colour and picks another one
class ColorButton : public QPushButton
{
public:
	explicit ColorButton(QWidget* parent) : QPushButton(parent)
	{
		setFixedSize(64, 22);
		connect(this, &QPushButton::clicked, this, [this] {
			const QColor c = QColorDialog::getColor(m_color, this, QStringLiteral("NppExec"));
			if (c.isValid())
				setColor(c);
		});
	}

	void setColor(const QColor& c)
	{
		m_color = c;
		setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: 1px solid palette(mid); }")
				.arg(c.name()));
		setToolTip(QStringLiteral("#%1%2%3")
				.arg(c.red(), 2, 16, QLatin1Char('0'))
				.arg(c.green(), 2, 16, QLatin1Char('0'))
				.arg(c.blue(), 2, 16, QLatin1Char('0')).toUpper());
	}

	QColor color() const { return m_color; }

private:
	QColor m_color {Qt::black};
};


QComboBox* newDropList(QWidget* parent, const char* name)
{
	auto* cb = new QComboBox(parent);
	cb->setObjectName(QLatin1String(name));
	return cb;
}


// a combo box that refills its list (from the other boxes and the history) when it opens
class HistoryCombo : public QComboBox
{
public:
	std::function<void()> beforePopup;

	explicit HistoryCombo(QWidget* parent) : QComboBox(parent)
	{
		setEditable(true);
		setInsertPolicy(QComboBox::NoInsert);
		lineEdit()->setMaxLength(WARN_MASK_SIZE - 24);
		setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		setMinimumContentsLength(28);
	}

	void showPopup() override
	{
		if (beforePopup)
			beforePopup();
		QComboBox::showPopup();
	}
};


// removes from History the values the options hold (they are shown by the boxes themselves)
void updateHistoryContent(unsigned int opt_id, int items, CListT<tstr>& History)
{
	const CStaticOptionsManager& Options = Runtime::GetNppExec().GetOptions();
	int len;
	for (int i = 0; i < items; i++)
	{
		const TCHAR* cszText = Options.GetStr(opt_id + i, &len);
		if (len > 0 && History.GetCount() > 0)
		{
			tstr S = cszText;
			CListItemT<tstr>* p = History.FindExact(S);
			while (p)
			{
				History.Delete(p);
				p = History.FindExact(S);
			}
		}
	}
}


// as upstream's updateComboBoxContent: index < 0 moves the boxes' values to the history's top
void updateComboBoxContent(const std::vector<HistoryCombo*>& cb, int index, CListT<tstr>& History)
{
	const int items = static_cast<int>(cb.size());

	if (index < 0)
	{
		for (int k = items - 1; k >= 0; --k)
		{
			const QString text = cb[k]->currentText();
			if (text.isEmpty())
				continue;
			tstr S = ts(text);
			CListItemT<tstr>* p = History.FindExact(S);
			while (p)
			{
				History.Delete(p);
				p = History.FindExact(S);
			}
			History.InsertFirst(S);
		}
		return;
	}

	HistoryCombo* box = cb[index];
	const QString text = box->currentText();
	const int selStart = box->lineEdit()->selectionStart();
	const int selLength = box->lineEdit()->selectedText().size();
	const int cursor = box->lineEdit()->cursorPosition();

	const QSignalBlocker blocker(box);
	box->clear();

	for (int i = 0; i < items; i++)
	{
		const QString t = (i == index) ? text : cb[i]->currentText();
		if (!t.isEmpty() && box->findText(t, Qt::MatchFixedString | Qt::MatchCaseSensitive) < 0)
			box->addItem(t);
	}

	for (const CListItemT<tstr>* p = History.GetFirst(); p; p = p->GetNext())
	{
		const QString t = qs(p->GetItem());
		if (box->findText(t, Qt::MatchFixedString | Qt::MatchCaseSensitive) < 0)
			box->addItem(t);
	}

	if (box->count() <= 0)
		box->addItem(text);

	const int i = box->findText(text, Qt::MatchFixedString | Qt::MatchCaseSensitive);
	if (i >= 0)
		box->setCurrentIndex(i);
	box->setEditText(text);
	if (selLength > 0)
		box->lineEdit()->setSelection(selStart, selLength);
	else
		box->lineEdit()->setCursorPosition(cursor);
}


QLabel* newHelpLabel(QWidget* parent, const QString& text)
{
	auto* l = new QLabel(text, parent);
	l->setWordWrap(true);
	l->setFrameShape(QFrame::StyledPanel);
	l->setAlignment(Qt::AlignLeft | Qt::AlignTop);
	l->setMargin(4);
	l->setTextInteractionFlags(Qt::TextSelectableByMouse);
	return l;
}

} // anonymous namespace


// ===== Console Encoding =====

const TCHAR* CConsoleEncodingDlg::szEncNames[ENC_TOTAL] =
{
	_T("ANSI"),
	_T("OEM"),
	_T("UTF8")
};


CConsoleEncodingDlg::CConsoleEncodingDlg() : m_enc_opt(0)
{
}


INT_PTR CConsoleEncodingDlg::Run()
{
	QDialog dlg(nplxDialogParent());
	dlg.setObjectName(QStringLiteral("NppExecConsoleEncoding"));
	dlg.setWindowTitle(QStringLiteral("Console Output/Input encoding"));

	static const char* const names[ENC_TOTAL] = {"System locale (ANSI)", "System locale (OEM)", "UTF-8"};

	auto* outBox = new QGroupBox(QStringLiteral("Console Output is..."), &dlg);
	auto* inBox = new QGroupBox(QStringLiteral("Console Input is..."), &dlg);
	auto* outLayout = new QVBoxLayout(outBox);
	auto* inLayout = new QVBoxLayout(inBox);
	QRadioButton* out[ENC_TOTAL];
	QRadioButton* in[ENC_TOTAL];
	for (int i = 0; i < ENC_TOTAL; i++)
	{
		out[i] = new QRadioButton(QLatin1String(names[i]), outBox);
		out[i]->setObjectName(QStringLiteral("output%1").arg(i));
		outLayout->addWidget(out[i]);
		in[i] = new QRadioButton(QLatin1String(names[i]), inBox);
		in[i]->setObjectName(QStringLiteral("input%1").arg(i));
		inLayout->addWidget(in[i]);
	}

	auto* same = new QCheckBox(QStringLiteral("Console Input is the same as Output"), &dlg);
	same->setObjectName(QStringLiteral("inputAsOutput"));

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

	auto* grid = new QGridLayout(&dlg);
	grid->addWidget(outBox, 0, 0);
	grid->addWidget(inBox, 0, 1);
	grid->addWidget(same, 1, 0, 1, 2);
	grid->addWidget(buttons, 2, 0, 1, 2);

	const unsigned int outEnc = getEnc(m_enc_opt & 0x0F);
	unsigned int inEnc = getEnc((m_enc_opt & 0xF0) / 0x10);
	if (m_enc_opt & 0x0100)
		inEnc = outEnc;
	same->setChecked(m_enc_opt & 0x0100);
	out[outEnc]->setChecked(true);
	in[inEnc]->setChecked(true);

	auto updateUI = [&] {
		const bool asOutput = same->isChecked();
		for (int i = 0; i < ENC_TOTAL; i++)
		{
			in[i]->setEnabled(!asOutput);
			if (asOutput && out[i]->isChecked())
				in[i]->setChecked(true);
		}
	};
	QObject::connect(same, &QCheckBox::toggled, &dlg, updateUI);
	for (int i = 0; i < ENC_TOTAL; i++)
		QObject::connect(out[i], &QRadioButton::toggled, &dlg, updateUI);
	updateUI();

	if (dlg.exec() != QDialog::Accepted)
		return 0;

	unsigned int o = ENC_ANSI;
	unsigned int n = ENC_ANSI;
	for (int i = 0; i < ENC_TOTAL; i++)
	{
		if (out[i]->isChecked())
			o = static_cast<unsigned int>(i);
		if (in[i]->isChecked())
			n = static_cast<unsigned int>(i);
	}
	if (same->isChecked())
		n = o;

	m_enc_opt = o | (n * 0x10);
	if (same->isChecked())
		m_enc_opt |= 0x0100;
	return 1;
}


unsigned int CConsoleEncodingDlg::defaultEncodingOption()
{
	// NPLX: UTF-8 (upstream: OEM, the encoding of Windows consoles)
	return ENC_UTF8 + (ENC_UTF8 * 0x10);
}


unsigned int CConsoleEncodingDlg::getPseudoConsoleEncoding()
{
	return ENC_UTF8 + (ENC_UTF8 * 0x10);
}


unsigned int CConsoleEncodingDlg::getEnc(unsigned int enc)
{
	switch (enc)
	{
		case ENC_ANSI: return ENC_ANSI;
		case ENC_OEM: return ENC_OEM;
		case ENC_UTF8: return ENC_UTF8;
		default: return ENC_ANSI;
	}
}


unsigned int CConsoleEncodingDlg::getInputEncoding(unsigned int enc_opt)
{
	return getEnc((enc_opt & 0xF0) / 0x10);
}


const TCHAR* CConsoleEncodingDlg::getInputEncodingName(unsigned int enc_opt)
{
	return szEncNames[getInputEncoding(enc_opt)];
}


unsigned int CConsoleEncodingDlg::getOutputEncoding(unsigned int enc_opt)
{
	return getEnc(enc_opt & 0x0F);
}


const TCHAR* CConsoleEncodingDlg::getOutputEncodingName(unsigned int enc_opt)
{
	return szEncNames[getOutputEncoding(enc_opt)];
}


// ===== InputBox =====

CInputBoxDlg::CInputBoxDlg() : m_type(IBT_INPUTBOX)
{
	m_nInputIndex[IBT_INPUTBOX] = -1;
	m_nInputIndex[IBT_EXITPROCESS] = -1;
}


void CInputBoxDlg::OnBtOK(const tstr& value)
{
	m_OutputValue = value;

	CListItemT<tstr>* p = m_InputHistory[m_type].FindExact(m_OutputValue);
	if (p)
	{
		if (p != m_InputHistory[m_type].GetFirst())
		{
			m_InputHistory[m_type].Delete(p);
			m_InputHistory[m_type].InsertFirst(m_OutputValue);
		}
	}
	else
	{
		m_InputHistory[m_type].InsertFirst(m_OutputValue);
		if (m_InputHistory[m_type].GetCount() > HISTORY_ITEMS + 10)
			m_InputHistory[m_type].DeleteLast();
	}
	m_nInputIndex[m_type] = 0;
}


INT_PTR CInputBoxDlg::Run()
{
	QDialog dlg(nplxDialogParent());
	dlg.setObjectName(QStringLiteral("NppExecInputBox"));

	auto* message = new QLabel(&dlg);
	message->setObjectName(QStringLiteral("message"));
	message->setWordWrap(true);
	auto* varName = new QLabel(&dlg);
	varName->setObjectName(QStringLiteral("varName"));
	auto* value = new QComboBox(&dlg);
	value->setObjectName(QStringLiteral("value"));
	value->setEditable(true);
	value->setInsertPolicy(QComboBox::NoInsert);
	value->setMinimumWidth(480);

	auto* line1 = new QFrame(&dlg);
	line1->setFrameShape(QFrame::HLine);
	line1->setFrameShadow(QFrame::Sunken);
	auto* line2 = new QFrame(&dlg);
	line2->setFrameShape(QFrame::HLine);
	line2->setFrameShadow(QFrame::Sunken);

	auto* btOK = new QPushButton(QStringLiteral("OK"), &dlg);
	btOK->setObjectName(QStringLiteral("ok"));
	btOK->setDefault(true);
	auto* btKill = new QPushButton(QStringLiteral("Kill"), &dlg);
	btKill->setObjectName(QStringLiteral("kill"));
	auto* btCancel = new QPushButton(QStringLiteral("Cancel"), &dlg);
	btCancel->setObjectName(QStringLiteral("cancel"));

	auto* row = new QHBoxLayout;
	row->addWidget(varName);
	row->addWidget(value, 1);

	auto* buttons = new QHBoxLayout;
	buttons->addStretch();
	buttons->addWidget(btOK);
	buttons->addWidget(btKill);
	buttons->addWidget(btCancel);
	buttons->addStretch();

	auto* layout = new QVBoxLayout(&dlg);
	layout->addWidget(message);
	layout->addWidget(line1);
	layout->addLayout(row);
	layout->addWidget(line2);
	layout->addLayout(buttons);

	unsigned int timeout = 0;
	tstr initialValue;
	bool hasInitialValue = false;

	CStrT<TCHAR> m = m_InputMessage;
	CStrSplitT<TCHAR> msg;
	if (msg.SplitAsArgs(m, _T(':'), 2) == 2)
	{
		message->setText(qs(msg.GetArg(0)));
		initialValue = msg.GetArg(1);
		hasInitialValue = true;
		if (m_type == IBT_INPUTBOX)
		{
			CStrSplitT<TCHAR> valueSpecs;
			const int n = valueSpecs.SplitAsArgs(initialValue, _T(':'), 3);
			if (n >= 2)
			{
				m_InputVarName = valueSpecs.GetArg(0);
				NppExecHelpers::StrUnquoteEx(m_InputVarName);
				if (m_InputVarName.IsEmpty())
				{
					m_InputVarName = MACRO_INPUT;
					m_InputVarName += _T(" =");
				}
				initialValue = valueSpecs.GetArg(1);
				if (n == 3)
					timeout = c_base::_tstr2uint(valueSpecs.GetArg(2).c_str());
			}
		}
	}
	else
	{
		NppExecHelpers::StrUnquoteEx(m_InputMessage);
		message->setText(qs(m_InputMessage));
	}
	varName->setText(qs(m_InputVarName));

	for (CListItemT<tstr>* p = m_InputHistory[m_type].GetFirst(); p; p = p->GetNext())
		value->addItem(qs(p->GetItem()));

	if (hasInitialValue)
		m_nInputIndex[m_type] = value->findText(qs(initialValue), Qt::MatchFixedString);
	if (m_nInputIndex[m_type] >= 0 && m_nInputIndex[m_type] < value->count())
		value->setCurrentIndex(m_nInputIndex[m_type]);
	if (hasInitialValue)
		value->setEditText(qs(initialValue));
	else if (value->count() == 0)
		value->setEditText(QString());

	if (m_type == IBT_INPUTBOX)
	{
		dlg.setWindowTitle(QStringLiteral("NppExec InputBox"));
		btKill->hide();
		btCancel->hide();
		btOK->setText(QStringLiteral("OK"));
	}
	else
	{
		dlg.setWindowTitle(QStringLiteral("NppExec - WARNING - Console process is still running"));
		btOK->setText(QStringLiteral("Send"));
	}

	INT_PTR result = RET_CANCEL;
	QObject::connect(btOK, &QPushButton::clicked, &dlg, [&] {
		OnBtOK(ts(value->currentText()));
		result = RET_OK;
		dlg.accept();
	});
	QObject::connect(btKill, &QPushButton::clicked, &dlg, [&] {
		result = RET_KILL;
		dlg.accept();
	});
	QObject::connect(btCancel, &QPushButton::clicked, &dlg, &QDialog::reject);

	// the InputBox's timeout: the caption counts down, then the value is taken
	QTimer timer;
	unsigned int remaining = timeout;
	auto updateCaption = [&] {
		if (m_type != IBT_INPUTBOX)
			return;
		const double secs = remaining / 1000.0;
		const int whole = static_cast<int>(secs);
		if (secs - whole > 0.0505)
			dlg.setWindowTitle(QStringLiteral("NppExec InputBox (%1 seconds remaining)").arg(secs, 0, 'f', 1));
		else
			dlg.setWindowTitle(QStringLiteral("NppExec InputBox (%1 seconds remaining)").arg(whole));
	};
	if (timeout != 0)
	{
		updateCaption();
		QObject::connect(&timer, &QTimer::timeout, &dlg, [&] {
			const unsigned int step = std::min(remaining, 1000u);
			remaining -= step;
			if (remaining == 0)
			{
				timer.stop();
				OnBtOK(ts(value->currentText()));
				result = RET_OK;
				dlg.accept();
				return;
			}
			updateCaption();
			timer.start(static_cast<int>(std::min(remaining, 1000u)));
		});
		timer.setSingleShot(true);
		timer.start(static_cast<int>(std::min(remaining, 1000u)));
	}

	value->setFocus();
	value->lineEdit()->selectAll();
	dlg.exec();
	timer.stop();
	return result;
}


// ===== Help/About =====

INT_PTR RunHelpAboutDlg()
{
	QDialog dlg(nplxDialogParent());
	dlg.setObjectName(QStringLiteral("NppExecHelpAbout"));
	dlg.setWindowTitle(QString::fromStdString(nplx::portedName(NPLX_PORT_FOLDER)) + QStringLiteral(" Help/About"));

	tstr notes =
		_T("Notes:\n")
		_T("- You can execute commands and scripts directly from the Console window.\n")
		_T("- Type HELP in the Console window to see available commands and environment variables. ")
		_T("Commands are case-insensitive.\n\n")
		_T("Additional information:\n")
		_T("- NppExec > Advanced Options... allows tweaking of NppExec.\n")
		_T("- NppExec's config files are located in the plugins' config folder.\n")
		_T("- Temporary script is saved to \"");
	notes += SCRIPTFILE_TEMP;
	notes += _T("\".\n- User scripts are saved to \"");
	notes += SCRIPTFILE_SAVED;
	notes += _T("\".\n- Console commands history is saved to \"");
	notes += CMDHISTORY_FILENAME;
	notes += _T("\".");

	// NPLX: the NotePadLX port's name and page first, then the credit to the original
	const nplx::PortInfo port = NPLX_PORT_INFO;
	auto* title = new QLabel(QStringLiteral("<b>%1</b> ver. %2<br>A NotePadLX port: <a href=\"%3\">%3</a>")
			.arg(QString::fromStdString(nplx::portedName(port.folder)), qs(PLUGIN_CURRENT_VER), QString::fromStdString(nplx::portUrl(port.folder))), &dlg);
	title->setOpenExternalLinks(true);
	title->setAlignment(Qt::AlignCenter);
	auto* copyright = new QLabel(QStringLiteral(
			"Based on NppExec<br>(C)  Dec 2006 - Jun 2026,  Vitaliy Dovgan aka DV &lt;dvv81 @ ukr.net&gt;<br><br>"
			"Thanks to:<br>Don HO for Notepad++,<br>Jens Lorenz for the docking feature,<br>"
			"Juha Nieminen and Joel Yliluoma for Function Parser<br>and myself for this plugin :-)"), &dlg);
	copyright->setAlignment(Qt::AlignCenter);
	copyright->setWordWrap(true);
	auto* info = newHelpLabel(&dlg, qs(notes));
	info->setObjectName(QStringLiteral("info"));
	info->setMinimumWidth(420);
	auto* home = new QLabel(QStringLiteral("Original: <a href=\"%1\">%1</a>").arg(QString::fromUtf8(port.upstream)), &dlg);
	home->setObjectName(QStringLiteral("home"));
	home->setOpenExternalLinks(true);
	home->setAlignment(Qt::AlignCenter);

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dlg);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);

	auto* layout = new QVBoxLayout(&dlg);
	layout->addWidget(title);
	layout->addWidget(copyright);
	layout->addWidget(info, 1);
	layout->addWidget(home);
	layout->addWidget(buttons);

	dlg.exec();
	return 1;
}


// ===== Advanced Options =====

INT_PTR CAdvOptDlg::Run()
{
	CNppExec& NppExec = Runtime::GetNppExec();
	CStaticOptionsManager& Options = NppExec.GetOptions();

	QDialog dlg(nplxDialogParent());
	dlg.setObjectName(QStringLiteral("NppExecAdvancedOptions"));
	dlg.setWindowTitle(QStringLiteral("NppExec Advanced Options"));

	// --- menu items ---
	auto* gbItems = new QGroupBox(QStringLiteral("Menu items *"), &dlg);
	auto* chMacros = new QCheckBox(QStringLiteral("Place to the Macros submenu"), gbItems);
	chMacros->setObjectName(QStringLiteral("macrosSubmenu"));
	auto* lbItems = new QListWidget(gbItems);
	lbItems->setObjectName(QStringLiteral("menuItems"));
	auto* btUp = new QPushButton(QStringLiteral("Move up"), gbItems);
	btUp->setObjectName(QStringLiteral("moveUp"));
	auto* btDown = new QPushButton(QStringLiteral("Move down"), gbItems);
	btDown->setObjectName(QStringLiteral("moveDown"));
	auto* hint = new QLabel(QStringLiteral("* Assign shortcut keys using Settings: Shortcut Mapper -> Plugin commands"), gbItems);
	hint->setWordWrap(true);
	hint->setAlignment(Qt::AlignCenter);
	{
		auto* l = new QGridLayout(gbItems);
		l->addWidget(chMacros, 0, 0, 1, 2);
		l->addWidget(lbItems, 1, 0, 1, 2);
		l->addWidget(btUp, 2, 0);
		l->addWidget(btDown, 2, 1);
		l->addWidget(hint, 3, 0, 1, 2);
	}

	auto* gbItem = new QGroupBox(QStringLiteral("Menu item"), &dlg);
	auto* edName = new QLineEdit(gbItem);
	edName->setObjectName(QStringLiteral("itemName"));
	edName->setMaxLength(MAX_SCRIPTNAME / 2);
	auto* cbScript = newDropList(gbItem, "itemScript");
	auto* btModify = new QPushButton(QStringLiteral("Add/Modify"), gbItem);
	btModify->setObjectName(QStringLiteral("addModify"));
	auto* btDelete = new QPushButton(QStringLiteral("Delete"), gbItem);
	btDelete->setObjectName(QStringLiteral("delete"));
	{
		auto* l = new QGridLayout(gbItem);
		l->addWidget(new QLabel(QStringLiteral("Item name:"), gbItem), 0, 0, 1, 2);
		l->addWidget(edName, 1, 0, 1, 2);
		l->addWidget(new QLabel(QStringLiteral("Associated script:"), gbItem), 2, 0, 1, 2);
		l->addWidget(cbScript, 3, 0, 1, 2);
		l->addWidget(btModify, 4, 0);
		l->addWidget(btDelete, 4, 1);
	}

	// --- advanced options ---
	auto* gbAdv = new QGroupBox(QStringLiteral("Advanced options"), &dlg);
	auto* cbStart = newDropList(gbAdv, "scriptNppStart");
	auto* cbExit = newDropList(gbAdv, "scriptNppExit");
	auto* cbHotKey = newDropList(gbAdv, "hotKey");
	auto* cbToolbar = newDropList(gbAdv, "toolbarBtn");
	auto* cbVisible = newDropList(gbAdv, "consoleVisible");
	auto* cbShowHelp = newDropList(gbAdv, "consoleShowHelp");
	auto* cbSaveHst = newDropList(gbAdv, "saveCmdHistory");
	auto* edComment = new QLineEdit(gbAdv);
	edComment->setObjectName(QStringLiteral("commentDelimiter"));
	edComment->setMaxLength(9);
	auto* clNorm = new ColorButton(gbAdv);
	clNorm->setObjectName(QStringLiteral("textColorNormal"));
	auto* clErr = new ColorButton(gbAdv);
	clErr->setObjectName(QStringLiteral("textColorError"));
	auto* clMsg = new ColorButton(gbAdv);
	clMsg->setObjectName(QStringLiteral("textColorMessage"));
	auto* clBk = new ColorButton(gbAdv);
	clBk->setObjectName(QStringLiteral("backgroundColor"));
	auto* chEdCon = new QCheckBox(QStringLiteral("Use Editor colors in the Console"), gbAdv);
	chEdCon->setObjectName(QStringLiteral("editorColorsConsole"));
	auto* chEdExec = new QCheckBox(QStringLiteral("Use Editor colors in the \"Execute\" dialog"), gbAdv);
	chEdExec->setObjectName(QStringLiteral("editorColorsExecDlg"));
	{
		auto* l = new QGridLayout(gbAdv);
		int r = 0;
		l->addWidget(new QLabel(QStringLiteral("Execute this script when NotePadLX starts:"), gbAdv), r++, 0, 1, 2);
		l->addWidget(cbStart, r++, 0, 1, 2);
		l->addWidget(new QLabel(QStringLiteral("Execute this script when NotePadLX exits:"), gbAdv), r++, 0, 1, 2);
		l->addWidget(cbExit, r++, 0, 1, 2);

		auto* gbOpt = new QGroupBox(QStringLiteral("[Options]"), gbAdv);
		auto* lo = new QGridLayout(gbOpt);
		lo->addWidget(new QLabel(QStringLiteral("HotKey"), gbOpt), 0, 0);
		lo->addWidget(cbHotKey, 0, 1);
		lo->addWidget(new QLabel(QStringLiteral("ToolbarBtn"), gbOpt), 1, 0);
		lo->addWidget(cbToolbar, 1, 1);
		l->addWidget(gbOpt, r++, 0, 1, 2);

		auto* gbCon = new QGroupBox(QStringLiteral("[Console]"), gbAdv);
		auto* lc = new QGridLayout(gbCon);
		int c = 0;
		lc->addWidget(new QLabel(QStringLiteral("Visible (on start)"), gbCon), c, 0);
		lc->addWidget(cbVisible, c++, 1);
		lc->addWidget(new QLabel(QStringLiteral("ShowHelp (on start)"), gbCon), c, 0);
		lc->addWidget(cbShowHelp, c++, 1);
		lc->addWidget(new QLabel(QStringLiteral("SaveCmdHistory"), gbCon), c, 0);
		lc->addWidget(cbSaveHst, c++, 1);
		lc->addWidget(new QLabel(QStringLiteral("CommentDelimiter"), gbCon), c, 0);
		lc->addWidget(edComment, c++, 1);
		lc->addWidget(new QLabel(QStringLiteral("TextColorNormal"), gbCon), c, 0);
		lc->addWidget(clNorm, c++, 1);
		lc->addWidget(new QLabel(QStringLiteral("TextColorError"), gbCon), c, 0);
		lc->addWidget(clErr, c++, 1);
		lc->addWidget(new QLabel(QStringLiteral("TextColorMessage"), gbCon), c, 0);
		lc->addWidget(clMsg, c++, 1);
		lc->addWidget(new QLabel(QStringLiteral("BackgroundColor"), gbCon), c, 0);
		lc->addWidget(clBk, c++, 1);
		lc->addWidget(chEdCon, c++, 0, 1, 2);
		lc->addWidget(chEdExec, c++, 0, 1, 2);
		l->addWidget(gbCon, r++, 0, 1, 2);
	}

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	buttons->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("ok"));

	auto* left = new QVBoxLayout;
	left->addWidget(gbItems, 1);
	left->addWidget(gbItem);
	auto* top = new QHBoxLayout;
	top->addLayout(left, 1);
	top->addWidget(gbAdv, 1);
	auto* layout = new QVBoxLayout(&dlg);
	layout->addLayout(top);
	layout->addWidget(buttons);

	// --- values ---
	chMacros->setChecked(Options.GetBool(OPTB_USERMENU_NPPMACROS));

	for (int i = 0; i < MAX_USERMENU_ITEMS; i++)
	{
		const TCHAR* psz = Options.GetStr(OPTS_USERMENU_ITEM01 + i);
		if (psz && psz[0])
			lbItems->addItem(qs(psz));
	}

	cbScript->addItem(QString());
	cbScript->addItem(qs(cszUserMenuSeparator));
	cbStart->addItem(QString());
	cbExit->addItem(QString());
	CListT<tstr> ScriptNamesList = NppExec.m_ScriptsList.GetScriptNames();
	for (CListItemT<tstr>* p = ScriptNamesList.GetFirst(); p; p = p->GetNext())
	{
		cbScript->addItem(qs(p->GetItem()));
		cbStart->addItem(qs(p->GetItem()));
		cbExit->addItem(qs(p->GetItem()));
	}

	auto selectText = [](QComboBox* cb, const TCHAR* psz) {
		int i = psz ? cb->findText(qs(psz), Qt::MatchFixedString) : 0;
		cb->setCurrentIndex(i < 0 ? 0 : i);
	};
	selectText(cbStart, Options.GetStr(OPTS_SCRIPT_NPPSTART));
	selectText(cbExit, Options.GetStr(OPTS_SCRIPT_NPPEXIT));

	for (int i = 1; i <= 12; i++)
		cbHotKey->addItem(QStringLiteral("F%1").arg(i));
	const unsigned int uHotKey = Options.GetUint(OPTU_PLUGIN_HOTKEY);
	if (uHotKey >= VK_F1 && uHotKey <= VK_F12)
		cbHotKey->setCurrentIndex(static_cast<int>(uHotKey - VK_F1));

	for (const char* b : {"none", "Console", "Execute", "ExecPrev", "ExecSel", "ExecClip"})
		cbToolbar->addItem(QLatin1String(b));
	int i = Options.GetInt(OPTI_TOOLBARBTN);
	cbToolbar->setCurrentIndex((i < 0 || i >= cbToolbar->count()) ? 0 : i);

	cbVisible->addItems({QStringLiteral("Auto"), QStringLiteral("Yes"), QStringLiteral("No")});
	i = Options.GetInt(OPTI_CONSOLE_VISIBLE);
	cbVisible->setCurrentIndex((i < CON_AUTO || i > CON_NO) ? CON_AUTO : i);

	cbShowHelp->addItems({QStringLiteral("No"), QStringLiteral("Yes")});
	cbShowHelp->setCurrentIndex(Options.GetBool(OPTB_CONSOLE_SHOWHELP) ? 1 : 0);
	cbSaveHst->addItems({QStringLiteral("No"), QStringLiteral("Yes")});
	cbSaveHst->setCurrentIndex(Options.GetBool(OPTB_CONSOLE_SAVECMDHISTORY) ? 1 : 0);

	edComment->setText(qs(Options.GetStr(OPTS_COMMENTDELIMITER)));

	clNorm->setColor(colorOf(g_colorTextNorm));
	clErr->setColor(colorOf(g_colorTextErr));
	clMsg->setColor(colorOf(g_colorTextMsg));
	clBk->setColor(g_colorBkgnd == COLOR_CON_BKGND ? QApplication::palette().color(QPalette::Base) : colorOf(g_colorBkgnd));

	chEdCon->setChecked(Options.GetBool(OPTB_CONSOLE_USEEDITORCOLORS));
	chEdExec->setChecked(Options.GetBool(OPTB_EXECDLG_USEEDITORCOLORS));

	const COLORREF orgNorm = g_colorTextNorm;
	const COLORREF orgErr = g_colorTextErr;
	const COLORREF orgMsg = g_colorTextMsg;
	const COLORREF orgBk = g_colorBkgnd;
	const bool orgUseEditorColors = Options.GetBool(OPTB_CONSOLE_USEEDITORCOLORS);
	const int reMaxLen = Options.GetInt(OPTI_RICHEDIT_MAXTEXTLEN);
	bool restartRequired = false;

	// --- behaviour ---
	auto updateMoveButtons = [&] {
		btUp->setEnabled(lbItems->count() > 1);
		btDown->setEnabled(lbItems->count() > 1);
	};
	updateMoveButtons();
	btModify->setEnabled(false);
	btDelete->setEnabled(false);

	auto onEditorColorsConsole = [&] {
		clNorm->setEnabled(!chEdCon->isChecked());
		clBk->setEnabled(!chEdCon->isChecked());
	};
	onEditorColorsConsole();
	QObject::connect(chEdCon, &QCheckBox::toggled, &dlg, onEditorColorsConsole);

	auto findItem = [&](const QString& prefix) {
		// LB_FINDSTRING: the first item starting with prefix (case-insensitive)
		for (int k = 0; k < lbItems->count(); k++)
		{
			if (lbItems->item(k)->text().startsWith(prefix, Qt::CaseInsensitive))
				return k;
		}
		return -1;
	};

	auto onItemNameChange = [&] {
		if (!edName->text().isEmpty())
		{
			bool done = false;
			const QString itemName = edName->text() + qs(cszUserMenuItemSep);
			const int i_lb = lbItems->currentRow();
			if (i_lb >= 0 && i_lb == findItem(itemName))
			{
				btDelete->setEnabled(true);
				done = true;
			}
			else
			{
				btDelete->setEnabled(false);
			}
			if (cbScript->currentIndex() >= 0 && !cbScript->currentText().isEmpty())
			{
				btModify->setEnabled(true);
				done = true;
			}
			if (done)
				return;
		}
		btModify->setEnabled(false);
		btDelete->setEnabled(false);
	};
	QObject::connect(edName, &QLineEdit::textChanged, &dlg, onItemNameChange);

	QObject::connect(cbScript, &QComboBox::currentIndexChanged, &dlg, [&](int i_cb) {
		if (i_cb < 0)
			return;
		const QString name = edName->text();
		const bool isNoName = name.isEmpty() || name == qs(cszUserMenuSeparator);
		const QString script = cbScript->itemText(i_cb);
		const bool isSep = (script == qs(cszUserMenuSeparator));
		edName->setEnabled(!isSep);
		if (isNoName)
			edName->setText(script);
		btModify->setEnabled(!script.isEmpty() && (isSep || !edName->text().isEmpty()));
	});

	QObject::connect(lbItems, &QListWidget::currentRowChanged, &dlg, [&](int i_lb) {
		if (i_lb < 0)
		{
			btDelete->setEnabled(false);
			return;
		}
		QString itemName = lbItems->item(i_lb)->text();
		QString itemScript;
		const int sep = itemName.lastIndexOf(qs(cszUserMenuItemSep));
		if (sep >= 0)
		{
			itemScript = itemName.mid(sep + qs(cszUserMenuItemSep).size()).trimmed();
			itemName = itemName.left(sep).trimmed();
		}
		edName->setEnabled(!(sep < 0 && itemName == qs(cszUserMenuSeparator)));
		edName->setText(itemName);
		int k = cbScript->findText(itemScript, Qt::MatchFixedString);
		cbScript->setCurrentIndex(k < 0 ? 0 : k);
		onItemNameChange();
		btDelete->setEnabled(true);
	});

	QObject::connect(btModify, &QPushButton::clicked, &dlg, [&] {
		QString itemName;
		if (edName->isEnabled())
			itemName = edName->text() + qs(cszUserMenuItemSep);
		const QString itemScript = cbScript->currentText();
		const int i_lb = itemName.isEmpty() ? -1 : findItem(itemName);
		if (i_lb < 0)
		{
			if (lbItems->count() >= MAX_USERMENU_ITEMS)
			{
				QMessageBox::critical(&dlg, dlg.windowTitle(), QStringLiteral("Can not add more menu items"));
				return;
			}
			itemName += itemScript;
			lbItems->addItem(itemName);
			lbItems->setCurrentRow(lbItems->count() - 1);
			btDelete->setEnabled(true);
			if (itemName == qs(cszUserMenuSeparator))
			{
				edName->setText(qs(cszUserMenuSeparator));
				cbScript->setCurrentIndex(0);
				btModify->setEnabled(false);
				btDelete->setEnabled(true);
			}
		}
		else
		{
			itemName += itemScript;
			lbItems->item(i_lb)->setText(itemName);
			lbItems->setCurrentRow(i_lb);
			btDelete->setEnabled(true);
		}
		updateMoveButtons();
		restartRequired = true;
	});

	QObject::connect(btDelete, &QPushButton::clicked, &dlg, [&] {
		const int i_lb = lbItems->currentRow();
		if (i_lb >= 0)
		{
			delete lbItems->takeItem(i_lb);
			btDelete->setEnabled(false);
			restartRequired = true;
		}
		updateMoveButtons();
	});

	QObject::connect(btUp, &QPushButton::clicked, &dlg, [&] {
		const int i_lb = lbItems->currentRow();
		if (i_lb > 0)
		{
			QListWidgetItem* it = lbItems->takeItem(i_lb);
			lbItems->insertItem(i_lb - 1, it);
			lbItems->setCurrentRow(i_lb - 1);
			restartRequired = true;
		}
	});

	QObject::connect(btDown, &QPushButton::clicked, &dlg, [&] {
		const int i_lb = lbItems->currentRow();
		if (i_lb >= 0 && i_lb < lbItems->count() - 1)
		{
			QListWidgetItem* it = lbItems->takeItem(i_lb);
			lbItems->insertItem(i_lb + 1, it);
			lbItems->setCurrentRow(i_lb + 1);
			restartRequired = true;
		}
	});

	QObject::connect(cbHotKey, &QComboBox::activated, &dlg, [&] { restartRequired = true; });
	QObject::connect(cbToolbar, &QComboBox::activated, &dlg, [&] { restartRequired = true; });
	QObject::connect(chMacros, &QCheckBox::clicked, &dlg, [&] { restartRequired = true; });

	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);

	if (dlg.exec() != QDialog::Accepted)
		return 0;

	// --- OK ---
	auto saveColor = [&](ColorButton* b, UINT optd, COLORREF& var) {
		const COLORREF clr = colorRefOf(b->color());
		c_base::byte_t bt[4] = {GetRValue(clr), GetGValue(clr), GetBValue(clr), 0};
		Options.SetData(optd, bt, 3);
		var = clr;
	};
	saveColor(clNorm, OPTD_COLOR_TEXTNORM, g_colorTextNorm);
	saveColor(clErr, OPTD_COLOR_TEXTERR, g_colorTextErr);
	saveColor(clMsg, OPTD_COLOR_TEXTMSG, g_colorTextMsg);
	saveColor(clBk, OPTD_COLOR_BKGND, g_colorBkgnd);

	Options.SetBool(OPTB_CONSOLE_USEEDITORCOLORS, chEdCon->isChecked());
	Options.SetBool(OPTB_EXECDLG_USEEDITORCOLORS, chEdExec->isChecked());
	Options.SetBool(OPTB_USERMENU_NPPMACROS, chMacros->isChecked());

	const int nItems = std::min(lbItems->count(), static_cast<int>(MAX_USERMENU_ITEMS));
	for (int j = 0; j < MAX_USERMENU_ITEMS; j++)
		Options.SetStr(OPTS_USERMENU_ITEM01 + j, j < nItems ? ts(lbItems->item(j)->text()).c_str() : _T(""));

	Options.SetStr(OPTS_SCRIPT_NPPSTART, ts(cbStart->currentText()).c_str());
	Options.SetStr(OPTS_SCRIPT_NPPEXIT, ts(cbExit->currentText()).c_str());
	if (cbHotKey->currentIndex() >= 0)
		Options.SetUint(OPTU_PLUGIN_HOTKEY, VK_F1 + static_cast<unsigned int>(cbHotKey->currentIndex()));
	if (cbToolbar->currentIndex() >= 0)
		Options.SetInt(OPTI_TOOLBARBTN, cbToolbar->currentIndex());
	if (cbVisible->currentIndex() >= 0)
		Options.SetInt(OPTI_CONSOLE_VISIBLE, cbVisible->currentIndex());
	Options.SetBool(OPTB_CONSOLE_SHOWHELP, cbShowHelp->currentIndex() == 1);
	Options.SetBool(OPTB_CONSOLE_SAVECMDHISTORY, cbSaveHst->currentIndex() == 1);
	Options.SetStr(OPTS_COMMENTDELIMITER, ts(edComment->text()).c_str());

	if (orgNorm != g_colorTextNorm || orgErr != g_colorTextErr || orgMsg != g_colorTextMsg || orgBk != g_colorBkgnd ||
			orgUseEditorColors != Options.GetBool(OPTB_CONSOLE_USEEDITORCOLORS))
	{
		if (Options.GetBool(OPTB_CONSOLE_USEEDITORCOLORS))
		{
			NppExec.GetConsole().ApplyEditorColours(false);
		}
		else
		{
			NppExec.GetConsole().SetCurrentColorTextNorm(g_colorTextNorm);
			NppExec.GetConsole().SetCurrentColorBkgnd(g_colorBkgnd);
		}
		NppExec.GetConsole().UpdateColours();
	}

	if (reMaxLen != Options.GetInt(OPTI_RICHEDIT_MAXTEXTLEN))
		NppExec.GetConsole().GetConsoleEdit().ExLimitText(Options.GetInt(OPTI_RICHEDIT_MAXTEXTLEN));

	NppExec.SaveOptions();

	if (restartRequired)
		QMessageBox::warning(nplxDialogParent(), QStringLiteral("NppExec Advanced Options"),
				QStringLiteral("NotePadLX must be restarted to apply some of the options"));

	return 1;
}


// ===== Console Filters =====

INT_PTR CConsoleOutputFilterDlg::Run()
{
	CStaticOptionsManager& Options = Runtime::GetNppExec().GetOptions();
	CWarningAnalyzer& WarningAnalyzer = Runtime::GetNppExec().GetWarningAnalyzer();

	QDialog dlg(nplxDialogParent());
	dlg.setObjectName(QStringLiteral("NppExecConsoleFilters"));
	dlg.setWindowTitle(QStringLiteral("NppExec Console Filters"));

	auto* tabs = new QTabWidget(&dlg);
	tabs->setObjectName(QStringLiteral("tabs"));

	// --- Filter ---
	auto* pgFltr = new QWidget(tabs);
	auto* chEnable = new QCheckBox(QStringLiteral("Enable Console Output Filter"), pgFltr);
	chEnable->setObjectName(QStringLiteral("filterEnable"));
	auto* gbExcl = new QGroupBox(QStringLiteral("Exclude mask(s):"), pgFltr);
	auto* gbIncl = new QGroupBox(QStringLiteral("Include mask(s):"), pgFltr);
	auto* lExcl = new QGridLayout(gbExcl);
	auto* lIncl = new QGridLayout(gbIncl);
	std::vector<QCheckBox*> chExcl;
	std::vector<QCheckBox*> chIncl;
	std::vector<HistoryCombo*> cbExcl;
	std::vector<HistoryCombo*> cbIncl;
	for (int i = 0; i < FILTER_ITEMS; i++)
	{
		chExcl.push_back(new QCheckBox(gbExcl));
		chExcl.back()->setObjectName(QStringLiteral("excludeCheck%1").arg(i + 1));
		cbExcl.push_back(new HistoryCombo(gbExcl));
		cbExcl.back()->setObjectName(QStringLiteral("exclude%1").arg(i + 1));
		lExcl->addWidget(chExcl.back(), i, 0);
		lExcl->addWidget(cbExcl.back(), i, 1);

		chIncl.push_back(new QCheckBox(gbIncl));
		chIncl.back()->setObjectName(QStringLiteral("includeCheck%1").arg(i + 1));
		cbIncl.push_back(new HistoryCombo(gbIncl));
		cbIncl.back()->setObjectName(QStringLiteral("include%1").arg(i + 1));
		lIncl->addWidget(chIncl.back(), i, 0);
		lIncl->addWidget(cbIncl.back(), i, 1);
	}
	auto* chDupEmpty = new QCheckBox(QStringLiteral("Exclude duplicate empty lines"), gbExcl);
	chDupEmpty->setObjectName(QStringLiteral("excludeDupEmpty"));
	auto* chAllEmpty = new QCheckBox(QStringLiteral("Exclude all empty lines"), gbExcl);
	chAllEmpty->setObjectName(QStringLiteral("excludeAllEmpty"));
	lExcl->addWidget(chDupEmpty, FILTER_ITEMS, 0, 1, 2);
	lExcl->addWidget(chAllEmpty, FILTER_ITEMS + 1, 0, 1, 2);
	{
		auto* masks = new QVBoxLayout;
		masks->addWidget(gbExcl);
		masks->addWidget(gbIncl);
		auto* row = new QHBoxLayout;
		row->addLayout(masks, 1);
		row->addWidget(newHelpLabel(pgFltr, QStringLiteral(
				"Quick Reference\n--------------------\n\n"
				"You can use wildcard characters in exclude and include mask(s):\n"
				" * (asterisk) matches any 0 or more characters\n"
				" ? (question mark) matches any single character\n\n"
				"Example 1.\nInclude only those lines which start with \"begin\" and end with \"end\".\n"
				"Solution.\nSet include mask to:  begin*end\n\n"
				"Example 2.\nInclude only those lines which start with \"begin\" and end with \"end\" "
				"but do not contain \"string\".\nSolution.\nSet include mask to:  begin*end\n"
				"Set exclude mask to:  *string*")), 1);
		auto* l = new QVBoxLayout(pgFltr);
		l->addWidget(chEnable);
		l->addLayout(row);
	}

	// --- Replace ---
	auto* pgRplc = new QWidget(tabs);
	auto* chREnable = new QCheckBox(QStringLiteral("Enable Replacing Filters"), pgRplc);
	chREnable->setObjectName(QStringLiteral("replaceEnable"));
	auto* chRExclEmpty = new QCheckBox(QStringLiteral("Exclude empty result lines"), pgRplc);
	chRExclEmpty->setObjectName(QStringLiteral("replaceExcludeEmpty"));
	std::vector<QCheckBox*> chRFind;
	std::vector<QCheckBox*> chRCase;
	std::vector<HistoryCombo*> cbRFind;
	std::vector<HistoryCombo*> cbRRplc;
	std::vector<QLabel*> stR;
	{
		auto* l = new QVBoxLayout(pgRplc);
		l->addWidget(chREnable);
		for (int i = 0; i < REPLACE_ITEMS; i++)
		{
			auto* gb = new QGroupBox(pgRplc);
			auto* g = new QGridLayout(gb);
			chRFind.push_back(new QCheckBox(QStringLiteral("Replacing Filter %1").arg(i + 1), gb));
			chRFind.back()->setObjectName(QStringLiteral("replaceCheck%1").arg(i + 1));
			cbRFind.push_back(new HistoryCombo(gb));
			cbRFind.back()->setObjectName(QStringLiteral("replaceFind%1").arg(i + 1));
			cbRRplc.push_back(new HistoryCombo(gb));
			cbRRplc.back()->setObjectName(QStringLiteral("replaceWith%1").arg(i + 1));
			chRCase.push_back(new QCheckBox(QStringLiteral("Match case"), gb));
			chRCase.back()->setObjectName(QStringLiteral("replaceCase%1").arg(i + 1));
			auto* stFind = new QLabel(QStringLiteral("Find what:"), gb);
			auto* stRplc = new QLabel(QStringLiteral("Replace with:"), gb);
			stR.push_back(stFind);
			stR.push_back(stRplc);
			g->addWidget(chRFind.back(), 0, 0, 1, 3);
			g->addWidget(stFind, 1, 0, Qt::AlignRight);
			g->addWidget(cbRFind.back(), 1, 1);
			g->addWidget(chRCase.back(), 1, 2);
			g->addWidget(stRplc, 2, 0, Qt::AlignRight);
			g->addWidget(cbRRplc.back(), 2, 1);
			g->setColumnStretch(1, 1);
			l->addWidget(gb);
		}
		l->addWidget(chRExclEmpty);
		l->addStretch();
	}

	// --- HighLight ---
	auto* pgHglt = new QWidget(tabs);
	std::vector<QCheckBox*> chRec;
	std::vector<HistoryCombo*> cbRec;
	std::vector<ColorButton*> clRec;
	std::vector<std::array<QCheckBox*, FILTER_REC_STYLE>> chStyle;
	{
		auto* l = new QVBoxLayout(pgHglt);
		auto* g = new QGridLayout;
		g->addWidget(new QLabel(QStringLiteral("Mask"), pgHglt), 0, 1);
		g->addWidget(new QLabel(QStringLiteral("Colour"), pgHglt), 0, 2);
		auto* lbI = new QLabel(QStringLiteral("I"), pgHglt);
		QFont fI = lbI->font();
		fI.setItalic(true);
		lbI->setFont(fI);
		auto* lbB = new QLabel(QStringLiteral("B"), pgHglt);
		QFont fB = lbB->font();
		fB.setBold(true);
		lbB->setFont(fB);
		auto* lbU = new QLabel(QStringLiteral("U"), pgHglt);
		QFont fU = lbU->font();
		fU.setUnderline(true);
		lbU->setFont(fU);
		g->addWidget(lbI, 0, 3, Qt::AlignHCenter);
		g->addWidget(lbB, 0, 4, Qt::AlignHCenter);
		g->addWidget(lbU, 0, 5, Qt::AlignHCenter);
		static const char* const styleTips[FILTER_REC_STYLE] = {"Italic", "Bold", "Underlined"};
		for (int i = 0; i < RECOGNITION_ITEMS; i++)
		{
			chRec.push_back(new QCheckBox(pgHglt));
			chRec.back()->setObjectName(QStringLiteral("highlightCheck%1").arg(i + 1));
			cbRec.push_back(new HistoryCombo(pgHglt));
			cbRec.back()->setObjectName(QStringLiteral("highlight%1").arg(i + 1));
			clRec.push_back(new ColorButton(pgHglt));
			clRec.back()->setObjectName(QStringLiteral("highlightColor%1").arg(i + 1));
			std::array<QCheckBox*, FILTER_REC_STYLE> st {};
			for (int k = 0; k < FILTER_REC_STYLE; k++)
			{
				st[k] = new QCheckBox(pgHglt);
				st[k]->setObjectName(QStringLiteral("highlightStyle%1_%2").arg(i + 1).arg(k));
				st[k]->setToolTip(QLatin1String(styleTips[k]));
				g->addWidget(st[k], i + 1, 3 + k, Qt::AlignHCenter);
			}
			chStyle.push_back(st);
			g->addWidget(chRec.back(), i + 1, 0);
			g->addWidget(cbRec.back(), i + 1, 1);
			g->addWidget(clRec.back(), i + 1, 2);
		}
		g->setColumnStretch(1, 1);
		l->addLayout(g);
		l->addWidget(newHelpLabel(pgHglt, QStringLiteral(
				"Use wildcard characters in the edit boxes:  * (asterisk) matches any 0 or more characters,  "
				"? (question mark) matches any single character\n"
				"You can also use the following Keywords:\n"
				"  %LINE% or %L%   line in the file to which it shall jump\n"
				"  %CHAR% or %C%   character position in the line to jump\n"
				"  %FILE% or %F%   relative or absolute file name (../../directory/file.ext)\n"
				"  %ABSFILE% or %A%   absolute file name (/directory/file.ext)\n"
				"Example: %ABSFILE%:%LINE%: *error* => detects the error lines generated by gcc")));
	}

	tabs->addTab(pgFltr, QStringLiteral("Filter"));
	tabs->addTab(pgRplc, QStringLiteral("Replace"));
	tabs->addTab(pgHglt, QStringLiteral("HighLight"));

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	buttons->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("ok"));
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

	auto* layout = new QVBoxLayout(&dlg);
	layout->addWidget(tabs);
	layout->addWidget(buttons);

	// --- values ---
	chEnable->setChecked(Options.GetBool(OPTB_CONFLTR_ENABLE));
	chAllEmpty->setChecked(Options.GetBool(OPTB_CONFLTR_EXCLALLEMPTY));
	chDupEmpty->setChecked(Options.GetBool(OPTB_CONFLTR_EXCLDUPEMPTY));
	for (int i = 0; i < FILTER_ITEMS; i++)
	{
		chIncl[i]->setChecked(Options.GetInt(OPTI_CONFLTR_INCLMASK) & (0x01 << i));
		chExcl[i]->setChecked(Options.GetInt(OPTI_CONFLTR_EXCLMASK) & (0x01 << i));
		cbIncl[i]->setEditText(qs(Options.GetStr(OPTS_CONFLTR_INCLLINE1 + i)));
		cbExcl[i]->setEditText(qs(Options.GetStr(OPTS_CONFLTR_EXCLLINE1 + i)));
	}
	updateComboBoxContent(cbExcl, -1, m_ExcludeHistory);
	updateComboBoxContent(cbIncl, -1, m_IncludeHistory);

	chREnable->setChecked(Options.GetBool(OPTB_CONFLTR_R_ENABLE));
	chRExclEmpty->setChecked(Options.GetBool(OPTB_CONFLTR_R_EXCLEMPTY));
	for (int i = 0; i < REPLACE_ITEMS; i++)
	{
		chRFind[i]->setChecked(Options.GetInt(OPTI_CONFLTR_R_FINDMASK) & (0x01 << i));
		chRCase[i]->setChecked(Options.GetInt(OPTI_CONFLTR_R_CASEMASK) & (0x01 << i));
		cbRFind[i]->setEditText(qs(Options.GetStr(OPTS_CONFLTR_R_FIND1 + i)));
		cbRRplc[i]->setEditText(qs(Options.GetStr(OPTS_CONFLTR_R_RPLC1 + i)));
	}
	updateComboBoxContent(cbRFind, -1, m_RFindHistory);
	updateComboBoxContent(cbRRplc, -1, m_RRplcHistory);

	TCHAR RecMask[OUTPUTFILTER_BUFSIZE];
	for (int i = 0; i < RECOGNITION_ITEMS; i++)
	{
		cbRec[i]->setEditText(qs(WarningAnalyzer.GetMask(i, RecMask, OUTPUTFILTER_BUFSIZE - 1)));
		CWarningAnalyzer::TEffect Effect;
		if (RecMask[0])
		{
			WarningAnalyzer.GetEffect(i, Effect);
			chRec[i]->setChecked(Effect.Enable);
			chStyle[i][FILTER_REC_ITALIC]->setChecked(Effect.Italic);
			chStyle[i][FILTER_REC_BOLD]->setChecked(Effect.Bold);
			chStyle[i][FILTER_REC_UNDERLINED]->setChecked(Effect.Underlined);
		}
		clRec[i]->setColor(colorOf(Effect.GetRGB()));
	}
	updateComboBoxContent(cbRec, -1, m_HighlightHistory);

	for (int i = 0; i < FILTER_ITEMS; i++)
	{
		cbExcl[i]->beforePopup = [&, i] { updateComboBoxContent(cbExcl, i, m_ExcludeHistory); };
		cbIncl[i]->beforePopup = [&, i] { updateComboBoxContent(cbIncl, i, m_IncludeHistory); };
	}
	for (int i = 0; i < REPLACE_ITEMS; i++)
	{
		cbRFind[i]->beforePopup = [&, i] { updateComboBoxContent(cbRFind, i, m_RFindHistory); };
		cbRRplc[i]->beforePopup = [&, i] { updateComboBoxContent(cbRRplc, i, m_RRplcHistory); };
	}
	for (int i = 0; i < RECOGNITION_ITEMS; i++)
		cbRec[i]->beforePopup = [&, i] { updateComboBoxContent(cbRec, i, m_HighlightHistory); };

	auto onFilterEnable = [&] {
		const bool on = chEnable->isChecked();
		for (int i = 0; i < FILTER_ITEMS; i++)
		{
			chIncl[i]->setEnabled(on);
			cbIncl[i]->setEnabled(on);
			chExcl[i]->setEnabled(on);
			cbExcl[i]->setEnabled(on);
		}
		chAllEmpty->setEnabled(on);
		chDupEmpty->setEnabled(on);
	};
	auto onReplaceEnable = [&] {
		const bool on = chREnable->isChecked();
		for (QLabel* l : stR)
			l->setEnabled(on);
		for (int i = 0; i < REPLACE_ITEMS; i++)
		{
			chRFind[i]->setEnabled(on);
			chRCase[i]->setEnabled(on);
			cbRFind[i]->setEnabled(on);
			cbRRplc[i]->setEnabled(on);
		}
		chRExclEmpty->setEnabled(on);
	};
	onFilterEnable();
	onReplaceEnable();
	QObject::connect(chEnable, &QCheckBox::toggled, &dlg, onFilterEnable);
	QObject::connect(chREnable, &QCheckBox::toggled, &dlg, onReplaceEnable);

	tabs->setCurrentIndex((m_nLastTab >= 0 && m_nLastTab < 3) ? m_nLastTab : 2);
	const int result = dlg.exec();
	m_nLastTab = tabs->currentIndex();

	if (result != QDialog::Accepted)
	{
		updateHistoryContent(OPTS_CONFLTR_EXCLLINE1, FILTER_ITEMS, m_ExcludeHistory);
		updateHistoryContent(OPTS_CONFLTR_INCLLINE1, FILTER_ITEMS, m_IncludeHistory);
		updateHistoryContent(OPTS_CONFLTR_RCGNMSK1, RECOGNITION_ITEMS, m_HighlightHistory);
		updateHistoryContent(OPTS_CONFLTR_R_FIND1, REPLACE_ITEMS, m_RFindHistory);
		updateHistoryContent(OPTS_CONFLTR_R_RPLC1, REPLACE_ITEMS, m_RRplcHistory);
		return 0;
	}

	// --- OK ---
	int mask = 0;
	for (int i = 0; i < FILTER_ITEMS; i++)
		mask |= chIncl[i]->isChecked() ? (0x01 << i) : 0;
	Options.SetInt(OPTI_CONFLTR_INCLMASK, mask);
	mask = 0;
	for (int i = 0; i < FILTER_ITEMS; i++)
		mask |= chExcl[i]->isChecked() ? (0x01 << i) : 0;
	Options.SetInt(OPTI_CONFLTR_EXCLMASK, mask);
	Options.SetInt(OPTB_CONFLTR_ENABLE, chEnable->isChecked());
	Options.SetInt(OPTB_CONFLTR_EXCLALLEMPTY, chAllEmpty->isChecked());
	Options.SetInt(OPTB_CONFLTR_EXCLDUPEMPTY, chDupEmpty->isChecked());
	for (int i = 0; i < FILTER_ITEMS; i++)
	{
		Options.SetStr(OPTS_CONFLTR_INCLLINE1 + i, ts(cbIncl[i]->currentText()).c_str());
		Options.SetStr(OPTS_CONFLTR_EXCLLINE1 + i, ts(cbExcl[i]->currentText()).c_str());
	}
	updateHistoryContent(OPTS_CONFLTR_EXCLLINE1, FILTER_ITEMS, m_ExcludeHistory);
	updateHistoryContent(OPTS_CONFLTR_INCLLINE1, FILTER_ITEMS, m_IncludeHistory);

	mask = 0;
	for (int i = 0; i < REPLACE_ITEMS; i++)
		mask |= chRFind[i]->isChecked() ? (0x01 << i) : 0;
	Options.SetInt(OPTI_CONFLTR_R_FINDMASK, mask);
	mask = 0;
	for (int i = 0; i < REPLACE_ITEMS; i++)
		mask |= chRCase[i]->isChecked() ? (0x01 << i) : 0;
	Options.SetInt(OPTI_CONFLTR_R_CASEMASK, mask);
	Options.SetInt(OPTB_CONFLTR_R_ENABLE, chREnable->isChecked());
	Options.SetInt(OPTB_CONFLTR_R_EXCLEMPTY, chRExclEmpty->isChecked());
	for (int i = 0; i < REPLACE_ITEMS; i++)
	{
		Options.SetStr(OPTS_CONFLTR_R_FIND1 + i, ts(cbRFind[i]->currentText()).c_str());
		Options.SetStr(OPTS_CONFLTR_R_RPLC1 + i, ts(cbRRplc[i]->currentText()).c_str());
	}
	updateHistoryContent(OPTS_CONFLTR_R_FIND1, REPLACE_ITEMS, m_RFindHistory);
	updateHistoryContent(OPTS_CONFLTR_R_RPLC1, REPLACE_ITEMS, m_RRplcHistory);

	for (int i = 0; i < RECOGNITION_ITEMS; i++)
	{
		CWarningAnalyzer::TEffect Effect;
		Effect.Enable = chRec[i]->isChecked();
		Effect.Italic = chStyle[i][FILTER_REC_ITALIC]->isChecked();
		Effect.Bold = chStyle[i][FILTER_REC_BOLD]->isChecked();
		Effect.Underlined = chStyle[i][FILTER_REC_UNDERLINED]->isChecked();
		Effect.SetRGB(colorRefOf(clRec[i]->color()));
		const tstr text = ts(cbRec[i]->currentText());
		WarningAnalyzer.SetMask(i, text.c_str());
		Options.SetStr(OPTS_CONFLTR_RCGNMSK1 + i, text.c_str());
		if (!text.IsEmpty())
			WarningAnalyzer.SetEffect(i, Effect);
	}
	updateHistoryContent(OPTS_CONFLTR_RCGNMSK1, RECOGNITION_ITEMS, m_HighlightHistory);

	return 1;
}


// ===== Execute =====

namespace
{

bool isDelimiterCharacter(QChar ch)
{
	switch (ch.unicode())
	{
		case ' ':
		case '\t':
		case ',':
		case '.':
		case ';':
		case ':':
		case '/':
		case '\\':
		case '|':
		case '\"':
		case '\r':
		case '\n':
		case '\v':
		case '\f':
		case 0:
			return true;
		default:
			return false;
	}
}


// the script editor: completion popup and auto-indent, as upstream's edScriptWindowProc
class ScriptEdit : public QPlainTextEdit
{
public:
	explicit ScriptEdit(QWidget* parent) : QPlainTextEdit(parent)
	{
		setObjectName(QStringLiteral("script"));
		setLineWrapMode(QPlainTextEdit::NoWrap);
		setTabChangesFocus(true);

		m_popup = new QListWidget(this);
		m_popup->setObjectName(QStringLiteral("completion"));
		m_popup->setFocusPolicy(Qt::NoFocus);
		m_popup->hide();
		connect(m_popup, &QListWidget::itemDoubleClicked, this, [this] { pickWord(); });
	}

	bool popupVisible() const { return m_popup->isVisible(); }

	void hidePopup() { m_popup->hide(); }

	void pickWord()
	{
		QListWidgetItem* it = m_popup->currentItem();
		if (!it)
			return;
		m_popup->hide();
		QTextCursor c = textCursor();
		c.setPosition(m_wordStart);
		c.setPosition(m_wordEnd, QTextCursor::KeepAnchor);
		c.insertText(it->text());
		setTextCursor(c);
		setFocus();
	}

protected:
	void keyPressEvent(QKeyEvent* e) override
	{
		const int key = e->key();

		if (m_popup->isVisible())
		{
			if (key == Qt::Key_Up || key == Qt::Key_Down)
			{
				int row = m_popup->currentRow();
				if (row < 0)
					row = (key == Qt::Key_Up) ? m_popup->count() - 1 : 0;
				else
					row = std::clamp(row + (key == Qt::Key_Up ? -1 : 1), 0, m_popup->count() - 1);
				m_popup->setCurrentRow(row);
				return;
			}
			if (key == Qt::Key_Return || key == Qt::Key_Enter)
			{
				if (m_popup->currentRow() >= 0)
				{
					pickWord();
					return;
				}
			}
			if (key == Qt::Key_Escape)
			{
				m_popup->hide();
				return;
			}
		}

		if (key == Qt::Key_Tab || key == Qt::Key_Backtab)
		{
			m_popup->hide();
			QPlainTextEdit::keyPressEvent(e);
			return;
		}

		if (key == Qt::Key_Return || key == Qt::Key_Enter)
		{
			if (e->modifiers() & Qt::ControlModifier)
			{
				e->ignore(); // Ctrl+Enter: the dialog's OK
				return;
			}
			m_popup->hide();
			// a new line keeps the leading spaces of the current one
			const QString line = textCursor().block().text();
			int n = 0;
			while (n < line.size() && (line[n] == QLatin1Char(' ') || line[n] == QLatin1Char('\t')))
				++n;
			textCursor().insertText(QStringLiteral("\n") + line.left(n));
			ensureCursorVisible();
			return;
		}

		const bool typed = !e->text().isEmpty() && e->text()[0].isPrint();
		const bool moves = key == Qt::Key_Delete || key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Backspace;

		QPlainTextEdit::keyPressEvent(e);

		if (typed || moves)
			updatePopup();
		else if (key != Qt::Key_Shift && key != Qt::Key_Control && key != Qt::Key_Alt)
			m_popup->hide();
	}

	void focusOutEvent(QFocusEvent* e) override
	{
		QPlainTextEdit::focusOutEvent(e);
		if (e->reason() != Qt::PopupFocusReason)
			m_popup->hide();
	}

private:
	void updatePopup()
	{
		const QTextBlock block = textCursor().block();
		const QString str = block.text();
		const int end0 = textCursor().positionInBlock();
		if (end0 <= 0 || str.isEmpty())
		{
			m_popup->hide();
			return;
		}

		int i = end0 - 1;
		while (i >= 0 && !isDelimiterCharacter(str[i]))
		{
			if (str[i] == QLatin1Char('$') && i + 1 < str.size() && str[i + 1] == QLatin1Char('('))
			{
				i--;
				break;
			}
			i--;
		}
		const int wordStart = i + 1;
		i = end0;
		while (i < str.size() && !isDelimiterCharacter(str[i]))
			i++;
		const int wordEnd = i;

		if (wordStart >= wordEnd)
		{
			m_popup->hide();
			return;
		}

		const QString word = str.mid(wordStart, wordEnd - wordStart);
		CPopupListBox list;
		const tstr w = ts(word);
		if (!list.FillPopupList(w.c_str()))
		{
			m_popup->hide();
			return;
		}

		m_wordStart = block.position() + wordStart;
		m_wordEnd = block.position() + wordEnd;

		QStringList items;
		for (const tstr& s : list.m_items)
			items << qs(s);
		items.sort(Qt::CaseInsensitive);
		m_popup->clear();
		m_popup->addItems(items);

		const QRect cr = cursorRect();
		const int rowHeight = std::max(m_popup->sizeHintForRow(0), fontMetrics().height());
		const int width = std::min(viewport()->width(), m_popup->sizeHintForColumn(0) + 32);
		const int below = viewport()->height() - cr.bottom();
		const int wanted = rowHeight * std::min<int>(items.size(), 10) + 6;
		int x = std::min(cr.left(), viewport()->width() - width);
		int y;
		int height;
		if (below >= std::min(wanted, viewport()->height() / 2))
		{
			y = cr.bottom();
			height = std::min(wanted, below);
		}
		else
		{
			height = std::min(wanted, cr.top());
			y = cr.top() - height;
		}
		m_popup->setGeometry(viewport()->mapTo(this, QPoint(std::max(0, x), y)).x(),
				viewport()->mapTo(this, QPoint(0, y)).y(), width, height);
		m_popup->show();
		m_popup->raise();
	}

	QListWidget* m_popup;
	int m_wordStart = 0;
	int m_wordEnd = 0;
};


QStringList scriptLines(const QPlainTextEdit* ed)
{
	QStringList lines;
	for (QTextBlock b = ed->document()->begin(); b.isValid(); b = b.next())
		lines << b.text();
	return lines;
}


bool isScriptFileChanged()
{
	CNppExec& NppExec = Runtime::GetNppExec();
	if (!NppExec.GetOptions().GetBool(OPTB_WATCHSCRIPTFILE))
		return false;

	CNppScriptList& ScriptsList = NppExec.m_ScriptsList;
	if (!NppExecHelpers::CheckFileExists(ScriptsList.GetScriptFileName()))
	{
		ScriptsList.SetModified(true);
		return true;
	}

	int nFileState = ScriptsList.GetFileState();
	if (nFileState & CNppScriptList::fsfNeedsReload)
		return true;

	if (nFileState & CNppScriptList::fsfWasReloaded)
	{
		nFileState ^= CNppScriptList::fsfWasReloaded;
		ScriptsList.SetFileState(nFileState);
		return true;
	}

	return false;
}


int findStrInComboBox(const QString& str, const QComboBox* cb)
{
	if (str.isEmpty())
		return -1;
	for (int i = 0; i < cb->count(); i++)
	{
		if (cb->itemText(i).compare(str, Qt::CaseInsensitive) == 0)
			return i;
	}
	return -1;
}


// the script name box of "Save...": returns the saved name, or an empty string
QString runScriptNameDlg(QDialog* parent, QComboBox* cbScriptNames, ScriptEdit* edScript, const QString& nameToSave,
		bool& deletedShown)
{
	QDialog dlg(parent);
	dlg.setObjectName(QStringLiteral("NppExecScriptName"));
	dlg.setWindowTitle(QStringLiteral("Script name"));

	auto* gb = new QGroupBox(QStringLiteral("Script name:"), &dlg);
	auto* cb = new QComboBox(gb);
	cb->setObjectName(QStringLiteral("scriptName"));
	cb->setEditable(true);
	cb->setInsertPolicy(QComboBox::NoInsert);
	cb->setMinimumWidth(260);
	(new QVBoxLayout(gb))->addWidget(cb);

	auto* btSave = new QPushButton(QStringLiteral("Save"), &dlg);
	btSave->setObjectName(QStringLiteral("save"));
	btSave->setDefault(true);
	auto* btDelete = new QPushButton(QStringLiteral("Delete"), &dlg);
	btDelete->setObjectName(QStringLiteral("delete"));
	auto* btCancel = new QPushButton(QStringLiteral("Cancel"), &dlg);
	btCancel->setObjectName(QStringLiteral("cancel"));
	auto* row = new QHBoxLayout;
	row->addStretch();
	row->addWidget(btSave);
	row->addWidget(btDelete);
	row->addWidget(btCancel);
	auto* layout = new QVBoxLayout(&dlg);
	layout->addWidget(gb);
	layout->addLayout(row);

	for (int i = 0; i < cbScriptNames->count(); i++)
	{
		const QString name = cbScriptNames->itemText(i);
		if (name.compare(qs(TEMP_SCRIPT_NAME), Qt::CaseInsensitive) != 0)
			cb->addItem(name);
	}
	if (!nameToSave.isEmpty())
	{
		int i = findStrInComboBox(nameToSave, cb);
		if (i < 0)
		{
			cb->addItem(nameToSave);
			i = cb->count() - 1;
		}
		cb->setCurrentIndex(i);
	}
	else
	{
		cb->setCurrentIndex(-1);
		cb->setEditText(QString());
	}
	btDelete->setEnabled(!nameToSave.isEmpty());

	auto updateDelete = [&] { btDelete->setEnabled(findStrInComboBox(cb->currentText(), cb) >= 0); };
	QObject::connect(cb, &QComboBox::editTextChanged, &dlg, updateDelete);
	QObject::connect(cb, &QComboBox::currentIndexChanged, &dlg, updateDelete);

	QString saved;
	const QString warnTitle = QStringLiteral("NppExec::SaveScript Warning");

	QObject::connect(btSave, &QPushButton::clicked, &dlg, [&] {
		const QString name = cb->currentText();
		if (name.isEmpty())
		{
			QMessageBox::warning(&dlg, warnTitle, QStringLiteral("Script name is empty"));
			cb->setFocus();
			return;
		}
		if (name[0].isSpace())
		{
			QMessageBox::warning(&dlg, warnTitle, QStringLiteral("Script name can't contain leading space characters"));
			cb->setFocus();
			return;
		}
		if (name.compare(qs(TEMP_SCRIPT_NAME), Qt::CaseInsensitive) == 0)
		{
			QMessageBox::warning(&dlg, warnTitle, qs(TEMP_SCRIPT_NAME) + QStringLiteral(" is a reserved name"));
			cb->setFocus();
			return;
		}

		CNppScript Script;
		for (const QString& line : scriptLines(edScript))
			Script.GetCmdList().Add(ts(line));
		Runtime::GetNppExec().m_ScriptsList.AddScript(ts(name), Script);
		Runtime::GetNppExec().SaveScripts(CNppExec::ssfSaveLastScript);
		saved = name;
		dlg.accept();
	});

	QObject::connect(btDelete, &QPushButton::clicked, &dlg, [&] {
		const QString name = cb->currentText();
		if (QMessageBox::question(&dlg, QStringLiteral("NppExec::DeleteScript Confirmation"),
				QStringLiteral("Are you sure you want to delete this script:\n  \"%1\" ?").arg(name)) != QMessageBox::Yes)
			return;

		const int i = findStrInComboBox(name, cb);
		if (i >= 0)
		{
			cb->removeItem(i);
			cb->setCurrentIndex(-1);
			cb->setEditText(QString());
			btDelete->setEnabled(false);
			const int k = cbScriptNames->currentIndex();
			const int j = findStrInComboBox(name, cbScriptNames);
			if (j >= 0)
			{
				const QSignalBlocker blocker(cbScriptNames);
				cbScriptNames->removeItem(j);
				if (k == j)
				{
					cbScriptNames->setCurrentIndex(0); // <temporary script>
					deletedShown = true;
				}
			}
		}
		cb->setFocus();
		Runtime::GetNppExec().m_ScriptsList.DeleteScript(ts(name));
	});

	QObject::connect(btCancel, &QPushButton::clicked, &dlg, &QDialog::reject);

	cb->setFocus();
	dlg.exec();
	return saved;
}

} // anonymous namespace


INT_PTR RunDoExecDlg()
{
	CNppExec& NppExec = Runtime::GetNppExec();
	CStaticOptionsManager& Options = NppExec.GetOptions();
	static QString s_prevScriptName;

	const bool bScriptFileChanged = isScriptFileChanged();

	QDialog dlg(nplxDialogParent());
	dlg.setObjectName(QStringLiteral("NppExecDoExec"));
	dlg.setSizeGripEnabled(true);

	auto* edScript = new ScriptEdit(&dlg);
	if (NppExec._execdlgFont)
		edScript->setFont(fontFromLogFont(*static_cast<const LOGFONTW*>(NppExec._execdlgFont)));

	if (Options.GetBool(OPTB_EXECDLG_USEEDITORCOLORS))
	{
		QPalette p = edScript->palette();
		p.setColor(QPalette::Text, colorOf(static_cast<COLORREF>(NppExec.SendNppMsg(NPPM_GETEDITORDEFAULTFOREGROUNDCOLOR))));
		p.setColor(QPalette::Base, colorOf(static_cast<COLORREF>(NppExec.SendNppMsg(NPPM_GETEDITORDEFAULTBACKGROUNDCOLOR))));
		edScript->setPalette(p);
	}

	auto* cbScripts = new QComboBox(&dlg);
	cbScripts->setObjectName(QStringLiteral("scripts"));
	cbScripts->setMinimumContentsLength(24);
	auto* btOK = new QPushButton(QStringLiteral("OK"), &dlg);
	btOK->setObjectName(QStringLiteral("ok"));
	btOK->setAutoDefault(false);
	auto* btSave = new QPushButton(QStringLiteral("Save..."), &dlg);
	btSave->setObjectName(QStringLiteral("save"));
	btSave->setAutoDefault(false);
	auto* btCancel = new QPushButton(QStringLiteral("Cancel"), &dlg);
	btCancel->setObjectName(QStringLiteral("cancel"));
	btCancel->setAutoDefault(false);

	auto* row = new QHBoxLayout;
	row->addWidget(cbScripts, 1);
	row->addSpacing(12);
	row->addWidget(btOK);
	row->addWidget(btSave);
	row->addWidget(btCancel);
	auto* layout = new QVBoxLayout(&dlg);
	layout->addWidget(new QLabel(QStringLiteral("Command(s):"), &dlg));
	layout->addWidget(edScript, 1);
	layout->addLayout(row);

	// the script names: the temporary script, then the saved ones (sorted, as upstream's CBS_SORT)
	cbScripts->addItem(qs(TEMP_SCRIPT_NAME));
	{
		QStringList names;
		CListT<tstr> ScriptNamesList = NppExec.m_ScriptsList.GetScriptNames();
		for (CListItemT<tstr>* p = ScriptNamesList.GetFirst(); p; p = p->GetNext())
			names << qs(p->GetItem());
		names.sort(Qt::CaseInsensitive);
		cbScripts->addItems(names);
	}

	auto showScriptText = [&](const QString& name) {
		CNppScript Script;
		CNppScript* pScript;
		if (name.compare(qs(TEMP_SCRIPT_NAME), Qt::CaseInsensitive) == 0)
		{
			pScript = &NppExec.m_TempScript;
		}
		else
		{
			NppExec.m_ScriptsList.GetScript(ts(name), Script);
			pScript = &Script;
		}
		QStringList lines;
		for (CListItemT<tstr>* p = pScript->GetCmdList().GetFirst(); p; p = p->GetNext())
			lines << qs(p->GetItem());
		edScript->setPlainText(lines.join(QLatin1Char('\n')));
		edScript->document()->setModified(false);
	};

	const int ind = Options.GetInt(OPTI_SELECTED_SCRIPT);
	if (ind >= 0 && ind < cbScripts->count())
	{
		cbScripts->setCurrentIndex(ind);
		s_prevScriptName = cbScripts->itemText(ind);
	}
	else
	{
		s_prevScriptName.clear();
	}
	if (s_prevScriptName.isEmpty())
	{
		s_prevScriptName = qs(TEMP_SCRIPT_NAME);
		cbScripts->setCurrentIndex(0);
	}
	showScriptText(s_prevScriptName);

	QObject::connect(cbScripts, &QComboBox::currentIndexChanged, &dlg, [&](int) {
		s_prevScriptName = cbScripts->currentText();
		showScriptText(s_prevScriptName);
	});

	QString title = qs(EXECUTE_DLG_TITLE);
	if (bScriptFileChanged)
	{
		title += QStringLiteral(" *");
		if (NppExec.m_ScriptsList.GetFileState() == CNppScriptList::fsfWasReloaded)
			NppExec.m_ScriptsList.SetFileState(0);
	}
	dlg.setWindowTitle(title);

	// the size of the last time
	const int w = Options.GetInt(OPTI_DOEXECDLG_WIDTH);
	const int h = Options.GetInt(OPTI_DOEXECDLG_HEIGHT);
	dlg.resize(w > 0 ? w : 640, h > 0 ? h : 320);

	// stores the script: the command list to run (bUpdateCmdList) and/or the modified script
	auto onOK = [&](bool bUpdateCmdList) {
		const bool bModified = edScript->document()->isModified();
		if (!bUpdateCmdList && !bModified)
			return;

		const QString name = cbScripts->currentText();
		CNppScript Script;
		CNppScript* pScript;
		const bool bTempScript = (name.compare(qs(TEMP_SCRIPT_NAME), Qt::CaseInsensitive) == 0);
		pScript = bTempScript ? &NppExec.m_TempScript : &Script;

		CListT<tstr> CmdList;
		if (bModified)
			pScript->GetCmdList().DeleteAll();
		for (const QString& line : scriptLines(edScript))
		{
			if (bUpdateCmdList)
				CmdList.Add(ts(line));
			if (bModified)
				pScript->GetCmdList().Add(ts(line));
		}

		if (bUpdateCmdList)
			NppExec.SetCmdList(CmdList);

		if (bModified)
		{
			if (bTempScript)
				NppExec.m_TempScriptIsModified = true;
			else
				NppExec.m_ScriptsList.AddScript(ts(name), Script);
		}

		if (NppExec.m_bAnotherNppExecDllExists)
			NppExec.SaveScripts(0);
	};

	INT_PTR result = 0;
	auto run = [&] {
		if (edScript->popupVisible())
		{
			edScript->pickWord();
			return;
		}
		if (cbScripts->currentIndex() >= 0)
			Options.SetInt(OPTI_SELECTED_SCRIPT, cbScripts->currentIndex());
		onOK(true);
		result = 1;
		dlg.accept();
	};
	QObject::connect(btOK, &QPushButton::clicked, &dlg, run);
	QObject::connect(btCancel, &QPushButton::clicked, &dlg, &QDialog::reject);

	QObject::connect(btSave, &QPushButton::clicked, &dlg, [&] {
		QString nameToSave;
		if (cbScripts->currentIndex() >= 0)
		{
			nameToSave = cbScripts->currentText();
			if (nameToSave.compare(qs(TEMP_SCRIPT_NAME), Qt::CaseInsensitive) == 0)
				nameToSave.clear();
		}

		btOK->setEnabled(false);
		btSave->setEnabled(false);
		btCancel->setEnabled(false);

		bool deletedShown = false;
		const QString saved = runScriptNameDlg(&dlg, cbScripts, edScript, nameToSave, deletedShown);
		if (deletedShown)
		{
			s_prevScriptName = qs(TEMP_SCRIPT_NAME);
			showScriptText(s_prevScriptName);
		}
		if (!saved.isEmpty())
		{
			int j = findStrInComboBox(saved, cbScripts);
			const QSignalBlocker blocker(cbScripts);
			if (j < 0)
			{
				cbScripts->addItem(saved);
				j = cbScripts->count() - 1;
			}
			cbScripts->setCurrentIndex(j);
			s_prevScriptName = saved;
			edScript->document()->setModified(false);
		}

		btOK->setEnabled(true);
		btSave->setEnabled(true);
		btCancel->setEnabled(true);
		btSave->setFocus();
	});

	// Ctrl+Enter runs, Esc closes the completion popup first
	class KeyFilter : public QObject
	{
	public:
		std::function<bool(QKeyEvent*)> handler;
		using QObject::QObject;

	protected:
		bool eventFilter(QObject*, QEvent* e) override
		{
			if (e->type() == QEvent::KeyPress)
				return handler(static_cast<QKeyEvent*>(e));
			return false;
		}
	};
	auto* filter = new KeyFilter(&dlg);
	filter->handler = [&](QKeyEvent* e) {
		if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && (e->modifiers() & Qt::ControlModifier))
		{
			run();
			return true;
		}
		if (e->key() == Qt::Key_Escape && edScript->popupVisible())
		{
			edScript->hidePopup();
			return true;
		}
		return false;
	};
	dlg.installEventFilter(filter);
	edScript->installEventFilter(filter);

	cbScripts->setFocus();
	dlg.exec();

	Options.SetInt(OPTI_DOEXECDLG_WIDTH, dlg.width());
	Options.SetInt(OPTI_DOEXECDLG_HEIGHT, dlg.height());

	return result;
}
