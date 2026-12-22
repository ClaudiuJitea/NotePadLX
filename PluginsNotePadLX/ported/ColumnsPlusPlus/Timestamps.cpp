// This file is part of Columns++ for Notepad++.
// Copyright 2024, 2026 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>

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

#include "Timestamps.h"
#include "Form.h"
#include "Locales.h"

#include <format>
#include <optional>

#include <QRegularExpression>




namespace {

// helper routines for the dialog

std::optional<int64_t> utcTime(const QString& text) {
    static const QRegularExpression rx(R"(^\s*(\d{4})-(\d\d?)-(\d\d?)(?:\s+(\d\d?):(\d\d?):(\d\d?)(?:\.(\d{1,7})\d*)?)?\s*$)");
    const auto m = rx.match(text);
    if (!m.hasMatch()) return {};
    const std::chrono::year_month_day ymd = std::chrono::year(m.captured(1).toInt()) / m.captured(2).toInt() / m.captured(3).toInt();
    const int h = m.captured(4).toInt(), min = m.captured(5).toInt(), sec = m.captured(6).toInt();
    if (!ymd.ok() || h > 23 || min > 59 || sec > 60) return {};
    const auto minutes = std::chrono::sys_days(ymd) + std::chrono::hours(h) + std::chrono::minutes(min);
    return sysToUtc(SysTicks(minutes).time_since_epoch().count()) + sec * 10000000LL + m.captured(7).leftJustified(7, '0').toLongLong();
}

int64_t utcUnit(const QString& text) {
    bool ok;
    const double parsed = text.trimmed().toDouble(&ok);
    return !ok || !(parsed > 0 && parsed < 4e10) ? 0 : static_cast<int64_t>(std::round(parsed * 1e7));
}

QString epochText(int64_t t) { return QString::fromStdString(std::format("{0:%F} {0:%T}", UtcTicks(Ticks(t)))); }

struct ZoneChooser {

    const TimestampsCommon& tsc;
    QComboBox *region, *zone;

    void fillZones(const std::wstring& selected) {
        zone->clear();
        if (const auto r = tsc.zones.find(ws(region->currentText())); r != tsc.zones.end())
            for (const auto& z : r->second) zone->addItem(qs(z.first));
        zone->setCurrentIndex(std::max(0, zone->findText(qs(selected))));
    }

    ZoneChooser(const TimestampsCommon& tsc, Form& form, QBoxLayout* in, const char* regionName, const char* zoneName, const std::wstring& initial) : tsc(tsc) {
        region = form.add(in, regionName, new QComboBox(&form));
        zone   = form.add(in, zoneName  , new QComboBox(&form));
        for (QComboBox* c : { region, zone }) c->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        for (const auto& r : tsc.zones) region->addItem(qs(r.first));
        const size_t slash = std::min(initial.find(L'/'), initial.length());
        const int current = region->findText(qs(slash ? initial.substr(0, slash) : L"(none)"));
        region->setCurrentIndex(std::max(0, current));
        fillZones(slash < initial.length() ? initial.substr(slash + 1) : L"UTC");
        QObject::connect(region, &QComboBox::currentIndexChanged, &form, [this] { fillZones(L""); });
    }

    std::wstring name() const { return ws(region->currentText() + '/' + zone->currentText()); }

    void setEnabled(bool on) { region->setEnabled(on); zone->setEnabled(on); }

};

struct CounterFields {

    static constexpr TimestampSettings::CounterType types[5] = { TimestampSettings::CounterType::Unix, TimestampSettings::CounterType::File,
        TimestampSettings::CounterType::Ex00, TimestampSettings::CounterType::Ex04, TimestampSettings::CounterType::custom };

    QButtonGroup* type;
    QLineEdit    *epoch, *unit;
    QCheckBox*    leap;
    TimestampSettings::CounterSpec spec;

    CounterFields(Form& form, QBoxLayout* choices, QBoxLayout* fields, bool from, const TimestampSettings::Counter& counter) : spec(counter.custom) {
        const int current = static_cast<int>(std::find(types, types + 5, counter.type) - types);
        type = from ? form.radios(choices, { { "fromUnix", "&Unix time" }, { "fromFile", "&Windows filetime" }, { "from1900", "Excel (&1900)" },
                                             { "from1904", "Excel (1&904)" }, { "fromCustom", "Cus&tom" } }, current)
                    : form.radios(choices, { { "toUnix", "Uni&x time" }, { "toFile", "Windows &filetime" }, { "to1900", "Excel (19&00)" },
                                             { "to1904", "Excel (190&4)" }, { "toCustom", "Cust&om" } }, current);
        auto* r = form.row(fields);
        epoch = form.edit(r, from ? "fromEpoch" : "toEpoch", "Epoch:", ws(epochText(spec.epoch)));
        unit  = form.edit(r, from ? "fromUnit"  : "toUnit" , "Unit:" , ws(QString::number(static_cast<double>(spec.unit) * 1e-7, 'f', 7)));
        form.label(r, "seconds");
        leap  = form.check(fields, from ? "fromLeap" : "toLeap", "Include leap seconds in count", spec.leap);
    }

