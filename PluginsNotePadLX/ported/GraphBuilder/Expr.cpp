// The formulas of Graph Builder: see Expr.h. MIT license (see LICENSE).

#include "Expr.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <functional>
#include <limits>
#include <map>
#include <random>
#include <stdexcept>

namespace gb
{

namespace
{

constexpr Real kNaN = std::numeric_limits<Real>::quiet_NaN();
constexpr Real kPi = 3.14159265358979323846264338327950288L;
constexpr Real kDays1970 = 25569; // a date is the number of days since 1899-12-30, as in Delphi
constexpr int kLoopLimit = 200000;
constexpr int kDepthLimit = 200;

struct SyntaxError : std::runtime_error
{
	using std::runtime_error::runtime_error;
};
struct Refusal {};              // an evaluation that has no answer (TryExcept catches it)
struct Stop {};                 // the run limit or a cancelled calculation
struct ExitWith { Real value; };

int64_t whole(Real v)
{
	if (!(std::fabs(v) < 9.2e18L))
		throw Refusal();
	return std::llrint(v);
}

Real truth(bool b) { return b ? -1 : 0; }

std::string lower(std::string s)
{
	for (char& c : s)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

// ---- dates

int64_t daysFromCivil(int64_t y, int m, int d)
{
	y -= m <= 2;
	const int64_t era = (y >= 0 ? y : y - 399) / 400;
	const int64_t yoe = y - era * 400;
	const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

struct Date
{
	int64_t year = 0;
	int month = 1, day = 1, hour = 0, minute = 0, second = 0, ms = 0;
	int64_t serial = 0; // the whole days
};

Date dateOf(Real v)
{
	if (!(std::fabs(v) < 3e6L))
		throw Refusal();
	const int64_t total = std::llrint(v * 86400000.0L);
	int64_t days = total / 86400000, rest = total % 86400000;
	if (rest < 0)
	{
		rest += 86400000;
		--days;
	}
	Date d;
	d.serial = days;
	int64_t z = days - static_cast<int64_t>(kDays1970) + 719468;
	const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const int64_t doe = z - era * 146097;
	const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const int64_t mp = (5 * doy + 2) / 153;
	d.day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
	d.month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
	d.year = yoe + era * 400 + (d.month <= 2);
	d.hour = static_cast<int>(rest / 3600000);
	d.minute = static_cast<int>(rest / 60000 % 60);
	d.second = static_cast<int>(rest / 1000 % 60);
	d.ms = static_cast<int>(rest % 1000);
	return d;
}

bool leap(int64_t y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }

Real encodeDate(int64_t y, int64_t m, int64_t d)
{
	static const int lengths[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if (y < 1 || y > 9999 || m < 1 || m > 12 || d < 1 || d > lengths[m - 1] + (m == 2 && leap(y) ? 1 : 0))
		throw Refusal();
	return static_cast<Real>(daysFromCivil(y, static_cast<int>(m), static_cast<int>(d))) + kDays1970;
}

Real encodeTime(int64_t h, int64_t m, int64_t s, int64_t ms)
{
	if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59 || ms < 0 || ms > 999)
		throw Refusal();
	return static_cast<Real>(((h * 60 + m) * 60 + s) * 1000 + ms) / 86400000.0L;
}

Real now()
{
	const auto t = std::chrono::system_clock::now();
	const time_t secs = std::chrono::system_clock::to_time_t(t);
	const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch()).count() % 1000;
	std::tm local {};
	localtime_r(&secs, &local);
	return encodeDate(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday)
		+ encodeTime(local.tm_hour, local.tm_min, std::min(local.tm_sec, 59), ms);
}

int dayOfWeekMonday(int64_t serial) { return static_cast<int>(((serial + 5) % 7 + 7) % 7) + 1; } // 1: Monday

int isoWeek(const Date& d)
{
	const int64_t thursday = d.serial + 4 - dayOfWeekMonday(d.serial);
	const Date t = dateOf(static_cast<Real>(thursday));
	const int64_t first = static_cast<int64_t>(encodeDate(t.year, 1, 1));
	return static_cast<int>((thursday - first) / 7) + 1;
}

enum class From { Year, Month, Week, Day, Hour, Minute, Second };

// the time since the start of the year, month... that holds v, in milliseconds
int64_t since(Real v, From from)
{
	const Date d = dateOf(v);
	const int64_t ofDay = ((d.hour * 60LL + d.minute) * 60 + d.second) * 1000 + d.ms;
	switch (from)
	{
		case From::Year: return (d.serial - static_cast<int64_t>(encodeDate(d.year, 1, 1))) * 86400000 + ofDay;
		case From::Month: return (d.day - 1) * 86400000LL + ofDay;
		case From::Week: return (dayOfWeekMonday(d.serial) - 1) * 86400000LL + ofDay;
		case From::Day: return ofDay;
		case From::Hour: return ofDay % 3600000;
		case From::Minute: return ofDay % 60000;
		case From::Second: return d.ms;
	}
	return 0;
}

// day.month.year, or year-month-day, with an optional time
Real readDate(const std::string& s, bool date, bool time)
{
	std::vector<int64_t> n;
	std::string seps;
	for (size_t i = 0; i < s.size();)
	{
		if (std::isdigit(static_cast<unsigned char>(s[i])))
		{
			int64_t v = 0;
			for (; i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])); ++i)
				v = std::min<int64_t>(v * 10 + (s[i] - '0'), 1000000);
			n.push_back(v);
		}
		else
			seps += s[i++];
	}
	Real result = 0;
	size_t at = 0;
	if (date)
	{
		if (n.size() < 3)
			throw Refusal();
		result = n[0] > 31 ? encodeDate(n[0], n[1], n[2]) : encodeDate(n[2], n[1], n[0]);
		at = 3;
	}
	if (time && n.size() > at)
	{
		n.resize(at + 4, 0);
		result += encodeTime(n[at], n[at + 1], n[at + 2], n[at + 3]);
	}
	else if (!date)
		throw Refusal();
	return result;
}

