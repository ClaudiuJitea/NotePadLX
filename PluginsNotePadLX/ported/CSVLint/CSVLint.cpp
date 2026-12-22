// CSV Lint for NotePadLX
// Copyright (C) Bas de Reuver. GNU General Public License v3, see LICENSE.
// https://github.com/BdR76/CSVLint/
//
// CSV Lint 0.4.9.1 (C#) rewritten in C++ on the plugin kit and Qt, following upstream's sources:
//  - Main.cs: the same 11 menu items in the same order, the CSVLint.xml styles file created in the plugins config
//    folder on first use (the four color presets, the light one active, or the dark neon one in dark mode), the csv
//    metadata of every file (from its schema.ini section, or detected from the first lines and, for CSVLint files,
//    from all the data), set on the lexer at every buffer activation and language change, the [Toggle] language
//    button, the docking window opened automatically on csv files (DockAutoOpen).
//  - PluginInfrastructure/Lexer.cs: the "CSVLint" lexer (CsvLexer.cpp) with the separator, separatorcolor,
//    skiplines, commentchar and fixedwidths properties, the column colors cycling through the ColumnColor styles
//    defined in CSVLint.xml.
//  - CsvLint/*.cs (CsvDefinition.cpp, CsvAnalyze.cpp, CsvEdit.cpp, CsvGenerateCode.cpp): the metadata and its
//    schema.ini format, the detection of separator, header, column widths and datatypes, the data validation, the
//    analyze report, reformat, sort, add column, select (distinct) columns, convert to SQL / XML / JSON / HTML and
//    the generated schema.ini, W3C schema JSON, data dictionary, Python, R and PowerShell scripts.
//  - Tools/Settings.cs: "CSV Lint.ini" in the plugins config folder, the same sections, keys, defaults and
//    descriptions; the settings dialog with the Analyze, Edit and General properties and the Highlighting menu.
//  - Forms/*.cs: the CSV Lint docking window and the dialogs (detect columns manually, reformat, sort, add new
//    column(s), select columns, convert data, generate metadata), the last used options kept in the UserDialogs
//    section as upstream.
// NPLX: the .NET DateTime formats (ParseExact / ToString with the invariant culture and TwoDigitYearMax) are
//       implemented for the specifiers the plug-in uses (d M y h H m s f F t, quotes and escapes).
// NPLX: the generated texts name NotePadLX ("NotePadLX CSV Lint plug-in: v0.4.9.1") and use the new document's
//       end of line; schema.ini is written with LF line ends.
// NPLX: XML values are escaped once (upstream escaped them before XmlWriter did again, giving "&amp;amp;"), and the
//       string escapes are the XML ones (&#10; &#13; &#09; &quot; &apos;); an HTML batch closes only its table
//       (upstream also closed body and html after every batch); the PowerShell fixed width "skip lines" loop is
//       written (upstream's format string threw on its braces).
// NPLX: no toolbar or tab icons (upstream's bitmaps are its own artwork), the window buttons have text labels; the
//       light and dark colors of the dialogs come from NotePadLX's Qt theme (upstream painted them itself).
// NPLX: [Documentation] and the dialogs' help buttons open upstream's documentation pages in the browser.

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBlock>
#include <QToolButton>
#include <QVBoxLayout>

#include <cstring>
#include <map>
#include <string>

#include "CsvLint.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "menuCmdID.h"
#include "nplx_port_info.h"

using nplx::host;

namespace csvlint
{

namespace
{
const char* const kDocsUrl = "https://github.com/BdR76/CSVLint/tree/master/docs";

QWidget* mainWindow()
{
	return static_cast<QWidget*>(host().data()._nppHandle);
}

std::map<QString, CsvDefinition> g_fileCsvDef;
} // namespace

// ---------------------------------------------------------------------------------------------------------------
// the host side

QString documentText()
{
	const std::string bytes = host().text();
	if (host().sci(SCI_GETCODEPAGE) == SC_CP_UTF8)
		return QString::fromUtf8(bytes.data(), static_cast<qsizetype>(bytes.size()));
	return QString::fromLatin1(bytes.data(), static_cast<qsizetype>(bytes.size()));
}

void setDocumentText(const QString& text)
{
	const QByteArray bytes = host().sci(SCI_GETCODEPAGE) == SC_CP_UTF8 ? text.toUtf8() : text.toLatin1();
	host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(bytes.constData()));
}

QString currentFilePath()
{
	return QString::fromStdString(host().currentPath());
}

QString editorEol()
{
	switch (host().sci(SCI_GETEOLMODE))
	{
	case SC_EOL_CR:
		return QStringLiteral("\r");
	case SC_EOL_LF:
		return QStringLiteral("\n");
	default:
		return QStringLiteral("\r\n");
	}
}

void fileNew()
{
	host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
}

void setCurrentLanguage(int langType)
{
	host().npp(NPPM_SETCURRENTLANGTYPE, 0, langType);
}

QString pluginVersion()
{
	return QString::fromLatin1(NPLX_PORT_VERSION);
}

QStringList scriptInfo()
{
	static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	const QDateTime now = QDateTime::currentDateTime();
	const QString date = QStringLiteral("%1-%2-%3 %4")
		.arg(now.date().day(), 2, 10, QLatin1Char('0'))
		.arg(QString::fromLatin1(months[now.date().month() - 1]))
		.arg(now.date().year())
		.arg(now.time().toString(QStringLiteral("HH:mm")));
	return {QStringLiteral("NotePadLX CSV Lint plug-in: v") + pluginVersion(), QStringLiteral("File: ") + fileNameOf(currentFilePath()),
		QStringLiteral("Date: ") + date};
}

void showMessage(const QString& title, const QString& text, bool warning)
{
	nplx::messageBox(title.toStdString(), text.toStdString(), warning);
}

namespace
{
// Main.CsvLanguageId: the LangType NotePadLX gave the CSVLint lexer
int csvLanguageId()
{
	static int id = -2;
	if (id == -2)
	{
		id = -1;
		for (int langId = L_EXTERNAL; langId < L_EXTERNAL + 60; ++langId)
		{
			char name[128] = {};
			host().npp(NPPM_GETLANGUAGENAME_UTF8, static_cast<WPARAM>(langId), reinterpret_cast<LPARAM>(name));
			if (std::strcmp(name, "CSVLint") == 0)
			{
				id = langId;
				break;
			}
		}
	}
	return id;
}

int currentLangType()
{
	int lang = -1;
	host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
	return lang;
}

// ILexer.Lex: the last style that differs from the next one (styles not in CSVLint.xml are the default style)
void detectLexerColors()
{
	int bgPrev = -1, fgPrev = -1;
	for (int stl = 32; stl > 0; stl--)
	{
		const int bg = static_cast<int>(host().sci(SCI_STYLEGETBACK, static_cast<WPARAM>(stl)));
		const int fg = static_cast<int>(host().sci(SCI_STYLEGETFORE, static_cast<WPARAM>(stl)));
		if (stl != 32 && (bg != bgPrev || fg != fgPrev))
		{
			g_lexerColorsMax = stl;
			return;
		}
		bgPrev = bg;
		fgPrev = fg;
	}
}

void setLexerProperties(const CsvDefinition& csvdef)
{
	auto set = [](const char* key, const QString& value) {
		const QByteArray v = value.toUtf8();
		host().sci(SCI_SETPROPERTY, reinterpret_cast<WPARAM>(key), reinterpret_cast<LPARAM>(v.constData()));
	};
	set("separator", csvdef.Separator == QChar(0) ? QString() : QString(csvdef.Separator));
	set("separatorcolor", settings().SeparatorColor ? QStringLiteral("1") : QStringLiteral("0"));
	set("skiplines", QString::number(csvdef.SkipLines));
	set("commentchar", csvdef.CommentChar == QChar(0) ? QString() : QString(csvdef.CommentChar));
	if (csvdef.Separator == QChar(0) && csvdef.hasFieldWidths)
	{
		QStringList widths;
		for (const int w : csvdef.FieldWidths)
			widths << QString::number(w);
		set("fixedwidths", widths.join(QLatin1Char(',')));
	}
	host().sci(SCI_SETIDLESTYLING, SC_IDLESTYLING_ALL);
}

bool tryGetCurrentCsvDef(CsvDefinition*& csvdef)
{
	const auto it = g_fileCsvDef.find(currentFilePath());
	if (it == g_fileCsvDef.end())
		return false;
	csvdef = &it->second;
	return true;
}

bool checkValidCsvDef(const CsvDefinition& csvdef, const QString& what)
{
	if (csvdef.Fields.empty() || (csvdef.Fields[0].DataType == ColumnType::String && csvdef.Fields[0].MaxWidth >= 9999))
	{
		showMessage(QStringLiteral("Missing csv metadata"),
			QStringLiteral("Cannot %1 without valid csv metadata.\nOpen the CSV Lint window, press [Detect columns] and try again.").arg(what));
		return false;
	}
	return true;
}

QString iniText(CsvDefinition& csvdef)
{
	return csvdef.GetIniLines().replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
}

void openDocs(const QString& section)
{
	nplx::openUrl((QString::fromLatin1(kDocsUrl) + (section.isEmpty() ? QString() : QLatin1Char('#') + section)).toStdString());
}

// ---------------------------------------------------------------------------------------------------------------
// Main.CreateLexerXML: CSVLint.xml with the four color presets, the inactive ones commented out

const int kColorsPerSet = 13;
const int kDefaultColorsets[] = {
	0x000000, 0xFFFFFF, 0x000000, 0xC0EFFF, 0x000000, 0xFFFFC0, 0x000000, 0xFFE0FF, 0x000000, 0xA0FFA0, 0x000000, 0xFFC0E0,
	0x000000, 0xA0FFFF, 0x000000, 0xFFE0C0, 0x000000, 0xD0D0FF, 0x000000, 0xCFFFA0, 0x000000, 0xFFACFF, 0x000000, 0x80FFBF,
	0x000000, 0xFFC0C0, // light mode (background colors)
	0x000000, 0xFFFFFF, 0x186CC0, 0xFFFFFF, 0x909000, 0xFFFFFF, 0x6C18C0, 0xFFFFFF, 0x18C018, 0xFFFFFF, 0xC0186C, 0xFFFFFF,
	0x00A0A0, 0xFFFFFF, 0xC06C18, 0xFFFFFF, 0x1818C0, 0xFFFFFF, 0x6CC018, 0xFFFFFF, 0xC018C0, 0xFFFFFF, 0x10A060, 0xFFFFFF,
	0xC01818, 0xFFFFFF, // light mode (foreground colors)
	0xDCDCCC, 0x3F3F3F, 0xA0B8D0, 0x3F3F3F, 0xD0D0A0, 0x3F3F3F, 0xB8A0D0, 0x3F3F3F, 0xA0D0A0, 0x3F3F3F, 0xD0A0B8, 0x3F3F3F,
	0xA0D0D0, 0x3F3F3F, 0xD0B8A0, 0x3F3F3F, 0xA0A0D0, 0x3F3F3F, 0xB8D0A0, 0x3F3F3F, 0xD0A0D0, 0x3F3F3F, 0xA0D0B8, 0x3F3F3F,
	0xD0A0A0, 0x3F3F3F, // dark mode (pastel)
	0xFFFFFF, 0x3F3F3F, 0x80BFFF, 0x002850, 0xFFFF80, 0x505000, 0xFFB0FF, 0x280050, 0x80FF80, 0x005000, 0xFF90CF, 0x500028,
	0x80FFFF, 0x005050, 0xFFBF80, 0x502800, 0xC0C0FF, 0x000050, 0xBFFF80, 0x285000, 0xFF80FF, 0x500050, 0x80FFBF, 0x005028,
	0xFF9090, 0x500000, // dark mode (neon)
};

QString lexerXmlPath()
{
	return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/CSVLint.xml");
}

bool createLexerXml(const QString& filename, int presetidx)
{
	static const char* const presets[] = {"light mode (background colors)", "light mode (foreground colors)", "dark mode (pastel)", "dark mode (neon)"};
	static const char* const tags[] = {"instre1", "instre2", "type1", "type2", "type3", "type4", "type5", "type6"};
	QString x = QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<NotepadPlus>\n\t<Languages>\n"
		"\t\t<Language name=\"CSVLint\" ext=\"csv\" commentLine=\"#\" commentStart=\"#[\" commentEnd=\"]#\">\n");
	for (const char* t : tags)
		x += QStringLiteral("\t\t\t<Keywords name=\"%1\" />\n").arg(QString::fromLatin1(t));
	x += QStringLiteral("\t\t</Language>\n\t</Languages>\n\t<LexerStyles>\n"
		"\t\t<LexerType name=\"CSVLint\" desc=\"CSV Lint\" excluded=\"no\" ext=\"ssv tsv skv\">");
	int coloridx = 0;
	for (int ps = 0; ps < 4; ps++)
	{
		x += QStringLiteral("\n\t\t\t<!--%1-->").arg(QString::fromLatin1(presets[ps]));
		if (presetidx != ps)
			x += QStringLiteral("\n<!--");
		for (int i = 0; i < kColorsPerSet; i++)
		{
			const QString name = i == 0 ? QStringLiteral("Default") : QStringLiteral("ColumnColor%1").arg(i);
			const QString fg = QStringLiteral("%1").arg(kDefaultColorsets[coloridx], 6, 16, QLatin1Char('0')).toUpper();
			const QString bg = QStringLiteral("%1").arg(kDefaultColorsets[coloridx + 1], 6, 16, QLatin1Char('0')).toUpper();
			const QString bold = ps == 0 || i == 0 ? QStringLiteral("0") : QStringLiteral("1");
			x += QStringLiteral("\n\t\t\t<WordsStyle styleID=\"%1\" name=\"%2\" fgColor=\"%3\" bgColor=\"%4\" fontName=\"\" fontStyle=\"%5\" />")
				.arg(i).arg(name, fg, bg, bold);
			coloridx += 2;
		}
		if (presetidx != ps)
			x += QStringLiteral("\n-->");
	}
	x += QStringLiteral("\n\t\t</LexerType>\n\t</LexerStyles>\n</NotepadPlus>\n");
	QDir().mkpath(QFileInfo(filename).absolutePath());
	QSaveFile f(filename);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	f.write(x.toUtf8());
	return f.commit();
}

