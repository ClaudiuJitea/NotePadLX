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

#include "Form.h"
#include "Numeric.h"


struct CalculationResultsInfo {

    ColumnsPlusPlusData& data;
    std::vector<double       > result_values;
    std::vector<NumericFormat> result_auto_formats;
    std::wstring showResults;
    std::string  copyResults;
    int  columns      = 0;
    int  numbers      = 0;
    bool isMean       = false;
    bool hasSpace     = false;

    CalculationResultsInfo(ColumnsPlusPlusData& data) : data(data) {}

    void renderCalculationResults(QLineEdit* edit) {
        showResults.clear();
        copyResults.clear();
        const std::string separator = data.calc.thousands == CalculateSettings::None ? ""
                                    : data.calc.thousands == CalculateSettings::Apostrophe ? "\'"
                                    : data.calc.thousands == CalculateSettings::Blank ? " "
                                    : data.settings.decimalSeparatorIsComma ? "." : ",";
        for (size_t i = 0; i < result_values.size(); ++i) {
            NumericFormat format = result_auto_formats[i];
            format.thousands = separator;
            if (!data.calc.autoDecimals) {
                format.maxDec = data.calc.decimalPlaces;
                format.minDec = data.calc.decimalsFixed ? format.maxDec : -1;
            }
            if (data.calc.timeSegments) format.timeEnable = 1 << (data.calc.timeSegments - 1);
            std::string s = data.formatNumber(result_values[i], format);
            if (!showResults.empty() && !s.empty()) showResults += L" | ";
            showResults += toWide(s, CP_UTF8);
            if (i > 0) copyResults += '\t';
            copyResults += s;
        }
        edit->setText(qs(showResults));
        edit->setCursorPosition(0);
    }

};


struct CalculateInfo {
    ColumnsPlusPlusData& data;
    exprtk::symbol_table<double> symbol_table;
    exprtk::expression<double> expression;
    exprtk::parser<double> parser;
    CalculateInfo(ColumnsPlusPlusData& data) : data(data) {}
};


static QButtonGroup* thousandsButtons(Form& form, QBoxLayout* in, const ColumnsPlusPlusData& data) {
    return form.radios(form.row(form.group("Thousands separator", in)), { { "thousandsNone", "N&one" },
        { "thousandsComma", data.settings.decimalSeparatorIsComma ? "&Period" : "&Comma" }, { "thousandsApostrophe", "&Apostrophe" }, { "thousandsBlank", "&Blank" } },
        data.calc.thousands);
}


