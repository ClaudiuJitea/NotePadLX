// This file is part of Columns++ for Notepad++.
// Copyright 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>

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
#include "Locales.h"

#include <QDateTime>
#include <cwctype>
#include <format>

// LocaleWords

namespace {

    // The time format of a locale as Qt gives it, without the time zone that its long formats end with
    QString timeFormat(const QLocale& locale, bool longForm) {
        const QString format = locale.timeFormat(longForm ? QLocale::LongFormat : QLocale::ShortFormat);
        QString result;
        bool quoted = false;
        for (const QChar c : format) {
            if (c == '\'') quoted = !quoted;
            if (quoted || (c != 't' && c != '(' && c != ')' && c != '[' && c != ']')) result += c;
        }
        return result.trimmed();
    }

    std::wstring localeDateTime(int64_t counter, bool leap, bool longForm, const std::wstring& name) {
        const auto tp   = SysTicks(Ticks(leap ? utcToSys(counter) : counter));
        const auto days = std::chrono::floor<std::chrono::days>(tp);
        const std::chrono::year_month_day ymd(days);
        const auto secs = std::chrono::floor<std::chrono::seconds>(tp - days).count();
        const QLocale locale = toLocale(name);
        const QDate date(int(ymd.year()), static_cast<int>(unsigned(ymd.month())), static_cast<int>(unsigned(ymd.day())));
        const QTime time(static_cast<int>(secs / 3600), static_cast<int>(secs / 60 % 60), static_cast<int>(secs % 60));
        return ws(locale.toString(date, longForm ? QLocale::LongFormat : QLocale::ShortFormat) + ' ' + locale.toString(time, timeFormat(locale, longForm)));
    }

    // An am/pm mark can be given by its first letter only
    bool sameMark(std::wstring_view text, const std::wstring& mark) {
        return !mark.empty() && !compareIgnoreCase(std::wstring(text), text.length() == 1 ? mark.substr(0, 1) : mark);
    }

    std::wstring padRight(const std::wstring& s, size_t n) {
        return s.length() >= n ? s : s + std::wstring(n - s.length(), L' ');
    }

}


LocaleWords::LocaleWords(const std::wstring locale) : locale(locale) {
    abbrMonth.resize(12);
    fullMonth.resize(12);
    geniMonth.resize(12);
    dayAbbrev.resize( 7);
    dayOfWeek.resize( 7);
    ampm     .resize( 2);
    const QLocale l = toLocale(locale);
    for (int i = 0; i < 12; ++i) {
        abbrMonth[i] = ws(l.monthName(i + 1, QLocale::ShortFormat));
        fullMonth[i] = ws(l.standaloneMonthName(i + 1, QLocale::LongFormat));
        geniMonth[i] = ws(l.monthName(i + 1, QLocale::LongFormat));
    }
    for (int i = 0; i < 7; ++i) {
        dayAbbrev[i] = ws(l.dayName(i ? i : 7, QLocale::ShortFormat));
        dayOfWeek[i] = ws(l.dayName(i ? i : 7, QLocale::LongFormat));
    }
    ampm[0] = ws(l.amText());
    ampm[1] = ws(l.pmText());
    for (const std::wstring& s : fullMonth) if (s.length() > fullMax) fullMax = s.length();
    for (const std::wstring& s : geniMonth) if (s.length() > geniMax) geniMax = s.length();
    for (const std::wstring& s : dayOfWeek) if (s.length() > weekMax) weekMax = s.length();
}


