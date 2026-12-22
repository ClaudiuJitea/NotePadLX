// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024, 2025, 2026 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>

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
#include "RegularExpression.h"
#include "Form.h"
#include "Search.h"

#include <regex>
#include <string.h>

#include <QAbstractScrollArea>
#include <QEvent>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QToolButton>


namespace {

    struct SearchProgressInfo {

        ColumnsPlusPlusData&     data;
        std::string              find;
        const char*              message;
        std::vector<std::string> replace;
        RegularExpression        rx;
        bool                     selecting;
        bool                     usesK;

        Scintilla::Position partialStart;
        Scintilla::Position partialEnd;
        Scintilla::Position position;

        Scintilla::Position nullAt       = -1;     // used when expression contains \K to recognize non-advancing null matches
        intptr_t            count        = 0;

        SearchProgressInfo(ColumnsPlusPlusData& data) : data(data), rx(data.sci) {}

        bool scCounting();
        bool rxCounting();
        bool scReplacing();
        bool rxReplacing();
        void searchMultiple(bool replace, bool partial, bool before);

        bool (SearchProgressInfo::* task)();

    };


    std::wstring number(intptr_t n) { return ws(QLocale().toString(static_cast<qlonglong>(n))); }

} // end unnamed namespace


class RegexCalc {
public:

    class Formula {
    public:
        exprtk::expression<double> expression;
        NumericFormat format;
    };

    RegexCalcHistory history;
    exprtk::symbol_table<double> symbol_table;
    exprtk::parser<double>       parser;
    std::vector<Formula>         formula;
    std::vector<std::string>     replacement;
    double rcMatch = 0;
    double rcLine  = 0;
    double rcThis  = 0;
    RCReg  rcReg;
    RCSub  rcSub;
    RCLast rcLast;

    RegexCalc() : rcReg(history), rcSub(history), rcLast(history) {
        symbol_table.add_variable("match", rcMatch);
        symbol_table.add_variable("line" , rcLine );
        symbol_table.add_variable("this" , rcThis );
        symbol_table.add_function("reg"  , rcReg  );
        symbol_table.add_function("sub"  , rcSub  );
        symbol_table.add_function("last" , rcLast );
    }

    void clear() {
        formula.clear();
        replacement.clear();
        history.values.clear();
        history.results.clear();
        history.lastFiniteResult.clear();
        rcMatch = 0;
    }

};

SearchData::SearchData() { regexCalc = std::make_unique<RegexCalc>(); }
SearchData::~SearchData() {}

class SearchDialog : public Form {

    static constexpr int markStyles[6] = { 31, 25, 24, 23, 22, 21 };

    ColumnsPlusPlusData& data;
    SearchData&          searchData;

    QToolButton* splitButton(QBoxLayout* in, const char* name, const char* text) {
        auto* b = add(in, name, new QToolButton(this));
        b->setText(QString::fromUtf8(text));
        b->setPopupMode(QToolButton::MenuButtonPopup);
        b->setToolButtonStyle(Qt::ToolButtonTextOnly);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setFocusPolicy(Qt::StrongFocus);
        b->setMenu(new QMenu(b));
        return b;
    }

    void resetSteps() {
        searchData.nullAt   = -1;
        searchData.findStep = -1;
    }

    bool prepare() {
        updateSettings();
        std::wstring error = find->currentText().isEmpty() ? L"Enter something to find." : L"";
        if (error.empty() && searchData.mode == SearchData::Regex) {
            RegularExpression rx(data.sci);
            error = rx.find(ws(find->currentText()), searchData.matchCase);
        }
        if (!error.empty()) {
            showBalloonTip(find, error);
            return false;
        }
        updateComboHistory(find, searchData.findHistory);
        return true;
    }

    // Runs a search command; stepping: Find, Count and Replace keep the state of a stepwise search
    void command(bool stepping, bool replacing, const std::function<void()>& function) {
        data.runCommand([&] {
            if (!stepping) resetSteps();
            if (!prepare()) return;
            if (replacing) updateComboHistory(replace, searchData.replaceHistory);
            function();
            data.syncFindButton();
        });
    }

    void region(bool modify, bool remove);

    QIcon indicatorIcon(int indicator) const {
        auto color = [](Scintilla::Colour c) { return QColor(c & 255, (c >> 8) & 255, (c >> 16) & 255); };
        QPixmap pixmap(16, 16);
        pixmap.fill(color(data.sci.StyleGetBack(0)));
        QColor c = color(data.sci.IndicGetFore(indicator));
        c.setAlpha(std::clamp(static_cast<int>(data.sci.IndicGetAlpha(indicator)), 0, 255));
        QPainter(&pixmap).fillRect(pixmap.rect(), c);
        return pixmap;
    }

protected:

    bool event(QEvent* e) override {
        if (e->type() == QEvent::WindowDeactivate) {
            resetSteps();
            searchData.wrap = false;
        }
        return Form::event(e);
    }

public:

    QComboBox    *find, *replace, *indicator;
    QCheckBox    *backward, *wholeWord, *matchCase, *autoSet, *autoClearSelection, *autoClear;
    QButtonGroup *mode;
    QPushButton  *findButton;
    QLabel       *messageLabel;

