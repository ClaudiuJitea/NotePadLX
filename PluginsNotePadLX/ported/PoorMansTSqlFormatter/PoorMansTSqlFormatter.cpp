// Poor Man's T-Sql Formatter for NotePadLX
// Copyright (C) 2011 Tao Klerks. GNU Affero General Public License v3, see LICENSE.
// https://github.com/TaoK/PoorMansTSqlFormatter
//
// The Notepad++ plugin of Poor Man's T-SQL Formatter 1.6.16 (C#), rewritten in C++ on the plugin kit and Qt:
// PoorMansTSqlFormatterNppPlugin/Main.cs (the two menu items; formatting the selection, or the whole document with
// the caret moved proportionally; the "Errors found. Continue?" question), Settings.cs and
// SettingsProviderCustomPathUnversioned.cs (the settings file "Poor Man's T-Sql Formatter.ini.xml" in the plugins
// configuration folder: <Settings><Setting name="...">value</Setting></Settings>, the options in
// "OptionsSerialized", older files read from the individual legacy settings), PoorMansTSqlFormatterPluginShared
// (SettingsForm: the same controls, Save / Cancel / Reset / About...) and the formatting library (PmtsfCore.cpp).
// NPLX: line breaks in the formatted code follow the document's end of line (upstream: CRLF, Environment.NewLine).
// NPLX: replacing the whole document is one undo action (upstream: SCI_SETTEXT).
// NPLX: English only (upstream also French and Spanish, from the Windows UI culture); the shared NotePadLX About box
//       replaces upstream's About box.

#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QVBoxLayout>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <cmath>
#include <map>
#include <vector>

#include "NplxPluginKit.h"
#include "PmtsfCore.h"
#include "nplx_port_info.h"

using nplx::host;

namespace
{
const QString kPluginName = QStringLiteral("Poor Man's T-Sql Formatter");
const QString kLoadLegacy = QStringLiteral("~load options from backward compatible settings");

QWidget* mainWindow()
{
	return static_cast<QWidget*>(host().data()._nppHandle);
}

// ---------------------------------------------------------------------------------------------------------------
// Properties.Settings with SettingsProviderCustomPathUnversioned

class SettingsStore
{
public:
	void load()
	{
		_path = QDir(QString::fromStdString(host().pluginsConfigDir())).filePath(kPluginName + QStringLiteral(".ini.xml"));
		_values.clear();
		QFile f(_path);
		if (!f.open(QIODevice::ReadOnly))
			return;
		QXmlStreamReader xml(&f);
		std::map<QString, QString> read;
		while (!xml.atEnd())
		{
			if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == QLatin1String("Setting"))
			{
				const QString name = xml.attributes().value(QLatin1String("name")).toString();
				const QString value = xml.readElementText(QXmlStreamReader::IncludeChildElements);
				if (!read.count(name)) // //Setting[@name] selects the first
					read[name] = value;
			}
		}
		if (!xml.hasError()) // an unreadable file counts as no file, as upstream
			_values = read;
	}

	QString value(const QString& name) const
	{
		const auto it = _values.find(name);
		return it != _values.end() ? it->second : defaultValue(name);
	}
	void setValue(const QString& name, const QString& value) { _values[name] = value; }

	// Settings.Options: the serialized options, or the legacy individual settings
	pmtsf::Options options() const
	{
		QString serialized = value(QStringLiteral("OptionsSerialized"));
		if (serialized == kLoadLegacy)
			serialized = legacyOptions().toSerializedString();
		pmtsf::Options o;
		pmtsf::Options parsed;
		if (parsed.parse(serialized))
			o = parsed;
		return o;
	}
	void setOptions(const pmtsf::Options& o) { setValue(QStringLiteral("OptionsSerialized"), o.toSerializedString()); }

