/* QuickText - Quick editing tags for Notepad++
    Copyright (C) 2006  Joao Moreno (alph.pt@gmail.com)

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.
*/
// NPLX: QuickText (https://github.com/VinsWorldcom/nppQuickText) QuickText.cpp, ported to NotePadLX (Linux) on the
// plugin kit; the snips file reader (upstream/INIMap.*) is upstream's. The snip expansion, the hotspots and the
// autocompletion are upstream's; the Settings dialog is a Qt dialog with the same fields. QuickText.ini and
// QuickText.conf.ini are made from the defaults next to the plugin when missing. Assign a key to "Replace Snip"
// (Settings > Shortcut Mapper > Plugin commands), Tab for instance.

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <dlfcn.h>
#include <sstream>
#include <string>
#include <vector>

#include "INIMap.h"
#include "NplxPluginKit.h"

namespace
{
	constexpr int NEW_HOTSPOT = -1;
	constexpr int SZ_SNIP = 32;
	constexpr int nbFunc = 7;
	constexpr int REGIMGID = 20820;
	const char VER_STRING[] = "0.2.5.1";
	FuncItem funcItems[nbFunc];

	const char sectionName[] = "General";
	const char iniKeyAllowedChars[] = "AllowedChars";
	const char iniUseSciAutoC[] = "UseSciAutoC";
	const char iniInsertOnAutoC[] = "InsertOnAutoC";
	const char iniConvertTabs[] = "ConvertTabs";
	const char iniFixedFont[] = "FixedFont";
	const char iniUseNppColors[] = "UseNppColors";
	const char iniConfirmClose[] = "ConfirmClose";

	bool g_bInsertOnAutoC = false;
	bool g_bUseSciAutoC = false;
	bool g_bConvertTabs = false;
	bool g_bFixedFont = false;
	bool g_bNppColors = false;
	bool g_bConfirmClose = true;
	bool g_bCharAdded = false;
	std::string allowedChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ1234567890._-";
	std::vector<std::string> lang_menu;

	/* XPM */
	const char* xpmQt[] = {
		"16 16 2 1 ", "  c #010101", ". c None",
		"................", ".... ...........", ".... ...........", ".... .... ......",
		"... .....  .....", "... ..... . ....", "...       .. ...", "...  ........ ..",
		".. . ......... .", ".. . ......... .", ".. . ........ ..", ".. .      .. ...",
		". ....... . ....", ". .......  .....", ". ....... ......", "................"
	};

	struct
	{
		std::string text;
		std::vector<Sci_Position> hotSpotsPos;
		std::vector<Sci_Position> hotSpotsLen;
		bool editing = false;
		int cHotSpot = NEW_HOTSPOT; // Current HotSpot
	} cQuickText;                       // Current QuickText snip

