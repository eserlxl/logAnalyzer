// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include "utils/string.h"
#include <chrono>
#include <format>
#include <sstream>
#include <iomanip>
#include <mutex>
#include <string_view>

namespace Utils {

std::mutex localtimeMutex;

bool isTmValid(const std::tm& tm_orig, std::tm& tm_new) {
    tm_new.tm_isdst = tm_orig.tm_isdst;
    return tm_new.tm_year == tm_orig.tm_year &&
           tm_new.tm_mon == tm_orig.tm_mon &&
           tm_new.tm_mday == tm_orig.tm_mday &&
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

std::string format_utc(const std::chrono::system_clock::time_point& tp, const std::string& format_str) {
    std::lock_guard<std::mutex> lock(localtimeMutex);
    std::time_t time = std::chrono::system_clock::to_time_t(tp);
    std::tm tm_utc = *std::gmtime(&time);
    std::stringstream ss;
    ss << std::put_time(&tm_utc, format_str.c_str());
    return ss.str();
}

std::chrono::system_clock::time_point parse_utc(const std::string& time_str, const std::string& format_str) {
    std::tm tm_utc = {};
    std::stringstream ss(time_str);
    std::tm tm_orig = {};
    std::lock_guard<std::mutex> lock(localtimeMutex);
    ss >> std::get_time(&tm_utc, format_str.c_str());
    tm_orig = tm_utc;
    if (ss.fail()) throw std::runtime_error("Failed to parse UTC time string: " + time_str);
    ss >> std::ws;
    if (!ss.eof()) throw std::runtime_error("Trailing characters in UTC time string: " + time_str);
    tm_utc.tm_wday = -1;
    time_t time = portable_timegm(&tm_utc);
    if ((time == static_cast<time_t>(-1) && tm_utc.tm_wday == -1) || !isTmValid(tm_orig, tm_utc)) {
        throw std::runtime_error("Failed to convert parsed tm to time_t for UTC string: " + time_str);
    }
    return std::chrono::system_clock::from_time_t(time);
}

namespace {

bool hasOffsetSpecifier(std::string_view fmt) {
    for (size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') continue;
        ++i;
        if (i < fmt.size() && (fmt[i] == 'E' || fmt[i] == 'O')) {
            ++i;
        }
        if (i < fmt.size() && fmt[i] == 'z') {
            return true;
        }
    }
    return false;
}

} // namespace

std::string format_zone(const std::chrono::system_clock::time_point& tp, const tz::Zone* zone, const std::string& format_str) {
    if (!zone) return "Invalid time zone";
    // std::format wants a conversion first, so text in front of it is written separately.
    const size_t firstConversion = format_str.find('%');
    if (firstConversion == std::string::npos) return format_str;
    // Truncate to whole seconds so %S matches strftime-style output without fractional digits.
    const auto zt = std::chrono::zoned_time(zone, std::chrono::floor<std::chrono::seconds>(tp));
    return format_str.substr(0, firstConversion) +
           std::vformat("{:" + format_str.substr(firstConversion) + "}", std::make_format_args(zt));
}

std::chrono::system_clock::time_point parse_zone(const std::string& time_str, const tz::Zone* zone, const std::string& format_str) {
    if (!zone) throw std::runtime_error("Invalid time zone provided for parsing.");
    std::chrono::local_time<std::chrono::system_clock::duration> local_tp;
    std::stringstream ss(time_str);
    const bool usesOffset = hasOffsetSpecifier(format_str);
    std::chrono::minutes offset{0};
    if (usesOffset) {
        ss >> std::chrono::parse(format_str, local_tp, offset);
    } else {
        ss >> std::chrono::parse(format_str, local_tp);
    }
    if (ss.fail()) throw std::runtime_error("Failed to parse time string with format.");
    ss >> std::ws;
    if (!ss.eof()) throw std::runtime_error("Trailing characters in time string: " + time_str);
    if (usesOffset) {
        return std::chrono::sys_time<std::chrono::system_clock::duration>(local_tp.time_since_epoch()) - offset;
    }
    return std::chrono::zoned_time(zone, local_tp).get_sys_time();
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

std::string format_iso8601(const std::chrono::system_clock::time_point& tp) { return format_utc(tp, "%Y-%m-%dT%H:%M:%SZ"); }

std::chrono::system_clock::time_point parse_iso8601(const std::string& time_str) {
    auto res = parseISO8601(time_str);
    if (!res) throw std::runtime_error("Failed to parse ISO 8601 time string: " + time_str + ". Error: " + res.error().message);
    return *res;
}

std::string formatTimestamp(std::chrono::system_clock::time_point tp, std::string_view format) {
    std::time_t t = std::chrono::system_clock::to_time_t(tp);
    std::tm tm;
    std::stringstream ss;
    std::lock_guard<std::mutex> lock(localtimeMutex);
    tm = *localtime(&t);
    ss << std::put_time(&tm, std::string(format).c_str());
    return ss.str();
}

} // namespace Utils
