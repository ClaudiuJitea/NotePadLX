// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024, 2026 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>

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

#include <tuple>




static bool csvDialog(ColumnsPlusPlusData& data) {

    CsvSettings& csv = data.csv;
    Form form("ColumnsPlusPlusConversion", "Conversion settings");

    auto character = [&](QBoxLayout* in, const char* name, wchar_t value) {
        auto* e = form.edit(in, name, nullptr, value ? std::wstring(1, value) : L"");
        e->setAlignment(Qt::AlignCenter);
        e->setFixedWidth(40);
        return e;
    };

    auto* r = form.row(form.group("Column separator"));
    auto* separators = form.radios(r, { { "comma", "&Comma" }, { "semicolon", "&Semicolon" }, { "verticalLine", "&Vertical line" }, { "other", "&Other:" } },
                                   csv.separator == L',' ? 0 : csv.separator == L';' ? 1 : csv.separator == L'|' ? 2 : 3);
    auto* separator = character(r, "separator", csv.separator);

    auto* box = form.group("Separated values syntax");
    r = form.row(box);
    auto* quote      = form.check(r, "quote"     , "&Quote"            , csv.quote);
    auto* apostrophe = form.check(r, "apostrophe", "&Apostrophe"       , csv.apostrophe);
    auto* escape     = form.check(r, "escape"    , "&Escape character:", csv.escape);
    auto* escapeChar = character(r, "escapeChar", csv.escapeChar);
    auto* preserve   = form.check(box, "preserveQuotes", "&Preserve quotes, escapes and blanks when converting to tabbed.", csv.preserveQuotes);
    auto* keep       = form.check(box, "keepSeparator" , "&Keep separator character when converting to tabbed.", csv.keepSeparator);

    box = form.group("Tab, new line and return characters in tabbed documents");
    auto* encoding = new QButtonGroup(&form);
    auto style = [&](const char* name, const char* text, int id) {
        auto* line = form.row(box);
        auto* b = form.add(line, name, new QRadioButton(text, &form));
        b->setChecked(csv.encodingStyle == id);
        encoding->addButton(b, id);
        return line;
    };
    auto* encodeTNR = character(style("tnr", "&Backslash-style encoding (\\t; \\n; \\r):", CsvSettings::TNR), "encodeTNR", csv.encodeTNR);
    auto* encodeURL = character(style("url", "&URL-style encoding (%09; %0A; %0D):", CsvSettings::URL), "encodeURL", csv.encodeURL);
    style("replace", "&Replace when converting to tabbed:", CsvSettings::Replace);
    r = form.row(box);
    QLineEdit* const replace[3] = { form.edit(r, "replaceTab", "Tab:", csv.replaceTab), form.edit(r, "replaceLF", "LF:", csv.replaceLF),
                                    form.edit(r, "replaceCR" , "CR:" , csv.replaceCR ) };

    auto enable = [&] {
        separator ->setEnabled(separators->checkedId() == 3);
        escapeChar->setEnabled(escape->isChecked());
        encodeTNR ->setEnabled(encoding->checkedId() == CsvSettings::TNR);
        encodeURL ->setEnabled(encoding->checkedId() == CsvSettings::URL);
        for (QLineEdit* e : replace) e->setEnabled(encoding->checkedId() == CsvSettings::Replace);
    };
    enable();
    QObject::connect(separators, &QButtonGroup::idClicked, &form, [&](int id) {
        if (id < 3) separator->setText(QString(QChar(",;|"[id])));
        enable();
    });
    QObject::connect(escape  , &QCheckBox::clicked     , &form, enable);
    QObject::connect(encoding, &QButtonGroup::idClicked, &form, enable);

    return form.run("conversion", [&] {
        const std::wstring sep = ws(separator->text()), esc = ws(escapeChar->text()), tnr = ws(encodeTNR->text()), url = ws(encodeURL->text());
        const int  encode = encoding->checkedId();
        auto quoting = [&](wchar_t c) { return (quote->isChecked() && c == L'"') || (apostrophe->isChecked() && c == L'\''); };
        if (sep.length() != 1 || sep[0] == L'\n' || sep[0] == L'\r' || quoting(sep[0])) {
            separators->button(3)->setChecked(true);
            enable();
            showBalloonTip(separator, L"The column separator must be a single character and cannot be the same as an enabled quoting character.");
            return false;
        }
        if (escape->isChecked() && (esc.length() != 1 || esc[0] == L'\n' || esc[0] == L'\r' || esc[0] == sep[0] || quoting(esc[0]))) {
            showBalloonTip(escapeChar, L"The escape character must be a single character and cannot be the same as the column separator or an enabled quoting character.");
            return false;
        }
        for (const auto& [id, edit, c] : { std::tuple(CsvSettings::TNR, encodeTNR, &tnr), std::tuple(CsvSettings::URL, encodeURL, &url) })
            if (encode == id && (c->length() != 1 || c->find_first_of(L"\n\r\t") == 0)) {
                showBalloonTip(edit, L"The encoding character must be a single character.");
                return false;
            }
        csv.separator = sep[0];
        if (escape->isChecked()       ) csv.escapeChar = esc[0];
        if (encode == CsvSettings::TNR) csv.encodeTNR  = tnr[0];
        if (encode == CsvSettings::URL) csv.encodeURL  = url[0];
        csv.replaceTab     = ws(replace[0]->text());
        csv.replaceLF      = ws(replace[1]->text());
        csv.replaceCR      = ws(replace[2]->text());
        csv.quote          = quote     ->isChecked();
        csv.apostrophe     = apostrophe->isChecked();
        csv.escape         = escape    ->isChecked();
        csv.preserveQuotes = preserve  ->isChecked();
        csv.keepSeparator  = keep      ->isChecked();
        csv.encodingStyle  = encode == CsvSettings::TNR ? CsvSettings::TNR : encode == CsvSettings::URL ? CsvSettings::URL : CsvSettings::Replace;
        return true;
    });

}


