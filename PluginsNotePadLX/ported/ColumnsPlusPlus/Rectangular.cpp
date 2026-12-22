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

#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

struct ChooseRectangularSelectionInfo {
    enum Layout { Horizontal, Vertical, All };
    Layout layout;
    bool hasWidth, hasHeight;   //  These describe the current selection and affect the button drawings.
    int edge;                   //  Edge can be 2, 4, 6 or 8 corresponding to numpad layout; otherwise, currect selection is not on a document edge.
    ChooseRectangularSelectionInfo(Layout layout, bool hasWidth, bool hasHeight, int edge = 0)
        : layout(layout), hasWidth(hasWidth), hasHeight(hasHeight), edge(edge) {}
};

namespace {

// A button showing the current selection within the one which it would make

class SelectionButton : public QPushButton {

    const ChooseRectangularSelectionInfo& crsi;
    const int key;  // as on the numeric keypad

public:

    SelectionButton(QWidget* parent, const ChooseRectangularSelectionInfo& crsi, int key) : QPushButton(parent), crsi(crsi), key(key) {
        static const char* const names[] = { "", "to the lower left corner", "down to the last line", "to the lower right corner", "to the left edge",
            "the whole width or the whole document", "to the right edge", "to the upper left corner", "up to the first line", "to the upper right corner" };
        setObjectName(QString("select%1").arg(key));
        setAccessibleName(QString("%1: extend %2").arg(key).arg(names[key]));
        setToolTip(accessibleName());
        setFixedSize(68, 60);
        setAutoDefault(false);
        setShortcut(QKeySequence(Qt::Key_0 + key));
    }