void tryCreateLexerXml(int presetidx, bool overwrite)
{
	const QString filename = lexerXmlPath();
	if (!QFile::exists(filename) || overwrite)
	{
		if (presetidx == -1)
			presetidx = host().npp(NPPM_ISDARKMODEENABLED) ? 3 : 0;
		if (!createLexerXml(filename, presetidx))
			showMessage(QStringLiteral("Error saving CSVLint.xml"),
				QStringLiteral("Unable to create CSV Lint.xml in folder %1").arg(QFileInfo(filename).absolutePath()), true);
	}
}

void refreshFromSettings()
{
	if (settings().TransparentCursor && host().sci(SCI_GETCARETLINEBACKALPHA) == SC_ALPHA_NOALPHA)
	{
		host().sci(SCI_SETCARETLINEBACKALPHA, 16 + 8);
		host().sci(SCI_SETCARETLINEBACK, 0);
		host().sci(SCI_SETCARETLINELAYER, SC_LAYER_UNDER_TEXT);
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/CsvEditFormBase.cs: title, help button, Ok / Cancel

class EditForm : public QDialog
{
public:
	EditForm(const QString& name, const QString& title, const QString& helpSection) : QDialog(mainWindow())
	{
		setObjectName(name);
		setWindowTitle(title);
		auto* outer = new QVBoxLayout(this);
		auto* head = new QHBoxLayout();
		auto* lblTitle = new QLabel(title, this);
		lblTitle->setObjectName(QStringLiteral("lblTitle"));
		QFont f = lblTitle->font();
		f.setBold(true);
		f.setPointSizeF(f.pointSizeF() * 1.3);
		lblTitle->setFont(f);
		auto* help = new QToolButton(this);
		help->setObjectName(QStringLiteral("picHelpIcon"));
		help->setText(QStringLiteral("?"));
		help->setToolTip(QStringLiteral("View documentation on ") + title);
		connect(help, &QToolButton::clicked, this, [helpSection] { openDocs(helpSection); });
		head->addWidget(lblTitle, 1);
		head->addWidget(help);
		outer->addLayout(head);
		auto* line = new QFrame(this);
		line->setFrameShape(QFrame::HLine);
		outer->addWidget(line);
		content = new QVBoxLayout();
		outer->addLayout(content, 1);
		auto* buttons = new QHBoxLayout();
		buttons->addStretch(1);
		btnOk = new QPushButton(QStringLiteral("Ok"), this);
		btnOk->setObjectName(QStringLiteral("btnOk"));
		btnOk->setDefault(true);
		btnCancel = new QPushButton(QStringLiteral("Cancel"), this);
		btnCancel->setObjectName(QStringLiteral("btnCancel"));
		buttons->addWidget(btnOk);
		buttons->addWidget(btnCancel);
		outer->addLayout(buttons);
		connect(btnOk, &QPushButton::clicked, this, [this] {
			onOk();
			accept();
		});
		connect(btnCancel, &QPushButton::clicked, this, &QDialog::reject);
	}

protected:
	virtual void onOk() {}
	QVBoxLayout* content = nullptr;
	QPushButton* btnOk = nullptr;
	QPushButton* btnCancel = nullptr;
};

template<typename T>
T* named(T* w, const char* name)
{
	w->setObjectName(QString::fromLatin1(name));
	return w;
}

QStringList separatorItems()
{
	return {QStringLiteral(","), QStringLiteral("{Tab}"), QStringLiteral(";"), QStringLiteral("|"), QStringLiteral("{Fixed width}")};
}

// ---- Forms/DetectColumnsForm.cs
class DetectColumnsForm : public EditForm
{
public:
	QChar Separator;
	QString ManWidths;
	bool HeaderNames = false;
	int SkipLines = 0;
	QChar CommentChar;

	DetectColumnsForm() : EditForm(QStringLiteral("CSVLintDetectColumns"), QStringLiteral("Detect columns manually"), QStringLiteral("detect-columns"))
	{
		auto* grid = new QGridLayout();
		grid->addWidget(new QLabel(QStringLiteral("Column separator"), this), 0, 0);
		cmbColumnSeparator = named(new QComboBox(this), "cmbColumnSeparator");
		cmbColumnSeparator->setEditable(true);
		cmbColumnSeparator->addItems(separatorItems());
		grid->addWidget(cmbColumnSeparator, 0, 1, 1, 2);
		lblFixedWidthPos = new QLabel(QStringLiteral("Column end positions (optional)"), this);
		grid->addWidget(lblFixedWidthPos, 1, 0);
		txtFixedWidthPos = named(new QLineEdit(this), "txtFixedWidthPos");
		grid->addWidget(txtFixedWidthPos, 1, 1);
		btnFixedWidthPos = named(new QPushButton(QStringLiteral(".."), this), "btnFixedWidthPos");
		btnFixedWidthPos->setToolTip(QStringLiteral("Column end positions based on current column widths\n(right-click for columns widths instead)"));
		btnFixedWidthPos->setContextMenuPolicy(Qt::CustomContextMenu);
		grid->addWidget(btnFixedWidthPos, 1, 2);
		chkHeaderNames = named(new QCheckBox(QStringLiteral("Header names, first line contains column names"), this), "chkHeaderNames");
		grid->addWidget(chkHeaderNames, 2, 0, 1, 3);
		chkSkipLines = named(new QCheckBox(QStringLiteral("Skip first lines"), this), "chkSkipLines");
		grid->addWidget(chkSkipLines, 3, 0);
		numSkipLines = named(new QSpinBox(this), "numSkipLines");
		numSkipLines->setRange(0, 9999);
		grid->addWidget(numSkipLines, 3, 1);
		chkCommentChar = named(new QCheckBox(QStringLiteral("Comment lines start with"), this), "chkCommentChar");
		grid->addWidget(chkCommentChar, 4, 0);
		txtCommentChar = named(new QLineEdit(this), "txtCommentChar");
		txtCommentChar->setMaxLength(1);
		grid->addWidget(txtCommentChar, 4, 1);
		content->addLayout(grid);

		const Settings& s = settings();
		cmbColumnSeparator->setCurrentText(s.DetectColumnSep);
		txtFixedWidthPos->setText(s.DetectColumnWidths);
		chkHeaderNames->setChecked(s.DetectColumnHeader);
		chkSkipLines->setChecked(s.DetectSkipLines);
		numSkipLines->setValue(s.DetectSkipLinesCount);
		chkCommentChar->setChecked(s.DetectCommentChar);
		txtCommentChar->setText(s.CommentCharacter == QChar(0) ? QString() : QString(s.CommentCharacter));
		auto toggle = [this] {
			const bool fixed = cmbColumnSeparator->currentIndex() == 4 || cmbColumnSeparator->currentText() == QLatin1String("{Fixed width}");
			lblFixedWidthPos->setEnabled(fixed);
			txtFixedWidthPos->setEnabled(fixed);
			btnFixedWidthPos->setEnabled(fixed);
			numSkipLines->setEnabled(chkSkipLines->isChecked());
			txtCommentChar->setEnabled(chkCommentChar->isChecked());
		};
		toggle();
		connect(cmbColumnSeparator, &QComboBox::currentTextChanged, this, toggle);
		connect(chkSkipLines, &QCheckBox::toggled, this, toggle);
		connect(chkCommentChar, &QCheckBox::toggled, this, toggle);
		connect(btnFixedWidthPos, &QPushButton::clicked, this, [this] { pasteWidths(true); });
		connect(btnFixedWidthPos, &QWidget::customContextMenuRequested, this, [this] { pasteWidths(false); });
		connect(this, &QDialog::finished, this, [this] { closing(); });
	}

private:
	void pasteWidths(bool abspos)
	{
		const QString poswid = abspos ? QStringLiteral("end positions") : QStringLiteral("widths");
		if (!nplx::askYesNo(("Paste " + poswid).toStdString(), ("Paste column " + poswid + " based on the current column widths?").toStdString()))
			return;
		CsvDefinition* csvdef = nullptr;
		if (tryGetCurrentCsvDef(csvdef))
			txtFixedWidthPos->setText(csvdef->GetColumnWidths(abspos));
	}

	QString processedColWidths() const
	{
		QString strvalues = txtFixedWidthPos->text();
		strvalues.replace(QLatin1Char(' '), QLatin1Char(',')).replace(QLatin1Char(';'), QLatin1Char(',')).replace(QStringLiteral(",,"), QStringLiteral(","));
		QList<int> ints;
		for (const QString& f : strvalues.split(QLatin1Char(',')))
		{
			int v = 0;
			if (tryParseInt(f, v))
				ints << v;
		}
		int cl = 0; // larger before smaller: widths, make them end positions
		for (int i = 0; i < ints.size() - 1; i++)
			for (int j = i + 1; j < ints.size(); j++)
				if (ints.at(i) >= ints.at(j))
					cl++;
		if (cl > 0)
		{
			int endpos = 0;
			for (int& v : ints)
			{
				endpos += v;
				v = endpos;
			}
		}
		QString ret;
		if (!ints.isEmpty())
		{
			if (ints.at(0) == 0)
				ints.removeAt(0);
			for (int i = 0; i < ints.size(); i++)
				ret += (i > 0 ? QStringLiteral(",") : QString()) + QString::number(ints.at(i));
		}
		return ret;
	}

	void closing()
	{
		const QString sepText = cmbColumnSeparator->currentText();
		Separator = sepText.isEmpty() ? QChar(0) : sepText.at(0);
		ManWidths = processedColWidths();
		HeaderNames = chkHeaderNames->isChecked();
		SkipLines = chkSkipLines->isChecked() ? numSkipLines->value() : 0;
		CommentChar = chkCommentChar->isChecked() && !txtCommentChar->text().isEmpty() ? txtCommentChar->text().at(0) : QChar(0);
		if (sepText == QLatin1String("{Tab}"))
			Separator = QLatin1Char('\t');
		if (sepText == QLatin1String("{Fixed width}"))
			Separator = QChar(0);
	}

	void onOk() override
	{
		Settings& s = settings();
		s.DetectColumnSep = cmbColumnSeparator->currentText();
		s.DetectColumnWidths = txtFixedWidthPos->text().replace(QLatin1Char(' '), QLatin1Char(',')).replace(QStringLiteral(",,"), QStringLiteral(","));
		s.DetectColumnHeader = chkHeaderNames->isChecked();
		s.DetectSkipLines = chkSkipLines->isChecked();
		s.DetectSkipLinesCount = numSkipLines->value();
		s.DetectCommentChar = chkCommentChar->isChecked();
		if (chkCommentChar->isChecked() && !txtCommentChar->text().isEmpty())
			s.CommentCharacter = txtCommentChar->text().at(0);
		s.saveToIniFile();
	}

	QComboBox* cmbColumnSeparator;
	QLabel* lblFixedWidthPos;
	QLineEdit* txtFixedWidthPos;
	QPushButton* btnFixedWidthPos;
	QCheckBox* chkHeaderNames;
	QCheckBox* chkSkipLines;
	QSpinBox* numSkipLines;
	QCheckBox* chkCommentChar;
	QLineEdit* txtCommentChar;
};

// ---- Forms/ReformatForm.cs
class ReformatForm : public EditForm
{
public:
	QString NewSeparator, NewDataTime, NewDecimal, ReplaceCrLf;
	bool UpdateSeparator = false;
	bool alignVertically = false;

	ReformatForm() : EditForm(QStringLiteral("CSVLintReformat"), QStringLiteral("Reformat data"), QStringLiteral("reformat"))
	{
		auto* grid = new QGridLayout();
		chkSeparator = named(new QCheckBox(QStringLiteral("Column separator"), this), "chkSeparator");
		cmbSeparator = named(new QComboBox(this), "cmbSeparator");
		cmbSeparator->setEditable(true);
		cmbSeparator->addItems(separatorItems());
		chkDateTime = named(new QCheckBox(QStringLiteral("Datetime format"), this), "chkDateTime");
		cmbDateTime = named(new QComboBox(this), "cmbDateTime");
		cmbDateTime->setEditable(true);
		cmbDateTime->addItems({QStringLiteral("yyyy-MM-dd"), QStringLiteral("dd-MM-yyyy"), QStringLiteral("MM/dd/yyyy"), QStringLiteral("yyyy-MM-dd HH:mm:ss"),
			QStringLiteral("dd-MM-yyyy HH:mm:ss"), QStringLiteral("MM/dd/yyyy HH:mm:ss"), QStringLiteral("yyyy-M-d"), QStringLiteral("d-M-yyyy"),
			QStringLiteral("M/d/yyyy"), QStringLiteral("yyyy-M-d H:mm:ss.fff"), QStringLiteral("d-M-yyyy H:mm:ss.fff")});
		chkDecimal = named(new QCheckBox(QStringLiteral("Decimal separator"), this), "chkDecimal");
		cmbDecimal = named(new QComboBox(this), "cmbDecimal");
		cmbDecimal->setEditable(true);
		cmbDecimal->addItems({QStringLiteral("."), QStringLiteral(",")});
		chkReplaceCrLf = named(new QCheckBox(QStringLiteral("Replace CrLf within values with"), this), "chkReplaceCrLf");
		txtReplaceCrLf = named(new QLineEdit(this), "txtReplaceCrLf");
		chkAlignVert = named(new QCheckBox(QStringLiteral("Align vertically"), this), "chkAlignVert");
		grid->addWidget(chkSeparator, 0, 0);
		grid->addWidget(cmbSeparator, 0, 1);
		grid->addWidget(chkDateTime, 1, 0);
		grid->addWidget(cmbDateTime, 1, 1);
		grid->addWidget(chkDecimal, 2, 0);
		grid->addWidget(cmbDecimal, 2, 1);
		grid->addWidget(chkReplaceCrLf, 3, 0);
		grid->addWidget(txtReplaceCrLf, 3, 1);
		grid->addWidget(chkAlignVert, 4, 0, 1, 2);
		content->addLayout(grid);
		auto* grpGeneral = named(new QGroupBox(QStringLiteral("General settings*"), this), "grpGeneral");
		grpGeneral->setToolTip(QStringLiteral("*Also applied when detecting, sorting, adding and validating data.\nAlso see menu Plugins > CSV Lint > Settings."));
		auto* g = new QGridLayout(grpGeneral);
		g->addWidget(new QLabel(QStringLiteral("Trim all values"), grpGeneral), 0, 0);
		chkTrimValues = named(new QCheckBox(QStringLiteral("Trim values (recommended)"), grpGeneral), "chkTrimValues");
		chkTrimValues->setToolTip(QStringLiteral("It is generally recommended to enable TrimValues, especially when\nreformatting datetime/decimal values or working with fixed width data."));
		g->addWidget(chkTrimValues, 0, 1);
		g->addWidget(new QLabel(QStringLiteral("Re-apply quotes"), grpGeneral), 1, 0);
		cmbQuotes = named(new QComboBox(grpGeneral), "cmbQuotes");
		cmbQuotes->addItems({QStringLiteral("None / Minimal"), QStringLiteral("Values with spaces"), QStringLiteral("All string values"),
			QStringLiteral("All non-numeric values"), QStringLiteral("All values")});
		g->addWidget(cmbQuotes, 1, 1);
		content->addWidget(grpGeneral);
		content->addWidget(new QLabel(QStringLiteral("(note: always back-up your data files to prevent data loss)"), this));

		const Settings& s = settings();
		cmbSeparator->setCurrentText(s.ReformatColSep);
		cmbDateTime->setCurrentText(s.ReformatDateFormat);
		cmbDecimal->setCurrentText(s.ReformatDecSep);
		txtReplaceCrLf->setText(s.ReformatReplaceCrLf);
		chkSeparator->setChecked(s.ReformatOptions.contains(QLatin1String("1;")));
		chkDateTime->setChecked(s.ReformatOptions.contains(QLatin1String("2;")));
		chkDecimal->setChecked(s.ReformatOptions.contains(QLatin1String("3;")));
		chkReplaceCrLf->setChecked(s.ReformatOptions.contains(QLatin1String("4;")));
		chkAlignVert->setChecked(s.ReformatOptions.contains(QLatin1String("5;")));
		chkTrimValues->setChecked(s.TrimValues);
		cmbQuotes->setCurrentIndex(s.ReformatQuotes >= 0 && s.ReformatQuotes < cmbQuotes->count() ? s.ReformatQuotes : 0);
		auto toggle = [this] {
			cmbSeparator->setEnabled(chkSeparator->isChecked());
			cmbDateTime->setEnabled(chkDateTime->isChecked());
			cmbDecimal->setEnabled(chkDecimal->isChecked());
			txtReplaceCrLf->setEnabled(chkReplaceCrLf->isChecked());
		};
		toggle();
		for (QCheckBox* c : {chkSeparator, chkDateTime, chkDecimal, chkReplaceCrLf})
			connect(c, &QCheckBox::toggled, this, toggle);
		connect(this, &QDialog::finished, this, [this] {
			NewSeparator = chkSeparator->isChecked() ? cmbSeparator->currentText() : QString();
			NewDataTime = chkDateTime->isChecked() ? cmbDateTime->currentText() : QString();
			NewDecimal = chkDecimal->isChecked() ? cmbDecimal->currentText() : QString();
			UpdateSeparator = chkSeparator->isChecked();
			ReplaceCrLf = chkReplaceCrLf->isChecked() ? txtReplaceCrLf->text() : QStringLiteral("\r\n");
			alignVertically = chkAlignVert->isChecked();
			if (NewSeparator == QLatin1String("{Tab}"))
				NewSeparator = QStringLiteral("\t");
			if (NewSeparator == QLatin1String("{Fixed width}"))
				NewSeparator = QString(QChar(0));
		});
	}

private:
	void onOk() override
	{
		Settings& s = settings();
		s.ReformatColSep = cmbSeparator->currentText();
		s.ReformatDateFormat = cmbDateTime->currentText();
		s.ReformatDecSep = cmbDecimal->currentText();
		s.ReformatReplaceCrLf = txtReplaceCrLf->text();
		s.ReformatOptions = QString(chkSeparator->isChecked() ? QStringLiteral("1;") : QString()) + (chkDateTime->isChecked() ? QStringLiteral("2;") : QString())
			+ (chkDecimal->isChecked() ? QStringLiteral("3;") : QString()) + (chkReplaceCrLf->isChecked() ? QStringLiteral("4;") : QString())
			+ (chkAlignVert->isChecked() ? QStringLiteral("5;") : QString());
		s.TrimValues = chkTrimValues->isChecked();
		s.ReformatQuotes = cmbQuotes->currentIndex();
		s.saveToIniFile();
	}

	QCheckBox *chkSeparator, *chkDateTime, *chkDecimal, *chkReplaceCrLf, *chkAlignVert, *chkTrimValues;
	QComboBox *cmbSeparator, *cmbDateTime, *cmbDecimal, *cmbQuotes;
	QLineEdit* txtReplaceCrLf;
};

QComboBox* columnCombo(QWidget* parent, const CsvDefinition& csvdef, const QString& lastName)
{
	auto* cmb = named(new QComboBox(parent), "cmbSelectColumn");
	cmb->addItem(QStringLiteral("(select a column)"));
	int idx = 0;
	for (const CsvColumn& f : csvdef.Fields)
	{
		cmb->addItem(f.Name);
		if (f.Name == lastName)
			idx = cmb->count() - 1;
	}
	cmb->setCurrentIndex(idx);
	return cmb;
}

// ---- Forms/SortForm.cs
class SortForm : public EditForm
{
public:
	int SortColumn = -1;
	bool SortAscending = true;
	bool SortValue = true;

	explicit SortForm(const CsvDefinition& csvdef) : EditForm(QStringLiteral("CSVLintSort"), QStringLiteral("Sort data"), QStringLiteral("sort"))
	{
		auto* grid = new QGridLayout();
		grid->addWidget(new QLabel(QStringLiteral("Sort on column"), this), 0, 0);
		cmbSelectColumn = columnCombo(this, csvdef, settings().SortColName);
		grid->addWidget(cmbSelectColumn, 0, 1, 1, 2);
		grid->addWidget(new QLabel(QStringLiteral("Sort order"), this), 1, 0);
		rdbtnAscending = named(new QRadioButton(QStringLiteral("Ascending"), this), "rdbtnAscending");
		rdbtnDescending = named(new QRadioButton(QStringLiteral("Descending"), this), "rdbtnDescending");
		auto* order = new QWidget(this);
		auto* ol = new QHBoxLayout(order);
		ol->setContentsMargins(0, 0, 0, 0);
		ol->addWidget(rdbtnAscending);
		ol->addWidget(rdbtnDescending);
		grid->addWidget(order, 1, 1, 1, 2);
		grid->addWidget(new QLabel(QStringLiteral("Sort on"), this), 2, 0);
		rdbtnValue = named(new QRadioButton(QStringLiteral("Value"), this), "rdbtnValue");
		rdbtnLength = named(new QRadioButton(QStringLiteral("Length of value"), this), "rdbtnLength");
		auto* on = new QWidget(this);
		auto* onl = new QHBoxLayout(on);
		onl->setContentsMargins(0, 0, 0, 0);
		onl->addWidget(rdbtnValue);
		onl->addWidget(rdbtnLength);
		grid->addWidget(on, 2, 1, 1, 2);
		content->addLayout(grid);
		rdbtnAscending->setChecked(settings().SortAscending);
		rdbtnDescending->setChecked(!settings().SortAscending);
		rdbtnValue->setChecked(settings().SortValue);
		rdbtnLength->setChecked(!settings().SortValue);
		auto evaluate = [this] { btnOk->setEnabled(cmbSelectColumn->currentIndex() > 0); };
		evaluate();
		connect(cmbSelectColumn, &QComboBox::currentIndexChanged, this, evaluate);
		connect(this, &QDialog::finished, this, [this] {
			SortColumn = cmbSelectColumn->currentIndex() - 1; // the first item is "(select a column)"
			SortAscending = rdbtnAscending->isChecked();
			SortValue = rdbtnValue->isChecked();
		});
	}

private:
	void onOk() override
	{
		Settings& s = settings();
		s.SortColName = cmbSelectColumn->currentText();
		s.SortAscending = rdbtnAscending->isChecked();
		s.SortValue = rdbtnValue->isChecked();
		s.saveToIniFile();
	}

	QComboBox* cmbSelectColumn;
	QRadioButton *rdbtnAscending, *rdbtnDescending, *rdbtnValue, *rdbtnLength;
};

// a radio button that a right click unchecks (upstream rdbtns_MouseDown)
class UncheckableRadio : public QRadioButton
{
public:
	UncheckableRadio(const QString& text, QWidget* parent, std::function<void()> changed) : QRadioButton(text, parent), _changed(std::move(changed)) {}

protected:
	void mousePressEvent(QMouseEvent* e) override
	{
		if (e->button() == Qt::RightButton)
		{
			const bool exclusive = group() ? group()->exclusive() : autoExclusive();
			setAutoExclusive(false);
			setChecked(false);
			setAutoExclusive(exclusive);
			if (_changed)
				_changed();
			return;
		}
		QRadioButton::mousePressEvent(e);
	}

private:
	std::function<void()> _changed;
};

// ---- Forms/ColumnSplitForm.cs
class ColumnSplitForm : public EditForm
{
public:
	int SplitCode = 0;
	int SplitColumn = -1;
	QString SplitParam1, SplitParam2;
	bool SplitRemove = false;

	explicit ColumnSplitForm(const CsvDefinition& csvdef)
		: EditForm(QStringLiteral("CSVLintColumnSplit"), QStringLiteral("Add new column(s)"), QStringLiteral("add-new-columns"))
	{
		const Settings& s = settings();
		auto evaluate = [this] { evaluateOk(); };
		auto* grid = new QGridLayout();
		grid->addWidget(new QLabel(QStringLiteral("Based on original column"), this), 0, 0);
		cmbSelectColumn = columnCombo(this, csvdef, s.SplitColName);
		grid->addWidget(cmbSelectColumn, 0, 1, 1, 3);
		rdbtnPadChar = named(new UncheckableRadio(QStringLiteral("Pad with string"), this, evaluate), "rdbtnPadChar");
		txtPadChar = named(new QLineEdit(this), "txtPadChar");
		numPadLength = named(new QSpinBox(this), "numPadLength");
		numPadLength->setRange(-999, 999);
		grid->addWidget(rdbtnPadChar, 1, 0);
		grid->addWidget(txtPadChar, 1, 1);
		grid->addWidget(new QLabel(QStringLiteral("total length"), this), 1, 2);
		grid->addWidget(numPadLength, 1, 3);
		rdbtnSearchReplace = named(new UncheckableRadio(QStringLiteral("Search and replace"), this, evaluate), "rdbtnSearchReplace");
		txtSearch = named(new QLineEdit(this), "txtSearch");
		txtReplace = named(new QLineEdit(this), "txtReplace");
		grid->addWidget(rdbtnSearchReplace, 2, 0);
		grid->addWidget(txtSearch, 2, 1);
		grid->addWidget(new QLabel(QStringLiteral("with"), this), 2, 2);
		grid->addWidget(txtReplace, 2, 3);
		rdbtnSplitValid = named(new UncheckableRadio(QStringLiteral("Split valid and invalid values"), this, evaluate), "rdbtnSplitValid");
		grid->addWidget(rdbtnSplitValid, 3, 0, 1, 4);
		rdbtnSplitCharacter = named(new UncheckableRadio(QStringLiteral("Split on character"), this, evaluate), "rdbtnSplitCharacter");
		txtSplitCharacter = named(new QLineEdit(this), "txtSplitCharacter");
		numSplitNth = named(new QSpinBox(this), "numSplitNth");
		numSplitNth->setRange(-999, 999);
		grid->addWidget(rdbtnSplitCharacter, 4, 0);
		grid->addWidget(txtSplitCharacter, 4, 1);
		grid->addWidget(new QLabel(QStringLiteral("Nth occurrence"), this), 4, 2);
		grid->addWidget(numSplitNth, 4, 3);
		rdbtnSplitSubstring = named(new UncheckableRadio(QStringLiteral("Split on position"), this, evaluate), "rdbtnSplitSubstring");
		numSplitSubstring = named(new QSpinBox(this), "numSplitSubstring");
		numSplitSubstring->setRange(-999, 999);
		grid->addWidget(rdbtnSplitSubstring, 5, 0);
		grid->addWidget(numSplitSubstring, 5, 1);
		chkDeleteOriginal = named(new QCheckBox(QStringLiteral("Remove original column"), this), "chkDeleteOriginal");
		grid->addWidget(chkDeleteOriginal, 6, 0, 1, 4);
		content->addLayout(grid);

		rdbtnPadChar->setChecked(s.SplitOption <= 0);
		rdbtnSearchReplace->setChecked(s.SplitOption == 1);
		rdbtnSplitValid->setChecked(s.SplitOption == 2);
		rdbtnSplitCharacter->setChecked(s.SplitOption == 3);
		rdbtnSplitSubstring->setChecked(s.SplitOption == 4);
		txtPadChar->setText(s.EditColPad);
		numPadLength->setValue(s.EditColPadLength);
		txtSearch->setText(s.EditColSearch);
		txtReplace->setText(s.EditColReplace);
		txtSplitCharacter->setText(s.SplitChar);
		numSplitNth->setValue(s.SplitCharNth);
		numSplitSubstring->setValue(s.SplitPos);
		chkDeleteOriginal->setChecked(s.SplitRemoveOrg);
		for (QRadioButton* r : {static_cast<QRadioButton*>(rdbtnPadChar), static_cast<QRadioButton*>(rdbtnSearchReplace), static_cast<QRadioButton*>(rdbtnSplitValid),
				 static_cast<QRadioButton*>(rdbtnSplitCharacter), static_cast<QRadioButton*>(rdbtnSplitSubstring)})
			connect(r, &QRadioButton::toggled, this, evaluate);
		connect(chkDeleteOriginal, &QCheckBox::toggled, this, evaluate);
		connect(cmbSelectColumn, &QComboBox::currentIndexChanged, this, evaluate);
		evaluateOk();
		connect(this, &QDialog::finished, this, [this] {
			SplitCode = 0;
			if (rdbtnPadChar->isChecked())
				SplitCode = 1;
			if (rdbtnSearchReplace->isChecked())
				SplitCode = 2;
			if (rdbtnSplitValid->isChecked())
				SplitCode = 3;
			if (rdbtnSplitCharacter->isChecked())
				SplitCode = 4;
			if (rdbtnSplitSubstring->isChecked())
				SplitCode = 5;
			SplitColumn = cmbSelectColumn->currentIndex() - 1;
			SplitParam1.clear();
			SplitParam2.clear();
			if (rdbtnPadChar->isChecked())
			{
				SplitParam1 = txtPadChar->text();
				SplitParam2 = QString::number(numPadLength->value());
			}
			if (rdbtnSearchReplace->isChecked())
			{
				SplitParam1 = txtSearch->text();
				SplitParam2 = txtReplace->text();
			}
			if (rdbtnSplitCharacter->isChecked())
			{
				SplitParam1 = txtSplitCharacter->text();
				SplitParam2 = QString::number(numSplitNth->value());
			}
			if (rdbtnSplitSubstring->isChecked())
				SplitParam2 = QString::number(numSplitSubstring->value());
			SplitRemove = chkDeleteOriginal->isChecked();
		});
	}

private:
	void evaluateOk()
	{
		txtPadChar->setEnabled(rdbtnPadChar->isChecked());
		numPadLength->setEnabled(rdbtnPadChar->isChecked());
		txtSearch->setEnabled(rdbtnSearchReplace->isChecked());
		txtReplace->setEnabled(rdbtnSearchReplace->isChecked());
		txtSplitCharacter->setEnabled(rdbtnSplitCharacter->isChecked());
		numSplitNth->setEnabled(rdbtnSplitCharacter->isChecked());
		numSplitSubstring->setEnabled(rdbtnSplitSubstring->isChecked());
		btnOk->setEnabled(cmbSelectColumn->currentIndex() > 0
			&& (rdbtnPadChar->isChecked() || rdbtnSearchReplace->isChecked() || rdbtnSplitValid->isChecked() || rdbtnSplitCharacter->isChecked()
				|| rdbtnSplitSubstring->isChecked() || chkDeleteOriginal->isChecked()));
	}

	void onOk() override
	{
		Settings& s = settings();
		s.SplitColName = cmbSelectColumn->currentText();
		int opt = -1;
		if (rdbtnPadChar->isChecked())
			opt = 0;
		if (rdbtnSearchReplace->isChecked())
			opt = 1;
		if (rdbtnSplitValid->isChecked())
			opt = 2;
		if (rdbtnSplitCharacter->isChecked())
			opt = 3;
		if (rdbtnSplitSubstring->isChecked())
			opt = 4;
		s.SplitOption = opt;
		s.EditColPad = txtPadChar->text();
		s.EditColPadLength = numPadLength->value();
		s.EditColSearch = txtSearch->text();
		s.EditColReplace = txtReplace->text();
		s.SplitChar = txtSplitCharacter->text();
		s.SplitCharNth = numSplitNth->value();
		s.SplitPos = numSplitSubstring->value();
		s.SplitRemoveOrg = chkDeleteOriginal->isChecked();
		s.saveToIniFile();
	}

	QComboBox* cmbSelectColumn;
	UncheckableRadio *rdbtnPadChar, *rdbtnSearchReplace, *rdbtnSplitValid, *rdbtnSplitCharacter, *rdbtnSplitSubstring;
	QLineEdit *txtPadChar, *txtSearch, *txtReplace, *txtSplitCharacter;
	QSpinBox *numPadLength, *numSplitNth, *numSplitSubstring;
	QCheckBox* chkDeleteOriginal;
};

// ---- Forms/DataConvertForm.cs
class DataConvertForm : public EditForm
{
public:
	DataConvertForm() : EditForm(QStringLiteral("CSVLintDataConvert"), QStringLiteral("Convert data"), QStringLiteral("convert-data"))
	{
		const Settings& s = settings();
		auto* grid = new QGridLayout();
		grid->addWidget(new QLabel(QStringLiteral("Convert data to"), this), 0, 0);
		rdbtnSQL = named(new QRadioButton(QStringLiteral("SQL"), this), "rdbtnSQL");
		rdbtnXML = named(new QRadioButton(QStringLiteral("XML"), this), "rdbtnXML");
		rdbtnJSON = named(new QRadioButton(QStringLiteral("JSON"), this), "rdbtnJSON");
		rdbtnHTML = named(new QRadioButton(QStringLiteral("HTML"), this), "rdbtnHTML");
		auto* types = new QWidget(this);
		auto* tl = new QHBoxLayout(types);
		tl->setContentsMargins(0, 0, 0, 0);
		for (QRadioButton* r : {rdbtnSQL, rdbtnXML, rdbtnJSON, rdbtnHTML})
			tl->addWidget(r);
		grid->addWidget(types, 0, 1);
		grid->addWidget(new QLabel(QStringLiteral("Table name / XML root"), this), 1, 0);
		txtTablename = named(new QLineEdit(this), "txtTablename");
		grid->addWidget(txtTablename, 1, 1);
		grid->addWidget(new QLabel(QStringLiteral("Database type"), this), 2, 0);
		cmbSQLtype = named(new QComboBox(this), "cmbSQLtype");
		cmbSQLtype->addItems({QStringLiteral("MySQL / MariaDB"), QStringLiteral("MS-SQL"), QStringLiteral("PostgreSQL")});
		grid->addWidget(cmbSQLtype, 2, 1);
		grid->addWidget(new QLabel(QStringLiteral("Batch size"), this), 3, 0);
		numBatchSize = named(new QSpinBox(this), "numBatchSize");
		numBatchSize->setRange(1, 99999999);
		grid->addWidget(numBatchSize, 3, 1);
		grid->addWidget(new QLabel(QStringLiteral("HTML CSS Style"), this), 4, 0);
		cmbCSSstyle = named(new QComboBox(this), "cmbCSSstyle");
		cmbCSSstyle->addItems({QStringLiteral("(None)"), QStringLiteral("Minimal UI"), QStringLiteral("Zebra rows"), QStringLiteral("Zebra columns"), QStringLiteral("CSV Lint colors")});
		grid->addWidget(cmbCSSstyle, 4, 1);
		content->addLayout(grid);

		rdbtnSQL->setChecked(s.DataConvertType == 0);
		rdbtnXML->setChecked(s.DataConvertType == 1);
		rdbtnJSON->setChecked(s.DataConvertType == 2);
		rdbtnHTML->setChecked(s.DataConvertType == 3);
		txtTablename->setText(s.DataConvertName);
		cmbSQLtype->setCurrentIndex(s.DataConvertSQL >= 0 && s.DataConvertSQL <= 2 ? s.DataConvertSQL : 0);
		numBatchSize->setValue(s.DataConvertBatch < 1 || s.DataConvertBatch > 99999999 ? 1000 : s.DataConvertBatch);
		cmbCSSstyle->setCurrentIndex(s.DataConvertStyle >= 0 && s.DataConvertStyle <= 4 ? s.DataConvertStyle : 0);
		auto toggle = [this] {
			// the Tag numbers of upstream's controls: SQL 1, XML 2, JSON 3, HTML 4
			cmbSQLtype->setEnabled(rdbtnSQL->isChecked());
			numBatchSize->setEnabled(rdbtnSQL->isChecked() || rdbtnHTML->isChecked());
			txtTablename->setEnabled(rdbtnSQL->isChecked() || rdbtnXML->isChecked());
			cmbCSSstyle->setEnabled(rdbtnHTML->isChecked());
		};
		toggle();
		for (QRadioButton* r : {rdbtnSQL, rdbtnXML, rdbtnJSON, rdbtnHTML})
			connect(r, &QRadioButton::toggled, this, toggle);
	}

private:
	void onOk() override
	{
		Settings& s = settings();
		s.DataConvertType = rdbtnSQL->isChecked() ? 0 : (rdbtnXML->isChecked() ? 1 : (rdbtnJSON->isChecked() ? 2 : (rdbtnHTML->isChecked() ? 3 : 0)));
		s.DataConvertName = txtTablename->text();
		s.DataConvertSQL = cmbSQLtype->currentIndex();
		s.setDataConvertBatch(numBatchSize->value());
		s.DataConvertStyle = cmbCSSstyle->currentIndex();
		s.saveToIniFile();
	}

	QRadioButton *rdbtnSQL, *rdbtnXML, *rdbtnJSON, *rdbtnHTML;
	QLineEdit* txtTablename;
	QComboBox *cmbSQLtype, *cmbCSSstyle;
	QSpinBox* numBatchSize;
};

// ---- Forms/MetaDataGenerateForm.cs
class MetaDataGenerateForm : public EditForm
{
public:
	MetaDataGenerateForm() : EditForm(QStringLiteral("CSVLintMetaDataGenerate"), QStringLiteral("Generate metadata or script"), QStringLiteral("generate-metadata"))
	{
		setWindowTitle(QStringLiteral("Generate metadata"));
		auto* grid = new QGridLayout();
		grid->addWidget(new QLabel(QStringLiteral("Generate metadata"), this), 0, 0);
		grid->addWidget(new QLabel(QStringLiteral("Generate script"), this), 0, 1);
		const char* const names[] = {"rdbtnSchemaIni", "rdbtnSchemaJSON", "rdbtnDatadictCSV", "rdbtnPython", "rdbtnRScript", "rdbtnPowerShell"};
		const char* const texts[] = {"Schema ini", "W3C CSV schema JSON", "Datadictionary CSV", "Python script", "R-script", "PowerShell"};
		for (int i = 0; i < 6; ++i)
		{
			radios[i] = named(new QRadioButton(QString::fromLatin1(texts[i]), this), names[i]);
			grid->addWidget(radios[i], 1 + i % 3, i / 3);
			radios[i]->setChecked(settings().MetadataType == i);
		}
		content->addLayout(grid);
	}

private:
	void onOk() override
	{
		int idx = 0;
		for (int i = 0; i < 6; ++i)
			if (radios[i]->isChecked())
				idx = i;
		settings().MetadataType = idx;
		settings().saveToIniFile();
	}

	QRadioButton* radios[6] = {};
};

// ---- Forms/ColumnsSelectForm.cs
class ColumnsSelectForm : public EditForm
{
public:
	explicit ColumnsSelectForm(const CsvDefinition& csvdef)
		: EditForm(QStringLiteral("CSVLintColumnsSelect"), QStringLiteral("Select columns"), QStringLiteral("select-columns")), _csvdef(csvdef)
	{
		const Settings& s = settings();
		auto* lblDescription = named(new QLabel(QStringLiteral("Select a subset, delete column(s) or reorder columns by selecting one or more columns and pressing OK. "
			"Check \"Select distinct\" to select only the unique values. Check \"Add count_distinct\" to also add a count column, sorted ascending or descending."), this), "lblDescription");
		lblDescription->setWordWrap(true);
		content->addWidget(lblDescription);
		auto* row = new QHBoxLayout();
		auto* gbxAvailable = named(new QGroupBox(QStringLiteral("Available columns"), this), "gbxAvailableColumns");
		listAvailableColumns = named(new QListWidget(gbxAvailable), "listAvailableColumns");
		(new QVBoxLayout(gbxAvailable))->addWidget(listAvailableColumns);
		auto* pnlColSelect = new QVBoxLayout();
		btnColSelect = named(new QPushButton(QStringLiteral(">>"), this), "btnColSelect");
		btnColRemove = named(new QPushButton(QStringLiteral("<<"), this), "btnColRemove");
		btnAllSelect = named(new QPushButton(QStringLiteral("All >>"), this), "btnAllSelect");
		btnAllRemove = named(new QPushButton(QStringLiteral("<< All"), this), "btnAllRemove");
		pnlColSelect->addStretch(1);
		for (QPushButton* b : {btnColSelect, btnColRemove, btnAllSelect, btnAllRemove})
			pnlColSelect->addWidget(b);
		pnlColSelect->addStretch(1);
		auto* gbxSelected = named(new QGroupBox(QStringLiteral("Selected columns"), this), "gbxSelectedColumns");
		listSelectedColumns = named(new QListWidget(gbxSelected), "listSelectedColumns");
		(new QVBoxLayout(gbxSelected))->addWidget(listSelectedColumns);
		auto* pnlColMove = new QVBoxLayout();
		btnColMoveUp = named(new QPushButton(QStringLiteral("Move up"), this), "btnColMoveUp");
		btnColMoveDown = named(new QPushButton(QStringLiteral("Move down"), this), "btnColMoveDown");
		pnlColMove->addStretch(1);
		pnlColMove->addWidget(btnColMoveUp);
		pnlColMove->addWidget(btnColMoveDown);
		pnlColMove->addStretch(1);
		row->addWidget(gbxAvailable, 1);
		row->addLayout(pnlColSelect);
		row->addWidget(gbxSelected, 1);
		row->addLayout(pnlColMove);
		content->addLayout(row, 1);
		chkNewFile = named(new QCheckBox(QStringLiteral("Result in new tab"), this), "chkNewFile");
		chkSelectDistinct = named(new QCheckBox(QStringLiteral("Select distinct values only"), this), "chkSelectDistinct");
		chkCountDistinct = named(new QCheckBox(QStringLiteral("Add count_distinct column, and sort"), this), "chkCountDistinct");
		auto evaluate = [this] { evaluateOk(); };
		rdbSortAsc = named(new UncheckableRadio(QStringLiteral("Ascending"), this, evaluate), "rdbSortAsc");
		rdbSortDesc = named(new UncheckableRadio(QStringLiteral("Descending"), this, evaluate), "rdbSortDesc");
		auto* opts = new QGridLayout();
		opts->addWidget(chkNewFile, 0, 0);
		opts->addWidget(chkSelectDistinct, 1, 0);
		opts->addWidget(chkCountDistinct, 2, 0);
		opts->addWidget(rdbSortAsc, 2, 1);
		opts->addWidget(rdbSortDesc, 2, 2);
		content->addLayout(opts);
		resize(640, 420);

		QStringList allcols;
		for (const CsvColumn& f : _csvdef.Fields)
			allcols << f.Name;
		for (const QString& colname : s.SelectCols.split(QLatin1Char('|')))
		{
			const auto idx = allcols.indexOf(colname);
			if (idx >= 0)
			{
				listSelectedColumns->addItem(colname);
				allcols.removeAt(idx);
			}
		}
		refreshAvailableColumns();
		chkNewFile->setChecked(s.SelectColsNewfile);
		chkSelectDistinct->setChecked(s.SelectColsDistinct);
		chkCountDistinct->setChecked(s.SelectColsCountDistinct);
		rdbSortAsc->setChecked(s.SelectColsSort == 1);
		rdbSortDesc->setChecked(s.SelectColsSort == 2);

		connect(btnColSelect, &QPushButton::clicked, this, [this] { colSelect(); });
		connect(btnColRemove, &QPushButton::clicked, this, [this] { colRemove(); });
		connect(btnAllSelect, &QPushButton::clicked, this, [this] {
			while (listAvailableColumns->count() > 0)
				listSelectedColumns->addItem(listAvailableColumns->takeItem(0));
			evaluateOk();
		});
		connect(btnAllRemove, &QPushButton::clicked, this, [this] {
			listSelectedColumns->clear();
			refreshAvailableColumns();
			evaluateOk();
		});
		connect(btnColMoveUp, &QPushButton::clicked, this, [this] { move(-1); });
		connect(btnColMoveDown, &QPushButton::clicked, this, [this] { move(1); });
		connect(listAvailableColumns, &QListWidget::itemDoubleClicked, this, [this] { colSelect(); });
		connect(listSelectedColumns, &QListWidget::itemDoubleClicked, this, [this] { colRemove(); });
		connect(listAvailableColumns, &QListWidget::currentRowChanged, this, evaluate);
		connect(listSelectedColumns, &QListWidget::currentRowChanged, this, evaluate);
		connect(chkSelectDistinct, &QCheckBox::toggled, this, evaluate);
		connect(chkCountDistinct, &QCheckBox::toggled, this, evaluate);
		evaluateOk();
	}

private:
	void refreshAvailableColumns()
	{
		const QString itemselected = listAvailableColumns->currentItem() ? listAvailableColumns->currentItem()->text() : QString();
		QStringList listcols;
		for (int i = 0; i < listSelectedColumns->count(); ++i)
			listcols << listSelectedColumns->item(i)->text();
		listAvailableColumns->clear();
		for (const CsvColumn& f : _csvdef.Fields)
		{
			const auto idx = listcols.indexOf(f.Name);
			if (idx < 0)
				listAvailableColumns->addItem(f.Name);
			else
				listcols.removeAt(idx);
		}
		if (!itemselected.isEmpty())
		{
			const auto found = listAvailableColumns->findItems(itemselected, Qt::MatchExactly);
			if (!found.isEmpty())
				listAvailableColumns->setCurrentItem(found.first());
		}
	}

	void colSelect()
	{
		if (QListWidgetItem* it = listAvailableColumns->currentItem())
		{
			listSelectedColumns->addItem(it->text());
			delete listAvailableColumns->takeItem(listAvailableColumns->row(it));
			evaluateOk();
		}
	}

	void colRemove()
	{
		if (QListWidgetItem* it = listSelectedColumns->currentItem())
		{
			delete listSelectedColumns->takeItem(listSelectedColumns->row(it));
			refreshAvailableColumns();
			evaluateOk();
		}
	}

	void move(int delta)
	{
		const int index = listSelectedColumns->currentRow();
		const int to = index + delta;
		if (index < 0 || to < 0 || to >= listSelectedColumns->count())
			return;
		QListWidgetItem* item = listSelectedColumns->takeItem(index);
		listSelectedColumns->insertItem(to, item);
		listSelectedColumns->setCurrentRow(to);
	}

	void keyPressEvent(QKeyEvent* e) override
	{
		if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)
		{
			if (listAvailableColumns->hasFocus())
			{
				colSelect();
				return;
			}
			if (listSelectedColumns->hasFocus())
			{
				colRemove();
				return;
			}
		}
		if ((e->modifiers() & Qt::ControlModifier) && listSelectedColumns->hasFocus() && (e->key() == Qt::Key_Up || e->key() == Qt::Key_Down))
		{
			move(e->key() == Qt::Key_Up ? -1 : 1);
			return;
		}
		EditForm::keyPressEvent(e);
	}

	void evaluateOk()
	{
		btnOk->setEnabled(listSelectedColumns->count() > 0);
		btnColSelect->setEnabled(listAvailableColumns->currentItem() != nullptr && listAvailableColumns->count() > 0);
		btnColRemove->setEnabled(listSelectedColumns->currentItem() != nullptr && listSelectedColumns->count() > 0);
		btnAllSelect->setEnabled(listAvailableColumns->count() > 0);
		btnAllRemove->setEnabled(listSelectedColumns->count() > 0);
		btnColMoveUp->setEnabled(listSelectedColumns->currentItem() != nullptr && listSelectedColumns->currentRow() > 0);
		btnColMoveDown->setEnabled(listSelectedColumns->currentItem() != nullptr && listSelectedColumns->currentRow() < listSelectedColumns->count() - 1);
		chkCountDistinct->setEnabled(chkSelectDistinct->isChecked());
		const bool sort = chkCountDistinct->isChecked() && chkCountDistinct->isEnabled();
		rdbSortAsc->setEnabled(sort);
		rdbSortDesc->setEnabled(sort);
	}

	void onOk() override
	{
		Settings& s = settings();
		QStringList cols;
		for (int i = 0; i < listSelectedColumns->count(); ++i)
			cols << listSelectedColumns->item(i)->text();
		s.SelectCols = cols.join(QLatin1Char('|'));
		s.SelectColsNewfile = chkNewFile->isChecked();
		s.SelectColsDistinct = chkSelectDistinct->isChecked();
		s.SelectColsCountDistinct = chkCountDistinct->isChecked();
		s.SelectColsSort = rdbSortAsc->isChecked() ? 1 : (rdbSortDesc->isChecked() ? 2 : 0);
		s.saveToIniFile();
	}

	const CsvDefinition& _csvdef;
	QListWidget *listAvailableColumns, *listSelectedColumns;
	QPushButton *btnColSelect, *btnColRemove, *btnAllSelect, *btnAllRemove, *btnColMoveUp, *btnColMoveDown;
	QCheckBox *chkNewFile, *chkSelectDistinct, *chkCountDistinct;
	UncheckableRadio *rdbSortAsc, *rdbSortDesc;
};

// ---------------------------------------------------------------------------------------------------------------
// SettingsBase.ShowDialog: the browsable properties, the Highlighting menu

void showSettingsDialog()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("CSVLintSettings"));
	dlg.setWindowTitle(QStringLiteral("Settings - CSV Lint plug-in"));
	dlg.resize(520, 560);
	auto* outer = new QVBoxLayout(&dlg);
	auto* scroll = new QScrollArea(&dlg);
	scroll->setWidgetResizable(true);
	auto* page = new QWidget(scroll);
	auto* pageLayout = new QVBoxLayout(page);
	auto* description = new QLabel(&dlg);
	description->setObjectName(QStringLiteral("description"));
	description->setWordWrap(true);
	description->setMinimumHeight(48);

	struct Editor
	{
		QString name;
		std::function<QString()> value;
	};
	std::vector<Editor> editors;
	std::map<QString, QFormLayout*> forms;
	Settings& s = settings();
	for (const Settings::Property& p : Settings::properties())
	{
		if (!p.browsable)
			continue;
		const QString cat = QString::fromLatin1(p.category);
		if (!forms.count(cat))
		{
			auto* box = new QGroupBox(cat, page);
			box->setObjectName(cat);
			forms[cat] = new QFormLayout(box);
			pageLayout->addWidget(box);
		}
		const QString name = QString::fromLatin1(p.name);
		const QString value = s.get(name);
		const QString desc = QString::fromUtf8(p.description ? p.description : "");
		QWidget* w = nullptr;
		if (value == QLatin1String("True") || value == QLatin1String("False"))
		{
			auto* c = new QCheckBox(page);
			c->setChecked(value == QLatin1String("True"));
			editors.push_back({name, [c] { return c->isChecked() ? QStringLiteral("True") : QStringLiteral("False"); }});
			w = c;
		}
		else if (name == QLatin1String("DockFont"))
		{
			auto* holder = new QWidget(page);
			auto* hl = new QHBoxLayout(holder);
			hl->setContentsMargins(0, 0, 0, 0);
			auto* e = new QLineEdit(value, holder);
			e->setObjectName(name + QStringLiteral("_text"));
			auto* b = new QToolButton(holder);
			b->setText(QStringLiteral("..."));
			QObject::connect(b, &QToolButton::clicked, holder, [e, &dlg] {
				Settings tmp;
				tmp.DockFont = e->text();
				bool ok = false;
				const QFont f = QFontDialog::getFont(&ok, tmp.dockFont(), &dlg);
				if (ok)
					e->setText(QStringLiteral("%1, %2pt").arg(f.family()).arg(f.pointSizeF()));
			});
			hl->addWidget(e, 1);
			hl->addWidget(b);
			editors.push_back({name, [e] { return e->text(); }});
			w = holder;
		}
		else
		{
			auto* e = new QLineEdit(value, page);
			editors.push_back({name, [e] { return e->text(); }});
			w = e;
		}
		w->setObjectName(name);
		w->setToolTip(desc);
		w->installEventFilter(&dlg);
		auto* label = new QLabel(name, page);
		label->setToolTip(desc);
		forms[cat]->addRow(label, w);
		QObject::connect(qApp, &QApplication::focusChanged, description, [w, desc, description](QWidget*, QWidget* now) {
			if (now && (now == w || w->isAncestorOf(now)))
				description->setText(desc);
		});
	}
	pageLayout->addStretch(1);
	scroll->setWidget(page);
	outer->addWidget(scroll, 1);
	outer->addWidget(description);

	auto* buttons = new QHBoxLayout();
	auto* colors = new QPushButton(QStringLiteral("Highlighting"), &dlg);
	colors->setObjectName(QStringLiteral("Colors"));
	auto* menu = new QMenu(colors);
	const char* const presetNames[] = {"Light mode (background colors)", "Light mode (foreground colors)", "Dark mode (pastel colors)", "Dark mode (neon colors)"};
	for (int i = 0; i < 4; ++i)
	{
		QAction* a = menu->addAction(QString::fromLatin1(presetNames[i]));
		QObject::connect(a, &QAction::triggered, &dlg, [i, name = QString::fromLatin1(presetNames[i])] {
			if (!nplx::askYesNo("Confirm", ("Change the CSV Lint syntax highlighting colors to\n" + name
					+ " ?\n\n(Note: You'll need to close and restart NotePadLX before the new colors take effect)").toStdString()))
				return;
			tryCreateLexerXml(i, true);
			showMessage(QStringLiteral("CSV Lint colors changed"), QStringLiteral("CSV Lint colors have been updated. The new colors will take effect when you restart NotePadLX."));
		});
	}
	colors->setMenu(menu);
	auto* ok = new QPushButton(QStringLiteral("&Ok"), &dlg);
	ok->setObjectName(QStringLiteral("Ok"));
	ok->setDefault(true);
	auto* cancel = new QPushButton(QStringLiteral("&Cancel"), &dlg);
	cancel->setObjectName(QStringLiteral("Cancel"));
	buttons->addWidget(colors);
	buttons->addStretch(1);
	buttons->addWidget(ok);
	buttons->addWidget(cancel);
	outer->addLayout(buttons);
	QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
	QObject::connect(ok, &QPushButton::clicked, &dlg, [&dlg, &editors, &s] {
		Settings copy = s;
		bool changed = false;
		for (const Editor& e : editors)
		{
			const QString v = e.value();
			if (v != s.get(e.name))
			{
				copy.set(e.name, v);
				changed = copy.get(e.name) != s.get(e.name) || changed;
			}
		}
		if (changed)
		{
			copy.saveToIniFile();
			s = copy;
		}
		dlg.accept();
	});
	dlg.exec();
}