void ColumnsPlusPlusData::separatedValuesToTabs() {
    if (!csvDialog(*this)) return;

    const int codepage = sci.CodePage();
    const wchar_t activeEncode = csv.encodingStyle == CsvSettings::TNR ? csv.encodeTNR
                               : csv.encodingStyle == CsvSettings::URL ? csv.encodeURL
                                                                       : 0;
    const std::wstring commonStop = L"\t\n\r" + std::wstring(csv.escape, csv.escapeChar)
                                  + std::wstring(activeEncode && (!csv.escape || activeEncode != csv.escapeChar), activeEncode);
    const std::wstring stopUnquoted = commonStop + csv.separator;
    const std::wstring subTab = csv.encodingStyle == CsvSettings::TNR ? csv.encodeTNR + std::wstring(L"t")
                              : csv.encodingStyle == CsvSettings::URL ? csv.encodeURL + std::wstring(L"09")
                                                                      : csv.replaceTab;
    const std::wstring subLF  = csv.encodingStyle == CsvSettings::TNR ? csv.encodeTNR + std::wstring(L"n")
                              : csv.encodingStyle == CsvSettings::URL ? csv.encodeURL + std::wstring(L"0A")
                                                                      : csv.replaceLF;
    const std::wstring subCR  = csv.encodingStyle == CsvSettings::TNR ? csv.encodeTNR + std::wstring(L"r")
                              : csv.encodingStyle == CsvSettings::URL ? csv.encodeURL + std::wstring(L"0D")
                                                                      : csv.replaceCR;
    std::wstring subEnc;
    if (csv.encodingStyle == CsvSettings::TNR) subEnc = std::wstring(2, csv.encodeTNR);
    else if (csv.encodingStyle == CsvSettings::URL) {
        std::string s = fromWide(std::wstring(1, csv.encodeURL), codepage);
        for (auto c : s) {
            subEnc += csv.encodeURL;
            subEnc += L"0123456789ABCDEF"[(c >> 4) & 15];
            subEnc += L"0123456789ABCDEF"[c & 15];
        }
    }
    const std::wstring subEsc = (csv.encodingStyle == CsvSettings::TNR && csv.encodeTNR == csv.escapeChar)
                             || (csv.encodingStyle == CsvSettings::URL && csv.encodeURL == csv.escapeChar) ? subEnc : std::wstring(1, csv.escapeChar);
    const std::wstring subSep = (csv.encodingStyle == CsvSettings::TNR && csv.encodeTNR == csv.separator)
                             || (csv.encodingStyle == CsvSettings::URL && csv.encodeURL == csv.separator) ? subEnc : std::wstring(1, csv.separator);

    sci.BeginUndoAction();
    int selectionCount = sci.Selections();
    for (int selectionNumber = 0; selectionNumber < selectionCount; ++selectionNumber) {

        Scintilla::Position start = sci.SelectionNStart(selectionNumber);
        Scintilla::Position end = sci.SelectionNEnd(selectionNumber);
        if (start != end) sci.SetTargetRange(start, end);
        else if (selectionCount == 1) sci.TargetWholeDocument();
        else continue;

        const std::wstring s = toWide(sci.TargetText(), codepage);
        std::wstring t;
        for (size_t start_of_field = 0; start_of_field < s.length();) {

            size_t p = s.find_first_not_of(L' ', start_of_field);
            if (p == std::string::npos) {
                if (csv.preserveQuotes) t.append(s.length() - start_of_field, L' ');
                break;
            }
            if (csv.preserveQuotes) t.append(p - start_of_field, L' ');

            if ((s[p] == L'"' && csv.quote) || (s[p] == L'\'' && csv.apostrophe)) {
                wchar_t quote = s[p];
                const std::wstring stop = commonStop + quote;
                if (csv.preserveQuotes) t += quote;
                ++p;
                for (;;) {
                    size_t q = s.find_first_of(stop, p);
                    if (q == std::string::npos) {
                        t += s.substr(p);
                        p = s.length();
                        break;
                    }
                    t += s.substr(p, q - p);
                    p = q + 1;
                    if      (s[q] == '\t') t += subTab;
                    else if (s[q] == '\n') t += subLF;
                    else if (s[q] == '\r') t += subCR;
                    else if (s[q] == csv.escapeChar && csv.escape) {
                        if (p == s.length()) {
                            t += subEsc;
                            break;
                        }
                        else {
                            if (csv.preserveQuotes) t += subEsc;
                            if (s[p] == csv.escapeChar) {
                                t += subEsc;
                                ++p;
                            }
                            else if (s[p] == quote) {
                                t += quote;
                                ++p;
                            }
                        }
                    }
                    else if (s[q] == quote) {
                        if (csv.preserveQuotes) t += quote;
                        if (p < s.length() && s[p] == quote) {
                            t += quote;
                            ++p;
                        }
                        else break;
                    }
                    else if (csv.encodingStyle == CsvSettings::TNR) t += subEnc;
                    else /* URL-style encoding character */
                        t += p < s.length() - 1 && s[p] <= 'f' && s[p + 1] <= 'f' && std::isxdigit(s[p]) && std::isxdigit(s[p + 1])
                        ? subEnc : s.substr(q, 1);
                }
            }

            for (;;) {
                size_t q = s.find_first_of(stopUnquoted, p);
                if (q == std::wstring::npos || s[q] == csv.separator || s[q] == '\n' || s[q] == '\r') {
                    if (csv.preserveQuotes) t += s.substr(p, q - p);
                    else if (q > p) {
                        size_t u = s.find_last_not_of(' ', q - 1);
                        if (u != std::string::npos && u >= p) t += s.substr(p, u - p + 1);
                    }
                    if (q == std::wstring::npos) start_of_field = std::string::npos;
                    else {
                        if (s[q] == csv.separator && csv.keepSeparator) t += s[q];
                        t += s[q] == csv.separator ? '\t' : s[q];
                        start_of_field = q + 1;
                    }
                    break;
                }
                t += s.substr(p, q - p);
                p = q + 1;
                if (s[q] == L'\t') t += subTab;
                else if (s[q] == csv.escapeChar && csv.escape) {
                    if (p == s.length()) {
                        t += subEsc;
                        start_of_field = std::string::npos;
                        break;
                    }
                    if (csv.preserveQuotes) t += subEsc;
                    if      (s[p] == csv.escapeChar) { t += subEsc; ++p; }
                    else if (s[p] == csv.separator ) { t += subSep; ++p; }
                    else if (s[p] == '\n'          ) { t += subLF ; ++p; }
                    else if (s[p] == '\r'          ) { t += subCR ; ++p; }
                }
                else if (csv.encodingStyle == CsvSettings::TNR) t += subEnc;
                else /* URL-style encoding character */
                    t += p < s.length() - 1 && s[p] <= 'f' && s[p + 1] <= 'f' && std::isxdigit(s[p]) && std::isxdigit(s[p + 1])
                        ? subEnc : s.substr(q, 1);
            }

        }

        sci.ReplaceTarget(fromWide(t, codepage));
    }
    sci.EndUndoAction();
    if (settings.elasticEnabled) {
        DocumentData& dd = *getDocument();
        analyzeTabstops(dd);
        setTabstops(dd);
    }
}


