// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2026 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>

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
#include "Locales.h"
#include "RegularExpression.h"


#include <optional>
#include <regex>

#include <QCollator>

namespace {

const std::wregex keycap(L"(?:(\\d+)(?:([ad][blnw]?|[blnw][ad]?)?))"
                         L"(?:"
                             L"[,; ]*"
                             L"("
                                 L"\\d+(?:(?:[ad][blnw]?|[blnw][ad]?)?)"
                                 L"(?:[,; ]*\\d+(?:(?:[ad][blnw]?|[blnw][ad]?)?))*"
                             L")"
                         L")?"
                         , std::wregex::icase | std::wregex::optimize);

struct SortKeyDescriptor {
    std::string string;
    std::optional<QCollatorSortKey> collated;  // NPLX: the key of a locale sort (upstream: string, from LCMapStringEx)
    double      number     = 0;
    bool        numeric    = false;
    bool        descending = false;
    SortKeyDescriptor() = default;
    SortKeyDescriptor(const std::string& string, bool descending = false) : string(string), numeric(false), descending(descending) {}
    SortKeyDescriptor(QCollatorSortKey&& key   , bool descending = false) : collated(std::move(key)), descending(descending) {}
    SortKeyDescriptor(double number            , bool descending = false) : number(number), numeric(true ), descending(descending) {}
};

struct LinePointers {
    const char* line;
    const char* left;
    const char* right;
    Scintilla::Position vsLeft;
    Scintilla::Position vsRight;
    size_t lineLength;
    int selection;
};

struct SortSelectionLine : LinePointers {
    std::vector<SortKeyDescriptor> keys;
};

struct SortSelection : std::vector<SortSelectionLine> {
    Scintilla::Line textLine;
    Scintilla::Position textStart, textEnd;
    std::string text;
};

class LocaleSorter {

    QCollator  collator;
    const UINT codepage;
    const bool ignoreDiacritics;

public:

    LocaleSorter(const SortSettings& settings, UINT codepage)
        : collator(toLocale(settings.localeName)), codepage(codepage), ignoreDiacritics(settings.localeIgnoreDiacritics) {
        collator.setCaseSensitivity(settings.localeCaseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive);
        collator.setNumericMode(settings.localeDigitsAsNumbers);
        collator.setIgnorePunctuation(settings.localeIgnoreSymbols);
    }