// ---------------------------------------------------------------------------------------------------------------
// Forms/CsvLintWindow.cs

class CsvLintWindow : public QWidget
{
public:
	CsvLintWindow()
	{
		setObjectName(QStringLiteral("CsvLintWindow"));
		setWindowTitle(QStringLiteral("CSV Lint"));
		auto* outer = new QHBoxLayout(this);
		outer->setContentsMargins(2, 2, 2, 2);
		auto* splitter = new QSplitter(Qt::Horizontal, this);
		splitter->setObjectName(QStringLiteral("splitContainer1"));
		auto* left = new QWidget(splitter);
		auto* ll = new QVBoxLayout(left);
		ll->setContentsMargins(0, 0, 0, 0);
		txtSchemaIni = named(new QPlainTextEdit(left), "txtSchemaIni");
		txtSchemaIni->setLineWrapMode(QPlainTextEdit::NoWrap);
		ll->addWidget(txtSchemaIni, 1);
		auto* grid = new QGridLayout();
		btnDetectColumns = named(new QPushButton(QStringLiteral("Detect columns"), left), "btnDetectColumns");
		btnDetectColumns->setToolTip(QStringLiteral("Automatically detect columns and datatypes\nfrom the currently selected file."));
		chkAutoDetect = named(new QCheckBox(QStringLiteral("automatic"), left), "chkAutoDetect");
		btnValidate = named(new QPushButton(QStringLiteral("Validate data"), left), "btnValidate");
		btnValidate->setToolTip(QStringLiteral("Validate currently selected file\nbased on metadata on the left."));
		btnReformat = named(new QPushButton(QStringLiteral("Reformat"), left), "btnReformat");
		btnReformat->setToolTip(QStringLiteral("Reformat the data file with various options"));
		btnSort = named(new QPushButton(QStringLiteral("Sort"), left), "btnSort");
		btnSort->setToolTip(QStringLiteral("Sort all data based on a column"));
		btnSplit = named(new QPushButton(QStringLiteral("Add column"), left), "btnSplit");
		btnSplit->setToolTip(QStringLiteral("Add or split a column based on data from an existing column"));
		btnApply = named(new QPushButton(QStringLiteral("Apply"), left), "btnApply");
		btnApply->setToolTip(QStringLiteral("Apply changes and save column metadata to schema.ini"));
		btnSettings = named(new QPushButton(QStringLiteral("Settings"), left), "btnSettings");
		btnSettings->setToolTip(QStringLiteral("CSV Lint settings"));
		btnEnableDisable = named(new QPushButton(QStringLiteral("Colors"), left), "btnEnableDisable");
		btnEnableDisable->setToolTip(QStringLiteral("Toggle syntax highlighting colors (Language -> CSVLint)"));
		grid->addWidget(btnDetectColumns, 0, 0);
		grid->addWidget(chkAutoDetect, 0, 1);
		grid->addWidget(btnValidate, 0, 2);
		grid->addWidget(btnReformat, 1, 0);
		grid->addWidget(btnSort, 1, 1);
		grid->addWidget(btnSplit, 1, 2);
		grid->addWidget(btnApply, 2, 0);
		grid->addWidget(btnSettings, 2, 1);
		grid->addWidget(btnEnableDisable, 2, 2);
		ll->addLayout(grid);
		txtOutput = named(new QPlainTextEdit(splitter), "txtOutput");
		txtOutput->setReadOnly(true);
		txtOutput->setLineWrapMode(QPlainTextEdit::NoWrap);
		txtOutput->viewport()->installEventFilter(this);
		splitter->addWidget(left);
		splitter->addWidget(txtOutput);
		splitter->setStretchFactor(1, 2);
		outer->addWidget(splitter);

		chkAutoDetect->setChecked(settings().AutoDetectColumns);
		btnApply->setEnabled(false);
		connect(txtSchemaIni->document(), &QTextDocument::modificationChanged, btnApply, &QPushButton::setEnabled);
		connect(btnDetectColumns, &QPushButton::clicked, this, [this] { detectColumns(false); });
		connect(btnValidate, &QPushButton::clicked, this, [this] { validate(); });
		connect(btnReformat, &QPushButton::clicked, this, [this] { reformat(); });
		connect(btnSort, &QPushButton::clicked, this, [this] { sort(); });
		connect(btnSplit, &QPushButton::clicked, this, [this] { split(); });
		connect(btnApply, &QPushButton::clicked, this, [this] { apply(); });
		connect(btnSettings, &QPushButton::clicked, this, [] {
			showSettingsDialog();
			refreshFromSettings();
		});
		connect(btnEnableDisable, &QPushButton::clicked, this, [] { enableDisableLanguage(); });
		connect(chkAutoDetect, &QCheckBox::clicked, this, [this] {
			settings().AutoDetectColumns = chkAutoDetect->isChecked();
			settings().saveToIniFile();
		});
	}