static void calculationResultsDialog(CalculationResultsInfo& cri) {

    ColumnsPlusPlusData& data = cri.data;
    Form form("ColumnsPlusPlusResults", "Calculation results");

    const std::wstring message = (cri.isMean ? L"Mean" : L"Sum")
        + (cri.columns == 1 ? L" of " + std::to_wstring(cri.numbers) + L" values:"
                            : L"s of " + std::to_wstring(cri.numbers) + L" values in " + std::to_wstring(cri.columns) + L" columns:");
    form.label(form.top, qs(message), "message");
    auto* results = form.edit(form.top, "results", nullptr, L"");
    results->setReadOnly(true);
    results->setMinimumWidth(420);
    QFont font(QString::fromStdString(data.sci.StyleGetFont(0)));
    font.setPointSize(std::clamp(data.sci.StyleGetSize(0) + data.sci.Zoom(), 4, 24));
    font.setWeight(static_cast<QFont::Weight>(std::clamp(static_cast<int>(data.sci.StyleGetWeight(0)), 1, 999)));
    font.setItalic(data.sci.StyleGetItalic(0));
    font.setUnderline(data.sci.StyleGetUnderline(0));
    results->setFont(font);

    auto* thousands = thousandsButtons(form, form.top, data);

    auto* r = form.row(form.group("Decimal places"));
    auto* automatic = form.check(r, "autoDecimals", "A&utomatic", data.calc.autoDecimals);
    auto* places    = form.spin(r, "decimalPlaces", "&Decimal places:", 0, 16, data.calc.decimalPlaces);
    auto* suppress  = form.check(r, "suppressZeros", "Suppress trailing &zeros", !data.calc.decimalsFixed);

    static const char* const one[4] = { "&1 (d)", "&1 (h)", "&1 (m)", "&1 (s)" };
    auto* time = form.radios(form.row(form.group("Format as single number or as time")), { { "timeAuto", "Au&tomatic" },
        { "time1", one[std::clamp(data.timeScalarUnit, 0, 3)] },
        { "time2", data.timePartialRule == 0 ? "&2 (d:h)" : data.timePartialRule == 3 ? "&2 (m:s)" : "&2 (h:m)" },
        { "time3", data.timePartialRule < 2 ? "&3 (d:h:m)" : "&3 (h:m:s)" }, { "time4", "&4 (d:h:m:s)" } }, std::clamp(data.calc.timeSegments, 0, 4));

    bool& insert = cri.hasSpace ? data.calc.insert : data.calc.addLine;
    auto* insertBox = form.check(form.top, "insert", cri.hasSpace ? "&Insert these results in the last line of the selection."
        : "&Insert a line containing these results following the last line of the selection.", insert);

    auto update = [&] {
        data.calc.thousands    = static_cast<decltype(data.calc.thousands)>(thousands->checkedId());
        data.calc.timeSegments = time->checkedId();
        data.calc.autoDecimals = automatic->isChecked();
        places  ->setEnabled(!data.calc.autoDecimals);
        suppress->setEnabled(!data.calc.autoDecimals);
        if (!data.calc.autoDecimals) {
            data.calc.decimalPlaces = places->value();
            data.calc.decimalsFixed = !suppress->isChecked();
        }
        cri.renderCalculationResults(results);
    };
    update();
    QObject::connect(thousands, &QButtonGroup::idClicked, &form, update);
    QObject::connect(time     , &QButtonGroup::idClicked, &form, update);
    QObject::connect(automatic, &QCheckBox::clicked     , &form, update);
    QObject::connect(suppress , &QCheckBox::clicked     , &form, update);
    QObject::connect(places   , &QSpinBox::valueChanged , &form, update);
    QObject::connect(insertBox, &QCheckBox::clicked     , &form, [&](bool on) { insert = on; });

    form.label(form.top, "Copy these results to the clipboard?")->setAlignment(Qt::AlignCenter);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Yes | QDialogButtonBox::No, &form);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &form, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &form, &QDialog::reject);
    form.top->addWidget(buttons);
    if (form.exec() == QDialog::Accepted) data.sci.CopyText(cri.copyResults.length(), cri.copyResults.data());

}


static std::wstring enabledTimeString(int unit, int rule, int mask) {
    if (!(mask & 15)) mask = 1;
    std::wstring s = L"&Enabled (";
    if (mask & 1) s += (unit == 0 ? L"d, " : unit == 1 ? L"h, " : unit == 2 ? L"m, " : L"s, ");
    if (mask & 2) s += (rule == 0 ? L"d:h, " : rule == 3 ? L"m:s, " : L"h:m, ");
    if (mask & 4) s += (rule < 2 ? L"d:h:m, " : L"h:m:s, ");
    if (mask & 8) s += L"d:h:m:s)";
             else s = s.substr(0, s.length() - 2) + L')';
    return s;
}