std::wstring LocaleWords::formatTimePoint(int64_t counter, bool leap, const std::chrono::time_zone* tz,
                                          TimestampSettings::DateFormat format, const std::wstring& customPicture) const {

    struct MainInfo {
        std::wstring data;
        std::wstring zj2(size_t i, bool zs, bool rj) const {
            return (!zs && !rj) || data[i] != L'0' ? data.substr(i, 2) : rj ? L' ' + data.substr(i + 1, 1) : data.substr(i + 1, 1);
        }
        std::wstring zj3(size_t i, bool zs, bool rj) const {
            return (!zs && !rj) || data[i] != L'0' ? data.substr(i, 3)
                : rj ? ( data[i + 1] != L'0' ? L' ' + data.substr(i + 1, 2) : L"  " + data.substr(i + 2, 1))
                     : ( data[i + 1] != L'0' ?        data.substr(i + 1, 2) :         data.substr(i + 2, 1) );
        }
        std::wstring month     (bool zeroSup = false, bool rj = false) const { return zj2( 0, zeroSup, rj); }
        std::wstring dayOfMonth(bool zeroSup = false, bool rj = false) const { return zj2( 2, zeroSup, rj); }
        std::wstring dayOfYear (bool zeroSup = false, bool rj = false) const { return zj3( 4, zeroSup, rj); }
        int          dayOfWeek ()                                      const { return data[7] - L'0'; }
        std::wstring hour24    (bool zeroSup = false, bool rj = false) const { return zj2( 8, zeroSup, rj); }
        std::wstring hour12    (bool zeroSup = false, bool rj = false) const { return zj2(10, zeroSup, rj); }
        std::wstring minute    (bool zeroSup = false, bool rj = false) const { return zj2(12, zeroSup, rj); }
        std::wstring second    (bool zeroSup = false, bool rj = false) const { return zj2(14, zeroSup, rj); }
        std::wstring subSecond (size_t n = std::wstring::npos)         const { return data.substr(17, n); }
    } info;

    std::wstring yearInfo, zoneInfo;

    if (tz) {
        SysTicks systp;
        std::wstring seconds;
        if (leap) {
            auto utctp = UtcTicks(Ticks(counter));
            systp = std::chrono::utc_clock::to_sys(utctp);
            seconds = std::format(L"{0:%S}", utctp);
        }
        else {
            systp = SysTicks(Ticks(counter));
            seconds = std::format(L"{0:%S}", systp);
        }
        auto zt = std::chrono::zoned_time<Ticks>(tz, systp);
        if (format == TimestampSettings::DateFormat::localeShort)
            return localeDateTime(zt.get_local_time().time_since_epoch().count(), false, false, locale);
        if (format == TimestampSettings::DateFormat::localeLong )
            return localeDateTime(zt.get_local_time().time_since_epoch().count(), false, true, locale);
        info.data = std::format(L"{0:%m}{0:%d}{0:%j}{0:%w}{0:%H}{0:%I}{0:%M}", zt) + seconds;
        yearInfo  = std::format(L"{0:%Y}", zt);
        zoneInfo  = std::format(L"{0:%z}{0:%Z}", zt);
    }
    else if (format == TimestampSettings::DateFormat::localeShort) return localeDateTime(counter, leap, false, locale);
    else if (format == TimestampSettings::DateFormat::localeLong ) return localeDateTime(counter, leap, true , locale);
    else if (leap) {
        const auto tp = UtcTicks(Ticks(counter));
        info.data = std::format(L"{0:%m}{0:%d}{0:%j}{0:%w}{0:%H}{0:%I}{0:%M}{0:%S}", tp);
        yearInfo  = std::format(L"{0:%Y}", tp);
        zoneInfo  = L"+0000UTC";
    }
    else {
        const auto tp = SysTicks(Ticks(counter));
        info.data = std::format(L"{0:%m}{0:%d}{0:%j}{0:%w}{0:%H}{0:%I}{0:%M}{0:%S}", tp);
        yearInfo  = std::format(L"{0:%Y}", tp);
        zoneInfo  = L"+0000UTC";
    }

    const std::wstring picture = format == TimestampSettings::DateFormat::custom ? customPicture : L"yyyy-MM-dd'T'HH:mm:ss.sssZ";

    std::wstring s;
    for (size_t i = 0; i < picture.length();) {
        switch (picture[i]) {
        case L'y':
        {
            size_t j = std::min(picture.find_first_not_of(L'y', i), picture.length());
            s += j - i < 3 ? yearInfo.substr(yearInfo.length() - 2) : yearInfo;
            i = j;
            break;
        }
        case L'M':
        {
            size_t j = std::min(picture.find_first_not_of(L'M', i), picture.length());
            s += j - i <  3 ? info.month(j - i == 1)
               : j - i == 3 ? abbrMonth[std::stoi(info.month()) - 1]
               : j - i == 4 ? geniMonth[std::stoi(info.month()) - 1]
                            : padRight(geniMonth[std::stoi(info.month()) - 1], geniMax);
            i = j;
            break;
        }
        case L'N':
        {
            size_t j = std::min(picture.find_first_not_of(L'N', i), picture.length());
            s += j - i < 5 ? fullMonth[std::stoi(info.month()) - 1]
                           : padRight(fullMonth[std::stoi(info.month()) - 1], fullMax);
            i = j;
            break;
        }
        case L'd':
        {
            size_t j = std::min(picture.find_first_not_of(L'd', i), picture.length());
            s += j - i <  3 ? info.dayOfMonth(j - i == 1)
               : j - i == 3 ? dayAbbrev[info.dayOfWeek()]
               : j - i == 4 ? dayOfWeek[info.dayOfWeek()]
                            : padRight(dayOfWeek[info.dayOfWeek()], weekMax);
            i = j;
            break;
        }
        case L'D':
        {
            size_t j = std::min(picture.find_first_not_of(L'D', i), picture.length());
            s += info.dayOfYear(j - i == 1);
            i = j;
            break;
        }
        case L'H':
        {
            size_t j = std::min(picture.find_first_not_of(L'H', i), picture.length());
            s += info.hour24(j - i == 1);
            i = j;
            break;
        }
        case L'h':
        {
            size_t j = std::min(picture.find_first_not_of(L'h', i), picture.length());
            s += info.hour12(j - i == 1);
            i = j;
            break;
        }
        case L'm':
        {
            size_t j = std::min(picture.find_first_not_of(L'm', i), picture.length());
            s += info.minute(j - i == 1);
            i = j;
            break;
        }
        case L's':
        {
            size_t j = std::min(picture.find_first_not_of(L's', i), picture.length());
            s += info.second(j - i == 1);
            i = j;
            if (picture.substr(i, 2) == L".s" || picture.substr(i, 2) == L",s") {
                s += picture[i];
                j = std::min(picture.find_first_not_of(L's', i + 1), picture.length());
                s += info.subSecond(j - i - 1);
                i = j;
            }
            break;
        }
        case L'T':
        {
            size_t j = std::min(picture.find_first_not_of(L'T', i), picture.length());
            size_t k = info.hour24() < L"12" ? 0 : 1;
            if (j - i == 1) s += ampm[k].substr(0, 1);
            else s += ampm[k];
            i = j;
            break;
        }
        case L't':
        {
            size_t j = std::min(picture.find_first_not_of(L't', i), picture.length());
            size_t k = info.hour24() < L"12" ? 0 : 1;
            s += lowerCase(j - i == 1 ? ampm[k].substr(0, 1) : ampm[k]);
            i = j;
            break;
        }
        case L'\'':
            for (;;) {
                size_t j = std::min(picture.find_first_of(L'\'', i + 1), picture.length());
                s += picture.substr(i + 1, j - i - 1);
                i = j + 1;
                if (i >= picture.length() || picture[i] != L'\'') break;
                s += L'\'';
            }
            break;
        case L'Z':
        {
            size_t j = std::min(picture.find_first_not_of(L'Z', i), picture.length());
            s += j - i == 3                       ? zoneInfo.substr(5)
               : zoneInfo.substr(1, 4) == L"0000" ? L"Z"
               : j - i == 1                       ? zoneInfo.substr(0, 3) + L":" + zoneInfo.substr(3, 2)
               : j - i != 2                       ? zoneInfo.substr(0, 5)
               : zoneInfo.substr(3, 2) == L"00"   ? zoneInfo.substr(0, 3)
                                                  : zoneInfo.substr(0, 3) + L":" + zoneInfo.substr(3, 2);
            i = j;
            break;
        }
        case L'z':
        {
            size_t j = std::min(picture.find_first_not_of(L'z', i), picture.length());
            s += j - i == 1                       ? zoneInfo.substr(0, 3) + L":" + zoneInfo.substr(3, 2)
               : j - i != 2                       ? zoneInfo.substr(0, 5)
               : zoneInfo.substr(3, 2) == L"00"   ? zoneInfo.substr(0, 3)
                                                  : zoneInfo.substr(0, 3) + L":" + zoneInfo.substr(3, 2);
            i = j;
            break;
        }
        case L'x':
            if (i + 1 >= picture.length()) {
                s += L'x';
                ++i;
                break;
            }
            switch (picture[i + 1]) {
            case L'M':
                s += info.month(false, true);
                i += 2;
                break;
            case L'd':
                s += info.dayOfMonth(false, true);
                i += 2;
                break;
            case L'D':
                s += info.dayOfYear(false, true);
                i += 2;
                break;
            case L'H':
                s += info.hour24(false, true);
                i += 2;
                break;
            case L'h':
                s += info.hour12(false, true);
                i += 2;
                break;
            case L'm':
                s += info.minute(false, true);
                i += 2;
                break;
            case L's':
            {
                s += info.second(false, true);
                i += 2;
                if (picture.substr(i, 2) == L".s" || picture.substr(i, 2) == L",s") {
                    s += picture[i];
                    size_t j = std::min(picture.find_first_not_of(L's', i + 1), picture.length());
                    s += info.subSecond(j - i - 1);
                    i = j;
                }
                break;
            }
            case L'x':
                s += picture[i + 1];
                i += 2;
                break;
            default:
                s += L'x';
                ++i;
            }
            break;
        default:
            s += picture[i];
            ++i;
        }
    }
    return s;
}


