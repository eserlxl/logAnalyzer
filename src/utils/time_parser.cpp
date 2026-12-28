// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include "core/log/parser_utils.h"
#include "utils/string.h"
#include <algorithm>
#include <charconv>
#include <format>
#include <iomanip>
#include <locale>
#include <regex>
#include <sstream>
#include <string_view>

namespace Utils {

using detail::checkedEpochTime;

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

bool readFraction(std::string_view input, size_t& pos, std::chrono::nanoseconds& fraction) {
    if (pos >= input.size() || (input[pos] != '.' && input[pos] != ',')) return true;
    const size_t start = ++pos;
    while (pos < input.size() && isAsciiDigit(input[pos])) ++pos;
    const auto digits = input.substr(start, pos - start);
    int value = 0;
    if (digits.size() > 9 || !parseFixedUnsignedDigits(digits, value)) return false;
    for (size_t i = digits.size(); i < 9; ++i) value *= 10;
    fraction = std::chrono::nanoseconds(value);
    return true;
}

} // namespace

ErrorCode::Result<std::chrono::system_clock::time_point>
detail::checkedEpochTime(long long wholeSeconds, std::string_view input, std::chrono::nanoseconds fraction) {
    using namespace std::chrono;
    using ClockDuration = system_clock::duration;
    constexpr auto minSeconds = duration_cast<seconds>(ClockDuration::min()).count();
    constexpr auto maxSeconds = duration_cast<seconds>(ClockDuration::max()).count();

    // Round negative times toward zero so the whole seconds fit at the lower bound.
    if (wholeSeconds < 0 && fraction > nanoseconds::zero()) {
        ++wholeSeconds;
        fraction -= seconds(1);
    }
    if (wholeSeconds < minSeconds || wholeSeconds > maxSeconds ||
        (wholeSeconds == minSeconds && fraction < ClockDuration::min() % seconds(1)) ||
        (wholeSeconds == maxSeconds && fraction > ClockDuration::max() % seconds(1))) {
        return std::unexpected(ErrorCode::Error(Code::ConversionError, "Timestamp out of range: " + formatErrorPreview(input)));
    }
    return system_clock::time_point(seconds(wholeSeconds) + duration_cast<ClockDuration>(fraction));
}

namespace {

// std::get_time does not know %F, and it takes up to four digits for %y, so 081109 would begin with the year 811.
void readTimeFields(std::istream& stream, std::string format, std::tm& tm) {
    for (size_t i = 0; (i = format.find('%', i)) != std::string::npos; i += 2) {
        if (format[i + 1] == 'F') format.replace(i, 2, "%Y-%m-%d");
    }
    const auto year = detail::findTimeSpecifier(format, "y");
    if (year == std::string::npos || format[year - 1] != '%' || !format.substr(year + 1).starts_with('%')) {
        stream >> std::get_time(&tm, format.c_str());
    } else {
        stream >> std::get_time(&tm, format.substr(0, year - 1).c_str());
        char digits[2];
        if (stream.read(digits, 2) && isAsciiDigit(digits[0]) && isAsciiDigit(digits[1])) {
            const int value = (digits[0] - '0') * 10 + digits[1] - '0';
            tm.tm_year = value < 69 ? value + 100 : value;
            stream >> std::noskipws >> std::get_time(&tm, format.substr(year + 1).c_str());
        } else {
            stream.setstate(std::ios::failbit);
        }
    }
    if (detail::findTimeSpecifier(format, "j") != std::string::npos) {
        // get_time derives the date from %j only when it reads the year in the same call.
        const std::chrono::year fullYear(tm.tm_year + 1900);
        const std::chrono::year_month_day date(std::chrono::sys_days(fullYear / 1 / 1) + std::chrono::days(tm.tm_yday));
        if (date.year() != fullYear) stream.setstate(std::ios::failbit);
        tm.tm_mon = static_cast<int>(static_cast<unsigned>(date.month())) - 1;
        tm.tm_mday = static_cast<int>(static_cast<unsigned>(date.day()));
    }
}

} // namespace

