// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or at your option
// any later version. See the file LICENSE.

// NPLX: replaces upstream's WindowsScintillaCommon.h: the standard and Scintilla includes, and the helper functions
// which are used throughout Columns++, with Qt in place of the Win32 API.

// NPLX: a small builder for the plugin's dialogs, which upstream has as Win32 dialog templates

#pragma once

#include <initializer_list>

#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>

#include "Common.h"

class Form : public QDialog {

public:

    QVBoxLayout* top;

    Form(const char* objectName, const QString& title, QWidget* parent = nullptr) : QDialog(parent ? parent : mainWindow()), top(new QVBoxLayout(this)) {
        setObjectName(QString::fromLatin1(objectName));
        setWindowTitle(title);
    }

    QHBoxLayout* row(QBoxLayout* in = nullptr) {
        auto* r = new QHBoxLayout;
        (in ? in : top)->addLayout(r);
        return r;
    }

    QVBoxLayout* group(const char* title, QBoxLayout* in = nullptr) {
        auto* g = new QGroupBox(QString::fromUtf8(title), this);
        (in ? in : top)->addWidget(g);
        return new QVBoxLayout(g);
    }

    QLabel* label(QBoxLayout* in, const QString& text, const char* objectName = "") {
        auto* l = new QLabel(text, this);
        l->setObjectName(QString::fromLatin1(objectName));
        l->setTextFormat(Qt::PlainText);
        in->addWidget(l);
        return l;
    }

    template<class W> W* add(QBoxLayout* in, const char* objectName, W* widget, const char* labelText = nullptr) {
        widget->setObjectName(QString::fromLatin1(objectName));
        if (labelText) label(in, QString::fromUtf8(labelText))->setTextFormat(Qt::AutoText), qobject_cast<QLabel*>(in->itemAt(in->count() - 1)->widget())->setBuddy(widget);
        in->addWidget(widget);
        return widget;
    }

    QCheckBox* check(QBoxLayout* in, const char* objectName, const char* text, bool checked) {
        auto* c = add(in, objectName, new QCheckBox(QString::fromUtf8(text), this));
        c->setChecked(checked);
        return c;
    }

    QSpinBox* spin(QBoxLayout* in, const char* objectName, const char* text, int low, int high, int value) {
        auto* s = new QSpinBox(this);
        s->setRange(low, high);
        s->setValue(value);
        return add(in, objectName, s, text);
    }

    QLineEdit* edit(QBoxLayout* in, const char* objectName, const char* text, const std::wstring& value) {
        return add(in, objectName, new QLineEdit(qs(value), this), text);
    }

    QComboBox* history(QBoxLayout* in, const char* objectName, const char* text, const std::vector<std::wstring>& entries) {
        return add(in, objectName, newHistoryCombo(this, objectName, entries), text);
    }

    QPushButton* button(QBoxLayout* in, const char* objectName, const char* text, std::function<void()> clicked) {
        auto* b = add(in, objectName, new QPushButton(QString::fromUtf8(text), this));
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, clicked);
        return b;
    }

    struct Choice { const char* objectName; const char* text; };

    // the id of each button is its place in the list
    QButtonGroup* radios(QBoxLayout* in, std::initializer_list<Choice> choices, int current) {
        auto* g = new QButtonGroup(this);
        int id = 0;
        for (const Choice& c : choices) g->addButton(add(in, c.objectName, new QRadioButton(QString::fromUtf8(c.text), this)), id++);
        if (auto* b = g->button(current)) b->setChecked(true);
        return g;
    }

    // adds the buttons and shows the dialog; true if it was accepted
    bool run(const char* helpAnchor, std::function<bool()> accept = {}) {
        top->addWidget(dialogButtons(this, helpAnchor, std::move(accept)));
        return exec() == QDialog::Accepted;
    }

};