// TimestampsCommon

TimestampsCommon::TimestampsCommon() {
    zones[L"(none)"][L"UTC"] = { 0, L"(none)", L"UTC" };
    try {
        const auto& db = std::chrono::get_tzdb();
        auto add = [&](const std::chrono::time_zone* tz, std::string_view name) {
            const std::wstring s = toWide(std::string(name), CP_UTF8);
            size_t p = s.find_first_of(L'/');
            if (p > 0 && p < s.length() - 1) zones[s.substr(0, p)][s.substr(p + 1)] = { tz, s.substr(0, p), s.substr(p + 1) };
        };
        for (const auto& tz   : db.zones) add(&tz, tz.name());
        for (const auto& link : db.links) add(db.locate_zone(link.target()), link.name());
    }
    catch (const std::exception&) {}  // no time zone database on this machine
}

const std::chrono::time_zone* TimestampsCommon::zoneNamed(const std::wstring& name) const {
    if (name.empty()) return 0;
    size_t p = name.find_first_of(L'/');
    if (p < 1 || p > name.length() - 2) return 0;
    auto sub1 = zones.find(name.substr(0, p));
    if (sub1 == zones.end()) return 0;
    auto sub2 = sub1->second.find(name.substr(p + 1));
    if (sub2 == sub1->second.end()) return 0;
    return sub2->second.tz;
}


