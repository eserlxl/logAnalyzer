// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include "core/log/parser_utils.h"
#include "utils/string.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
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
    unsigned value = 0; // from_chars takes a minus sign for a signed number.
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    out = static_cast<int>(value);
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
        tm.tm_mon = static_cast<int>(static_cast<unsigned>(date.month())) - 1;
        // Day 366 can match the format but fail the calendar check, just like February 29.
        tm.tm_mday = date.year() == fullYear ? static_cast<unsigned>(date.day()) : 0;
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

ErrorCode::Result<std::chrono::system_clock::time_point> parseUnixTimestampStrict(std::string_view input, bool inferUnit) {
    using namespace std::chrono;

    auto digits = input;
    if (digits.starts_with('+') || digits.starts_with('-')) {
        digits.remove_prefix(1);
    }

    long long value = 0;
    const char* begin = withoutPlus(input).data();
    const char* end = input.data() + input.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value);
    if (ec == std::errc::result_out_of_range) {
        return std::unexpected(ErrorCode::Error(Code::ConversionError, "Unix timestamp out of range: " + formatErrorPreview(input)));
    }
    size_t pos = ptr - input.data();
    nanoseconds fraction{};
    if (ec != std::errc{} || (ptr != end && *ptr != '.') || !readFraction(input, pos, fraction) || pos != input.size()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid Unix timestamp: " + formatErrorPreview(input)));
    }

    if (input.starts_with('-')) fraction = -fraction;
    if (!inferUnit) return checkedEpochTime(value, input, fraction);

    // As seconds, a time with so many digits would lie far beyond the range of the clock.
    const auto precise = [&](auto time) {
        return checkedEpochTime(duration_cast<seconds>(time).count(), input, time % seconds(1) + fraction / 1000);
    };
    if (ptr - digits.data() == 13) return precise(milliseconds(value));
    if (ptr == end && digits.size() == 16) return precise(microseconds(value));
    if (ptr == end && digits.size() == 19) return precise(nanoseconds(value));
    return checkedEpochTime(value, input, fraction);
}

// Each UTC and GMT becomes one mark. The readers would ignore the letter case of a name or accept any abbreviation.
std::string markZoneNames(std::string text) {
    for (const std::string_view name : {"UTC", "GMT"}) {
        for (size_t at; (at = text.find(name)) != std::string::npos;) text.replace(at, name.size(), "\x02");
    }
    return text;
}

// Writes the name in place of each %Z, %EZ and %OZ and marks it like the names in the text.
std::string withZoneName(std::string format, std::string_view name) {
    for (size_t at; (at = detail::findTimeSpecifier(format, "Z")) != std::string::npos;) {
        const auto start = format.rfind('%', at);
        format.replace(start, at + 1 - start, name);
    }
    return markZoneNames(std::move(format));
}

