// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or at your option
// any later version. See the file LICENSE.

// NPLX: replaces upstream's WindowsScintillaCommon.h: the standard and Scintilla includes, and the helper functions
// which are used throughout Columns++, with Qt in place of the Win32 API.

// NPLX: the Help/About dialog and the check for new releases of the original (upstream's About.cpp and Update.cpp)

#include "ColumnsPlusPlus.h"

#include <QAction>
#include <QCommandLinkButton>
#include <QDialogButtonBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

namespace {

constexpr long long minimumGitHubPollingInterval = 12 * 60 * 60;  // in seconds, minimum time between fetching release information from GitHub

// NPLX: seconds since 1601, as upstream's configuration file has them
long long getTimestamp() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() + 11644473600LL;
}

int parseVersionTag(const QString& tag) {
    static const QRegularExpression version("^v?(\\d+)(?:\\.(\\d+)(?:\\.(\\d+)(?:\\.(\\d+))?)?)?(?:-(.*))?$");
    const auto m = version.match(tag);
    if (!m.hasMatch()) return 0;
    return ((m.captured(1).toInt() * 100 + m.captured(2).toInt()) * 100 + m.captured(3).toInt()) * 100 + m.captured(4).toInt();
}

QString versionText(int v) {
    QString s = QString("%1.%2").arg(v / 1000000).arg(v / 10000 % 100);
    if (v % 10000) s += QString(".%1").arg(v / 100 % 100);
    if (v % 100  ) s += QString(".%1").arg(v % 100);
    return s;
}

void updateMenuToNotify(ColumnsPlusPlusData& data) {
    const UpdateInformation& u = data.updateInfo;
    const bool available = (u.check == UpdateInformation::NotifyAny    && u.newestVersion > u.thisVersion)
                        || (u.check == UpdateInformation::NotifyStable && u.stableVersion > u.thisVersion);
    if (QMenu* menu = data.pluginMenu())
        for (QAction* a : menu->actions())
            if (a->text().startsWith("Help/About...")) a->setText(available ? "Help/About... | Update Available" : "Help/About...");
}

void parseReleaseData(UpdateInformation& updateInfo, const QByteArray& reply) {
    const QJsonDocument releases = QJsonDocument::fromJson(reply);
    if (!releases.isArray()) return;
    updateInfo.newestVersion = updateInfo.stableVersion = 0;
    updateInfo.newestURL     = updateInfo.stableURL     = "";
    for (const QJsonValue& value : releases.array()) {
        const QJsonObject r = value.toObject();
        const QString url = r["html_url"].toString();
        if (!r["tag_name"].isString() || !r["prerelease"].isBool() || !r["draft"].isBool() || r["draft"].toBool()
            || !url.startsWith("https://github.com/")) continue;
        const int v = parseVersionTag(r["tag_name"].toString());
        if (updateInfo.newestVersion < v) {
            updateInfo.newestVersion = v;
            updateInfo.newestURL     = url.toStdString();
        }
        if (!r["prerelease"].toBool() && updateInfo.stableVersion < v) {
            updateInfo.stableVersion = v;
            updateInfo.stableURL     = url.toStdString();
        }
    }
    updateInfo.timestamp = getTimestamp();
}

}


// Without a dialog, this is the check at the start of NotePadLX, made only if it was turned on in the options.

void ColumnsPlusPlusData::getReleases(QDialog* dialogToNotify) {
    updateInfo.thisVersion = parseVersionTag(NPLX_PORT_VERSION);
    if (!dialogToNotify) {
        if (updateInfo.check == UpdateInformation::DoNotCheck) return;
        if (getTimestamp() - updateInfo.timestamp < minimumGitHubPollingInterval) return updateMenuToNotify(*this);
    }
    static QNetworkAccessManager* network = new QNetworkAccessManager(static_cast<QWidget*>(nppData._nppHandle));
    QNetworkRequest request(QUrl("https://api.github.com/repos/Coises/ColumnsPlusPlus/releases"));
    request.setHeader(QNetworkRequest::UserAgentHeader, "ColumnsPlusPlus-UpdateCheck");
    request.setTransferTimeout(20000);
    QNetworkReply* reply = network->get(request);
    const QPointer<QDialog> dialog(dialogToNotify);
    const bool interactive = dialogToNotify;
    if (dialog) QObject::connect(dialog, &QDialog::rejected, reply, &QNetworkReply::abort);
    QObject::connect(reply, &QNetworkReply::finished, network, [this, reply, dialog, interactive] {
        reply->deleteLater();
        const bool ok = reply->error() == QNetworkReply::NoError;
        if (ok) parseReleaseData(updateInfo, reply->readAll());
        updateMenuToNotify(*this);
        if (!interactive || !dialog || reply->error() == QNetworkReply::OperationCanceledError) return;
        if (ok) dialog->accept();
        else if (auto* label = dialog->findChild<QLabel*>()) label->setText("The releases could not be read from GitHub:\n" + reply->errorString());
    });
}