bool readNumber(const std::string& text, bool integer, Real& out)
{
	std::string s;
	for (const char c : text)
		if (c != ' ')
			s += c == ',' ? '.' : c;
	if (s.empty() || !(std::isdigit(static_cast<unsigned char>(s.back())) || s.back() == '.')
		|| s.find_first_not_of("+-.0123456789eE") != std::string::npos)
		return false;
	if (integer && s.find_first_not_of("+-0123456789") != std::string::npos)
		return false;
	size_t used = 0;
	try
	{
		out = std::stold(s, &used);
	}
	catch (const std::exception&)
	{
		return false;
	}
	return used == s.size();
}

// ---- the functions

std::mt19937_64& randomEngine()
{
	thread_local std::mt19937_64 engine { std::random_device {}() };
	return engine;
}

Real randomUnit() { return std::uniform_real_distribution<double>(0, 1)(randomEngine()); }

using Args = const Real*;
using Fn = Real (*)(Context&, Args, int);

struct Function
{
	int min, max; // the number of arguments
	Fn fn;
};

Real sumSquaresFromMean(Args a, int n)
{
	Real mean = 0, sum = 0;
	for (int i = 0; i < n; ++i)
		mean += a[i] / n;
	for (int i = 0; i < n; ++i)
		sum += (a[i] - mean) * (a[i] - mean);
	return sum;
}

int sign(Real a) { return a < 0 ? -1 : a > 0 ? 1 : 0; }

int compareDates(Real a, Real b, bool date, bool time)
{
	const Date x = dateOf(a), y = dateOf(b);
	if (date && x.serial != y.serial)
		return x.serial < y.serial ? -1 : 1;
	return time ? sign(static_cast<Real>(since(a, From::Day) - since(b, From::Day))) : 0;
}

Real between(Real a, Real b, Real msEach) { return std::trunc(std::fabs(std::round((a - b) * 86400000.0L)) / msEach); }

