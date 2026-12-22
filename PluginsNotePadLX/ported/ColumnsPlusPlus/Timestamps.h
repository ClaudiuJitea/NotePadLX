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

#include <chrono>
#include "ColumnsPlusPlus.h"
#include "RegularExpression.h"


// NPLX: the 100 ns ticks that are the unit of the clocks upstream was written for
using Ticks    = std::chrono::duration<int64_t, std::ratio<1, 10000000>>;
using SysTicks = std::chrono::sys_time<Ticks>;
using UtcTicks = std::chrono::utc_time<Ticks>;

inline int64_t utcToSys(int64_t t) { return std::chrono::utc_clock::to_sys(UtcTicks(Ticks(t))).time_since_epoch().count(); }
inline int64_t sysToUtc(int64_t t) { return std::chrono::utc_clock::from_sys(SysTicks(Ticks(t))).time_since_epoch().count(); }


struct LocaleWords {
    std::vector<std::wstring> abbrMonth;
    std::vector<std::wstring> fullMonth;
    std::vector<std::wstring> geniMonth;
    std::vector<std::wstring> dayAbbrev;
    std::vector<std::wstring> dayOfWeek;
    std::vector<std::wstring> ampm;
    const std::wstring locale;
    size_t fullMax = 0;
    size_t geniMax = 0;
    size_t weekMax = 0;
    LocaleWords(const std::wstring locale = L"");
    std::wstring formatTimePoint(int64_t counter, bool leap, const std::chrono::time_zone* tz,
                                 TimestampSettings::DateFormat format, const std::wstring& customPicture) const;
};


class TimestampsCommon {

public:

    struct TimeZone {
        const std::chrono::time_zone* tz;
        std::wstring continent;
        std::wstring city;
    };

    std::map<std::wstring, std::map<std::wstring, TimeZone>> zones;

    TimestampsCommon();
    const std::chrono::time_zone* zoneNamed(const std::wstring& name) const;

};


struct TimestampsParse {

    struct ParsedValues {
        std::chrono::year_month_day ymd;
        int64_t ticks    = 0;
        int hour         = 0;
        int minute       = 0;
        int offset       = 0;
        bool offsetFound = false;
    };

    ColumnsPlusPlusData& data;
    RegularExpression    rx;
    LocaleWords          localeWords;
    unsigned int         codepage = 0;

    TimestampsParse(ColumnsPlusPlusData& data, const std::wstring locale = L"");

    bool parseDateText(const std::string_view source, int64_t& counter, const std::chrono::time_zone* tz);
    bool parseGenericDateText(const std::string_view source, ParsedValues& pv) const;
    bool parsePatternDateText(const std::string_view source, ParsedValues& pv);

};