    TimestampSettings::CounterType chosen() const { return types[std::max(0, type->checkedId())]; }

    void enable(bool on) {
        for (QAbstractButton* b : type->buttons()) b->setEnabled(on);
        const bool custom = on && chosen() == TimestampSettings::CounterType::custom;
        epoch->setEnabled(custom);
        unit ->setEnabled(custom);
        leap ->setEnabled(custom);
    }

    bool validate() {
        if (chosen() != TimestampSettings::CounterType::custom) return true;
        const auto e = utcTime(epoch->text());
        if (!e) {
            showBalloonTip(epoch, L"Enter a valid epoch in yyyy-mm-dd hh:mm:ss.xxxxxxx format.");
            return false;
        }
        const int64_t u = utcUnit(unit->text());
        if (u <= 0) {
            showBalloonTip(unit, L"Enter a valid clock tick unit in seconds.");
            return false;
        }
        spec = { *e, u, leap->isChecked() };
        return true;
    }

    void save(TimestampSettings::Counter& counter) const {
        counter.type = chosen();
        if (counter.type == TimestampSettings::CounterType::custom) counter.custom = spec;
    }

};

enum Action { Cancelled, ToCounter, ToDatetime };

Action timestampsDialog(ColumnsPlusPlusData& data, const TimestampsCommon& tsc) {

    using DatePriority = TimestampSettings::DatePriority;
    using DateFormat   = TimestampSettings::DateFormat;
    static constexpr DatePriority priorities[4] = { DatePriority::ymd, DatePriority::mdy, DatePriority::dmy, DatePriority::custom };
    static constexpr DateFormat   formats   [4] = { DateFormat::iso8601, DateFormat::localeShort, DateFormat::localeLong, DateFormat::custom };

    TimestampSettings& ts = data.timestamps;
    Form form("ColumnsPlusPlusTimestamps", "Timestamp conversion");

    auto* box = form.group("From");
    auto* enableCounter = form.check(box, "fromCounter", "From &counter", ts.enableFromCounter);
    CounterFields from(form, form.row(box), box, true, ts.fromCounter);

    box = form.group("");
    auto* enableDate = form.check(box, "fromDatetime", "From &date and time", ts.enableFromDatetime);
    auto* r = form.row(box);
    auto* priority = form.radios(r, { { "ymd", "&year-month-day" }, { "mdy", "mo&nth-day-year" }, { "dmy", "d&ay-month-year" }, { "parse", "&Parse:" } },
                                 static_cast<int>(std::find(priorities, priorities + 4, ts.datePriority) - priorities));
    auto* limit = form.spin(r, "yearLimit", "yy l&imit:", 99, 9999, ts.twoDigitYearLimit);
    auto* parse = form.history(box, "parsePattern", nullptr, ts.dateParse);

    box = form.group("");
    auto* enableTzl = form.check(box, "zonesAndLocale", "Time &zones and locale", ts.enableTzAndLocale);
    r = form.row(box);
    ZoneChooser fromZone(tsc, form, r, "fromRegion", "fromZone", ts.fromZone);
    form.label(r, QStringLiteral("\u2192"));
    ZoneChooser toZone(tsc, form, r, "toRegion", "toZone", ts.toZone);
    r->addStretch();
    LocaleChooser locale(form, box, ts.localeName, "Language:", "Locale:");

    auto* line = form.row();
    box = form.group("To counter", line);
    CounterFields to(form, box, box, false, ts.toCounter);
    box->addStretch();
    int action = Cancelled;
    std::function<bool()> accept;
    form.button(box, "toCounter", "To Counte&r", [&] { action = ToCounter; if (accept()) form.accept(); });

    box = form.group("To date and time", line);
    auto* format = form.radios(box, { { "iso8601", "ISO &8601" }, { "localeShort", "Locale &short" }, { "localeLong", "Locale &long" }, { "customFormat", "Custo&m" } },
                               static_cast<int>(std::find(formats, formats + 4, ts.dateFormat) - formats));
    auto* picture = form.history(box, "datePicture", nullptr, ts.datePicture);
    picture->setMinimumWidth(260);
    auto* example = form.label(box, "", "example");
    box->addStretch();
    form.button(box, "toDatetime", "To Date&/Time", [&] { action = ToDatetime; if (accept()) form.accept(); });

    auto* overwrite = form.check(form.top, "overwrite", "O&verwrite selection", ts.overwrite);

    auto update = [&] {
        from.enable(enableCounter->isChecked());
        to  .enable(true);
        const bool date = enableDate->isChecked(), tzl = enableTzl->isChecked();
        for (QAbstractButton* b : priority->buttons()) b->setEnabled(date);
        limit  ->setEnabled(date);
        parse  ->setEnabled(date && priority->checkedId() == 3);
        picture->setEnabled(format->checkedId() == 3);
        fromZone.setEnabled(tzl);
        toZone  .setEnabled(tzl);
        locale.language->setEnabled(tzl);
        locale.name    ->setEnabled(tzl);
        QString text;
        try {
            text = qs(LocaleWords(tzl ? locale.selected() : L"").formatTimePoint(6841659071350000, false, tzl ? tsc.zoneNamed(toZone.name()) : nullptr,
                                                                                 formats[format->checkedId()], ws(picture->currentText())));
        }
        catch (const std::exception&) {}
        example->setText(text);
    };
    update();
    QObject::connect(enableCounter, &QCheckBox::clicked, &form, [&] { if (!enableCounter->isChecked() && !enableDate->isChecked()) enableDate   ->setChecked(true); update(); });
    QObject::connect(enableDate   , &QCheckBox::clicked, &form, [&] { if (!enableCounter->isChecked() && !enableDate->isChecked()) enableCounter->setChecked(true); update(); });
    QObject::connect(enableTzl    , &QCheckBox::clicked, &form, update);
    for (QButtonGroup* g : { from.type, to.type, priority, format }) QObject::connect(g, &QButtonGroup::idClicked, &form, update);
    for (QComboBox* c : { toZone.zone, locale.name }) QObject::connect(c, &QComboBox::currentIndexChanged, &form, update);
    QObject::connect(picture, &QComboBox::currentTextChanged, &form, update);

    accept = [&] {
        const bool fromCounter = enableCounter->isChecked(), fromDate = enableDate->isChecked();
        const DatePriority datePriority = priorities[priority->checkedId()];
        if (fromCounter && !from.validate()) return false;
        if (action == ToCounter && !to.validate()) return false;
        if (fromDate && datePriority == DatePriority::custom) {
            std::wstring error = L"Enter a regular expression to use for parsing dates and times.";
            if (!parse->currentText().isEmpty()) {
                RegularExpression rx(data.sci);
                error = rx.find(ws(parse->currentText()), true);
            }
            if (!error.empty()) {
                showBalloonTip(parse, error);
                return false;
            }
        }
        ts.enableFromCounter  = fromCounter;
        ts.enableFromDatetime = fromDate;
        ts.enableTzAndLocale  = enableTzl->isChecked();
        ts.overwrite          = overwrite->isChecked();
        if (fromCounter) from.save(ts.fromCounter);
        if (fromDate) {
            ts.datePriority      = datePriority;
            ts.twoDigitYearLimit = limit->value();
            if (datePriority == DatePriority::custom) updateComboHistory(parse, ts.dateParse);
        }
        if (action == ToCounter) to.save(ts.toCounter);
        else {
            ts.dateFormat = formats[format->checkedId()];
            if (ts.dateFormat == DateFormat::custom) updateComboHistory(picture, ts.datePicture);
        }
        if (ts.enableTzAndLocale) {
            ts.localeName = locale.selected();
            ts.fromZone   = fromZone.name();
            ts.toZone     = toZone.name();
        }
        return true;
    };

    auto* buttons = dialogButtons(&form, "timestamps", {});
    if (auto* ok = buttons->button(QDialogButtonBox::Ok)) buttons->removeButton(ok), delete ok;
    form.top->addWidget(buttons);
    return form.exec() == QDialog::Accepted ? static_cast<Action>(action) : Cancelled;

}


// helper routines for the main routine - manipulating 64-bit integers

bool ratioToDecimal(int64_t numerator, int64_t denominator, int64_t& integer, int64_t& decimal, size_t& places) {
    if (denominator == 0) return false;
    if (numerator == 0) {
        integer = 0;
        decimal = 0;
        places = 0;
        return true;
    }
    if (denominator == 1) {
        integer = numerator;
        decimal = 0;
        places = 0;
        return true;
    }
    if (denominator == -1) {
        integer = -numerator;
        decimal = 0;
        places = 0;
        return true;
    }
    int64_t quotient = numerator / denominator;
    int64_t remainder = std::abs(numerator % denominator);
    if (remainder == 0) {
        integer = quotient;
        decimal = 0;
        places = 0;
        return true;
    }

    double divisor = static_cast<double>(std::abs(denominator));
    double fraction = static_cast<double>(remainder) / divisor;
    double power = 1;
    size_t exponent = 0;
    for (; exponent < 15 && remainder != static_cast<int64_t>(std::round(std::round(fraction * power) * divisor / power)); ++exponent, power *= 10);
    integer = quotient;
    decimal = static_cast<int64_t>(std::round(fraction * power));
    places = exponent;
    return true;
}

bool ratioToDecimal(int64_t numerator, int64_t denominator, std::string& result, char decimalSeparator = '.') {
    int64_t integer;
    int64_t decimal;
    size_t  places;
    if (!ratioToDecimal(numerator, denominator, integer, decimal, places)) return false;
    result = std::to_string(integer);
    if (places) {
        result += decimalSeparator;
        std::string f = std::to_string(decimal);
        if (places > f.length()) result += std::string(places - f.length(), '0');
        result += f;
    }
    return true;
}

bool stringToCounter(const std::string& source, int64_t& counter, int64_t unit, char dsep) {
    try {
        std::string integer, decimal;
        bool negative = false;
        size_t pos = source.find_first_not_of(' ');
        if (pos == std::string::npos) return false;
        if (source[pos] == '-') {
            negative = true;
            ++pos;
        }
        else if (source[pos] == '+') ++pos;
        for (; pos < source.length(); ++pos) {
            const char ch = source[pos];
            if (ch == dsep) break;
            if (ch >= '0' && ch <= '9') {
                integer += ch;
                continue;
            }
            if (ch == ' ' || ch == '.' || ch == ',' || ch == '\'') continue;
            return false;
        }
        int64_t whole;
        if (__builtin_mul_overflow(std::stoll(integer), unit, &whole)) return false;
        if (pos >= source.length()) counter = whole;
        else {
            ++pos;
            double power = 1;
            for (; pos < source.length(); ++pos) {
                const char ch = source[pos];
                if (ch == dsep) return false;
                if (ch >= '0' && ch <= '9') {
                    decimal += ch;
                    power *= 10;
                    continue;
                }
                if (ch == ' ' || ch == '.' || ch == ',' || ch == '\'') continue;
                return false;
            }
            counter = whole + static_cast<int64_t>(std::round(std::stod(decimal) * static_cast<double>(unit) / power));
        }
        if (negative) counter = -counter;
        return true;
    }
    catch (...) { return false; }
}


} // end unnamed namespace