	INIMap snips, snips_replica;
	std::string snipsFileName, confFilePath;

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		std::string p = info.dli_fname;
		return p.substr(0, p.find_last_of('/'));
	}

	nplx::Settings& conf()
	{
		static nplx::Settings s("QuickText.conf");
		return s;
	}

	void _refreshINIFiles()
	{
		snips.Clear();
		snips.ReadFile(snipsFileName.c_str());
		nplx::Settings& c = conf();
		c.load();
		const std::string chars = c.get(sectionName, iniKeyAllowedChars);
		if (!chars.empty())
			allowedChars = chars;
		g_bUseSciAutoC = c.getInt(sectionName, iniUseSciAutoC, 0) != 0;
		g_bInsertOnAutoC = c.getInt(sectionName, iniInsertOnAutoC, 0) != 0;
		g_bConvertTabs = c.getInt(sectionName, iniConvertTabs, 0) != 0;
		g_bFixedFont = c.getInt(sectionName, iniFixedFont, 0) != 0;
		g_bNppColors = c.getInt(sectionName, iniUseNppColors, 0) != 0;
		g_bConfirmClose = c.getInt(sectionName, iniConfirmClose, 1) != 0;

		lang_menu.clear();
		for (int i = 0; i < 255; ++i)
		{
			char langName[256] = {};
			nplx::host().npp(NPPM_GETLANGUAGENAME_UTF8, i, reinterpret_cast<LPARAM>(langName));
			lang_menu.push_back(langName);
			if (std::string(langName) == "External")
				break;
		}
		lang_menu.push_back("GLOBAL");
	}

	void saveConf()
	{
		nplx::Settings& c = conf();
		c.set(sectionName, iniKeyAllowedChars, allowedChars);
		c.set(sectionName, iniUseSciAutoC, g_bUseSciAutoC ? "1" : "0");
		c.set(sectionName, iniInsertOnAutoC, g_bInsertOnAutoC ? "1" : "0");
		c.set(sectionName, iniConvertTabs, g_bConvertTabs ? "1" : "0");
		c.set(sectionName, iniFixedFont, g_bFixedFont ? "1" : "0");
		c.set(sectionName, iniUseNppColors, g_bNppColors ? "1" : "0");
		c.set(sectionName, iniConfirmClose, g_bConfirmClose ? "1" : "0");
		c.save();
	}

	void refreshINIMap()
	{
		_refreshINIFiles();
		nplx::messageBox("QuickText", "QuickText.ini and QuickText.conf.ini files reloaded!");
	}

	void openConfigFile() { nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(confFilePath.c_str())); }
	void openSnipsFile() { nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(snipsFileName.c_str())); }

	void replaceTabs(std::string& str)
	{
		const int tabWidth = static_cast<int>(sci(SCI_GETTABWIDTH));
		const std::string tabSpaces(static_cast<size_t>(std::max(tabWidth, 0)), ' ');
		size_t i = 0;
		while ((i = str.find('\t', i)) != std::string::npos)
		{
			str.replace(i, 1, tabSpaces);
			i += tabSpaces.size();
		}
	}

	// "\n" in a snip: a line break (with the line's indentation); "\\n": a literal \n
	void stripBreaks(std::string& str, bool doc = false, const std::string& indent = "")
	{
		std::string newline = "\r\n";
		if (doc)
		{
			switch (static_cast<int>(sci(SCI_GETEOLMODE)))
			{
				case SC_EOL_CR: newline = "\r"; break;
				case SC_EOL_LF: newline = "\n"; break;
				default: newline = "\r\n"; break;
			}
		}
		size_t i = 0;
		while (i < str.length())
		{
			i = str.find("\\n", i);
			if (i == std::string::npos)
				break;
			if (i == 0 || str.at(i - 1) != '\\')
			{
				str.erase(i, 2);
				str.insert(i, newline);
				str.insert(i + newline.size(), indent);
			}
			else
				str.erase(i, 1);
		}
	}

	void decodeStr(const std::string& str, Sci_Position start, const std::string& indent)
	{
		cQuickText.text = str;
		const bool bTabs = sci(SCI_GETUSETABS) != 0;
		if (!bTabs && g_bConvertTabs)
			replaceTabs(cQuickText.text);
		stripBreaks(cQuickText.text, true, indent);
		std::string& t = cQuickText.text;
		for (size_t i = 0; i < t.size();)
		{
			if (t[i] == '$')
			{
				if (i != 0 && t[i - 1] == '\\') // \$: a literal $
				{
					t.erase(i - 1, 1);
					continue;
				}
				t.erase(i, 1);
				cQuickText.hotSpotsPos.push_back(start + static_cast<Sci_Position>(i));
				cQuickText.hotSpotsLen.push_back(0);
				continue;
			}
			i++;
		}
	}

	void clear()
	{
		cQuickText.text.clear();
		cQuickText.cHotSpot = NEW_HOTSPOT;
		cQuickText.editing = false;
		cQuickText.hotSpotsPos.clear();
		cQuickText.hotSpotsLen.clear();
	}

	void jump()
	{
		if (!cQuickText.hotSpotsPos.empty())
		{
			cQuickText.cHotSpot = (cQuickText.cHotSpot + 1) % static_cast<int>(cQuickText.hotSpotsPos.size());
			sci(SCI_SETANCHOR, static_cast<WPARAM>(cQuickText.hotSpotsPos[cQuickText.cHotSpot]));
			sci(SCI_SETCURRENTPOS, static_cast<WPARAM>(cQuickText.hotSpotsPos[cQuickText.cHotSpot] + cQuickText.hotSpotsLen[cQuickText.cHotSpot]));
		}
		else
			cQuickText.editing = false;
	}

	ShortcutKey replaceSnipKey()
	{
		ShortcutKey sk{};
		nplx::host().npp(NPPM_GETSHORTCUTBYCMDID, static_cast<WPARAM>(funcItems[0]._cmdID), reinterpret_cast<LPARAM>(&sk));
		return sk;
	}

	// if snip doesn't exist, a tab should be outputted
	bool restoreKeyStroke(Sci_Position cursorPos)
	{
		sci(SCI_SETEMPTYSELECTION, static_cast<WPARAM>(cursorPos));
		const ShortcutKey sk = replaceSnipKey();
		if (sk._key == VK_TAB && !sk._isCtrl && !sk._isAlt && !sk._isShift)
			sci(SCI_TAB);
		return true;
	}

	void QuickText()
	{
		if (sci(SCI_GETSELECTIONS) > 1)
			return;
		sci(SCI_SETWORDCHARS, 0, reinterpret_cast<LPARAM>(allowedChars.c_str()));
		const Sci_Position curPos = sci(SCI_GETCURRENTPOS);
		const Sci_Position startPos = sci(SCI_WORDSTARTPOSITION, static_cast<WPARAM>(curPos), true);
		const Sci_Position endPos = sci(SCI_WORDENDPOSITION, static_cast<WPARAM>(curPos), true);
		if (endPos - startPos > SZ_SNIP)
		{
			sci(SCI_SETCHARSDEFAULT);
			return;
		}
		const std::string snip = nplx::host().textRange(startPos, endPos);

		if (snip.empty() && !cQuickText.editing)
		{
			const ShortcutKey sk = replaceSnipKey();
			if (sk._key == VK_TAB || (sk._key == VK_RETURN && !sk._isCtrl && !sk._isAlt && !sk._isShift))
			{
				restoreKeyStroke(curPos);
				sci(SCI_SETCHARSDEFAULT);
				return;
			}
		}

		int langtype = L_TEXT;
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&langtype));
		const std::string sLangType = std::to_string(langtype);
		const std::string sLangTypeGlobal = "255";

		const bool snipInCurrentLang = snips.Exists(sLangType, snip);
		const bool snipInGlobalLang = snips.Exists(sLangTypeGlobal, snip);
		SnipList snipList = snips.querySnips(sLangType, snip);
		SnipList g_snipList = snips.querySnips(sLangTypeGlobal, snip);
		snipList.insert(snipList.end(), g_snipList.begin(), g_snipList.end());
		std::sort(snipList.begin(), snipList.end());

		if ((!snipList.empty() && endPos - startPos > 0) || (!g_bCharAdded && !cQuickText.editing))
		{
			std::stringstream snipList_ss;
			for (auto index = snipList.begin(); index != snipList.end(); ++index)
			{
				snipList_ss << *index << '?' << REGIMGID;
				if (index + 1 != snipList.end())
					snipList_ss << ' ';
			}
			const std::string newList = snipList_ss.str();
			sci(SCI_AUTOCSETSEPARATOR, ' ');
			sci(SCI_AUTOCSETTYPESEPARATOR, '?');
			sci(SCI_AUTOCSETIGNORECASE, true);
			sci(SCI_REGISTERIMAGE, REGIMGID, reinterpret_cast<LPARAM>(xpmQt));
			sci(SCI_AUTOCSHOW, snip.size(), reinterpret_cast<LPARAM>(newList.c_str()));
		}

		if (g_bCharAdded)
		{
			restoreKeyStroke(curPos);
			sci(SCI_SETCHARSDEFAULT);
			g_bCharAdded = false;
			return;
		}

		if (snipInCurrentLang || snipInGlobalLang)
		{
			clear();
			std::string indent;
			const Sci_Position lineNumber = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(curPos));
			const int nIndent = static_cast<int>(sci(SCI_GETLINEINDENTATION, static_cast<WPARAM>(lineNumber)));
			const bool bTabs = sci(SCI_GETUSETABS) != 0;
			const int tabWidth = static_cast<int>(sci(SCI_GETTABWIDTH));
			if (bTabs && tabWidth > 0)
				indent = std::string(static_cast<size_t>(nIndent / tabWidth), '\t') + std::string(static_cast<size_t>(nIndent % tabWidth), ' ');
			else
				indent = std::string(static_cast<size_t>(nIndent), ' ');
			sci(SCI_SETSELECTIONSTART, static_cast<WPARAM>(startPos));
			sci(SCI_SETSELECTIONEND, static_cast<WPARAM>(endPos));
			decodeStr(snipInCurrentLang ? snips[sLangType][snip] : snips[sLangTypeGlobal][snip], startPos, indent);
			sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(cQuickText.text.c_str()));
			sci(SCI_AUTOCCANCEL);
			cQuickText.editing = true;
			cQuickText.cHotSpot = NEW_HOTSPOT;
			jump();
		}
		else if (cQuickText.editing)
			jump();
		else
			restoreKeyStroke(curPos);
		sci(SCI_SETCHARSDEFAULT);
	}

	// ---- the Settings dialog (upstream DlgConfigProc)
	class ConfigDialog : public QDialog
	{
	public:
		explicit ConfigDialog(QWidget* parent) : QDialog(parent)
		{
			setObjectName(QStringLiteral("QuickTextSettings"));
			setWindowTitle(QStringLiteral("QuickText Settings"));
			resize(760, 460);
			auto* layout = new QHBoxLayout(this);
			auto* left = new QVBoxLayout;
			_langCB = new QComboBox(this);
			for (const std::string& l : lang_menu)
				_langCB->addItem(QString::fromStdString(l));
			left->addWidget(new QLabel(QStringLiteral("Language:"), this));
			left->addWidget(_langCB);
			left->addWidget(new QLabel(QStringLiteral("Snips:"), this));
			_snip = new QListWidget(this);
			left->addWidget(_snip, 1);
			auto* checks = new QGridLayout;
			const char* names[] = { "Use Scintilla Autocomplete", "Auto Insert Autocomplete", "Convert Tabs (NotePadLX setting)",
				"Use Fixed Font", "Use NotePadLX Colors", "Confirm before close" };
			bool* flags[] = { &g_bUseSciAutoC, &g_bInsertOnAutoC, &g_bConvertTabs, &g_bFixedFont, &g_bNppColors, &g_bConfirmClose };
			for (int i = 0; i < 6; ++i)
			{
				auto* c = new QCheckBox(QString::fromLatin1(names[i]), this);
				c->setChecked(*flags[i]);
				checks->addWidget(c, i / 2, i % 2);
				bool* flag = flags[i];
				connect(c, &QCheckBox::toggled, this, [this, flag](bool on) { *flag = on; applyLook(); });
			}
			left->addLayout(checks);
			layout->addLayout(left, 1);

			auto* right = new QVBoxLayout;
			auto* nameRow = new QHBoxLayout;
			nameRow->addWidget(new QLabel(QStringLiteral("Snip name:"), this));
			_snipname = new QLineEdit(this);
			_snipname->setMaxLength(SZ_SNIP);
			nameRow->addWidget(_snipname, 1);
			_add = new QPushButton(QStringLiteral("Add/Modify"), this);
			_del = new QPushButton(QStringLiteral("&Delete"), this);
			nameRow->addWidget(_add);
			nameRow->addWidget(_del);
			right->addLayout(nameRow);
			right->addWidget(new QLabel(QStringLiteral("Substitution Text ($ hotspots, \\$ for a literal $, \\n for a literal \\n):"), this));
			_text = new QPlainTextEdit(this);
			right->addWidget(_text, 1);
			auto* bottom = new QHBoxLayout;
			auto* ver = new QLabel(QStringLiteral("Version <a href=\"https://github.com/VinsWorldcom/nppQuickText\">%1</a>").arg(QLatin1String(VER_STRING)), this);
			ver->setOpenExternalLinks(true);
			bottom->addWidget(ver);
			auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
			bottom->addWidget(buttons);
			right->addLayout(bottom);
			layout->addLayout(right, 2);

			connect(_langCB, &QComboBox::currentIndexChanged, this, [this] { langChanged(); });
			connect(_snip, &QListWidget::currentRowChanged, this, [this] { snipChanged(); });
			connect(_text, &QPlainTextEdit::textChanged, this, [this] {
				if (_loading)
					return;
				_add->setText(QStringLiteral("&Modify"));
				_changed = true;
			});
			connect(_snipname, &QLineEdit::textEdited, this, [this] {
				_add->setText(QStringLiteral("&Add"));
				_changed = true;
			});
			connect(_add, &QPushButton::clicked, this, [this] { addSnip(); });
			connect(_del, &QPushButton::clicked, this, [this] { deleteSnip(); });
			connect(buttons, &QDialogButtonBox::accepted, this, [this] { ok(); });
			connect(buttons, &QDialogButtonBox::rejected, this, [this] { cancel(); });

			int langIndex = 0;
			nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&langIndex));
			_langCB->setCurrentIndex(std::clamp(langIndex, 0, _langCB->count() - 1));
			langChanged();
			applyLook();
		}

	protected:
		void reject() override { cancel(); }

	private:
		std::string currentLang() const
		{
			size_t lang = static_cast<size_t>(std::max(0, _langCB->currentIndex()));
			if (lang == lang_menu.size() - 1)
				lang = 255;
			return std::to_string(lang);
		}

		void fillSnips(const std::string& lang)
		{
			const QSignalBlocker b(_snip);
			_snip->clear();
			for (const auto& [name, text] : snips_replica[lang])
				_snip->addItem(QString::fromStdString(name));
		}

		void setText(const QString& t)
		{
			_loading = true;
			_text->setPlainText(t);
			_loading = false;
		}

		void langChanged()
		{
			_snipname->clear();
			setText(QString());
			_changed = false;
			_add->setText(QStringLiteral("Add/Modify"));
			fillSnips(currentLang());
		}

		void snipChanged()
		{
			QListWidgetItem* item = _snip->currentItem();
			if (!item)
				return;
			std::string quicktext = snips_replica[currentLang()][item->text().toStdString()];
			stripBreaks(quicktext, true, ""); // NPLX: line breaks as \n in the text box
			_snipname->setText(item->text());
			setText(QString::fromStdString(quicktext).replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace('\r', '\n'));
			_changed = false;
			_add->setText(QStringLiteral("&Modify"));
		}

		bool addSnip()
		{
			QString subText = _text->toPlainText();
			if (subText.isEmpty())
			{
				QMessageBox::warning(this, QStringLiteral("Warning"), QStringLiteral("Invalid Substitution Text! Please check all input fields."));
				return false;
			}
			const std::string newSnip = _snipname->text().toStdString();
			if (newSnip.empty())
			{
				QMessageBox::warning(this, QStringLiteral("Warning"), QStringLiteral("Invalid Snip Name! Please check all input fields."));
				return false;
			}
			const std::string lang = currentLang();
			const std::string oldSnip = _snip->currentItem() ? _snip->currentItem()->text().toStdString() : std::string();
			// upstream revStripBreaks: a line break is stored as \n (a literal \n typed in the box was \\n already)
			const std::string stored = subText.replace(QStringLiteral("\n"), QStringLiteral("\\n")).toStdString();
			if (!oldSnip.empty() && oldSnip != newSnip)
				snips_replica.DeleteKey(lang, oldSnip);
			snips_replica[lang][newSnip] = stored;
			fillSnips(lang);
			const QList<QListWidgetItem*> found = _snip->findItems(QString::fromStdString(newSnip), Qt::MatchExactly);
			if (!found.isEmpty())
			{
				const QSignalBlocker b(_snip);
				_snip->setCurrentItem(found.first());
			}
			_add->setText(QStringLiteral("Add/Modify"));
			_changed = false;
			return true;
		}

		void deleteSnip()
		{
			QListWidgetItem* item = _snip->currentItem();
			if (!item)
			{
				QMessageBox::warning(this, QStringLiteral("Warning"), QStringLiteral("No snip name is selected."));
				return;
			}
			if (QMessageBox::question(this, QStringLiteral("Warning"), QStringLiteral("Are you sure you want to delete the snip %1?").arg(item->text()))
				!= QMessageBox::Yes)
				return;
			const std::string lang = currentLang();
			snips_replica.DeleteKey(lang, item->text().toStdString());
			fillSnips(lang);
			_snipname->clear();
			setText(QString());
			_changed = false;
			_add->setText(QStringLiteral("Add/Modify"));
		}

		void ok()
		{
			bool exiting = true;
			if (g_bConfirmClose && _changed
				&& QMessageBox::warning(this, QStringLiteral("Warning"), QStringLiteral("Do you want to save changes?"),
					QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes)
				exiting = addSnip();
			if (!exiting)
				return;
			snips = snips_replica; // Save changes
			snips.WriteFile(snipsFileName.c_str(), lang_menu);
			saveConf();
			accept();
		}

		void cancel()
		{
			if (_changed && g_bConfirmClose
				&& QMessageBox::warning(this, QStringLiteral("Warning"), QStringLiteral("Are you sure you want to discard changes?"),
					QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes)
				return;
			saveConf();
			QDialog::reject();
		}

		void applyLook()
		{
			QFont f = g_bFixedFont ? QFontDatabase::systemFont(QFontDatabase::FixedFont) : QApplication::font();
			_text->setFont(f);
			_text->setTabStopDistance(QFontMetricsF(f).horizontalAdvance(' ') * std::max<LRESULT>(1, sci(SCI_GETTABWIDTH)));
			QPalette pal = QApplication::palette(_text);
			if (g_bNppColors)
			{
				auto color = [](LRESULT bgr) { return QColor(static_cast<int>(bgr & 0xFF), static_cast<int>((bgr >> 8) & 0xFF), static_cast<int>((bgr >> 16) & 0xFF)); };
				pal.setColor(QPalette::Base, color(sci(SCI_STYLEGETBACK, STYLE_DEFAULT)));
				pal.setColor(QPalette::Text, color(sci(SCI_STYLEGETFORE, STYLE_DEFAULT)));
			}
			_text->setPalette(pal);
			_snip->setPalette(pal);
		}

		QComboBox* _langCB;
		QListWidget* _snip;
		QLineEdit* _snipname;
		QPlainTextEdit* _text;
		QPushButton* _add;
		QPushButton* _del;
		bool _changed = false;
		bool _loading = false;
	};

	void doSettings()
	{
		snips_replica = snips; // Backup current configuration
		ConfigDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.exec();
	}

	void commandMenuInit()
	{
		const std::string dir = nplx::host().pluginsConfigDir();
		confFilePath = conf().path();
		snipsFileName = dir + "/QuickText.ini";
		auto copyDefault = [](const std::string& from, const std::string& to) {
			if (!QFile::exists(QString::fromStdString(to)))
				QFile::copy(QString::fromStdString(pluginDir() + "/" + from), QString::fromStdString(to));
		};
		copyDefault("QuickText.default.ini", snipsFileName);
		copyDefault("QuickText.conf.default.ini", confFilePath);
		cQuickText.editing = false;
		_refreshINIFiles();
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItems[0], "&Replace Snip");
			funcItems[0]._pFunc = QuickText;
			nplx::setItemName(funcItems[2], "&Open Snips File");
			funcItems[2]._pFunc = openSnipsFile;
			nplx::setItemName(funcItems[3], "Open &Config File");
			funcItems[3]._pFunc = openConfigFile;
			nplx::setItemName(funcItems[4], "Re&fresh Configuration");
			funcItems[4]._pFunc = refreshINIMap;
			nplx::setItemName(funcItems[6], "&Settings");
			funcItems[6]._pFunc = doSettings;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				commandMenuInit();
				break;
			case SCN_MODIFIED:
				if (cQuickText.editing && !cQuickText.hotSpotsPos.empty() && cQuickText.cHotSpot >= 0
					&& n->nmhdr.hwndFrom == nplx::host().currentView())
				{
					if (n->modificationType & SC_MOD_INSERTTEXT)
					{
						for (Sci_Position& p : cQuickText.hotSpotsPos)
							if (p > n->position)
								p += n->length;
						if (sci(SCI_GETCURRENTPOS) == cQuickText.hotSpotsPos.back())
							clear();
						else
							cQuickText.hotSpotsLen[cQuickText.cHotSpot] += n->length;
					}
					if ((n->modificationType & SC_MOD_DELETETEXT) && cQuickText.editing)
					{
						if (cQuickText.hotSpotsLen[cQuickText.cHotSpot] == 0)
						{
							clear();
							return;
						}
						for (Sci_Position& p : cQuickText.hotSpotsPos)
							if (p > n->position)
								p -= n->length;
						cQuickText.hotSpotsLen[cQuickText.cHotSpot] -= n->length;
					}
				}
				break;
			case SCN_UPDATEUI:
			{
				const Sci_Position currpos = sci(SCI_GETCURRENTPOS);
				bool r = true;
				for (size_t i = 0; i < cQuickText.hotSpotsPos.size(); i++)
					if (currpos >= cQuickText.hotSpotsPos[i] && currpos <= cQuickText.hotSpotsPos[i] + cQuickText.hotSpotsLen[i])
						r = false;
				if (r)
					clear();
				break;
			}
			case SCN_CHARADDED:
				if (!cQuickText.editing && g_bUseSciAutoC)
				{
					g_bCharAdded = true;
					QuickText();
				}
				break;
			case SCN_AUTOCCOMPLETED:
				if (g_bInsertOnAutoC)
					QuickText();
				break;
			case NPPN_SHUTDOWN:
				saveConf();
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("QuickText", funcItems, nbFunc, notify, message)