bool detail::readFormattedTime(const std::string& text, const std::string& format, std::tm& tm) {
    // A trailing literal forces get_time to finish matching before it reaches EOF.
    constexpr char sentinel = '\x01';
    std::istringstream stream(text + sentinel);
    stream.imbue(std::locale::classic());
    readTimeFields(stream, format + " " + sentinel, tm);
    return !stream.fail() && stream.peek() == std::char_traits<char>::eof();
}

namespace {

ErrorCode::Result<std::chrono::system_clock::time_point> parseUnixTimestampStrict(std::string_view input) {
    using namespace std::chrono;

    auto digits = input;
    if (digits.starts_with('+') || digits.starts_with('-')) {
        digits.remove_prefix(1);
    }

    long long value = 0;
    const char* begin = input.starts_with('+') ? digits.data() : input.data();
    const char* end = input.data() + input.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value);
    if (ec == std::errc::result_out_of_range) {
        return std::unexpected(ErrorCode::Error(Code::ConversionError, "Unix timestamp out of range: " + formatErrorPreview(input)));
    }
    size_t pos = ptr - input.data();
    nanoseconds fraction{};
    if (ec != std::errc{} || !readFraction(input, pos, fraction) || pos != input.size()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid Unix timestamp: " + formatErrorPreview(input)));
    }

    if (ptr == end && digits.size() == 13) {
        const auto millis = milliseconds(value);
        const auto whole = floor<seconds>(millis);
        return checkedEpochTime(whole.count(), input, millis - whole);
    }
    return checkedEpochTime(value, input, input.starts_with('-') ? -fraction : fraction);
}

std::optional<std::string> withoutFraction(const std::string& text, const std::string& format,
                                           size_t zone, std::chrono::nanoseconds& fraction) {
    const auto seconds = detail::findTimeSpecifier(format, "ST");
    if (seconds == std::string::npos || text.find_first_of(".,") == std::string::npos) return std::nullopt;

    // The prefix can contain variable-width fields and decimal separators of its own.
    std::istringstream stream(text);
    stream.imbue(std::locale::classic());
    auto prefix = format.substr(0, seconds + 1);
    if (zone == std::string::npos) {
        std::tm tm{};
        readTimeFields(stream, prefix, tm);
    } else {
        // from_stream refuses %I without %p, which can stand behind the seconds.
        if (const auto hour = detail::findTimeSpecifier(prefix, "I"); hour != std::string::npos) prefix[hour] = 'H';
        std::chrono::seconds elapsed{};
        std::chrono::from_stream(stream, prefix.c_str(), elapsed);
        if (stream.fail() && zone < seconds && prefix[zone - 1] == '%') {
            stream.clear();
            stream.seekg(0);
            std::chrono::from_stream(stream, prefix.insert(zone, "E").c_str(), elapsed);
        }
    }
    if (stream.fail() || stream.eof()) return std::nullopt;
    const auto start = static_cast<size_t>(stream.tellg());
    size_t end = start;
    if (!readFraction(text, end, fraction) || end == start) return std::nullopt;
    auto whole = std::move(stream).str();
    whole.erase(start, end - start);
    return whole;
}