static bool calculateDialog(CalculateInfo& ci) {

    ColumnsPlusPlusData& data = ci.data;
    Form form("ColumnsPlusPlusCalculate", "Calculate");

    auto* formula = form.history(form.row(), "formula", "&Formula:", data.calc.formulaHistory);
    auto* regex   = form.history(form.row(), "regex"  , "&Regex:"  , data.calc.regexHistory);
    auto* r = form.row();
    auto* matchCase     = form.check(r, "matchCase"    , "&Match case"          , data.calc.matchCase);
    auto* skipUnmatched = form.check(r, "skipUnmatched", "&Skip unmatched lines", data.calc.skipUnmatched);
    r->addStretch();

    auto* line = form.row();
    auto* thousands = thousandsButtons(form, line, data);
    r = form.row(form.group("Decimal places", line));
    auto* places   = form.spin(r, "decimalPlaces", "&Decimal places:", 0, 16, data.calc.decimalPlaces);
    auto* suppress = form.check(r, "suppressZeros", "Suppress trailing &zeros", !data.calc.decimalsFixed);

    line = form.row();
    r = form.row(form.group("Format as time", line));
    auto timeText = [&] { return qs(enabledTimeString(data.timeScalarUnit, data.timePartialRule, data.timeFormatEnable)); };
    auto* time = form.check(r, "formatAsTime", timeText().toUtf8(), data.calc.formatAsTime);
    form.button(r, "formats", "Formats&...", [&] {
        data.showTimeFormatsDialog();
        time->setText(timeText());
    });
    r = form.row(form.group("New column", line));
    auto* tabbed  = form.check(r, "tabbed" , "&Tabbed"         , data.calc.tabbed);
    auto* aligned = form.check(r, "aligned", "&Numeric aligned", data.calc.aligned);
    auto* left    = form.check(r, "left"   , "Insert at &left" , data.calc.left);

    return form.run("calculation-rows", [&] {
        if (!ci.parser.compile(formula->currentText().toStdString(), ci.expression)) {
            showBalloonTip(formula, toWide(ci.parser.get_error(0).diagnostic, CP_UTF8));
            return false;
        }
        if (!regex->currentText().isEmpty()) {
            RegularExpression rx(data.sci);
            const std::wstring error = rx.find(ws(regex->currentText()), matchCase->isChecked());
            if (!error.empty()) {
                showBalloonTip(regex, error);
                return false;
            }
        }
        updateComboHistory(formula, data.calc.formulaHistory);
        updateComboHistory(regex  , data.calc.regexHistory);
        data.calc.matchCase     = matchCase    ->isChecked();
        data.calc.skipUnmatched = skipUnmatched->isChecked();
        data.calc.thousands     = static_cast<decltype(data.calc.thousands)>(thousands->checkedId());
        data.calc.decimalPlaces = places       ->value();
        data.calc.decimalsFixed = !suppress    ->isChecked();
        data.calc.formatAsTime  = time         ->isChecked();
        data.calc.tabbed        = tabbed       ->isChecked();
        data.calc.aligned       = aligned      ->isChecked();
        data.calc.left          = left         ->isChecked();
        return true;
    });

}