bool isValidField(const std::wstring& s, const CsvSettings& csv, bool strict) {
    size_t p = s.find_first_not_of(' ');
    if (p == std::wstring::npos) return true;
    size_t q = s.find_last_not_of(' ');
    if ((s[p] == L'"' && csv.quote) || (s[p] == L'\'' && csv.apostrophe)) {
        if (p == q || s[p] != s[q]) return false;
        const std::wstring stop = csv.escape ? s.substr(p, 1) + csv.escapeChar : s.substr(p, 1);
        for (size_t i = p + 1; i = s.find_first_of(stop, i), i < q; i += 2)
            if (i == q - 1 || (s[i] == s[p] && s[i + 1] != s[p])) return false;
        return true;
    }
    std::wstring stop = std::wstring(L"\r\n") + csv.separator;
    if (strict && csv.quote     ) stop += L'"';
    if (strict && csv.apostrophe) stop += L'\'';
    if (csv.escape    ) stop += csv.escapeChar;
    for (size_t i = p + 1; i < q;) {
        size_t j = s.find_first_of(stop, i);
        if (j == std::string::npos) return true;
        if (s[j] != csv.escapeChar) return false;
        if (j == s.length() - 1) return false;
        else i = j + 2;
    }
    return true;
}


void ColumnsPlusPlusData::tabsToSeparatedValues() {
    if (!csvDialog(*this)) return;
    const int codepage = sci.CodePage();
    const std::string separator  = fromWide(std::wstring(1, csv.separator), codepage);
    const std::string escapeChar = fromWide(std::wstring(1, csv.escapeChar), codepage);
    sci.BeginUndoAction();
    int selectionCount = sci.Selections();
    for (int selectionNumber = 0; selectionNumber < selectionCount; ++selectionNumber) {
        Scintilla::Position start = sci.SelectionNStart(selectionNumber);
        Scintilla::Position end = sci.SelectionNEnd(selectionNumber);
        if (start != end) sci.SetTargetRange(start, end);
        else if (selectionCount == 1) sci.TargetWholeDocument();
        else continue;
        const std::wstring s = toWide(sci.TargetText(), codepage);
        std::string t;
        for (size_t p = 0;;) {
            size_t q = s.find_first_of(L"\t\n\r", p);
            std::wstring field = s.substr(p,
                csv.keepSeparator && q != std::string::npos && q != 0 && s[q] == L'\t' && s[q - 1] == csv.separator ? q - p - 1 : q - p);
            if (!field.empty()) {
                if (csv.encodingStyle == CsvSettings::TNR) {
                    for (size_t i = 0; i = field.find_first_of(csv.encodeTNR, i), i < field.length() - 1; ++i) {
                        switch (field[i + 1]) {
                        case 't' : field.replace(i, 2, L"\t"); break;
                        case 'n' : field.replace(i, 2, L"\n"); break;
                        case 'r' : field.replace(i, 2, L"\r"); break;
                        default  : if (field[i + 1] == csv.encodeTNR) field.erase(i, 1);
                        }
                    }
                }
                else if (csv.encodingStyle == CsvSettings::URL) {
                    for (size_t i = 0; i = field.find_first_of(csv.encodeURL, i), i < field.length() - 2; ++i) {
                        if (field[i + 1] > 'f' || !std::isxdigit(field[i + 1])) continue;
                        if (field[i + 2] > 'f' || !std::isxdigit(field[i + 2])) continue;
                        field[i] = static_cast<wchar_t>(stoi(field.substr(i + 1, 2), 0, 16));
                        field.erase(i + 1, 2);
                    }
                }
                bool reduces = field[0] == L' '
                            || field.back() == L' '
                            || (field[0] == L'"' && csv.quote)
                            || (field[0] == L'\'' && csv.apostrophe);
                if ((csv.preserveQuotes || !reduces) && isValidField(field, csv, !csv.preserveQuotes)) t += fromWide(field, codepage);
                else if (csv.quote || csv.apostrophe) {
                    const char quote = !csv.quote ? '\''
                                     : !csv.apostrophe ? '"'
                                     : std::count(field.begin(), field.end(), '"') > std::count(field.begin(), field.end(), '\'') ? '\'' : '"';
                    t += quote;
                    std::wstring w;
                    for (size_t i = 0; i < field.length(); ++i) {
                        if (field[i] == quote || (field[i] == csv.escapeChar && csv.escape)) w += field[i];
                        w += field[i];
                    }
                    t += fromWide(w, codepage);
                    t += quote;
                }
                else if (csv.escape) {
                    size_t firstNonBlank = field.find_first_not_of(' ');
                    if (firstNonBlank == std::string::npos)
                        for (size_t i = 0; i < field.length(); ++i) { t += escapeChar; t += ' '; }
                    else {
                        size_t lastNonBlank  = field.find_last_not_of(' ');
                        for (size_t i = 0; i < firstNonBlank; ++i) { t += escapeChar; t += ' '; }
                        std::wstring w;
                        for (size_t i = firstNonBlank; i <= lastNonBlank; ++i) {
                            if (field[i] == csv.separator || field[i] == csv.escapeChar || field[i] == L'\n' || field[i] == L'\r')
                                w += csv.escapeChar;
                            w += field[i];
                        }
                        t += fromWide(w, codepage);
                        for (size_t i = lastNonBlank + 1; i < field.length(); ++i) { t += escapeChar; t += ' '; }
                    }
                }
                else {
                    sci.EndUndoAction();
                    showError(nullptr, L"The selection cannot be converted without quotes or escape characters, "
                                                   L"but no quotes or escape charaters are enabled.", "Convert tabs to separated values");
                    return;
                }
            }
            if (q == std::string::npos) break;
            if (s[q] == '\t') t += separator;
                         else t += static_cast<char>(s[q]);
            p = q + 1;
        }
        sci.ReplaceTarget(t);
    }
    sci.EndUndoAction();
    if (settings.elasticEnabled) {
        DocumentData& dd = *getDocument();
        analyzeTabstops(dd);
        setTabstops(dd);
    }
}


