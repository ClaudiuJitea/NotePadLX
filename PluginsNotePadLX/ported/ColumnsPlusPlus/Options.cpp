// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or at your option
// any later version. See the file LICENSE.

// NPLX: replaces upstream's WindowsScintillaCommon.h: the standard and Scintilla includes, and the helper functions
// which are used throughout Columns++, with Qt in place of the Win32 API.

#include "ColumnsPlusPlus.h"

#include <QAction>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QRadioButton>
#include <QSpinBox>
#include <QVBoxLayout>


void ColumnsPlusPlusData::showOptionsDialog() {

    QDialog dialog(mainWindow());
    dialog.setObjectName("ColumnsPlusPlusOptions");
    dialog.setWindowTitle("Columns++ Options");
    auto* layout = new QVBoxLayout(&dialog);

    auto addCheck = [&](QBoxLayout* to, const char* name, const char* text, bool checked) {
        auto* c = new QCheckBox(text, &dialog);
        c->setObjectName(name);
        c->setChecked(checked);
        to->addWidget(c);
        return c;
    };
    struct Spin { QLabel* label; QSpinBox* spin; };
    auto addSpin = [&](QBoxLayout* to, const char* name, const char* text, int low, int high, int value) {
        auto* spin = new QSpinBox(&dialog);
        spin->setObjectName(name);
        spin->setRange(low, high);
        spin->setValue(value);
        auto* label = new QLabel(text, &dialog);
        label->setBuddy(spin);
        to->addWidget(label);
        to->addWidget(spin);
        return Spin{ label, spin };
    };

    auto* menubar = addCheck(layout, "menuBar"        , "Show &Columns++ on the main menu bar.", showOnMenuBar);
    auto* stays   = addCheck(layout, "replaceStaysPut", "Replace: &Don't move to the following occurrence.", replaceStaysPut);
    auto* row = new QHBoxLayout;
    layout->addLayout(row);
    auto progress = addSpin(row, "elasticProgress", "Show &Elastic tabstops progress dialog when seconds remaining exceeds about:", 1, 20, elasticProgressTime);

    auto* extendBox = new QGroupBox("Automatically extend selections to form rectangles", &dialog);
    auto* extendLayout = new QVBoxLayout(extendBox);
    auto* extendSingle = addCheck(extendLayout, "extendSingleLine", "&Selections on one line extend downward to the last line.", extendSingleLine);
    auto* extendRows   = addCheck(extendLayout, "extendFullLines" , "&Full row selections are replaced by the enclosing rectangle.", extendFullLines);
    auto* extendZero   = addCheck(extendLayout, "extendZeroWidth" , "&Zero-width selections extend to the right to the end of the longest line.", extendZeroWidth);
    layout->addWidget(extendBox);

    auto* indicatorBox = new QGroupBox("Custom style for Search in indicated region", &dialog);
    auto* indicatorLayout = new QVBoxLayout(indicatorBox);
    auto* enable = addCheck(indicatorLayout, "indicatorEnabled", "Enable custom st&yle", searchData.enableCustomIndicator);
    row = new QHBoxLayout;
    indicatorLayout->addLayout(row);
    const Spin colors[] = {
        addSpin(row, "indicatorAlpha", "&Alpha:", 0, 255, searchData.customAlpha),
        addSpin(row, "indicatorRed"  , "&Red:"  , 0, 255, 255 & searchData.customColor),
        addSpin(row, "indicatorGreen", "&Green:", 0, 255, 255 & (searchData.customColor >> 8)),
        addSpin(row, "indicatorBlue" , "&Blue:" , 0, 255, 255 & (searchData.customColor >> 16)) };
    row = new QHBoxLayout;
    indicatorLayout->addLayout(row);
    auto* force = addCheck(row, "indicatorOverride", "&Override NotePadLX indicator allocation", searchData.forceUserIndicator);
    row->addStretch();
    auto number = addSpin(row, "indicatorNumber", "&Indicator number:", 9, 20, searchData.customIndicator);
    layout->addWidget(indicatorBox);

    auto enableControls = [&] {
        const bool usable = !searchData.dialog;
        const bool on     = enable->isChecked();
        const bool own    = force->isChecked() || !searchData.allocatedIndicator;
        enable->setEnabled(usable);
        for (const Spin& s : colors) { s.label->setEnabled(usable && on); s.spin->setEnabled(usable && on); }
        force->setEnabled(usable && on && searchData.allocatedIndicator);
        number.label->setEnabled(usable && on && own);
        number.spin ->setEnabled(usable && on && own);
        number.spin->setValue(own ? searchData.userIndicator : searchData.allocatedIndicator);
    };
    enableControls();
    QObject::connect(enable, &QCheckBox::clicked, &dialog, enableControls);
    QObject::connect(force , &QCheckBox::clicked, &dialog, enableControls);

    auto* updateBox = new QGroupBox("Check for updates of the original and show a notification at the bottom of the Columns++ menu", &dialog);
    auto* updateLayout = new QHBoxLayout(updateBox);
    auto addRadio = [&](const char* name, const char* text, bool checked) {
        auto* r = new QRadioButton(text, updateBox);
        r->setObjectName(name);
        r->setChecked(checked);
        updateLayout->addWidget(r);
        return r;
    };
    auto* updateAny    = addRadio("updateAny"   , "S&how for any new release"     , updateInfo.check == UpdateInformation::NotifyAny);
    auto* updateStable = addRadio("updateStable", "Sho&w for stable releases only", updateInfo.check == UpdateInformation::NotifyStable);
    addRadio("updateNone", "Do &not check", updateInfo.check == UpdateInformation::DoNotCheck);
    layout->addWidget(updateBox);

    layout->addWidget(dialogButtons(&dialog, "options", {}));

    if (dialog.exec() != QDialog::Accepted) return;

    if (enable->isChecked()) {
        const bool override = force->isChecked();
        const int indicatorColor = colors[1].spin->value() | (colors[2].spin->value() << 8) | (colors[3].spin->value() << 16);
        if (!searchData.dialog) {
            searchData.forceUserIndicator = override;
            if (!searchData.allocatedIndicator || override) searchData.userIndicator = number.spin->value();
            searchData.customIndicator = !searchData.allocatedIndicator || override ? searchData.userIndicator : searchData.allocatedIndicator;
        }
        if (searchData.customAlpha != colors[0].spin->value() || searchData.customColor != indicatorColor) {
            searchData.customAlpha = colors[0].spin->value();
            searchData.customColor = indicatorColor;
            sci.IndicSetStyle(searchData.customIndicator, Scintilla::IndicatorStyle::FullBox);
            sci.IndicSetFore (searchData.customIndicator, searchData.customColor);
            sci.IndicSetAlpha(searchData.customIndicator, static_cast<Scintilla::Alpha>(searchData.customAlpha));
            sci.IndicSetUnder(searchData.customIndicator, true);
        }
        if (!searchData.enableCustomIndicator) {
            searchData.enableCustomIndicator = true;
            if (!searchData.dialog) {
                searchData.indicator = searchData.customIndicator;
                searchData.autoClear = true;
            }
        }
        else if (searchData.indicator < 21 && !searchData.dialog) searchData.indicator = searchData.customIndicator;
    }
    else {
        searchData.enableCustomIndicator = false;
        if (searchData.indicator < 21 && !searchData.dialog) {
            searchData.indicator = 31;
            searchData.autoClear = false;
        }
    }
    elasticProgressTime = progress.spin->value();
    replaceStaysPut     = stays->isChecked();
    extendSingleLine    = extendSingle->isChecked();
    extendFullLines     = extendRows->isChecked();
    extendZeroWidth     = extendZero->isChecked();
    updateInfo.check    = updateAny->isChecked() ? UpdateInformation::NotifyAny : updateStable->isChecked() ? UpdateInformation::NotifyStable
                                                                                                             : UpdateInformation::DoNotCheck;
    if (showOnMenuBar != menubar->isChecked()) {
        if (showOnMenuBar ^= true) moveMenuToMenuBar();
        else                       takeMenuOffMenuBar();
    }

}