void ColumnsPlusPlusData::accumulate(bool isMean) {

    auto rs = getRectangularSelection();
    if (!rs.size()) return;

    struct Column {
        double sum           = 0;
        int    decimalPlaces = 0;
        int    timeSegments  = 0;
        int    count         = 0;
    };
    std::vector<Column> column;
    Column total;
    int indexOfLastRowWithValues = -1;

    for (auto row : rs) {
        size_t columnNumber = 0;
        for (const auto& cell : row) {
            if (columnNumber >= column.size()) column.emplace_back();
            Column& col = column[columnNumber];
            ++columnNumber;
            auto [value, dp, ts] = parseNumber(cell.trim());
            if (!isfinite(value)) {
                if (cell.trim().find_first_of("0123456789") != std::string::npos) /* ambiguous: likely an error */ {
                    sci.SetSel(cell.left(), cell.right());
                    return;
                }
                continue;
            }
            col.sum += value;
            ++col.count;
            if (ts > col.timeSegments) col.timeSegments = ts;
            if (dp > col.decimalPlaces) col.decimalPlaces = dp;
            total.sum += value;
            ++total.count;
            if (ts > total.timeSegments) total.timeSegments = ts;
            if (dp > total.decimalPlaces) total.decimalPlaces = dp;
            indexOfLastRowWithValues = row.index;
        }
    }

    if (!total.count) {
        nplx::messageBox(isMean ? "Average Numbers" : "Add Numbers", "No numbers found in the selection.");
        return;
    }

    CalculationResultsInfo cri(*this);
    cri.isMean = isMean;
    cri.hasSpace = rs.back().text().find_first_not_of("\t ") == std::string::npos;
    for (Column& col : column) {
        NumericFormat format;
        if (col.count) {
            format.maxDec = col.decimalPlaces;
            if (col.timeSegments) format.timeEnable = timeFormatEnable;
            if (isMean) {
                format.maxDec += col.count == 1 ? 0 : col.count == 2 || col.count == 5 || col.count == 10 ? 1
                               : col.count == 20 || col.count == 25 || col.count == 50 || col.count == 100 ? 2 : 3;
                cri.result_values.push_back(col.sum / col.count);
            }
            else cri.result_values.push_back(col.sum);
            ++cri.columns;
            cri.numbers += col.count;
        }
        else {
            cri.result_values.push_back(std::numeric_limits<double>::quiet_NaN());
        }
        cri.result_auto_formats.push_back(format);
    }

    calculationResultsDialog(cri);

    if (cri.hasSpace ? !calc.insert : !calc.addLine) return;

    sci.BeginUndoAction();

    if (!cri.hasSpace) {
        const auto eolMode = sci.EOLMode();
        const std::string EOL = eolMode == Scintilla::EndOfLine::Cr ? "\r" : eolMode == Scintilla::EndOfLine::Lf ? "\n" : "\r\n";
        sci.InsertText(rs.bottom().en, EOL.data());
        rs.refit(true);
        if (!rs.topToBottom()) indexOfLastRowWithValues++;
    }

    auto answerRow = rs.back();
    auto& answer = cri.copyResults;

    if (answerRow.vsMin() == 0 || !settings.elasticEnabled) {
        if (column.size() == 1) {
            size_t space = answerRow.cpMax() - answerRow.cpMin() + answerRow.vsMax();
            answerRow.replace(space > answer.length() ? std::string(space - answer.length(), ' ') + answer : answer);
        }
        else answerRow.replace(std::string(answerRow.vsMin(), ' ') + answer);
    }
    else {
        auto modelRow = rs[indexOfLastRowWithValues];
        std::string model  = sci.StringOfRange(Scintilla::Span(sci.PositionFromLine(modelRow .line()), modelRow .cpMin()));
        std::string prefix = sci.StringOfRange(Scintilla::Span(sci.PositionFromLine(answerRow.line()), answerRow.cpMin()));
        if (settings.leadingTabsIndent) {
            size_t modelFirstNonTab = model.find_first_not_of('\t');
            size_t prefixFirstNonTab = prefix.find_first_not_of('\t');
            model = modelFirstNonTab == std::string::npos ? "" : model.substr(modelFirstNonTab);
            prefix = prefixFirstNonTab == std::string::npos ? "" : prefix.substr(prefixFirstNonTab);
        }
        auto modelTabs = std::count(model.begin(), model.end(), '\t');
        auto prefixTabs = std::count(prefix.begin(), prefix.end(), '\t');
        std::string leftPad;
        if (modelTabs > prefixTabs) {
            if (settings.leadingTabsIndent && prefix.length() == 0) leftPad = " ";
            leftPad += std::string(modelTabs - prefixTabs, '\t');
            size_t charsAfterLastTab = model.length() - model.find_last_of('\t') - 1;
            size_t padTabToLeft = charsAfterLastTab > 0
                                ? rs.blankCount(sci.PointXFromPosition(modelRow.cpMin()) - sci.PointXFromPosition(modelRow.cpMin() - charsAfterLastTab))
                                : 0;
            if (column.size() == 1) {
                size_t space = padTabToLeft + answerRow.vsMax() - answerRow.vsMin();
                if (space > answer.length()) leftPad += std::string(space - answer.length(), ' ');
            }
            else {
                leftPad += std::string(padTabToLeft, ' ');
            }
            answerRow.replace(leftPad + answer);
        }
        else {
            if (column.size() == 1) {
                size_t space = answerRow.vsMax();
                answerRow.replace(space > answer.length() ? std::string(space - answer.length(), ' ') + answer : answer);
            }
            else answerRow.replace(std::string(answerRow.vsMin(), ' ') + answer);
        }
    }

    rs.refit();
    sci.EndUndoAction();
}


