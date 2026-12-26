// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include "utils/string.h"
#include <algorithm>
#include <charconv>
#include <iomanip>
#include <limits>
#include <mutex>
#include <regex>
#include <sstream>
#include <string_view>

namespace Utils {

extern std::mutex localtimeMutex;

namespace {

bool isAsciiDigit(char c) {
    return c >= '0' && c <= '9';
}

bool parseFixedUnsignedDigits(std::string_view sv, int& out) {
    if (sv.empty()) {
        return false;
    }
    for (char c : sv) {
        if (!isAsciiDigit(c)) {
            return false;
        }
    }
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return ec == std::errc{} && ptr == sv.data() + sv.size();
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseUnixTimestampStrict(std::string_view input) {
    if (input.empty()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Empty Unix timestamp."));
    }

    long long value = 0;
    const auto [ptr, ec] = std::from_chars(input.data(), input.data() + input.size(), value);
    if (ec != std::errc{} || ptr != input.data() + input.size()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid Unix timestamp: " + std::string(input)));
    }

    // Exactly 13 unsigned digits represent an epoch timestamp in milliseconds.
    const bool isMillisEpoch = (input.size() == 13) &&
        std::all_of(input.begin(), input.end(), isAsciiDigit);

    if (isMillisEpoch) {
        const auto minMillis = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::time_point::min().time_since_epoch()).count();
        const auto maxMillis = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::time_point::max().time_since_epoch()).count();
        if (value < minMillis || value > maxMillis) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Unix timestamp out of range: " + std::string(input)));
        }
        return std::chrono::system_clock::time_point(std::chrono::milliseconds(value));
    }