void ColumnsPlusPlusData::convertTimestamps() {

    auto rs = getRectangularSelection();
    if (!rs.size()) return;

    const TimestampsCommon tsc;

    const Action action = timestampsDialog(*this, tsc);
    if (action == Cancelled) return;

    const std::chrono::time_zone* tzFrom = timestamps.enableTzAndLocale ? tsc.zoneNamed(timestamps.fromZone) : 0;
    const std::chrono::time_zone* tzTo   = timestamps.enableTzAndLocale ? tsc.zoneNamed(timestamps.toZone  ) : 0;
    
    TimestampSettings::CounterSpec fromCounter = timestamps.fromCounter.spec();
    TimestampSettings::CounterSpec toCounter   = timestamps.toCounter  .spec();

    int64_t fromEpoch = !timestamps.enableFromCounter || fromCounter.leap ? fromCounter.epoch : utcToSys(fromCounter.epoch);
    int64_t toEpoch   = action == ToDatetime || toCounter.leap ? toCounter.epoch : utcToSys(toCounter.epoch);

    TimestampsParse pi(*this, timestamps.enableTzAndLocale ? timestamps.localeName : L"");

    struct Replacement {
        std::string text;
        size_t left = 0;
        bool isLastInRow = false;
        bool isEndOfLine = false;
    };

    std::vector<std::vector<Replacement>> replacements;
    bool needsSpace = false;

    rs.natural();

    for (auto row : rs) {

        auto& replaceLine = replacements.emplace_back();

        for (const auto& cell : row) {

            if (!cell.textLength() && cell.isLastInRow()) continue;

            auto& replaceCell = replaceLine.emplace_back();
            replaceCell.isLastInRow = cell.isLastInRow();
            replaceCell.isEndOfLine = cell.isEndOfLine();
            if (timestamps.overwrite) {
                const std::string text = cell.text();
                const size_t n = text.find_last_not_of(' ');
                if (n == std::string::npos) continue;
                replaceCell.text = text.substr(0, n + 1);
            }
            else if (cell.isLastInRow() && cell.text().back() != ' ') needsSpace = true;

            const std::string source = cell.trim();
            int64_t counter = 0;

            bool sourceIsCounter  = false;
            if (timestamps.enableFromCounter && stringToCounter(source, counter, fromCounter.unit, settings.decimalSeparatorIsComma ? ',' : '.')) {
                counter += fromEpoch;
                sourceIsCounter = true;
                if (timestamps.fromCounter.type == TimestampSettings::CounterType::Ex00 && counter < -22039776000000000) counter += fromCounter.unit;
            }
            else if (!pi.parseDateText(source, counter, tzFrom)) continue;

            if (action == ToDatetime) {
                std::wstring s = pi.localeWords.formatTimePoint(counter, !sourceIsCounter || fromCounter.leap, tzTo, timestamps.dateFormat,
                                                                timestamps.datePicture.empty() ? std::wstring() : timestamps.datePicture.back());
                replaceCell.text = fromWide(s, pi.codepage);
            }
            else {
                if (sourceIsCounter ? fromCounter.leap != toCounter.leap : !toCounter.leap) {
                    counter = toCounter.leap ? sysToUtc(counter) : utcToSys(counter);
                }
                if (timestamps.toCounter.type == TimestampSettings::CounterType::Ex00 && counter < -22038912000000000) counter -= toCounter.unit;
                std::string s;
                if (!ratioToDecimal(counter - toEpoch, toCounter.unit, s, settings.decimalSeparatorIsComma ? ',' : '.')) continue;
                replaceCell.text = s;
                size_t n = s.find_first_of(settings.decimalSeparatorIsComma ? ',' : '.');
                replaceCell.left = n == std::string::npos ? s.length() : n;
            }

        }
    }

    struct ColumnWidth {
        size_t left  = 0;
        size_t right = 0;
        size_t total = 0;
    };

    std::vector<ColumnWidth> maxWidth;

    for (const auto& replaceRow : replacements) {
        for (size_t i = 0; i < replaceRow.size(); ++i) {
            if (maxWidth.size() <= i) maxWidth.resize(i + 1);
            const auto& repl = replaceRow[i];
            auto& columnMax = maxWidth[i];
            if (repl.left) {
                if (columnMax.left < repl.left) columnMax.left = repl.left;
                if (columnMax.right < repl.text.length() - repl.left) columnMax.right = repl.text.length() - repl.left;
            }
            if (columnMax.total < repl.text.length()) columnMax.total = repl.text.length();
        }
    }
    for (auto& columnMax : maxWidth) if (columnMax.total < columnMax.left + columnMax.right) columnMax.total = columnMax.left + columnMax.right;

    sci.BeginUndoAction();

    for (auto row : rs) {
        std::string r;
        if (needsSpace) r = ' ';
        const auto& replacementRow = replacements[row.index];
        for (size_t column = 0; column < replacementRow.size(); ++column) {
            const auto& repl      = replacementRow[column];
            const auto& columnMax = maxWidth[column];
            std::string s = (repl.left && repl.left < columnMax.left) ? std::string(columnMax.left - repl.left, ' ') : "";
            s += repl.text;
            if (!repl.isEndOfLine && (!settings.elasticEnabled || repl.isLastInRow) && s.length() < columnMax.total) s.resize(columnMax.total, ' ');
            r += s;
            if (!repl.isLastInRow) r += '\t';
        }
        if (!timestamps.overwrite) {
            if (row.isEndOfLine() && r.empty()) continue;
            if (row.vsMax()) {
                sci.SetTargetRange(row.endOfLine(), row.endOfLine());
                sci.SetTargetStartVirtualSpace(row.vsMax());
                sci.SetTargetEndVirtualSpace(row.vsMax());
            }
            else sci.SetTargetRange(row.cpMax(), row.cpMax());
            sci.ReplaceTarget(r);
        }
        else if (r != row.text()) row.replace(r);
    }

    rs.refit();
    sci.EndUndoAction();

}