std::optional<std::chrono::sys_seconds>
readOffsetTime(const std::string& text, const std::string& format, size_t zone, bool inferYear) {
    using namespace std::chrono;
    local_seconds local;
    minutes offset{};
    const auto read = [&](const std::string& fmt) {
        std::istringstream stream(text);
        stream.imbue(std::locale::classic());
        std::chrono::from_stream(stream, fmt.c_str(), local, static_cast<std::string*>(nullptr), &offset);
        if (stream.fail() || abs(offset) >= hours(24)) return false;
        stream >> std::ws;
        return stream.eof();
    };
    if (!read(format) && (format[zone - 1] != '%' || !read(std::string(format).insert(zone, "E")))) {
        return std::nullopt;
    }
    // from_stream also reads an offset without a sign and one with more than 59 minutes.
    const auto total = abs(offset).count();
    const auto spelled = [&](char sign) {
        const auto hh = std::format("{}{:02}", sign, total / 60);
        const auto mm = std::format("{:02}", total % 60);
        return text.contains(hh + mm) || text.contains(hh + ':' + mm) || (total % 60 == 0 && text.contains(hh));
    };
    if (!(offset >= minutes::zero() && spelled('+')) && !(offset <= minutes::zero() && spelled('-'))) {
        return std::nullopt;
    }
    if (!inferYear) return sys_seconds{local.time_since_epoch()} - offset;

    const auto date = floor<days>(local);
    const year_month_day ymd{date};
    const hh_mm_ss tod{local - date};
    std::tm tm{};
    tm.tm_mon = static_cast<unsigned>(ymd.month()) - 1;
    tm.tm_mday = static_cast<unsigned>(ymd.day());
    tm.tm_hour = tod.hours().count();
    tm.tm_min = tod.minutes().count();
    tm.tm_sec = tod.seconds().count();
    return detail::resolveYearlessTime(tm, system_clock::now(), offset);
}

bool convertFormattedTime(const std::tm& original, bool utc, std::time_t& time, bool dateOnly = false) {
    std::tm tm = original;
    tm.tm_wday = -1;
    const std::time_t asUtc = time = portable_timegm(&tm);
    if (time == static_cast<std::time_t>(-1) && tm.tm_wday == -1) return false;
    if (utc) return isTmValid(original, tm);

    // When the clocks went back, a time occurs twice, and the offset to UTC of the day before finds the earlier one.
    // mktime and localtime are slow without the variable TZ: they check the file of the system's time zone in every call.
    for (const int day : {-1, 1, -1}) {
        const std::time_t beside = asUtc + day * 24 * 60 * 60;
        std::tm local{};
        if (!localtime_r(&beside, &local)) return false;
        time = asUtc - local.tm_gmtoff;
        if (!localtime_r(&time, &tm)) return false;
        if (isTmValid(original, tm)) return true;
    }
    // The clocks skipped this time. A day without a midnight starts at the change.
    if (dateOnly && detail::sameDate(original, tm)) return true;
    // A summer time of a single day and the leap seconds of the zones below right/ need a search.
    tm = original;
    tm.tm_isdst = tm.tm_wday = -1;
    const std::time_t found = std::mktime(&tm);
    if (tm.tm_wday == -1 || !isTmValid(original, tm)) return false; // The caller may use the time from above.
    time = found;
    return true;
}