    explicit SearchDialog(ColumnsPlusPlusData& data) : Form("ColumnsPlusPlusSearch", "Search in indicated region"), data(data), searchData(data.searchData) {

        setAttribute(Qt::WA_DeleteOnClose);

        auto* upper = row();
        auto* left  = new QVBoxLayout;
        auto* right = new QVBoxLayout;
        upper->addLayout(left, 1);
        upper->addLayout(right);
        auto* r = row(left);
        find = history(r, "findWhat", "&Find what:", searchData.findHistory);
        r = row(left);
        replace = history(r, "replaceWith", "Rep&lace with:", searchData.replaceHistory);
        for (QComboBox* c : { find, replace }) {
            c->setMinimumWidth(260);
            c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        }
        backward  = check(left, "backward" , "&Backward direction"   , searchData.backward);
        wholeWord = check(left, "wholeWord", "Match &whole word only", searchData.wholeWord);
        matchCase = check(left, "matchCase", "Match &case"           , searchData.matchCase);

        findButton = button(right, "find", "Find", [this] { command(true, false, [this] { this->data.searchFind(); }); });
        findButton->setDefault(true);
        auto* count = splitButton(right, "count", "Coun&t");
        connect(count, &QToolButton::clicked, this, [this] { command(true, false, [this] { this->data.searchCount(); }); });
        auto countAction = [&](const char* text, bool select, bool partial, bool before) {
            connect(count->menu()->addAction(text), &QAction::triggered, this, [=, this] {
                command(!select, false, [=, this] { this->data.searchCount(select, partial, before); });
            });
        };
        countAction("&Count"        , false, false, false);
        countAction("&Select All"   , true , false, false);
        countAction("Count &Before" , false, true , true );
        countAction("Count &After"  , false, true , false);
        countAction("Select B&efore", true , true , true );
        countAction("Select A&fter" , true , true , false);
        button(right, "replace", "&Replace", [this] { command(true, true, [this] { this->data.searchReplace(); }); });
        auto* all = splitButton(right, "replaceAll", "Replace &All");
        connect(all, &QToolButton::clicked, this, [this] { command(false, true, [this] { this->data.searchReplaceAll(); }); });
        auto replaceAction = [&](const char* text, bool partial, bool before) {
            connect(all->menu()->addAction(text), &QAction::triggered, this, [=, this] {
                command(false, true, [=, this] { this->data.searchReplaceAll(partial, before); });
            });
        };
        replaceAction("&Replace All"   , false, false);
        replaceAction("Replace &Before", true , true );
        replaceAction("Replace &After" , true , false);
        auto* clearHistory = all->menu()->addAction("&Clear History", this, [this] { searchData.regexCalc->clear(); });
        connect(all->menu(), &QMenu::aboutToShow, this, [this, clearHistory] {
            clearHistory->setVisible(searchData.regexCalc->replacement.size() > 1);
        });
        button(right, "help", "Help", [] { showHelp("search"); });
        button(right, "close", "Close", [this] { close(); });
        right->addStretch();

        r = row();
        mode = radios(group("Search Mode", r), { { "normal", "&Normal" }, { "extended", "E&xtended (\\n, \\r, \\t, \\0, \\x...)" },
                                                 { "regex", "Re&gular expression" } },
                      searchData.mode == SearchData::Normal ? 0 : searchData.mode == SearchData::Extended ? 1 : 2);
        auto* box = group("Selection \u2192 Region", r);
        r = row(box);
        button(r, "set"   , "&Set"   , [this] { region(false, false); });
        button(r, "add"   , "A&dd"   , [this] { region(true , false); });
        button(r, "remove", "Remo&ve", [this] { region(true , true ); });
        r = row(box);
        autoSet            = check(r, "autoSet"           , "A&uto set"  , searchData.autoSetSelection);
        autoClearSelection = check(r, "autoClearSelection", "Aut&o clear", searchData.autoClearSelection);

        r = row(group("&Indicator"));
        indicator = add(r, "indicator", new QComboBox(this));
        for (int i = 0; i < 6; ++i)
            indicator->addItem(indicatorIcon(markStyles[i]), i ? QString("Mark Style %1").arg(i) : QString("Find Mark Style"), markStyles[i]);
        if (searchData.enableCustomIndicator) indicator->addItem(indicatorIcon(searchData.customIndicator), "Custom Style", searchData.customIndicator);
        const int current = indicator->findData(searchData.indicator);
        indicator->setCurrentIndex(current < 0 ? indicator->count() - 1 : current);
        autoClear = check(r, "autoClear", "Cl&ear on close", searchData.autoClear);
        button(r, "clearNow", "Clear Now", [this] {
            this->data.runCommand([this] {
                resetSteps();
                this->data.sci.SetIndicatorCurrent(searchData.indicator);
                this->data.sci.IndicatorClearRange(0, this->data.sci.Length());
                this->data.syncFindButton();
            });
        });

        messageLabel = label(top, "", "message");

        auto modeChanged = [this] {
            updateSettings();
            backward ->setEnabled(searchData.mode != SearchData::Regex);
            wholeWord->setEnabled(searchData.mode != SearchData::Regex);
            resetSteps();
            this->data.runCommand([this] { this->data.syncFindButton(); });
        };
        backward ->setEnabled(searchData.mode != SearchData::Regex);
        wholeWord->setEnabled(searchData.mode != SearchData::Regex);
        connect(mode, &QButtonGroup::idClicked, this, modeChanged);
        for (QCheckBox* c : { backward, wholeWord, matchCase, autoSet, autoClearSelection, autoClear }) connect(c, &QCheckBox::clicked, this, modeChanged);
        for (QComboBox* c : { find, replace }) connect(c, &QComboBox::currentTextChanged, this, [this] { resetSteps(); });
        connect(indicator, &QComboBox::activated, this, [this](int i) {
            resetSteps();
            searchData.indicator = indicator->itemData(i).toInt();
            searchData.autoClear = i > 5;
            autoClear->setChecked(searchData.autoClear);
        });

        if (const RECT& last = searchData.dialogLastPosition; last.right > last.left && last.bottom > last.top)
            setGeometry(last.left, last.top, last.right - last.left, last.bottom - last.top);

    }

