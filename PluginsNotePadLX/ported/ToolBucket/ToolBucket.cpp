// ToolBucket 1.10 - a bucket of small tools
// Copyright 2011-2012 Paul Heasley, Apache License 2.0 (see LICENSE)
// https://github.com/phdesign/NppToolBucket
//
// A C++/Qt rewrite of upstream's C# plugin (Main.cs, FindAndReplace.cs, GuidGenerator.cs, IndentationSettings.cs,
// Helpers.cs, Forms/*):
//  - Change indentation settings (Alt+Shift+I): tab size, indent size, use tabs; Convert also rewrites the
//    indentation of every line;
//  - Multiline find and replace (Alt+Shift+F): a non-modal window with multi-line find and replace texts, their
//    history (10 entries), match case / whole word / regular expression / search from beginning / backwards, and
//    search in the selected text, the current document or all open documents; Find Next, Find All (bookmarks the
//    lines and marks the matches), Count, Replace, Replace All;
//  - Clear find all: removes the find marks and bookmarks in every open document;
//  - Generate GUID (Alt+Shift+G) with braces / uppercase / hyphens / how many, or without asking;
//  - Generate Lorem Ipsum, Compute MD5 hash, Compute SHA1 hash, Base 64 encode, Base 64 decode (on the selection, or
//    the whole document when nothing is selected; the result replaces the selection);
//  - Open config file (NppToolBucket.ini with upstream's sections and keys), About; toolbar buttons for the
//    indentation settings and the find and replace window (ShowTabBarIcons).
//
// NPLX: the hashes are computed on the UTF-8 bytes of the text (upstream: Encoding.Default, the Windows ANSI code page;
//       the Linux system encoding is UTF-8).
// NPLX: the find and replace texts are multi-line; their line breaks become the document's end of line (upstream's
//       Windows text boxes always give \r\n).
// NPLX: Find All and Clear find all set NotePadLX's bookmark marker (20; upstream used 24, the value of older Notepad++
//       versions) and the find-mark indicator 31.
// NPLX: Base 64 decode of text that is not Base 64 shows a message (upstream: an unhandled .NET exception).
// NPLX: the ini is rewritten by the plugin kit when saved, so comments in it are not kept.

#include "NplxPluginKit.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>

#include <dlfcn.h>
#include <optional>
#include <string>
#include <vector>

using nplx::host;

namespace
{
	constexpr const char* kVersion = "1.10";
	constexpr int kMaxHistoryItems = 10;
	constexpr int kUseSelectionAsFindTextLength = 200;
	constexpr int kIndicatorMatch = 31;
	constexpr int kBookmarkMarker = 20;

	const char* kLoremIpsum =
		"Lorem ipsum dolor sit amet, consectetur adipisicing elit, sed do eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad "
		"minim veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure dolor in reprehenderit "
		"in voluptate velit esse cillum dolore eu fugiat nulla pariatur. Excepteur sint occaecat cupidatat non proident, sunt in culpa qui officia "
		"deserunt mollit anim id est laborum.";

	enum CmdIndex
	{
		IndentationSettingsCmd = 0,
		FindAndReplaceCmd,
		Separator1,
		GenerateGuidCmd,
		GenerateLoremIpsumCmd,
		ComputeMD5HashCmd,
		ComputeSHA1HashCmd,
		Base64EncodeCmd,
		Base64DecodeCmd,
		Separator2,
		OpenConfigFileCmd,
		AboutCmd,
		ClearFindAllCmd,
		CmdCount
	};

	FuncItem g_funcs[CmdCount];
	ShortcutKey g_keyIndent{false, true, true, 'I'};
	ShortcutKey g_keyFind{false, true, true, 'F'};
	ShortcutKey g_keyGuid{false, true, true, 'G'};