// Fast path for common fixed-width formats to avoid istringstream/get_time setup on every line.
bool parseStandardDateTimeTm(std::string_view text, std::string_view format, std::tm& tm) {
    char sep = '\0';
    bool trailingZ = false;
    if (format == "%Y-%m-%d %H:%M:%S") {
        sep = ' ';
    } else if (format == "%Y-%m-%dT%H:%M:%S") {
        sep = 'T';
    } else if (format == "%Y-%m-%dT%H:%M:%SZ") {
        sep = 'T';
        trailingZ = true;
    } else {
        return false;
    }

    const size_t expectedLen = trailingZ ? 20 : 19;
    if (text.size() != expectedLen ||
        text[4] != '-' || text[7] != '-' || text[10] != sep ||
        text[13] != ':' || text[16] != ':' ||
        (trailingZ && text[19] != 'Z')) {
        return false;
    }

    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!parseFixedUnsignedDigits(text.substr(0, 4), year) ||
        !parseFixedUnsignedDigits(text.substr(5, 2), month) ||
        !parseFixedUnsignedDigits(text.substr(8, 2), day) ||
        !parseFixedUnsignedDigits(text.substr(11, 2), hour) ||
        !parseFixedUnsignedDigits(text.substr(14, 2), minute) ||
        !parseFixedUnsignedDigits(text.substr(17, 2), second)) {
        return false;
    }
    if (month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return false;
    }

    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    return true;
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
localMidnightOffsetDays(std::chrono::system_clock::time_point now, int dayOffset) {
    using namespace std::chrono;
    const std::time_t nowT = floor<seconds>(now.time_since_epoch()).count();
    std::tm midnight{};
    std::tm local{};
    if (!localtime_r(&nowT, &local)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Failed to determine local time."));
    }
    const year_month_day date{sys_days{year{local.tm_year + 1900} / (local.tm_mon + 1) / local.tm_mday} + days{dayOffset}};
    midnight.tm_year = static_cast<int>(date.year()) - 1900;
    midnight.tm_mon = static_cast<unsigned>(date.month()) - 1;
    midnight.tm_mday = static_cast<unsigned>(date.day());
    std::time_t midnightT = -1;
    // The calendar of a zone can lack the whole day. The time of the day beside it is good enough then.
    if (!convertFormattedTime(midnight, false, midnightT, true) && midnightT == static_cast<std::time_t>(-1)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Failed to compute local midnight."));
    }
    return checkedEpochTime(midnightT, "local midnight");
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
parseFixedDateTime(std::string_view input, bool iso) {
    const bool hasSeconds = input.size() >= 19 && input[16] == ':';
    if (input.size() < 16 || (!iso && !hasSeconds) || input[4] != '-' || input[7] != '-' || input[13] != ':') {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid date/time format: " + formatErrorPreview(input)));
    }

    const char sep = input[10];
    if (iso ? (sep != 'T' && sep != 't') : sep != ' ') {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid date/time separator: " + formatErrorPreview(input)));
    }

    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!parseFixedUnsignedDigits(input.substr(0, 4), year) ||
        !parseFixedUnsignedDigits(input.substr(5, 2), month) ||
        !parseFixedUnsignedDigits(input.substr(8, 2), day) ||
        !parseFixedUnsignedDigits(input.substr(11, 2), hour) ||
        !parseFixedUnsignedDigits(input.substr(14, 2), minute) ||
        (hasSeconds && !parseFixedUnsignedDigits(input.substr(17, 2), second))) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid numeric fields in timestamp: " + formatErrorPreview(input)));
    }

    if (month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Date/time component out of range: " + formatErrorPreview(input)));
    }

    size_t pos = hasSeconds ? 19 : 16;
    std::chrono::nanoseconds frac{0};
    if (hasSeconds && !readFraction(input, pos, frac)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid fractional seconds in timestamp: " + formatErrorPreview(input)));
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
                    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid offset value: " + formatErrorPreview(input)));
                }
            } else if (tz.size() == 5) {
                if (!parseFixedUnsignedDigits(tz.substr(1, 2), offsetHours) ||
                    !parseFixedUnsignedDigits(tz.substr(3, 2), offsetMinutes)) {
                    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid offset value: " + formatErrorPreview(input)));
                }
            } else if (tz.size() == 3) {
                if (!parseFixedUnsignedDigits(tz.substr(1, 2), offsetHours)) {
                    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid offset value: " + formatErrorPreview(input)));
                }
            } else {
                return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid timezone offset format: " + formatErrorPreview(input)));
            }

            if (offsetHours > 23 || offsetMinutes > 59) {
                return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Offset hours must be < 24 and minutes < 60: " + formatErrorPreview(input)));
            }
            offsetSeconds = sign * ((offsetHours * 3600) + (offsetMinutes * 60));
            tzMode = TzMode::Offset;
        } else {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Trailing characters in timestamp: " + formatErrorPreview(input)));
        }
    }

    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    std::time_t time;
    if (!convertFormattedTime(tm, tzMode != TzMode::Local, time)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Failed to convert to time_t or invalid date: " + formatErrorPreview(input)));
    }

    return checkedEpochTime(static_cast<long long>(time) - offsetSeconds, input, frac);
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
            Code::ConversionError,
            "Time out of range: duration exceeds representable range."));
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
                Code::ConversionError,
                "Time out of range: shifted timestamp exceeds representable range."));
        }
        return std::chrono::system_clock::time_point(SysDur(baseCount + shiftCount));
    }

    if ((shiftCount > 0 && baseCount < minCount + shiftCount) ||
        (shiftCount < 0 && baseCount > maxCount + shiftCount)) {
        return std::unexpected(ErrorCode::Error(
            Code::ConversionError,
            "Time out of range: shifted timestamp precedes representable range."));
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
        return std::unexpected(ErrorCode::Error(
            Code::TimestampParsingFailed,
            "Invalid duration format: " + formatErrorPreview(durationStr) +
            " (expected a duration like 30m, 2h, 1d)"));
    }

    long long value = 0;
    const auto& numberStr = matches[1].str();
    const auto [ptr, ec] =
        std::from_chars(numberStr.data(), numberStr.data() + numberStr.size(), value);
    if (ec != std::errc{} || ptr != numberStr.data() + numberStr.size()) {
        return std::unexpected(ErrorCode::Error(
            Code::ConversionError,
            "Duration value out of range: " + formatErrorPreview(durationStr)));
    }

    const auto toMicroseconds = [&](long long multiplier) -> std::expected<std::chrono::microseconds, ErrorCode::Error> {
        const auto maxMicros = std::chrono::microseconds::max().count();
        if (value < 0 || multiplier <= 0 || value > maxMicros / multiplier) {
            return std::unexpected(ErrorCode::Error(
                Code::ConversionError,
                "Duration value out of range: " + formatErrorPreview(durationStr)));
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

    if (unit == "us") return toMicroseconds(microsPerMicrosecond);
    if (unit == "ms") return toMicroseconds(microsPerMillisecond);
    if (unit == "s" || unit == "second" || unit == "seconds") return toMicroseconds(microsPerSecond);
    if (unit == "m" || unit == "minute" || unit == "minutes") return toMicroseconds(microsPerMinute);
    if (unit == "h" || unit == "hour" || unit == "hours") return toMicroseconds(microsPerHour);
    if (unit == "d" || unit == "day" || unit == "days") return toMicroseconds(microsPerDay);

    if (allowExtendedUnits) {
        if (unit == "w" || unit == "week" || unit == "weeks") return toMicroseconds(microsPerWeek);
        if (unit == "M" || unit == "month" || unit == "months") return toMicroseconds(microsPerMonthApprox);
        if (unit == "y" || unit == "year" || unit == "years") return toMicroseconds(microsPerYearApprox);
    }

    return std::unexpected(ErrorCode::Error(
        Code::TimestampParsingFailed,
        "Unsupported duration unit '" + unit + "' in " + formatErrorPreview(durationStr) +
        " (expected a duration like 30m, 2h, 1d)"));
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

    static const std::regex ago_regex = compileRegex(R"(^(\d+\s*[a-zA-Z]+)\s+ago$)", std::regex::icase);
    static const std::regex in_regex = compileRegex(R"(^in\s+(\d+\s*[a-zA-Z]+)$)", std::regex::icase);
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
    auto fixed = parseFixedDateTime(timeStr, /*iso=*/false);
    if (fixed || fixed.error().code == Code::ConversionError) {
        return fixed;
    }
    // get_time can skip blanks before %d and match no space before %H.
    const auto dayStart = timeStr.rfind('-') + 1;
    const auto dateEnd = std::min(timeStr.find_first_of(" \t\n\r\f\v"), timeStr.size());
    if (dateEnd <= dayStart || dateEnd - dayStart > 2) {
        return fixed;
    }
    static const std::vector<std::string> localFormats{
        "%Y-%m-%d %H:%M:%S", "%Y-%m-%d", "%Y-%m-%d %H:%M", "%Y-%m-%d %H"};
    auto local = parseTimeWithFormats(timeStr, localFormats);
    if (local || local.error().code == Code::ConversionError) {
        return local;
    }
    return fixed;
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseISO8601(const std::string& timeStr) {
    return parseFixedDateTime(timeStr, /*iso=*/true);
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseTime(const std::string& timeStr) {
    const std::string trimmed = Utils::trim(timeStr);
    if (trimmed.empty()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Empty time value."));
    }

    std::string_view unixDigits = trimmed;
    if (unixDigits.starts_with('+') || unixDigits.starts_with('-')) {
        unixDigits.remove_prefix(1);
    }
    if (!unixDigits.empty() && std::ranges::all_of(unixDigits, [](char c) { return isAsciiDigit(c) || c == '.'; })) {
        // As Unix seconds, 20260103 would lie in August 1970.
        if (trimmed.size() == 8 && (trimmed.starts_with("19") || trimmed.starts_with("20")) && !trimmed.contains('.')) {
            return parseAbsoluteTime(trimmed.substr(0, 4) + '-' + trimmed.substr(4, 2) + '-' + trimmed.substr(6));
        }
        if (auto unixTs = parseUnixTimestampStrict(trimmed); unixTs || unixTs.error().code == Code::ConversionError) {
            return unixTs;
        }
    }

    const bool iso = trimmed.size() > 10 && (trimmed[10] == 'T' || trimmed[10] == 't');
    auto absolute = iso ? parseISO8601(trimmed) : parseAbsoluteTime(trimmed);
    if (absolute || absolute.error().code == Code::ConversionError) {
        return absolute;
    }

    if (auto res_rel = parseRelativeTime(trimmed); res_rel || res_rel.error().code == Code::ConversionError) {
        return res_rel;
    }

    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Unsupported time format: " + formatErrorPreview(trimmed)));
}

std::optional<std::chrono::sys_seconds>
detail::resolveYearlessTime(std::tm tm, std::chrono::system_clock::time_point now,
                            std::optional<std::chrono::minutes> offset, bool dateOnly) {
    using namespace std::chrono;
    const auto latest = floor<seconds>(now + days(1));
    // At New Year the zone of the text can already be in the next year.
    auto textYear = year_month_day{floor<days>(latest)}.year() + years(1);

    // Leap days can be eight years apart across a non-leap century.
    for (int back = 0; back <= 9; ++back, --textYear) {
        const auto date = textYear/(tm.tm_mon + 1)/tm.tm_mday;
        if (!date.ok() || sys_days{date} - days(1) > latest) continue; // No zone is a whole day from UTC.
        tm.tm_year = static_cast<int>(textYear) - 1900;
        std::time_t time;
        if (!convertFormattedTime(tm, offset.has_value(), time, dateOnly)) continue; // Skipped by the clocks that year.
        const auto candidate = sys_seconds{seconds(time)} - offset.value_or(minutes::zero());
        if (candidate <= latest) return candidate;
    }
    return std::nullopt;
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
parseTimeWithFormats(const std::string& timeStr, const std::vector<std::string>& formats) {
    using namespace std::chrono;
    if (formats.empty()) return parseTime(timeStr);

    std::optional<ErrorCode::Error> firstConversionError;
    for (const auto& format : formats) {
        if (isBlank(format)) {
            continue;
        }
        std::tm tm{};
        const bool literalZ = detail::endsWithLiteralZ(format);
        const bool namedZone = format.ends_with("%Z") && !literalZ;
        const bool utc = literalZ || namedZone;
        bool dateOnly = false;
        nanoseconds fraction{};
        std::optional<sys_seconds> instant;
        if (!parseStandardDateTimeTm(timeStr, format, tm)) {
            std::string zoneFormat;
            bool missingZone = false;
            if (namedZone) {
                // Match the name literally so neither reader interprets a local abbreviation.
                zoneFormat = format.substr(0, format.size() - 2);
                const auto text = Utils::trim(timeStr);
                missingZone = !text.ends_with("UTC") && !text.ends_with("GMT");
                if (!missingZone) zoneFormat.append(text, text.size() - 3);
            }
            const auto& fmt = namedZone ? zoneFormat : format;
            const bool hasYear = detail::findTimeSpecifier(fmt, "YyCGgDFcxs") != std::string::npos;
            const bool inferYear = !hasYear && detail::findTimeSpecifier(fmt, "mbBh") != std::string::npos;
            const auto zone = detail::findTimeSpecifier(fmt, "z");
            const auto read = [&](const std::string& text) {
                if (zone == std::string::npos) {
                    // Formats omitting date fields start at the Unix epoch.
                    tm = {};
                    tm.tm_year = 70;
                    tm.tm_mday = 1;
                    return detail::readFormattedTime(text, fmt, tm);
                }
                // from_stream needs a complete date. A leap year keeps February 29 available.
                instant = hasYear
                    ? readOffsetTime(text, fmt, zone, false)
                    : readOffsetTime(text + (inferYear ? " 2000" : " 1970-01-01"),
                                     fmt + (inferYear ? " %Y" : " %F"), zone, inferYear);
                return instant.has_value();
            };
            if (!read(timeStr)) {
                const auto whole = withoutFraction(timeStr, fmt, zone, fraction);
                if (!whole || !read(*whole)) continue;
            }
            if (missingZone) {
                // A matching date without its required zone must not fall back to local time.
                if (!firstConversionError) {
                    firstConversionError.emplace(Code::ConversionError, "Missing UTC or GMT in timestamp: " + formatErrorPreview(timeStr));
                }
                continue;
            }
            if (!instant) {
                dateOnly = detail::findTimeSpecifier(fmt, "HIklMSpPrRTXcs") == std::string::npos;
                if (inferYear) {
                    const auto offset = utc ? std::optional{minutes::zero()} : std::nullopt;
                    instant = detail::resolveYearlessTime(tm, system_clock::now(), offset, dateOnly);
                    if (!instant) continue;
                }
            }
        }
        if (!instant) {
            std::time_t t;
            if (!convertFormattedTime(tm, utc, t, dateOnly)) continue;
            instant = sys_seconds{seconds(t)};
        }
        auto result = checkedEpochTime(instant->time_since_epoch().count(), timeStr, fraction);
        if (result) return result;
        if (!firstConversionError) firstConversionError = std::move(result.error());
    }
    if (firstConversionError) return std::unexpected(std::move(*firstConversionError));
    std::string tried;
    for (const auto& format : formats) tried += (tried.empty() ? "'" : ", '") + format + "'";
    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed,
                                            "The time '" + formatErrorPreview(timeStr) + "' does not exist or does not match " + tried));
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> validateTimestampCliOption(const std::string &tsStr) {
    return parseTime(tsStr);
}

std::expected<std::pair<std::chrono::system_clock::time_point, std::chrono::system_clock::time_point>, ErrorCode::Error>
parseDayRange(const std::string& dateString) {
    static const std::vector<std::string> formats = {"%Y-%m-%d", "%Y/%m/%d", "%m-%d-%Y", "%m/%d/%Y"};
    const auto start = parseTimeWithFormats(dateString, formats);
    if (!start) {
        if (start.error().code == Code::ConversionError) return std::unexpected(start.error());
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid date format: " + formatErrorPreview(dateString)));
    }
    const auto end = localMidnightOffsetDays(*start, 1);
    if (!end) return std::unexpected(end.error());
    return std::make_pair(*start, *end);
}

} // namespace Utils