const std::map<std::string, Function>& functions()
{
	constexpr int many = 1000;
#define F(NAME, MIN, MAX, EXPR) { NAME, { MIN, MAX, [](Context& c, Args a, int n) -> Real { (void)c; (void)a; (void)n; return EXPR; } } }
	static const std::map<std::string, Function> table = {
		F("sqr", 1, 1, a[0] * a[0]), F("sqrt", 1, 1, std::sqrt(a[0])),
		F("intpower", 2, 2, std::pow(a[0], static_cast<Real>(whole(a[1])))),
		F("succ", 1, 1, a[0] + 1), F("pred", 1, 1, a[0] - 1),
		F("random", 0, 1, n == 0 ? randomUnit() : std::floor(randomUnit() * static_cast<Real>(whole(a[0])))),
		F("randomrange", 2, 2, std::floor(randomUnit() * (a[1] - a[0])) + a[0]),
		F("randomfrom", 1, many, a[std::min(n - 1, static_cast<int>(randomUnit() * n))]),
		F("randg", 2, 2, std::normal_distribution<double>(0, 1)(randomEngine()) * a[1] + a[0]),
		{ "sum", { 1, many, [](Context&, Args a, int n) { Real s = 0; while (n--) s += a[n]; return s; } } },
		{ "sumint", { 1, many, [](Context&, Args a, int n) { Real s = 0; while (n--) s += static_cast<Real>(whole(a[n])); return s; } } },
		{ "sumofsquares", { 1, many, [](Context&, Args a, int n) { Real s = 0; while (n--) s += a[n] * a[n]; return s; } } },
		{ "norm", { 1, many, [](Context&, Args a, int n) { Real s = 0; while (n--) s += a[n] * a[n]; return std::sqrt(s); } } },
		{ "mean", { 1, many, [](Context&, Args a, int n) { Real s = 0; for (int i = 0; i < n; ++i) s += a[i]; return s / n; } } },
		F("totalvariance", 1, many, sumSquaresFromMean(a, n)),
		F("variance", 1, many, n < 2 ? 0 : sumSquaresFromMean(a, n) / (n - 1)),
		F("popnvariance", 1, many, sumSquaresFromMean(a, n) / n),
		F("stddev", 1, many, n < 2 ? 0 : std::sqrt(sumSquaresFromMean(a, n) / (n - 1))),
		F("popnstddev", 1, many, std::sqrt(sumSquaresFromMean(a, n) / n)),
		{ "poly", { 2, many, [](Context&, Args a, int n) { Real s = 0; for (int i = n - 1; i > 0; --i) s = s * a[0] + a[i]; return s; } } },
		F("min", 1, many, *std::min_element(a, a + n)), F("minvalue", 1, many, *std::min_element(a, a + n)),
		F("max", 1, many, *std::max_element(a, a + n)), F("maxvalue", 1, many, *std::max_element(a, a + n)),
		F("minintvalue", 1, many, static_cast<Real>(whole(*std::min_element(a, a + n)))),
		F("maxintvalue", 1, many, static_cast<Real>(whole(*std::max_element(a, a + n)))),
		{ "factorial", { 1, 1, [](Context&, Args a, int) {
			const int64_t k = whole(a[0]);
			if (k < 0)
				return kNaN;
			return k > 1754 ? std::numeric_limits<Real>::infinity() : std::round(std::tgamma(static_cast<Real>(k) + 1));
		} } },
		F("ldexp", 2, 2, a[0] * std::exp2(static_cast<Real>(whole(a[1])))),
		F("sin", 1, 1, std::sin(a[0])), F("cos", 1, 1, std::cos(a[0])), F("tan", 1, 1, std::tan(a[0])),
		F("cotan", 1, 1, 1 / std::tan(a[0])), F("sec", 1, 1, 1 / std::cos(a[0])), F("csc", 1, 1, 1 / std::sin(a[0])),
		F("sinh", 1, 1, std::sinh(a[0])), F("cosh", 1, 1, std::cosh(a[0])), F("tanh", 1, 1, std::tanh(a[0])),
		F("cotanh", 1, 1, 1 / std::tanh(a[0])), F("sech", 1, 1, 1 / std::cosh(a[0])), F("csch", 1, 1, 1 / std::sinh(a[0])),
		F("arcsin", 1, 1, std::asin(a[0])), F("arccos", 1, 1, std::acos(a[0])), F("arctan", 1, 1, std::atan(a[0])),
		F("arccotan", 1, 1, a[0] == 0 ? kPi / 2 : std::atan(1 / a[0])), F("arcsec", 1, 1, std::acos(1 / a[0])), F("arccsc", 1, 1, std::asin(1 / a[0])),
		F("arcsinh", 1, 1, std::asinh(a[0])), F("arccosh", 1, 1, std::acosh(a[0])), F("arctanh", 1, 1, std::atanh(a[0])),
		F("arccotanh", 1, 1, std::atanh(1 / a[0])), F("arcsech", 1, 1, std::acosh(1 / a[0])), F("arccsch", 1, 1, std::asinh(1 / a[0])),
		F("arctan2", 2, 2, std::atan2(a[0], a[1])), F("hypot", 2, 2, std::hypot(a[0], a[1])),
		F("radtodeg", 1, 1, a[0] * 180 / kPi), F("radtograd", 1, 1, a[0] * 200 / kPi), F("radtocycle", 1, 1, a[0] / (2 * kPi)),
		F("degtorad", 1, 1, a[0] * kPi / 180), F("degtograd", 1, 1, a[0] * 10 / 9), F("degtocycle", 1, 1, a[0] / 360),
		F("gradtorad", 1, 1, a[0] * kPi / 200), F("gradtodeg", 1, 1, a[0] * 9 / 10), F("gradtocycle", 1, 1, a[0] / 400),
		F("cycletorad", 1, 1, a[0] * 2 * kPi), F("cycletodeg", 1, 1, a[0] * 360), F("cycletograd", 1, 1, a[0] * 400),
		F("ln", 1, 1, std::log(a[0])), F("lg", 1, 1, std::log10(a[0])), F("log10", 1, 1, std::log10(a[0])), F("log2", 1, 1, std::log2(a[0])),
		F("log", 2, 2, std::log(a[1]) / std::log(a[0])), F("exp", 1, 1, std::exp(a[0])), F("lnxp1", 1, 1, std::log1p(a[0])),
		F("int", 1, 1, std::trunc(a[0])), F("trunc", 1, 1, std::trunc(a[0])), F("frac", 1, 1, a[0] - std::trunc(a[0])),
		F("round", 1, 1, std::nearbyint(a[0])), F("abs", 1, 1, std::fabs(a[0])), F("ceil", 1, 1, std::ceil(a[0])), F("floor", 1, 1, std::floor(a[0])),
		{ "roundto", { 2, 2, [](Context&, Args a, int) {
			const Real unit = std::pow(10.0L, static_cast<Real>(whole(a[1])));
			return unit < 1 ? std::nearbyint(a[0] * std::round(1 / unit)) / std::round(1 / unit) : std::nearbyint(a[0] / unit) * unit;
		} } },
		F("samevalue", 2, 3, truth(std::fabs(a[0] - a[1]) <= (n > 2 ? a[2] : c.epsilon))),
		F("iszero", 1, 2, truth(std::fabs(a[0]) <= (n > 1 ? a[1] : c.epsilon))),
		F("ensurerange", 3, 3, a[0] < a[1] ? a[1] : a[0] > a[2] ? a[2] : a[0]),
		F("bxor", 2, 2, static_cast<Real>(whole(a[0]) ^ whole(a[1]))),
		F("false", 0, 0, 0), F("true", 0, 0, -1), F("void", 0, 0, 0),
		F("getepsilon", 0, 0, c.epsilon), F("setepsilon", 1, 1, (c.epsilon = std::fabs(a[0]))),
		// casts
		F("shortint", 1, 1, static_cast<int8_t>(whole(a[0]))), F("byte", 1, 1, static_cast<uint8_t>(whole(a[0]))),
		F("smallint", 1, 1, static_cast<int16_t>(whole(a[0]))), F("word", 1, 1, static_cast<uint16_t>(whole(a[0]))),
		F("integer", 1, 1, static_cast<int32_t>(whole(a[0]))), F("longword", 1, 1, static_cast<uint32_t>(whole(a[0]))),
		F("nativeint", 1, 1, static_cast<Real>(whole(a[0]))), F("nativeuint", 1, 1, static_cast<Real>(static_cast<uint64_t>(whole(a[0])))),
		F("int64", 1, 1, static_cast<Real>(whole(a[0]))), F("single", 1, 1, static_cast<float>(a[0])),
		F("double", 1, 1, static_cast<double>(a[0])), F("extended", 1, 1, a[0]),
		// dates and times
		F("datetime", 0, 0, now()), F("date", 0, 0, std::floor(now())), F("time", 0, 0, now() - std::floor(now())),
		F("year", 0, 0, static_cast<Real>(dateOf(now()).year)), F("month", 0, 0, dateOf(now()).month), F("day", 0, 0, dateOf(now()).day),
		F("hour", 0, 0, dateOf(now()).hour), F("minute", 0, 0, dateOf(now()).minute), F("second", 0, 0, dateOf(now()).second),
		F("millisecond", 0, 0, dateOf(now()).ms),
		F("dayofweek", 0, 1, dayOfWeekMonday(dateOf(n ? a[0] : now()).serial) % 7 + 1),
		F("dateof", 1, 1, std::floor(a[0])), F("timeof", 1, 1, a[0] - std::floor(a[0])),
		F("yearof", 1, 1, static_cast<Real>(dateOf(a[0]).year)), F("getyear", 1, 1, static_cast<Real>(dateOf(a[0]).year)),
		F("monthof", 1, 1, dateOf(a[0]).month), F("getmonth", 1, 1, dateOf(a[0]).month), F("monthoftheyear", 1, 1, dateOf(a[0]).month),
		F("dayof", 1, 1, dateOf(a[0]).day), F("getday", 1, 1, dateOf(a[0]).day), F("dayofthemonth", 1, 1, dateOf(a[0]).day),
		F("getdayofweek", 1, 1, dayOfWeekMonday(dateOf(a[0]).serial) % 7 + 1), F("dayoftheweek", 1, 1, dayOfWeekMonday(dateOf(a[0]).serial)),
		F("hourof", 1, 1, dateOf(a[0]).hour), F("gethour", 1, 1, dateOf(a[0]).hour), F("houroftheday", 1, 1, dateOf(a[0]).hour),
		F("minuteof", 1, 1, dateOf(a[0]).minute), F("getminute", 1, 1, dateOf(a[0]).minute), F("minuteofthehour", 1, 1, dateOf(a[0]).minute),
		F("secondof", 1, 1, dateOf(a[0]).second), F("getsecond", 1, 1, dateOf(a[0]).second), F("secondoftheminute", 1, 1, dateOf(a[0]).second),
		F("millisecondof", 1, 1, dateOf(a[0]).ms), F("getmillisecond", 1, 1, dateOf(a[0]).ms), F("millisecondofthesecond", 1, 1, dateOf(a[0]).ms),
		F("weekof", 1, 1, isoWeek(dateOf(a[0]))), F("weekoftheyear", 1, 1, isoWeek(dateOf(a[0]))),
		F("weekofthemonth", 1, 1, (dateOf(a[0]).day - 1) / 7 + 1),
		F("dayoftheyear", 1, 1, since(a[0], From::Year) / 86400000 + 1),
		F("houroftheyear", 1, 1, since(a[0], From::Year) / 3600000), F("minuteoftheyear", 1, 1, since(a[0], From::Year) / 60000),
		F("secondoftheyear", 1, 1, since(a[0], From::Year) / 1000), F("millisecondoftheyear", 1, 1, since(a[0], From::Year)),
		F("hourofthemonth", 1, 1, since(a[0], From::Month) / 3600000), F("minuteofthemonth", 1, 1, since(a[0], From::Month) / 60000),
		F("secondofthemonth", 1, 1, since(a[0], From::Month) / 1000), F("millisecondofthemonth", 1, 1, since(a[0], From::Month)),
		F("houroftheweek", 1, 1, since(a[0], From::Week) / 3600000), F("minuteoftheweek", 1, 1, since(a[0], From::Week) / 60000),
		F("secondoftheweek", 1, 1, since(a[0], From::Week) / 1000), F("millisecondoftheweek", 1, 1, since(a[0], From::Week)),
		F("minuteoftheday", 1, 1, since(a[0], From::Day) / 60000), F("secondoftheday", 1, 1, since(a[0], From::Day) / 1000),
		F("millisecondoftheday", 1, 1, since(a[0], From::Day)), F("secondofthehour", 1, 1, since(a[0], From::Hour) / 1000),
		F("millisecondofthehour", 1, 1, since(a[0], From::Hour)), F("millisecondoftheminute", 1, 1, since(a[0], From::Minute)),
		F("yearsbetween", 2, 2, std::trunc(std::fabs(a[0] - a[1]) / 365.25L)), F("monthsbetween", 2, 2, std::trunc(std::fabs(a[0] - a[1]) / 30.4375L)),
		F("weeksbetween", 2, 2, between(a[0], a[1], 604800000)), F("daysbetween", 2, 2, between(a[0], a[1], 86400000)),
		F("hoursbetween", 2, 2, between(a[0], a[1], 3600000)), F("minutesbetween", 2, 2, between(a[0], a[1], 60000)),
		F("secondsbetween", 2, 2, between(a[0], a[1], 1000)), F("millisecondsbetween", 2, 2, between(a[0], a[1], 1)),
		F("comparedatetime", 2, 2, compareDates(a[0], a[1], true, true)), F("comparedate", 2, 2, compareDates(a[0], a[1], true, false)),
		F("comparetime", 2, 2, compareDates(a[0], a[1], false, true)),
		F("samedatetime", 2, 2, truth(!compareDates(a[0], a[1], true, true))), F("samedate", 2, 2, truth(!compareDates(a[0], a[1], true, false))),
		F("sametime", 2, 2, truth(!compareDates(a[0], a[1], false, true))),
		F("encodedate", 3, 3, encodeDate(whole(a[0]), whole(a[1]), whole(a[2]))),
		F("encodetime", 4, 4, encodeTime(whole(a[0]), whole(a[1]), whole(a[2]), whole(a[3]))),
		F("encodedatetime", 7, 7, encodeDate(whole(a[0]), whole(a[1]), whole(a[2])) + encodeTime(whole(a[3]), whole(a[4]), whole(a[5]), whole(a[6]))),
		F("gettickcount", 0, 0, static_cast<Real>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count())),
	};