    void updateSettings() {
        searchData.mode = mode->checkedId() == 0 ? SearchData::Normal : mode->checkedId() == 1 ? SearchData::Extended : SearchData::Regex;
        searchData.backward           = backward          ->isChecked();
        searchData.wholeWord          = wholeWord         ->isChecked();
        searchData.matchCase          = matchCase         ->isChecked();
        searchData.autoClear          = autoClear         ->isChecked();
        searchData.autoClearSelection = autoClearSelection->isChecked();
        searchData.autoSetSelection   = autoSet           ->isChecked();
    }

    void done(int result) override {
        if (searchData.dialog == this) {
            updateSettings();
            const QRect g = geometry();
            searchData.dialogLastPosition = { g.left(), g.top(), g.left() + g.width(), g.top() + g.height() };
            data.runCommand([this] {
                data.sci.CallTipCancel();
                if (searchData.autoClear) {
                    data.sci.SetIndicatorCurrent(searchData.indicator);
                    data.sci.IndicatorClearRange(0, data.sci.Length());
                }
            });
            searchData.dialog = nullptr;
            searchData.regexCalc->clear();
        }
        Form::done(result);
    }

    ~SearchDialog() override { if (searchData.dialog == this) searchData.dialog = nullptr; }

};

void ColumnsPlusPlusData::syncFindButton() {
    if (!searchData.dialog) return;
    const bool backward = searchData.mode != SearchData::Regex && searchData.backward;
    const QString text = getSearchRegionStatus() == SearchRegionNotReady || searchData.wrap ? (backward ? "Find Last"     : "Find First")
                                                                                            : (backward ? "Find Previous" : "Find Next" );
    if (searchData.dialog->findButton->text() != text) searchData.dialog->findButton->setText(text);
}

void ColumnsPlusPlusData::showSearchDialog() {
    if (searchData.dialog) {
        searchData.dialog->raise();
        searchData.dialog->activateWindow();
        return;
    }
    if (searchData.enableCustomIndicator) {
        sci.IndicSetStyle(searchData.customIndicator, Scintilla::IndicatorStyle::FullBox);
        sci.IndicSetFore (searchData.customIndicator, searchData.customColor);
        sci.IndicSetAlpha(searchData.customIndicator, static_cast<Scintilla::Alpha>(searchData.customAlpha));
        sci.IndicSetUnder(searchData.customIndicator, true);
    }
    searchData.regexCalc->clear();
    searchData.nullAt   = -1;
    searchData.findStep = -1;
    searchData.dialog   = new SearchDialog(*this);
    syncFindButton();
    searchData.dialog->show();
    searchData.dialog->find->setFocus();
}

// NPLX: upstream takes the text apart with a std::wregex, which needs too much stack for long texts here
std::string expandExtendedSearchString(const std::wstring& s, UINT codepage) {
    std::string r;
    for (size_t i = 0; i < s.length();) {
        const size_t slash = std::min(s.find(L'\\', i), s.length());
        r += fromWide(s.substr(i, slash - i), codepage);
        if (slash == s.length()) break;
        i = slash + 1;
        const wchar_t e = i < s.length() ? s[i] : L' ';
        int base = 0;
        size_t most = 0;
        switch (e) {
        case L'\\': r += '\\'; ++i; continue;
        case L'0' : r += '\0'; ++i; continue;
        case L'n' : r += '\n'; ++i; continue;
        case L'r' : r += '\r'; ++i; continue;
        case L't' : r += '\t'; ++i; continue;
        case L'b' : base =  2; most = 8; break;
        case L'd' : base = 10; most = 3; break;
        case L'o' : base =  8; most = 3; break;
        case L'u' : base = 16; most = 4; break;
        case L'U' : base = 16; most = 6; break;
        case L'x' : base = 16; most = 2; break;
        }
        int c = 0;
        size_t n = 0;
        for (; n < most && i + 1 + n < s.length(); ++n) {
            const wchar_t d = s[i + 1 + n];
            const int value = d >= L'0' && d <= L'9' ? d - L'0' : d >= L'a' && d <= L'f' ? d - L'a' + 10 : d >= L'A' && d <= L'F' ? d - L'A' + 10 : 99;
            if (value >= base) break;
            c = c * base + value;
        }
        if (!n) {
            r += '\\';
            continue;
        }
        if (e == L'u' || e == L'U') {
            if (c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) r += fromWide(s.substr(slash, n + 2), codepage);
            else r += fromWide(std::wstring(1, static_cast<wchar_t>(c)), codepage);
        }
        else {
            c &= 0xFF;
            if (codepage == CP_UTF8 && c > 0x7F) {
                r += c < 0xC0 ? '\xC2' : '\xC3';
                r += static_cast<char>(0xBF & c);
            }
            else r += static_cast<char>(c);
        }
        i += n + 1;
    }
    return r;
}