	void setCsvDefinition(CsvDefinition csvdef, bool applybtn)
	{
		QString msg;
		if (csvdef.ScanState == CsvScanState::TooBig)
			msg = QStringLiteral("; *********************************\n; File is too large for CsvLint to analyze\n; *********************************\n");
		else if (csvdef.Fields.size() == 1 && csvdef.Fields[0].DataType == ColumnType::String && csvdef.Fields[0].MaxWidth >= 9999)
			msg = QStringLiteral("; *********************************\n; Unable to detect column separator\n; *********************************\n");
		txtSchemaIni->setPlainText(msg + iniText(csvdef));
		txtSchemaIni->document()->setModified(false);
		btnApply->setEnabled(applybtn);
	}

	static void enableDisableLanguage();

protected:
	void showEvent(QShowEvent* e) override
	{
		const QFont f = settings().dockFont();
		txtSchemaIni->setFont(f);
		txtOutput->setFont(f);
		QWidget::showEvent(e);
	}

	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (o == txtOutput->viewport() && e->type() == QEvent::MouseButtonDblClick)
		{
			QWidget::eventFilter(o, e);
			outputDoubleClicked(txtOutput->cursorForPosition(static_cast<QMouseEvent*>(e)->pos()).blockNumber());
			return true;
		}
		return QWidget::eventFilter(o, e);
	}