#undef F
	return table;
}

const std::map<std::string, Real>& constants()
{
	static const std::map<std::string, Real> table = {
		{ "pi", kPi }, { "monday", 1 }, { "tuesday", 2 }, { "wednesday", 3 }, { "thursday", 4 }, { "friday", 5 }, { "saturday", 6 }, { "sunday", 7 },
		{ "january", 1 }, { "february", 2 }, { "march", 3 }, { "april", 4 }, { "may", 5 }, { "june", 6 }, { "july", 7 }, { "august", 8 },
		{ "september", 9 }, { "october", 10 }, { "november", 11 }, { "december", 12 },
		{ "lessthanvalue", -1 }, { "equalsvalue", 0 }, { "greaterthanvalue", 1 },
		{ "kilobyte", 1024.0L }, { "megabyte", 1048576.0L }, { "gigabyte", 1073741824.0L }, { "terabyte", 1099511627776.0L }, { "petabyte", 1125899906842624.0L },
		{ "minshortint", -128 }, { "maxshortint", 127 }, { "minbyte", 0 }, { "maxbyte", 255 }, { "minsmallint", -32768 }, { "maxsmallint", 32767 },
		{ "minword", 0 }, { "maxword", 65535 }, { "mininteger", -2147483648.0L }, { "maxinteger", 2147483647.0L },
		{ "minlongword", 0 }, { "maxlongword", 4294967295.0L }, { "minint64", -9223372036854775808.0L }, { "maxint64", 9223372036854775807.0L },
		{ "minnativeint", -9223372036854775808.0L }, { "maxnativeint", 9223372036854775807.0L },
		{ "minsingle", std::numeric_limits<float>::min() }, { "maxsingle", std::numeric_limits<float>::max() },
		{ "mindouble", std::numeric_limits<double>::min() }, { "maxdouble", std::numeric_limits<double>::max() },
		{ "tiny", 1e-16L }, { "huge", 1e16L },
	};
	return table;
}

}

enum class Op
{
	Number, Variable, Call, Assign,
	Add, Subtract, Multiply, Divide, IntegerDivide, Modulo, Power, Root, Negate, Not,
	And, Or, Xor, BitAnd, BitOr, ShiftLeft, ShiftRight,
	Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual,
	Script, If, For, Repeat, While, TryExcept, TryFinally, Exit, Deriv, Delete, Find, New, Set, Fail
};