    const auto minSecs = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::time_point::min().time_since_epoch()).count();
    const auto maxSecs = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::time_point::max().time_since_epoch()).count();
    if (value < minSecs || value > maxSecs) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Unix timestamp out of range: " + std::string(input)));
    }

    return std::chrono::system_clock::time_point(std::chrono::seconds(value));
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
localMidnightOffsetDays(std::chrono::system_clock::time_point now, int dayOffset) {
    std::time_t nowT = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    std::time_t midnightT = -1;
    {
        std::lock_guard<std::mutex> lock(localtimeMutex);
        const std::tm* localPtr = std::localtime(&nowT);
        if (!localPtr) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Failed to determine local time."));
        }
        tm = *localPtr;
        tm.tm_hour = 0;
        tm.tm_min = 0;
        tm.tm_sec = 0;
        tm.tm_mday += dayOffset;
        tm.tm_isdst = -1;
        tm.tm_wday = -1;
        midnightT = std::mktime(&tm);
    }
    if (midnightT == static_cast<std::time_t>(-1) && tm.tm_wday == -1) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Failed to compute local midnight."));
    }
    return std::chrono::system_clock::from_time_t(midnightT);
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
parseFixedDateTime(std::string_view input, bool allowT, bool allowSpace) {
    // Fixed prefix: YYYY-MM-DD[T|t| ]HH:MM:SS (19 characters)
    if (input.size() < 19 || input[4] != '-' || input[7] != '-' || input[13] != ':' || input[16] != ':') {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid date/time format: " + std::string(input)));
    }

    const char sep = input[10];
    if (sep == 'T' || sep == 't') {
        if (!allowT) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid date/time separator: " + std::string(input)));
        }
    } else if (sep == ' ') {
        if (!allowSpace) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid date/time separator: " + std::string(input)));
        }
    } else {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid date/time separator: " + std::string(input)));
    }

    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!parseFixedUnsignedDigits(input.substr(0, 4), year) ||
        !parseFixedUnsignedDigits(input.substr(5, 2), month) ||
        !parseFixedUnsignedDigits(input.substr(8, 2), day) ||
        !parseFixedUnsignedDigits(input.substr(11, 2), hour) ||
        !parseFixedUnsignedDigits(input.substr(14, 2), minute) ||
        !parseFixedUnsignedDigits(input.substr(17, 2), second)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid numeric fields in timestamp: " + std::string(input)));
    }

    if (month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Date/time component out of range: " + std::string(input)));
    }

    size_t pos = 19;
    std::chrono::nanoseconds frac{0};
    if (pos < input.size() && (input[pos] == '.' || input[pos] == ',')) {
        ++pos;
        const size_t fracStart = pos;
        while (pos < input.size() && isAsciiDigit(input[pos])) {
            ++pos;
        }
        const size_t fracLen = pos - fracStart;
        if (fracLen == 0 || fracLen > 9) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid fractional seconds in timestamp: " + std::string(input)));
        }
        long long fracVal = 0;
        const auto [fptr, fec] = std::from_chars(input.data() + fracStart, input.data() + pos, fracVal);
        if (fec != std::errc{} || fptr != input.data() + pos) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid fractional seconds in timestamp: " + std::string(input)));
        }
        for (size_t i = fracLen; i < 9; ++i) {
            fracVal *= 10;
        }
        frac = std::chrono::nanoseconds(fracVal);
    }

    enum class TzMode { Local, Utc, Offset };
    TzMode tzMode = TzMode::Local;
    int offsetSeconds = 0;

    if (pos < input.size()) {
        const std::string_view tz = input.substr(pos);
        if (tz == "Z" || tz == "z") {
            tzMode = TzMode::Utc;
        } else if (tz[0] == '+' || tz[0] == '-') {
            const int sign = (tz[0] == '-') ? -1 : 1;
            int offsetHours = 0;
            int offsetMinutes = 0;
            if (tz.size() == 6 && tz[3] == ':') {
                if (!parseFixedUnsignedDigits(tz.substr(1, 2), offsetHours) ||
                    !parseFixedUnsignedDigits(tz.substr(4, 2), offsetMinutes)) {
                    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid offset value: " + std::string(input)));
                }
            } else if (tz.size() == 5) {
                if (!parseFixedUnsignedDigits(tz.substr(1, 2), offsetHours) ||
                    !parseFixedUnsignedDigits(tz.substr(3, 2), offsetMinutes)) {
                    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid offset value: " + std::string(input)));
                }
            } else if (tz.size() == 3) {
                if (!parseFixedUnsignedDigits(tz.substr(1, 2), offsetHours)) {
                    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid offset value: " + std::string(input)));
                }
            } else {
                return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid timezone offset format: " + std::string(input)));
            }

            if (offsetHours > 23 || offsetMinutes > 59) {
                return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Offset hours must be < 24 and minutes < 60: " + std::string(input)));
            }
            offsetSeconds = sign * ((offsetHours * 3600) + (offsetMinutes * 60));
            tzMode = TzMode::Offset;
        } else {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Trailing characters in timestamp: " + std::string(input)));
        }
    }

    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    const std::tm tm_orig = tm;
    tm.tm_wday = -1;

    std::time_t time = -1;
    if (tzMode == TzMode::Local) {
        tm.tm_isdst = -1;
        {
            std::lock_guard<std::mutex> lock(localtimeMutex);
            time = std::mktime(&tm);
        }
    } else {
        time = portable_timegm(&tm);
    }

    if ((time == static_cast<std::time_t>(-1) && tm.tm_wday == -1) || !isTmValid(tm_orig, tm)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Failed to convert to time_t or invalid date: " + std::string(input)));
    }

    using SysDur = std::chrono::system_clock::duration;
    constexpr long long minSecs = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::time_point::min().time_since_epoch()).count();
    constexpr long long maxSecs = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::time_point::max().time_since_epoch()).count();

    long long totalSecs = static_cast<long long>(time);
    if (tzMode == TzMode::Offset) {
        if ((offsetSeconds > 0 && totalSecs < minSecs + offsetSeconds) ||
            (offsetSeconds < 0 && totalSecs > maxSecs + offsetSeconds)) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Timestamp out of range: " + std::string(input)));
        }
        totalSecs -= offsetSeconds;
    }
    if (totalSecs < minSecs || totalSecs > maxSecs) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Timestamp out of range: " + std::string(input)));
    }

    const auto baseTp = std::chrono::system_clock::time_point(std::chrono::seconds(totalSecs));
    if (frac.count() != 0) {
        const auto fracSys = std::chrono::duration_cast<SysDur>(frac);
        if (baseTp.time_since_epoch().count() > SysDur::max().count() - fracSys.count()) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Timestamp out of range: " + std::string(input)));
        }
        return baseTp + fracSys;
    }
    return baseTp;
}

} // namespace

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
checkedShiftTime(std::chrono::system_clock::time_point base,
                 std::chrono::microseconds delta,
                 bool subtract) {
    using SysDur = std::chrono::system_clock::duration;
    using Rep = SysDur::rep;

    constexpr auto minUs = std::chrono::duration_cast<std::chrono::microseconds>(SysDur::min());
    constexpr auto maxUs = std::chrono::duration_cast<std::chrono::microseconds>(SysDur::max());
    if (delta < minUs || delta > maxUs) {
        return std::unexpected(ErrorCode::Error(
            Code::TimestampParsingFailed,
            "Duration out of representable system_clock range."));
    }

    const SysDur shift = std::chrono::duration_cast<SysDur>(delta);
    const Rep baseCount = base.time_since_epoch().count();
    const Rep shiftCount = shift.count();
    constexpr Rep minCount = SysDur::min().count();
    constexpr Rep maxCount = SysDur::max().count();

    if (!subtract) {
        if ((shiftCount > 0 && baseCount > maxCount - shiftCount) ||
            (shiftCount < 0 && baseCount < minCount - shiftCount)) {
            return std::unexpected(ErrorCode::Error(
                Code::TimestampParsingFailed,
                "Timestamp calculation overflows system_clock range."));
        }
        return std::chrono::system_clock::time_point(SysDur(baseCount + shiftCount));
    }

    if ((shiftCount > 0 && baseCount < minCount + shiftCount) ||
        (shiftCount < 0 && baseCount > maxCount + shiftCount)) {
        return std::unexpected(ErrorCode::Error(
            Code::TimestampParsingFailed,
            "Timestamp calculation underflows system_clock range."));
    }
    return std::chrono::system_clock::time_point(SysDur(baseCount - shiftCount));
}