// TimestampsParse

TimestampsParse::TimestampsParse(ColumnsPlusPlusData& data, const std::wstring locale)
        : data(data), rx(data.sci), localeWords(locale), codepage(data.sci.CodePage()) {
    if (data.timestamps.enableFromDatetime && data.timestamps.datePriority == TimestampSettings::DatePriority::custom)
        rx.find(data.timestamps.dateParse.back(), true);
}


bool TimestampsParse::parseDateText(const std::string_view source, int64_t& counter, const std::chrono::time_zone* tz) {
    if (!data.timestamps.enableFromDatetime) return false;
    ParsedValues pv;
    if ( !(data.timestamps.datePriority == TimestampSettings::DatePriority::custom ? parsePatternDateText(source, pv)
                                                                                   : parseGenericDateText(source, pv)) ) return false;
    UtcTicks tp;
    if (tz && !pv.offsetFound) {
        std::chrono::local_seconds lt = std::chrono::local_days(pv.ymd);
        lt += std::chrono::hours(pv.hour);
        lt += std::chrono::minutes(pv.minute);
        tp = std::chrono::clock_cast<std::chrono::utc_clock>(std::chrono::zoned_time(tz, lt, std::chrono::choose::earliest).get_sys_time());
    }
    else {
        tp = std::chrono::clock_cast<std::chrono::utc_clock>(std::chrono::sys_days(pv.ymd));
        tp += std::chrono::hours(pv.hour);
        tp += std::chrono::minutes(pv.minute - pv.offset);
    }
    counter = tp.time_since_epoch().count() + pv.ticks;
    return true;
}


namespace {
    bool isParseDivider(wchar_t c) {
        static const std::wstring nonAsciiDividers =
            L"\u2012\u2013\u2212\uFE63\uFF0D\u00A0\u2000\u2001\u2002\u2003\u2004\u2005\u2006\u2007\u2008\u2009\u200A\u202F\u205F";
        if (c < 128) return !isalnum(c);
        return (nonAsciiDividers.find_first_of(c) != std::wstring::npos);
    }
}


