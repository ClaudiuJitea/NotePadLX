//this file is part of NppTextViz, a Notepad++ plugin by Jakub Dvorak, based on TextFX v0.25 by Chris Severance
//
//This program is free software; you can redistribute it and/or
//modify it under the terms of the GNU General Public License
//as published by the Free Software Foundation; either
//version 2 of the License, or (at your option) any later version.
//
// NPLX: NppTextViz 0.4.2 (https://github.com/jakubdvorak/NppTextViz) PluginDefinition.cpp, NppTextViz.cpp and
// sequenceBoxDlg.cpp, ported to NotePadLX (Linux) on the plugin kit. The hide/show routines, the sequence language and
// the copy/cut/delete/append of hidden or visible lines are upstream's; ATL CString became QString and the Win32
// clipboard QClipboard (a rectangular copy carries Scintilla's Linux rectangular marker). The Sequence Box is a docked
// Qt panel with the same buttons. Holding Caps Lock while moving the caret over hidden lines shows them, as upstream:
// the key is watched with an application event filter, since Linux has no GetAsyncKeyState.

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	const char PLUGIN_NAME[] = "TextViz";
	const char PLUGIN_VERSION[] = "0.4.2";
	constexpr int nbFunc = 36;
	FuncItem funcItem[nbFunc];

	// JD: Show/Hide lines sequence
	QString cstrSequence;
	qsizetype stStepPosition = 0; // for single stepping

	// JD: config values
	bool bVizWholeWords = false;
	bool bVizCaseSensitive = false;
	bool bVizRegExp = false;
	bool bVizCapsSeq = false;
	unsigned VIZMENUFLAGS()
	{
		return (bVizCaseSensitive ? SCFIND_MATCHCASE : 0) | (bVizWholeWords ? SCFIND_WHOLEWORD : 0) | (bVizRegExp ? SCFIND_REGEXP : 0);
	}

	constexpr unsigned SCDS_COPY = 0x1; /* To cut, specify SCDS_COPY|SCDS_DELETE */
	constexpr unsigned SCDS_DELETE = 0x2;
	constexpr unsigned SCDS_COPYRECTANGULAR = 0x4; /* Mark the text as from a rectangular selection according to the Scintilla standard */
	constexpr unsigned SCDS_COPYAPPEND = 0x8;      /* Reads the old clipboard (depends on flags) and appends the new text to it */

	const char* const eoltypes[3] = { "\r\n", "\r", "\n" };

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }
	void info(const QString& text) { nplx::messageBox(PLUGIN_NAME, text.toStdString()); }

	void updateSequenceBox();
	void updateSequenceSelected(qsizetype from);

	unsigned FindMenuItem(PFUNCPLUGINCMD pFunc)
	{
		for (unsigned itemno = 0; itemno < nbFunc; itemno++)
			if (pFunc == funcItem[itemno]._pFunc)
				return itemno;
		return 0;
	}

	/// Check settings menu item
	bool AlterMenuCheck(unsigned itemno, char action)
	{
		switch (action)
		{
			case '1': funcItem[itemno]._init2Check = true; break;  // set
			case '0': funcItem[itemno]._init2Check = false; break; // clear
			case '!': funcItem[itemno]._init2Check = !funcItem[itemno]._init2Check; break; // invert
			default: break; // '-': change nothing but apply the current check value
		}
		if (funcItem[itemno]._cmdID)
			nplx::host().setMenuCheck(funcItem[itemno], funcItem[itemno]._init2Check);
		return funcItem[itemno]._init2Check;
	}

	void doUpdateConfWholeWords();
	void doUpdateConfRegExp();
	void doUpdateConfCaseSens();
	void doUpdateCapsSeq();
	void doUpdateConfWholeWords() { bVizWholeWords = AlterMenuCheck(FindMenuItem(doUpdateConfWholeWords), '!'); }
	void doUpdateConfRegExp() { bVizRegExp = AlterMenuCheck(FindMenuItem(doUpdateConfRegExp), '!'); }
	void doUpdateConfCaseSens() { bVizCaseSensitive = AlterMenuCheck(FindMenuItem(doUpdateConfCaseSens), '!'); }
	void doUpdateCapsSeq() { bVizCapsSeq = AlterMenuCheck(FindMenuItem(doUpdateCapsSeq), '!'); }

	// ---- the clipboard
	QString GetClipboard() { return QGuiApplication::clipboard()->text(); }

	void SetClipboard(const QString& text, bool rectangular = false)
	{
		auto* mime = new QMimeData;
		mime->setText(text);
		if (rectangular)
			mime->setData(QStringLiteral("text/x-rectangular-marker"), QByteArray()); // Scintilla's Linux marker
		QGuiApplication::clipboard()->setMimeData(mime);
	}

	/// puts text on the clipboard
	void InsertTextToClipboard(const std::string& strInput, unsigned flags)
	{
		QString textToClip = sci(SCI_GETCODEPAGE) == SC_CP_UTF8 ? QString::fromStdString(strInput) : QString::fromLocal8Bit(strInput.c_str());
		if (flags & SCDS_COPYAPPEND)
			textToClip = GetClipboard() + textToClip;
		SetClipboard(textToClip, (flags & SCDS_COPYRECTANGULAR) != 0);
	}

	QByteArray toDocument(const QString& s) { return sci(SCI_GETCODEPAGE) == SC_CP_UTF8 ? s.toUtf8() : s.toLocal8Bit(); }

	/// Hide range
	void HideLineRange(Sci_Position curline, Sci_Position L1, Sci_Position L2)
	{
		if (L1 == 0)
			L1++; // Scintilla does not allow us to hide the first line AKA Line#0.
		if (L1 == curline)
			L1++;
		if (L2 == curline)
			L2--;
		if (L2 >= L1)
		{
			if (L1 < curline && curline < L2)
			{
				sci(SCI_HIDELINES, L1, curline - 1); // don't hide the current line
				sci(SCI_HIDELINES, curline + 1, L2);
			}
			else
				sci(SCI_HIDELINES, L1, L2);
		}
	}

	/// based on TextFX v0.25 version
	bool ShowHideLinesRoutine(const QByteArray& str, char reveal, bool complementary, unsigned searchflags)
	{
		constexpr unsigned FLAG_CONTINUE = 1;
		constexpr unsigned FLAG_FIRST = 2;
		bool rv = true;
		Sci_TextToFindFull tr{};
		tr.chrg.cpMin = 0;
		tr.chrg.cpMax = sci(SCI_GETLENGTH);
		tr.lpstrText = str.constData();
		const Sci_Position curpos = sci(SCI_GETCURRENTPOS);
		const Sci_Position curline = sci(SCI_LINEFROMPOSITION, curpos);
		unsigned flags = FLAG_FIRST;
		do
		{
			const Sci_Position L1 = sci(SCI_LINEFROMPOSITION, tr.chrg.cpMin);
			if (sci(SCI_FINDTEXTFULL, searchflags, reinterpret_cast<LPARAM>(&tr)) >= 0)
				flags |= FLAG_CONTINUE;
			else
				flags &= ~FLAG_CONTINUE;
			if ((flags & (FLAG_FIRST | FLAG_CONTINUE)) == FLAG_FIRST /* halt when first search fails */)
			{
				info(QStringLiteral("I'm not going to hide all the lines! Copy something to the Clipboard that can be found!"));
				rv = false;
				break;
			}
			Sci_Position L2 = sci(SCI_LINEFROMPOSITION, (flags & FLAG_CONTINUE) ? tr.chrgText.cpMin : tr.chrg.cpMax);
			if (reveal == '+')
			{
				if (!complementary)
					L2 = L1;
				sci(SCI_SHOWLINES, L1, L2);
			}
			else
			{
				if (complementary)
					HideLineRange(curline, L1 + 1 /* thanks to Scintilla not allowing us to hide line 0 */, L2 - ((flags & FLAG_CONTINUE) ? 1 : 0));
				else if (L1 != curline)
					sci(SCI_HIDELINES, L1, L1);
			}
			// NPLX: an empty regex match would find the same place forever
			tr.chrg.cpMin = tr.chrgText.cpMax > tr.chrgText.cpMin ? tr.chrgText.cpMax : sci(SCI_POSITIONAFTER, tr.chrgText.cpMax);
			flags &= ~FLAG_FIRST;
		} while ((flags & FLAG_CONTINUE) && tr.chrg.cpMin < tr.chrg.cpMax);
		sci(SCI_GOTOPOS, curpos);
		return rv;
	}

	/// operation with the clipboard text
	void ClipLinesRoutine(char reveal, bool complementary, unsigned searchflags)
	{
		const QString va = GetClipboard();
		if (va.contains('\n') || va.contains('\r'))
		{
			info(QStringLiteral("Search text cannot contain EOL characters"));
			return;
		}
		if (ShowHideLinesRoutine(toDocument(va), reveal, complementary, searchflags))
		{
			cstrSequence += QStringLiteral("%1:%2%3%4%5:%6\r\n")
				.arg(QChar::fromLatin1(reveal), complementary ? QStringLiteral("!") : QString(),
					(searchflags & SCFIND_MATCHCASE) ? QString() : QStringLiteral("^"),
					(searchflags & SCFIND_WHOLEWORD) ? QStringLiteral("w") : QString(),
					(searchflags & SCFIND_REGEXP) ? QStringLiteral("r") : QString(), va);
			updateSequenceBox();
		}
	}

	void doLinesHideWith() { ClipLinesRoutine('-', false, VIZMENUFLAGS()); }
	void doLinesHideWithout() { ClipLinesRoutine('-', true, VIZMENUFLAGS()); }
	void doLinesShowWith() { ClipLinesRoutine('+', false, VIZMENUFLAGS()); }
	void doLinesShowWithout() { ClipLinesRoutine('+', true, VIZMENUFLAGS()); }

	/// Copy/Cut/Delete the visible, hidden or all lines of the selection
	void CopyCutDelRoutine(unsigned flags, char which)
	{
		const Sci_Position p1 = sci(SCI_GETSELECTIONSTART);
		const Sci_Position p2 = sci(SCI_GETSELECTIONEND);
		if (p1 >= p2)
			return; // Nothing is selected
		size_t eoltype = static_cast<size_t>(sci(SCI_GETEOLMODE));
		if (eoltype >= 3)
			eoltype = 2;
		bool addEOL = true;
		if (sci(SCI_SELECTIONISRECTANGLE))
		{
			flags |= SCDS_COPYRECTANGULAR;
			addEOL = false;
		}
		else
			flags &= ~SCDS_COPYRECTANGULAR;
		const Sci_Position blockstart = sci(SCI_LINEFROMPOSITION, p1);
		const Sci_Position blocklines = sci(SCI_LINEFROMPOSITION, p2) - blockstart + 1;
		std::vector<Sci_Position> lps, lpe;
		for (Sci_Position ln = 0; ln < blocklines; ln++)
		{
			const bool vis = sci(SCI_GETLINEVISIBLE, blockstart + ln) != 0;
			if (!(which == '*' || (vis && which == '+') || (!vis && which == '-')))
				continue;
			const Sci_Position ls = sci(SCI_GETLINESELSTARTPOSITION, blockstart + ln);
			if (ls == INVALID_POSITION)
				continue;
			Sci_Position le = sci(SCI_GETLINESELENDPOSITION, blockstart + ln);
			if (le == INVALID_POSITION)
				continue;
			if (addEOL && ln + 1 < blocklines) // If not RECT and not last line adding EOL
				le = sci(SCI_POSITIONFROMLINE, blockstart + ln) + sci(SCI_LINELENGTH, blockstart + ln);
			if (lps.empty() || lpe.back() != ls)
			{
				lps.push_back(ls);
				lpe.push_back(le);
			}
			else
				lpe.back() = le;
		}

		if (flags & SCDS_COPY)
		{
			std::string buf;
			for (size_t ln = 0; ln < lps.size(); ln++)
			{
				buf += nplx::host().textRange(lps[ln], lpe[ln]);
				if ((flags & SCDS_COPYRECTANGULAR) && ln + 1 < lps.size()) // for RECT adding EOL
					buf += eoltypes[eoltype];
			}
			InsertTextToClipboard(buf, flags);
		}

		if (flags & SCDS_DELETE)
		{
			Sci_Position curpos = sci(SCI_GETCURRENTPOS);
			sci(SCI_BEGINUNDOACTION);
			for (size_t ln = lps.size(); ln > 0; ln--)
			{
				sci(SCI_SETTARGETRANGE, lps[ln - 1], lpe[ln - 1]);
				sci(SCI_REPLACETARGET, 0, reinterpret_cast<LPARAM>(""));
				if (curpos >= lpe[ln - 1]) // MODIF Harry: first check if out of entire selection range
					curpos -= lpe[ln - 1] - lps[ln - 1];
				else if (curpos > lps[ln - 1])
					curpos = lps[ln - 1];
			}
			sci(SCI_GOTOPOS, curpos);
			sci(SCI_ENDUNDOACTION);
		}
	}

	void doCopyVisible() { CopyCutDelRoutine(SCDS_COPY, '+'); }
	void doCopyHidden() { CopyCutDelRoutine(SCDS_COPY, '-'); }
	void doCopyAll() { CopyCutDelRoutine(SCDS_COPY, '*'); }
	void doCutVisible() { CopyCutDelRoutine(SCDS_COPY | SCDS_DELETE, '+'); }
	void doCutHidden() { CopyCutDelRoutine(SCDS_COPY | SCDS_DELETE, '-'); }
	void doCutAll() { CopyCutDelRoutine(SCDS_COPY | SCDS_DELETE, '*'); }
	void doDelVisible() { CopyCutDelRoutine(SCDS_DELETE, '+'); }
	void doDelHidden() { CopyCutDelRoutine(SCDS_DELETE, '-'); }
	void doDelAll() { CopyCutDelRoutine(SCDS_DELETE, '*'); }
	void doAppendVisible() { CopyCutDelRoutine(SCDS_COPYAPPEND | SCDS_COPY, '+'); }
	void doAppendHidden() { CopyCutDelRoutine(SCDS_COPYAPPEND | SCDS_COPY, '-'); }
	void doAppendAll() { CopyCutDelRoutine(SCDS_COPYAPPEND | SCDS_COPY, '*'); }

	nplx::Settings& settings()
	{
		static nplx::Settings s("NppTextViz");
		return s;
	}

	void IniSaveSettings(bool save)
	{
		const char sectionSearch[] = "NppTextViz";
		nplx::Settings& ini = settings();
		if (!save)
		{
			ini.load();
			bVizWholeWords = AlterMenuCheck(FindMenuItem(doUpdateConfWholeWords), ini.getInt(sectionSearch, "WholeWordSearch", 0) ? '1' : '0');
			bVizRegExp = AlterMenuCheck(FindMenuItem(doUpdateConfRegExp), ini.getInt(sectionSearch, "RegExpSearch", 0) ? '1' : '0');
			bVizCaseSensitive = AlterMenuCheck(FindMenuItem(doUpdateConfCaseSens), ini.getInt(sectionSearch, "CaseSensitiveSearch", 0) ? '1' : '0');
			bVizCapsSeq = AlterMenuCheck(FindMenuItem(doUpdateCapsSeq), ini.getInt(sectionSearch, "CapsSequence", 0) ? '1' : '0');
		}
		else
		{
			ini.setInt(sectionSearch, "WholeWordSearch", bVizWholeWords);
			ini.setInt(sectionSearch, "CaseSensitiveSearch", bVizCaseSensitive);
			ini.setInt(sectionSearch, "RegExpSearch", bVizRegExp);
			ini.setInt(sectionSearch, "CapsSequence", bVizCapsSeq);
			ini.save();
		}
	}

	/* ============= Invert selection ============= */

	// This robot routine expects the fake line numbers 1..SCI_GETLINECOUNT, not 0..SCI_GETLINECOUNT-1
	// call with L1=0,L2=0 to do all lines
	// reveal: '-'=hide; '+'=show, '!'=invert
	void InvertSelectionRoutine(char reveal, Sci_Position curline, Sci_Position L1, Sci_Position L2)
	{
		if (L1 > L2)
			std::swap(L1, L2);
		const Sci_Position L2x = sci(SCI_GETLINECOUNT);
		if (L1 < 1 || L1 > L2x || L2 < 1 || L2 > L2x)
		{
			L1 = 1;
			L2 = L2x;
		}
		else
		{
			L2--;
			L1++;
			if (L1 > L2) // reset view even when 3 lines was selected
			{
				L1 = 1;
				L2 = L2x;
			}
		}
		if (reveal == '!')
		{
			for (; L2 >= L1; L2--)
				if (L2 != curline)
				{
					if (sci(SCI_GETLINEVISIBLE, L2 - 1))
						sci(SCI_HIDELINES, L2 - 1, L2 - 1);
					else
						sci(SCI_SHOWLINES, L2 - 1, L2 - 1);
				}
		}
		else if (reveal == '+')
			sci(SCI_SHOWLINES, L1 - 1, L2 - 1);
		else
			HideLineRange(curline - 1, L1 - 1, L2 - 1);
	}

	void InvertSelectedOrAllLines(char reveal)
	{
		const Sci_Position curpos = sci(SCI_GETCURRENTPOS);
		const Sci_Position curline = sci(SCI_LINEFROMPOSITION, curpos);
		Sci_Position L2 = curline + 1;
		Sci_Position L1 = sci(SCI_LINEFROMPOSITION, sci(SCI_GETANCHOR)) + 1;
		if (L1 > L2)
			std::swap(L1, L2);
		if (L1 + 1 != L2) // when selected two consecutive lines, not doing anything, reset works with only one line
		{
			if (L1 >= L2)
			{
				L2 = L1 = 0;
				if ((reveal == '+' || reveal == '-') && !cstrSequence.isEmpty())
					cstrSequence.clear();
				if (reveal != '+')
					cstrSequence += QStringLiteral("%1*\r\n").arg(QChar::fromLatin1(reveal));
			}
			else
				cstrSequence += QStringLiteral("%1[%2-%3]\r\n").arg(QChar::fromLatin1(reveal)).arg(L1).arg(L2);
			InvertSelectionRoutine(reveal, curline + 1, L1, L2);
			sci(SCI_GOTOPOS, curpos);
		}
		updateSequenceBox();
	}

	void doHideSelectedOrAllLines() { InvertSelectedOrAllLines('-'); }
	void doShowSelectedOrAllLines() { InvertSelectedOrAllLines('+'); }
	void doInvertSelectedOrAllLines() { InvertSelectedOrAllLines('!'); }

	void doSequenceReset()
	{
		stStepPosition = 0;
		updateSequenceSelected(-1);
	}

	void doShowAllLines()
	{
		doSequenceReset();
		const Sci_Position curline = sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS));
		InvertSelectionRoutine('+', curline, 0, 0);
	}

	void doInsertSequence()
	{
		if (!cstrSequence.isEmpty())
			sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(toDocument(cstrSequence).constData()));
		else
			info(QStringLiteral("You have not performed any show hide operations since your last Show All-Reset Lines"));
	}

	/* ============= Sequence part ============= */

	/* Commands: \r\n, \r, or \n terminate each command, all commands sequences start with an implicit SHOW ALL LINES
	   +:r:searchtext show lines with found reg-exp text
	   +:!:searchtext show lines without found text
	   -:w:searchtext hide lines with found text whole words only
	   -:!^:searchtext hide lines without found text case insensitive
	   +[L1-L2]\r\n      Show lines between L1-L2
	   -[L1-L2]\r\n      Hide lines between L1-L2
	   ![L1-L2]\r\n      Invert lines from L1-L2
	   +* Show all lines
	   -* Hide all lines
	   !* Invert all lines
	*/
	void doSequenceNext()
	{
		const Sci_Position curpos = sci(SCI_GETCURRENTPOS);
		const Sci_Position curline = sci(SCI_LINEFROMPOSITION, curpos);
		qsizetype eol = stStepPosition;
		while (eol < cstrSequence.size() && cstrSequence[eol] != '\r' && cstrSequence[eol] != '\n')
			eol++;
		const QString step = cstrSequence.mid(stStepPosition, eol - stStepPosition);
		if (!step.isEmpty())
		{
			const char reveal = step[0].toLatin1();
			const QChar target = step.size() > 1 ? step[1] : QChar();
			if (reveal != '+' && reveal != '-' && reveal != '!')
				info(QStringLiteral("Invalid reveal %1, try +-!").arg(step[0]));
			else if (target == ':')
			{
				const qsizetype end = step.indexOf(':', 2);
				if (end < 0)
					info(QStringLiteral("Can't find : terminator for search text, be sure to use :: if there are no flags"));
				else
				{
					unsigned searchflags = SCFIND_MATCHCASE;
					bool complementary = false;
					for (qsizetype p = 2; p < end; p++)
						switch (step[p].toLatin1())
						{
							case 'w': searchflags |= SCFIND_WHOLEWORD; break;
							case 'r': searchflags |= SCFIND_REGEXP; break;
							case '^': searchflags &= ~SCFIND_MATCHCASE; break;
							case '!': complementary = true; break;
							default: break;
						}
					const QString text = step.mid(end + 1);
					if (!text.isEmpty())
						ShowHideLinesRoutine(toDocument(text), reveal, complementary, searchflags);
				}
			}
			else if (target == '[' || target == '*')
			{
				Sci_Position L1 = 0, L2 = 0;
				if (target == '[')
				{
					const QStringList parts = step.mid(1).split(QRegularExpression(QStringLiteral("[\\[\\-\\]]")), Qt::SkipEmptyParts);
					L1 = parts.size() > 0 ? parts[0].toLongLong() : 0;
					L2 = parts.size() > 1 ? parts[1].toLongLong() : 0;
				}
				InvertSelectionRoutine(reveal, curline + 1, L1, L2);
			}
			else
				info(QStringLiteral("Invalid target %1, try :[*").arg(target));
		}
		stStepPosition = eol;
		while (stStepPosition < cstrSequence.size() && (cstrSequence[stStepPosition] == '\r' || cstrSequence[stStepPosition] == '\n'))
			stStepPosition++;
		sci(SCI_GOTOPOS, curpos);
		updateSequenceSelected(0);
	}

	void doSequenceRest()
	{
		if (cstrSequence.isEmpty())
			info(QStringLiteral("You have not performed any show hide operations since your last Show All Lines"));
		else
			while (stStepPosition < cstrSequence.size())
				doSequenceNext();
		updateSequenceSelected(0);
	}

	void doSequenceStart()
	{
		const Sci_Position curpos = sci(SCI_GETCURRENTPOS);
		stStepPosition = 0; // we can do this even if the sequence is invalid
		InvertSelectionRoutine('+', 0, 0, 0);
		sci(SCI_GOTOPOS, curpos);
		doSequenceNext();
	}

	void doSequenceAll()
	{
		doSequenceStart();
		doSequenceRest();
	}

	void doSequenceClear()
	{
		cstrSequence.clear();
		updateSequenceBox();
	}

	void SetSequence(const QString& text)
	{
		cstrSequence = text;
		cstrSequence.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace('\r', '\n').replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
		if (!cstrSequence.endsWith('\n'))
			cstrSequence += QStringLiteral("\r\n");
		updateSequenceBox();
	}

	void doSelectedAsSequence()
	{
		const std::string sel = nplx::host().selectedText();
		if (sel.size() < 2)
		{
			info(QStringLiteral("No text selected"));
			return;
		}
		QString seq = sci(SCI_GETCODEPAGE) == SC_CP_UTF8 ? QString::fromStdString(sel) : QString::fromLocal8Bit(sel.c_str());
		seq.replace('\n', '\r');
		seq.replace(QStringLiteral("\r\r"), QStringLiteral("\r"));
		seq.replace(QStringLiteral("\r"), QStringLiteral("\r\n"));
		if (!seq.endsWith('\n'))
			seq += QStringLiteral("\r\n"); // always add EOL to last inserted line
		cstrSequence = seq;
		updateSequenceBox();
	}

	void doAboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Shows and hides lines (Viz). Based on TextFX plugin v0.25 by Chris Severance.\nLicense: GPL.");
	}

	/* ============= Dockable sequence box part ============= */

	class SequenceBox : public QWidget
	{
	public:
		SequenceBox()
		{
			setObjectName(QStringLiteral("TextVizSequenceBox"));
			auto* layout = new QVBoxLayout(this);
			auto* grid = new QGridLayout;
			auto button = [this](const QString& text, const QString& tip, void (*fn)()) {
				auto* b = new QPushButton(text, this);
				b->setToolTip(tip);
				connect(b, &QPushButton::clicked, this, [fn] { fn(); });
				return b;
			};
			grid->addWidget(button(QStringLiteral("&Reload"), QStringLiteral("Reload the sequence"), updateSequenceBox), 0, 0);
			grid->addWidget(button(QStringLiteral("&Clear"), QStringLiteral("Clear the sequence"), doSequenceClear), 0, 1);
			grid->addWidget(button(QStringLiteral("C&opy Selected"), QStringLiteral("Copy selected as sequence"), doSelectedAsSequence), 0, 2, 1, 3);
			grid->addWidget(button(QStringLiteral("|>"), QStringLiteral("Run all steps"), doSequenceAll), 1, 0);
			grid->addWidget(button(QStringLiteral("|>||"), QStringLiteral("Run first step"), doSequenceStart), 1, 1);
			grid->addWidget(button(QStringLiteral("&X"), QStringLiteral("Show all lines"), doShowAllLines), 1, 2);
			grid->addWidget(button(QStringLiteral(">||"), QStringLiteral("Run next step"), doSequenceNext), 1, 3);
			grid->addWidget(button(QStringLiteral(">>"), QStringLiteral("Run rest steps"), doSequenceRest), 1, 4);
			layout->addLayout(grid);
			auto* row = new QHBoxLayout;
			row->addWidget(new QLabel(QStringLiteral("Sequence:"), this));
			row->addStretch();
			_editCheck = new QCheckBox(QStringLiteral("Edit sequence"), this);
			row->addWidget(_editCheck);
			_set = new QPushButton(QStringLiteral("&Set Edited"), this);
			_set->setEnabled(false);
			row->addWidget(_set);
			layout->addLayout(row);
			_edit = new QPlainTextEdit(this);
			_edit->setObjectName(QStringLiteral("sequence"));
			_edit->setReadOnly(true);
			_edit->setLineWrapMode(QPlainTextEdit::NoWrap);
			layout->addWidget(_edit, 1);
			connect(_editCheck, &QCheckBox::toggled, this, [this](bool on) {
				_edit->setReadOnly(!on);
				_set->setEnabled(on);
			});
			connect(_set, &QPushButton::clicked, this, [this] { SetSequence(_edit->toPlainText()); });
		}

		void reload()
		{
			QString t = cstrSequence;
			_edit->setPlainText(t.replace(QStringLiteral("\r\n"), QStringLiteral("\n")));
		}

		// upstream ID_UPDATE_SEQUENCE_SELECTED: select from `from` (-1: nothing) to the step position
		void select(qsizetype from)
		{
			QTextCursor c = _edit->textCursor();
			if (from < 0)
			{
				c.clearSelection();
				_edit->setTextCursor(c);
				return;
			}
			// the box shows \n where the sequence has \r\n
			const qsizetype to = cstrSequence.left(stStepPosition).replace(QStringLiteral("\r\n"), QStringLiteral("\n")).size();
			c.setPosition(static_cast<int>(std::min<qsizetype>(from, _edit->document()->characterCount() - 1)));
			c.setPosition(static_cast<int>(std::min<qsizetype>(std::max<qsizetype>(to - 1, 0), _edit->document()->characterCount() - 1)), QTextCursor::KeepAnchor);
			_edit->setTextCursor(c);
		}

	private:
		QPlainTextEdit* _edit;
		QCheckBox* _editCheck;
		QPushButton* _set;
	};

	QPointer<SequenceBox> g_box;

	void updateSequenceBox()
	{
		if (g_box)
			g_box->reload();
	}

	void updateSequenceSelected(qsizetype from)
	{
		if (g_box)
			g_box->select(from);
	}

	void DockableDlgDemo()
	{
		if (!g_box)
		{
			g_box = new SequenceBox;
			static DockedWidgetData data;
			data.hClient = g_box;
			data.pszName = "TextViz Sequence";
			data.dlgID = static_cast<int>(FindMenuItem(DockableDlgDemo));
			data.uMask = DWS_DF_CONT_RIGHT;
			data.pszModuleName = "NppTextViz.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_box.data()));
		updateSequenceBox();
	}

	// ---- Caps Lock held (upstream: GetAsyncKeyState(VK_CAPITAL) & 0x8000)
	struct CapsWatcher : QObject
	{
		bool held = false;
		bool eventFilter(QObject*, QEvent* e) override
		{
			if (e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease)
			{
				auto* k = static_cast<QKeyEvent*>(e);
				if (k->key() == Qt::Key_CapsLock && !k->isAutoRepeat())
					held = e->type() == QEvent::KeyPress;
			}
			else if (e->type() == QEvent::ApplicationDeactivate)
				held = false;
			return false;
		}
	};
	CapsWatcher* g_caps = nullptr;

	void onUpdateUI()
	{
		static Sci_Position prevline = 0;
		const Sci_Position curpos = sci(SCI_GETCURRENTPOS);
		Sci_Position curline = sci(SCI_LINEFROMPOSITION, curpos);
		if (g_caps && g_caps->held && prevline != curline)
		{
			const Sci_Position dir = curline > prevline ? 1 : -1;
			if (prevline + dir != curline && !sci(SCI_GETLINEVISIBLE, prevline + dir))
			{
				const Sci_Position col = sci(SCI_GETCOLUMN, curpos);
				curline = prevline + dir;
				sci(SCI_SHOWLINES, curline, curline);
				sci(SCI_GOTOPOS, sci(SCI_FINDCOLUMN, curline, col));
				if (curline && AlterMenuCheck(FindMenuItem(doUpdateCapsSeq), '-'))
				{
					cstrSequence += QStringLiteral("+[%1-%2]\r\n").arg(curline).arg(curline + 2);
					updateSequenceBox();
				}
			}
		}
		prevline = curline;
	}

	struct Init
	{
		Init()
		{
			struct Item
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			};
			const Item items[nbFunc] = {
				{ "Show selected or reset all lines", doShowSelectedOrAllLines },
				{ "Hide selected or hide all lines", doHideSelectedOrAllLines },
				{ "Invert selected visibility", doInvertSelectedOrAllLines },
				{ "-", nullptr },
				{ "Hide lines with clipboard text", doLinesHideWith },
				{ "Hide lines without clipboard text", doLinesHideWithout },
				{ "Show lines with clipboard text", doLinesShowWith },
				{ "Show lines without clipboard text", doLinesShowWithout },
				{ "-", nullptr },
				{ "Copy hidden selection", doCopyHidden },
				{ "Copy visible selection", doCopyVisible },
				{ "Copy entire selection", doCopyAll },
				{ "Cut hidden selection", doCutHidden },
				{ "Cut visible selection", doCutVisible },
				{ "Cut entire selection", doCutAll },
				{ "Delete hidden selection", doDelHidden },
				{ "Delete visible selection", doDelVisible },
				{ "Delete entire selection", doDelAll },
				{ "Append hidden selection", doAppendHidden },
				{ "Append visible selection", doAppendVisible }, // upstream: "selectiont"
				{ "Append entire selection", doAppendAll },
				{ "-", nullptr },
				{ "Hide/Show sequence run all steps", doSequenceAll },
				{ "Hide/Show sequence run first step", doSequenceStart },
				{ "Hide/Show sequence run next step", doSequenceNext },
				{ "Hide/Show sequence run rest steps", doSequenceRest },
				{ "Copy selected as sequence", doSelectedAsSequence },
				{ "Paste Hide/Show sequence", doInsertSequence },
				{ "-", nullptr },
				{ "Search Whole Words", doUpdateConfWholeWords },
				{ "Search Case sensitive", doUpdateConfCaseSens },
				{ "Search RegEx", doUpdateConfRegExp },
				{ "Record Caps unfolding", doUpdateCapsSeq },
				{ "-", nullptr },
				{ "Sequence Box", DockableDlgDemo },
				{ "About", doAboutDlg },
			};
			for (int i = 0; i < nbFunc; ++i)
			{
				if (items[i].fn)
					nplx::setItemName(funcItem[i], items[i].name);
				funcItem[i]._pFunc = items[i].fn;
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				IniSaveSettings(false);
				if (!g_caps)
				{
					g_caps = new CapsWatcher;
					qApp->installEventFilter(g_caps);
				}
				break;
			case NPPN_SHUTDOWN:
				IniSaveSettings(true);
				if (g_caps)
				{
					qApp->removeEventFilter(g_caps);
					delete g_caps;
					g_caps = nullptr;
				}
				g_box = nullptr;
				break;
			case SCN_UPDATEUI:
				if (n->nmhdr.hwndFrom == nplx::host().currentView())
					onUpdateUI();
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS(PLUGIN_NAME, funcItem, nbFunc, notify, message)