std::expected<std::chrono::microseconds, ErrorCode::Error> parseDuration(const std::string& durationStr, bool allowExtendedUnits) {
    if (durationStr.empty()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Empty duration string."));
    }

    static const std::regex duration_regex(R"(^(\d+)\s*(ms|us|s|second|seconds|m|minute|minutes|h|hour|hours|d|day|days|w|week|weeks|M|month|months|y|year|years)$)");
    std::smatch matches;

    if (!std::regex_match(durationStr, matches, duration_regex)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid duration format: " + durationStr));
    }

    long long value = 0;
    const auto& numberStr = matches[1].str();
    const auto [ptr, ec] =
        std::from_chars(numberStr.data(), numberStr.data() + numberStr.size(), value);
    if (ec != std::errc{} || ptr != numberStr.data() + numberStr.size()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Duration value out of range: " + durationStr));
    }

    const auto toMicroseconds = [&](long long multiplier) -> std::expected<std::chrono::microseconds, ErrorCode::Error> {
        const auto maxMicros = std::chrono::microseconds::max().count();
        if (value < 0 || multiplier <= 0 || value > maxMicros / multiplier) {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Duration value out of range: " + durationStr));
        }
        return std::chrono::microseconds(value * multiplier);
    };

    constexpr long long microsPerMicrosecond = 1LL;
    constexpr long long microsPerMillisecond = 1000LL;
    constexpr long long microsPerSecond = 1000LL * 1000LL;
    constexpr long long microsPerMinute = 60LL * microsPerSecond;
    constexpr long long microsPerHour = 60LL * microsPerMinute;
    constexpr long long microsPerDay = 24LL * microsPerHour;
    constexpr long long microsPerWeek = 7LL * microsPerDay;
    constexpr long long microsPerMonthApprox = 30LL * microsPerDay;
    constexpr long long microsPerYearApprox = 365LL * microsPerDay;

    std::string unit = matches[2].str();

    // Basic units: always accepted
    if (unit == "s" || unit == "second" || unit == "seconds") return toMicroseconds(microsPerSecond);
    if (unit == "m" || unit == "minute" || unit == "minutes") return toMicroseconds(microsPerMinute);
    if (unit == "h" || unit == "hour" || unit == "hours") return toMicroseconds(microsPerHour);
    if (unit == "d" || unit == "day" || unit == "days") return toMicroseconds(microsPerDay);

    // Extended units: gated behind allowExtendedUnits
    if (allowExtendedUnits) {
        if (unit == "ms") return toMicroseconds(microsPerMillisecond);
        if (unit == "us") return toMicroseconds(microsPerMicrosecond);
        if (unit == "w" || unit == "week" || unit == "weeks") return toMicroseconds(microsPerWeek);
        if (unit == "M" || unit == "month" || unit == "months") return toMicroseconds(microsPerMonthApprox);
        if (unit == "y" || unit == "year" || unit == "years") return toMicroseconds(microsPerYearApprox);
    }

    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Unsupported duration unit: " + unit));
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseRelativeTime(const std::string& timeStr) {
    auto now = std::chrono::system_clock::now();
    const std::string lowered = Utils::toLower(timeStr);

    if (lowered == "today") {
        return localMidnightOffsetDays(now, 0);
    }
    if (lowered == "yesterday") {
        return localMidnightOffsetDays(now, -1);
    }
    if (lowered == "tomorrow") {
        return localMidnightOffsetDays(now, 1);
    }

    static const std::regex ago_regex(R"(^(\d+\s*[a-zA-Z]+)\s+ago$)", std::regex::icase);
    static const std::regex in_regex(R"(^in\s+(\d+\s*[a-zA-Z]+)$)", std::regex::icase);
    std::smatch matches;

    if (std::regex_match(timeStr, matches, ago_regex)) {
        auto duration_str = matches[1].str();
        auto duration = parseDuration(duration_str, true);
        if (!duration) {
            return std::unexpected(duration.error());
        }
        return checkedShiftTime(now, *duration, true);
    }

    if (std::regex_match(timeStr, matches, in_regex)) {
        auto duration_str = matches[1].str();
        auto duration = parseDuration(duration_str, true);
        if (!duration) {
            return std::unexpected(duration.error());
        }
        return checkedShiftTime(now, *duration, false);
    }

    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid relative time format: " + timeStr));
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseAbsoluteTime(const std::string& timeStr) {
    return parseFixedDateTime(timeStr, /*allowT=*/false, /*allowSpace=*/true);
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseISO8601(const std::string& timeStr) {
    return parseFixedDateTime(timeStr, /*allowT=*/true, /*allowSpace=*/false);
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseTime(const std::string& timeStr) {
    const std::string trimmed = Utils::trim(timeStr);
    if (trimmed.empty()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Empty time value."));
    }

    if (auto unixTs = parseUnixTimestampStrict(trimmed); unixTs) {
        return *unixTs;
    }

    if (auto fixed = parseFixedDateTime(trimmed, /*allowT=*/true, /*allowSpace=*/true); fixed) {
        return fixed;
    }

    if (auto res_rel = parseRelativeTime(trimmed); res_rel) {
        return res_rel;
    }

    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Unsupported time format: " + trimmed));
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
parseTimeWithFormats(const std::string& timeStr, const std::vector<std::string>& formats) {
    if (formats.empty()) return parseTime(timeStr);

    for (const auto& fmt : formats) {
        // Initialize from 1970-01-01 so formats omitting date fields still yield a valid date.
        std::tm tm = {};
        tm.tm_year = 70;
        tm.tm_mon = 0;
        tm.tm_mday = 1;
        std::stringstream ss(timeStr);
        ss.clear();
        ss >> std::get_time(&tm, fmt.c_str());

        if (!ss.fail()) {
            ss >> std::ws;
            if (ss.eof()) {
                std::tm tm_orig = tm;
                tm.tm_isdst = -1;
                tm.tm_wday = -1;
                std::time_t t;
                {
                    std::lock_guard<std::mutex> lock(localtimeMutex);
                    t = std::mktime(&tm);
                }
                if (!(t == static_cast<std::time_t>(-1) && tm.tm_wday == -1) && isTmValid(tm_orig, tm)) {
                    return std::chrono::system_clock::from_time_t(t);
                }
            }
        }
    }
    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Failed to parse time with provided formats: " + timeStr));
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> validateTimestampCliOption(const std::string &tsStr) {
    return parseTime(tsStr);
}

std::expected<std::pair<std::chrono::system_clock::time_point, std::chrono::system_clock::time_point>, ErrorCode::Error>
parseDayRange(const std::string& dateString) {
    const std::vector<std::string> formats = {"%Y-%m-%d", "%Y/%m/%d", "%m-%d-%Y", "%m/%d/%Y"};

    for (const auto& format : formats) {
        std::tm tm = {};
        std::stringstream ss(dateString);
        ss >> std::get_time(&tm, format.c_str());
        if (!ss.fail() && ss.eof()) {
            tm.tm_hour = 0;
            tm.tm_min = 0;
            tm.tm_sec = 0;
            std::tm tm_orig = tm;
            tm.tm_isdst = -1;
            tm.tm_wday = -1;

            std::tm end_tm = tm_orig;
            end_tm.tm_mday += 1;
            end_tm.tm_isdst = -1;
            end_tm.tm_wday = -1;

            std::time_t start_time;
            std::time_t end_time;
            {
                std::lock_guard<std::mutex> lock(localtimeMutex);
                start_time = std::mktime(&tm);
                end_time = std::mktime(&end_tm);
            }
            if (!(start_time == static_cast<std::time_t>(-1) && tm.tm_wday == -1) &&
                !(end_time == static_cast<std::time_t>(-1) && end_tm.tm_wday == -1) &&
                isTmValid(tm_orig, tm)) {
                auto start_tp = std::chrono::system_clock::from_time_t(start_time);
                auto end_tp = std::chrono::system_clock::from_time_t(end_time);
                return std::make_pair(start_tp, end_tp);
            }
        }
    }

    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid date format: " + dateString));
}

} // namespace Utils