bool updateSearchRegion(ColumnsPlusPlusData& data, bool modify = false, bool remove = false) {
    int n = data.sci.Selections();
    data.sci.SetIndicatorCurrent(data.searchData.indicator);
    data.sci.SetIndicatorValue(1);
    if (n < 2 && data.sci.SelectionEmpty() && !modify) {
        data.sci.IndicatorFillRange(0, data.sci.Length());
        return true;
    }
    bool postClear = data.searchData.autoClearSelection
                  || ( modify
                    && data.searchData.autoSetSelection
                    && ( data.sci.SelectionMode() != Scintilla::SelectionMode::Stream || n > 1 )
                    && ( data.sci.IndicatorValueAt(data.searchData.indicator, 0)
                      || ( data.sci.IndicatorEnd(data.searchData.indicator, 0) != 0
                        && data.sci.IndicatorEnd(data.searchData.indicator, 0) != data.sci.Length() ) ) );
    if (!modify) data.sci.IndicatorClearRange(0, data.sci.Length());
    if (remove)
         for (int i = 0; i < n; ++i) data.sci.IndicatorClearRange(data.sci.SelectionNStart(i), data.sci.SelectionNEnd(i) - data.sci.SelectionNStart(i));
    else for (int i = 0; i < n; ++i) data.sci.IndicatorFillRange (data.sci.SelectionNStart(i), data.sci.SelectionNEnd(i) - data.sci.SelectionNStart(i));
    if (postClear) data.sci.SetEmptySelection(data.sci.CurrentPos());
    return true;
}

void SearchDialog::region(bool modify, bool remove) {
    data.runCommand([&] {
        resetSteps();
        updateSettings();
        updateSearchRegion(data, modify, remove);
        data.syncFindButton();
    });
}

void setSearchMessage(const ColumnsPlusPlusData& data, const std::wstring& text) {
    if (data.searchData.dialog) data.searchData.dialog->messageLabel->setText(qs(text));
}

// NPLX: regular expressions are never given to Scintilla, so its error message for them isn't needed
void showSearchError(ColumnsPlusPlusData& data, Scintilla::Position found) {
    if (found < -1) setSearchMessage(data, L"An unidentified error occurred (SEARCHINTARGET returned " + std::to_wstring(found) + L").");
}


std::string prepareFind(ColumnsPlusPlusData& data) {
    if (data.searchData.mode != SearchData::Regex) {
        Scintilla::FindOption searchFlags = Scintilla::FindOption::None;
        if (data.searchData.wholeWord) searchFlags |= Scintilla::FindOption::WholeWord;
        if (data.searchData.matchCase) searchFlags |= Scintilla::FindOption::MatchCase;
        data.sci.SetSearchFlags(searchFlags);
    }
    return data.searchData.mode == SearchData::Extended
        ? expandExtendedSearchString(data.searchData.findHistory.back(), data.sci.CodePage())
        : fromWide(data.searchData.findHistory.back(), data.sci.CodePage());
}

bool doesRegexUseK(std::wstring_view r) {
    return r.find(L"\\K") != std::wstring::npos;  // false positives affect efficiency but not accuracy
}

std::vector<std::string> prepareReplace(ColumnsPlusPlusData& data) {
    const std::wstring& r = data.searchData.replaceHistory.back();
    UINT codepage = data.sci.CodePage();
    if (data.searchData.mode != SearchData::Regex)
        return { data.searchData.mode == SearchData::Extended ? expandExtendedSearchString(r, codepage) : fromWide(r, codepage) };
    std::vector<std::wstring> v;
    bool insideQuotes = false;
    int  depth = 0;
    v.emplace_back();
    for (size_t i = 0; i < r.length(); ++i) {
        if (insideQuotes) {
            if (r[i] == L'\'') insideQuotes = false;
            v.back() += r[i];
        }
        else if (depth) {
            switch (r[i]) {
            case L'\'' :
                insideQuotes = true;
                break;
            case L'(' :
                ++depth;
                break;
            case L')' :
                if (!--depth) v.emplace_back();
                break;
            }
            v.back() += r[i];
        }
        else {
            v.back() += r[i];
            switch (r[i]) {
            case L'(':
                if (i < r.length() - 2 && r.substr(i, 3) == L"(?=") {
                    i += 2;
                    v.emplace_back();
                    depth = 1;
                }
                break;
            case L'\\':
                if (i < r.length() - 1) v.back() += r[++i];
                break;
            }
        }
    }
    std::vector<std::string> rv;
    for (const auto& s : v) rv.push_back(fromWide(s, codepage));
    return rv;
}