void ColumnsPlusPlusData::showAboutDialog() {

    QDialog dialog(mainWindow());
    dialog.setObjectName("ColumnsPlusPlusHelpAbout");
    dialog.setWindowTitle("Columns++ Help/About");
    auto* layout = new QVBoxLayout(&dialog);
    auto* text = new QLabel("Features for working with text and data arranged in columns.\nThis is version " NPLX_PORT_VERSION ".", &dialog);
    text->setAlignment(Qt::AlignCenter);
    layout->addWidget(text);

    auto add = [&](const char* name, const QString& caption, const QString& note) {
        auto* b = new QCommandLinkButton(caption, note, &dialog);
        b->setObjectName(name);
        b->setIcon(QIcon());
        layout->addWidget(b);
        return b;
    };
    QObject::connect(add("help", "&Help", "Open user documentation."), &QPushButton::clicked, &dialog, [&] {
        showHelp("");
        dialog.accept();
    });
    QObject::connect(add("about", "&About", "Show the version, the credits and the pages of the port and of the original."), &QPushButton::clicked, &dialog, [&] {
        nplx::showAbout(NPLX_PORT_INFO, "GPL v3 or later; the regular expression and Unicode parts are under the MIT license.\n"
                                        "Includes Boost.Regex, the C++ Mathematical Expression Toolkit Library (ExprTk) and Unicode data.", &dialog);
    });
    QObject::connect(add("more", "&More about Columns++", "Show the change log and the license."), &QPushButton::clicked, &dialog, [&] {
        dialog.accept();
        nplx::post([] {
            for (const char* name : { "LICENSE", "CHANGELOG.md" }) {
                const std::string path = portFile(name).toStdString();
                if (path.empty() || !nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()))) continue;
                if (!nplx::host().sci(SCI_GETREADONLY)) nplx::host().npp(NPPM_MENUCOMMAND, 0, IDM_EDIT_TOGGLEREADONLY);
            }
        });
    });

    auto* check = new QPushButton("Connect to &GitHub and check for new releases of the original now", &dialog);
    check->setObjectName("checkNow");
    layout->addWidget(check);
    auto* newest = add("newest", "&Newest release of the original", "");
    auto* stable = add("stable", "&Latest stable release of the original", "");
    auto describe = [&] {
        newest->setDescription(updateInfo.newestVersion ? "See version " + versionText(updateInfo.newestVersion) + " on GitHub." : QString("See the releases on GitHub."));
        stable->setDescription(updateInfo.stableVersion ? "See version " + versionText(updateInfo.stableVersion) + " on GitHub." : QString("See the latest stable (production) release on GitHub."));
    };
    describe();
    QObject::connect(newest, &QPushButton::clicked, &dialog, [&] {
        nplx::openUrl(updateInfo.newestURL.empty() ? "https://github.com/Coises/ColumnsPlusPlus/releases" : updateInfo.newestURL);
        dialog.accept();
    });
    QObject::connect(stable, &QPushButton::clicked, &dialog, [&] {
        nplx::openUrl(updateInfo.stableURL.empty() ? "https://github.com/Coises/ColumnsPlusPlus/releases/latest" : updateInfo.stableURL);
        dialog.accept();
    });
    QObject::connect(check, &QPushButton::clicked, &dialog, [&] {
        QDialog checking(&dialog);
        checking.setObjectName("ColumnsPlusPlusChecking");
        checking.setWindowTitle("Columns++");
        auto* box = new QVBoxLayout(&checking);
        box->addWidget(new QLabel("Checking for new releases...", &checking));
        auto* cancel = new QDialogButtonBox(QDialogButtonBox::Cancel, &checking);
        QObject::connect(cancel, &QDialogButtonBox::rejected, &checking, &QDialog::reject);
        box->addWidget(cancel);
        getReleases(&checking);
        if (checking.exec() == QDialog::Accepted) describe();
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    layout->addWidget(buttons);
    dialog.exec();

}