void ColumnsPlusPlusData::calculate() {

    auto rs = getRectangularSelection();
    if (!rs.size()) return;

    CalculateInfo ci(*this);
    CalculateHistory history(*this);

    double exCount = rs.size();
    double exIndex = 0;
    double exMatch = 0;
    double exLine  = 0;
    double exThis  = 0;

    ExCol  exCol  (history);
    ExReg  exReg  (history);
    ExTab  exTab  (history);
    ExLast exLast (history);

    ci.symbol_table.add_variable("count", exCount);
    ci.symbol_table.add_variable("index", exIndex);
    ci.symbol_table.add_variable("match", exMatch);
    ci.symbol_table.add_variable("line" , exLine );
    ci.symbol_table.add_variable("this" , exThis );

    ci.symbol_table.add_function("col"  , exCol );
    ci.symbol_table.add_function("reg"  , exReg );
    ci.symbol_table.add_function("tab"  , exTab );
    ci.symbol_table.add_function("last" , exLast);

    ci.expression.register_symbol_table(ci.symbol_table);

    if (!calculateDialog(ci)) return;

    const std::string thousandsSeparator = calc.thousands == CalculateSettings::None ? ""
                                         : calc.thousands == CalculateSettings::Apostrophe ? "\'"
                                         : calc.thousands == CalculateSettings::Blank ? " "
                                         : settings.decimalSeparatorIsComma ? "." : ",";

    if (calc.regexHistory.size() && !calc.regexHistory.back().empty()) history.rx.find(calc.regexHistory.back(), calc.matchCase);

    size_t   matches   = 0;
    intptr_t maxLeft   = 0;
    intptr_t maxRight  = 0;
    intptr_t maxString = 0;

    struct Item {
        std::string text;
        intptr_t left  = 0;
        bool     align = false;
    };

    std::vector<Item> items;

    history.results .reserve(rs.size());
    history.skipMap .reserve(rs.size());
    history.skipFlag.reserve(rs.size());
    items           .reserve(rs.size());

    NumericFormat format;
    intptr_t      colonDecimalOffset = 0;

    format.maxDec    = calc.decimalPlaces;
    format.thousands = thousandsSeparator;
    if (calc.decimalsFixed) format.minDec = calc.decimalPlaces;
    if (calc.formatAsTime) {
        format.timeEnable  = timeFormatEnable;
        colonDecimalOffset = (timeScalarUnit - (timePartialRule == 0 ? 0 : timePartialRule == 3 ? 2 : 1)) * 3;
    }

    for (auto row : rs) {

        ++exIndex;
        exLine = static_cast<double>(row.line() + 1);
        history.push();
        items.emplace_back();
        if (history.rx.can_search()) {
            bool found;
            exThis = history.reg(0, 0, &found);
            if (found) exMatch = static_cast<double>(++matches);
            else {
                if (calc.skipUnmatched) {
                    history.skip();
                    continue;
                }
                exMatch = 0;
            }
        }
        else exThis = history.col(0, 0);
        double result = ci.expression.value();
        history.results.back() = result;
        Item& item = items.back();

        if (std::isfinite(result)) {
            item.text = formatNumber(result, format);
            intptr_t textLength = item.text.length();
            if (calc.aligned) {
                size_t cp = 0;
                size_t dp = 0;
                getNumericAlignment(item.text, cp, dp);
                item.left = cp == std::string::npos ? static_cast<intptr_t>(dp) - colonDecimalOffset : cp;
                if (item.left > maxLeft) maxLeft = item.left;
                if (textLength - item.left > maxRight) maxRight = textLength - item.left;
                item.align = true;
            }
            else if (textLength > maxString) maxString = textLength;
        }
        else {
            if (ci.expression.results().count()) {
                const auto& results = ci.expression.results();
                std::string s;
                bool lastWasNumeric = false;
                for (size_t i = 0; i < results.count(); ++i) {
                    auto r = results[i];
                    if (r.type == r.e_string) {
                        exprtk::igeneric_function<double>::generic_type::string_view sv(r);
                        s += std::string_view(sv.data_, sv.size());
                        lastWasNumeric = false;
                    }
                    else if (r.type == exprtk::type_store<double>::store_type::e_scalar) {
                        if (lastWasNumeric) s += calc.tabbed ? '\t' : ' ';
                        exprtk::igeneric_function<double>::generic_type::scalar_view sv(r);
                        if (std::isfinite(sv())) s += formatNumber(sv(), format);
                        lastWasNumeric = true;
                    }
                }
                item.text = s;
                if (maxString < static_cast<intptr_t>(s.length())) maxString = s.length();
            }
        }

    }

    if (maxString > maxLeft + maxRight) maxLeft = maxString - maxRight;
    int resultsIndex = 0;
    sci.BeginUndoAction();
    for (auto row : rs) {
        if (!history.skipped(resultsIndex)) {
            Item& item = items[resultsIndex];
            std::string s = item.text;
            if (calc.aligned && item.align) s = std::string(maxLeft - item.left, ' ') + s;
            if (!settings.elasticEnabled || !calc.tabbed) s += std::string(maxLeft + maxRight - s.length(), ' ');
            if (calc.left) {
                s += calc.tabbed ? '\t' : ' ';
                s += row.text();
                row.replace(s);
            }
            else {
                if (calc.tabbed) s = row.text().length() > 0 && row.text()[row.text().length() - 1] == '\t' ? s + '\t' : '\t' + s;
                else s = ' ' + s;
                s.insert(0, row.text());
                row.replace(s);
            }
        }
        ++resultsIndex;
    }
    rs.refit();
    sci.EndUndoAction();

}