bool prepareSubstitutions(ColumnsPlusPlusData& data, const std::vector<std::string>& sciRepl) {
    static const std::regex
        rxFormat("\\s*(\\d{1,2}[t]?|t)?(?:([.,])(?:((\\d{1,2})?-)?(\\d{1,2}))?)?\\s*:(.*)", std::regex::optimize);
    auto& rc = *data.searchData.regexCalc;
    if (sciRepl == rc.replacement) return true;
    rc.clear();
    if (sciRepl.size() == 1) return true;
    for (size_t i = 1; i < sciRepl.size(); i += 2) {
        auto& formula = rc.formula.emplace_back();
        formula.expression.register_symbol_table(rc.symbol_table);
        std::string s = sciRepl[i];
        std::smatch m;
        if (std::regex_match(s, m, rxFormat)) {
            if (m[1].matched) {
                if (std::isdigit(m[1].str()[0])) formula.format.leftPad = std::stoi(m[1]);
                if (!(std::isdigit(m[1].str().back()))) formula.format.timeEnable = data.timeFormatEnable;
                formula.format.minDec = -1;
                formula.format.maxDec = 0;
            }
            if (m[2].matched) {
                formula.format.maxDec = 6;
                if (m[5].matched) {
                    formula.format.minDec = formula.format.maxDec = std::stoi(m[5]);
                    if (m[3].matched) formula.format.minDec = m[4].matched ? std::stoi(m[4]) : -1;
                }
            }
            s = m[6];
        }
        if (!rc.parser.compile(s, formula.expression)) {
            auto error = rc.parser.get_error(0);
            std::wstring msg = L"Formula " + std::to_wstring((i + 1) / 2) + L": " + toWide(error.diagnostic, CP_UTF8);
            showBalloonTip(data.searchData.dialog->replace, msg);
            return false;
        }
    }
    rc.history.lastFiniteResult.insert(rc.history.lastFiniteResult.end(), rc.formula.size(), 0);
    rc.replacement = sciRepl;
    return true;
}


std::string calculateSubstitutions(ColumnsPlusPlusData& data, const RegularExpression& rx, Scintilla::Position found) {
    std::string r;
    auto& rc = *data.searchData.regexCalc;
    ++rc.rcMatch;
    rc.rcLine = static_cast<double>(data.sci.LineFromPosition(found) + 1);
    auto& values = rc.history.values.emplace_back();
    auto& results = rc.history.results.emplace_back();
    for (int i = 0; i < static_cast<int>(rx.size()); ++i) values.push_back(data.parseNumber(rx.str(i)));
    rc.rcThis = values[0];
    for (size_t i = 0; i < rc.replacement.size(); ++i) {
        if (i & 1) {
            rc.history.expressionIndex = (i - 1) / 2;
            auto& formula = rc.formula[(i - 1) / 2];
            double result = formula.expression.value();
            results.push_back(result);
            if (std::isfinite(result)) {
                r += data.formatNumber(result, formula.format);
            }
            else if (formula.expression.results().count()) {
                const auto& exResults = formula.expression.results();
                bool lastWasNumeric = false;
                for (size_t j = 0; j < exResults.count(); ++j) {
                    auto& rj = exResults[j];
                    if (rj.type == rj.e_string) {
                        exprtk::igeneric_function<double>::generic_type::string_view sv(rj);
                        r += std::string_view(sv.data_, sv.size());
                        lastWasNumeric = false;
                    }
                    else if (rj.type == exprtk::type_store<double>::store_type::e_scalar) {
                        if (lastWasNumeric) r += ' ';
                        exprtk::igeneric_function<double>::generic_type::scalar_view sv(rj);
                        r += data.formatNumber(sv(), formula.format);
                        lastWasNumeric = true;
                    }
                }
            }
        }
        else r += rc.replacement[i];
    }
    for (size_t i = 0; i < results.size(); ++i) if (std::isfinite(results[i])) rc.history.lastFiniteResult[i] = results[i];
    return r;
}

bool convertSelectionToSearchRegion(ColumnsPlusPlusData& data) {
    int n = data.sci.Selections();
    if (data.searchData.autoSetSelection && n < 2 && data.sci.SelectionEmpty()) {
        data.sci.SetIndicatorCurrent(data.searchData.indicator);
        data.sci.SetIndicatorValue(1);
        data.sci.IndicatorFillRange(0, data.sci.Length());
        return true;
    }
    RectangularSelection rs(data);
    if (rs.size() || (n < 2 && rs.anchor().ln == rs.caret().ln)) {
        rs.extend();
        if (!rs.size()) return false;
        n = data.sci.Selections();
    }
    for (int i = 0;; ++i) {
        if (i >= n) {
            showError(data.searchData.dialog, L"Could not construct a search region from this selection.", "Search in indicated region");
            return false;
        }
        if (data.sci.SelectionNStart(i) < data.sci.SelectionNEnd(i)) break;
    }
    data.sci.SetIndicatorCurrent(data.searchData.indicator);
    data.sci.IndicatorClearRange(0, data.sci.Length());
    data.sci.SetIndicatorValue(1);
    for (int i = 0; i < n; ++i) data.sci.IndicatorFillRange(data.sci.SelectionNStart(i), data.sci.SelectionNEnd(i) - data.sci.SelectionNStart(i));
    if (data.searchData.autoClearSelection) data.sci.SetEmptySelection(data.sci.CurrentPos());
    return true;
}

