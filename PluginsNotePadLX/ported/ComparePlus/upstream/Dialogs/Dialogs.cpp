// This file is part of the NotePadLX port of ComparePlus (GPL-3.0-or-later).
// Copyright (C)2017-2026 Pavel Nedev (pg.nedev@gmail.com): the dialog contents and rules (upstream's *Dlg folders)
// NPLX: Qt layouts in place of the Win32 dialog templates; the color combo boxes are color buttons (QColorDialog);
// the RTL template copies are Qt's right-to-left layout of the application.

#include "Dialogs.h"

#include <boost/regex.hpp>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "Compare.h"
#include "NppHelpers.h"
#include "NplxPluginKit.h"
#include "Strings.h"
#include "Tools.h"
#include "resource.h"


namespace
{

QString loc(const char* key)
{
	return QString::fromStdWString(Strings::get()[key]);
}


QString caption(const char* key)
{
	return QString::fromWCharArray(PLUGIN_NAME) + QStringLiteral("   ") + loc(key);
}


QCheckBox* checkBox(const char* key, const char* name, QWidget* parent)
{
	auto* box = new QCheckBox(loc(key), parent);
	box->setObjectName(QString::fromLatin1(name));
	return box;
}


QRadioButton* radio(const QString& text, const char* name, QWidget* parent)
{
	auto* button = new QRadioButton(text, parent);
	button->setObjectName(QString::fromLatin1(name));
	return button;
}


QDialog* newDialog(const char* name, const char* captionKey)
{
	auto* dlg = new QDialog(QApplication::activeWindow());
	dlg->setObjectName(QString::fromLatin1(name));
	dlg->setWindowTitle(caption(captionKey));
	dlg->setAttribute(Qt::WA_DeleteOnClose, false);
	return dlg;
}


// OK and Cancel, localized
QDialogButtonBox* okCancel(QDialog* dlg)
{
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
	buttons->setObjectName(QStringLiteral("buttons"));
	buttons->button(QDialogButtonBox::Ok)->setText(loc("IDOK"));
	buttons->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("ok"));
	buttons->button(QDialogButtonBox::Cancel)->setText(loc("IDCANCEL"));
	buttons->button(QDialogButtonBox::Cancel)->setObjectName(QStringLiteral("cancel"));
	QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
	return buttons;
}


QColor fromColorRef(int c)
{
	return QColor(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF);
}


int toColorRef(const QColor& c)
{
	return c.red() | (c.green() << 8) | (c.blue() << 16);
}


// NPLX: upstream's ColorCombo (a color list with a custom entry) as a button showing the color
class ColorButton : public QPushButton
{
public:
	ColorButton(const char* name, QWidget* parent) : QPushButton(parent)
	{
		setObjectName(QString::fromLatin1(name));
		setMinimumWidth(60);
		connect(this, &QPushButton::clicked, this, [this] {
			const QColor c = QColorDialog::getColor(fromColorRef(_color), window());
			if (c.isValid())
				setColor(toColorRef(c));
		});
	}

	void setColor(int color)
	{
		_color = color;
		setStyleSheet(QStringLiteral("background-color: %1;").arg(fromColorRef(color).name()));
		setToolTip(fromColorRef(color).name());
	}

	int color() const
	{
		return _color;
	}

private:
	int _color {0};
};


QSpinBox* spinBox(const char* name, int min, int max, QWidget* parent)
{
	auto* spin = new QSpinBox(parent);
	spin->setObjectName(QString::fromLatin1(name));
	spin->setRange(min, max);
	spin->setSingleStep(5); // upstream's up-down control steps by 5
	return spin;
}

} // anonymous namespace


// --- Compare Options ---