// The plugin's own menu, in the Plugins menu or on the menu bar

QMenu* ColumnsPlusPlusData::pluginMenu() {
    auto* plugins = reinterpret_cast<QMenu*>   (SendMessage(nppData._nppHandle, NPPM_GETMENUHANDLE, NPPPLUGINMENU, 0));
    auto* bar     = reinterpret_cast<QMenuBar*>(SendMessage(nppData._nppHandle, NPPM_GETMENUHANDLE, NPPMAINMENU  , 0));
    if (plugins) for (QAction* a : plugins->actions()) if (a->menu() && a->text() == "Columns++") return a->menu();
    if (bar    ) for (QAction* a : bar    ->actions()) if (a->menu() && a->text() == "Columns++") return a->menu();
    return nullptr;
}

void ColumnsPlusPlusData::moveMenuToMenuBar() {
    auto* plugins = reinterpret_cast<QMenu*>   (SendMessage(nppData._nppHandle, NPPM_GETMENUHANDLE, NPPPLUGINMENU, 0));
    auto* bar     = reinterpret_cast<QMenuBar*>(SendMessage(nppData._nppHandle, NPPM_GETMENUHANDLE, NPPMAINMENU  , 0));
    QMenu* menu   = pluginMenu();
    if (!plugins || !bar || !menu) return;
    plugins->removeAction(menu->menuAction());
    bar->insertAction(plugins->menuAction(), menu->menuAction());
}

void ColumnsPlusPlusData::takeMenuOffMenuBar() {
    auto* plugins = reinterpret_cast<QMenu*>   (SendMessage(nppData._nppHandle, NPPM_GETMENUHANDLE, NPPPLUGINMENU, 0));
    auto* bar     = reinterpret_cast<QMenuBar*>(SendMessage(nppData._nppHandle, NPPM_GETMENUHANDLE, NPPMAINMENU  , 0));
    QMenu* menu   = pluginMenu();
    if (!plugins || !bar || !menu) return;
    bar->removeAction(menu->menuAction());
    plugins->insertAction(plugins->actions().value(0), menu->menuAction());
}