void showRange(ColumnsPlusPlusData& data, Scintilla::Position foundStart, Scintilla::Position foundEnd) {
    Scintilla::Line foundLine = data.sci.LineFromPosition(foundStart);
    data.sci.SetVisiblePolicy(Scintilla::VisiblePolicy::Slop, 3 * static_cast<int>(data.sci.LinesOnScreen()) / 4);
    data.sci.EnsureVisibleEnforcePolicy(foundLine);
    int pxStart    = data.sci.PointXFromPosition(foundStart);
    int pxEnd      = data.sci.PointXFromPosition(foundEnd);
    int pxLine     = data.sci.PointXFromPosition(data.sci.PositionFromLine(foundLine));
    int pxOffset   = data.sci.XOffset();
    int marginLeft = pxOffset + pxLine;
    auto* view = qobject_cast<QAbstractScrollArea*>(static_cast<QWidget*>(data.activeScintilla));
    int scintillaTextWidth = (view ? view->viewport()->width() : 0) - marginLeft - data.sci.MarginRight();
    if (pxStart < marginLeft || pxEnd > scintillaTextWidth + marginLeft) {
        if (pxEnd - pxLine <= scintillaTextWidth) data.sci.SetXOffset(0);
        else {
            int available = scintillaTextWidth - pxEnd + pxStart;
            if (available <= 0) data.sci.ScrollRange(foundStart, foundEnd);
            else data.sci.SetXOffset(pxStart - pxLine - (data.searchData.backward && data.searchData.mode != SearchData::Regex
                ? std::max(available / 2, available - 5 * data.sci.TextWidth(STYLE_DEFAULT, " "))
                : std::min(available / 2, 5 * data.sci.TextWidth(STYLE_DEFAULT, " "))));
        }
    }
    data.sci.SetSel(foundStart, foundEnd);
    data.sci.ChooseCaretX();
}


// Main dialog button command functions


void ColumnsPlusPlusData::searchCount(bool select, bool partial, bool before) {
    SearchProgressInfo spi(*this);
    spi.selecting = select;
    spi.searchMultiple(false, partial, before);
    if (select && spi.count) sci.SetMainSelection(0);
    setSearchMessage(*this,
        spi.count == 0 ? std::wstring(select ? L"No matches selected." : L"No matches found.")
      : spi.count == 1 ? std::wstring(select ? L"One match selected."  : L"One match found." )
      : number(spi.count) + (select ? L" matches selected." : L" matches found.") );
}


void ColumnsPlusPlusData::searchFind(bool postReplace) {
    bool fullSearch = searchData.wrap;
    Scintilla::Position documentLength = sci.Length();
    SearchRegionStatus srs = getSearchRegionStatus();
    if (srs != SearchRegionReady) {
        if (!convertSelectionToSearchRegion(*this)) return;
        fullSearch = srs == SearchRegionNotReady;
    }
    searchData.wrap = false;
    if (fullSearch) searchData.nullAt = -1;
    bool backward = searchData.mode != SearchData::Regex && searchData.backward;
    sci.CallTipCancel();
    Scintilla::Position cpFrom = fullSearch ? (backward ? documentLength : 0)
                               : backward   ? std::min(sci.Anchor(), sci.CurrentPos())
                                            : std::max(sci.Anchor(), sci.CurrentPos());
    Scintilla::Position cpTo;
    if (searchData.mode == SearchData::Regex) {
        RegularExpression rx(sci);
        rx.find(searchData.findHistory.back(), searchData.matchCase);
        for (;;) {
            cpTo = sci.IndicatorEnd(searchData.indicator, cpFrom);
            if (sci.IndicatorValueAt(searchData.indicator, cpFrom)) {
                Scintilla::Position start = sci.IndicatorStart(searchData.indicator, cpFrom);
                while (rx.search(cpFrom, cpTo, start)) {
                    Scintilla::Position found  = rx.position();
                    Scintilla::Position length = rx.length(0);
                    if (length == 0 && found == searchData.nullAt) {
                        if (cpFrom >= cpTo) break;
                        ++cpFrom;
                        continue;
                    }
                    showRange(*this, found, found + length);
                    if (length == 0) {
                        searchData.nullAt = found;
                        sci.CallTipShow(found, "^ zero length match");
                    }
                    setSearchMessage(*this, !postReplace ? L"" : L"Match replaced; next match found.");
                    searchData.findStep = cpFrom;
                    return;
                }
            }
            if (cpTo == documentLength) break;
            cpFrom = cpTo;
            rx.invalidate();
        }
        searchData.findStep = -1;
    }
    else {
        std::string sciFind = prepareFind(*this);
        for (;;) {
        cpTo = backward ? sci.IndicatorStart(searchData.indicator, cpFrom - 1) : sci.IndicatorEnd(searchData.indicator, cpFrom);
        if (sci.IndicatorValueAt(searchData.indicator, backward ? cpTo : cpFrom)) {
            sci.SetTargetRange(cpFrom, cpTo);
            Scintilla::Position found = sci.SearchInTarget(sciFind);
            if (found >= 0) {
                showRange(*this, found, sci.TargetEnd());
                setSearchMessage(*this, !postReplace ? L""
                                      : backward     ? L"Match replaced; previous match found."
                                                     : L"Match replaced; next match found.");
                return;
            }
            if (found < -1) return showSearchError(*this, found);
        }
        if (backward ? cpTo == 0 : cpTo == documentLength) break;
        cpFrom = cpTo;
        }
    }
    setSearchMessage(*this, postReplace ? L"Match replaced; no more matches found."
                          : fullSearch  ? L"No matches found." : L"No more matches found.");
    searchData.wrap = true;
}


