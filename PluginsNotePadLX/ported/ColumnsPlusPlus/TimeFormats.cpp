// This file is part of Columns++ for Notepad++.
// Copyright 2023 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "ColumnsPlusPlus.h"
#include "Form.h"


void ColumnsPlusPlusData::showTimeFormatsDialog() {

    Form form("ColumnsPlusPlusTimeFormats", "Time formats");
    auto* scalar = form.radios(form.row(form.group("Time units: numbers with no colons represent")),
        { { "days", "&Days" }, { "hours", "&Hours" }, { "minutes", "&Minutes" }, { "seconds", "&Seconds" } }, std::clamp(timeScalarUnit, 0, 3));

    auto* partial = new QButtonGroup(&form);
    static const char* const partials[4][2] = { { "d&ays:hours"    , "days:hours:minutes"    }, { "h&ours:minutes"   , "days:hours:minutes"    },
                                                { "hours:m&inutes", "hours:minutes:seconds" }, { "minutes:s&econds", "hours:minutes:seconds" } };
    auto* grid = new QGridLayout;
    form.group("Numbers with one or two colons represent")->addLayout(grid);
    for (int i = 0; i < 4; ++i) {
        auto* b = new QRadioButton(partials[i][0], &form);
        b->setObjectName(QString("partial%1").arg(i));
        b->setChecked(i == std::clamp(timePartialRule, 0, 3));
        partial->addButton(b, i);
        grid->addWidget(b, i, 0);
        grid->addWidget(new QLabel(partials[i][1], &form), i, 1);
    }

    static const char* const segments[4] = { "&1 segment", "&2 segments", "&3 segments", "&4 segments" };
    QCheckBox* enable[4];
    QLabel* describe[4];
    grid = new QGridLayout;
    form.group("Results of calculations can use these formats for times")->addLayout(grid);
    for (int i = 0; i < 4; ++i) {
        enable[i] = new QCheckBox(segments[i], &form);
        enable[i]->setObjectName(QString("enable%1").arg(i));
        enable[i]->setChecked(timeFormatEnable & (1 << i));
        describe[i] = new QLabel("days:hours:minutes:seconds", &form);
        describe[i]->setObjectName(QString("label%1").arg(i));
        grid->addWidget(enable  [i], i, 0);
        grid->addWidget(describe[i], i, 1);
    }

    auto update = [&] {
        static const char* const one[4] = { "days", "hours", "minutes", "seconds" };
        static const char* const two[4] = { "days:hours", "hours:minutes", "hours:minutes", "minutes:seconds" };
        describe[0]->setText(one[std::max(0, scalar ->checkedId())]);
        describe[1]->setText(two[std::max(0, partial->checkedId())]);
        describe[2]->setText(partials[std::max(0, partial->checkedId())][1]);
    };
    update();
    QObject::connect(scalar , &QButtonGroup::idClicked, &form, update);
    QObject::connect(partial, &QButtonGroup::idClicked, &form, update);

    if (!form.run("timeformats")) return;
    timeScalarUnit   = scalar ->checkedId();
    timePartialRule  = partial->checkedId();
    timeFormatEnable = 0;
    for (int i = 0; i < 4; ++i) if (enable[i]->isChecked()) timeFormatEnable |= 1 << i;

}