UINT CompareOptionsDialog::doDialog(UserSettings* settings)
{
	std::unique_ptr<QDialog> dlg(newDialog("ComparePlusCompareOptions", "HDR_COMPARE_OPTIONS"));
	auto* layout = new QVBoxLayout(dlg.get());

	auto* detect = new QGroupBox(loc("IDC_DETECT"), dlg.get());
	auto* detectGrid = new QGridLayout(detect);
	auto* moves = checkBox("IDC_DETECT_MOVES", "detectMoves", detect);
	auto* subBlock = checkBox("IDC_DETECT_SUB_BLOCK_DIFFS", "detectSubBlockDiffs", detect);
	auto* subLine = checkBox("IDC_DETECT_SUB_LINE_MOVES", "detectSubLineMoves", detect);
	auto* charDiffs = checkBox("IDC_DETECT_CHAR_DIFFS", "detectCharDiffs", detect);
	detectGrid->addWidget(moves, 0, 0);
	detectGrid->addWidget(subBlock, 0, 1);
	detectGrid->addWidget(subLine, 1, 0);
	detectGrid->addWidget(charDiffs, 1, 1);
	layout->addWidget(detect);

	auto* ignore = new QGroupBox(loc("IDC_IGNORE"), dlg.get());
	auto* ignoreGrid = new QGridLayout(ignore);
	auto* folded = checkBox("IDC_IGNORE_FOLDED_LINES", "ignoreFoldedLines", ignore);
	auto* hidden = checkBox("IDC_IGNORE_HIDDEN_LINES", "ignoreHiddenLines", ignore);
	auto* empty = checkBox("IDC_IGNORE_EMPTY_LINES", "ignoreEmptyLines", ignore);
	auto* ignoreCase = checkBox("IDC_IGNORE_CASE", "ignoreCase", ignore);
	auto* eol = checkBox("IDC_IGNORE_EOL", "ignoreEol", ignore);
	auto* changedSpaces = checkBox("IDC_IGNORE_CHANGED_SPACES", "ignoreChangedSpaces", ignore);
	auto* allSpaces = checkBox("IDC_IGNORE_ALL_SPACES", "ignoreAllSpaces", ignore);
	ignoreGrid->addWidget(folded, 0, 0);
	ignoreGrid->addWidget(hidden, 0, 1);
	ignoreGrid->addWidget(empty, 1, 0);
	ignoreGrid->addWidget(ignoreCase, 2, 0);
	ignoreGrid->addWidget(eol, 2, 1);
	ignoreGrid->addWidget(changedSpaces, 3, 0);
	ignoreGrid->addWidget(allSpaces, 3, 1);
	layout->addWidget(ignore);

	auto* regex = new QGroupBox(loc("IDC_REGEX"), dlg.get());
	auto* regexGrid = new QGridLayout(regex);
	auto* ignoreRegex = checkBox("IDC_IGNORE_REGEX", "ignoreRegex", regex);
	auto* highlight = checkBox("IDC_HIGHLIGHT_REGEX_IGNORES", "highlightRegexIgnores", regex);
	auto* regexStr = new QComboBox(regex);
	regexStr->setObjectName(QStringLiteral("ignoreRegexStr"));
	regexStr->setEditable(true);
	regexStr->setInsertPolicy(QComboBox::NoInsert);
	regexStr->lineEdit()->setMaxLength(UserSettings::cMaxRegexLen);
	auto* modeIgnore = radio(loc("IDC_REGEX_MODE_IGNORE"), "regexModeIgnore", regex);
	auto* modeMatch = radio(loc("IDC_REGEX_MODE_MATCH"), "regexModeMatch", regex);
	auto* inclNomatch = checkBox("IDC_REGEX_INCL_NOMATCH_LINES", "regexInclNomatchLines", regex);
	regexGrid->addWidget(ignoreRegex, 0, 0);
	regexGrid->addWidget(highlight, 0, 1);
	regexGrid->addWidget(regexStr, 1, 0, 1, 2);
	regexGrid->addWidget(modeIgnore, 2, 0);
	regexGrid->addWidget(modeMatch, 2, 1);
	regexGrid->addWidget(inclNomatch, 3, 0, 1, 2, Qt::AlignRight);
	layout->addWidget(regex);

	auto* buttons = okCancel(dlg.get());
	layout->addWidget(buttons);

	// SetParams
	moves->setChecked(settings->DetectMoves);
	subBlock->setChecked(settings->DetectSubBlockDiffs);
	subLine->setChecked(settings->DetectSubLineMoves);
	charDiffs->setChecked(settings->DetectCharDiffs);
	empty->setChecked(settings->IgnoreEmptyLines);
	folded->setChecked(settings->IgnoreFoldedLines);
	hidden->setChecked(settings->IgnoreHiddenLines);
	changedSpaces->setChecked(!settings->IgnoreAllSpaces && settings->IgnoreChangedSpaces);
	allSpaces->setChecked(settings->IgnoreAllSpaces);
	eol->setChecked(settings->IgnoreEOL);
	ignoreCase->setChecked(settings->IgnoreCase);
	ignoreRegex->setChecked(settings->IgnoreRegex);
	modeIgnore->setChecked(!settings->InvertRegex);
	modeMatch->setChecked(settings->InvertRegex);
	inclNomatch->setChecked(settings->InclRegexNomatchLines);
	highlight->setChecked(settings->HighlightRegexIgnores);

	for (const auto& str : settings->IgnoreRegexStr)
	{
		if (str.empty())
			break;
		regexStr->addItem(QString::fromStdWString(str));
	}
	regexStr->setEditText(QString::fromStdWString(settings->IgnoreRegexStr[0]));

	auto updateStates = [=] {
		subLine->setEnabled(subBlock->isChecked());
		charDiffs->setEnabled(subBlock->isChecked());

		const bool regexOn = ignoreRegex->isChecked();
		highlight->setEnabled(regexOn);
		modeIgnore->setEnabled(regexOn);
		modeMatch->setEnabled(regexOn);
		inclNomatch->setEnabled(regexOn && modeMatch->isChecked());
		regexStr->setEnabled(regexOn);
	};
	updateStates();

	QObject::connect(subBlock, &QCheckBox::toggled, dlg.get(), updateStates);
	QObject::connect(ignoreRegex, &QCheckBox::toggled, dlg.get(), updateStates);
	QObject::connect(modeMatch, &QRadioButton::toggled, dlg.get(), updateStates);
	QObject::connect(changedSpaces, &QCheckBox::toggled, dlg.get(), [=](bool on) {
		if (on)
			allSpaces->setChecked(false);
	});
	QObject::connect(allSpaces, &QCheckBox::toggled, dlg.get(), [=](bool on) {
		if (on)
			changedSpaces->setChecked(false);
	});

	QObject::connect(buttons, &QDialogButtonBox::accepted, dlg.get(), [&] {
		// GetParams: a bad regex keeps the dialog open
		std::wstring newRegex;

		if (ignoreRegex->isChecked())
		{
			newRegex = regexStr->currentText().toStdWString();

			if (!newRegex.empty())
			{
				try
				{
					boost::wregex testRegex(newRegex, boost::regex::perl);
				}
				catch (boost::regex_error& err)
				{
					nplxMessageBox(MBtoWC(err.what()).c_str(), L"ComparePlus Bad Regex", MB_OK | MB_ICONWARNING);
					regexStr->setFocus();
					return;
				}
			}
		}

		settings->DetectMoves			= moves->isChecked();
		settings->DetectSubBlockDiffs	= subBlock->isChecked();
		settings->DetectSubLineMoves	= subLine->isChecked();
		settings->DetectCharDiffs		= charDiffs->isChecked();
		settings->IgnoreEmptyLines		= empty->isChecked();
		settings->IgnoreFoldedLines		= folded->isChecked();
		settings->IgnoreHiddenLines		= hidden->isChecked();
		settings->IgnoreChangedSpaces	= changedSpaces->isChecked();
		settings->IgnoreAllSpaces		= allSpaces->isChecked();
		settings->IgnoreEOL				= eol->isChecked();
		settings->IgnoreCase			= ignoreCase->isChecked();
		settings->IgnoreRegex			= ignoreRegex->isChecked();

		if (settings->IgnoreRegex && !newRegex.empty())
			settings->moveRegexToHistory(std::move(newRegex));

		settings->InvertRegex			= modeMatch->isChecked();
		settings->InclRegexNomatchLines	= inclNomatch->isChecked();
		settings->HighlightRegexIgnores	= highlight->isChecked();

		settings->markAsDirty();
		dlg->accept();
	});

	return dlg->exec() == QDialog::Accepted ? IDOK : IDCANCEL;
}