void ColumnsPlusPlusData::searchReplace() {
    std::vector<std::string> sciRepl = prepareReplace(*this);
    if (!prepareSubstitutions(*this, sciRepl)) return;
    if (getSearchRegionStatus() != SearchRegionReady) return searchFind();
    Scintilla::Position anchor = sci.Anchor();
    Scintilla::Position caret  = sci.CurrentPos();
    Scintilla::Position start  = std::min(anchor, caret);
    Scintilla::Position end    = std::max(anchor, caret);
    if (!sci.IndicatorValueAt(searchData.indicator, start)) return searchFind();
    if (replaceStaysPut && anchor == caret && searchData.findStep == -1 && searchData.nullAt == caret) return searchFind();
    sci.CallTipCancel();
    if (searchData.mode == SearchData::Regex) {
        Scintilla::Position regionStart = sci.IndicatorStart(searchData.indicator, start);
        Scintilla::Position regionEnd   = sci.IndicatorEnd(searchData.indicator, start);
        Scintilla::Position cpMin       = searchData.findStep < 0 ? start : searchData.findStep;
        RegularExpression rx(sci);
        rx.find(searchData.findHistory.back(), searchData.matchCase);
        if (rx.search(cpMin, regionEnd, regionStart) && rx.position() == start && rx.length(0) == end - start) {
            std::string r = rx.format(sciRepl.size() == 1 ? sciRepl[0] : calculateSubstitutions(*this, rx, start));
            sci.SetTargetRange(start, end);
            sci.ReplaceTarget(r);
            sci.SetIndicatorCurrent(searchData.indicator);
            sci.SetIndicatorValue(1);
            sci.IndicatorFillRange(start, r.length());
            caret = start + r.length();
            searchData.nullAt = start == end ? caret : -1;
            showRange(*this, caret, caret);
            setSearchMessage(*this, L"Match replaced.");
            searchData.findStep = -1;
            searchData.wrap     = false;
            if (!replaceStaysPut) searchFind(true);
            return;
        }
        else return searchFind();
    }
    else {
        std::string sciFind = prepareFind(*this);
        sci.SetTargetRange(start, sci.IndicatorEnd(searchData.indicator, start));
        Scintilla::Position found = sci.SearchInTarget(sciFind);
        if (found == start && sci.TargetEnd() == end) {
            std::string r = sciRepl[0];
            Scintilla::Position replacementLength = sci.ReplaceTarget(r);
            sci.SetIndicatorCurrent(searchData.indicator);
            sci.SetIndicatorValue(1);
            sci.IndicatorFillRange(start, replacementLength);
            caret = searchData.backward ? start : start + replacementLength;
            showRange(*this, caret, caret);
            setSearchMessage(*this, L"Match replaced.");
            searchData.wrap = false;
            if (!replaceStaysPut) searchFind(true);
            return;
        }
        if (found >= -1) return searchFind();
        showSearchError(*this, found);
    }
}


void ColumnsPlusPlusData::searchReplaceAll(bool partial, bool before) {
    SearchProgressInfo spi(*this);
    spi.replace = prepareReplace(*this);
    if (!prepareSubstitutions(*this, spi.replace)) return;
    spi.selecting = false;
    spi.searchMultiple(true, partial, before);
    searchData.regexCalc->clear();
    if (spi.count > 0) {
        if (settings.elasticEnabled) {
            DocumentData& dd = *getDocument();
            analyzeTabstops(dd);
            setTabstops(dd);
        }
    }
    setSearchMessage(*this,
        spi.count == 0 ? std::wstring(L"No matches found.")
      : spi.count == 1 ? std::wstring(L"One replacement made." )
      : number(spi.count) + L" replacements made." );
}


// SearchProgressInfo member functions


void SearchProgressInfo::searchMultiple(bool replacing, bool partial, bool before) {

    auto& sci = data.sci;

    ColumnsPlusPlusData::SearchRegionStatus srs = data.getSearchRegionStatus();
    if (srs != ColumnsPlusPlusData::SearchRegionReady) {
        if (!convertSelectionToSearchRegion(data)) return;
        data.searchData.wrap = srs == ColumnsPlusPlusData::SearchRegionNotReady;
    }
    sci.CallTipCancel();

    partialStart = partial && !before ? sci.SelectionEnd() : 0;
    partialEnd = partial && before ? sci.SelectionStart() : sci.Length();
    position = partialStart;
    message = replacing ? "Matches replaced" : selecting ? "Matches selected" : "Matches found";

    if (data.searchData.mode == SearchData::Regex) {
        task = replacing ? &SearchProgressInfo::rxReplacing : &SearchProgressInfo::rxCounting;
        usesK = doesRegexUseK(data.searchData.findHistory.back());
        rx.find(data.searchData.findHistory.back(), data.searchData.matchCase);
    }
    else {
        task = replacing ? &SearchProgressInfo::scReplacing : &SearchProgressInfo::scCounting;
        find = prepareFind(data);
    }

    if (replacing) sci.BeginUndoAction();

    unsigned long long tickBefore, tickAfter;
    Scintilla::Position posBefore = partialStart;
    tickBefore = GetTickCount64();
    double tickLimit = 2;
    while ((this->*task)()) {
        tickAfter = GetTickCount64();
        if (tickAfter - tickBefore < 20 || position == posBefore) continue;
        double projected =
            static_cast<double>(partialEnd - position) * static_cast<double>(tickAfter - tickBefore)
            / (1000 * static_cast<double>(position - posBefore));
        if (projected > tickLimit) {
            progressDialog("ColumnsPlusPlusSearchProgress", QString("Search progress - %1").arg(message), [this](long long& at, long long& of) {
                const bool more = (this->*task)();
                at = position - partialStart;
                of = partialEnd - partialStart;
                return more;
            });
            break;
        }
        posBefore = position;
        tickBefore = tickAfter;
    }

    if (replacing) sci.EndUndoAction();

}