std::optional<std::string> withoutFraction(const std::string& text, const std::string& format,
                                           size_t zone, std::chrono::nanoseconds& fraction) {
    const auto seconds = detail::findTimeSpecifier(format, "ST");
    if (seconds == std::string::npos || text.find_first_of(".,") == std::string::npos) return std::nullopt;

    // The prefix can contain variable-width fields and decimal separators of its own.
    std::istringstream stream(text);
    stream.imbue(std::locale::classic());
    stream >> std::ws;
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
            stream.seekg(0) >> std::ws;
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
        stream >> std::ws; // from_stream refuses blanks in front of a number.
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
    // Neighbouring lines of a log share their minute, and the search for its place in the zone takes longer than the rest of a line.
    // Since 1972 no zone has changed its clocks within a minute.
    using Minute = std::array<int, 6>;
    thread_local struct {
        Minute minute{-1};
        std::optional<std::string> zone;
        std::time_t start = 0;
    } last;
    const Minute minute{utc, original.tm_year, original.tm_mon, original.tm_mday, original.tm_hour, original.tm_min};
    std::optional<std::string_view> zone;
    if (const char* name = utc ? nullptr : std::getenv("TZ")) zone = name;
    if (minute == last.minute && zone == last.zone && original.tm_sec < 60) {
        time = last.start + original.tm_sec;
        return true;
    }
    const auto keep = [&] {
        if (original.tm_year > 72) last = {minute, std::optional<std::string>(zone), time - original.tm_sec};
        return true;
    };

    std::tm tm = original;
    tm.tm_wday = -1;
    const std::time_t asUtc = time = portable_timegm(&tm);
    if (time == static_cast<std::time_t>(-1) && tm.tm_wday == -1) return false;
    if (utc) return isTmValid(original, tm) && keep();

    // When the clocks went back, a time occurs twice, and the offset to UTC of the day before finds the earlier one.
    // mktime and localtime are slow without the variable TZ: they check the file of the system's time zone in every call.
    for (const int day : {-1, 1, -1}) {
        const std::time_t beside = asUtc + day * 24 * 60 * 60;
        std::tm local{};
        if (!localtime_r(&beside, &local)) return false;
        time = asUtc - local.tm_gmtoff;
        if (!localtime_r(&time, &tm)) return false;
        if (isTmValid(original, tm)) return keep();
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

// Reads the numbers of "YYYY-MM-DD HH:MM[:SS]". The caller checks the length and the separators, convertFormattedTime the calendar.
bool readFixedFields(std::string_view text, bool hasSeconds, std::tm& tm) {
    const auto two = [&](size_t pos, int& value) {
        const char a = text[pos], b = text[pos + 1];
        if (!isAsciiDigit(a) || !isAsciiDigit(b)) return false;
        value = (a - '0') * 10 + (b - '0');
        return true;
    };
    int century, year, month;
    if (!two(0, century) || !two(2, year) || !two(5, month) || !two(8, tm.tm_mday) ||
        !two(11, tm.tm_hour) || !two(14, tm.tm_min) || (hasSeconds && !two(17, tm.tm_sec))) return false;
    tm.tm_year = century * 100 + year - 1900;
    tm.tm_mon = month - 1;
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

    return readFixedFields(text, true, tm);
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

    std::tm tm{};
    if (!readFixedFields(input, hasSeconds, tm)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid numeric fields in timestamp: " + formatErrorPreview(input)));
    }

    size_t pos = hasSeconds ? 19 : 16;
    std::chrono::nanoseconds frac{0};
    if (hasSeconds && !readFraction(input, pos, frac)) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid fractional seconds in timestamp: " + formatErrorPreview(input)));
    }

    bool utc = false;
    int offsetSeconds = 0;

    if (pos < input.size()) {
        std::string_view tz = input.substr(pos);
        if (tz.size() > 1 && tz.front() == ' ') tz.remove_prefix(1); // Git and Ruby write 2026-12-12 10:00:00 +0300 or UTC.
        if (tz == "Z" || tz == "z" || tz == "UTC" || tz == "GMT") {
            utc = true;
        } else if (tz[0] == '+' || tz[0] == '-') {
            const int sign = (tz[0] == '-') ? -1 : 1;
            const bool colon = tz.size() == 6 && tz[3] == ':';
            int offsetHours = 0;
            int offsetMinutes = 0;
            if (!colon && tz.size() != 5 && tz.size() != 3) {
                return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid timezone offset format: " + formatErrorPreview(input)));
            }
            if (!parseFixedUnsignedDigits(tz.substr(1, 2), offsetHours) ||
                (tz.size() > 3 && !parseFixedUnsignedDigits(tz.substr(colon ? 4 : 3), offsetMinutes))) {
                return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Invalid offset value: " + formatErrorPreview(input)));
            }

            if (offsetHours > 23 || offsetMinutes > 59) {
                return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Offset hours must be < 24 and minutes < 60: " + formatErrorPreview(input)));
            }
            offsetSeconds = sign * ((offsetHours * 3600) + (offsetMinutes * 60));
            utc = true;
        } else {
            return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Trailing characters in timestamp: " + formatErrorPreview(input)));
        }
    }

    std::time_t time;
    if (!convertFormattedTime(tm, utc, time)) {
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

    constexpr auto minUs = std::chrono::duration_cast<std::chrono::microseconds>(SysDur::min());
    constexpr auto maxUs = std::chrono::duration_cast<std::chrono::microseconds>(SysDur::max());
    if (delta < minUs || delta > maxUs) {
        return std::unexpected(ErrorCode::Error(
            Code::ConversionError,
            "Time out of range: duration exceeds representable range."));
    }

    const auto shift = std::chrono::duration_cast<SysDur>(subtract ? -delta : delta);
    const auto time = base.time_since_epoch();
    if (shift > SysDur::zero() ? time > SysDur::max() - shift : time < SysDur::min() - shift) {
        return std::unexpected(ErrorCode::Error(
            Code::ConversionError,
            std::string("Time out of range: shifted timestamp ") + (subtract ? "precedes" : "exceeds") + " representable range."));
    }
    return base + shift;
}

std::expected<std::chrono::microseconds, ErrorCode::Error> parseDuration(const std::string& durationStr, bool allowExtendedUnits) {
    if (durationStr.empty()) {
        return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed, "Empty duration string."));
    }

    static const std::regex duration_regex = compileRegex(R"(^(\d+)\s*(ms|us|s|second|seconds|m|minute|minutes|h|hour|hours|d|day|days|w|week|weeks|M|month|months|y|year|years)$)");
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

    struct Unit {
        std::string_view shortName, longName;
        long long micros;
        bool extended = false;
    };
    constexpr long long second = 1000LL * 1000LL;
    constexpr long long day = 24LL * 60LL * 60LL * second;
    static constexpr Unit units[] = { // every unit of the pattern above
        {"us", "us", 1}, {"ms", "ms", 1000}, {"s", "second", second}, {"m", "minute", 60 * second},
        {"h", "hour", 60 * 60 * second}, {"d", "day", day}, {"w", "week", 7 * day},
        {"M", "month", 30 * day, true}, {"y", "year", 365 * day, true},
    };
    const std::string unit = matches[2].str();
    const auto known = std::ranges::find_if(units, [&](const Unit& u) {
        return unit == u.shortName || unit == u.longName || unit == std::string(u.longName) + 's';
    });
    if (known->extended && !allowExtendedUnits) {
        return std::unexpected(ErrorCode::Error(
            Code::TimestampParsingFailed,
            "Unsupported duration unit '" + unit + "' in " + formatErrorPreview(durationStr) +
            " (expected a duration like 30m, 2h, 1d)"));
    }
    if (value > std::chrono::microseconds::max().count() / known->micros) {
        return std::unexpected(ErrorCode::Error(
            Code::ConversionError,
            "Duration value out of range: " + formatErrorPreview(durationStr)));
    }
    return std::chrono::microseconds(value * known->micros);
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseRelativeTime(const std::string& timeStr) {
    auto now = std::chrono::system_clock::now();
    const std::string lowered = Utils::toLower(timeStr);

    if (lowered == "today") {
        return detail::localMidnightOffsetDays(now, 0);
    }
    if (lowered == "yesterday") {
        return detail::localMidnightOffsetDays(now, -1);
    }
    if (lowered == "tomorrow") {
        return detail::localMidnightOffsetDays(now, 1);
    }

    static const std::regex relative = compileRegex(R"((in\s+)?(\d+\s*[a-zA-Z]+)(\s+ago)?)", std::regex::icase);
    std::smatch matches;
    // "in 5m" or "5m ago", but not both at once.
    if (std::regex_match(timeStr, matches, relative) && matches[1].matched != matches[3].matched) {
        const auto duration = parseDuration(matches[2].str(), true);
        if (!duration) return std::unexpected(duration.error());
        return checkedShiftTime(now, *duration, matches[3].matched);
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
        if (auto unixTs = parseUnixTimestampStrict(trimmed, true); unixTs || unixTs.error().code == Code::ConversionError) {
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

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
detail::localMidnightOffsetDays(std::chrono::system_clock::time_point now, int dayOffset) {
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

namespace {

ErrorCode::Result<std::chrono::system_clock::time_point>
parseFormattedTime(const std::string& timeStr, const std::vector<std::string>& formats, bool tryStandard) {
    using namespace std::chrono;
    if (formats.empty()) return parseTime(timeStr);

    std::optional<ErrorCode::Error> firstConversionError;
    for (const auto& format : formats) {
        if (isBlank(format)) {
            continue;
        }
        if (format == "%s") {
            auto result = parseUnixTimestampStrict(trim(timeStr), false);
            if (result) return result;
            // The standard fallback can still read a long timestamp in smaller units.
            if (!tryStandard && !firstConversionError && result.error().code == Code::ConversionError) {
                firstConversionError = std::move(result.error());
            }
            continue;
        }
        std::tm tm{};
        const bool standard = parseStandardDateTimeTm(timeStr, format, tm);
        const bool namedZone = !standard && detail::findTimeSpecifier(format, "Z") != std::string::npos;
        const bool utc = namedZone || detail::endsWithLiteralZ(format);
        bool inferYear = false;
        bool dateOnly = false;
        nanoseconds fraction{};
        std::optional<sys_seconds> instant;
        if (!standard) {
            const bool hasYear = detail::findTimeSpecifier(format, "YyCGgDFcxs") != std::string::npos;
            inferYear = !hasYear && detail::findTimeSpecifier(format, "mbBh") != std::string::npos;
            const std::string marked = namedZone ? markZoneNames(timeStr) : "";
            const std::string& input = namedZone ? marked : timeStr;
            const auto matches = [&](const std::string& fmt) {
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
                if (read(input)) return true;
                const auto whole = withoutFraction(input, fmt, zone, fraction);
                return whole && read(*whole);
            };
            if (!matches(namedZone ? withZoneName(format, "UTC") : format)) {
                // A matching date without its required zone must not fall back to local time.
                if (namedZone && !firstConversionError && matches(withZoneName(format, ""))) {
                    firstConversionError.emplace(Code::ConversionError, "Missing UTC or GMT in timestamp: " + formatErrorPreview(timeStr));
                }
                continue;
            }
            if (!instant) {
                dateOnly = detail::findTimeSpecifier(format, "HIklMSpPrRTXcs") == std::string::npos;
            }
        }
        // Once the fields match, only another explicit format can resolve an impossible date.
        tryStandard = false;
        if (!instant && inferYear) {
            const auto offset = utc ? std::optional{minutes::zero()} : std::nullopt;
            instant = detail::resolveYearlessTime(tm, system_clock::now(), offset, dateOnly);
            if (!instant) continue;
        } else if (!instant) {
            std::time_t t;
            if (!convertFormattedTime(tm, utc, t, dateOnly)) continue;
            instant = sys_seconds{seconds(t)};
        }
        auto result = checkedEpochTime(instant->time_since_epoch().count(), timeStr, fraction);
        if (result) return result;
        if (!firstConversionError) firstConversionError = std::move(result.error());
    }
    if (firstConversionError) return std::unexpected(std::move(*firstConversionError));
    if (tryStandard) {
        auto standard = parseTime(timeStr);
        if (standard || standard.error().code == Code::ConversionError) return standard;
    }
    std::string tried;
    for (const auto& format : formats) tried += (tried.empty() ? "'" : ", '") + format + "'";
    return std::unexpected(ErrorCode::Error(Code::TimestampParsingFailed,
                                            "The time '" + formatErrorPreview(timeStr) + "' does not exist or does not match " + tried));
}

} // namespace

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
parseTimeWithFormats(const std::string& timeStr, const std::vector<std::string>& formats) {
    return parseFormattedTime(timeStr, formats, false);
}

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
parseMappedTime(const std::string& timeStr, const std::vector<std::string>& formats) {
    return parseFormattedTime(timeStr, formats, true);
}

} // namespace Utils