    void paintEvent(QPaintEvent* event) override {
        QPushButton::paintEvent(event);
        const int h = (height() - 8) / 16, w = (width() - 8) / 16;
        const QRect area((width() - 15 * w) / 2, (height() - 15 * h) / 2, 15 * w, 15 * h);
        QRect from(area.left() + (crsi.hasWidth ? 5 : 7) * w, area.top() + (crsi.hasHeight ? 4 : 6) * h, (crsi.hasWidth ? 5 : 1) * w, (crsi.hasHeight ? 7 : 3) * h);
        switch (crsi.edge) {
        case 2: from.moveBottom(area.bottom()); break;
        case 4: from.moveLeft  (area.left  ()); break;
        case 6: from.moveRight (area.right ()); break;
        case 8: from.moveTop   (area.top   ()); break;
        default:;
        }
        QRect to = from;
        const int column = (key - 1) % 3, line = (key - 1) / 3;  // column: 0 left, 2 right; line: 0 down, 2 up
        if (column == 0) to.setLeft  (area.left  ());
        if (column == 2) to.setRight (area.right ());
        if (line   == 0) to.setBottom(area.bottom());
        if (line   == 2) to.setTop   (area.top   ());
        if (column == 1 && !crsi.hasWidth ) { to.setLeft(area.left()); to.setRight (area.right ()); }
        if (line   == 1 && !crsi.hasHeight) { to.setTop (area.top ()); to.setBottom(area.bottom()); }
        QPainter painter(this);
        QColor light = palette().color(QPalette::Highlight);
        light.setAlpha(110);
        painter.fillRect(area, palette().color(QPalette::Base));
        painter.fillRect(to  , light);
        painter.fillRect(from, palette().color(QPalette::Highlight));
        painter.setPen(palette().color(QPalette::Mid));
        painter.drawRect(area);
    }

};

const char* const rectangularTitle = "Columns++ rectangular selection";

// The extension as its key on the numeric keypad, or 0 if the user cancelled
int chooseRectangularSelection(const ChooseRectangularSelectionInfo& crsi) {
    QDialog dialog(mainWindow());
    dialog.setObjectName("ColumnsPlusPlusChooseSelection");
    dialog.setWindowTitle(rectangularTitle);
    auto* layout = new QVBoxLayout(&dialog);
    auto* text = new QLabel(QString("This command requires a rectangular selection.\nMake a rectangular selection\nbased on the %1?")
        .arg(crsi.hasWidth || crsi.hasHeight ? "current selection" : "cursor position"), &dialog);
    text->setAlignment(Qt::AlignCenter);
    layout->addWidget(text);
    auto* grid = new QGridLayout;
    grid->setAlignment(Qt::AlignCenter);
    layout->addLayout(grid);
    int choice = 0;
    for (int key = 1; key <= 9; ++key) {
        const int column = (key - 1) % 3, line = (key - 1) / 3;
        if (crsi.layout == ChooseRectangularSelectionInfo::Horizontal && line   != 1) continue;
        if (crsi.layout == ChooseRectangularSelectionInfo::Vertical   && column != 1) continue;
        auto* button = new SelectionButton(&dialog, crsi, key);
        QObject::connect(button, &QPushButton::clicked, &dialog, [&, key] { choice = key; dialog.accept(); });
        grid->addWidget(button, 2 - line, column);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    return dialog.exec() == QDialog::Accepted ? choice : 0;
}

}


RectangularSelection& RectangularSelection::refit(bool addLine) {

    if (!_size) return *this;
    if (data.settings.elasticEnabled) {
        DocumentData* ddp = data.getDocument();
        data.analyzeTabstops(*ddp);
        Scintilla::Position firstVisible = data.sci.DocLineFromVisible(data.sci.FirstVisibleLine());
        Scintilla::Position lastVisible  = firstVisible + data.sci.LinesOnScreen();
        data.setTabstops(*ddp, std::min(std::min(_anchor.ln, _caret.ln), firstVisible),
                               std::max(std::max(_anchor.ln, _caret.ln), lastVisible));
    }
    data.sci.PointXFromPosition(0);  // Scintilla bug?  The next PointXFromPosition call can give
                                     // wrong results unless the function is called on a *different*
                                     // position first.  Not sure why... sounds like a dirty cache
                                     // that isn't marked as such.  Likely related to setTabstops().

    int pxLeft  = std::numeric_limits<int>::max();
    int pxRight = 0;
    for (int i = 0; i < _size; ++i) {
        Scintilla::Position cpMin = data.sci.SelectionNStart(i);
        Scintilla::Position vsMin = data.sci.SelectionNStartVirtualSpace(i);
        Scintilla::Position cpMax = data.sci.SelectionNEnd(i);
        int px = data.sci.PointXFromPosition(cpMin) + blankWidth(vsMin);
        if (px < pxLeft) pxLeft = px;
        px = data.sci.PointXFromPosition(cpMax);
        if (px > pxRight) pxRight = px;
    }

    if (leftToRight()) { _anchor.px = pxLeft ; _caret.px = pxRight; }
                  else { _anchor.px = pxRight; _caret.px = pxLeft ; }

    if (addLine) {
        (topToBottom() ? _caret.ln : _anchor.ln)++;
        _size++;
    }

    for (Corner* corner : {&_anchor, &_caret}) {
        corner->en = data.sci.LineEndPosition(corner->ln);
        Scintilla::Position pxEnd = data.sci.PointXFromPosition(corner->en);
        corner->cp = corner->px < pxEnd ? data.positionFromLineAndPointX(corner->ln, corner->px) : corner->en;
        corner->vs = corner->px < pxEnd ? 0 : blankCount(corner->px - pxEnd);
        corner->st = data.sci.PositionFromLine(corner->ln);
        corner->sx = data.sci.PointXFromPosition(corner->st);
        corner->px -= corner->sx;
    }
    data.sci.SetRectangularSelectionAnchor            (_anchor.cp);
    data.sci.SetRectangularSelectionAnchorVirtualSpace(_anchor.vs);
    data.sci.SetRectangularSelectionCaret             (_caret.cp );
    data.sci.SetRectangularSelectionCaretVirtualSpace (_caret.vs );
    return *this;

}


RectangularSelection::RectangularSelection(ColumnsPlusPlusData& data)
    : data(data), blank1440(data.sci.TextWidth(STYLE_DEFAULT, std::string(1440, ' ').data())), tabWidth(data.sci.TabWidth()) {
    _mode   = data.sci.SelectionMode();
    _size   = data.sci.Selections();
    _anchor = corner(data.sci.SelectionNAnchor(0), data.sci.SelectionNAnchorVirtualSpace(0));
    _caret  = corner(data.sci.SelectionNCaret(_size - 1), data.sci.SelectionNCaretVirtualSpace(_size - 1));
    _reverse    = _anchor.ln > _caret.ln;
    if (_mode != Scintilla::SelectionMode::Rectangle && _mode != Scintilla::SelectionMode::Thin) _size = 0;
}


RectangularSelection& RectangularSelection::extend() {

    if (_mode == Scintilla::SelectionMode::Rectangle || _mode == Scintilla::SelectionMode::Thin) {

        if (_size == 0) {
            showError(nullptr, L"This command requires a rectangular selection.", rectangularTitle);
            return *this;
        }

        bool canExtendRight = false;
        int maxExtent = 0;
        for (int i = 0; i < _size; ++i) {
            Scintilla::Position ap = data.sci.SelectionNAnchor(i);
            if (_mode == Scintilla::SelectionMode::Rectangle) {
                Scintilla::Position cp = data.sci.SelectionNCaret(i);
                if (ap != cp) return *this;
                Scintilla::Position av = data.sci.SelectionNAnchorVirtualSpace(i);
                Scintilla::Position cv = data.sci.SelectionNCaretVirtualSpace(i);
                if (av != cv) return *this;
            }
            Scintilla::Position lep = data.sci.LineEndPosition(data.sci.LineFromPosition(ap));
            if (ap < lep) canExtendRight = true;
            int extent = data.sci.PointXFromPosition(lep);
            if (extent > maxExtent) maxExtent = extent;
        }

        intptr_t choice;
        if (data.extendZeroWidth && canExtendRight) choice = 6;
        else if (_caret.cp == _caret.st && _caret.vs == 0) {
            if (!canExtendRight) {
                showError(nullptr, L"This command requires a rectangular selection.", rectangularTitle);
                _size = 0;
                return *this;
            }
            if (!askOkCancel(nullptr, L"This command requires a non-zero-width rectangular selection.\n\n"
                L"Extend selection to enclose the selected lines?", rectangularTitle)) {
                _size = 0;
                return *this;
            }
            choice = 6;
        }
        else if (!canExtendRight) {
            if (!askOkCancel(nullptr, L"This command requires a non-zero-width rectangular selection.\n\n"
                L"Extend selection to enclose the selected lines?", rectangularTitle)) {
                _size = 0;
                return *this;
            }
            choice = 4;
        }
        else {
            choice = chooseRectangularSelection({ ChooseRectangularSelectionInfo::Horizontal, false, true });
            if (!choice) { _size = 0; return *this; }
        }

        if (choice == 4) {
            _anchor.cp = _anchor.st;
            _anchor.vs = 0;
            _anchor.px = 0;
        }
        else {
            _anchor.cp    = _anchor.en;
            int pxEOL     = data.sci.PointXFromPosition(_anchor.en);
            int pxVirtual = maxExtent - pxEOL;
            _anchor.vs    = blankCount(pxVirtual);
            _anchor.px    = pxEOL - _anchor.sx + blankWidth(_anchor.vs);
            if (choice == 5) {
                _caret.cp = _caret.st;
                _caret.vs = 0;
                _caret.px = 0;
            }
        }
        data.sci.SetRectangularSelectionAnchor            (_anchor.cp);
        data.sci.SetRectangularSelectionAnchorVirtualSpace(_anchor.vs);
        data.sci.SetRectangularSelectionCaret             (_caret.cp );
        data.sci.SetRectangularSelectionCaretVirtualSpace (_caret.vs );
        _mode = Scintilla::SelectionMode::Rectangle;
        return *this;
    }

    if (data.sci.Selections() != 1) { 
        if (!askOkCancel(nullptr, L"This command requires a rectangular selection.\n\n"
            L"Create a rectangular selection that encloses the existing multiple selections?", rectangularTitle)) {
            _size = 0;
            return *this;
        }
        _size = data.sci.Selections();
        Scintilla::Line first = std::numeric_limits<Scintilla::Line>::max();
        Scintilla::Line last  = 0;
        int left  = std::numeric_limits<int>::max();
        int right = std::numeric_limits<int>::min();
        DocumentData* ddp = data.settings.elasticEnabled ? data.getDocument() : 0;
        for (int i = 0; i < _size; ++i) {
            Scintilla::Position p = data.sci.SelectionNStart(i);
            Scintilla::Position q = data.sci.SelectionNEnd(i);
            Scintilla::Line pLine = data.sci.LineFromPosition(p);
            Scintilla::Line qLine = data.sci.LineFromPosition(q);
            first = std::min(first, pLine);
            last  = std::max(last , qLine);
            if (ddp) data.setTabstops(*ddp, pLine, qLine);
            if (pLine == qLine) {
                left  = std::min(left , data.sci.PointXFromPosition(p));
                right = std::max(right, data.sci.PointXFromPosition(q));
            }
            else {
                left = data.sci.PointXFromPosition(0);
                for (Scintilla::Line j = pLine; j < qLine; ++j) right = std::max(right, data.sci.PointXFromPosition(data.sci.LineEndPosition(j)));
                right = std::max(right, data.sci.PointXFromPosition(q));
            }
        }
        Scintilla::Position anchor = data.positionFromLineAndPointX(first, left );
        Scintilla::Position caret  = data.positionFromLineAndPointX(last , right);
        int caretVS = blankCount(right - data.sci.PointXFromPosition(caret));
        _anchor = corner(anchor, 0);
        _caret  = corner(caret, caretVS);
        if (ddp) data.setTabstops(*ddp, first, last);
        data.sci.SetRectangularSelectionAnchor(_anchor.cp);
        data.sci.SetRectangularSelectionAnchorVirtualSpace(_anchor.vs);
        data.sci.SetRectangularSelectionCaret(_caret.cp);
        data.sci.SetRectangularSelectionCaretVirtualSpace(_caret.vs);
        _mode = Scintilla::SelectionMode::Rectangle;
        _reverse = false;
        return *this;
    }

    Corner topLeft = corner(0, 0);
    Corner bottomLeft = corner(data.sci.PositionFromLine(data.sci.LineCount() - 1), 0);
    if (bottomLeft.st == bottomLeft.en && bottomLeft.ln > 0)
        bottomLeft = corner(data.sci.PositionFromLine(bottomLeft.ln - 1), 0);
    Corner& start  = _anchor.cp < _caret.cp ? _anchor : _caret ;
    Corner& end    = _anchor.cp < _caret.cp ? _caret  : _anchor;
    bool hasWidth  = _anchor.cp != _caret.cp || _anchor.vs != _caret.vs;
    bool hasHeight = _anchor.ln != _caret.ln;

    if (!hasWidth && !hasHeight) {

        intptr_t choice;
        if (_caret.px == 0 && (_caret.ln == 0 || _caret.ln >= bottomLeft.ln)) {
            if (!askOkCancel(nullptr, L"This command requires a rectangular selection.\n\n"
                L"Enclose the entire document in a rectangular selection?", rectangularTitle)) {
                _size = 0;
                return *this;
            }
            choice = 5;
        }
        else if (_caret.px == 0) {
            choice = chooseRectangularSelection({ ChooseRectangularSelectionInfo::Vertical, false, false, 4 });
            if (!choice) { _size = 0; return *this; }
        }
        else if (_caret.ln == 0 || _caret.ln >= bottomLeft.ln) {
            choice = chooseRectangularSelection({ ChooseRectangularSelectionInfo::Horizontal, false, false, _caret.ln == 0 ? 8 : 2 });
            if (!choice) { _size = 0; return *this; }
        }
        else {
            choice = chooseRectangularSelection({ ChooseRectangularSelectionInfo::All, false, false });
            if (!choice) { _size = 0; return *this; }
        }

        if (data.settings.elasticEnabled) data.setTabstops(*data.getDocument(), 0, -1);
        int maxExtentAll = 0;
        for (Scintilla::Line i = 0; i <= bottomLeft.ln; ++i) {
            int extent = data.sci.PointXFromPosition(data.sci.LineEndPosition(i));
            if (extent > maxExtentAll) maxExtentAll = extent;
        }
        Corner topRight    = corner(topLeft   .en, blankCount(maxExtentAll - data.sci.PointXFromPosition(topLeft   .en)));
        Corner bottomRight = corner(bottomLeft.en, blankCount(maxExtentAll - data.sci.PointXFromPosition(bottomLeft.en)));

        Corner anchor, caret;

        switch (choice) {
        case 1: anchor = bottomLeft ; caret = _caret ; break;
        case 3: anchor = bottomRight; caret = _caret ; break;
        case 5: anchor = bottomRight; caret = topLeft; break;
        case 7: anchor = topLeft    ; caret = _caret ; break;
        case 9: anchor = topRight   ; caret = _caret ; break;
        case 2:
        case 8:
            anchor = choice == 2 ? bottomRight : topRight;
            caret.cp = _caret.st;
            caret.vs = 0;
            caret.ln = _caret.ln;
            caret.st = _caret.st;
            caret.en = _caret.en;
            caret.sx = _caret.sx;
            caret.px = _caret.sx;
            break;
        case 4:
        case 6:
            anchor = choice == 4 ? bottomLeft : bottomRight;
            caret.ln = topLeft.ln;
            caret.st = topLeft.st;
            caret.en = topLeft.en;
            caret.sx = topLeft.sx;
            int px = _caret.px + _caret.sx;
            int ex = data.sci.PointXFromPosition(caret.en);
            if (px > ex) {
                caret.cp = caret.en;
                caret.vs = blankCount(px - ex);
            }
            else {
                caret.cp = data.positionFromLineAndPointX(caret.ln, px);
                caret.vs = 0;
            }
            caret.px = ex - caret.sx + blankWidth(caret.vs);
            break;
        }

        Scintilla::Position size = std::max(anchor.ln, caret.ln) - std::min(anchor.ln, caret.ln) + 1;
        if (size > std::numeric_limits<int>::max()) { _size = 0; return *this; }
        _size    = static_cast<int>(size);
        _mode    = Scintilla::SelectionMode::Rectangle;
        _anchor  = anchor;
        _caret   = caret;
        _reverse = _anchor.ln > _caret.ln;;
        data.sci.SetRectangularSelectionAnchor(_anchor.cp);
        data.sci.SetRectangularSelectionAnchorVirtualSpace(_anchor.vs);
        data.sci.SetRectangularSelectionCaret(_caret.cp);
        data.sci.SetRectangularSelectionCaretVirtualSpace(_caret.vs);
        return *this;
    }

    if (hasWidth && !hasHeight) {
        intptr_t choice;
        if (data.extendSingleLine && _caret.ln < bottomLeft.ln) choice = 2;
        else if (_caret.ln == 0) {
            if (bottomLeft.ln == 0) {
                showError(nullptr, L"This command requires a rectangular selection.", rectangularTitle);
                _size = 0;
                return *this;
            }
            if (!askOkCancel(nullptr, L"This command requires a rectangular selection.\n\n"
                L"Extend selection to the last line of the document?", rectangularTitle)) {
                _size = 0;
                return *this;
            }
            choice = 2;
        }
        else if (_caret.ln >= bottomLeft.ln) {
            if (!askOkCancel(nullptr, L"This command requires a rectangular selection.\n\n"
                L"Extend selection to the first line of the document?", rectangularTitle)) {
                _size = 0;
                return *this;
            }
            choice = 8;
        }
        else {
            choice = chooseRectangularSelection({ ChooseRectangularSelectionInfo::Vertical, true, false });
            if (!choice) { _size = 0; return *this; }
        }
        if (data.settings.elasticEnabled) data.setTabstops(*data.getDocument(), choice == 2 ? _caret.ln : 0, choice == 8 ? _caret.ln : -1);
        Corner top = _caret;
        Corner bottom = _caret;
        if (choice == 8) {
            top.st = 0;
            top.ln = 0;
            top.en = data.sci.LineEndPosition(0);
            int endX = data.sci.PointXFromPosition(top.en);
            int anchorX = _anchor.px + _anchor.sx;
            if (anchorX > endX) {
                top.cp = top.en;
                top.vs = blankCount(anchorX - endX);
            }
            else {
                top.cp = data.positionFromLineAndPointX(top.ln, anchorX);
                top.vs = 0;
            }
            top.sx = data.sci.PointXFromPosition(top.st);
            top.px = anchorX - top.sx + blankWidth(top.vs);
        }
        else {
            if (choice == 5) {
                top.st = 0;
                top.ln = 0;
                top.en = data.sci.LineEndPosition(0);
            }
            bottom.en = data.sci.Length();
            bottom.ln = data.sci.LineFromPosition(bottom.en);
            bottom.st = data.sci.PositionFromLine(bottom.ln);
            if (bottom.st == bottom.en && bottom.ln > 0) {
                bottom.ln--;
                bottom.st = data.sci.PositionFromLine(bottom.ln);
                bottom.en = data.sci.LineEndPosition(bottom.ln);
            }
            if (bottom.ln == top.ln) { _size = 0; return *this; }
            if (choice == 5) {
                int endX = data.sci.PointXFromPosition(top.en);
                int caretX = _caret.px + _caret.sx;
                if (caretX > endX) {
                    top.cp = top.en;
                    top.vs = blankCount(caretX - endX);
                }
                else {
                    top.cp = data.positionFromLineAndPointX(top.ln, caretX);
                    top.vs = 0;
                }
                top.sx = data.sci.PointXFromPosition(top.st);
                top.px = caretX - top.sx + blankWidth(top.vs);

            }
            int endX = data.sci.PointXFromPosition(bottom.en);
            int anchorX = _anchor.px + _anchor.sx;
            if (anchorX > endX) {
                bottom.cp = bottom.en;
                bottom.vs = blankCount(anchorX - endX);
            }
            else {
                bottom.cp = data.positionFromLineAndPointX(bottom.ln, anchorX);
                bottom.vs = 0;
            }
            bottom.sx = data.sci.PointXFromPosition(bottom.st);
            bottom.px = anchorX - bottom.sx + blankWidth(bottom.vs);
        }
        Scintilla::Position size = bottom.ln - top.ln + 1;
        if (size > std::numeric_limits<int>::max()) { _size = 0; return *this; }
        _size    = static_cast<int>(size);
        _mode    = Scintilla::SelectionMode::Rectangle;
        if (choice == 5) _caret = top;
        _anchor  = choice == 8 ? top : bottom;
        _reverse = choice == 8 ? false : true;
        data.sci.SetRectangularSelectionAnchor            (_anchor.cp);
        data.sci.SetRectangularSelectionAnchorVirtualSpace(_anchor.vs);
        data.sci.SetRectangularSelectionCaret             (_caret.cp );
        data.sci.SetRectangularSelectionCaretVirtualSpace (_caret.vs );
        return *this;
    }

    if (hasWidth && hasHeight && start.cp == start.st && (end.cp == end.st || end.cp == end.en)) {
        if (!data.extendFullLines) {
            if (!askOkCancel(nullptr,
                start.cp == 0 && end.ln >= bottomLeft.ln
                ? L"This command requires a rectangular selection.\n\n"
                  L"Convert to a rectangular selection enclosing the entire document?"
                : L"This command requires a rectangular selection.\n\n"
                  L"Convert to a rectangular selection enclosing the selected lines?", rectangularTitle)) {
                _size = 0;
                return *this;
            }
        }
    }
    else {
        showError(nullptr, L"This command requires a rectangular selection.", rectangularTitle);
        _size = 0;
        return *this;
    }

    if (end.cp == end.st) --end.ln;

    if (data.settings.elasticEnabled) data.setTabstops(*data.getDocument(), start.ln, end.ln);

    Scintilla::Position size = end.ln - start.ln + 1;
    if (size > std::numeric_limits<int>::max()) { _size = 0; return *this; }

    int maxRight = 0;
    for (Scintilla::Line i = start.ln; i <= end.ln; ++i) {
        int right = data.sci.PointXFromPosition(data.sci.LineEndPosition(i));
        if (right > maxRight) maxRight = right;
    }

    if (end.cp != end.st) {
        int pxEOL = data.sci.PointXFromPosition(end.en);
        int pxVirtual = maxRight - pxEOL;
        end.vs = blankCount(pxVirtual);
        end.px = pxEOL - end.sx + blankWidth(end.vs);
    }
    else if (_anchor.cp < _caret.cp) {
        _anchor.cp = _anchor.en;
        int pxEOL = data.sci.PointXFromPosition(_anchor.en);
        int pxVirtual = maxRight - pxEOL;
        _anchor.vs = blankCount(pxVirtual);
        _anchor.px = pxEOL - _anchor.sx + blankWidth(_anchor.vs);
        _caret .st = data.sci.PositionFromLine  (_caret.ln);
        _caret .sx = data.sci.PointXFromPosition(_caret.st);
        _caret .en = data.sci.LineEndPosition   (_caret.ln);
        _caret .cp = _caret.st;
        _caret .vs = 0;
        _caret .px = 0;
    }
    else {
        _anchor.st = data.sci.PositionFromLine  (_anchor.ln);
        _anchor.sx = data.sci.PointXFromPosition(_anchor.st);
        _anchor.en = data.sci.LineEndPosition   (_anchor.ln);
        _anchor.cp = _anchor.en;
        int pxEOL = data.sci.PointXFromPosition(_anchor.en);
        int pxVirtual = maxRight - pxEOL;
        _anchor.vs = blankCount(pxVirtual);
        _anchor.px = pxEOL - _anchor.sx + blankWidth(_anchor.vs);
    }

    data.sci.SetRectangularSelectionAnchor            (_anchor.cp);
    data.sci.SetRectangularSelectionAnchorVirtualSpace(_anchor.vs);
    data.sci.SetRectangularSelectionCaret             (_caret.cp );
    data.sci.SetRectangularSelectionCaretVirtualSpace (_caret.vs );
    _mode = Scintilla::SelectionMode::Rectangle;
    _size = static_cast<int>(size);
    _reverse = _anchor.ln > _caret.ln;
    return *this;

}
