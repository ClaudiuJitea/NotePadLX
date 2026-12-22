// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or at your option
// any later version. See the file LICENSE.

// NPLX: replaces upstream's WindowsScintillaCommon.h: the standard and Scintilla includes, and the helper functions
// which are used throughout Columns++, with Qt in place of the Win32 API.

// NPLX: the lists of languages and locales of the Sort and Timestamps dialogs, from Qt's locale data

#pragma once

#include <map>

#include <QLocale>

#include "Form.h"

inline QString localeName(const QLocale& locale) {
    const QString name = locale.name(QLocale::TagSeparator::Dash);
    return name == "C" || name.isEmpty() ? QString("en-US") : name;
}

// The locale of a name as "en-US"; an empty name is the user's locale
inline QLocale toLocale(const std::wstring& name) { return name.empty() ? QLocale::system() : QLocale(qs(name)); }

class LocaleChooser {

    QMap<QString, QMap<QString, QString>> locales;  // language, name of the locale, territory

    void fillNames(const QString& selected) {
        name->clear();
        const auto& names = locales[language->currentText()];
        for (auto i = names.begin(); i != names.end(); ++i) name->addItem(i.key() + "  -  " + i.value(), i.key());
        name->setCurrentIndex(std::max(0, name->findData(selected)));
    }

public:

    QComboBox *language, *name;

    LocaleChooser(Form& form, QBoxLayout* in, const std::wstring& initial, const char* languageText, const char* localeText) {
        for (const QLocale& l : QLocale::matchingLocales(QLocale::AnyLanguage, QLocale::AnyScript, QLocale::AnyTerritory))
            if (l.language() != QLocale::C) locales[QLocale::languageToString(l.language())][localeName(l)] = QLocale::territoryToString(l.territory());
        const QString current = localeName(toLocale(initial));
        QHBoxLayout* r = form.row(in);
        language = form.add(r, "language", new QComboBox(&form), languageText);
        r = form.row(in);
        name = form.add(r, "locale", new QComboBox(&form), localeText);
        for (QComboBox* c : { language, name }) {
            c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            c->setMinimumContentsLength(24);
        }
        language->addItems(locales.keys());
        language->setCurrentText(QLocale::languageToString(QLocale(current).language()));
        fillNames(current);
        QObject::connect(language, &QComboBox::currentIndexChanged, &form, [this] { fillNames(localeName(QLocale::system())); });
    }

    std::wstring selected() const { return ws(name->currentData().toString()); }

};
