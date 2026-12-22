// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or at your option
// any later version. See the file LICENSE.

// NPLX: replaces upstream's WindowsScintillaCommon.h: the standard and Scintilla includes, and the helper functions
// which are used throughout Columns++, with Qt in place of the Win32 API.

#include "ColumnsPlusPlus.h"

#include <dlfcn.h>

#include <QAbstractSpinBox>
#include <QApplication>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

namespace {

// 0x80-0x9F of windows-1252; the other bytes are the Unicode characters of the same number
constexpr wchar_t cp1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178 };

}

std::string fromWide(std::wstring_view s, unsigned int codepage) {
    if (codepage == CP_UTF8) return QString::fromWCharArray(s.data(), static_cast<qsizetype>(s.length())).toStdString();
    std::string r;
    r.reserve(s.length());
    for (wchar_t c : s) {
        if (c < 0x80 || (c >= 0xA0 && c <= 0xFF)) r += static_cast<char>(c);
        else {
            const wchar_t* p = std::find(cp1252, cp1252 + 32, c);
            r += p == cp1252 + 32 ? '?' : static_cast<char>(0x80 + (p - cp1252));
        }
    }
    return r;
}

std::wstring toWide(std::string_view s, unsigned int codepage) {
    if (codepage == CP_UTF8) return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.length())).toStdWString();
    std::wstring r;
    r.reserve(s.length());
    for (unsigned char c : s) r += c >= 0x80 && c < 0xA0 ? cp1252[c - 0x80] : static_cast<wchar_t>(c);
    return r;
}

std::wstring lowerCase(const std::wstring& s) { return ws(qs(s).toLower()); }

int compareIgnoreCase(const std::wstring& a, const std::wstring& b) { return qs(a).compare(qs(b), Qt::CaseInsensitive); }


QWidget* mainWindow() {
    if (QWidget* w = QApplication::activeModalWidget()) return w;
    auto* npp = static_cast<QWidget*>(nplx::host().data()._nppHandle);
    return npp ? npp->window() : nullptr;
}

void showBalloonTip(QWidget* control, const std::wstring& text) {
    QWidget* target = control;
    if (auto* combo = qobject_cast<QComboBox*>(control)) if (combo->lineEdit()) target = combo->lineEdit();
    target->setFocus();
    if (auto* edit = qobject_cast<QLineEdit*>(target)) edit->selectAll();
    else if (auto* spin = qobject_cast<QAbstractSpinBox*>(target)) spin->selectAll();
    control->window()->setProperty("message", qs(text));  // for assistive tools and tests
    QToolTip::showText(target->mapToGlobal(QPoint(0, target->height())), qs(text).toHtmlEscaped().replace("\n", "<br>"), target, QRect(), 10000);
}

void fillComboHistory(QComboBox* combo, const std::vector<std::wstring>& history) {
    const QSignalBlocker blocker(combo);
    combo->clear();
    for (auto i = history.rbegin(); i != history.rend(); ++i) combo->addItem(qs(*i));
    if (!history.empty()) combo->setCurrentIndex(0);
}

std::wstring updateComboHistory(QComboBox* combo, std::vector<std::wstring>& history) {
    const std::wstring s = ws(combo->currentText());
    if (history.empty() || history.back() != s) {
        auto existing = std::find(history.begin(), history.end(), s);
        if (existing != history.end()) history.erase(existing);
        history.push_back(s);
        fillComboHistory(combo, history);
    }
    return s;
}

QComboBox* newHistoryCombo(QWidget* parent, const char* objectName, const std::vector<std::wstring>& history) {
    auto* combo = new QComboBox(parent);
    combo->setObjectName(QString::fromLatin1(objectName));
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->setCompleter(nullptr);
    combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    combo->setMinimumContentsLength(30);
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    fillComboHistory(combo, history);
    return combo;
}

void showError(QWidget* parent, const std::wstring& text, const char* title) {
    QMessageBox box(QMessageBox::Critical, qs(title), qs(text), QMessageBox::Ok, parent ? parent : mainWindow());
    box.setObjectName("ColumnsPlusPlusMessage");
    box.setTextFormat(Qt::PlainText);
    box.exec();
}

bool askOkCancel(QWidget* parent, const std::wstring& text, const char* title) {
    QMessageBox box(QMessageBox::Warning, qs(title), qs(text), QMessageBox::Ok | QMessageBox::Cancel, parent ? parent : mainWindow());
    box.setObjectName("ColumnsPlusPlusQuestion");
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::Cancel);
    return box.exec() == QMessageBox::Ok;
}

QString portFile(const char* name) {
    Dl_info info;
    if (!dladdr(reinterpret_cast<const void*>(&portFile), &info) || !info.dli_fname) return QString();
    const QFileInfo file(QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath() + '/' + name);
    return file.exists() ? file.absoluteFilePath() : QString();
}

void showHelp(const char* anchor) {
    const QString path = portFile("help.htm");
    if (path.isEmpty()) return showError(nullptr, L"The help file, help.htm, was not found beside the plugin.");
    QUrl url = QUrl::fromLocalFile(path);
    if (anchor && *anchor) url.setFragment(QString::fromLatin1(anchor));
    nplx::openUrl(url.toString(QUrl::FullyEncoded).toStdString());
}

QDialogButtonBox* dialogButtons(QDialog* dialog, const char* helpAnchor, std::function<bool()> accept) {
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Help, dialog);
    QObject::connect(box, &QDialogButtonBox::accepted, dialog, [dialog, accept] { if (!accept || accept()) dialog->accept(); });
    QObject::connect(box, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    const std::string anchor = helpAnchor;
    QObject::connect(box, &QDialogButtonBox::helpRequested, dialog, [anchor] { showHelp(anchor.c_str()); });
    return box;
}


bool progressDialog(const char* objectName, const QString& title, const std::function<bool(long long&, long long&)>& step) {
    QDialog dialog(mainWindow());
    dialog.setObjectName(QString::fromLatin1(objectName));
    dialog.setWindowTitle(title);
    auto* layout = new QVBoxLayout(&dialog);
    auto* bar = new QProgressBar(&dialog);
    bar->setRange(0, 1000);
    bar->setMinimumWidth(360);
    layout->addWidget(bar);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QTimer timer;
    std::exception_ptr failure;
    QObject::connect(&timer, &QTimer::timeout, &dialog, [&] {
        const auto before = GetTickCount64();
        long long position = 0, maximum = 0;
        try {
            while (step(position, maximum)) {
                if (GetTickCount64() - before > 20) {
                    bar->setValue(maximum > 0 ? static_cast<int>(std::clamp(1000.0 * static_cast<double>(position) / static_cast<double>(maximum), 0.0, 1000.0)) : 0);
                    return;
                }
            }
        }
        catch (...) { failure = std::current_exception(); }
        timer.stop();
        dialog.accept();
    });
    timer.start(0);
    const bool cancelled = dialog.exec() != QDialog::Accepted;
    timer.stop();
    if (failure) std::rethrow_exception(failure);
    return cancelled;
}
