// This file is part of the MultiReplace plugin for Notepad++.
// Copyright (C) 2025 Thomas Knoefel
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// NPLX: rewritten with QFileDialog; the extension of the name follows the filter as upstream's does.
#include "FileDialogUtil.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>

namespace {

    QString firstExtension(const std::wstring& pattern)
    {
        const QString first = QString::fromStdWString(pattern).section(QLatin1Char(';'), 0, 0).trimmed();
        const int dot = static_cast<int>(first.lastIndexOf(QLatin1Char('.')));
        const QString ext = dot >= 0 ? first.mid(dot + 1) : QString();
        return ext.contains(QLatin1Char('*')) ? QString() : ext;
    }

    FileDialogUtil::Result runDialog(bool save, const FileDialogUtil::Params& p)
    {
        FileDialogUtil::Result out;
        QFileDialog dlg(static_cast<QWidget*>(p.owner), QString::fromStdWString(p.title));
        dlg.setObjectName(QStringLiteral("MultiReplaceFile"));
        dlg.setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
        dlg.setFileMode(save || !p.fileMustExist ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
        dlg.setOption(QFileDialog::DontConfirmOverwrite); // callers run their own overwrite check on the final path

        QStringList filters;
        for (const auto& f : p.filters) {
            QString name = QString::fromStdWString(f.name);
            const int bracket = static_cast<int>(name.indexOf(QLatin1Char('(')));
            if (bracket >= 0) name = name.left(bracket).trimmed();
            QString ext = QString::fromStdWString(f.ext).replace(QLatin1Char(';'), QLatin1Char(' '));
            if (ext == QLatin1String("*.*")) ext = QStringLiteral("*");
            filters << QStringLiteral("%1 (%2)").arg(name, ext);
        }
        const int index = p.initialFilterIndex >= 0 && p.initialFilterIndex < filters.size() ? p.initialFilterIndex : 0;
        if (!filters.isEmpty()) {
            dlg.setNameFilters(filters);
            dlg.selectNameFilter(filters[index]);
        }
        const QString hint = QString::fromStdWString(p.defaultPath);
        if (hint.contains(QLatin1Char('/')))
            dlg.setDirectory(QFileInfo(hint).absolutePath());
        if (const QString name = hint.section(QLatin1Char('/'), -1); !name.isEmpty())
            dlg.selectFile(name);
        QObject::connect(&dlg, &QFileDialog::filterSelected, &dlg, [&](const QString& f) {
            auto* edit = dlg.findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
            const int i = static_cast<int>(filters.indexOf(f));
            if (!save || !edit || i < 0 || edit->text().isEmpty()) return;
            const QString ext = firstExtension(p.filters[static_cast<size_t>(i)].ext);
            const QFileInfo old(edit->text());
            if (!ext.isEmpty() && !old.suffix().isEmpty())
                edit->setText(edit->text().chopped(old.suffix().size()) + ext);
        });
        if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty()) return out;
        QString path = dlg.selectedFiles().constFirst();
        const int chosen = static_cast<int>(filters.indexOf(dlg.selectedNameFilter()));
        out.filterIndex = chosen >= 0 ? chosen : 0;
        if (save && QFileInfo(path).suffix().isEmpty()) {
            QString ext = chosen >= 0 ? firstExtension(p.filters[static_cast<size_t>(chosen)].ext) : QString();
            if (ext.isEmpty()) ext = QString::fromStdWString(p.defaultExtension);
            if (!ext.isEmpty()) path += QLatin1Char('.') + ext;
        }
        out.path = path.toStdWString();
        out.ok = true;
        return out;
    }

} // namespace

namespace FileDialogUtil {

    Result showSave(const Params& p) { return runDialog(true, p); }
    Result showOpen(const Params& p) { return runDialog(false, p); }

    std::wstring pickFolder(HWND owner, const std::wstring& start)
    {
        QFileDialog dlg(static_cast<QWidget*>(owner), QString(), QString::fromStdWString(start));
        dlg.setObjectName(QStringLiteral("MultiReplaceFolder"));
        dlg.setFileMode(QFileDialog::Directory);
        dlg.setOption(QFileDialog::ShowDirsOnly);
        if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty()) return {};
        return dlg.selectedFiles().constFirst().toStdWString();
    }

} // namespace FileDialogUtil