struct Node
{
	Op op = Op::Number;
	Real value = 0;
	int slot = 0;
	Fn fn = nullptr;
	std::vector<std::unique_ptr<Node>> kids;
};

namespace
{

using NodePtr = std::unique_ptr<Node>;

Real run(const Node& n, Context& c);

void turn(Context& c)
{
	if (--c.loopsLeft < 0 || ((c.loopsLeft & 255) == 0 && c.stopped()))
		throw Stop();
}

Real derivative(const Node& n, Context& c)
{
	const int slot = n.kids[1]->slot;
	const Real old = c.vars[slot];
	const Real at = n.kids.size() > 2 ? run(*n.kids[2], c) : old;
	const Real h = 1e-3L * std::max<Real>(1, std::fabs(at));
	const auto f = [&](Real shift) {
		c.vars[slot] = at + shift;
		return run(*n.kids[0], c);
	};
	Real result = kNaN;
	try
	{
		result = (8 * (f(h) - f(-h)) - (f(2 * h) - f(-2 * h))) / (12 * h);
	}
	catch (...)
	{
		c.vars[slot] = old;
		throw;
	}
	c.vars[slot] = old;
	return result;
}

Real run(const Node& n, Context& c)
{
	const auto kid = [&](size_t i) { return run(*n.kids[i], c); };
	switch (n.op)
	{
		case Op::Number: return n.value;
		case Op::Variable:
			if (!c.known[n.slot])
				throw Refusal();
			return c.vars[n.slot];
		case Op::Assign:
		{
			const Real v = kid(0);
			c.known[n.slot] = 1;
			return c.vars[n.slot] = v;
		}
		case Op::Set: // -1: done, 0: there is no such variable
		case Op::New:
		{
			if ((n.op == Op::New) == static_cast<bool>(c.known[n.slot]))
				return 0;
			c.vars[n.slot] = kid(0);
			c.known[n.slot] = 1;
			return -1;
		}
		case Op::Find: return truth(c.known[n.slot]);
		case Op::Delete:
		{
			const Real had = truth(c.known[n.slot]);
			c.known[n.slot] = 0;
			return had;
		}
		case Op::Call:
		{
			Real few[8];
			std::vector<Real> more;
			Real* a = few;
			if (n.kids.size() > 8)
			{
				more.resize(n.kids.size());
				a = more.data();
			}
			for (size_t i = 0; i < n.kids.size(); ++i)
				a[i] = kid(i);
			return n.fn(c, a, static_cast<int>(n.kids.size()));
		}
		case Op::Add: return kid(0) + kid(1);
		case Op::Subtract: return kid(0) - kid(1);
		case Op::Multiply: return kid(0) * kid(1);
		case Op::Divide: return kid(0) / kid(1);
		case Op::IntegerDivide:
		case Op::Modulo:
		{
			const int64_t a = whole(kid(0)), b = whole(kid(1));
			if (b == 0)
				throw Refusal();
			if (b == -1)
				return n.op == Op::Modulo ? 0 : -static_cast<Real>(a);
			return static_cast<Real>(n.op == Op::Modulo ? a % b : a / b);
		}
		case Op::Power: return std::pow(kid(0), kid(1));
		case Op::Root: return std::pow(kid(0), 1 / kid(1));
		case Op::Negate: return -kid(0);
		case Op::Not: return static_cast<Real>(~whole(kid(0)));
		case Op::And:
		case Op::BitAnd: return static_cast<Real>(whole(kid(0)) & whole(kid(1)));
		case Op::Or:
		case Op::BitOr: return static_cast<Real>(whole(kid(0)) | whole(kid(1)));
		case Op::Xor: return static_cast<Real>(whole(kid(0)) ^ whole(kid(1)));
		case Op::ShiftLeft:
		case Op::ShiftRight:
		{
			const uint64_t a = static_cast<uint64_t>(whole(kid(0)));
			const int64_t b = whole(kid(1)) & 63;
			return static_cast<Real>(static_cast<int64_t>(n.op == Op::ShiftLeft ? a << b : a >> b));
		}
		case Op::Equal: return truth(std::fabs(kid(0) - kid(1)) <= c.epsilon);
		case Op::NotEqual: return truth(!(std::fabs(kid(0) - kid(1)) <= c.epsilon));
		case Op::Less: return truth(kid(0) < kid(1));
		case Op::LessEqual: return truth(kid(0) <= kid(1));
		case Op::Greater: return truth(kid(0) > kid(1));
		case Op::GreaterEqual: return truth(kid(0) >= kid(1));
		case Op::Script:
		{
			Real last = 0;
			for (size_t i = 0; i < n.kids.size(); ++i)
				last = kid(i);
			return last;
		}
		case Op::If: return kid(0) != 0 ? kid(1) : n.kids.size() > 2 ? kid(2) : 0;
		case Op::For:
		{
			const int64_t from = whole(kid(0)), to = whole(kid(1));
			Real last = 0;
			for (int64_t i = from; i <= to; ++i)
			{
				turn(c);
				c.vars[n.slot] = static_cast<Real>(i);
				c.known[n.slot] = 1;
				last = kid(2);
			}
			return last;
		}
		case Op::Repeat:
		{
			bool any = false;
			do
			{
				turn(c);
				any = kid(0) != 0 || any;
			} while (kid(1) == 0);
			return truth(any);
		}
		case Op::While:
		{
			bool any = false;
			while (kid(0) != 0)
			{
				turn(c);
				any = kid(1) != 0 || any;
			}
			return truth(any);
		}
		case Op::TryExcept:
			try
			{
				const Real v = kid(0);
				if (std::isfinite(v))
					return v;
			}
			catch (const Refusal&) {}
			return kid(1);
		case Op::TryFinally:
		{
			Real v = 0;
			try
			{
				v = kid(0);
			}
			catch (const Refusal&)
			{
				kid(1);
				throw;
			}
			kid(1);
			return v;
		}
		case Op::Exit: throw ExitWith { kid(0) };
		case Op::Deriv: return derivative(n, c);
		case Op::Fail: throw Refusal();
	}
	return kNaN;
}

// ---- the parser

struct Token
{
	enum Kind { End, Number, Name, Text, Sign } kind = End;
	std::string text; // a name in lowercase
	Real value = 0;
	size_t start = 0, end = 0;
};

std::vector<Token> tokenize(const std::string& s)
{
	std::vector<Token> out;
	size_t i = 0;
	while (i < s.size())
	{
		const unsigned char ch = static_cast<unsigned char>(s[i]);
		if (std::isspace(ch))
		{
			++i;
			continue;
		}
		Token t;
		t.start = i;
		const auto digit = [&](size_t k) { return k < s.size() && std::isdigit(static_cast<unsigned char>(s[k])); };
		if (std::isdigit(ch) || (ch == '.' && digit(i + 1)))
		{
			while (digit(i))
				++i;
			if (i < s.size() && s[i] == '.' && digit(i + 1))
				for (++i; digit(i);)
					++i;
			if (i < s.size() && (s[i] == 'e' || s[i] == 'E') && (digit(i + 1) || (i + 1 < s.size() && (s[i + 1] == '-' || s[i + 1] == '+') && digit(i + 2))))
				for (i += 2; digit(i);)
					++i;
			t.kind = Token::Number;
			if (!readNumber(s.substr(t.start, i - t.start), false, t.value))
				throw SyntaxError("a number that cannot be read: " + s.substr(t.start, i - t.start));
		}
		else if (std::isalpha(ch) || ch == '_')
		{
			while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_'))
				++i;
			t.kind = Token::Name;
			t.text = lower(s.substr(t.start, i - t.start));
		}
		else if (ch == '"')
		{
			const size_t close = s.find('"', i + 1);
			if (close == std::string::npos)
				throw SyntaxError("a text that does not end");
			t.kind = Token::Text;
			t.text = s.substr(i + 1, close - i - 1);
			i = close + 1;
		}
		else
		{
			static const char* const signs[] = { "**", "//", "<<", ">>", "<>", "<=", ">=", "&&", "||", ":=" };
			t.kind = Token::Sign;
			for (const char* two : signs)
				if (s.compare(i, 2, two) == 0)
					t.text = two;
			if (t.text.empty())
			{
				if (!std::strchr("+-*/^&|~!=<>(),;[]{}", ch))
					throw SyntaxError("a character that is not known here: " + s.substr(i, 1));
				t.text = s.substr(i, 1);
			}
			i += t.text.size();
		}
		t.end = i;
		out.push_back(std::move(t));
	}
	Token end;
	end.start = end.end = s.size();
	out.push_back(end);
	return out;
}

class Parser
{
public:
	Parser(const Token* first, const Token* last, int depth = 0) : _depth(depth) // last: not read
	{
		_tokens.assign(first, last);
		_tokens.push_back(Token());
		_slots = { { "x", 0 }, { "t", 0 } };
		for (size_t i = 0; i + 1 < _tokens.size(); ++i) // the names that the formula itself makes
		{
			const auto is = [&](size_t k, const char* sign) { return k < _tokens.size() && _tokens[k].kind == Token::Sign && _tokens[k].text == sign; };
			if (_tokens[i].kind != Token::Name)
				continue;
			if (is(i + 1, ":="))
				declare(_tokens[i].text);
			else if ((_tokens[i].text == "new" || _tokens[i].text == "for") && is(i + 1, "(") && i + 2 < _tokens.size()
				&& (_tokens[i + 2].kind == Token::Name || _tokens[i + 2].kind == Token::Text))
				declare(lower(_tokens[i + 2].text));
		}
	}