	// Save(): every setting, in the order of Settings.Designer.cs, then OptionsSerialized
	bool save(QString* error)
	{
		QDir().mkpath(QFileInfo(_path).absolutePath());
		QSaveFile f(_path);
		if (!f.open(QIODevice::WriteOnly))
		{
			*error = f.errorString();
			return false;
		}
		QXmlStreamWriter xml(&f);
		xml.setAutoFormatting(true);
		xml.setAutoFormattingIndent(2);
		xml.writeStartDocument();
		xml.writeStartElement(QStringLiteral("Settings"));
		for (const QString& name : names())
		{
			xml.writeStartElement(QStringLiteral("Setting"));
			xml.writeAttribute(QStringLiteral("name"), name);
			xml.writeCharacters(value(name));
			xml.writeEndElement();
		}
		xml.writeEndElement();
		xml.writeEndDocument();
		if (!f.commit())
		{
			*error = f.errorString();
			return false;
		}
		return true;
	}

private:
	static const QStringList& names()
	{
		static const QStringList list = {QStringLiteral("ExpandCommaLists"), QStringLiteral("TrailingCommas"), QStringLiteral("ExpandBooleanExpressions"),
			QStringLiteral("ExpandCaseStatements"), QStringLiteral("ExpandBetweenConditions"), QStringLiteral("UppercaseKeywords"),
			QStringLiteral("IndentString"), QStringLiteral("UpgradeCompleted"), QStringLiteral("SpaceAfterExpandedComma"), QStringLiteral("SpacesPerTab"),
			QStringLiteral("MaxLineWidth"), QStringLiteral("KeywordStandardization"), QStringLiteral("BreakJoinOnSections"),
			QStringLiteral("OptionsSerialized")};
		return list;
	}

	static QString defaultValue(const QString& name)
	{
		static const std::map<QString, QString> defaults = {{QStringLiteral("ExpandCommaLists"), QStringLiteral("True")},
			{QStringLiteral("TrailingCommas"), QStringLiteral("False")}, {QStringLiteral("ExpandBooleanExpressions"), QStringLiteral("True")},
			{QStringLiteral("ExpandCaseStatements"), QStringLiteral("True")}, {QStringLiteral("ExpandBetweenConditions"), QStringLiteral("True")},
			{QStringLiteral("UppercaseKeywords"), QStringLiteral("True")}, {QStringLiteral("IndentString"), QStringLiteral("\\t")},
			{QStringLiteral("UpgradeCompleted"), QStringLiteral("False")}, {QStringLiteral("SpaceAfterExpandedComma"), QStringLiteral("False")},
			{QStringLiteral("SpacesPerTab"), QStringLiteral("4")}, {QStringLiteral("MaxLineWidth"), QStringLiteral("999")},
			{QStringLiteral("KeywordStandardization"), QStringLiteral("False")}, {QStringLiteral("BreakJoinOnSections"), QStringLiteral("False")},
			{QStringLiteral("OptionsSerialized"), kLoadLegacy}};
		const auto it = defaults.find(name);
		return it != defaults.end() ? it->second : QString();
	}