// --- Diffs Visual Filters ---

UINT VisualFiltersDialog::doDialog(UserSettings* settings)
{
	std::unique_ptr<QDialog> dlg(newDialog("ComparePlusVisualFilters", "HDR_VISUAL_FILTERS"));
	auto* layout = new QVBoxLayout(dlg.get());

	auto* note = new QLabel(loc("IDC_NOTE"), dlg.get());
	note->setWordWrap(true);
	layout->addWidget(note);

	auto* filters = new QGroupBox(loc("IDC_FILTERS"), dlg.get());
	auto* filtersLayout = new QVBoxLayout(filters);
	auto* hideMatches = checkBox("IDC_HIDE_MATCHES", "hideMatches", filters);
	auto* hideAll = checkBox("IDC_HIDE_ALL_DIFFS", "hideAllDiffs", filters);
	auto* hideNew = checkBox("IDC_HIDE_NEW_LINES", "hideNewLines", filters);
	auto* hideChanged = checkBox("IDC_HIDE_CHANGED_LINES", "hideChangedLines", filters);
	auto* hideMoved = checkBox("IDC_HIDE_MOVED_LINES", "hideMovedLines", filters);
	filtersLayout->addWidget(hideMatches);
	filtersLayout->addWidget(hideAll);
	for (QCheckBox* box : { hideNew, hideChanged, hideMoved })
	{
		box->setContentsMargins(16, 0, 0, 0);
		filtersLayout->addWidget(box);
	}
	layout->addWidget(filters);

	auto* onlySel = checkBox("IDC_SHOW_ONLY_SELECTIONS", "showOnlySelections", dlg.get());
	layout->addWidget(onlySel);

	auto* buttons = okCancel(dlg.get());
	layout->addWidget(buttons);

	// SetParams
	hideMatches->setChecked(settings->HideMatches);
	const bool allDiffs = settings->HideNewLines && settings->HideChangedLines && settings->HideMovedLines;
	hideAll->setChecked(allDiffs);
	hideNew->setChecked(settings->HideNewLines);
	hideChanged->setChecked(settings->HideChangedLines);
	hideMoved->setChecked(settings->HideMovedLines);
	hideMatches->setEnabled(!allDiffs);
	onlySel->setChecked(settings->ShowOnlySelections);

	QObject::connect(hideAll, &QCheckBox::clicked, dlg.get(), [=](bool on) {
		hideNew->setChecked(on);
		hideChanged->setChecked(on);
		hideMoved->setChecked(on);
		hideMatches->setEnabled(!on);
	});

	auto onDiffBox = [=] {
		const bool all = hideNew->isChecked() && hideChanged->isChecked() && hideMoved->isChecked();
		hideAll->setChecked(all);
		hideMatches->setEnabled(!all);
	};
	for (QCheckBox* box : { hideNew, hideChanged, hideMoved })
		QObject::connect(box, &QCheckBox::clicked, dlg.get(), onDiffBox);

	QObject::connect(buttons, &QDialogButtonBox::accepted, dlg.get(), [&] {
		settings->HideMatches			= hideMatches->isEnabled() && hideMatches->isChecked();
		settings->HideNewLines			= hideNew->isChecked();
		settings->HideChangedLines		= hideChanged->isChecked();
		settings->HideMovedLines		= hideMoved->isChecked();
		settings->ShowOnlySelections	= onlySel->isChecked();

		settings->markAsDirty();
		dlg->accept();
	});

	return dlg->exec() == QDialog::Accepted ? IDOK : IDCANCEL;
}


