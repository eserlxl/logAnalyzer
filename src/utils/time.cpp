// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include "utils/string.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <sstream>
#include <iomanip>
#include <mutex>
#include <string_view>

namespace Utils {

std::mutex localtimeMutex;

bool detail::sameDate(const std::tm& original, const std::tm& normalized) {
    return normalized.tm_year == original.tm_year &&
           normalized.tm_mon == original.tm_mon &&
           normalized.tm_mday == original.tm_mday;
}

bool isTmValid(const std::tm& tm_orig, std::tm& tm_new) {
    tm_new.tm_isdst = tm_orig.tm_isdst;
    return detail::sameDate(tm_orig, tm_new) &&
           tm_new.tm_hour == tm_orig.tm_hour &&
           tm_new.tm_min == tm_orig.tm_min &&
           tm_new.tm_sec == tm_orig.tm_sec;
}

time_t portable_timegm(struct tm *tm) {
#if defined(_WIN32)
    return _mkgmtime(tm);
#else
    return timegm(tm);
#endif
}

namespace {

auto fractionalNanoseconds(std::chrono::system_clock::time_point tp) {
    using namespace std::chrono;
    // The start of the second containing time_point::min() is outside the clock's range.
    auto fraction = tp.time_since_epoch() % 1s;
    if (fraction < 0s) fraction += 1s;
    return duration_cast<nanoseconds>(fraction).count();
}

std::string formatCalendarTime(const std::tm& tm, std::chrono::system_clock::time_point tp, const std::string& format) {
    std::ostringstream ss;
    const char* pattern = format.c_str();
    if (!std::strchr(pattern, 'N')) {
        ss << std::put_time(&tm, pattern);
    } else {
        const auto digits = std::format("{:09}", fractionalNanoseconds(tp));
        std::string expanded;
        expanded.reserve(format.size());
        for (size_t i = 0; i < format.size(); ++i) {
            if (format[i] != '%' || i + 1 == format.size()) {
                expanded += format[i];
                continue;
            }
            const char spec = format[++i];
            if (spec == 'N') {
                expanded += digits;
            } else if ((spec == '3' || spec == '6') && i + 1 < format.size() && format[i + 1] == 'N') {
                expanded.append(digits, 0, spec - '0');
                ++i;
            } else {
                expanded += '%';
                expanded += spec;
            }
        }
        ss << std::put_time(&tm, expanded.c_str());
    }
    return ss.str();
}

} // namespace

std::string format_utc(const std::chrono::system_clock::time_point& tp, const std::string& format_str) {
    std::lock_guard<std::mutex> lock(localtimeMutex);
    const std::time_t time = std::chrono::floor<std::chrono::seconds>(tp.time_since_epoch()).count();
    std::tm tm_utc = *std::gmtime(&time);
    return formatCalendarTime(tm_utc, tp, format_str);
}

std::chrono::system_clock::time_point parse_utc(const std::string& time_str, const std::string& format_str) {
    std::tm tm_utc = {};
    // The format can leave fields out: they are those of 1970-01-01 00:00:00.
    tm_utc.tm_year = 70;
    tm_utc.tm_mday = 1;
    std::lock_guard<std::mutex> lock(localtimeMutex);
    if (!detail::readFormattedTime(time_str, format_str, tm_utc)) {
        throw std::runtime_error("Failed to parse UTC time string: " + time_str);
    }
    const std::tm tm_orig = tm_utc;
    tm_utc.tm_wday = -1;
    time_t time = portable_timegm(&tm_utc);
    if ((time == static_cast<time_t>(-1) && tm_utc.tm_wday == -1) || !isTmValid(tm_orig, tm_utc)) {
        throw std::runtime_error("Failed to convert parsed tm to time_t for UTC string: " + time_str);
    }
    const auto result = detail::checkedEpochTime(time, time_str);
    if (!result) throw std::runtime_error(result.error().message);
    return *result;
}

bool detail::endsWithLiteralZ(std::string_view format) {
    if (!format.ends_with('Z')) {
        return false;
    }
    format.remove_suffix(1);
    if (format.ends_with('E') || format.ends_with('O')) {
        format.remove_suffix(1);
    }
    const size_t lastLiteral = format.find_last_not_of('%');
    const size_t percentCount = lastLiteral == std::string_view::npos ? format.size() : format.size() - lastLiteral - 1;
    return percentCount % 2 == 0;
}

size_t detail::findTimeSpecifier(std::string_view fmt, std::string_view specifiers) {
    for (size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') continue;
        ++i;
        if (i < fmt.size() && (fmt[i] == 'E' || fmt[i] == 'O')) {
            ++i;
        }
        if (i < fmt.size() && specifiers.contains(fmt[i])) {
            return i;
        }
    }
    return std::string_view::npos;
}

std::string format_zone(const std::chrono::system_clock::time_point& tp, const tz::Zone* zone, const std::string& format_str) {
    if (!zone) return "Invalid time zone";
    // Truncate to whole seconds so %S matches strftime-style output without fractional digits.
    const auto zt = std::chrono::zoned_time(zone, std::chrono::floor<std::chrono::seconds>(tp));
    std::string result;
    for (size_t pos = 0; pos < format_str.size(); ++pos) {
        // std::format wants a conversion first and no brace, so other text is written separately.
        const size_t brace = std::min(format_str.find_first_of("{}", pos), format_str.size());
        const size_t conversion = std::min(format_str.find('%', pos), brace);
        result.append(format_str, pos, conversion - pos);
        if (conversion < brace) {
            result += std::vformat("{:" + format_str.substr(conversion, brace - conversion) + "}", std::make_format_args(zt));
        }
        if (brace < format_str.size()) result += format_str[brace];
        pos = brace;
    }
    return result;
}

std::chrono::system_clock::time_point parse_zone(const std::string& time_str, const tz::Zone* zone, const std::string& format_str) {
    if (!zone) throw std::runtime_error("Invalid time zone provided for parsing.");
    using Clock = std::chrono::system_clock;
    const bool usesOffset = detail::findTimeSpecifier(format_str, "z") != std::string_view::npos;
    std::chrono::minutes offset{0};
    std::string abbreviation;
    const auto read = [&](auto& local) {
        std::istringstream ss(time_str);
        ss >> std::chrono::parse(format_str, local, abbreviation, offset);
        if (ss.fail()) throw std::runtime_error("Failed to parse time string with format.");
        ss >> std::ws;
        if (!ss.eof()) throw std::runtime_error("Trailing characters in time string: " + time_str);
    };
    // The integers of the clock overflow on a date outside its range, floating-point numbers do not.
    // One day at each end is left for the rounding and for the zone.
    std::chrono::local_time<std::chrono::duration<double, std::nano>> approximate;
    read(approximate);
    const auto local = approximate.time_since_epoch();
    if (std::max(std::chrono::abs(local), std::chrono::abs(local - offset)) > Clock::duration::max() - std::chrono::days{1}) {
        throw std::runtime_error("Timestamp out of range: " + time_str);
    }
    std::chrono::local_time<Clock::duration> local_tp;
    read(local_tp);
    if (usesOffset) {
        return Clock::time_point(local_tp.time_since_epoch()) - offset;
    }
    const auto info = zone->get_info(local_tp);
    if (info.result == std::chrono::local_info::ambiguous) {
        const bool later = abbreviation == info.second.abbrev && abbreviation != info.first.abbrev;
        return zone->to_sys(local_tp, later ? std::chrono::choose::latest : std::chrono::choose::earliest);
    }
    return zone->to_sys(local_tp);
}

std::chrono::system_clock::time_point convert_zone(const std::chrono::system_clock::time_point& tp, const tz::Zone* from_zone, const tz::Zone* to_zone) {
    if (!from_zone || !to_zone) throw std::runtime_error("Invalid time zone provided for conversion.");
    return tp;
}

std::chrono::system_clock::time_point add_duration(const std::chrono::system_clock::time_point& tp, std::chrono::seconds duration) { return tp + duration; }
std::chrono::system_clock::time_point add_duration(const std::chrono::system_clock::time_point& tp, std::chrono::minutes duration) { return tp + duration; }
std::chrono::system_clock::time_point add_duration(const std::chrono::system_clock::time_point& tp, std::chrono::hours duration) { return tp + duration; }
std::chrono::system_clock::time_point add_duration(const std::chrono::system_clock::time_point& tp, std::chrono::days duration) { return tp + duration; }

std::chrono::system_clock::time_point subtract_duration(const std::chrono::system_clock::time_point& tp, std::chrono::seconds duration) { return tp - duration; }
std::chrono::system_clock::time_point subtract_duration(const std::chrono::system_clock::time_point& tp, std::chrono::minutes duration) { return tp - duration; }
std::chrono::system_clock::time_point subtract_duration(const std::chrono::system_clock::time_point& tp, std::chrono::hours duration) { return tp - duration; }
std::chrono::system_clock::time_point subtract_duration(const std::chrono::system_clock::time_point& tp, std::chrono::days duration) { return tp - duration; }

std::string format_iso8601(const std::chrono::system_clock::time_point& tp) {
    auto text = format_utc(tp, "%Y-%m-%dT%H:%M:%S");
    if (const auto fraction = fractionalNanoseconds(tp); fraction != 0) {
        text += '.' + std::to_string(1'000'000'000 + fraction).substr(1);
        text.erase(text.find_last_not_of('0') + 1);
    }
    return text + 'Z';
}

std::chrono::system_clock::time_point parse_iso8601(const std::string& time_str) {
    auto res = parseISO8601(time_str);
    if (!res) throw std::runtime_error("Failed to parse ISO 8601 time string: " + time_str + ". Error: " + res.error().message);
    return *res;
}

std::string formatTimestamp(std::chrono::system_clock::time_point tp, std::string_view format) {
    if (detail::endsWithLiteralZ(format)) {
        return format_utc(tp, std::string(format));
    }
    const std::time_t t = std::chrono::floor<std::chrono::seconds>(tp.time_since_epoch()).count();
    std::tm tm{};
    {
        std::lock_guard<std::mutex> lock(localtimeMutex);
        const std::tm* localPtr = std::localtime(&t);
        if (!localPtr) {
            return {};
        }
        tm = *localPtr;
    }
    // Avoid stringstream and locale overhead for the default format.
    constexpr std::string_view defaultFormat = "%Y-%m-%d %H:%M:%S";
    if (format == defaultFormat) {
        const int year = tm.tm_year + 1900;
        if (year >= 0 && year <= 9999) {
            char buf[19];
            const auto write2 = [](char* dst, int v) {
                dst[0] = static_cast<char>('0' + (v / 10));
                dst[1] = static_cast<char>('0' + (v % 10));
            };
            write2(buf + 0, year / 100);
            write2(buf + 2, year % 100);
            buf[4] = '-';
            write2(buf + 5, tm.tm_mon + 1);
            buf[7] = '-';
            write2(buf + 8, tm.tm_mday);
            buf[10] = ' ';
            write2(buf + 11, tm.tm_hour);
            buf[13] = ':';
            write2(buf + 14, tm.tm_min);
            buf[16] = ':';
            write2(buf + 17, tm.tm_sec);
            return std::string(buf, sizeof(buf));
        }
    }
    return formatCalendarTime(tm, tp, std::string(format.data(), format.size()));
}

} // namespace Utils
