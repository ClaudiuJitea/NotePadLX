// This file is part of the MultiReplace plugin for Notepad++ (GPL-3.0-or-later), Copyright (C) 2023 Thomas Knoefel.
// NPLX: rewritten for Qt: an event filter that takes the files dropped on a widget.
#ifndef DROP_TARGET_H
#define DROP_TARGET_H

#include <windows.h>

#include <QObject>

class MultiReplace;

class DropTarget : public QObject {
public:
    DropTarget(MultiReplace* parent, HWND target);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    MultiReplace* _parent;
};

#endif // DROP_TARGET_H