	NodePtr parse()
	{
		NodePtr n = script("");
		if (_tokens[_at].kind != Token::End)
			fail();
		return n;
	}
	size_t slots() const { return _count; }
	bool usesX = false;

private:
	struct Deeper
	{
		explicit Deeper(int& d) : depth(d)
		{
			if (++depth > kDepthLimit)
				throw SyntaxError("the formula is nested too deeply");
		}
		~Deeper() { --depth; }
		int& depth;
	};

	void declare(const std::string& name)
	{
		if (functions().count(name) || constants().count(name))
			throw SyntaxError("the name is taken: " + name);
		if (_slots.emplace(name, static_cast<int>(_count)).second)
			++_count;
	}
	[[noreturn]] void fail() const
	{
		const Token& t = _tokens[_at];
		throw SyntaxError(t.kind == Token::End ? "the formula is not complete"
			: "not expected here: " + (t.kind == Token::Number ? std::string("a number") : t.text));
	}
	bool peek(const char* sign) const { return _tokens[_at].kind == Token::Sign && _tokens[_at].text == sign; }
	bool take(const char* sign)
	{
		if (!peek(sign))
			return false;
		++_at;
		return true;
	}
	bool word(const char* name)
	{
		if (_tokens[_at].kind != Token::Name || _tokens[_at].text != name)
			return false;
		++_at;
		return true;
	}
	void need(const char* sign)
	{
		if (!take(sign))
			fail();
	}
	static NodePtr make(Op op, NodePtr a = nullptr, NodePtr b = nullptr)
	{
		auto n = std::make_unique<Node>();
		n->op = op;
		if (a)
			n->kids.push_back(std::move(a));
		if (b)
			n->kids.push_back(std::move(b));
		return n;
	}

	NodePtr script(const char* close) // statements with ; between them
	{
		std::vector<NodePtr> all;
		do
		{
			if (_tokens[_at].kind == Token::End || (*close && peek(close)))
				break;
			all.push_back(expression());
		} while (take(";"));
		if (all.empty())
			fail();
		if (all.size() == 1)
			return std::move(all[0]);
		NodePtr n = make(Op::Script);
		n->kids = std::move(all);
		return n;
	}