// --- Settings ---

namespace
{

constexpr int c_Part_transp_min			= 0;
constexpr int c_Part_transp_max			= 100;
constexpr int c_Caret_line_transp_min	= 0;
constexpr int c_Caret_line_transp_max	= 100;
constexpr int c_Change_resembl_min		= 1;
constexpr int c_Change_resembl_max		= 99;


struct SettingsControls
{
	QRadioButton* firstNew;
	QRadioButton* firstOld;
	QRadioButton* newInSub;
	QRadioButton* oldInSub;
	QRadioButton* compareToPrev;
	QRadioButton* compareToNext;
	QRadioButton* statusSummary;
	QRadioButton* statusOptions;
	QRadioButton* statusDisabled;

	QCheckBox* encodingsCheck;
	QCheckBox* manualSyncCheck;
	QCheckBox* closeOnMatch;
	QCheckBox* hideMargin;
	QCheckBox* neverMarkIgnored;
	QCheckBox* followingCaret;
	QCheckBox* wrapAround;
	QCheckBox* noBlinking;
	QCheckBox* gotoFirstDiff;

	ColorButton* added;
	ColorButton* removed;
	ColorButton* moved;
	ColorButton* changed;
	ColorButton* addedPart;
	ColorButton* removedPart;
	ColorButton* movedPart;
	QSpinBox* partTransp;
	QSpinBox* caretTransp;
	QSpinBox* changeResembl;

	QCheckBox* enableToolbar;
	QCheckBox* setAsFirstTB;
	QCheckBox* compareTB;
	QCheckBox* compareSelTB;
	QCheckBox* clearCompareTB;
	QCheckBox* navigationTB;
	QCheckBox* compareOptsTB;
	QCheckBox* diffsFiltersTB;
	QCheckBox* navBarTB;

	void updateToolbarStates() const
	{
		const bool on = enableToolbar->isChecked();
		for (QCheckBox* box : { setAsFirstTB, compareTB, compareSelTB, clearCompareTB, navigationTB, diffsFiltersTB,
				navBarTB })
			box->setEnabled(on);
	}