private:
	CsvDefinition schemaDef() const
	{
		return CsvDefinition::fromIniText(txtSchemaIni->toPlainText());
	}

	void setOutput(const QString& text)
	{
		QString t = text;
		txtOutput->setPlainText(t.replace(QStringLiteral("\r\n"), QStringLiteral("\n")));
	}

	void detectColumns(bool fromSplit)
	{
		bool okstart = true;
		QChar sep(0);
		QString widths;
		bool header = false;
		int skip = 0;
		QChar comm = settings().CommentCharacter;
		if (!chkAutoDetect->isChecked())
		{
			DetectColumnsForm frm;
			okstart = frm.exec() == QDialog::Accepted;
			sep = frm.Separator;
			widths = frm.ManWidths;
			header = frm.HeaderNames;
			skip = frm.SkipLines;
			comm = frm.CommentChar;
		}
		if (!okstart)
			return;
		if (!fromSplit)
			txtOutput->clear();
		QElapsedTimer timer;
		timer.start();
		CsvDefinition csvdef = inferFromData(chkAutoDetect->isChecked(), sep, widths, header, skip, comm, true, true);
		updateCsvChanges(csvdef, false);
		const QString dt = elapsed(timer.elapsed());
		setCsvDefinition(csvdef, true);
		if (!fromSplit)
			setOutput(QStringLiteral("Detecting columns from data is ready, time elapsed ") + dt);
	}

	void validate()
	{
		txtOutput->clear();
		CsvDefinition csvdef = schemaDef();
		if (!checkValidCsvDef(csvdef, QStringLiteral("validate data")))
			return;
		CsvValidate csvval;
		TextReader sr(documentText());
		csvval.ValidateData(sr, csvdef);
		setOutput(csvval.Report());
	}

	void reformat()
	{
		txtOutput->clear();
		CsvDefinition csvdef = schemaDef();
		if (!checkValidCsvDef(csvdef, QStringLiteral("reformat data")))
			return;
		ReformatForm frm;
		if (frm.exec() != QDialog::Accepted)
			return;
		QElapsedTimer timer;
		timer.start();
		reformatDataFile(csvdef, frm.NewSeparator, frm.UpdateSeparator, frm.NewDataTime, frm.NewDecimal, frm.ReplaceCrLf, frm.alignVertically);
		const QString dt = elapsed(timer.elapsed());
		QString msg;
		auto sepName = [](const QString& s) {
			return s == QString(QChar(0)) || s.isEmpty() ? QStringLiteral("{Fixed width}") : (s == QLatin1String("\t") ? QStringLiteral("{Tab}") : s);
		};
		if (frm.UpdateSeparator)
		{
			const QString oldsep = sepName(csvdef.Separator == QChar(0) ? QString() : QString(csvdef.Separator));
			const QString newsep = sepName(frm.NewSeparator);
			if (frm.NewSeparator == QString(QChar(0)))
				csvdef.ColNameHeader = false;
			msg += QStringLiteral("Reformat column separator from %1 to %2\r\n").arg(oldsep, newsep);
			csvdef.Separator = frm.NewSeparator.isEmpty() ? QChar(0) : frm.NewSeparator.at(0);
		}
		if (!frm.NewDataTime.isEmpty())
		{
			msg += QStringLiteral("Reformat datetime format from \"%1\" to \"%2\"\r\n").arg(csvdef.DateTimeFormat, frm.NewDataTime);
			csvdef.DateTimeFormat = frm.NewDataTime;
			for (CsvColumn& col : csvdef.Fields)
				if (col.DataType == ColumnType::DateTime)
					col.UpdateDateTimeMask(frm.NewDataTime);
		}
		if (!frm.NewDecimal.isEmpty())
		{
			msg += QStringLiteral("Reformat decimal separator from %1 to %2\r\n").arg(csvdef.DecimalSymbol == QChar(0) ? QString() : QString(csvdef.DecimalSymbol), frm.NewDecimal);
			csvdef.DecimalSymbol = frm.NewDecimal.at(0);
		}
		const Settings& s = settings();
		if (s.TrimValues || s.ReformatQuotes > 0)
		{
			msg += QStringLiteral("General settings: ");
			if (s.TrimValues)
				msg += QStringLiteral("Trim all values");
			if (s.ReformatQuotes > 0)
			{
				QString quotetxt = QStringLiteral("None / Minimal");
				if (s.ReformatQuotes == 1)
					quotetxt = QStringLiteral("Values with spaces");
				if (s.ReformatQuotes == 2)
					quotetxt = QStringLiteral("All string values");
				if (s.ReformatQuotes == 3)
					quotetxt = QStringLiteral("All non-numeric values");
				if (s.ReformatQuotes == 4)
					quotetxt = QStringLiteral("All values");
				if (s.TrimValues)
					msg += QStringLiteral(", ");
				msg += QStringLiteral("apply quotes: ") + quotetxt;
			}
			msg += QStringLiteral("\r\n");
		}
		msg += QStringLiteral("Reformat data is ready, time elapsed %1\r\n").arg(dt);
		setOutput(msg);
		csvdef.FieldWidths.clear();
		for (const CsvColumn& f : csvdef.Fields)
			csvdef.FieldWidths << f.MaxWidth;
		updateCsvChanges(csvdef, false);
		setCsvDefinition(csvdef, true);
	}

	void apply()
	{
		txtSchemaIni->document()->setModified(false);
		CsvDefinition csvdef = schemaDef();
		if (!csvdef.Fields.empty())
		{
			updateCsvChanges(csvdef, true);
			setCsvDefinition(csvdef, false);
		}
	}

	void sort()
	{
		CsvDefinition csvdef = schemaDef();
		if (!checkValidCsvDef(csvdef, QStringLiteral("sort data")))
			return;
		SortForm frm(csvdef);
		if (frm.exec() != QDialog::Accepted || frm.SortColumn < 0)
			return;
		txtOutput->clear();
		QElapsedTimer timer;
		timer.start();
		sortData(csvdef, frm.SortColumn, frm.SortAscending, frm.SortValue);
		setOutput(QStringLiteral("Sort data %1scending on column '%2' is ready, time elapsed %3\r\n")
			.arg(frm.SortAscending ? QStringLiteral("a") : QStringLiteral("de"), csvdef.Fields[static_cast<size_t>(frm.SortColumn)].Name, elapsed(timer.elapsed())));
	}

	void split()
	{
		CsvDefinition csvdef = schemaDef();
		if (!checkValidCsvDef(csvdef, QStringLiteral("add new column")))
			return;
		ColumnSplitForm frm(csvdef);
		if (frm.exec() != QDialog::Accepted || frm.SplitColumn < 0)
			return;
		txtOutput->clear();
		QElapsedTimer timer;
		timer.start();
		const int cod = frm.SplitCode;
		columnSplit(csvdef, frm.SplitColumn, cod, frm.SplitParam1, frm.SplitParam2, frm.SplitRemove);
		const QString dt = elapsed(timer.elapsed());
		QString msg;
		if (cod == 1)
			msg = QStringLiteral("was padded with \"") + frm.SplitParam1 + QLatin1Char('"');
		if (cod == 2)
			msg = QStringLiteral("search \"") + frm.SplitParam1 + QStringLiteral("\" replace with \"") + frm.SplitParam2 + QLatin1Char('"');
		if (cod == 3)
			msg = QStringLiteral("was split on valid and invalid values");
		if (cod == 4)
			msg = QStringLiteral("was split on character ") + frm.SplitParam1;
		if (cod == 5)
			msg = QStringLiteral("was split on position ") + frm.SplitParam1;
		if (frm.SplitRemove)
			msg = msg + (msg.isEmpty() ? QString() : QStringLiteral("and original column ")) + QStringLiteral("was removed");
		msg = QStringLiteral("Column \"") + csvdef.Fields[static_cast<size_t>(frm.SplitColumn)].Name + QStringLiteral("\" ") + msg + QStringLiteral("\r\n");
		msg += QStringLiteral("Add new column is ready, time elapsed ") + dt + QStringLiteral("\r\n");
		setOutput(msg);
		detectColumns(true);
	}

	// OnTxtOutput_DoubleClick: "** error line N: ... value "x"" goes to line N and selects x
	void outputDoubleClicked(int lineNumber)
	{
		const QString text = txtOutput->toPlainText();
		const QTextBlock block = txtOutput->document()->findBlockByNumber(lineNumber);
		if (!block.isValid())
			return;
		qsizetype position = block.position();
		int linenumber = 0;
		QString errval;
		const qsizetype lineStart = text.indexOf(QLatin1String("** error line"), position);
		qsizetype lineEnd = text.indexOf(QLatin1Char(':'), position);
		if (lineStart >= 0 && lineEnd >= 0 && lineStart < lineEnd)
		{
			tryParseInt(text.mid(lineStart + 13, lineEnd - lineStart - 13), linenumber);
			position = text.indexOf(QLatin1String(" value \""), lineEnd);
			if (position >= 0)
			{
				position += 8;
				lineEnd = text.indexOf(QLatin1Char('"'), position);
				if (lineEnd >= 0)
					errval = text.mid(position, lineEnd - position);
			}
		}
		if (linenumber <= 0)
			return;
		host().sci(SCI_GOTOLINE, static_cast<WPARAM>(linenumber - 1));
		const Sci_Position from = std::max(host().sci(SCI_GETCURRENTPOS), host().sci(SCI_GETANCHOR));
		host().sci(SCI_SETTARGETSTART, static_cast<WPARAM>(from));
		host().sci(SCI_SETTARGETEND, static_cast<WPARAM>(host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(linenumber - 1))));
		const QByteArray needle = errval.toUtf8();
		const Sci_Position selpos = host().sci(SCI_SEARCHINTARGET, static_cast<WPARAM>(needle.size()), reinterpret_cast<LPARAM>(needle.constData()));
		if (selpos != -1)
			host().sci(SCI_SETSEL, static_cast<WPARAM>(selpos), selpos + needle.size());
	}

	QPlainTextEdit *txtSchemaIni, *txtOutput;
	QPushButton *btnDetectColumns, *btnValidate, *btnReformat, *btnSort, *btnSplit, *btnApply, *btnSettings, *btnEnableDisable;
	QCheckBox* chkAutoDetect;
};