    QCollatorSortKey key(const std::string& text) const {
        QString s = qs(toWide(text, codepage));
        if (ignoreDiacritics) {
            s = s.normalized(QString::NormalizationForm_D);
            s.removeIf([](QChar c) { return c.category() == QChar::Mark_NonSpacing; });
        }
        return collator.sortKey(s);
    }

};


void replaceSortSelection(ColumnsPlusPlusData& data, SortSelection& ss, const RectangularSelection& rs) {

    std::string r;
    r.reserve(ss.text.length());
    Scintilla::Line lines = ss.size();
    for (int i = 0; i < lines; ++i) r.append(ss[i].line, ss[i].lineLength);

    if (ss.text.length() > static_cast<size_t>(ss.textEnd - ss.textStart)) /* remove line ending from last line of sorted text */ {
        if (r.back() == '\n') r.pop_back();
        if (r.back() == '\r') r.pop_back();
    }

    bool topToBottom = rs.topToBottom();
    bool tlbr        = topToBottom == rs.leftToRight();
    Scintilla::Position cpTop    = (tlbr ? ss[0        ].left    : ss[0        ].right) - ss[0].line;
    Scintilla::Position cpBottom = (tlbr ? ss[lines - 1].right   : ss[lines - 1].left ) - ss[lines - 1].line;
    Scintilla::Position vsTop    = (tlbr ? ss[0        ].vsLeft  : ss[0        ].vsRight);
    Scintilla::Position vsBottom = (tlbr ? ss[lines - 1].vsRight : ss[lines - 1].vsLeft );

    data.sci.SetTargetRange(ss.textStart, ss.textEnd);
    data.sci.ReplaceTarget(r);
    if (data.settings.elasticEnabled) {
        DocumentData* ddp = data.getDocument();
        data.analyzeTabstops(*ddp);
        Scintilla::Line firstVisible = data.sci.DocLineFromVisible(data.sci.FirstVisibleLine());
        Scintilla::Line lastVisible = firstVisible + data.sci.LinesOnScreen();
        data.setTabstops(*ddp, std::min(ss.textLine, firstVisible), std::max(ss.textLine + lines - 1, lastVisible));
    }

    cpTop    += ss.textStart;
    cpBottom += data.sci.PositionFromLine(ss.textLine + lines - 1);
    data.sci.SetRectangularSelectionAnchor            (topToBottom ? cpTop    : cpBottom);
    data.sci.SetRectangularSelectionCaret             (topToBottom ? cpBottom : cpTop   );
    data.sci.SetRectangularSelectionAnchorVirtualSpace(topToBottom ? vsTop    : vsBottom);
    data.sci.SetRectangularSelectionCaretVirtualSpace (topToBottom ? vsBottom : vsTop   );

}


void replaceSortColumn(ColumnsPlusPlusData& data, const SortSelection& ss, const std::vector<LinePointers>& us, const RectangularSelection& rs) {

    std::string r;
    r.reserve(ss.textEnd - ss.textStart);
    Scintilla::Line lines = ss.size();
    for (Scintilla::Line i = 0; i < lines; ++i) {
        const auto& s = ss[i];
        const auto& u = us[i];
        r.append(u.line, u.left - u.line);
        r.append(u.vsLeft, ' ');
        r.append(s.left, s.right - s.left);
        r.append(s.vsRight - s.vsLeft, ' ');
        r.append(u.right, u.lineLength - (u.right - u.line));
    }

    bool topToBottom = rs.topToBottom();
    bool tlbr        = topToBottom == rs.leftToRight();
    Scintilla::Position cpTop    = us[0        ].left - us[0        ].line + us[0        ].vsLeft;
    Scintilla::Position cpBottom = us[lines - 1].left - us[lines - 1].line + us[lines - 1].vsLeft;
    if (tlbr) cpBottom += ss[lines - 1].right - ss[lines - 1].left + ss[lines - 1].vsRight;
         else cpTop    += ss[0        ].right - ss[0        ].left + ss[0        ].vsRight;

    data.sci.SetTargetRange(ss.textStart, ss.textEnd);
    data.sci.ReplaceTarget(r);
    if (data.settings.elasticEnabled) {
        DocumentData* ddp = data.getDocument();
        data.analyzeTabstops(*ddp);
        Scintilla::Line firstVisible = data.sci.DocLineFromVisible(data.sci.FirstVisibleLine());
        Scintilla::Line lastVisible = firstVisible + data.sci.LinesOnScreen();
        data.setTabstops(*ddp, std::min(ss.textLine, firstVisible), std::max(ss.textLine + lines - 1, lastVisible));
    }

    cpTop    += ss.textStart;
    cpBottom += data.sci.PositionFromLine(ss.textLine + lines - 1);
    data.sci.SetRectangularSelectionAnchor            (topToBottom ? cpTop    : cpBottom);
    data.sci.SetRectangularSelectionCaret             (topToBottom ? cpBottom : cpTop   );
    data.sci.SetRectangularSelectionAnchorVirtualSpace(0);
    data.sci.SetRectangularSelectionCaretVirtualSpace (0);

}


void sortCommon(ColumnsPlusPlusData& data, const SortSettings& sortSettings, RectangularSelection& rs) {

    const LocaleSorter sorter(sortSettings, data.sci.CodePage());
    const bool forward = rs.topToBottom();

    std::vector<unsigned int>           capGroup;
    std::vector<bool>                   capDesc;
    std::vector<SortSettings::SortType> capType;
    if (sortSettings.keyType == SortSettings::Tabbed || (sortSettings.keyType == SortSettings::Regex && sortSettings.regexUseKey)) {
        std::wstring s = sortSettings.keygroupHistory.back();
        std::wsmatch m;
        while (std::regex_match(s, m, keycap)) {
            capGroup.push_back(static_cast<unsigned int>(std::min(qs(m[1].str()).toULongLong(), 1000000ULL)));
            std::wstring t = m[2];
            if      (t.find_first_of(L"aA") != std::wstring::npos) capDesc.push_back(false);
            else if (t.find_first_of(L"dD") != std::wstring::npos) capDesc.push_back(true );
            else                                                   capDesc.push_back(sortSettings.sortDescending);
            if      (t.find_first_of(L"bB") != std::wstring::npos) capType.push_back(SortSettings::Binary );
            else if (t.find_first_of(L"lL") != std::wstring::npos) capType.push_back(SortSettings::Locale );
            else if (t.find_first_of(L"nN") != std::wstring::npos) capType.push_back(SortSettings::Numeric);
            else if (t.find_first_of(L"wW") != std::wstring::npos) capType.push_back(SortSettings::Width  );
            else                                                   capType.push_back(sortSettings.sortType);
            s = m[3];
        }
    }
    else if (sortSettings.keyType == SortSettings::Regex) {
        capGroup.push_back(0);
        capDesc .push_back(sortSettings.sortDescending);
        capType .push_back(sortSettings.sortType);
    }

    RegularExpression rx(data.sci);
    if (sortSettings.keyType == SortSettings::Regex) rx.find(sortSettings.regexHistory.back(), sortSettings.regexMatchCase);

    int lines = rs.size();
    SortSelection ss;
    std::vector<LinePointers> unsortedLinePointers;
    ss.resize(lines);
    unsortedLinePointers.resize(lines);
    std::string appendedEOL;

    ss.textLine  = rs.top().ln;
    ss.textStart = rs.top().st;
    ss.textEnd   = data.sci.PositionFromLine(ss.textLine + lines);
    ss.text      = data.sci.StringOfRange(Scintilla::Span(ss.textStart, ss.textEnd));
    if (ss.textLine + lines == data.sci.LineCount()) /* last line in selection has no line terminator */ {
        auto eolMode = data.sci.EOLMode();
        appendedEOL = eolMode == Scintilla::EndOfLine::Cr ? "\r" : eolMode == Scintilla::EndOfLine::Lf ? "\n" : "\r\n";
        ss.text += appendedEOL;
    }

    char* textPointer = ss.text.data();
    Scintilla::Position cpNextLine = ss.textEnd;

    for (int n = lines - 1; n >= 0; --n) {

        ss[n].selection = forward ? n : lines - 1 - n;
        auto row = rs[ss[n].selection];

        Scintilla::Position cpLine = data.sci.PositionFromLine(row.line());
        Scintilla::Position cpMin  = row.cpMin();
        Scintilla::Position cpMax  = row.cpMax();
        ss[n].line    = cpLine - ss.textStart + textPointer;
        ss[n].left    = cpMin  - ss.textStart + textPointer;
        ss[n].right   = cpMax  - ss.textStart + textPointer;
        ss[n].vsLeft  = row.vsMin();
        ss[n].vsRight = row.vsMax();

        if (sortSettings.keyType == SortSettings::Regex) {
            if (rx.search(row.text())) {
                for (size_t i = 0; i < capGroup.size(); ++i) {
                    std::string s = rx.str(capGroup[i]);
                    if (capType[i] == SortSettings::Numeric) ss[n].keys.emplace_back(data.parseNumber(s), capDesc[i]);
                    else if (capType[i] == SortSettings::Width) {
                        if (s.empty()) ss[n].keys.emplace_back(0.0, capDesc[i]);
                        else {
                            Scintilla::Position start = row.cpMin() + rx.position(capGroup[i]);
                            ss[n].keys.emplace_back(static_cast<double>(data.unwrappedWidth(start, start + s.length())), capDesc[i]);
                        }
                    }
                    else {
                        if (capType[i] == SortSettings::Locale) ss[n].keys.emplace_back(sorter.key(s), capDesc[i]);
                        else ss[n].keys.emplace_back(s, capDesc[i]);
                    }
                }
            }
        }
        else if (sortSettings.keyType == SortSettings::Tabbed) {
            std::vector<std::string        > cellText;
            std::vector<Scintilla::Position> cellStart;
            std::vector<Scintilla::Position> cellEnd;
            cellText .emplace_back(row.text());
            cellStart.emplace_back(row.cpMin());
            cellEnd  .emplace_back(row.cpMax());
            for (const auto& cell : row) {
                cellText .push_back(cell.text());
                cellStart.push_back(cell.start());
                cellEnd  .push_back(cell.end());
            }
            for (size_t i = 0; i < capGroup.size(); ++i) {
                std::string s = capGroup[i] < cellText.size() ? cellText[capGroup[i]] : "";
                if (capType[i] == SortSettings::Numeric) ss[n].keys.emplace_back(data.parseNumber(s), capDesc[i]);
                else if (capType[i] == SortSettings::Width) {
                    if (capGroup[i] >= cellStart.size()) ss[n].keys.emplace_back(0.0, capDesc[i]);
                    else ss[n].keys.emplace_back(static_cast<double>(data.unwrappedWidth(cellStart[capGroup[i]], cellEnd[capGroup[i]])), capDesc[i]);
                }
                else {
                    if (capType[i] == SortSettings::Locale) ss[n].keys.emplace_back(sorter.key(s), capDesc[i]);
                        else ss[n].keys.emplace_back(s, capDesc[i]);
                }
            }
        }
        else if (sortSettings.sortType == SortSettings::Numeric)
            for (const auto& cell : row) ss[n].keys.emplace_back(data.parseNumber(cell.trim()), sortSettings.sortDescending);
        else if (sortSettings.sortType == SortSettings::Width) {
            Scintilla::Position start = row.cpMin();
            Scintilla::Position end   = row.cpMax();
            if (sortSettings.keyType == SortSettings::IgnoreBlanks) {
                std::string s(row.text());
                size_t i = s.find_first_not_of("\t ");
                if (i == std::string::npos) end = start;
                else {
                    end = start + s.find_last_not_of("\t ") + 1;
                    start += i;
                }
            }
            ss[n].keys.emplace_back(static_cast<double>(data.unwrappedWidth(start, end)), sortSettings.sortDescending);
        }
        else {
            std::string s(row.text());
            if (sortSettings.keyType == SortSettings::IgnoreBlanks) {
                size_t i = s.find_first_not_of("\t ");
                if (i == std::string::npos) s = "";
                else {
                    size_t j = s.find_last_not_of("\t ");
                    s = s.substr(i, j - i + 1);
                }
            }
            if (sortSettings.sortType == SortSettings::Locale) ss[n].keys.emplace_back(sorter.key(s), sortSettings.sortDescending);
            else ss[n].keys.emplace_back(s, sortSettings.sortDescending);
        }

        ss[n].lineLength = cpNextLine - cpLine;
        unsortedLinePointers[n] = ss[n];
        cpNextLine = cpLine;

    }

    ss[lines - 1].lineLength += appendedEOL.length();

    std::stable_sort(ss.begin(), ss.end(),
        [](const SortSelectionLine& a, const SortSelectionLine& b) {
            for (size_t i = 0; i < std::min(a.keys.size(), b.keys.size()); ++i) {
                if (a.keys[i].collated && b.keys[i].collated) {
                    const int c = a.keys[i].collated->compare(*b.keys[i].collated);
                    if (!c) continue;
                    return a.keys[i].descending ? c > 0 : c < 0;
                }
                if (!a.keys[i].numeric) {
                    if (a.keys[i].string == b.keys[i].string) continue;
                    return a.keys[i].descending ? a.keys[i].string > b.keys[i].string : a.keys[i].string < b.keys[i].string;
                }
                if (std::isnan(a.keys[i].number)) {
                    if (std::isnan(b.keys[i].number)) continue;
                    return true;
                }
                if (std::isnan(b.keys[i].number)) return false;
                if (a.keys[i].number == b.keys[i].number) continue;
                return a.keys[i].descending ? a.keys[i].number > b.keys[i].number : a.keys[i].number < b.keys[i].number;
            }
            return a.keys.size() < b.keys.size();
        });

    if (sortSettings.sortColumnSelectionOnly) replaceSortColumn(data, ss, unsortedLinePointers, rs);
    else replaceSortSelection(data, ss, rs);

}


bool sortDialog(ColumnsPlusPlusData& data) {

    SortSettings& sort = data.sort;
    Form form("ColumnsPlusPlusSort", "Column Sort");

    auto* what = form.radios(form.row(form.group("What to sort")), { { "wholeLines", "&Whole lines" }, { "selectionOnly", "&Selected text only" } },
                             sort.sortColumnSelectionOnly);
    auto* r = form.row();
    auto* direction = form.radios(form.row(form.group("Sort direction", r)), { { "ascending", "&Ascending" }, { "descending", "&Descending" } }, sort.sortDescending);
    auto* type = form.radios(form.row(form.group("Sort type", r)), { { "binary", "&Binary" }, { "localeSort", "&Locale" }, { "numeric", "&Numeric" }, { "width", "Widt&h" } },
                             sort.sortType);

    auto* box = form.group("Sort key");
    auto* keyType = form.radios(form.row(box), { { "entireColumn", "&Entire column" }, { "ignoreBlanks", "&Ignore surrounding blanks/tabs" },
                                                 { "tabbed", "&Tabbed" }, { "regex", "&Regular expression" } }, sort.keyType);
    auto* find      = form.history(form.row(box), "findWhat", "&Find what:", sort.regexHistory);
    r = form.row(box);
    auto* matchCase = form.check(r, "matchCase", "&Match case", sort.regexMatchCase);
    auto* useKey    = form.check(r, "useKey"   , "S&pecify keys using capture groups", sort.regexUseKey);
    auto* keys      = form.history(form.row(box), "keys", "&Keys:", sort.keygroupHistory);
    keys->lineEdit()->setPlaceholderText("e.g.: 2,1d,3an -- a/d, b/l/n override sort type");

    box = form.group("Locale sort details");
    const LocaleChooser locale(form, box, sort.localeName, "Lan&guage:", "Lo&cale:");
    r = form.row(box);
    auto* caseSensitive = form.check(r, "caseSensitive"   , "Case sensiti&ve"               , sort.localeCaseSensitive);
    auto* digits        = form.check(r, "digitsAsNumbers" , "Sort digits as n&umbers"       , sort.localeDigitsAsNumbers);
    r = form.row(box);
    auto* diacritics    = form.check(r, "ignoreDiacritics", "Ign&ore diacritics"            , sort.localeIgnoreDiacritics);
    auto* symbols       = form.check(r, "ignoreSymbols"   , "Ignore s&ymbols and punctuation", sort.localeIgnoreSymbols);

    auto enable = [&] {
        const bool rx = keyType->checkedId() == SortSettings::Regex;
        find     ->setEnabled(rx);
        matchCase->setEnabled(rx);
        useKey   ->setEnabled(rx);
        keys     ->setEnabled(keyType->checkedId() == SortSettings::Tabbed || (rx && useKey->isChecked()));
    };
    enable();
    QObject::connect(keyType, &QButtonGroup::idClicked, &form, enable);
    QObject::connect(useKey , &QCheckBox::clicked     , &form, enable);

    return form.run("sorting", [&] {
        if (find->isEnabled()) {
            std::wstring error = L"A regular expression is required to perform a regular expression sort.";
            if (!find->currentText().isEmpty()) {
                RegularExpression rx(data.sci);
                error = rx.find(ws(find->currentText()), matchCase->isChecked());
            }
            if (!error.empty()) {
                showBalloonTip(find, error);
                return false;
            }
        }
        if (keys->isEnabled()) {
            if (!std::regex_match(ws(keys->currentText()), keycap)) {
                showBalloonTip(keys, L"Invalid sort key specification.");
                return false;
            }
            updateComboHistory(keys, sort.keygroupHistory);
        }
        if (find->isEnabled()) {
            updateComboHistory(find, sort.regexHistory);
            sort.regexMatchCase = matchCase->isChecked();
            sort.regexUseKey    = useKey   ->isChecked();
        }
        sort.keyType                 = static_cast<SortSettings::KeyType >(keyType->checkedId());
        sort.sortType                = static_cast<SortSettings::SortType>(type   ->checkedId());
        sort.sortColumnSelectionOnly = what     ->checkedId() == 1;
        sort.sortDescending          = direction->checkedId() == 1;
        sort.localeCaseSensitive     = caseSensitive->isChecked();
        sort.localeDigitsAsNumbers   = digits       ->isChecked();
        sort.localeIgnoreDiacritics  = diacritics   ->isChecked();
        sort.localeIgnoreSymbols     = symbols      ->isChecked();
        if (const std::wstring name = locale.selected(); !name.empty()) sort.localeName = name;
        return true;
    });

}


void sortStandard(ColumnsPlusPlusData& data, SortSettings::SortType sortType, bool descending) {
    auto rs = data.getRectangularSelection();
    if (rs.size() < 2) return;
    SortSettings sortSettings;
    sortSettings.sortType = sortType;
    sortSettings.sortDescending = descending;
    sortCommon(data, sortSettings, rs);
}

} // end anonymous namespace


void ColumnsPlusPlusData::sortAscendingBinary  () {sortStandard(*this, SortSettings::Binary , false);}
void ColumnsPlusPlusData::sortDescendingBinary () {sortStandard(*this, SortSettings::Binary , true );}
void ColumnsPlusPlusData::sortAscendingLocale  () {sortStandard(*this, SortSettings::Locale , false);}
void ColumnsPlusPlusData::sortDescendingLocale () {sortStandard(*this, SortSettings::Locale , true );}
void ColumnsPlusPlusData::sortAscendingNumeric () {sortStandard(*this, SortSettings::Numeric, false);}
void ColumnsPlusPlusData::sortDescendingNumeric() {sortStandard(*this, SortSettings::Numeric, true );}

void ColumnsPlusPlusData::sortCustom() {
    auto rs = getRectangularSelection();
    if (rs.size() < 2) return;
    if (!sortDialog(*this)) return;
    sortCommon(*this, sort, rs);
}