	void set(UserSettings* settings) const
	{
		(settings->FirstFileIsNew ? firstNew : firstOld)->setChecked(true);
		(settings->NewFileViewId == MAIN_VIEW ? oldInSub : newInSub)->setChecked(true);
		(settings->CompareToPrev ? compareToPrev : compareToNext)->setChecked(true);

		if (settings->StatusInfo == StatusType::DIFFS_SUMMARY)
			statusSummary->setChecked(true);
		else if (settings->StatusInfo == StatusType::COMPARE_OPTIONS)
			statusOptions->setChecked(true);
		else
			statusDisabled->setChecked(true);

		encodingsCheck->setChecked(settings->EncodingsCheck);
		manualSyncCheck->setChecked(settings->ManualSyncCheck);
		closeOnMatch->setChecked(settings->PromptToCloseOnMatch);
		hideMargin->setChecked(settings->HideMargin);
		neverMarkIgnored->setChecked(settings->NeverMarkIgnored);
		followingCaret->setChecked(settings->FollowingCaret);
		wrapAround->setChecked(settings->WrapAround);
		noBlinking->setChecked(settings->NoBlinking);
		gotoFirstDiff->setChecked(settings->GotoFirstDiff);

		added->setColor(settings->colors().added);
		removed->setColor(settings->colors().removed);
		moved->setColor(settings->colors().moved);
		changed->setColor(settings->colors().changed);
		addedPart->setColor(settings->colors().added_part);
		removedPart->setColor(settings->colors().removed_part);
		movedPart->setColor(settings->colors().moved_part);

		partTransp->setValue(settings->colors().part_transparency);
		caretTransp->setValue(settings->colors().caret_line_transparency);
		changeResembl->setValue(settings->ChangedResemblPercent);

		enableToolbar->setChecked(settings->EnableToolbar);
		setAsFirstTB->setChecked(settings->SetAsFirstTB);
		compareTB->setChecked(settings->CompareTB);
		compareSelTB->setChecked(settings->CompareSelTB);
		clearCompareTB->setChecked(settings->ClearCompareTB);
		navigationTB->setChecked(settings->NavigationTB);
		compareOptsTB->setChecked(settings->CompareOptsTB);
		diffsFiltersTB->setChecked(settings->DiffsFilterTB);
		navBarTB->setChecked(settings->NavBarTB);

		updateToolbarStates();
	}

	void get(UserSettings* settings) const
	{
		settings->FirstFileIsNew	= firstNew->isChecked();
		settings->NewFileViewId		= newInSub->isChecked() ? SUB_VIEW : MAIN_VIEW;
		settings->CompareToPrev		= compareToPrev->isChecked();

		if (statusSummary->isChecked())
			settings->StatusInfo = StatusType::DIFFS_SUMMARY;
		else if (statusOptions->isChecked())
			settings->StatusInfo = StatusType::COMPARE_OPTIONS;
		else
			settings->StatusInfo = StatusType::STATUS_DISABLED;

		settings->EncodingsCheck		= encodingsCheck->isChecked();
		settings->ManualSyncCheck		= manualSyncCheck->isChecked();
		settings->PromptToCloseOnMatch	= closeOnMatch->isChecked();
		settings->HideMargin			= hideMargin->isChecked();
		settings->NeverMarkIgnored		= neverMarkIgnored->isChecked();
		settings->FollowingCaret		= followingCaret->isChecked();
		settings->WrapAround			= wrapAround->isChecked();
		settings->NoBlinking			= noBlinking->isChecked();
		settings->GotoFirstDiff			= gotoFirstDiff->isChecked();

		settings->colors().added		= added->color();
		settings->colors().removed		= removed->color();
		settings->colors().moved		= moved->color();
		settings->colors().changed		= changed->color();
		settings->colors().added_part	= addedPart->color();
		settings->colors().removed_part	= removedPart->color();
		settings->colors().moved_part	= movedPart->color();

		settings->colors().part_transparency		= partTransp->value();
		settings->colors().caret_line_transparency	= caretTransp->value();
		settings->ChangedResemblPercent				= changeResembl->value();

		settings->EnableToolbar	= enableToolbar->isChecked();
		settings->SetAsFirstTB	= setAsFirstTB->isChecked();
		settings->CompareTB		= compareTB->isChecked();
		settings->CompareSelTB	= compareSelTB->isChecked();
		settings->ClearCompareTB	= clearCompareTB->isChecked();
		settings->NavigationTB	= navigationTB->isChecked();
		settings->CompareOptsTB	= compareOptsTB->isChecked();
		settings->DiffsFilterTB	= diffsFiltersTB->isChecked();
		settings->NavBarTB		= navBarTB->isChecked();
	}
};


// the radio buttons of a group box, as one exclusive group
QGroupBox* radioGroup(const char* titleKey, std::initializer_list<QRadioButton*> buttons, QWidget* parent)
{
	auto* box = new QGroupBox(loc(titleKey), parent);
	auto* layout = new QVBoxLayout(box);
	auto* group = new QButtonGroup(box);
	for (QRadioButton* b : buttons)
	{
		b->setParent(box);
		group->addButton(b);
		layout->addWidget(b);
	}
	return box;
}

} // anonymous namespace