QPointer<CsvLintWindow> g_window;
DockedWidgetData g_dock;

void CsvLintWindow::enableDisableLanguage()
{
	// Main.EnableDisableLanguage
	const int currentLanguageId = currentLangType();
	CsvDefinition* csvdef = nullptr;
	if (!tryGetCurrentCsvDef(csvdef))
		return;
	int newLanguageId;
	if (currentLanguageId == csvLanguageId())
		newLanguageId = csvdef->DefaultLanguageId;
	else
	{
		csvdef->DefaultLanguageId = currentLanguageId;
		newLanguageId = csvLanguageId();
	}
	if (newLanguageId >= 0)
		setCurrentLanguage(newLanguageId);
}

void createDockableDialog()
{
	g_window = new CsvLintWindow();
	g_dock = DockedWidgetData();
	g_dock.hClient = g_window.data();
	g_dock.pszName = "CSV Lint";
	g_dock.dlgID = 0;
	g_dock.uMask = DWS_DF_CONT_BOTTOM;
	g_dock.pszModuleName = "CSVLint.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_dock));
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_window.data()));
}

void forceDockedOnCsv()
{
	if (settings().DockAutoOpen && g_window)
	{
		const bool is_csv = currentLangType() == csvLanguageId();
		if (g_window->isVisible() != is_csv)
			host().npp(g_window->isVisible() ? NPPM_DMMHIDE : NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_window.data()));
	}
}

