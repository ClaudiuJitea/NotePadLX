// GotoLineCol for NotePadLX
// Copyright (C) Shridhar Kumar (shriprem). GNU General Public License v3 or later, see LICENSE.
// https://github.com/shriprem/Goto-Line-Col-NPP-Plugin
//
// NPLX: GotoLineCol 2.4.5.1 rewritten on the plugin kit and Qt. The behaviour follows upstream's sources:
//  - the panel (GoToLineColPanel.cpp): line and column fields with spin arrows (down = next, as upstream), the
//    byte / character column choice, the ranges, Go, and the Cursor Position Data (line, columns, byte, UTF-8
//    bytes, Unicode code point, block and name, from upstream's UnicodeBlocks.csv and UnicodeData.ini).
//  - navigation: centred caret or edge buffer, the call tip at the destination, the caret flashed as a block,
//    the character highlighted.
//  - the preferences (PreferencesIO.cpp, PreferencesDialog.cpp), in <config>/GotoLineCol.ini, same keys.
//  - the command line (CommandLineOptions.cpp): -n<line> -c<column> for the files named, and
//    -pluginMessage="GLC<options>" (b, c, d, e, f, h, p, q).

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	using nplx::host;

	// ---- preferences (upstream PreferencesIO)
	struct ALL_PREFERENCES
	{
		int fillOnFocus = 1;
		int fillOnTabChange = 1;
		int showCalltip = 1;
		int braceHilite = 1;
		int useByteCol = 1;
		int centerCaret = 1;
		int edgeBuffer = 10;
		int caretFlashSeconds = 3;
		int showTooltip = 1;
		int tooltipSeconds = 20;
		int cmdProcHidden = 1;
		int cmdProcPersist = 0;
	};
	ALL_PREFERENCES allPrefs;
	const char* kSection = "Preferences";

	int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

	ALL_PREFERENCES loadPreferences()
	{
		nplx::Settings s("GotoLineCol.ini");
		s.load();
		ALL_PREFERENCES p;
		p.fillOnFocus = s.getInt(kSection, "FillOnFocus", 1);
		p.fillOnTabChange = s.getInt(kSection, "FillOnTabChange", 1);
		p.showCalltip = s.getInt(kSection, "ShowCallTip", 1);
		p.braceHilite = s.getInt(kSection, "BraceHighlight", 1);
		p.useByteCol = s.getInt(kSection, "UseByteCol", 1);
		p.centerCaret = s.getInt(kSection, "CenterCaret", 1);
		p.edgeBuffer = clampInt(s.getInt(kSection, "EdgeBuffer", 10), 1, 20);
		p.caretFlashSeconds = clampInt(s.getInt(kSection, "FlashSeconds", 3), 1, 10);
		p.showTooltip = s.getInt(kSection, "ShowTooltip", 1);
		p.tooltipSeconds = clampInt(s.getInt(kSection, "TooltipSeconds", 20), 1, 30);
		p.cmdProcHidden = s.getInt(kSection, "CmdProcHidden", 1);
		p.cmdProcPersist = s.getInt(kSection, "CmdProcPersist", 0);
		return p;
	}

	void savePreferences(const ALL_PREFERENCES& p)
	{
		nplx::Settings s("GotoLineCol.ini");
		s.load();
		s.setInt(kSection, "FillOnFocus", p.fillOnFocus);
		s.setInt(kSection, "FillOnTabChange", p.fillOnTabChange);
		s.setInt(kSection, "ShowCallTip", p.showCalltip);
		s.setInt(kSection, "BraceHighlight", p.braceHilite);
		s.setInt(kSection, "UseByteCol", p.useByteCol);
		s.setInt(kSection, "CenterCaret", p.centerCaret);
		s.setInt(kSection, "EdgeBuffer", p.edgeBuffer);
		s.setInt(kSection, "FlashSeconds", p.caretFlashSeconds);
		s.setInt(kSection, "ShowTooltip", p.showTooltip);
		s.setInt(kSection, "TooltipSeconds", p.tooltipSeconds);
		s.setInt(kSection, "CmdProcHidden", p.cmdProcHidden);
		s.setInt(kSection, "CmdProcPersist", p.cmdProcPersist);
		s.save();
	}

	void saveByteCol(int useByteCol)
	{
		nplx::Settings s("GotoLineCol.ini");
		s.load();
		s.setInt(kSection, "UseByteCol", useByteCol);
		s.save();
	}

	// ---- Unicode blocks and names (upstream NameBlocks)
	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		return std::filesystem::path(info.dli_fname).parent_path().string();
	}

	const char* NA = "N/A";

	struct NameBlocks
	{
		struct Block
		{
			int begin, end;
			std::string name;
		};
		std::vector<Block> blocks;
		std::unordered_map<int, std::string> names;
		bool namesLoaded = false;

		void init()
		{
			blocks.clear();
			std::ifstream in(pluginDir() + "/data/UnicodeBlocks.csv");
			std::string line;
			while (std::getline(in, line))
			{
				const size_t a = line.find(','), b = a == std::string::npos ? a : line.find(',', a + 1);
				if (b == std::string::npos)
					continue;
				Block blk;
				blk.begin = static_cast<int>(std::strtol(line.substr(0, a).c_str(), nullptr, 16));
				blk.end = static_cast<int>(std::strtol(line.substr(a + 1, b - a - 1).c_str(), nullptr, 16));
				std::string name = line.substr(b + 1);
				name.erase(0, name.find_first_not_of(' '));
				while (!name.empty() && (name.back() == ' ' || name.back() == '\r'))
					name.pop_back();
				blk.name = name;
				blocks.push_back(blk);
			}
		}

		// the names file is read on the first lookup (1.3 MB)
		void loadNames()
		{
			namesLoaded = true;
			std::ifstream in(pluginDir() + "/data/UnicodeData.ini");
			std::string line;
			while (std::getline(in, line))
			{
				if (line.empty() || line[0] == '[')
					continue;
				const size_t eq = line.find('=');
				if (eq == std::string::npos || eq == 0)
					continue;
				char* end = nullptr;
				const long cp = std::strtol(line.c_str(), &end, 16);
				if (end != line.c_str() + eq)
					continue;
				names.emplace(static_cast<int>(cp), line.substr(eq + 1));
			}
		}

		std::string findBlock(int codepoint) const
		{
			for (const Block& b : blocks)
				if (codepoint >= b.begin && codepoint <= b.end)
					return b.name;
			return {};
		}

		void blockAndName(int codepoint, std::string& block, std::string& name)
		{
			block = findBlock(codepoint);
			if (block.empty())
			{
				block = NA;
				name = NA;
				return;
			}
			if (!namesLoaded)
				loadNames();
			const auto it = names.find(codepoint);
			std::string codeName = it == names.end() ? NA : it->second;
			if (codeName.length() < 24)
				codeName = std::string((24 - codeName.length()) / 2, ' ') + codeName;
			name = codeName;
		}
	} nb;

	// ---- the command line (upstream CommandLineOptions)
	struct CommandLineOptions
	{
		struct FilePath
		{
			std::string path;
			bool has_root;
		};
		int cmdLineNum = -1, cmdColNum = -1;
		std::vector<FilePath> filePaths;

		static int toInt(const std::string& s)
		{
			try
			{
				return std::stoi(s);
			}
			catch (...)
			{
				return -1;
			}
		}

		void scanGLC(std::string glcOptions)
		{
			while (!glcOptions.empty())
			{
				std::string option;
				const size_t end = glcOptions.find(';', 1);
				if (end == std::string::npos)
				{
					option = glcOptions;
					glcOptions.clear();
				}
				else
				{
					option = glcOptions.substr(0, end);
					glcOptions = glcOptions.substr(end + 1);
				}
				if (option.empty())
					continue;
				const char key = option[0];
				const int val = toInt(option.substr(1));
				switch (key)
				{
					case 'b': allPrefs.useByteCol = val > 0; break;
					case 'c': allPrefs.centerCaret = val > 0; break;
					case 'd': allPrefs.showCalltip = val > 0; break;
					case 'e': allPrefs.edgeBuffer = clampInt(val, 1, 20); break;
					case 'f': allPrefs.caretFlashSeconds = clampInt(val, 1, 10); break;
					case 'h': allPrefs.braceHilite = val > 0; break;
					case 'p': allPrefs.cmdProcPersist = val > 0; break;
					case 'q': allPrefs.cmdProcHidden = val > 0; break;
					default: break;
				}
			}
		}

		// "-pluginMessage=..." as one argument: its GLC option
		void scanPluginMessage(std::string message)
		{
			if (!message.empty() && message.front() == '"')
				message = message.substr(1, message.size() >= 2 ? message.size() - 2 : 0);
			std::istringstream words(message);
			std::string word;
			while (words >> word)
				if (word.rfind("GLC", 0) == 0)
				{
					scanGLC(word.substr(3));
					break;
				}
		}

		void scan()
		{
			const int len = static_cast<int>(host().npp(NPPM_GETCURRENTCMDLINE_UTF8, 0, 0));
			std::string cmdLine(static_cast<size_t>(len > 0 ? len : 0) + 1, '\0');
			host().npp(NPPM_GETCURRENTCMDLINE_UTF8, cmdLine.size(), reinterpret_cast<LPARAM>(cmdLine.data()));
			cmdLine.resize(std::strlen(cmdLine.c_str()));
			cmdLineNum = cmdColNum = -1;
			filePaths.clear();
			bool lineFound = false, colFound = false;
			// arguments: quoted ones keep their spaces
			std::vector<std::string> args;
			std::string cur;
			bool quoted = false, any = false;
			for (char ch : cmdLine)
			{
				if (ch == '"')
				{
					quoted = !quoted;
					any = true;
					continue;
				}
				if (ch == ' ' && !quoted)
				{
					if (any)
						args.push_back(cur);
					cur.clear();
					any = false;
					continue;
				}
				cur += ch;
				any = true;
			}
			if (any)
				args.push_back(cur);
			for (const std::string& opt : args)
			{
				if (opt.rfind("-n", 0) == 0)
				{
					if (!lineFound)
					{
						cmdLineNum = toInt(opt.substr(2));
						lineFound = true;
					}
				}
				else if (opt.rfind("-c", 0) == 0)
				{
					if (!colFound)
					{
						cmdColNum = toInt(opt.substr(2));
						colFound = true;
					}
				}
				else if (opt.rfind("-pluginMessage=", 0) == 0)
				{
					const std::string msg = opt.substr(15);
					if (msg.rfind("GLC", 0) == 0)
						scanGLC(msg.substr(3));
					else
						scanPluginMessage(msg);
				}
				else if (!opt.empty() && opt[0] == '-')
					continue;
				else
				{
					const std::filesystem::path p(opt);
					filePaths.push_back({ p.has_root_path() ? p.lexically_normal().string() : p.filename().string(), p.has_root_path() });
				}
			}
		}

		bool gotoCol(int& lineNum, int& colNum, bool persist)
		{
			if (cmdLineNum < 0 || cmdColNum < 0 || filePaths.empty())
				return false;
			const std::string fullPath = std::filesystem::path(host().currentPath()).lexically_normal().string();
			const std::string fileName = std::filesystem::path(fullPath).filename().string();
			int match = -1;
			for (size_t i = 0; i < filePaths.size(); ++i)
				if (filePaths[i].path == (filePaths[i].has_root ? fullPath : fileName))
				{
					match = static_cast<int>(i);
					break;
				}
			if (match < 0)
				return false;
			const auto curLine = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)));
			if (curLine + 1 != cmdLineNum)
				return false;
			if (!persist)
				filePaths.erase(filePaths.begin() + match);
			lineNum = cmdLineNum;
			colNum = cmdColNum;
			return true;
		}
	} cmdOpt;
	bool newCmdLine = false;

	// ---- the panel
	// a spin box whose down arrow moves to the next line or column, as upstream ("aligns with the document layout")
	class ReverseSpin : public QSpinBox
	{
	public:
		std::function<void(bool next)> onStep;
		void stepBy(int steps) override
		{
			if (onStep)
				onStep(steps < 0);
		}

	protected:
		StepEnabled stepEnabled() const override { return StepUpEnabled | StepDownEnabled; }
	};

	class Panel;
	QPointer<Panel> g_panel;
	bool panelShown = false;
	FuncItem funcItems[4];
	enum { MI_GOTO_PANEL, MI_PREFS_DIALOG, MI_SEPARATOR, MI_ABOUT_DIALOG };
	std::string cursorPosData;
	Sci_Position calltipPos = -1;
	bool flashing = false;

	void navigateToColPos(intptr_t line, intptr_t column);
	void showPreferencesDialog();
	void about();

	intptr_t getLineCount() { return host().sci(SCI_GETLINECOUNT); }

	intptr_t getLineMaxPos(intptr_t line)
	{
		const intptr_t endPos = host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line - 1));
		const intptr_t col = allPrefs.useByteCol ? endPos - host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line - 1)) : host().sci(SCI_GETCOLUMN, static_cast<WPARAM>(endPos));
		return col + 1;
	}

	intptr_t getDocumentColumn(intptr_t pos, intptr_t line)
	{
		const intptr_t col = allPrefs.useByteCol ? pos - host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line - 1)) : host().sci(SCI_GETCOLUMN, static_cast<WPARAM>(pos));
		return col + 1;
	}

	intptr_t setDocumentColumn(intptr_t line, intptr_t lineStartPos, intptr_t lineMaxPos, intptr_t column)
	{
		column = column < 1 ? 1 : (column > lineMaxPos ? lineMaxPos : column);
		const intptr_t gotoPos = allPrefs.useByteCol ? lineStartPos + column - 1 : host().sci(SCI_FINDCOLUMN, static_cast<WPARAM>(line - 1), column - 1);
		host().sci(SCI_GOTOPOS, static_cast<WPARAM>(gotoPos));
		return gotoPos;
	}

	// upstream initCursorPosData
	void initCursorPosData(intptr_t line, intptr_t column, intptr_t atPos)
	{
		char buf[512];
		const intptr_t colPos = host().sci(SCI_GETCOLUMN, static_cast<WPARAM>(atPos)) + 1;
		const auto atChar = static_cast<unsigned char>(host().sci(SCI_GETCHARAT, static_cast<WPARAM>(atPos)));
		std::snprintf(buf, sizeof(buf), "       Line: %lld\nChar Column: %lld\nByte Column: %lld\n\n  ANSI Byte: 0x%X [%u]", static_cast<long long>(line), static_cast<long long>(colPos),
			static_cast<long long>(column), atChar, atChar);
		std::string data = buf;
		std::string block, name;
		const bool utf8 = host().npp(NPPM_GETBUFFERENCODING, static_cast<WPARAM>(host().npp(NPPM_GETCURRENTBUFFERID)), 0) != 0;
		if ((atChar & 0x80) == 0 || !utf8)
		{
			nb.blockAndName(atChar, block, name);
			cursorPosData = data + "\n Char Block: " + block + "\n" + name;
			return;
		}
		intptr_t utf8StartPos = atPos;
		unsigned char utf8StartChar = atChar;
		while ((utf8StartChar & 0xC0) == 0x80 && atPos - utf8StartPos < 3)
		{
			--utf8StartPos;
			utf8StartChar = static_cast<unsigned char>(host().sci(SCI_GETCHARAT, static_cast<WPARAM>(utf8StartPos)));
		}
		if ((utf8StartChar & 0x40) == 0)
		{
			cursorPosData = data + "\nInvalid UTF-8 Byte Sequence!";
			return;
		}
		intptr_t utf8BytePos = utf8StartPos;
		int head = 0, tail = 0;
		auto byteText = [&](unsigned char c, bool mark) {
			char b[16];
			std::snprintf(b, sizeof(b), "%s0x%X%s", mark ? "<" : "", c, mark ? ">" : "");
			return std::string(b);
		};
		std::string utf8Text = "UTF-8 Bytes: " + byteText(utf8StartChar, utf8StartPos == atPos);
		auto nextByte = [&]() {
			++utf8BytePos;
			const auto c = static_cast<unsigned char>(host().sci(SCI_GETCHARAT, static_cast<WPARAM>(utf8BytePos)));
			utf8Text += " " + byteText(c, utf8BytePos == atPos);
			return c;
		};
		if ((utf8StartChar & 0xC0) == 0xC0)
		{
			const unsigned char c = nextByte();
			head = (utf8StartChar & 31) << 6;
			tail = c & 63;
		}
		if ((utf8StartChar & 0xE0) == 0xE0)
		{
			const unsigned char c = nextByte();
			head = (utf8StartChar & 15) << 12;
			tail = (tail << 6) + (c & 63);
		}
		if ((utf8StartChar & 0xF0) == 0xF0)
		{
			const unsigned char c = nextByte();
			head = (utf8StartChar & 7) << 18;
			tail = (tail << 6) + (c & 63);
		}
		if (atPos > utf8BytePos)
			data += "\nInvalid UTF-8 Byte Sequence!";
		else
		{
			char cp[20];
			std::snprintf(cp, sizeof(cp), "%X", head + tail);
			data += "\n" + utf8Text + "\n    Unicode: U+" + ((std::strlen(cp) % 2 == 0) ? "" : "0") + cp;
		}
		nb.blockAndName(head + tail, block, name);
		cursorPosData = data + "\n Char Block: " + block + "\n" + name;
	}

	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("GotoLineColPanel"));
			auto* v = new QVBoxLayout(this);
			auto* grid = new QFormLayout;
			line = new ReverseSpin;
			line->setObjectName(QStringLiteral("line"));
			line->setRange(0, 999999999);
			line->setButtonSymbols(QAbstractSpinBox::UpDownArrows);
			column = new ReverseSpin;
			column->setObjectName(QStringLiteral("column"));
			column->setRange(0, 999999999);
			lineRange = new QLabel;
			lineRange->setObjectName(QStringLiteral("lineRange"));
			colRange = new QLabel;
			colRange->setObjectName(QStringLiteral("colRange"));
			colLabel = new QLabel(QStringLiteral("Byte column:"));
			grid->addRow(QStringLiteral("Goto line:"), line);
			grid->addRow(QString(), lineRange);
			grid->addRow(colLabel, column);
			grid->addRow(QString(), colRange);
			v->addLayout(grid);
			auto* buttons = new QHBoxLayout;
			go = new QPushButton(QStringLiteral("&Go"));
			go->setObjectName(QStringLiteral("go"));
			go->setDefault(true);
			QFont bold = go->font();
			bold.setBold(true);
			go->setFont(bold);
			auto* close = new QPushButton(QStringLiteral("&Close"));
			buttons->addWidget(go);
			buttons->addWidget(close);
			v->addLayout(buttons);
			auto* prefs = new QPushButton(QStringLiteral("&Preferences"));
			prefs->setObjectName(QStringLiteral("preferences"));
			v->addWidget(prefs);
			useByte = new QCheckBox(QStringLiteral("Use byte count for column value computation"));
			useByte->setObjectName(QStringLiteral("useByteCol"));
			v->addWidget(useByte);
			tabNote = new QLabel;
			tabNote->setWordWrap(true);
			utf8Note = new QLabel;
			utf8Note->setWordWrap(true);
			v->addWidget(tabNote);
			v->addWidget(utf8Note);
			const QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
			auto* infoLabel = new QLabel(QStringLiteral("Cursor Position Data"));
			QFont monoBold = mono;
			monoBold.setBold(true);
			monoBold.setUnderline(true);
			infoLabel->setFont(monoBold);
			v->addWidget(infoLabel);
			info = new QLabel;
			info->setObjectName(QStringLiteral("cursorPosData"));
			info->setFont(mono);
			info->setTextInteractionFlags(Qt::TextSelectableByMouse);
			info->setAlignment(Qt::AlignTop | Qt::AlignLeft);
			v->addWidget(info);
			v->addStretch(1);
			auto* aboutRow = new QHBoxLayout;
			aboutRow->addStretch();
			auto* aboutBtn = new QPushButton(QStringLiteral("?"));
			aboutBtn->setToolTip(QStringLiteral("About GotoLineCol"));
			aboutBtn->setFixedWidth(28);
			aboutRow->addWidget(aboutBtn);
			v->addLayout(aboutRow);

			useByte->setChecked(allPrefs.useByteCol);
			connect(line, &QSpinBox::valueChanged, this, [this](int) { updateColumnRangeText(getInputLineValidated()); });
			line->onStep = [this](bool next) { switchLine(next); };
			column->onStep = [this](bool next) { switchCol(next); };
			connect(go, &QPushButton::clicked, this, [this] { navigate(); });
			connect(line, &QSpinBox::editingFinished, this, [this] {
				if (line->hasFocus())
					navigate();
			});
			connect(close, &QPushButton::clicked, this, [] {
				host().sci(SCI_GRABFOCUS);
				if (panelShown)
					funcItems[MI_GOTO_PANEL]._pFunc();
			});
			connect(prefs, &QPushButton::clicked, this, [] { showPreferencesDialog(); });
			connect(aboutBtn, &QPushButton::clicked, this, [] { about(); });
			connect(useByte, &QCheckBox::toggled, this, [this](bool on) {
				allPrefs.useByteCol = on;
				saveByteCol(on);
				updatePanelInfo();
			});
		}

		void navigate() { navigateToColPos(getInputLineValidated(), getInputColumn()); }

		intptr_t getInputLineValidated() const
		{
			const intptr_t l = line->value();
			const intptr_t count = getLineCount();
			return l < 1 ? 1 : (l > count ? count : l);
		}
		int getInputColumn() const { return column->value(); }

		void updatePanelInfo()
		{
			colLabel->setText(allPrefs.useByteCol ? QStringLiteral("Byte column:") : QStringLiteral("Char column:"));
			const int tabWidth = allPrefs.useByteCol ? 1 : static_cast<int>(host().sci(SCI_GETTABWIDTH));
			tabNote->setText(tabWidth == 1 ? QStringLiteral("Each TAB char will count as single column")
										   : QStringLiteral("Each TAB char will count as %1 columns").arg(tabWidth));
			utf8Note->setText(allPrefs.useByteCol ? QStringLiteral("Each multibyte UTF-8 char will count as multiple columns")
												  : QStringLiteral("Each multibyte UTF-8 char will count as single column"));
			if (useByte->isChecked() != static_cast<bool>(allPrefs.useByteCol))
			{
				const QSignalBlocker block(useByte);
				useByte->setChecked(allPrefs.useByteCol);
			}
			updatePanelColPos();
		}

		void updatePanelColPos()
		{
			const intptr_t pos = host().sci(SCI_GETCURRENTPOS);
			const intptr_t l = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos)) + 1;
			const intptr_t col = getDocumentColumn(pos, l);
			{
				const QSignalBlocker block(line);
				line->setValue(static_cast<int>(l));
			}
			lineRange->setText(QStringLiteral("[Max for file: %1]").arg(getLineCount()));
			column->setValue(static_cast<int>(col));
			updateColumnRangeText(l);
		}

		void updateColumnRangeText(intptr_t l) { colRange->setText(QStringLiteral("[Max for line: %1]").arg(getLineMaxPos(l))); }

		void switchLine(bool next)
		{
			intptr_t l = getInputLineValidated();
			if (next ? l + 1 > getLineCount() : l == 1)
			{
				host().sci(SCI_CALLTIPCANCEL);
				return;
			}
			l += next ? 1 : -1;
			line->setValue(static_cast<int>(l));
			updateColumnRangeText(l);
			navigate();
		}

		void switchCol(bool next)
		{
			int c = getInputColumn();
			if (next ? c + 1 > getLineMaxPos(getInputLineValidated()) : c <= 1)
			{
				host().sci(SCI_CALLTIPCANCEL);
				return;
			}
			c += next ? 1 : -1;
			column->setValue(c);
			navigate();
		}

		void showCursorData() { info->setText(QString::fromStdString(cursorPosData)); }

	protected:
		// upstream WM_SETFOCUS (FillOnFocus): a click on the panel itself refreshes the fields
		void mousePressEvent(QMouseEvent* e) override
		{
			if (newCmdLine)
				cmdOpt.scan();
			if (allPrefs.fillOnFocus)
				updatePanelColPos();
			QWidget::mousePressEvent(e);
		}

	public:
		ReverseSpin *line, *column;
		QLabel *lineRange, *colRange, *colLabel, *tabNote, *utf8Note, *info;
		QPushButton* go;
		QCheckBox* useByte;
	};

	void loadCursorPosData()
	{
		const intptr_t curPos = host().sci(SCI_GETCURRENTPOS);
		const intptr_t curLine = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(curPos));
		const intptr_t lineStart = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(curLine));
		initCursorPosData(curLine + 1, curPos - lineStart + 1, curPos);
		if (g_panel)
			g_panel->showCursorData();
	}

	// upstream threadPositionHighlighter: a timer in place of the thread
	void flashCaret()
	{
		if (flashing)
			return;
		flashing = true;
		const NppHandle view = host().currentView();
		const int currCaret = static_cast<int>(host().sciOn(view, SCI_GETCARETSTYLE));
		host().sciOn(view, SCI_SETCARETSTYLE, CARETSTYLE_BLOCK);
		QTimer::singleShot(allPrefs.caretFlashSeconds * 1000, [view, currCaret] {
			host().sciOn(view, SCI_SETCARETSTYLE, static_cast<WPARAM>(currCaret));
			if (allPrefs.braceHilite)
				host().sciOn(view, SCI_BRACEHIGHLIGHT, static_cast<WPARAM>(host().sciOn(view, SCI_GETCURRENTPOS)), -1);
			flashing = false;
		});
	}

	void navigateToColPos(intptr_t line, intptr_t column)
	{
		if (line < 1)
			line = 1;
		host().sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(line - 1));
		const intptr_t lineMaxPos = getLineMaxPos(line);
		const intptr_t lineStartPos = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line - 1));
		if (allPrefs.centerCaret)
		{
			host().sci(SCI_SETXCARETPOLICY, CARET_JUMPS | CARET_EVEN, 0);
			host().sci(SCI_SETYCARETPOLICY, CARET_JUMPS | CARET_EVEN, 0);
		}
		else
		{
			// clear a buffer of edge positions on either side so the caret is not stuck at the margins
			host().sci(SCI_SETXCARETPOLICY, 0, 0);
			host().sci(SCI_SETYCARETPOLICY, 0, 0);
			setDocumentColumn(line, lineStartPos, lineMaxPos, column - allPrefs.edgeBuffer);
			setDocumentColumn(line, lineStartPos, lineMaxPos, column + allPrefs.edgeBuffer);
		}
		const intptr_t atPos = setDocumentColumn(line, lineStartPos, lineMaxPos, column);
		host().sci(SCI_GRABFOCUS);
		loadCursorPosData();
		if (allPrefs.showCalltip)
		{
			calltipPos = atPos;
			const std::string tip = cursorPosData;
			nplx::post([atPos, tip] {
				if (host().sci(SCI_GETCURRENTPOS) == atPos)
					host().sci(SCI_CALLTIPSHOW, static_cast<WPARAM>(atPos), reinterpret_cast<LPARAM>(tip.c_str()));
			});
		}
		flashCaret();
	}

	void onBufferActivated()
	{
		int lineNum = 0, colNum = 0;
		if ((panelShown || allPrefs.cmdProcHidden) && cmdOpt.gotoCol(lineNum, colNum, allPrefs.cmdProcPersist))
		{
			navigateToColPos(lineNum, colNum);
			if (panelShown && g_panel)
				g_panel->updatePanelColPos();
		}
		else if (panelShown && allPrefs.fillOnTabChange && g_panel)
			g_panel->updatePanelColPos();
	}

	// ---- the preferences dialog (upstream PreferencesDialog)
	void showPreferencesDialog()
	{
		QDialog dlg(static_cast<QWidget*>(host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("GotoLineColPreferences"));
		dlg.setWindowTitle(QStringLiteral("Preferences"));
		auto* v = new QVBoxLayout(&dlg);
		auto check = [&](const char* name, const QString& text, const char* tip) {
			auto* c = new QCheckBox(text);
			c->setObjectName(QString::fromLatin1(name));
			c->setToolTip(QString::fromUtf8(tip));
			v->addWidget(c);
			return c;
		};
		auto* onFocus = check("fillOnFocus", QStringLiteral("Auto-fill on Panel Focus"),
			"When the Goto panel regains focus, the line and column fields in it will be refreshed with the current document's current cursor position.");
		auto* onTab = check("fillOnTabChange", QStringLiteral("Auto-fill on Document Tab Change"),
			"When a different document becomes active, the line and column fields in the Goto panel will be refreshed with the newly active document's current cursor position.");
		auto* calltip = check("showCalltip", QStringLiteral("Display character code at destination"),
			"Uncheck this option if you do not wish to view a calltip listing the line, column and byte code of the character at the destination position.");
		auto* hilite = check("braceHilite", QStringLiteral("Highlight character at destination"),
			"Uncheck this option if you do not wish to have the character highlighted (after the cursor flash).");
		auto* center = check("centerCaret", QStringLiteral("Cursor is centered in the editor at destination"),
			"When this option is checked, the cursor will try to position as close as possible to the center of the editor view area.");
		auto* form = new QFormLayout;
		auto* edge = new QSpinBox;
		edge->setObjectName(QStringLiteral("edgeBuffer"));
		edge->setRange(1, 20);
		edge->setToolTip(QStringLiteral("[Effective only when Centered Cursor option is unchecked]\n\nThe number of characters to keep as a margin from either edge for the character at the destination."));
		auto* flash = new QSpinBox;
		flash->setObjectName(QStringLiteral("caretFlash"));
		flash->setRange(1, 10);
		flash->setToolTip(QStringLiteral("The number of seconds to have the cursor flashing in block mode at the destination position."));
		form->addRow(QStringLiteral("Edge Buffer at destination:"), edge);
		form->addRow(QStringLiteral("Cursor Flash duration (in seconds)"), flash);
		v->addLayout(form);
		auto* tips = new QGroupBox(QStringLiteral("Tooltips (for this dialog only)"));
		auto* th = new QHBoxLayout(tips);
		auto* showTips = new QCheckBox(QStringLiteral("Show"));
		showTips->setObjectName(QStringLiteral("showTooltip"));
		auto* tipSecs = new QSpinBox;
		tipSecs->setObjectName(QStringLiteral("tooltipSeconds"));
		tipSecs->setRange(1, 30);
		th->addWidget(showTips);
		th->addWidget(new QLabel(QStringLiteral("Duration (in seconds):")));
		th->addWidget(tipSecs);
		v->addWidget(tips);
		auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
		box->button(QDialogButtonBox::RestoreDefaults)->setText(QStringLiteral("&Defaults"));
		v->addWidget(box);

		std::vector<QWidget*> tipped{ onFocus, onTab, calltip, hilite, center, edge, flash };
		std::vector<QString> tipText;
		for (QWidget* w : tipped)
			tipText.push_back(w->toolTip());
		auto applyTips = [&] {
			for (size_t i = 0; i < tipped.size(); ++i)
			{
				tipped[i]->setToolTip(showTips->isChecked() ? tipText[i] : QString());
				tipped[i]->setToolTipDuration(tipSecs->value() * 1000);
			}
		};
		auto fill = [&](const ALL_PREFERENCES& p) {
			onFocus->setChecked(p.fillOnFocus);
			onTab->setChecked(p.fillOnTabChange);
			calltip->setChecked(p.showCalltip);
			hilite->setChecked(p.braceHilite);
			center->setChecked(p.centerCaret);
			edge->setValue(p.edgeBuffer);
			flash->setValue(p.caretFlashSeconds);
			showTips->setChecked(p.showTooltip);
			tipSecs->setValue(p.tooltipSeconds);
			edge->setEnabled(!p.centerCaret);
			applyTips();
		};
		fill(allPrefs);
		QObject::connect(center, &QCheckBox::toggled, edge, [edge](bool on) { edge->setEnabled(!on); });
		QObject::connect(showTips, &QCheckBox::toggled, &dlg, applyTips);
		QObject::connect(tipSecs, &QSpinBox::editingFinished, &dlg, applyTips);
		QObject::connect(box->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, &dlg, [&] {
			ALL_PREFERENCES def;
			def.useByteCol = allPrefs.useByteCol;
			fill(def);
		});
		QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return;
		allPrefs.fillOnFocus = onFocus->isChecked();
		allPrefs.fillOnTabChange = onTab->isChecked();
		allPrefs.showCalltip = calltip->isChecked();
		allPrefs.braceHilite = hilite->isChecked();
		allPrefs.centerCaret = center->isChecked();
		allPrefs.edgeBuffer = edge->value();
		allPrefs.caretFlashSeconds = flash->value();
		allPrefs.showTooltip = showTips->isChecked();
		allPrefs.tooltipSeconds = tipSecs->value();
		savePreferences(allPrefs);
		if (g_panel)
			g_panel->updatePanelInfo();
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Navigate to a line and column position, by byte or by character count, and inspect the byte, UTF-8 sequence, Unicode code point, block and name at the cursor.\nCopyright (C) Shridhar Kumar. GNU GPL v3 or later.");
	}

	// ---- the dock
	void togglePanel()
	{
		static DockedWidgetData dock;
		if (!g_panel)
		{
			g_panel = new Panel();
			dock.hClient = g_panel.data();
			dock.pszName = "Goto Line, Column";
			dock.dlgID = MI_GOTO_PANEL;
			dock.uMask = DWS_DF_CONT_RIGHT;
			dock.pszModuleName = "GotoLineCol.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
			panelShown = false;
		}
		panelShown = !panelShown;
		host().npp(panelShown ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		host().setMenuCheck(funcItems[MI_GOTO_PANEL], panelShown);
		if (panelShown)
		{
			g_panel->updatePanelInfo();
			loadCursorPosData();
			g_panel->line->setFocus();
			g_panel->line->selectAll();
		}
	}

	ShortcutKey panelKey{ true, false, false, 0x76 /* VK_F7 */ };

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItems[MI_GOTO_PANEL], "&Show GotoLineCol Panel");
			funcItems[MI_GOTO_PANEL]._pFunc = togglePanel;
			funcItems[MI_GOTO_PANEL]._pShKey = &panelKey;
			nplx::setItemName(funcItems[MI_PREFS_DIALOG], "&Preferences");
			funcItems[MI_PREFS_DIALOG]._pFunc = showPreferencesDialog;
			nplx::setItemName(funcItems[MI_SEPARATOR], "-");
			funcItems[MI_SEPARATOR]._pFunc = nullptr;
			nplx::setItemName(funcItems[MI_ABOUT_DIALOG], "&About");
			funcItems[MI_ABOUT_DIALOG]._pFunc = about;
		}
	} init;

	bool initialized = false;

	void onNotify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				if (!initialized)
				{
					initialized = true;
					allPrefs = loadPreferences();
					cmdOpt.scan();
					nb.init();
					onBufferActivated();
				}
				break;
			case NPPN_BUFFERACTIVATED:
				if (!initialized)
					break;
				if (newCmdLine)
				{
					newCmdLine = false;
					cmdOpt.scan();
				}
				onBufferActivated();
				break;
			case NPPN_CMDLINEPLUGINMSG:
				newCmdLine = true;
				break;
			case SCN_UPDATEUI:
				if (!initialized || (n->nmhdr.hwndFrom != host().data()._scintillaMainHandle && n->nmhdr.hwndFrom != host().data()._scintillaSecondHandle))
					break;
				if (n->nmhdr.hwndFrom != host().currentView())
					break;
				// upstream cancels the call tip when the cursor moves; the destination's own tip stays
				if (host().sci(SCI_GETCURRENTPOS) != calltipPos)
				{
					host().sci(SCI_CALLTIPCANCEL);
					calltipPos = -1;
				}
				if (panelShown)
					loadCursorPosData();
				break;
			default: break;
		}
	}

	LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_EXPORT const char* nplxGotoLineColCursorData()
{
	return cursorPosData.c_str();
}

NPLX_PLUGIN_ENTRY_POINTS("Goto Line, Column", funcItems, 4, onNotify, onMessage)