	std::string pluginDir()
	{
		Dl_info i{};
		dladdr(reinterpret_cast<void*>(&pluginDir), &i);
		std::string p = i.dli_fname ? i.dli_fname : "";
		return p.substr(0, p.find_last_of('/'));
	}

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }
	LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) { return host().sci(msg, w, l); }

	// ---------------------------------------------------------------------------------------------------------------
	// Settings (upstream Infrastructure/Settings.cs): NppToolBucket.ini, "True"/"False" booleans

	nplx::Settings& ini()
	{
		static nplx::Settings s("NppToolBucket");
		return s;
	}

	bool getBool(const char* section, const char* key, bool def)
	{
		const QString v = QString::fromStdString(ini().get(section, key, ""));
		if (v.isEmpty())
			return def;
		if (v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0 || v == QLatin1String("1"))
			return true;
		if (v.compare(QLatin1String("false"), Qt::CaseInsensitive) == 0 || v == QLatin1String("0"))
			return false;
		return def;
	}
	int getInt(const char* section, const char* key, int def)
	{
		bool ok = false;
		const int v = QString::fromStdString(ini().get(section, key, "")).toInt(&ok);
		return ok ? v : def;
	}
	void setBool(const char* section, const char* key, bool v) { ini().set(section, key, v ? "True" : "False"); }

	void loadSettings()
	{
		const QString path = QString::fromStdString(ini().path());
		if (!QFile::exists(path))
		{
			QDir().mkpath(QString::fromStdString(host().pluginsConfigDir()));
			QFile f(path);
			if (f.open(QIODevice::WriteOnly))
				f.write("; ToolBucket plugin configuration file.\n"
						"; Please restart Notepad++ after modifying this file for changes to take effect.\n"
						"; ShowTabBarIcons: If true, displays icons in the tab bar for some of the main plugin operations\n"
						"[Global]\nShowTabBarIcons=True\n");
		}
		ini().load();
	}

	enum class SearchIn
	{
		SelectedText = 0,
		CurrentDocument,
		OpenDocuments
	};
	const char* searchInName(SearchIn s)
	{
		return s == SearchIn::SelectedText ? "SelectedText" : s == SearchIn::OpenDocuments ? "OpenDocuments" : "CurrentDocument";
	}

	struct FindSettings
	{
		QStringList findHistory, replaceHistory;
		bool matchCase = false, matchWholeWord = false, useRegularExpression = false, searchFromBegining = false, searchBackwards = false;
		SearchIn searchIn = SearchIn::CurrentDocument;
		QSize windowSize;
		QPoint windowLocation;
		bool hasLocation = false;

		static QStringList list(const std::string& s)
		{
			QStringList out;
			for (const QJsonValue& v : QJsonDocument::fromJson(QByteArray::fromStdString(s)).array())
				out << v.toString();
			return out;
		}
		static std::string json(const QStringList& l) { return QJsonDocument(QJsonArray::fromStringList(l)).toJson(QJsonDocument::Compact).toStdString(); }

		void reload()
		{
			matchCase = getBool("FindAndReplace", "MatchCase", false);
			matchWholeWord = getBool("FindAndReplace", "MatchWholeWord", false);
			searchBackwards = getBool("FindAndReplace", "SearchBackwards", false);
			searchFromBegining = getBool("FindAndReplace", "SearchFromBegining", false);
			useRegularExpression = getBool("FindAndReplace", "UseRegularExpression", false);
			const QString in = QString::fromStdString(ini().get("FindAndReplace", "SearchIn", ""));
			searchIn = in.compare(QLatin1String("SelectedText"), Qt::CaseInsensitive) == 0 ? SearchIn::SelectedText
				: in.compare(QLatin1String("OpenDocuments"), Qt::CaseInsensitive) == 0		 ? SearchIn::OpenDocuments
																							 : SearchIn::CurrentDocument;
			findHistory = list(ini().get("FindAndReplace", "FindHistory", ""));
			replaceHistory = list(ini().get("FindAndReplace", "ReplaceHistory", ""));
			const QStringList size = QString::fromStdString(ini().get("FindAndReplace", "WindowSize", "")).split(QLatin1Char(','));
			if (size.size() == 2)
				windowSize = QSize(size[0].toInt(), size[1].toInt());
			const QStringList loc = QString::fromStdString(ini().get("FindAndReplace", "WindowLocation", "")).split(QLatin1Char(','));
			hasLocation = loc.size() == 2;
			if (hasLocation)
				windowLocation = QPoint(loc[0].toInt(), loc[1].toInt());
		}

		void save()
		{
			setBool("FindAndReplace", "MatchCase", matchCase);
			setBool("FindAndReplace", "MatchWholeWord", matchWholeWord);
			setBool("FindAndReplace", "SearchBackwards", searchBackwards);
			setBool("FindAndReplace", "SearchFromBegining", searchFromBegining);
			setBool("FindAndReplace", "UseRegularExpression", useRegularExpression);
			ini().set("FindAndReplace", "SearchIn", searchInName(searchIn));
			ini().set("FindAndReplace", "FindHistory", json(findHistory));
			ini().set("FindAndReplace", "ReplaceHistory", json(replaceHistory));
			ini().set("FindAndReplace", "WindowSize", windowSize.isValid() && !windowSize.isEmpty() ? QStringLiteral("%1,%2").arg(windowSize.width()).arg(windowSize.height()).toStdString() : "");
			ini().set("FindAndReplace", "WindowLocation", hasLocation ? QStringLiteral("%1,%2").arg(windowLocation.x()).arg(windowLocation.y()).toStdString() : "");
		}
	} g_find;

	struct GuidSettings
	{
		bool useUppercase = false, includeBraces = false, includeHyphens = true, dontAsk = false;
		int howMany = 1;
		void reload()
		{
			useUppercase = getBool("Guids", "UseUppercase", false);
			includeBraces = getBool("Guids", "IncludeBraces", false);
			includeHyphens = getBool("Guids", "IncludeHyphens", true);
			howMany = getInt("Guids", "HowMany", 1);
			dontAsk = getBool("Guids", "DontAsk", false);
		}
		void save()
		{
			setBool("Guids", "UseUppercase", useUppercase);
			setBool("Guids", "IncludeBraces", includeBraces);
			setBool("Guids", "IncludeHyphens", includeHyphens);
			ini().set("Guids", "HowMany", std::to_string(howMany));
			setBool("Guids", "DontAsk", dontAsk);
		}
	} g_guids;

	// ---------------------------------------------------------------------------------------------------------------
	// The editor (upstream PluginCore/Editor.cs)

	struct Range
	{
		Sci_Position cpMin = 0, cpMax = 0;
		bool operator==(const Range& o) const { return cpMin == o.cpMin && cpMax == o.cpMax; }
	};

	QString selectedText() { return QString::fromStdString(host().selectedText()); }
	QString selectedOrAllText()
	{
		const QString s = selectedText();
		return s.isEmpty() ? QString::fromStdString(host().text()) : s;
	}
	void setSelectedText(const QString& text)
	{
		const QByteArray utf8 = text.toUtf8();
		sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(utf8.constData()));
	}
	Range selectionRange() { return {static_cast<Sci_Position>(sci(SCI_GETSELECTIONSTART)), static_cast<Sci_Position>(sci(SCI_GETSELECTIONEND))}; }
	Range targetRange() { return {static_cast<Sci_Position>(sci(SCI_GETTARGETSTART)), static_cast<Sci_Position>(sci(SCI_GETTARGETEND))}; }
	Sci_Position documentLength() { return static_cast<Sci_Position>(sci(SCI_GETLENGTH)); }

	// the find text in the document's end of line
	QByteArray toDocument(const QString& text)
	{
		QString t = text;
		t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
		const int eol = static_cast<int>(sci(SCI_GETEOLMODE));
		const QString lineEnd = eol == SC_EOL_CRLF ? QStringLiteral("\r\n") : eol == SC_EOL_CR ? QStringLiteral("\r") : QStringLiteral("\n");
		t.replace(QLatin1Char('\n'), lineEnd);
		return t.toUtf8();
	}

	Sci_Position findInTarget(const QString& findText, Sci_Position start, Sci_Position end)
	{
		sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(start), end);
		const QByteArray f = toDocument(findText);
		return static_cast<Sci_Position>(sci(SCI_SEARCHINTARGET, static_cast<WPARAM>(f.size()), reinterpret_cast<LPARAM>(f.constData())));
	}

	Sci_Position replaceTarget(const QString& text, bool regex)
	{
		const QByteArray r = toDocument(text);
		return static_cast<Sci_Position>(sci(regex ? SCI_REPLACETARGETRE : SCI_REPLACETARGET, static_cast<WPARAM>(r.size()), reinterpret_cast<LPARAM>(r.constData())));
	}

	void ensureRangeVisible(Sci_Position start, Sci_Position end)
	{
		const LRESULT lineStart = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(std::min(start, end)));
		const LRESULT lineEnd = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(std::max(start, end)));
		for (LRESULT line = lineStart; line <= lineEnd; ++line)
			sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(line));
	}

	void removeFindMarks()
	{
		sci(SCI_SETINDICATORCURRENT, kIndicatorMatch);
		sci(SCI_INDICATORCLEARRANGE, 0, documentLength());
	}
	void removeAllBookmarks() { sci(SCI_MARKERDELETEALL, kBookmarkMarker); }
	void addBookmark(LRESULT line)
	{
		if (!(sci(SCI_MARKERGET, static_cast<WPARAM>(line)) & (1 << kBookmarkMarker)))
			sci(SCI_MARKERADD, static_cast<WPARAM>(line), kBookmarkMarker);
	}

	int currentView()
	{
		int view = 0;
		host().npp(NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&view));
		return view;
	}
	int currentDocIndex(int view) { return static_cast<int>(host().npp(NPPM_GETCURRENTDOCINDEX, 0, view)); }
	int fileCount(int view) { return static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view + 1)); }
	void activateDoc(int view, int index) { host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(view), index); }

	// ---------------------------------------------------------------------------------------------------------------
	// Helpers.cs

	void computeHash(QCryptographicHash::Algorithm algorithm)
	{
		const QString text = selectedOrAllText();
		if (text.isEmpty())
			return;
		setSelectedText(QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), algorithm).toHex().toUpper()));
	}
	void computeMD5Hash() { computeHash(QCryptographicHash::Md5); }
	void computeSHA1Hash() { computeHash(QCryptographicHash::Sha1); }
	void generateLoremIpsum() { setSelectedText(QString::fromLatin1(kLoremIpsum)); }

	void base64Encode()
	{
		const QString text = selectedOrAllText();
		if (text.isEmpty())
			return;
		setSelectedText(QString::fromLatin1(text.toUtf8().toBase64()));
	}

	void base64Decode()
	{
		const QString text = selectedOrAllText();
		if (text.isEmpty())
			return;
		QByteArray input = text.toLatin1();
		input.replace(' ', QByteArray()).replace('\t', QByteArray()).replace('\r', QByteArray()).replace('\n', QByteArray());
		const auto result = QByteArray::fromBase64Encoding(input, QByteArray::AbortOnBase64DecodingErrors);
		if (!result)
		{
			nplx::messageBox("ToolBucket", "The input is not a valid Base-64 string.", true);
			return;
		}
		setSelectedText(QString::fromUtf8(*result));
	}

	void clearFindAllInView(int view)
	{
		const int original = currentDocIndex(view);
		const int count = fileCount(view);
		for (int i = 0; i < count; ++i)
		{
			activateDoc(view, i);
			removeFindMarks();
			removeAllBookmarks();
		}
		activateDoc(view, original);
	}

	void clearFindAllInAllDocuments()
	{
		const int original = currentView();
		const int other = original == MAIN_VIEW ? SUB_VIEW : MAIN_VIEW;
		// the other view first, to leave the user in the original view
		if (fileCount(other) > 0 && currentDocIndex(other) >= 0)
			clearFindAllInView(other);
		clearFindAllInView(original);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// GuidGenerator.cs

	void generateGuid()
	{
		if (!g_guids.dontAsk)
		{
			QDialog dlg(mainWindow());
			dlg.setObjectName(QStringLiteral("ToolBucketGuids"));
			dlg.setWindowTitle(QStringLiteral("Generate GUIDs"));
			auto* layout = new QVBoxLayout(&dlg);
			auto* howManyRow = new QHBoxLayout;
			howManyRow->addWidget(new QLabel(QStringLiteral("How many?")));
			auto* howMany = new QSpinBox;
			howMany->setObjectName(QStringLiteral("howMany"));
			howMany->setRange(1, 10000);
			howMany->setValue(std::max(1, g_guids.howMany));
			howManyRow->addWidget(howMany);
			howManyRow->addStretch();
			layout->addLayout(howManyRow);
			auto* hyphens = new QCheckBox(QStringLiteral("Include hyphens"));
			hyphens->setObjectName(QStringLiteral("hyphens"));
			hyphens->setChecked(g_guids.includeHyphens);
			auto* braces = new QCheckBox(QStringLiteral("Include braces '{ }'"));
			braces->setObjectName(QStringLiteral("braces"));
			braces->setChecked(g_guids.includeBraces);
			auto* uppercase = new QCheckBox(QStringLiteral("Use uppercase"));
			uppercase->setObjectName(QStringLiteral("uppercase"));
			uppercase->setChecked(g_guids.useUppercase);
			auto* dontAsk = new QCheckBox(QStringLiteral("Don't ask again (use config file)"));
			dontAsk->setObjectName(QStringLiteral("dontAsk"));
			dontAsk->setChecked(g_guids.dontAsk);
			for (QCheckBox* c : {hyphens, braces, uppercase, dontAsk})
				layout->addWidget(c);
			auto* buttons = new QDialogButtonBox;
			QPushButton* generate = buttons->addButton(QStringLiteral("Generate"), QDialogButtonBox::AcceptRole);
			generate->setObjectName(QStringLiteral("generate"));
			generate->setDefault(true);
			layout->addWidget(buttons);
			QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
			if (dlg.exec() != QDialog::Accepted)
				return;
			g_guids.includeBraces = braces->isChecked();
			g_guids.useUppercase = uppercase->isChecked();
			g_guids.includeHyphens = hyphens->isChecked();
			g_guids.howMany = howMany->value();
			g_guids.dontAsk = dontAsk->isChecked();
		}
		QStringList guids;
		for (int i = 0; i < g_guids.howMany; ++i)
		{
			QString guid = QUuid::createUuid().toString(QUuid::WithoutBraces);
			if (g_guids.useUppercase)
				guid = guid.toUpper();
			if (g_guids.includeBraces)
				guid = QLatin1Char('{') + guid + QLatin1Char('}');
			guids << guid;
		}
		const int eol = static_cast<int>(sci(SCI_GETEOLMODE));
		QString result = guids.join(eol == SC_EOL_CRLF ? QStringLiteral("\r\n") : eol == SC_EOL_CR ? QStringLiteral("\r") : QStringLiteral("\n"));
		if (!g_guids.includeHyphens)
			result.remove(QLatin1Char('-'));
		setSelectedText(result);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// IndentationSettings.cs

	QString createIndentation(int indent, int tabSize, bool insertSpaces)
	{
		QString indentation;
		if (!insertSpaces)
			while (indent >= tabSize)
			{
				indentation += QLatin1Char('\t');
				indent -= tabSize;
			}
		while (indent > 0)
		{
			indentation += QLatin1Char(' ');
			--indent;
		}
		return indentation;
	}

	void convertIndentation(int tabSize, bool useTabs)
	{
		sci(SCI_BEGINUNDOACTION);
		const LRESULT maxLine = sci(SCI_GETLINECOUNT);
		for (LRESULT line = 0; line < maxLine; ++line)
		{
			const auto lineStart = static_cast<Sci_Position>(sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)));
			const int indent = static_cast<int>(sci(SCI_GETLINEINDENTATION, static_cast<WPARAM>(line)));
			const auto indentPos = static_cast<Sci_Position>(sci(SCI_GETLINEINDENTPOSITION, static_cast<WPARAM>(line)));
			constexpr int maxIndentation = 1000;
			if (indent >= maxIndentation)
				continue;
			const QString now = QString::fromStdString(host().textRange(lineStart, indentPos));
			const QString wanted = createIndentation(indent, std::max(1, tabSize), !useTabs);
			if (now != wanted)
			{
				const QByteArray w = wanted.toUtf8();
				sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(lineStart), indentPos);
				sci(SCI_REPLACETARGET, static_cast<WPARAM>(w.size()), reinterpret_cast<LPARAM>(w.constData()));
			}
		}
		sci(SCI_ENDUNDOACTION);
	}

	void indentationSettings()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("ToolBucketIndentation"));
		dlg.setWindowTitle(QStringLiteral("Indentation Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* form = new QFormLayout;
		auto* tabSize = new QLineEdit(QString::number(sci(SCI_GETTABWIDTH)));
		tabSize->setObjectName(QStringLiteral("tabSize"));
		auto* indentSize = new QLineEdit(QString::number(sci(SCI_GETINDENT)));
		indentSize->setObjectName(QStringLiteral("indentSize"));
		auto* useTabs = new QCheckBox;
		useTabs->setObjectName(QStringLiteral("useTabs"));
		useTabs->setChecked(sci(SCI_GETUSETABS) != 0);
		form->addRow(QStringLiteral("Tab Size:"), tabSize);
		form->addRow(QStringLiteral("Indent Size:"), indentSize);
		form->addRow(QStringLiteral("Use Tabs:"), useTabs);
		layout->addLayout(form);
		auto* buttons = new QDialogButtonBox;
		QPushButton* ok = buttons->addButton(QStringLiteral("OK"), QDialogButtonBox::AcceptRole);
		ok->setObjectName(QStringLiteral("ok"));
		ok->setDefault(true);
		buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole)->setObjectName(QStringLiteral("cancel"));
		QPushButton* convert = buttons->addButton(QStringLiteral("Convert"), QDialogButtonBox::ActionRole);
		convert->setObjectName(QStringLiteral("convert"));
		layout->addWidget(buttons);
		bool convertIndent = false;
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		QObject::connect(convert, &QPushButton::clicked, &dlg, [&] {
			convertIndent = true;
			dlg.accept();
		});
		if (dlg.exec() != QDialog::Accepted)
			return;
		bool okTab = false, okIndent = false;
		const int tab = tabSize->text().toInt(&okTab);
		const int indent = indentSize->text().toInt(&okIndent);
		const int tabValue = okTab ? tab : -1;
		const int indentValue = okIndent ? indent : -1;
		if (tabValue > 0)
			sci(SCI_SETTABWIDTH, static_cast<WPARAM>(tabValue));
		if (indentValue >= 0)
			sci(SCI_SETINDENT, static_cast<WPARAM>(indentValue));
		sci(SCI_SETUSETABS, useTabs->isChecked() ? 1 : 0);
		if (convertIndent)
			convertIndentation(tabValue, useTabs->isChecked());
	}

	// ---------------------------------------------------------------------------------------------------------------
	// FindAndReplace.cs and Forms/FindAndReplaceForm.cs

	enum class Action
	{
		FindNext,
		FindAll,
		Replace,
		ReplaceAll,
		Count
	};

	class FindWindow : public QDialog
	{
	public:
		FindWindow()
			: QDialog(mainWindow())
		{
			setObjectName(QStringLiteral("ToolBucketFindReplace"));
			setWindowTitle(QStringLiteral("Multiline Find and Replace"));
			setModal(false);
			auto* outer = new QHBoxLayout(this);
			auto* left = new QGridLayout;
			left->addWidget(new QLabel(QStringLiteral("Fin&d:")), 0, 0, Qt::AlignTop);
			m_find = new QPlainTextEdit;
			m_find->setObjectName(QStringLiteral("findText"));
			m_find->setTabChangesFocus(true);
			left->addWidget(m_find, 0, 1);
			m_findHistory = new QToolButton;
			m_findHistory->setObjectName(QStringLiteral("findHistory"));
			m_findHistory->setText(QStringLiteral("\u25BE"));
			m_findHistory->setToolTip(QStringLiteral("History"));
			left->addWidget(m_findHistory, 0, 2, Qt::AlignTop);
			left->addWidget(new QLabel(QStringLiteral("Re&place:")), 1, 0, Qt::AlignTop);
			m_replace = new QPlainTextEdit;
			m_replace->setObjectName(QStringLiteral("replaceText"));
			m_replace->setTabChangesFocus(true);
			left->addWidget(m_replace, 1, 1);
			m_replaceHistory = new QToolButton;
			m_replaceHistory->setObjectName(QStringLiteral("replaceHistory"));
			m_replaceHistory->setText(QStringLiteral("\u25BE"));
			m_replaceHistory->setToolTip(QStringLiteral("History"));
			left->addWidget(m_replaceHistory, 1, 2, Qt::AlignTop);
			left->addWidget(new QLabel(QStringLiteral("Options:")), 2, 0, Qt::AlignTop);
			auto* options = new QGridLayout;
			m_matchCase = new QCheckBox(QStringLiteral("Match ca&se"));
			m_matchCase->setObjectName(QStringLiteral("matchCase"));
			m_wholeWord = new QCheckBox(QStringLiteral("Match &whole word"));
			m_wholeWord->setObjectName(QStringLiteral("matchWholeWord"));
			m_fromBegining = new QCheckBox(QStringLiteral("Search from begining"));
			m_fromBegining->setObjectName(QStringLiteral("searchFromBegining"));
			m_backwards = new QCheckBox(QStringLiteral("Search bac&kwards"));
			m_backwards->setObjectName(QStringLiteral("searchBackwards"));
			m_regex = new QCheckBox(QStringLiteral("Use regular e&xpression"));
			m_regex->setObjectName(QStringLiteral("useRegularExpression"));
			options->addWidget(m_matchCase, 0, 0);
			options->addWidget(m_fromBegining, 0, 1);
			options->addWidget(m_wholeWord, 1, 0);
			options->addWidget(m_backwards, 1, 1);
			options->addWidget(m_regex, 2, 0);
			auto* searchInRow = new QHBoxLayout;
			searchInRow->addWidget(new QLabel(QStringLiteral("Search in:")));
			m_searchIn = new QComboBox;
			m_searchIn->setObjectName(QStringLiteral("searchIn"));
			m_searchIn->addItems({QStringLiteral("Selected Text"), QStringLiteral("Current Document"), QStringLiteral("All Open Documents")});
			searchInRow->addWidget(m_searchIn);
			searchInRow->addStretch();
			options->addLayout(searchInRow, 3, 0, 1, 2);
			left->addLayout(options, 2, 1, 1, 2);
			left->setRowStretch(0, 1);
			left->setRowStretch(1, 1);
			outer->addLayout(left, 1);

			auto* right = new QVBoxLayout;
			auto button = [&](const char* text, const char* name, Action action) {
				auto* b = new QPushButton(QString::fromUtf8(text));
				b->setObjectName(QString::fromUtf8(name));
				b->setAutoDefault(false);
				connect(b, &QPushButton::clicked, this, [this, action] { doAction(action); });
				right->addWidget(b);
				return b;
			};
			button("&Find Next", "findNext", Action::FindNext)->setDefault(true);
			m_findAll = button("Find A&ll", "findAll", Action::FindAll);
			m_count = button("C&ount", "count", Action::Count);
			right->addSpacing(12);
			button("&Replace", "replace", Action::Replace);
			button("Replace &All", "replaceAll", Action::ReplaceAll);
			right->addStretch();
			auto* close = new QPushButton(QStringLiteral("&Close"));
			close->setObjectName(QStringLiteral("close"));
			close->setAutoDefault(false);
			connect(close, &QPushButton::clicked, this, &QDialog::hide);
			right->addWidget(close);
			outer->addLayout(right);

			connect(m_backwards, &QCheckBox::toggled, this, [this](bool on) { m_fromBegining->setText(on ? QStringLiteral("Search from end") : QStringLiteral("Search from begining")); });
			connect(m_regex, &QCheckBox::toggled, this, [this](bool on) {
				m_findAll->setEnabled(!on);
				m_count->setEnabled(!on);
			});
			connect(m_findHistory, &QToolButton::clicked, this, [this] { showHistory(m_findHistory, g_find.findHistory, m_find); });
			connect(m_replaceHistory, &QToolButton::clicked, this, [this] { showHistory(m_replaceHistory, g_find.replaceHistory, m_replace); });

			m_matchCase->setChecked(g_find.matchCase);
			m_wholeWord->setChecked(g_find.matchWholeWord);
			m_regex->setChecked(g_find.useRegularExpression);
			m_fromBegining->setChecked(g_find.searchFromBegining);
			m_backwards->setChecked(g_find.searchBackwards);
			m_searchIn->setCurrentIndex(static_cast<int>(g_find.searchIn));
			updateHistoryButtons();
			resize(g_find.windowSize.isValid() && !g_find.windowSize.isEmpty() ? g_find.windowSize : QSize(560, 360));
			if (g_find.hasLocation)
				move(g_find.windowLocation);
		}

		// upstream ShowForm
		void showForm()
		{
			if (isVisible())
			{
				raise();
				activateWindow();
				return;
			}
			if (m_searchIn->currentIndex() == static_cast<int>(SearchIn::SelectedText))
				m_searchIn->setCurrentIndex(static_cast<int>(SearchIn::CurrentDocument));
			// a small selection becomes the find text, a larger one the search scope
			const LRESULT selLength = sci(SCI_GETSELECTIONEND) - sci(SCI_GETSELECTIONSTART);
			if (selLength > 1)
			{
				const QString sel = selectedText();
				if (selLength < kUseSelectionAsFindTextLength && !sel.contains(QLatin1Char('\n')))
					m_find->setPlainText(sel);
				else
					m_searchIn->setCurrentIndex(static_cast<int>(SearchIn::SelectedText));
			}
			show();
			m_find->setFocus();
			m_find->selectAll();
		}

		void doAction(Action action);

	private:
		void message(const QString& text) { nplx::messageBox(windowTitle().toStdString(), text.toStdString()); }

		static QString shorten(QString value)
		{
			value.replace(QLatin1Char('\r'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' '));
			if (value.size() <= 60)
				return value;
			return value.left(40) + QStringLiteral("...") + value.right(17);
		}

		void showHistory(QToolButton* button, const QStringList& history, QPlainTextEdit* target)
		{
			QMenu menu(this);
			for (const QString& item : history)
				menu.addAction(shorten(item), this, [target, item] { target->setPlainText(item); });
			menu.exec(button->mapToGlobal(QPoint(button->width(), 0)));
		}

		void updateHistoryButtons()
		{
			m_findHistory->setEnabled(!g_find.findHistory.isEmpty());
			m_replaceHistory->setEnabled(!g_find.replaceHistory.isEmpty());
		}

		static bool saveHistory(QStringList& history, const QString& text)
		{
			if (text.isEmpty())
				return false;
			history.removeAll(text);
			history.prepend(text);
			while (history.size() > kMaxHistoryItems)
				history.removeLast();
			return true;
		}

		void setSearchFlags()
		{
			const int flags = (g_find.matchWholeWord ? SCFIND_WHOLEWORD : 0) | (g_find.matchCase ? SCFIND_MATCHCASE : 0)
				| (g_find.useRegularExpression ? SCFIND_REGEXP | SCFIND_POSIX : 0);
			sci(SCI_SETSEARCHFLAGS, static_cast<WPARAM>(flags));
		}

		bool selected() const { return g_find.searchIn == SearchIn::SelectedText; }

		bool isViewVisible(int targetView)
		{
			const int view = currentView();
			if (view == targetView)
				return true;
			const auto* sci = static_cast<QWidget*>(targetView == MAIN_VIEW ? host().data()._scintillaMainHandle : host().data()._scintillaSecondHandle);
			return sci && sci->isVisibleTo(mainWindow()) && fileCount(targetView) > 0;
		}

		Sci_Position findNext(const QString& findText);
		Sci_Position findInOtherDocument(const QString& findText, int view, int fileIndex);
		Sci_Position replace(const QString& findText, const QString& replaceText);
		int replaceAll(const QString& findText, const QString& replaceText, int document, int view);
		int findAll(const QString& findText, bool markAll);
		int findAllInView(const QString& findText, bool markAll, int view);
		int findAllInCurrentDocument(const QString& findText, bool markAll);

		QPlainTextEdit* m_find;
		QPlainTextEdit* m_replace;
		QToolButton* m_findHistory;
		QToolButton* m_replaceHistory;
		QCheckBox* m_matchCase;
		QCheckBox* m_wholeWord;
		QCheckBox* m_fromBegining;
		QCheckBox* m_backwards;
		QCheckBox* m_regex;
		QComboBox* m_searchIn;
		QPushButton* m_findAll;
		QPushButton* m_count;
		std::optional<Range> m_searchScope;
		std::optional<Range> m_lastMatch;
	};

	void FindWindow::doAction(Action action)
	{
		g_find.matchCase = m_matchCase->isChecked();
		g_find.matchWholeWord = m_wholeWord->isChecked();
		g_find.useRegularExpression = m_regex->isChecked();
		g_find.searchBackwards = m_backwards->isChecked();
		g_find.searchFromBegining = m_fromBegining->isChecked();
		g_find.searchIn = static_cast<SearchIn>(m_searchIn->currentIndex());
		g_find.windowSize = size();
		g_find.windowLocation = pos();
		g_find.hasLocation = true;

		const QString findText = m_find->toPlainText();
		const QString replaceText = m_replace->toPlainText();
		if (findText.isEmpty())
			return;
		if (saveHistory(g_find.findHistory, findText))
			updateHistoryButtons();

		if (selected())
		{
			const Range sel = selectionRange();
			// the user changed the selection: a new scope (the selection is the scope or the last match otherwise)
			if (m_searchScope && !(sel == *m_searchScope) && m_lastMatch && !(sel == *m_lastMatch) && sel.cpMin != sel.cpMax)
				m_searchScope.reset();
			if (!m_searchScope)
			{
				m_searchScope = sel;
				if (sel.cpMin == sel.cpMax)
				{
					m_searchScope.reset();
					message(QStringLiteral("No text selected"));
					return;
				}
				g_find.searchFromBegining = true;
			}
		}

		auto notFound = [&](bool documents) {
			message(QStringLiteral("%1 of %2 reached. No match found")
						.arg(g_find.searchBackwards ? QStringLiteral("Start") : QStringLiteral("End"),
							selected() ? QStringLiteral("scope") : documents ? QStringLiteral("document(s)") : QStringLiteral("document")));
			if (!g_find.searchFromBegining)
				m_fromBegining->setChecked(true);
			if (selected() && m_searchScope)
				sci(SCI_SETSEL, static_cast<WPARAM>(m_searchScope->cpMin), m_searchScope->cpMax);
			m_searchScope.reset();
		};

		switch (action)
		{
			case Action::FindNext:
				if (findNext(findText) == -1)
					notFound(true);
				else
					m_fromBegining->setChecked(false); // or only the first match is ever found
				break;
			case Action::FindAll:
				message(QStringLiteral("%1 matches found").arg(findAll(findText, true)));
				m_searchScope.reset();
				break;
			case Action::Count:
				message(QStringLiteral("%1 matches found").arg(findAll(findText, false)));
				m_searchScope.reset();
				break;
			case Action::Replace:
				if (saveHistory(g_find.replaceHistory, replaceText))
					updateHistoryButtons();
				if (replace(findText, replaceText) == -1)
					notFound(false);
				else
					m_fromBegining->setChecked(false);
				break;
			case Action::ReplaceAll:
			{
				if (saveHistory(g_find.replaceHistory, replaceText))
					updateHistoryButtons();
				int count = 0;
				if (g_find.searchIn == SearchIn::OpenDocuments)
				{
					const int view = isViewVisible(MAIN_VIEW) ? MAIN_VIEW : SUB_VIEW;
					activateDoc(view, 0);
					count = replaceAll(findText, replaceText, 0, view);
				}
				else
					count = replaceAll(findText, replaceText, -1, -1);
				message(QStringLiteral("%1 matches replaced").arg(count));
				m_searchScope.reset();
				break;
			}
		}
	}

	int FindWindow::replaceAll(const QString& findText, const QString& replaceText, int document, int view)
	{
		if (selected() && (!m_searchScope || m_searchScope->cpMin == m_searchScope->cpMax))
			return 0;
		int replacements = 0;
		setSearchFlags();
		const Sci_Position startPosition = selected() ? m_searchScope->cpMin : 0;
		Sci_Position endPosition = selected() ? m_searchScope->cpMax : documentLength();
		Sci_Position posFound = findInTarget(findText, startPosition, endPosition);
		if (findText == QLatin1String("^") && g_find.useRegularExpression)
		{
			// the start of line: hit the first line too
			posFound = startPosition;
			sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(startPosition), endPosition);
		}
		if (posFound != -1 && posFound <= endPosition)
		{
			sci(SCI_BEGINUNDOACTION);
			while (posFound != -1)
			{
				const Sci_Position matchEnd = targetRange().cpMax;
				const Sci_Position targetLength = matchEnd - posFound;
				int movePastEOL = 0;
				if (targetLength <= 0)
				{
					const char next = static_cast<char>(sci(SCI_GETCHARAT, static_cast<WPARAM>(matchEnd)));
					if (next == '\r' || next == '\n')
						movePastEOL = 1;
				}
				const Sci_Position replacedLength = replaceTarget(replaceText, g_find.useRegularExpression);
				endPosition += replacedLength - targetLength;
				Sci_Position lastMatch = posFound + replacedLength + movePastEOL;
				if (targetLength == 0)
					lastMatch = static_cast<Sci_Position>(sci(SCI_POSITIONAFTER, static_cast<WPARAM>(lastMatch)));
				posFound = lastMatch >= endPosition ? -1 : findInTarget(findText, lastMatch, endPosition);
				++replacements;
			}
			sci(SCI_ENDUNDOACTION);
		}
		if (g_find.searchIn == SearchIn::OpenDocuments)
		{
			if (document < fileCount(view) - 1)
			{
				activateDoc(view, ++document);
				replacements += replaceAll(findText, replaceText, document, view);
			}
			else if (view == MAIN_VIEW && isViewVisible(SUB_VIEW))
			{
				activateDoc(SUB_VIEW, 0);
				replacements += replaceAll(findText, replaceText, 0, SUB_VIEW);
			}
		}
		return replacements;
	}

	Sci_Position FindWindow::replace(const QString& findText, const QString& replaceText)
	{
		// the selection is a match: replace it
		const Range sel = selectionRange();
		setSearchFlags();
		if (findInTarget(findText, sel.cpMin, sel.cpMax) != -1)
		{
			const Range match = targetRange();
			if (sel == match)
			{
				const Sci_Position replacedLength = replaceTarget(replaceText, g_find.useRegularExpression);
				sci(SCI_SETSEL, static_cast<WPARAM>(sel.cpMin + replacedLength), sel.cpMin);
				m_lastMatch.reset();
			}
		}
		return findNext(findText);
	}

	int FindWindow::findAll(const QString& findText, bool markAll)
	{
		if (selected() && (!m_searchScope || m_searchScope->cpMin == m_searchScope->cpMax))
			return 0;
		if (g_find.searchIn != SearchIn::OpenDocuments)
			return findAllInCurrentDocument(findText, markAll);
		const int original = currentView();
		const int other = original == MAIN_VIEW ? SUB_VIEW : MAIN_VIEW;
		int count = 0;
		if (isViewVisible(other))
			count += findAllInView(findText, markAll, other);
		count += findAllInView(findText, markAll, original);
		return count;
	}

	int FindWindow::findAllInView(const QString& findText, bool markAll, int view)
	{
		int count = 0;
		const int original = currentDocIndex(view);
		const int docs = fileCount(view);
		for (int i = 0; i < docs; ++i)
		{
			activateDoc(view, i);
			count += findAllInCurrentDocument(findText, markAll);
		}
		activateDoc(view, original);
		return count;
	}

	int FindWindow::findAllInCurrentDocument(const QString& findText, bool markAll)
	{
		int count = 0;
		setSearchFlags();
		const Sci_Position startPosition = selected() ? m_searchScope->cpMin : 0;
		const Sci_Position endPosition = selected() ? m_searchScope->cpMax : documentLength();
		const Sci_Position first = findInTarget(findText, startPosition, endPosition);
		if (markAll)
		{
			removeFindMarks();
			removeAllBookmarks();
		}
		if (first == -1)
			return 0;
		Sci_Position posFound = first;
		do
		{
			++count;
			const Sci_Position matchEnd = targetRange().cpMax;
			if (markAll)
			{
				addBookmark(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(posFound)));
				sci(SCI_SETINDICATORCURRENT, kIndicatorMatch);
				sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(posFound), matchEnd - posFound);
			}
			if (matchEnd <= posFound)
				break; // an empty match would not move on
			posFound = findInTarget(findText, matchEnd, endPosition);
		} while (posFound != -1 && posFound != first);
		return count;
	}

	Sci_Position FindWindow::findNext(const QString& findText)
	{
		if (selected() && (!m_searchScope || m_searchScope->cpMin == m_searchScope->cpMax))
			return -1;
		if (g_find.searchIn == SearchIn::OpenDocuments && g_find.searchFromBegining)
		{
			if (!g_find.searchBackwards)
				activateDoc(isViewVisible(MAIN_VIEW) ? MAIN_VIEW : SUB_VIEW, 0);
			else if (isViewVisible(SUB_VIEW))
			{
				const int n = fileCount(SUB_VIEW);
				activateDoc(SUB_VIEW, n > 0 ? n - 1 : 0);
			}
			else
			{
				const int n = fileCount(MAIN_VIEW);
				activateDoc(MAIN_VIEW, n > 0 ? n - 1 : 0);
			}
		}
		const Range selection = selectionRange();
		const Sci_Position length = documentLength();
		const Sci_Position startPosition = g_find.searchBackwards ? (g_find.searchFromBegining ? (selected() ? m_searchScope->cpMax : length) : selection.cpMin)
																  : (g_find.searchFromBegining ? (selected() ? m_searchScope->cpMin : 0) : selection.cpMax);
		const Sci_Position endPosition = g_find.searchBackwards ? (selected() ? m_searchScope->cpMin : 0) : (selected() ? m_searchScope->cpMax : length);
		setSearchFlags();
		Sci_Position posFind = findInTarget(findText, startPosition, endPosition);
		if (posFind != -1)
		{
			m_lastMatch = targetRange();
			ensureRangeVisible(m_lastMatch->cpMin, m_lastMatch->cpMax);
			sci(SCI_SETSEL, static_cast<WPARAM>(m_lastMatch->cpMin), m_lastMatch->cpMax);
		}
		else if (g_find.searchIn == SearchIn::OpenDocuments)
		{
			const int view = currentView();
			const int index = currentDocIndex(view);
			if (!g_find.searchBackwards)
			{
				if (index < fileCount(view) - 1)
					posFind = findInOtherDocument(findText, view, index + 1);
				else if (view == MAIN_VIEW && isViewVisible(SUB_VIEW))
					posFind = findInOtherDocument(findText, SUB_VIEW, 0);
			}
			else
			{
				if (index > 0)
					posFind = findInOtherDocument(findText, view, index - 1);
				else if (view == SUB_VIEW && isViewVisible(MAIN_VIEW))
				{
					const int n = fileCount(MAIN_VIEW);
					posFind = findInOtherDocument(findText, MAIN_VIEW, n > 0 ? n - 1 : 0);
				}
			}
		}
		return posFind;
	}

	Sci_Position FindWindow::findInOtherDocument(const QString& findText, int view, int fileIndex)
	{
		activateDoc(view, fileIndex);
		// no loop when the first document has no match
		g_find.searchFromBegining = false;
		sci(SCI_SETSEL, 0, 0);
		return findNext(findText);
	}

	QPointer<FindWindow> g_findWindow;

	void findAndReplace()
	{
		if (!g_findWindow)
			g_findWindow = new FindWindow;
		g_findWindow->showForm();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Main.cs

	void openConfigFile() { host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(ini().path().c_str())); }

	void about() { nplx::showAbout(NPLX_PORT_INFO, "Indentation settings, multiline find and replace, GUID and Lorem Ipsum, MD5/SHA1 hashes and Base 64.\nBy Paul Heasley."); }

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD f, ShortcutKey* key = nullptr) {
				nplx::setItemName(g_funcs[i], name);
				g_funcs[i]._pFunc = f;
				g_funcs[i]._pShKey = key;
			};
			set(IndentationSettingsCmd, "Change indentation settings", indentationSettings, &g_keyIndent);
			set(FindAndReplaceCmd, "Multiline find and replace", findAndReplace, &g_keyFind);
			set(ClearFindAllCmd, "Clear find all", clearFindAllInAllDocuments);
			set(GenerateGuidCmd, "Generate GUID", generateGuid, &g_keyGuid);
			set(GenerateLoremIpsumCmd, "Generate Lorem Ipsum", generateLoremIpsum);
			set(ComputeMD5HashCmd, "Compute MD5 hash", computeMD5Hash);
			set(ComputeSHA1HashCmd, "Compute SHA1 hash", computeSHA1Hash);
			set(Base64EncodeCmd, "Base 64 encode", base64Encode);
			set(Base64DecodeCmd, "Base 64 decode", base64Decode);
			set(OpenConfigFileCmd, "Open config file", openConfigFile);
			set(AboutCmd, "About", about);
		}
	} g_init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.hwndFrom != host().data()._nppHandle)
			return;
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadSettings();
				g_find.reload();
				g_guids.reload();
				break;
			case NPPN_TBMODIFICATION:
			{
				loadSettings();
				if (!getBool("Global", "ShowTabBarIcons", true))
					break;
				static const std::string indent = pluginDir() + "/changeindent.png";
				static const std::string search = pluginDir() + "/search.png";
				toolbarIconsWithDarkMode a{nullptr, indent.c_str(), indent.c_str()};
				host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[IndentationSettingsCmd]._cmdID), reinterpret_cast<LPARAM>(&a));
				toolbarIconsWithDarkMode b{nullptr, search.c_str(), search.c_str()};
				host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[FindAndReplaceCmd]._cmdID), reinterpret_cast<LPARAM>(&b));
				break;
			}
			case NPPN_SHUTDOWN:
				// upstream PluginCleanUp
				ini().set("Global", "Version", kVersion);
				g_find.save();
				g_guids.save();
				ini().save();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// test hook: the settings written now (as at shutdown)
NPLX_PLUGIN_EXPORT void nplxToolBucketSave()
{
	g_find.save();
	g_guids.save();
	ini().save();
}

NPLX_PLUGIN_ENTRY_POINTS("ToolBucket", g_funcs, CmdCount, notify, message)