// ---------------------------------------------------------------------------------------------------------------
// the menu (Main.CommandMenuInit)

enum MenuId
{
	CmdWindow = 0,
	CmdSep1,
	CmdAnalyse,
	CmdSelectColumns,
	CmdSep2,
	CmdConvert,
	CmdMetadata,
	CmdSep3,
	CmdSettings,
	CmdDocumentation,
	CmdAbout,
	CmdCount
};
FuncItem g_funcs[CmdCount];

void toggleDockableDialog()
{
	if (!g_window)
		createDockableDialog();
	else
		host().npp(g_window->isVisible() ? NPPM_DMMHIDE : NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_window.data()));
	csvChangeFileTab();
}

void analyseDataReport()
{
	CsvDefinition* csvdef = nullptr;
	if (!tryGetCurrentCsvDef(csvdef))
		return;
	if (checkValidCsvDef(*csvdef, QStringLiteral("run Analyze Data Report")))
	{
		CsvDefinition copy = *csvdef;
		statisticalReportData(copy);
	}
}

void selectColumnsCmd()
{
	CsvDefinition* found = nullptr;
	if (!tryGetCurrentCsvDef(found))
		return;
	CsvDefinition csvdef = *found;
	if (!checkValidCsvDef(csvdef, QStringLiteral("select columns")))
		return;
	ColumnsSelectForm frm(csvdef);
	if (frm.exec() != QDialog::Accepted)
		return;
	QList<int> colidx;
	for (const QString& colname : settings().SelectCols.split(QLatin1Char('|')))
		for (int i = 0; i < static_cast<int>(csvdef.Fields.size()); i++)
			if (!colidx.contains(i) && csvdef.Fields[static_cast<size_t>(i)].Name == colname)
			{
				colidx << i;
				break;
			}
	if (settings().SelectColsDistinct)
		countUniqueValues(csvdef, colidx, settings().SelectColsCountDistinct, settings().SelectColsSort);
	else
		selectColumns(csvdef, colidx);
}