bool SearchProgressInfo::scCounting() {
    auto& sci = data.sci;
    auto& searchData = data.searchData;
    if (!sci.IndicatorValueAt(searchData.indicator, position)) {
        position = sci.IndicatorEnd(searchData.indicator, position);
        if (position >= partialEnd) return false;
    }
    Scintilla::Position indicatorEnd = sci.IndicatorEnd(searchData.indicator, position);
    sci.SetTargetRange(position, indicatorEnd);
    Scintilla::Position found = sci.SearchInTarget(find);
    if (found >= 0) {
        position = sci.TargetEnd();
        if (position > partialEnd) return false;
        ++count;
        if (selecting) {
            if (count == 1) sci.SetSel(found, position);
            else sci.AddSelection(position, found);
        }
    }
    else if (found < -1) {
        showSearchError(data, found);
        return false;
    }
    else position = indicatorEnd;
    return position < partialEnd;
}


bool SearchProgressInfo::rxCounting() {
    auto& sci = data.sci;
    auto& searchData = data.searchData;
    Scintilla::Position start;
    if (sci.IndicatorValueAt(searchData.indicator, position)) {
        start = sci.IndicatorStart(searchData.indicator, position);
    }
    else {
        position = start = sci.IndicatorEnd(searchData.indicator, position);
        if (position >= partialEnd) return false;
    }
    Scintilla::Position indicatorEnd = sci.IndicatorEnd(searchData.indicator, position);
    rx.invalidate();
    if (rx.search(position, indicatorEnd, start)) {
        Scintilla::Position found  = rx.position(0);
        Scintilla::Position length = rx.length();
        if (length == 0) {
            if (usesK) {
                if (found == nullAt) {
                    position = found + 1;
                    return position < partialEnd;
                }
                nullAt = position = found;
            }
            else position = found + 1;
        }
        else position = found + length;
        if (found + length > partialEnd) return false;
        ++count;
        if (selecting) {
            if (count == 1) sci.SetSel(found, found + length);
            else sci.AddSelection(found + length, found);
        }
    }
    else position = indicatorEnd;
    return position < partialEnd;
}


bool SearchProgressInfo::scReplacing() {
    auto& sci = data.sci;
    auto& searchData = data.searchData;
    if (!sci.IndicatorValueAt(searchData.indicator, position)) {
        position = sci.IndicatorEnd(searchData.indicator, position);
        if (position >= partialEnd) return false;
    }
    Scintilla::Position indicatorEnd = sci.IndicatorEnd(searchData.indicator, position);
    sci.SetTargetRange(position, indicatorEnd);
    Scintilla::Position found = sci.SearchInTarget(find);
    if (found >= 0) {
        position = sci.TargetEnd();
        if (position > partialEnd) return false;
        ++count;
        Scintilla::Position oldLength = position - found;
        Scintilla::Position newLength = sci.ReplaceTarget(replace[0]);
        position     += newLength - oldLength;
        indicatorEnd += newLength - oldLength;
        partialEnd   += newLength - oldLength;
        sci.SetIndicatorCurrent(searchData.indicator);
        sci.SetIndicatorValue(1);
        sci.IndicatorFillRange(found, newLength);
    }
    else if (found < -1) {
        showSearchError(data, found);
        return false;
    }
    else position = indicatorEnd;
    return position < partialEnd;
}


bool SearchProgressInfo::rxReplacing() {
    auto& sci = data.sci;
    auto& searchData = data.searchData;
    Scintilla::Position start;
    if (sci.IndicatorValueAt(searchData.indicator, position)) {
        start = sci.IndicatorStart(searchData.indicator, position);
    }
    else {
        position = start = sci.IndicatorEnd(searchData.indicator, position);
        if (position >= partialEnd) return false;
    }
    Scintilla::Position indicatorEnd = sci.IndicatorEnd(searchData.indicator, position);
    rx.invalidate();
    if (rx.search(position, indicatorEnd, start)) {
        Scintilla::Position found  = rx.position(0);
        Scintilla::Position length = rx.length();
        if (length == 0) {
            if (usesK) {
                if (found == nullAt) {
                    position = found + 1;
                    return position < partialEnd;
                }
                nullAt = position = found;
            }
            else position = found + 1;
        }
        else position = found + length;
        if (found + length > partialEnd) return false;
        ++count;
        std::string r = rx.format(replace.size() == 1 ? replace[0] : calculateSubstitutions(data, rx, found));
        sci.SetTargetRange(found, found + length);
        sci.ReplaceTarget(r);
        position     += r.length() - length;
        indicatorEnd += r.length() - length;
        partialEnd   += r.length() - length;
        sci.SetIndicatorCurrent(searchData.indicator);
        sci.SetIndicatorValue(1);
        sci.IndicatorFillRange(found, r.length());
    }
    else position = indicatorEnd;
    return position < partialEnd;
}