	bool boolValue(const QString& name) const
	{
		const QString v = value(name).trimmed();
		if (v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
			return true;
		if (v.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0)
			return false;
		return defaultValue(name) == QLatin1String("True");
	}

	int intValue(const QString& name) const
	{
		bool ok = false;
		const int v = value(name).trimmed().toInt(&ok);
		return ok ? v : defaultValue(name).toInt();
	}

	pmtsf::Options legacyOptions() const
	{
		pmtsf::Options o;
		o.expandCommaLists = boolValue(QStringLiteral("ExpandCommaLists"));
		o.trailingCommas = boolValue(QStringLiteral("TrailingCommas"));
		o.expandBooleanExpressions = boolValue(QStringLiteral("ExpandBooleanExpressions"));
		o.expandCaseStatements = boolValue(QStringLiteral("ExpandCaseStatements"));
		o.expandBetweenConditions = boolValue(QStringLiteral("ExpandBetweenConditions"));
		o.uppercaseKeywords = boolValue(QStringLiteral("UppercaseKeywords"));
		o.setIndentString(value(QStringLiteral("IndentString")));
		o.spaceAfterExpandedComma = boolValue(QStringLiteral("SpaceAfterExpandedComma"));
		o.spacesPerTab = intValue(QStringLiteral("SpacesPerTab"));
		o.maxLineWidth = intValue(QStringLiteral("MaxLineWidth"));
		o.keywordStandardization = boolValue(QStringLiteral("KeywordStandardization"));
		o.breakJoinOnSections = boolValue(QStringLiteral("BreakJoinOnSections"));
		return o;
	}

	QString _path;
	std::map<QString, QString> _values;
};

SettingsStore g_settings;
pmtsf::Options g_options;
bool g_loaded = false;

// CommandMenuInit: the settings file and the formatting options
void ensureLoaded()
{
	if (g_loaded)
		return;
	g_loaded = true;
	g_settings.load();
	g_options = g_settings.options();
}

void showAboutBox(QWidget* parent)
{
	nplx::showAbout(NPLX_PORT_INFO, "A simple free (AGPL) T-SQL formatting plugin: formats the selected T-SQL code, or the whole document.", parent);
}

// ---------------------------------------------------------------------------------------------------------------
// SettingsForm

class SettingsForm : public QDialog
{
public:
	explicit SettingsForm(QWidget* parent) : QDialog(parent)
	{
		setObjectName(QStringLiteral("PoorMansTSqlFormatterSettings"));
		setWindowTitle(QStringLiteral("Poor Man's T-Sql Formatter - Settings"));
		auto* root = new QVBoxLayout(this);
		auto* checks = new QGridLayout();
		const std::vector<std::pair<const char*, const char*>> boxes = {{"chk_ExpandCommaLists", "Expand Comma Lists"},
			{"chk_TrailingCommas", "Trailing Commas"}, {"chk_SpaceAfterExpandedComma", "Space after Expanded Comma"},
			{"chk_ExpandBooleanExpressions", "Expand Boolean Expressions"}, {"chk_ExpandCaseStatements", "Expand Case Statements"},
			{"chk_ExpandBetweenConditions", "Expand Between Conditions"}, {"chk_BreakJoinOnSections", "Break Join ON Sections"},
			{"chk_UppercaseKeywords", "Uppercase Keywords"}, {"chk_StandardizeKeywords", "Standardize Keywords"}, {"chk_ExpandInLists", "Expand IN Lists"}};
		int i = 0;
		for (const auto& [name, text] : boxes)
		{
			auto* c = new QCheckBox(QString::fromUtf8(text), this);
			c->setObjectName(QString::fromLatin1(name));
			checks->addWidget(c, i / 2, i % 2);
			i++;
		}
		root->addLayout(checks);
		auto* fields = new QGridLayout();
		auto field = [this, fields](int row, const char* name, const char* label, const char* hint) {
			auto* e = new QLineEdit(this);
			e->setObjectName(QString::fromLatin1(name));
			fields->addWidget(new QLabel(QString::fromUtf8(label), this), row, 0);
			fields->addWidget(e, row, 1);
			if (hint)
				fields->addWidget(new QLabel(QString::fromUtf8(hint), this), row, 2);
			return e;
		};
		_indent = field(0, "txt_IndentString", "Indent String:", "(use \\t for tab and \\s for space)");
		_spacesPerTab = field(1, "txt_SpacesPerTab", "Spaces Per Tab:", "(for Max Width feature)");
		_maxLineWidth = field(2, "txt_MaxLineWidth", "Max Line Width:", nullptr);
		_statementBreaks = field(3, "txt_StatementBreaks", "Statement Breaks:", nullptr);
		_clauseBreaks = field(4, "txt_ClauseBreaks", "Clause Breaks:", nullptr);
		root->addLayout(fields);
		auto* buttons = new QHBoxLayout();
		auto* about = new QPushButton(QStringLiteral("About..."), this);
		about->setObjectName(QStringLiteral("btn_About"));
		auto* reset = new QPushButton(QStringLiteral("Reset"), this);
		reset->setObjectName(QStringLiteral("btn_Reset"));
		auto* save = new QPushButton(QStringLiteral("Save"), this);
		save->setObjectName(QStringLiteral("btn_Save"));
		save->setDefault(true);
		auto* cancel = new QPushButton(QStringLiteral("Cancel"), this);
		cancel->setObjectName(QStringLiteral("btn_Cancel"));
		for (QPushButton* b : {about, reset})
		{
			b->setAutoDefault(false);
			buttons->addWidget(b);
		}
		buttons->addStretch(1);
		buttons->addWidget(save);
		buttons->addWidget(cancel);
		root->addLayout(buttons);
		connect(about, &QPushButton::clicked, this, [this] { showAboutBox(this); });
		connect(reset, &QPushButton::clicked, this, [this] { loadControls(pmtsf::Options()); }); // Reset restores the settings it reset
		connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
		connect(save, &QPushButton::clicked, this, [this] {
			saveSettings();
			accept(); // DialogResult.OK, also after an error
		});
		loadControls(g_settings.options());
	}

private:
	QCheckBox* check(const char* name) const { return findChild<QCheckBox*>(QString::fromLatin1(name)); }