void convertData()
{
	CsvDefinition* found = nullptr;
	if (!tryGetCurrentCsvDef(found))
		return;
	CsvDefinition csvdef = *found;
	if (!checkValidCsvDef(csvdef, QStringLiteral("convert data")))
		return;
	DataConvertForm frm;
	if (frm.exec() != QDialog::Accepted)
		return;
	switch (settings().DataConvertType)
	{
	case 1:
		convertToXML(csvdef);
		break;
	case 2:
		convertToJSON(csvdef);
		break;
	case 3:
		convertToHTML(csvdef);
		break;
	default:
		convertToSQL(csvdef);
		break;
	}
}

void generateMetaData()
{
	CsvDefinition* found = nullptr;
	if (!tryGetCurrentCsvDef(found))
		return;
	CsvDefinition csvdef = *found;
	if (!checkValidCsvDef(csvdef, QStringLiteral("generate script")))
		return;
	MetaDataGenerateForm frm;
	if (frm.exec() != QDialog::Accepted)
		return;
	switch (settings().MetadataType)
	{
	case 1:
		generateSchemaJSON(csvdef);
		break;
	case 2:
		generateDatadictionaryCSV(csvdef);
		break;
	case 3:
		generatePythonPanda(csvdef);
		break;
	case 4:
		generateRScript(csvdef);
		break;
	case 5:
		generatePowerShell(csvdef);
		break;
	default:
		generateSchemaIni(csvdef);
		break;
	}
}

void doSettings()
{
	showSettingsDialog();
	refreshFromSettings();
}

void doDocumentation()
{
	nplx::openUrl("https://github.com/BdR76/CSVLint/tree/master/docs#csv-lint-plug-in-documentation");
}

void doAbout()
{
	nplx::showAbout(NPLX_PORT_INFO, "CSV Linter and validator: syntax highlighting per column, detect columns, validate, sort, reformat and convert csv data.", mainWindow());
}

void setCommand(int i, const char* name, PFUNCPLUGINCMD fn)
{
	nplx::setItemName(g_funcs[i], name);
	g_funcs[i]._pFunc = fn;
}

void commandMenuInit()
{
	QDir().mkpath(QString::fromStdString(host().pluginsConfigDir()));
	tryCreateLexerXml(-1, false);
	setCommand(CmdWindow, "CSV Lint window", toggleDockableDialog);
	setCommand(CmdSep1, "---", nullptr);
	setCommand(CmdAnalyse, "Analyse data report", analyseDataReport);
	setCommand(CmdSelectColumns, "Select columns", selectColumnsCmd);
	setCommand(CmdSep2, "---", nullptr);
	setCommand(CmdConvert, "Convert data", convertData);
	setCommand(CmdMetadata, "Generate metadata", generateMetaData);
	setCommand(CmdSep3, "---", nullptr);
	setCommand(CmdSettings, "&Settings", doSettings);
	setCommand(CmdDocumentation, "&Documentation", doDocumentation);
	setCommand(CmdAbout, "About", doAbout);
}

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
	case NPPN_READY:
		refreshFromSettings();
		csvChangeFileTab();
		forceDockedOnCsv();
		break;
	case NPPN_BUFFERACTIVATED:
	case NPPN_LANGCHANGED:
		csvChangeFileTab();
		forceDockedOnCsv();
		break;
	case NPPN_FILEBEFORECLOSE:
		g_fileCsvDef.erase(QString::fromStdString(host().pathOfBuffer(n->nmhdr.idFrom)));
		break;
	default:
		break;
	}
}
} // namespace

// Main.UpdateCSVChanges
void updateCsvChanges(const CsvDefinition& csvdefIn, bool saveini)
{
	const QString filename = currentFilePath();
	CsvDefinition& csvdef = g_fileCsvDef[filename] = csvdefIn;
	setLexerProperties(csvdef);
	if (saveini)
	{
		QString errmsg;
		if (!writeIniSection(filename, csvdef.GetIniLines(), errmsg))
			showMessage(QStringLiteral("Error saving schema.ini"), errmsg, true);
	}
}

// Main.CSVChangeFileTab
void csvChangeFileTab()
{
	const QString filename = currentFilePath();
	const bool is_csv = currentLangType() == csvLanguageId();
	auto it = g_fileCsvDef.find(filename);
	if (it == g_fileCsvDef.end())
	{
		const auto lines = readIniSection(filename);
		CsvDefinition csvdef = !lines.isEmpty() ? CsvDefinition::fromIniKeys(lines)
		                                        : inferFromData(true, QChar(0), QString(), false, 0, settings().CommentCharacter, false, is_csv);
		it = g_fileCsvDef.emplace(filename, std::move(csvdef)).first;
	}
	if (is_csv && g_lexerColorsMax < 0)
		detectLexerColors();
	setLexerProperties(it->second);
	if (settings().DockAutoOpen && is_csv && !g_window)
		createDockableDialog();
	if (g_window)
		g_window->setCsvDefinition(it->second, false);
}

} // namespace csvlint

// ---- the plugin exports
extern "C" NPLX_PLUGIN_EXPORT int getAbiVersion()
{
	return NPLX_PLUGIN_ABI_VERSION;
}

extern "C" NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	host().setInfo(data);
	csvlint::Settings& s = csvlint::settings();
	s.setErrorTolerance(s.ErrorTolerance);
	s.setTwoDigitYearMax(s.TwoDigitYearMax);
	s.setSeparators(s.Separators);
	s.readFromIniFile();
	csvlint::commandMenuInit();
}

extern "C" NPLX_PLUGIN_EXPORT const char* getName()
{
	return "CSV Lint";
}

extern "C" NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = csvlint::CmdCount;
	return csvlint::g_funcs;
}

extern "C" NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n)
{
	csvlint::onNotify(n);
}

extern "C" NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM)
{
	return TRUE;
}
