// This file is part of the MultiReplace plugin for Notepad++.
// Copyright (C) 2023 Thomas Knoefel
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

// NPLX: rewritten for Qt, see DropTarget.h
#include "DropTarget.h"
#include "MultiReplacePanel.h"

#include <QAbstractScrollArea>
#include <QDropEvent>
#include <QMimeData>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QWidget>

DropTarget::DropTarget(MultiReplace* parent, HWND target) : QObject(static_cast<QWidget*>(target)), _parent(parent)
{
    auto* w = static_cast<QWidget*>(target);
    if (auto* area = qobject_cast<QAbstractScrollArea*>(w)) w = area->viewport();
    w->setAcceptDrops(true);
    w->installEventFilter(this);
}

bool DropTarget::eventFilter(QObject*, QEvent* e)
{
    const auto type = e->type();
    if (type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::Drop) return false;
    auto* d = static_cast<QDropEvent*>(e);
    if (!d->mimeData()->hasUrls()) return false;
    d->setDropAction(Qt::CopyAction);
    d->accept();
    if (type == QEvent::Drop) {
        // Each dropped file opens in its own new tab - standard editor behavior for file drops.
        // A message box must not open while the other program waits for the drop to end
        QStringList files;
        for (const QUrl& url : d->mimeData()->urls())
            if (url.isLocalFile()) files << url.toLocalFile();
        QTimer::singleShot(0, this, [this, files] {
            const QPointer<DropTarget> alive(this);
            for (const QString& f : files)
                if (alive) _parent->loadListFromFileIntoNewTab(f.toStdWString());
        });
    }
    return true;
}