	void loadControls(const pmtsf::Options& o)
	{
		_indent->setText(QString(o.indentString).replace(QLatin1Char('\t'), QStringLiteral("\\t")).replace(QLatin1Char(' '), QStringLiteral("\\s")));
		_maxLineWidth->setText(QString::number(o.maxLineWidth));
		_spacesPerTab->setText(QString::number(o.spacesPerTab));
		_statementBreaks->setText(QString::number(o.newStatementLineBreaks));
		_clauseBreaks->setText(QString::number(o.newClauseLineBreaks));
		check("chk_ExpandBetweenConditions")->setChecked(o.expandBetweenConditions);
		check("chk_ExpandBooleanExpressions")->setChecked(o.expandBooleanExpressions);
		check("chk_ExpandCaseStatements")->setChecked(o.expandCaseStatements);
		check("chk_ExpandCommaLists")->setChecked(o.expandCommaLists);
		check("chk_ExpandInLists")->setChecked(o.expandInLists);
		check("chk_TrailingCommas")->setChecked(o.trailingCommas);
		check("chk_BreakJoinOnSections")->setChecked(o.breakJoinOnSections);
		check("chk_UppercaseKeywords")->setChecked(o.uppercaseKeywords);
		check("chk_SpaceAfterExpandedComma")->setChecked(o.spaceAfterExpandedComma);
		check("chk_StandardizeKeywords")->setChecked(o.keywordStandardization);
	}

	void saveSettings()
	{
		QString error;
		pmtsf::Options o;
		o.setIndentString(_indent->text());
		bool ok = parseInt(_maxLineWidth, o.maxLineWidth, error) && parseInt(_spacesPerTab, o.spacesPerTab, error)
			&& parseInt(_statementBreaks, o.newStatementLineBreaks, error) && parseInt(_clauseBreaks, o.newClauseLineBreaks, error);
		if (ok)
		{
			o.spaceAfterExpandedComma = check("chk_SpaceAfterExpandedComma")->isChecked();
			o.expandBetweenConditions = check("chk_ExpandBetweenConditions")->isChecked();
			o.expandBooleanExpressions = check("chk_ExpandBooleanExpressions")->isChecked();
			o.expandCaseStatements = check("chk_ExpandCaseStatements")->isChecked();
			o.expandCommaLists = check("chk_ExpandCommaLists")->isChecked();
			o.expandInLists = check("chk_ExpandInLists")->isChecked();
			o.trailingCommas = check("chk_TrailingCommas")->isChecked();
			o.breakJoinOnSections = check("chk_BreakJoinOnSections")->isChecked();
			o.uppercaseKeywords = check("chk_UppercaseKeywords")->isChecked();
			o.keywordStandardization = check("chk_StandardizeKeywords")->isChecked();
			g_settings.setOptions(o);
			ok = g_settings.save(&error);
		}
		if (!ok)
		{
			QMessageBox box(QMessageBox::NoIcon, QString(), QStringLiteral("Error saving settings. Detail:\n%1").arg(error), QMessageBox::Ok, this);
			box.setObjectName(QStringLiteral("PoorMansTSqlFormatterSaveError"));
			box.exec();
		}
	}

	static bool parseInt(QLineEdit* e, int& out, QString& error)
	{
		bool ok = false;
		const int v = e->text().trimmed().toInt(&ok);
		if (!ok)
		{
			error = QStringLiteral("Input string was not in a correct format.");
			return false;
		}
		out = v;
		return true;
	}