UINT SettingsDialog::doDialog(UserSettings* settings)
{
	std::unique_ptr<QDialog> dlg(newDialog("ComparePlusSettings", "HDR_SETTINGS"));
	auto* layout = new QVBoxLayout(dlg.get());
	auto* columns = new QHBoxLayout;
	layout->addLayout(columns);

	QWidget* w = dlg.get();
	const bool rtl = isRTLwindow();

	SettingsControls c {};

	// Main
	auto* mainBox = new QGroupBox(loc("IDC_MAIN"), w);
	auto* mainLayout = new QHBoxLayout(mainBox);
	auto* mainLeft = new QVBoxLayout;
	mainLayout->addLayout(mainLeft);

	c.firstNew = radio(loc("IDC_FIRST_NEW"), "firstNew", w);
	c.firstOld = radio(loc("IDC_FIRST_OLD"), "firstOld", w);
	mainLeft->addWidget(radioGroup("IDC_FIRST", { c.firstNew, c.firstOld }, mainBox));

	c.newInSub = radio(loc(rtl ? "IDC_NEW_IN_SUB_RTL" : "IDC_NEW_IN_SUB"), "newInSub", w);
	c.oldInSub = radio(loc(rtl ? "IDC_OLD_IN_SUB_RTL" : "IDC_OLD_IN_SUB"), "oldInSub", w);
	mainLeft->addWidget(radioGroup("IDC_FILES_POS", { c.newInSub, c.oldInSub }, mainBox));

	c.compareToPrev = radio(loc("IDC_COMPARE_TO_PREV"), "compareToPrev", w);
	c.compareToNext = radio(loc("IDC_COMPARE_TO_NEXT"), "compareToNext", w);
	mainLeft->addWidget(radioGroup("IDC_DEFAULT_COMPARE", { c.compareToPrev, c.compareToNext }, mainBox));

	c.statusSummary = radio(loc("IDC_DIFFS_SUMMARY"), "statusDiffsSummary", w);
	c.statusOptions = radio(loc("IDC_COMPARE_OPTIONS"), "statusCompareOptions", w);
	c.statusDisabled = radio(loc("IDC_STATUS_DISABLED"), "statusDisabled", w);
	mainLeft->addWidget(radioGroup("IDC_STATUS_BAR", { c.statusSummary, c.statusOptions, c.statusDisabled }, mainBox));
	mainLeft->addStretch();

	auto* misc = new QGroupBox(loc("IDC_MISC"), mainBox);
	auto* miscLayout = new QVBoxLayout(misc);
	c.encodingsCheck = checkBox("IDC_ENCODINGS_CHECK", "encodingsCheck", misc);
	c.manualSyncCheck = checkBox("IDC_MANUAL_SYNC_CHECK", "manualSyncCheck", misc);
	c.closeOnMatch = checkBox("IDC_CLOSE_ON_MATCH", "promptCloseOnMatch", misc);
	c.hideMargin = checkBox("IDC_HIDE_MARGIN", "hideMargin", misc);
	c.neverMarkIgnored = checkBox("IDC_NEVER_MARK_IGNORED", "neverMarkIgnored", misc);
	c.followingCaret = checkBox("IDC_FOLLOWING_CARET", "followingCaret", misc);
	c.wrapAround = checkBox("IDC_WRAP_AROUND", "wrapAround", misc);
	c.noBlinking = checkBox("IDC_NO_BLINKING", "noBlinking", misc);
	c.gotoFirstDiff = checkBox("IDC_GOTO_FIRST_DIFF", "gotoFirstDiff", misc);
	for (QCheckBox* box : { c.encodingsCheck, c.manualSyncCheck, c.closeOnMatch, c.hideMargin, c.neverMarkIgnored,
			c.followingCaret, c.wrapAround, c.noBlinking, c.gotoFirstDiff })
		miscLayout->addWidget(box);
	miscLayout->addStretch();
	mainLayout->addWidget(misc);
	columns->addWidget(mainBox);

	// Coloring
	auto* colors = new QGroupBox(loc("IDC_COLORS"), w);
	auto* colorsForm = new QFormLayout(colors);
	c.added = new ColorButton("addedColor", colors);
	c.removed = new ColorButton("removedColor", colors);
	c.moved = new ColorButton("movedColor", colors);
	c.changed = new ColorButton("changedColor", colors);
	c.addedPart = new ColorButton("addedPartColor", colors);
	c.removedPart = new ColorButton("removedPartColor", colors);
	c.movedPart = new ColorButton("movedPartColor", colors);
	colorsForm->addRow(loc("IDC_ADDED"), c.added);
	colorsForm->addRow(loc("IDC_REMOVED"), c.removed);
	colorsForm->addRow(loc("IDC_MOVED"), c.moved);
	colorsForm->addRow(loc("IDC_CHANGED"), c.changed);
	colorsForm->addRow(loc("IDC_ADDED_PART"), c.addedPart);
	colorsForm->addRow(loc("IDC_REMOVED_PART"), c.removedPart);
	colorsForm->addRow(loc("IDC_MOVED_PART"), c.movedPart);
	c.partTransp = spinBox("partTransparency", c_Part_transp_min, c_Part_transp_max, colors);
	c.caretTransp = spinBox("caretLineTransparency", c_Caret_line_transp_min, c_Caret_line_transp_max, colors);
	c.changeResembl = spinBox("changedResemblance", c_Change_resembl_min, c_Change_resembl_max, colors);
	colorsForm->addRow(loc("IDC_PART_TRANSP"), c.partTransp);
	colorsForm->addRow(loc("IDC_CARET_TRANSP"), c.caretTransp);
	auto* resemblLabel = new QLabel(loc("IDC_CHANGE_RESEMBL"), colors);
	resemblLabel->setWordWrap(true);
	colorsForm->addRow(resemblLabel, c.changeResembl);
	columns->addWidget(colors);

	// Toolbar
	auto* toolbar = new QGroupBox(loc("IDC_TOOLBAR"), w);
	auto* toolbarLayout = new QVBoxLayout(toolbar);
	c.enableToolbar = checkBox("IDC_ENABLE_TOOLBAR", "enableToolbar", toolbar);
	c.setAsFirstTB = checkBox("IDC_SET_AS_FIRST_TB", "setAsFirstTB", toolbar);
	c.compareTB = checkBox("IDC_COMPARE_TB", "compareTB", toolbar);
	c.compareSelTB = checkBox("IDC_COMPARE_SELECTIONS_TB", "compareSelectionsTB", toolbar);
	c.clearCompareTB = checkBox("IDC_CLEAR_COMPARE_TB", "clearCompareTB", toolbar);
	c.navigationTB = checkBox("IDC_NAVIGATION_TB", "navigationTB", toolbar);
	c.compareOptsTB = checkBox("IDC_COMPARE_OPTIONS_TB", "compareOptionsTB", toolbar);
	c.diffsFiltersTB = checkBox("IDC_DIFFS_FILTERS_TB", "diffsFiltersTB", toolbar);
	c.navBarTB = checkBox("IDC_NAV_BAR_TB", "navBarTB", toolbar);
	toolbarLayout->addWidget(c.enableToolbar);
	for (QCheckBox* box : { c.setAsFirstTB, c.compareTB, c.compareSelTB, c.clearCompareTB, c.navigationTB,
			c.compareOptsTB, c.diffsFiltersTB, c.navBarTB })
	{
		box->setContentsMargins(16, 0, 0, 0);
		toolbarLayout->addWidget(box);
	}
	toolbarLayout->addStretch();
	columns->addWidget(toolbar);

	auto* buttons = okCancel(dlg.get());
	QPushButton* reset = buttons->addButton(loc("IDDEFAULT"), QDialogButtonBox::ResetRole);
	reset->setObjectName(QStringLiteral("reset"));
	layout->addWidget(buttons);

	// upstream clamps the values it shows
	if (settings->colors().part_transparency < c_Part_transp_min)
		settings->colors().part_transparency = c_Part_transp_min;
	else if (settings->colors().part_transparency > c_Part_transp_max)
		settings->colors().part_transparency = c_Part_transp_max;

	if (settings->colors().caret_line_transparency < c_Caret_line_transp_min)
		settings->colors().caret_line_transparency = c_Caret_line_transp_min;
	else if (settings->colors().caret_line_transparency > c_Caret_line_transp_max)
		settings->colors().caret_line_transparency = c_Caret_line_transp_max;

	if (settings->ChangedResemblPercent < c_Change_resembl_min)
		settings->ChangedResemblPercent = c_Change_resembl_min;
	else if (settings->ChangedResemblPercent > c_Change_resembl_max)
		settings->ChangedResemblPercent = c_Change_resembl_max;

	c.set(settings);

	QObject::connect(c.enableToolbar, &QCheckBox::toggled, dlg.get(), [&c] { c.updateToolbarStates(); });

	QObject::connect(reset, &QPushButton::clicked, dlg.get(), [&c] {
		UserSettings defaults;

		defaults.FirstFileIsNew			= (bool) DEFAULT_FIRST_IS_NEW;
		defaults.NewFileViewId			= DEFAULT_NEW_IN_SUB_VIEW ? SUB_VIEW : MAIN_VIEW;
		defaults.CompareToPrev			= (bool) DEFAULT_COMPARE_TO_PREV;
		defaults.EncodingsCheck			= (bool) DEFAULT_ENCODINGS_CHECK;
		defaults.ManualSyncCheck		= (bool) DEFAULT_MANUAL_SYNC_CHECK;
		defaults.PromptToCloseOnMatch	= (bool) DEFAULT_PROMPT_CLOSE_ON_MATCH;
		defaults.HideMargin				= (bool) DEFAULT_HIDE_MARGIN;
		defaults.NeverMarkIgnored		= (bool) DEFAULT_NEVER_MARK_IGNORED;
		defaults.FollowingCaret			= (bool) DEFAULT_FOLLOWING_CARET;
		defaults.WrapAround				= (bool) DEFAULT_WRAP_AROUND;
		defaults.NoBlinking				= (bool) DEFAULT_NO_BLINKING;
		defaults.GotoFirstDiff			= (bool) DEFAULT_GOTO_FIRST_DIFF;
		defaults.StatusInfo				= static_cast<StatusType>(DEFAULT_STATUS_INFO);

		if (isDarkMode())
		{
			defaults.useDarkColors();
			defaults.colors().added						= DEFAULT_ADDED_COLOR_DARK;
			defaults.colors().removed					= DEFAULT_REMOVED_COLOR_DARK;
			defaults.colors().moved						= DEFAULT_MOVED_COLOR_DARK;
			defaults.colors().changed					= DEFAULT_CHANGED_COLOR_DARK;
			defaults.colors().added_part				= DEFAULT_PART_COLOR_DARK;
			defaults.colors().removed_part				= DEFAULT_PART_COLOR_DARK;
			defaults.colors().moved_part				= DEFAULT_MOVED_PART_COLOR_DARK;
			defaults.colors().part_transparency			= DEFAULT_PART_TRANSP_DARK;
			defaults.colors().caret_line_transparency	= DEFAULT_CARET_LINE_TRANSP_DARK;
		}
		else
		{
			defaults.useLightColors();
			defaults.colors().added						= DEFAULT_ADDED_COLOR;
			defaults.colors().removed					= DEFAULT_REMOVED_COLOR;
			defaults.colors().moved						= DEFAULT_MOVED_COLOR;
			defaults.colors().changed					= DEFAULT_CHANGED_COLOR;
			defaults.colors().added_part				= DEFAULT_PART_COLOR;
			defaults.colors().removed_part				= DEFAULT_PART_COLOR;
			defaults.colors().moved_part				= DEFAULT_MOVED_PART_COLOR;
			defaults.colors().part_transparency			= DEFAULT_PART_TRANSP;
			defaults.colors().caret_line_transparency	= DEFAULT_CARET_LINE_TRANSP;
		}

		defaults.ChangedResemblPercent = DEFAULT_CHANGED_RESEMBLANCE;

		defaults.EnableToolbar	= (bool) DEFAULT_ENABLE_TOOLBAR_TB;
		defaults.SetAsFirstTB	= (bool) DEFAULT_SET_AS_FIRST_TB;
		defaults.CompareTB		= (bool) DEFAULT_COMPARE_TB;
		defaults.CompareSelTB	= (bool) DEFAULT_COMPARE_SEL_TB;
		defaults.ClearCompareTB	= (bool) DEFAULT_CLEAR_COMPARE_TB;
		defaults.NavigationTB	= (bool) DEFAULT_NAVIGATION_TB;
		defaults.CompareOptsTB	= (bool) DEFAULT_COMPARE_OPTS_TB;
		defaults.DiffsFilterTB	= (bool) DEFAULT_DIFFS_FILTER_TB;
		defaults.NavBarTB		= (bool) DEFAULT_NAV_BAR_TB;

		c.set(&defaults);
	});

	QObject::connect(buttons, &QDialogButtonBox::accepted, dlg.get(), [&] {
		c.get(settings);
		settings->markAsDirty();
		dlg->accept();
	});

	return dlg->exec() == QDialog::Accepted ? IDOK : IDCANCEL;
}