bool TimestampsParse::parseGenericDateText(const std::string_view source, ParsedValues& pv) const {

    const TimestampSettings& ts = data.timestamps;
    const std::wstring s = toWide(source, codepage);

    struct Token : std::wstring_view {
        enum TokenType {unknown, number, divider, ampm, month} tokenType = unknown;
        int tokenValue = -1;
        Token(std::wstring_view sv, size_t pos, size_t len) : std::wstring_view(sv.substr(pos, len)) {}
        int iValue() const {
            if (tokenType == ampm || tokenType == month) return tokenValue;
            if (tokenType != number || length() > 9) return -1;
            int v = 0;
            for (size_t i = 0;;) {
                v += at(i) - L'0';
                if (++i >= length()) break;
                v *= 10;
            }
            return v;
        }
    };
 
    std::vector<Token>  tokens;
    std::vector<size_t> alphaTokens;
    std::vector<size_t> numberTokens;
    std::vector<size_t> dividerTokens;
    size_t ampmToken  = std::wstring::npos;
    size_t monthToken = std::wstring::npos;
 
    for (size_t i = 0; i < s.length();) {
        if (iswdigit(s[i])) {
            size_t j = i + 1;
            while (j < s.length() && iswdigit(s[j])) ++j;
            numberTokens.push_back(tokens.size());
            tokens.emplace_back(s, i, j - i);
            tokens.back().tokenType = Token::number;
            i = j;
        }
        else if (isParseDivider(s[i])) {
            size_t j = i + 1;
            while (j < s.length() && isParseDivider(s[j])) ++j;
            dividerTokens.push_back(tokens.size());
            tokens.emplace_back(s, i, j - i);
            tokens.back().tokenType = Token::divider;
            i = j;
        }
        else {
            size_t j = i + 1;
            while (j < s.length() && !iswdigit(s[j]) && !isParseDivider(s[j])) ++j;
            alphaTokens.push_back(tokens.size());
            tokens.emplace_back(s, i, j - i);
            Token& t = tokens.back();
            if (t == L"T" || t == L"t" || t == L"Z" || t == L"z") {} // Disallowed for LocaleWords matching as that would conflict with ISO 8601 use
            else if (sameMark(t, localeWords.ampm[0])) {
                if (ampmToken != std::wstring::npos) return false;
                t.tokenType  = Token::ampm;
                t.tokenValue = 0;
                ampmToken = tokens.size() - 1;
            }
            else if (sameMark(t, localeWords.ampm[1])) {
                if (ampmToken != std::wstring::npos) return false;
                t.tokenType  = Token::ampm;
                t.tokenValue = 12;
                ampmToken = tokens.size() - 1;
            }
            else for (int k = 0; k < 12; ++k) {
                if ( ( !compareIgnoreCase(std::wstring(t), localeWords.abbrMonth[k]) )
                  || ( !compareIgnoreCase(std::wstring(t), localeWords.fullMonth[k]) )
                  || ( !compareIgnoreCase(std::wstring(t), localeWords.geniMonth[k]) ) ) {
                    if (monthToken != std::wstring::npos) return false;
                    t.tokenType  = Token::month;
                    t.tokenValue = k + 1;
                    monthToken = tokens.size() - 1;
                    break;
                }
            }
            i = j;
        }
    }
 
    if (numberTokens.size() == 0) return false;
    const Token& num1 = tokens[numberTokens[0]];
 
    if (num1.length() == 6 || num1.length() > 8) return false;
 
    size_t timeToken, timeNumber; // these will tell the indices into tokens and into numberTokens where the time can start
 
    if (num1.length() > 6) /* must be yyyyMMdd or yyyyDDD */ {
        if (monthToken != std::wstring::npos) /* shouldn't be a named month with this form */ return false;
        int y = (num1[0] - L'0') * 1000 + (num1[1] - L'0') * 100 + (num1[2] - L'0') * 10 + (num1[3] - L'0');
        if (num1.length() == 8) /* yyyyMMdd */ {
            int m = (num1[4] - L'0') * 10 + (num1[5] - L'0');
            int d = (num1[6] - L'0') * 10 + (num1[7] - L'0');
            pv.ymd = std::chrono::year(y) / m / d;
            if (!pv.ymd.ok()) return false;
        }
        else /* yyyyDDD */ {
            int d = (num1[4] - L'0') * 100 + (num1[5] - L'0') * 10 + (num1[6] - L'0');
            if (d < 1 || d > (std::chrono::year(y).is_leap() ? 366 : 365)) return false;
            pv.ymd = std::chrono::sys_days(std::chrono::year(y) / 1 / 1) + std::chrono::days(d - 1);
        }
        timeNumber = 1;
        timeToken = numberTokens[0] + 1;
    }
    else if (monthToken != std::wstring::npos) /* named month given */ {
        if (numberTokens.size() < 2) /* must have a year and a day */ return false;
        if (numberTokens.size() > 2 && numberTokens[2] < monthToken) /* should not have three numbers before named month */ return false;
        const Token& num2 = tokens[numberTokens[1]];
        if (num1.length() > 2 || (num2.length() < 3 && ts.datePriority == TimestampSettings::DatePriority::ymd)) /* year first */ {
            if (num2.length() > 2) /* day should not be more than two digits */ return false;
            pv.ymd = std::chrono::year(num1.iValue()) / tokens[monthToken].tokenValue / num2.iValue();
        }
        else pv.ymd = std::chrono::year(num2.iValue()) / tokens[monthToken].tokenValue / num1.iValue();
        if (!pv.ymd.ok()) return false;
        timeNumber = 2;
        timeToken = std::max(numberTokens[1], monthToken) + 1;
    }
    else if (numberTokens.size() > 1 && num1.length() == 4 && tokens[numberTokens[1]].length() == 3) /* yyyy DDD */ {
        const int d = tokens[numberTokens[1]].iValue();
        if (d < 1 || d > (std::chrono::year(num1.iValue()).is_leap() ? 366 : 365)) return false;
        pv.ymd = std::chrono::sys_days(std::chrono::year(num1.iValue()) / 1 / 1) + std::chrono::days(d - 1);
        timeNumber = 2;
        timeToken  = numberTokens[1] + 1;
    }
    else /* year, month and day are first three numbers (not necessarily in that order) */ {
        if (numberTokens.size() < 3) return false;
        const Token& num2 = tokens[numberTokens[1]];
        const Token& num3 = tokens[numberTokens[2]];
        const int val1 = num1.iValue();
        const int val2 = num2.iValue();
        const int val3 = num3.iValue();
        int year = 0;
        int yearPosition = 0;
        if (num1.length() > 2) {                                      yearPosition = 1; year = val1; }
        if (num2.length() > 2) { if (yearPosition != 0) return false; yearPosition = 2; year = val2; }
        if (num3.length() > 2) { if (yearPosition != 0) return false; yearPosition = 3; year = val3; }
        if (yearPosition == 0) {
            if (ts.datePriority == TimestampSettings::DatePriority::ymd) { yearPosition = 1; year = val1; }
            else                                                         { yearPosition = 3; year = val3; }
            year += ts.twoDigitYearLimit - (ts.twoDigitYearLimit % 100) - (year > ts.twoDigitYearLimit % 100 ? 100 : 0);
        }
        if (yearPosition == 1) pv.ymd = std::chrono::year(year) / val2 / val3;
        else if (yearPosition == 2)
            pv.ymd = ts.datePriority == TimestampSettings::DatePriority::dmy ? std::chrono::year(year) / val3 / val1
            : std::chrono::year(year) / val1 / val3;
        else
            pv.ymd = ts.datePriority == TimestampSettings::DatePriority::dmy ? std::chrono::year(year) / val2 / val1
            : std::chrono::year(year) / val1 / val2;
        if (!pv.ymd.ok()) return false;
        timeNumber = 3;
        timeToken = numberTokens[2] + 1;
    }

    if (timeNumber >= numberTokens.size()) /* no time given; should be no am/pm */ return ampmToken == std::wstring::npos;

    if (tokens[numberTokens[timeNumber]].length() > 2) /* could be Hmm, HHmm or Hmmss or HHmmss with optional decimals following */ {
        const Token& time = tokens[numberTokens[timeNumber]];
        switch (time.length()) {
        case 3:
            pv.hour = time[0] - L'0';
            pv.minute = (time[1] - L'0') * 10 + (time[2] - L'0');
            break;
        case 4:
            pv.hour = (time[0] - L'0') * 10 + time[1] - L'0';
            pv.minute = (time[2] - L'0') * 10 + (time[3] - L'0');
            break;
        case 5:
            pv.hour = time[0] - L'0';
            pv.minute = (time[1] - L'0') * 10 + (time[2] - L'0');
            pv.ticks = (time[3] - L'0') * 100000000LL + (time[4] - L'0') * 10000000LL;
            break;
        case 6:
            pv.hour = (time[0] - L'0') * 10 + time[1] - L'0';
            pv.minute = (time[2] - L'0') * 10 + (time[3] - L'0');
            pv.ticks = (time[4] - L'0') * 100000000LL + (time[5] - L'0') * 10000000LL;
            break;
        default:
            return false;
        }
        if (pv.hour > 23 || pv.minute > 59 || pv.ticks > 600000000LL) return false;
    }
    else /* hour */ {
        pv.hour = tokens[numberTokens[timeNumber]].iValue();
        if (ampmToken != std::wstring::npos) {
            if (ampmToken < timeToken) /* am/pm should not appear within the date section */ return false;
            if (pv.hour < 1 || pv.hour > 12) return false;
            pv.hour = (pv.hour % 12) + tokens[ampmToken].tokenValue;
        }
        else if (pv.hour < 0 || pv.hour > 23) return false;
    }

    /* if there is a "Z" time zone offset specified, get that now */

    pv.offsetFound = tokens.back() == L"Z" || tokens.back() == L"z";

    if (timeNumber + 1 == numberTokens.size()) /* done */ return true;

    // time zone offsets other than "Z" begin with a plus or minus sign and have two digits, four digits or two digits, a colon and two digits
    // they must be the last number(s) in an entry

    size_t zoneNumber = numberTokens.size();

    if (!pv.offsetFound) {
        const Token& tz1 = tokens[numberTokens.back()];
        const Token& tz2 = tokens[numberTokens.back() - 1];
        const Token& tz3 = tokens[numberTokens.back() - 2];
        const Token& tz4 = tokens[numberTokens.back() - 3];
        if (tz1.length() == 4 && (tz2.back() == L'+' || tz2.back() == L'-' || tz2.back() == L'\u2212')) {
            zoneNumber = numberTokens.size() - 1;
            pv.offset = (tz1[0] - L'0') * 600 + (tz1[1] - L'0') * 60 + (tz1[2] - L'0') * 10 + (tz1[3] - L'0');
            if (tz2.back() != L'+') pv.offset = -pv.offset;
            pv.offsetFound = true;
        }
        else if (tz1.length() < 3 && (tz2.back() == L'+' || tz2.back() == L'-' || tz2.back() == L'\u2212')) {
            if ( tokens[numberTokens[timeNumber]].length() > 2         // allowed with unseparated time
              || timeNumber + 3 < numberTokens.size()                  // allowed if already have three time numbers without this
              || tz2.length() > 1                                      // allowed when separator is more than just the +/- sign
              || ( ( tokens[numberTokens[timeNumber] - 1] == L"T"      // allowed when it looks like ISO 8601 extended format
                  || tokens[numberTokens[timeNumber] - 1] == L"t" )
                && ( timeNumber == numberTokens.size() - 2
                  || tokens[numberTokens[numberTokens.size() - 2] - 1] == L":"
                  || tokens[numberTokens[numberTokens.size() - 2] - 1] == L".") ) ) {
                zoneNumber = numberTokens.size() - 1;
                pv.offset = tz1.iValue() * 60;
                if (tz2.back() != L'+') pv.offset = -pv.offset;
                pv.offsetFound = true;
            }
        }
        else if ( tz3.tokenType == Token::number && tz1.length() == 2 && tz3.length() < 3 && tz2 == L":" 
               && (tz4.back() == L'+' || tz4.back() == L'-' || tz4.back() == L'\u2212') ) {
            zoneNumber = numberTokens.size() - 2;
            pv.offset  = tz3.iValue() * 60 + tz1.iValue();
            if (tz4.back() != L'+') pv.offset = -pv.offset;
            pv.offsetFound = true;
        }
    }
 
    if (timeNumber + 1 == zoneNumber) /* done */ return true;
 
    if (tokens[numberTokens[timeNumber]].length() > 2) /* decimal minutes or seconds, or cannot parse */ {
        if ( timeNumber + 2 != zoneNumber || numberTokens[timeNumber + 1] != numberTokens[timeNumber] + 2
          || (tokens[numberTokens[timeNumber] + 1] != L"." && tokens[numberTokens[timeNumber] + 1] != L",") ) return false;
        const std::wstring_view decimalString = tokens[numberTokens[timeNumber + 1]];
        int64_t v = 0;
        for (size_t i = 0;;) {
            if (i < decimalString.length()) v += decimalString.at(i) - L'0';
            if (++i >= 9) break;
            v *= 10;
        }
        if (tokens[numberTokens[timeNumber]].length() > 4) /* decimal seconds */ pv.ticks += (v + 50) / 100;
                                                      else /* decimal minutes */ pv.ticks  = (v * 6 + 5) / 10;
        return true;
    }
 
    // decimal hours are recognized only if separated from whole hours by a single period or comma,
    // and there are no more numbers before the time zone offset (if any)
 
    if ( timeNumber + 2 == zoneNumber
      && numberTokens[timeNumber + 1] == numberTokens[timeNumber] + 2
      && (tokens[numberTokens[timeNumber] + 1] == L"." || tokens[numberTokens[timeNumber] + 1] == L",") ) {
        const std::wstring_view decimalString = tokens[numberTokens[timeNumber + 1]];
        int64_t v = 0;
        for (size_t i = 0;;) {
            if (i < decimalString.length()) v += decimalString.at(i) - L'0';
            if (++i >= 9) break;
            v *= 10;
        }
        v *= 36;
        pv.minute = static_cast<int>(v / 600000000);
        pv.ticks  = v % 600000000;
        return true;
    }
 
    // minute
 
    pv.minute = tokens[numberTokens[timeNumber + 1]].iValue();
    if (pv.minute < 0 || pv.minute > 59) return false;
    if (timeNumber + 2 == zoneNumber) /* done */ return true;
 
    // decimal minutes are recognized only if separated from whole minutes by a single period or comma,
    // and there are no more numbers before the time zone offset (if any),
    // and the same separator was not used to separate minutes from hours
 
    if ( timeNumber + 3 == zoneNumber
      && numberTokens[timeNumber + 2] == numberTokens[timeNumber + 1] + 2
      && (tokens[numberTokens[timeNumber + 1] + 1] == L"." || tokens[numberTokens[timeNumber + 1] + 1] == L",")
      && ( numberTokens[timeNumber + 1] != numberTokens[timeNumber] + 2 
        || tokens[numberTokens[timeNumber] + 1] != tokens[numberTokens[timeNumber + 1] + 1] ) ) {
        const std::wstring_view decimalString = tokens[numberTokens[timeNumber + 2]];
        int64_t v = 0;
        for (size_t i = 0;;) {
            if (i < decimalString.length()) v += decimalString.at(i) - L'0';
            if (++i >= 9) break;
            v *= 10;
        }
        pv.ticks = (v * 6 + 5) / 10;
        return true;
    }
 
    // seconds
    
    pv.ticks = tokens[numberTokens[timeNumber + 2]].iValue();
    if (pv.ticks < 0 || pv.ticks > 60) return false;
    pv.ticks *= 10000000;
    if (timeNumber + 3 == zoneNumber) /* done */ return true;
 
    // decimal seconds are recognized only if separated from whole seconds by a single period or comma,
    // and there are no more numbers before the time zone offset (if any)
 
    if ( timeNumber + 4 == zoneNumber
      && numberTokens[timeNumber + 3] == numberTokens[timeNumber + 2] + 2
      && (tokens[numberTokens[timeNumber + 2] + 1] == L"." || tokens[numberTokens[timeNumber + 2] + 1] == L",") ) {
        const std::wstring_view decimalString = tokens[numberTokens[timeNumber + 3]];
        int64_t v = 0;
        for (size_t i = 0;;) {
            if (i < decimalString.length()) v += decimalString.at(i) - L'0';
            if (++i >= 9) break;
            v *= 10;
        }
        pv.ticks += (v + 50) / 100;
        return true;
    }
 
    return false;

}