	QLineEdit* _indent;
	QLineEdit* _spacesPerTab;
	QLineEdit* _maxLineWidth;
	QLineEdit* _statementBreaks;
	QLineEdit* _clauseBreaks;
};

// ---------------------------------------------------------------------------------------------------------------
// Main.cs

QString documentNewLine()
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

QString decode(const std::string& bytes, bool utf8)
{
	return utf8 ? QString::fromStdString(bytes) : QString::fromLatin1(bytes.data(), static_cast<qsizetype>(bytes.size()));
}

QByteArray encode(const QString& text, bool utf8)
{
	return utf8 ? text.toUtf8() : text.toLatin1();
}

// FormatAndWarn: false when the user cancels after parse errors
bool formatAndWarn(const QString& input, QString& output)
{
	bool errors = false;
	try
	{
		const QString nl = documentNewLine();
		output = pmtsf::format(input, g_options, QStringLiteral("--WARNING! ERRORS ENCOUNTERED DURING SQL PARSING!") + nl, nl, &errors);
	}
	catch (const std::exception& e)
	{
		nplx::messageBox(kPluginName.toStdString(), std::string("The code could not be formatted: ") + e.what(), true);
		return false;
	}
	if (errors)
	{
		QMessageBox box(QMessageBox::NoIcon, QStringLiteral("Errors found. Continue?"),
			QStringLiteral("Errors found during SQL parsing. Would you like to apply formatting anyway?"), QMessageBox::Ok | QMessageBox::Cancel, mainWindow());
		box.setObjectName(QStringLiteral("PoorMansTSqlFormatterParseErrors"));
		if (box.exec() != QMessageBox::Ok)
			return false;
	}
	return true;
}

void formatSqlCommand()
{
	ensureLoaded();
	const bool utf8 = host().sci(SCI_GETCODEPAGE) == SC_CP_UTF8;
	const Sci_Position selStart = host().sci(SCI_GETSELECTIONSTART), selEnd = host().sci(SCI_GETSELECTIONEND);
	QString output;
	if (selEnd > selStart)
	{
		if (formatAndWarn(decode(host().textRange(selStart, selEnd), utf8), output))
		{
			const QByteArray bytes = encode(output, utf8);
			host().sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(bytes.constData()));
		}
		return;
	}
	const std::string doc = host().text();
	const Sci_Position caret = host().sci(SCI_GETCURRENTPOS);
	if (!formatAndWarn(decode(doc, utf8), output))
		return;
	const QByteArray bytes = encode(output, utf8);
	const Sci_Position newPosition = doc.empty() ? 0 : static_cast<Sci_Position>(std::llround(1.0 * caret * bytes.size() / static_cast<double>(doc.size())));
	host().sci(SCI_BEGINUNDOACTION);
	host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(bytes.constData()));
	host().sci(SCI_ENDUNDOACTION);
	host().sci(SCI_SETSEL, static_cast<WPARAM>(newPosition), static_cast<LPARAM>(newPosition));
}

void formattingOptionsCommand()
{
	ensureLoaded();
	SettingsForm settings(mainWindow());
	if (settings.exec() == QDialog::Accepted)
		g_options = g_settings.options();
}

FuncItem g_funcs[2];
} // namespace

extern "C" NPLX_PLUGIN_EXPORT int getAbiVersion()
{
	return NPLX_PLUGIN_ABI_VERSION;
}

extern "C" NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	host().setInfo(data);
	nplx::setItemName(g_funcs[0], "Format T-SQL Code");
	g_funcs[0]._pFunc = formatSqlCommand;
	nplx::setItemName(g_funcs[1], "T-SQL Formating Options...");
	g_funcs[1]._pFunc = formattingOptionsCommand;
}

extern "C" NPLX_PLUGIN_EXPORT const char* getName()
{
	return "Poor Man's T-Sql Formatter";
}

extern "C" NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = 2;
	return g_funcs;
}

extern "C" NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n)
{
	if (n->nmhdr.code == NPPN_READY)
		ensureLoaded();
}

extern "C" NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM)
{
	return TRUE;
}