// --- Git Diff since Commit ---

UINT GitCommitDialog::doDialog(std::string& commit)
{
	std::unique_ptr<QDialog> dlg(newDialog("ComparePlusGitCommit", "HDR_GIT_COMMIT"));
	auto* layout = new QVBoxLayout(dlg.get());

	auto* label = new QLabel(loc("IDC_GIT_COMMIT_MSG"), dlg.get());
	layout->addWidget(label);

	auto* edit = new QLineEdit(dlg.get());
	edit->setObjectName(QStringLiteral("commit"));
	edit->setMinimumWidth(300);
	layout->addWidget(edit);

	auto* buttons = okCancel(dlg.get());
	layout->addWidget(buttons);

	UINT res = IDCANCEL;

	QObject::connect(buttons, &QDialogButtonBox::accepted, dlg.get(), [&] {
		const QString txt = edit->text().trimmed();

		if (!txt.isEmpty())
		{
			commit = txt.toStdString();
			res = IDOK;
		}

		dlg->accept();
	});

	dlg->exec();

	return res;
}


// --- About ---

UINT AboutDialog::doDialog()
{
	nplx::showAbout(NPLX_PORT_INFO, std::string("Compares two files side by side. Based on the Compare plugin by Ty Landercasper and Jean-S\u00e9bastien Leroy.\ngit version: ") + (_libGit2Ver.empty() ? std::string("not found") : nplx::narrow(_libGit2Ver)) + "\nSQLite3 version: " + (_sqlite3Ver.empty() ? std::string("not found") : nplx::narrow(_sqlite3Ver)));
	return IDOK;
}