bool TimestampsParse::parsePatternDateText(const std::string_view source, ParsedValues& pv) {

    if (data.timestamps.dateParse.empty()) return false;
    if (!rx.can_search()) return false;
    if (!rx.search(source)) return false;
    std::string year    = rx.str("y");
    std::string doy     = rx.str("D");
    std::string month   = rx.str("M");
    std::string dom     = rx.str("d");
    std::string hour    = rx.str("H");
    std::string minute  = rx.str("m");
    std::string seconds = rx.str("s");
    std::string ampm    = rx.str("t");
    std::string offset  = rx.str("Z");
    if (year.empty()) return false;
    if (doy.empty() && (month.empty() || dom.empty())) return false;
    if (!doy.empty() && !(month.empty() && dom.empty())) return false;

    try {

        std::chrono::sys_days date;
        int nYear = stoi(year);
        if (year.length() == 2) nYear += data.timestamps.twoDigitYearLimit - (data.timestamps.twoDigitYearLimit % 100)
                                       - (nYear > data.timestamps.twoDigitYearLimit % 100 ? 100 : 0);
        if (doy.empty()) {
            int nMonth = 0;
            if (month.find_first_not_of("0123456789 ") == std::string::npos) nMonth = stoi(month);
            else {
                std::wstring wMonth = toWide(month, codepage);
                while (++nMonth < 13) {
                    if (!compareIgnoreCase(wMonth, localeWords.abbrMonth[nMonth - 1])) break;
                    if (!compareIgnoreCase(wMonth, localeWords.fullMonth[nMonth - 1])) break;
                    if (!compareIgnoreCase(wMonth, localeWords.geniMonth[nMonth - 1])) break;
                }
            }
            if (nMonth < 1 || nMonth > 12) return false;
            int nDom = stoi(dom);
            if (nDom < 1 || nDom > 31) return false;
            pv.ymd = std::chrono::year(nYear) / nMonth / nDom;
            if (!pv.ymd.ok()) return false;
        }
        else {
            const int d = stoi(doy);
            if (d < 1 || d > (std::chrono::year(nYear).is_leap() ? 366 : 365)) return false;
            pv.ymd = std::chrono::sys_days(std::chrono::year(nYear) / 1 / 1) + std::chrono::days(d - 1);
        }

        if (!offset.empty()) {
            if (offset == "Z" || offset == "z") pv.offset = 0;
            else {
                bool west = false;
                std::wstring s = toWide(offset, codepage);
                if (s[0] == L'-' || s[0] == L'\u2212') west = true;
                else if (s[0] != L'+') return false;
                switch (s.length()) {
                case 2:
                    if (!(iswdigit(s[1]))) return false;
                    pv.offset = 60 * stoi(s.substr(1, 1));
                    break;
                case 3:
                    if (!(iswdigit(s[1]) && iswdigit(s[2]))) return false;
                    pv.offset = 60 * stoi(s.substr(1, 2));
                    break;
                case 5:
                    if (s[2] == L':') {
                        if (!(iswdigit(s[1]) && iswdigit(s[3]) && iswdigit(s[4]))) return false;
                        pv.offset = 60 * stoi(s.substr(1, 1)) + stoi(s.substr(3, 2));
                    }
                    else {
                        if (!(iswdigit(s[1]) && iswdigit(s[2]) && iswdigit(s[3]) && iswdigit(s[4]))) return false;
                        pv.offset = 60 * stoi(s.substr(1, 2)) + stoi(s.substr(3, 2));
                    }
                    break;
                case 6:
                    if (!(iswdigit(s[1]) && iswdigit(s[2]) && s[3] == L':' && iswdigit(s[4]) && iswdigit(s[5]))) return false;
                    pv.offset = 60 * stoi(s.substr(1, 2)) + stoi(s.substr(4, 2));
                    break;
                default:
                    return false;
                }
                if (west) pv.offset = -pv.offset;
            }
            pv.offsetFound = true;
        }

        pv.hour = hour.empty() ? 0 : stoi(hour);
        if (!ampm.empty()) {
            pv.hour %= 12;
            std::wstring wampm = toWide(ampm, codepage);
            if (sameMark(wampm, localeWords.ampm[1]))
                pv.hour += 12;
            else if (!sameMark(wampm, localeWords.ampm[0]))
                return false;
        }
        pv.minute = minute.empty() ? 0 : stoi(minute);
        if (seconds.empty()) pv.ticks = 0;
        else {
            size_t p = seconds.find_first_not_of("0123456789 ");
            if (p == std::string::npos || (seconds[p] != '.' && seconds[p] != ',')) pv.ticks = 10000000LL * stoi(seconds);
            else {
                pv.ticks = 10000000LL * stoi(seconds.substr(0, p));
                try {
                     pv.ticks += stoi((seconds.substr(p + 1) + "0000000").substr(0, 7));
                }
                catch (...) {}
            }
        }

        return true;

    }
    catch (...) {
        return false;
    }
}