	NodePtr expression()
	{
		const Deeper deeper(_depth);
		if (_tokens[_at].kind == Token::Name && _tokens[_at + 1].kind == Token::Sign && _tokens[_at + 1].text == ":=")
		{
			const int slot = variable(_tokens[_at].text);
			_at += 2;
			NodePtr n = make(Op::Assign, expression());
			n->slot = slot;
			return n;
		}
		return disjunction();
	}
	NodePtr disjunction()
	{
		NodePtr n = conjunction();
		while (word("or") || take("||"))
			n = make(Op::Or, std::move(n), conjunction());
		return n;
	}
	NodePtr conjunction()
	{
		NodePtr n = comparison();
		while (word("and") || take("&&"))
			n = make(Op::And, std::move(n), comparison());
		return n;
	}
	NodePtr comparison()
	{
		static const struct { const char* sign; Op op; } all[] = { { "=", Op::Equal }, { "<>", Op::NotEqual }, { "<=", Op::LessEqual },
			{ ">=", Op::GreaterEqual }, { "<", Op::Less }, { ">", Op::Greater } };
		NodePtr n = sum();
		for (bool again = true; again;)
		{
			again = false;
			for (const auto& one : all)
				if (take(one.sign))
				{
					n = make(one.op, std::move(n), sum());
					again = true;
					break;
				}
		}
		return n;
	}
	NodePtr sum()
	{
		NodePtr n = product();
		for (;;)
		{
			if (take("+"))
				n = make(Op::Add, std::move(n), product());
			else if (take("-"))
				n = make(Op::Subtract, std::move(n), product());
			else
				return n;
		}
	}
	NodePtr product()
	{
		static const struct { const char* sign; bool name; Op op; } all[] = { { "*", false, Op::Multiply }, { "/", false, Op::Divide },
			{ "div", true, Op::IntegerDivide }, { "mod", true, Op::Modulo }, { "xor", true, Op::Xor }, { "^", false, Op::Xor },
			{ "&", false, Op::BitAnd }, { "|", false, Op::BitOr }, { "shl", true, Op::ShiftLeft }, { "<<", false, Op::ShiftLeft },
			{ "shr", true, Op::ShiftRight }, { ">>", false, Op::ShiftRight } };
		NodePtr n = unary();
		for (bool again = true; again;)
		{
			again = false;
			for (const auto& one : all)
				if (one.name ? word(one.sign) : take(one.sign))
				{
					n = make(one.op, std::move(n), unary());
					again = true;
					break;
				}
			if (!again && word("log")) // 2 log x
			{
				n = make(Op::Call, std::move(n), unary());
				n->fn = functions().at("log").fn;
				again = true;
			}
		}
		return n;
	}
	NodePtr unary()
	{
		const Deeper deeper(_depth);
		if (take("-"))
			return make(Op::Negate, unary());
		if (take("+"))
			return unary();
		if (word("not") || take("!") || take("~"))
			return make(Op::Not, unary());
		return power();
	}
	NodePtr power()
	{
		NodePtr n = primary();
		for (;;)
		{
			const bool root = peek("//");
			if (!root && !peek("**") && !(_tokens[_at].kind == Token::Name && _tokens[_at].text == "degree"))
				return n;
			++_at;
			NodePtr right;
			if (take("-"))
				right = make(Op::Negate, primary());
			else
			{
				take("+");
				right = primary();
			}
			n = make(root ? Op::Root : Op::Power, std::move(n), std::move(right));
		}
	}
	int variable(const std::string& name)
	{
		const auto it = _slots.find(name);
		if (it == _slots.end())
			throw SyntaxError("a name that is not known: " + name);
		if (it->second == 0)
			usesX = true;
		return it->second;
	}
	int variableArgument()
	{
		const Token& t = _tokens[_at];
		if (t.kind != Token::Name && t.kind != Token::Text)
			fail();
		++_at;
		return variable(lower(t.text));
	}
	std::string textArgument()
	{
		if (_tokens[_at].kind != Token::Text)
			throw SyntaxError("a text in double quotes is needed here");
		return _tokens[_at++].text;
	}

	NodePtr primary()
	{
		const Deeper deeper(_depth);
		const Token t = _tokens[_at];
		static const char* const brackets[][2] = { { "(", ")" }, { "[", "]" }, { "{", "}" } };
		for (const auto& pair : brackets)
			if (take(pair[0]))
			{
				NodePtr n = script(pair[1]);
				need(pair[1]);
				return n;
			}
		if (t.kind == Token::Number)
		{
			++_at;
			NodePtr n = make(Op::Number);
			n->value = t.value;
			return n;
		}
		if (t.kind != Token::Name)
			fail();
		++_at;
		if (peek("("))
			if (NodePtr n = special(t.text))
				return n;
		const auto fn = functions().find(t.text);
		if (fn != functions().end())
			return call(t.text, fn->second);
		if (const auto c = constants().find(t.text); c != constants().end())
		{
			NodePtr n = make(Op::Number);
			n->value = c->second;
			return n;
		}
		NodePtr n = make(Op::Variable);
		n->slot = variable(t.text);
		return n;
	}

	NodePtr call(const std::string& name, const Function& f)
	{
		NodePtr n = make(Op::Call);
		n->fn = f.fn;
		if (take("("))
		{
			if (!peek(")"))
				do
					n->kids.push_back(expression());
				while (take(","));
			need(")");
		}
		else if (f.min == 1) // sin x
			n->kids.push_back(unary());
		const int count = static_cast<int>(n->kids.size());
		if (count < f.min || count > f.max)
			throw SyntaxError(name + " takes " + std::to_string(f.min) + (f.max == f.min ? "" : f.max > 100 ? " or more" : " to " + std::to_string(f.max)) + " values");
		return n;
	}