void ColumnsPlusPlusData::tabsToSpaces() {

    if (!settings.elasticEnabled) {
        SendMessage(nppData._nppHandle, NPPM_MENUCOMMAND, 0, IDM_EDIT_TAB2SW);
        return;
    }

    DocumentData& dd = *getDocument();

    std::vector<std::pair<Scintilla::Position, Scintilla::Position>> selections;
    if (sci.SelectionEmpty()) selections.emplace_back(0, sci.Length());
    else {
        int n = sci.Selections();
        for (int i = 0; i < n; ++i) selections.emplace_back(sci.SelectionNStart(i), sci.SelectionNEnd(i));
        std::sort(selections.begin(), selections.end(),
            [](const std::pair<Scintilla::Position, Scintilla::Position>& x,
               const std::pair<Scintilla::Position, Scintilla::Position>& y) {return x.first > y.first; });
    }

    Scintilla::Line firstSelectedLine = sci.LineFromPosition(selections[selections.size() - 1].first);
    Scintilla::Line lastSelectedLine  = sci.LineFromPosition(selections[0].second);
    setTabstops(dd, firstSelectedLine, lastSelectedLine);

    const int blank1440 = sci.TextWidth(STYLE_DEFAULT, std::string(1440, ' ').data());
    sci.SetSearchFlags(Scintilla::FindOption::MatchCase);
    sci.BeginUndoAction();

    for (auto& sel : selections) {
        sci.SetTargetRange(sel.first, sel.second);
        std::string text = sci.TargetText();
        std::string repl;
        for (size_t i = 0;;) {
            size_t j = text.find_first_of('\t', i);
            if (j == std::string::npos) {
                repl += text.substr(i);
                break;
            }
            repl += text.substr(i, j - i);
            int width = sci.PointXFromPosition(sel.first + j + 1) - sci.PointXFromPosition(sel.first + j);
            int count = (width * 2880 + blank1440) / (2 * blank1440);
            repl += std::string(count, ' ');
            i = j + 1;
        }
        sci.ReplaceTarget(repl);
    }

    sci.EndUndoAction();
    analyzeTabstops(dd);
    setTabstops(dd);

}