	NodePtr special(const std::string& name) // the forms whose arguments are not all values
	{
		static const std::map<std::string, std::pair<Op, int>> lazy = { { "script", { Op::Script, 1 } }, { "if", { Op::If, 2 } }, { "ifthen", { Op::If, 3 } },
			{ "repeat", { Op::Repeat, 2 } }, { "while", { Op::While, 2 } }, { "tryexcept", { Op::TryExcept, 2 } }, { "tryfinally", { Op::TryFinally, 2 } },
			{ "exit", { Op::Exit, 1 } } };
		if (const auto it = lazy.find(name); it != lazy.end())
		{
			need("(");
			NodePtr n = make(it->second.first);
			do
				n->kids.push_back(expression());
			while (take(",") || (it->second.first == Op::Script && take(";") && !peek(")")));
			need(")");
			const size_t min = static_cast<size_t>(it->second.second), max = name == "script" ? 1000 : name == "if" ? 3 : min;
			if (n->kids.size() < min || n->kids.size() > max)
				throw SyntaxError(name + " takes another number of values");
			return n;
		}
		if (name == "for" || name == "new" || name == "set")
		{
			need("(");
			NodePtr n = make(name == "for" ? Op::For : name == "new" ? Op::New : Op::Set);
			n->slot = variableArgument();
			while (take(","))
			{
				if (name == "new" && n->kids.size() == 1) // the type: every value is an Extended here
				{
					if (_tokens[_at].kind != Token::Name && _tokens[_at].kind != Token::Text && _tokens[_at].kind != Token::Number)
						fail();
					++_at;
					break;
				}
				n->kids.push_back(expression());
			}
			need(")");
			if (n->kids.size() != (name == "for" ? 3u : 1u))
				throw SyntaxError(name + " takes another number of values");
			return n;
		}
		if (name == "find" || name == "delete" || name == "get")
		{
			need("(");
			NodePtr n = make(name == "find" ? Op::Find : name == "delete" ? Op::Delete : Op::Variable);
			n->slot = variableArgument();
			need(")");
			return n;
		}
		if (name == "deriv")
		{
			need("(");
			NodePtr n = make(Op::Deriv, expression());
			need(",");
			NodePtr by = make(Op::Variable);
			by->slot = variableArgument();
			n->kids.push_back(std::move(by));
			if (take(","))
				n->kids.push_back(expression());
			need(")");
			return n;
		}
		if (name == "setdecimalseparator") // numbers in a text are read with both separators
		{
			need("(");
			textArgument();
			need(")");
			return make(Op::Number);
		}
		if (name == "parse" || name == "execute")
		{
			need("(");
			const std::string text = textArgument();
			NodePtr given;
			if (name == "execute")
			{
				need(",");
				given = expression();
			}
			need(")");
			const std::vector<Token> inner = tokenize(text);
			const size_t at = _at;
			std::vector<Token> outer = std::move(_tokens);
			_tokens = inner;
			_at = 0;
			NodePtr n = script("");
			if (_tokens[_at].kind != Token::End)
				fail();
			_tokens = std::move(outer);
			_at = at;
			if (!given)
				return n;
			NodePtr both = make(Op::Script); // execute("x ** 2", 3): X is 3 in it
			NodePtr set = make(Op::Assign, std::move(given));
			both->kids.push_back(std::move(set));
			both->kids.push_back(std::move(n));
			return both;
		}
		if (name.rfind("strto", 0) == 0)
		{
			need("(");
			const std::string text = textArgument();
			NodePtr n = make(Op::Number);
			const bool def = name == "strtointdef" || name == "strtofloatdef";
			NodePtr other;
			if (def)
			{
				need(",");
				other = expression();
			}
			need(")");
			if (name == "strtoint" || name == "strtofloat" || def)
			{
				if (!readNumber(text, name.rfind("strtoint", 0) == 0, n->value))
					return def ? std::move(other) : make(Op::Fail);
				return n;
			}
			if (name != "strtodatetime" && name != "strtodate" && name != "strtotime")
				throw SyntaxError("a name that is not known: " + name);
			try
			{
				n->value = readDate(text, name != "strtotime", name != "strtodate");
			}
			catch (const Refusal&)
			{
				n->op = Op::Fail;
			}
			return n;
		}
		return nullptr;
	}

	std::vector<Token> _tokens;
	size_t _at = 0;
	std::map<std::string, int> _slots;
	size_t _count = 1;
	int _depth;
};

}

Formula::Formula(const std::string& text)
{
	try
	{
		const std::vector<Token> tokens = tokenize(text);
		Parser parser(tokens.data(), tokens.data() + tokens.size() - 1);
		_root = parser.parse();
		_slots = parser.slots();
		_usesX = parser.usesX;
	}
	catch (const SyntaxError& e)
	{
		_root.reset();
		_error = e.what();
	}
}

Formula::~Formula() = default;
Formula::Formula(Formula&&) noexcept = default;
Formula& Formula::operator=(Formula&&) noexcept = default;

Real Formula::at(Real x, Context& c) const
{
	if (!_root)
		return kNaN;
	c.vars.assign(_slots, 0);
	c.known.assign(_slots, 0);
	c.vars[0] = x;
	c.known[0] = 1;
	c.loopsLeft = kLoopLimit;
	try
	{
		return run(*_root, c);
	}
	catch (const ExitWith& e)
	{
		return e.value;
	}
	catch (const Refusal&) {}
	catch (const Stop&) {}
	return kNaN;
}

std::string findFormula(const std::string& text)
{
	// the tokens of the part that can be read: a character that no formula has splits the text
	std::string work = text;
	for (char& ch : work)
		if (static_cast<unsigned char>(ch) >= 0x80 || std::strchr("'`$#@%\\?:.", ch))
		{
			const size_t i = static_cast<size_t>(&ch - work.data());
			const bool point = ch == '.' && i + 1 < work.size() && std::isdigit(static_cast<unsigned char>(work[i + 1]));
			const bool assign = ch == ':' && i + 1 < work.size() && work[i + 1] == '=';
			if (!point && !assign)
				ch = '\x01';
		}
	size_t from = 0;
	while (from < work.size())
	{
		const size_t to = std::min(work.find('\x01', from), work.size());
		std::vector<Token> tokens;
		try
		{
			tokens = tokenize(work.substr(from, to - from));
		}
		catch (const SyntaxError&) {}
		const size_t count = tokens.empty() ? 0 : tokens.size() - 1;
		const auto sign = [&](size_t k, const char* what) { return k < count && tokens[k].kind == Token::Sign && tokens[k].text == what; };
		size_t first = 0; // what is after y = and f(x) =
		if (count > 2 && tokens[0].kind == Token::Name)
			first = sign(1, "=") && tokens[0].text != "x" && tokens[0].text != "t" ? 2 : sign(1, "(") && sign(3, ")") && sign(4, "=") && !functions().count(tokens[0].text) ? 5 : 0;
		for (size_t i = first; i < count; ++i)
			for (size_t j = count; j > i; --j)
			{
				if (sign(j - 1, ";"))
					continue;
				bool x = false;
				for (size_t k = i; k < j && !x; ++k)
					x = tokens[k].kind == Token::Name && (tokens[k].text == "x" || tokens[k].text == "t");
				if (!x)
					break;
				try
				{
					Parser(tokens.data() + i, tokens.data() + j).parse();
					return work.substr(from + tokens[i].start, tokens[j - 1].end - tokens[i].start);
				}
				catch (const SyntaxError&) {}
			}
		from = to + 1;
	}
	return {};
}

}
