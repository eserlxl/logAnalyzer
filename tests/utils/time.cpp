// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/core.h"
#include "utils/time.h"
#include <string>
#include <chrono>
#include <optional>
#include <cstdlib>
#include <climits>
#include <thread>
#include <variant>

namespace {
class ScopedTimezone {
public:
    explicit ScopedTimezone(const char* tz)
        : hadOld_(std::getenv("TZ") != nullptr),
          old_(hadOld_ ? std::getenv("TZ") : "") {
        setenv("TZ", tz, 1);
        tzset();
    }

    ~ScopedTimezone() {
        if (hadOld_) {
            setenv("TZ", old_.c_str(), 1);
        } else {
            unsetenv("TZ");
        }
        tzset();
    }

private:
    bool hadOld_;
    std::string old_;
};
} // namespace

// Helper function to create a time point with a specific date and time
std::chrono::system_clock::time_point createTimePoint(int year, int month, int day, int hour, int minute, int second) {
    std::tm tm = {};
    tm.tm_year = year - 1900; // Years since 1900
    tm.tm_mon = month - 1;    // Months since January
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    tm.tm_isdst = -1; // Let mktime determine DST
    std::time_t tt = std::mktime(&tm);
    if (tt == (std::time_t)-1) {
        throw std::runtime_error("Failed to create time_t for test.");
    }
    return std::chrono::system_clock::from_time_t(tt);
}

TEST(UtilsTime, AddAndSubtractDuration) {
    using namespace std::chrono;
    using namespace std::chrono_literals;
    const system_clock::time_point base{250ms};
    const struct {
        std::variant<seconds, minutes, hours, days> duration;
        seconds offset;
    } cases[] = {
        {0s, 0s},
        {2s, 2s},
        {-3min, -180s},
        {4h, 14400s},
        {days{-5}, -432000s},
    };
    for (const auto& [duration, offset] : cases) {
        SCOPED_TRACE(offset.count());
        std::visit([&](auto value) {
            EXPECT_EQ(Utils::add_duration(base, value), base + offset);
            EXPECT_EQ(Utils::subtract_duration(base, value), base - offset);
        }, duration);
    }
}

TEST(UtilsTime, FormatUtcUsesUtcWithDefaultAndCustomFormats) {
    using namespace std::chrono;
    ScopedTimezone tz("UTC-5");
    const struct {
        sys_seconds time;
        const char* defaultFormat;
        const char* customFormat;
    } cases[] = {
        {sys_seconds{seconds{-1}}, "1969-12-31 23:59:59 UTC", "31/12/1969 23:59"},
        {sys_seconds{}, "1970-01-01 00:00:00 UTC", "01/01/1970 00:00"},
        {sys_days{year{2000}/February/29} + hours{13} + minutes{5},
         "2000-02-29 13:05:00 UTC", "29/02/2000 13:05"},
    };
    for (const auto& [time, defaultFormat, customFormat] : cases) {
        SCOPED_TRACE(defaultFormat);
        EXPECT_EQ(Utils::format_utc(time), defaultFormat);
        EXPECT_EQ(Utils::format_utc(time, "%d/%m/%Y %H:%M"), customFormat);
    }
}

TEST(UtilsTime, ParseDuration) {
    using namespace Utils;

    // Test valid durations
    EXPECT_EQ(parseDuration("10s", false).value(), std::chrono::seconds(10));
    EXPECT_EQ(parseDuration("5m", false).value(), std::chrono::minutes(5));
    EXPECT_EQ(parseDuration("2h", false).value(), std::chrono::hours(2));
    EXPECT_EQ(parseDuration("1d", false).value(), std::chrono::days(1));

    for (const auto& [text, duration] : {std::pair{"2 seconds", std::chrono::seconds(2)},
                                         std::pair{"1 minute", std::chrono::seconds(60)},
                                         std::pair{"5minutes", std::chrono::seconds(300)},
                                         std::pair{"1 hour", std::chrono::seconds(3600)},
                                         std::pair{"2 days", std::chrono::seconds(172800)}}) {
        EXPECT_EQ(parseDuration(text, false).value(), duration) << text;
    }

    EXPECT_EQ(parseDuration("500ms"), std::chrono::milliseconds(500));
    EXPECT_EQ(parseDuration("500ms", false), std::chrono::milliseconds(500));
    EXPECT_EQ(parseDuration("500ms", true).value(), std::chrono::milliseconds(500));
    EXPECT_EQ(parseDuration("999ms", true).value(), std::chrono::milliseconds(999));
    EXPECT_EQ(parseDuration("1000ms", true).value(), std::chrono::seconds(1));
    EXPECT_EQ(parseDuration("500us", true).value(), std::chrono::microseconds(500));
    EXPECT_EQ(parseDuration("1w", true).value(), std::chrono::days(7));
    EXPECT_EQ(parseDuration("1M", true).value(), std::chrono::days(30)); // Approximate month
    EXPECT_EQ(parseDuration("1y", true).value(), std::chrono::days(365)); // Approximate year

    // Test invalid formats
    EXPECT_FALSE(parseDuration("10x", false).has_value());
    EXPECT_FALSE(parseDuration("s", false).has_value());
    EXPECT_FALSE(parseDuration("1000", false).has_value());
    EXPECT_FALSE(parseDuration("10s extra", false).has_value());

    // Test stoll out_of_range
    // Assuming a very large number that would exceed long long capacity
    // This might need adjustment based on actual LLONG_MAX, but testing the concept
    std::string max_ll_str(std::to_string(LLONG_MAX));
    std::string too_large_str = max_ll_str + "0";
    EXPECT_FALSE(parseDuration(too_large_str + "s", false).has_value()); // Should fail due to out_of_range

    // Test overflow during unit conversion for extended units.
    const long long maxMicros = std::chrono::microseconds::max().count();
    const long long microsPerWeek = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::weeks(1)).count();
    const long long overflowingWeeks = (maxMicros / microsPerWeek) + 1;
    EXPECT_FALSE(parseDuration(std::to_string(overflowingWeeks) + "w", true).has_value());
    
    // Test extended units disabled
    EXPECT_FALSE(parseDuration("1w", false).has_value());
}

TEST(UtilsTime, ParseRelativeTime) {
    using namespace Utils;

    auto now = std::chrono::system_clock::now();

    // Test "X units ago"
    EXPECT_LE((parseRelativeTime("10s ago").value() - now).count(), -10);
    EXPECT_LE((parseRelativeTime("5m ago").value() - now).count(), -300);
    EXPECT_LE((parseRelativeTime("2h ago").value() - now).count(), -7200);
    EXPECT_LE((parseRelativeTime("1d ago").value() - now).count(), -86400);
    
    // Test "in X units"
    EXPECT_GE((parseRelativeTime("in 10s").value() - now).count(), 10);
    EXPECT_GE((parseRelativeTime("in 5m").value() - now).count(), 300);
    EXPECT_GE((parseRelativeTime("in 2h").value() - now).count(), 7200);
    EXPECT_GE((parseRelativeTime("in 1d").value() - now).count(), 86400);

    const auto beforeMs = std::chrono::system_clock::now();
    const auto in500ms = parseRelativeTime("in 500ms");
    const auto afterMs = std::chrono::system_clock::now();
    ASSERT_TRUE(in500ms.has_value());
    EXPECT_GE(*in500ms, beforeMs + std::chrono::milliseconds(500));
    EXPECT_LE(*in500ms, afterMs + std::chrono::milliseconds(500));

    // Helper to compute local midnight offset by dayOffset days from now.
    auto localMidnight = [](int dayOffset) {
        std::time_t nowT = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm tm = *std::localtime(&nowT);
        tm.tm_hour = 0;
        tm.tm_min = 0;
        tm.tm_sec = 0;
        tm.tm_mday += dayOffset;
        tm.tm_isdst = -1;
        return std::chrono::system_clock::from_time_t(std::mktime(&tm));
    };

    // Test special relative times (local midnight of that day)
    auto parse_today = parseRelativeTime("today").value();
    EXPECT_EQ(parse_today, localMidnight(0));

    auto parse_yesterday = parseRelativeTime("yesterday").value();
    EXPECT_EQ(parse_yesterday, localMidnight(-1));

    auto parse_tomorrow = parseRelativeTime("tomorrow").value();
    EXPECT_EQ(parse_tomorrow, localMidnight(1));

    // Test invalid formats
    EXPECT_FALSE(parseRelativeTime("10x ago").has_value());
    EXPECT_FALSE(parseRelativeTime("in s").has_value());
    EXPECT_FALSE(parseRelativeTime("yesterday ").has_value()); // Trailing space
    EXPECT_FALSE(parseRelativeTime("  tomorrow").has_value()); // Leading space
    EXPECT_FALSE(parseRelativeTime("last week").has_value());
}

TEST(UtilsTime, ParseRelativeTimeCaseInsensitiveKeywordsAndUnits) {
    using namespace Utils;

    auto now = std::chrono::system_clock::now();

    auto localMidnight = [](int dayOffset) {
        std::time_t nowT = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm tm = *std::localtime(&nowT);
        tm.tm_hour = 0;
        tm.tm_min = 0;
        tm.tm_sec = 0;
        tm.tm_mday += dayOffset;
        tm.tm_isdst = -1;
        return std::chrono::system_clock::from_time_t(std::mktime(&tm));
    };

    auto today = parseRelativeTime("ToDaY");
    ASSERT_TRUE(today.has_value());
    EXPECT_EQ(*today, localMidnight(0));

    auto yesterday = parseRelativeTime("Yesterday");
    ASSERT_TRUE(yesterday.has_value());
    EXPECT_EQ(*yesterday, localMidnight(-1));

    auto tomorrow = parseRelativeTime("ToMoRrOw");
    ASSERT_TRUE(tomorrow.has_value());
    EXPECT_EQ(*tomorrow, localMidnight(1));

    auto inUpper = parseRelativeTime("IN 10s");
    ASSERT_TRUE(inUpper.has_value());
    EXPECT_GE((inUpper.value() - now).count(), 10);

    auto agoUpper = parseRelativeTime("10s AGO");
    ASSERT_TRUE(agoUpper.has_value());
    EXPECT_LE((agoUpper.value() - now).count(), -10);
}

TEST(UtilsTime, ParseAbsoluteTime) {
    using namespace Utils;

    // Test valid absolute time
    auto tp = parseAbsoluteTime("2023-10-27 10:30:00").value();
    auto expected_tp = createTimePoint(2023, 10, 27, 10, 30, 0);
    EXPECT_EQ(tp, expected_tp);

    // Test invalid format
    EXPECT_FALSE(parseAbsoluteTime("27-10-2023 10:30:00").has_value());
    EXPECT_FALSE(parseAbsoluteTime("2023/10/27 10:30:00").has_value());
    EXPECT_FALSE(parseAbsoluteTime("2023-10-27T10:30:00").has_value()); // ISO format, should be handled by parseISO8601
    EXPECT_FALSE(parseAbsoluteTime("2023-10-27 10:30:00 trailing").has_value()); // Trailing input should be rejected

    // Test invalid date (e.g., Feb 30)
    EXPECT_FALSE(parseAbsoluteTime("2023-02-30 10:00:00").has_value());
}

TEST(UtilsTime, RejectsMissingAndMisplacedDateSeparators) {
    using namespace std::chrono;
    const ScopedTimezone tz("UTC");
    for (const char* text : {"2026-01-0112:34:56", "2026-01-010:00:00", "2026-12- 01",
                             "2026-12- 01 12:34:56", "2026-01-0112:34:56.123", "2026-1-005", "2026-2-29"}) {
        SCOPED_TRACE(text);
        const auto result = Utils::parseTime(text);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, Code::TimestampParsingFailed);
    }
    EXPECT_EQ(Utils::parseTime("2026-1-5"), sys_days{2026y/January/5});
    EXPECT_EQ(Utils::parseTime("2026-1-5  0:00:00"), sys_days{2026y/January/5});
}

TEST(UtilsTime, ParseISO8601) {
    using namespace Utils;

    // Test ISO 8601 with Z (UTC)
    auto tp_utc = parseISO8601("2023-10-27T10:30:00Z").value();
    EXPECT_EQ(parseISO8601("2023-10-27T11:29:00+00:59").value(), tp_utc);
    EXPECT_FALSE(parseISO8601("2023-10-27T11:30:00+00:60"));
    // To properly test UTC, we create a UTC time representation
    std::tm tm_utc = {};
    tm_utc.tm_year = 2023 - 1900;
    tm_utc.tm_mon = 10 - 1;
    tm_utc.tm_mday = 27;
    tm_utc.tm_hour = 10;
    tm_utc.tm_min = 30;
    tm_utc.tm_sec = 0;
    time_t time_utc = timegm(&tm_utc);
    auto expected_tp_utc = std::chrono::system_clock::from_time_t(time_utc);
    EXPECT_EQ(tp_utc, expected_tp_utc);
    
    // Test ISO 8601 without timezone (assumed local)
    auto tp_local = parseISO8601("2023-10-27T10:30:00").value();
    auto expected_tp_local = createTimePoint(2023, 10, 27, 10, 30, 0);
    EXPECT_EQ(tp_local, expected_tp_local);

    // Test ISO 8601 with offset (UTC+X)
    auto tp_offset_plus = parseISO8601("2023-10-27T12:30:00+02:00").value();
    // This is 12:30 in a timezone 2 hours ahead of UTC. So, it's 10:30 UTC.
    EXPECT_EQ(tp_offset_plus, expected_tp_utc);


    // Test ISO 8601 with offset (UTC-X)
    auto tp_offset_minus = parseISO8601("2023-10-27T05:30:00-05:00").value();
    // This is 5:30 in a timezone 5 hours behind UTC. So, it's 10:30 UTC.
    EXPECT_EQ(tp_offset_minus, expected_tp_utc);

    // Test invalid formats
    EXPECT_FALSE(parseISO8601("2023-10-27 10:30:00").has_value()); // Standard format, not ISO
    EXPECT_FALSE(parseISO8601("2023-13-01T10:30:00Z").has_value()); // Invalid month
    EXPECT_FALSE(parseISO8601("2023-10-27T25:30:00Z").has_value()); // Invalid hour
    EXPECT_FALSE(parseISO8601("2023-02-30T10:30:00").has_value()); // Invalid date (local)
    EXPECT_FALSE(parseISO8601("2023-02-30T10:30:00Z").has_value()); // Invalid date (UTC)
    EXPECT_FALSE(parseISO8601("2023-02-30T10:30:00+02:00").has_value()); // Invalid date (offset)
    EXPECT_FALSE(parseISO8601("2023-10-27T10:30:00+24:00").has_value()); // Invalid hours in offset
    EXPECT_FALSE(parseISO8601("2023-10-27T10:30:00-24:00").has_value()); // Invalid hours in offset
    EXPECT_FALSE(parseISO8601("2023-10-27T10:30:00+02:65").has_value()); // Invalid minutes in offset
    EXPECT_FALSE(parseISO8601("2023-10-27T10:30:00+XX:00").has_value()); // Invalid offset hours
}

TEST(UtilsTime, ParseIso8601LegacyApiMatchesExpected) {
    std::tm tm_utc = {};
    tm_utc.tm_year = 2023 - 1900;
    tm_utc.tm_mon = 10 - 1;
    tm_utc.tm_mday = 27;
    tm_utc.tm_hour = 10;
    tm_utc.tm_min = 30;
    tm_utc.tm_sec = 0;
    auto expected_tp_utc = std::chrono::system_clock::from_time_t(timegm(&tm_utc));

    EXPECT_EQ(Utils::parse_iso8601("2023-10-27T10:30:00Z"), expected_tp_utc);
    EXPECT_THROW(Utils::parse_iso8601("2023-10-27 10:30:00"), std::runtime_error);
}

TEST(UtilsTime, ParseTimeSupportsUnixTimestampAndTrimmedInput) {
    auto expected = std::chrono::system_clock::from_time_t(static_cast<time_t>(1700000000));
    auto parsedUnix = Utils::parseTime("1700000000");
    ASSERT_TRUE(parsedUnix.has_value());
    EXPECT_EQ(parsedUnix.value(), expected);

    auto parsedTrimmed = Utils::parseTime("  1700000000  ");
    ASSERT_TRUE(parsedTrimmed.has_value());
    EXPECT_EQ(parsedTrimmed.value(), expected);

    EXPECT_FALSE(Utils::parseTime("1700000000xyz").has_value());
}

TEST(UtilsTime, ParseDayRange) {
    using namespace Utils;
    const ScopedTimezone tz("UTC0");

    // Test with YYYY-MM-DD
    auto range1 = parseDayRange("2023-10-27").value();
    auto start1 = createTimePoint(2023, 10, 27, 0, 0, 0);
    auto end1 = start1 + std::chrono::days(1);
    EXPECT_EQ(range1.first, start1);
    EXPECT_EQ(range1.second, end1);

    // Test with YYYY/MM/DD
    auto range2 = parseDayRange("2023/10/27").value();
    EXPECT_EQ(range2.first, start1);
    EXPECT_EQ(range2.second, end1);

    // Test with MM-DD-YYYY
    auto range3 = parseDayRange("10-27-2023").value();
    EXPECT_EQ(range3.first, start1);
    EXPECT_EQ(range3.second, end1);

    // Test with MM/DD/YYYY
    auto range4 = parseDayRange("10/27/2023").value();
    EXPECT_EQ(range4.first, start1);
    EXPECT_EQ(range4.second, end1);

    // Test invalid formats
    EXPECT_FALSE(parseDayRange("27-10-2023").has_value());
    EXPECT_FALSE(parseDayRange("2023-10-32").has_value());
    EXPECT_FALSE(parseDayRange("2023-13-27").has_value());
    EXPECT_FALSE(parseDayRange("2023-02-30").has_value());

    // Test DST transitions in America/New_York
    {
        ScopedTimezone tz("America/New_York");

        // Spring Forward (2023-03-12): day is 23 hours
        auto start_spring = createTimePoint(2023, 3, 12, 0, 0, 0);
        auto range_spring = parseDayRange("2023-03-12").value();
        EXPECT_EQ(range_spring.first, start_spring);
        EXPECT_EQ(range_spring.second - range_spring.first, std::chrono::hours(23));

        // Fall Back (2023-11-05): day is 25 hours
        auto start_fall = createTimePoint(2023, 11, 5, 0, 0, 0);
        auto range_fall = parseDayRange("2023-11-05").value();
        EXPECT_EQ(range_fall.first, start_fall);
        EXPECT_EQ(range_fall.second - range_fall.first, std::chrono::hours(25));
    }
}

TEST(UtilsTime, FormatTimestamp) {
    auto testTimePoint = createTimePoint(2023, 10, 27, 10, 30, 0);
    std::string format = "%Y-%m-%d %H:%M:%S";
    
    std::string expected_format = "2023-10-27 10:30:00";
    EXPECT_EQ(Utils::formatTimestamp(testTimePoint, format), expected_format);

    // Test thread safety
    int numThreads = 10;
    std::vector<std::string> results(numThreads);
    std::vector<std::thread> threads;
    for (int i = 0; i < numThreads; ++i) {
        threads.emplace_back([&, i, testTimePoint, format, expected_format]() {
            results[i] = Utils::formatTimestamp(testTimePoint, format);
        });
    }

    for (auto& t : threads) {
        t.join();
    }

    // Check that all threads produced the same output
    for (int i = 0; i < numThreads; ++i) {
        EXPECT_EQ(results[i], expected_format);
    }
}

TEST(UtilsTime, TimestampFractionsArePaddedAndTruncated) {
    using namespace std::chrono;
    const ScopedTimezone tz("UTC-3");
    const system_clock::time_point instant{7'999'999ns};
    EXPECT_EQ(Utils::formatTimestamp(instant, "%H:%M:%S.%N %3N %6N"), "03:00:00.007999999 007 007999");
    EXPECT_EQ(Utils::formatTimestamp(instant, "%%N %%3N %%6N %%%N %N"), "%N %3N %6N %007999999 007999999");
    EXPECT_EQ(Utils::formatTimestamp(instant, "%Y-%m-%dT%H:%M:%S.%NZ"), "1970-01-01T00:00:00.007999999Z");
    EXPECT_EQ(Utils::formatTimestamp({}, "%N %3N %6N"), "000000000 000 000000");
}

TEST(UtilsTime, TimestampFractionsBelongToTheContainingSecond) {
    using namespace std::chrono;
    const ScopedTimezone tz("UTC0");
    const auto format = "%Y-%m-%d %H:%M:%S.%N";
    EXPECT_EQ(Utils::formatTimestamp(system_clock::time_point{-500ms}, format), "1969-12-31 23:59:59.500000000");
    EXPECT_EQ(Utils::format_utc(system_clock::time_point{-1ns}, "%S.%N"), "59.999999999");
    EXPECT_EQ(Utils::formatTimestamp(system_clock::time_point::min(), format), "1677-09-21 00:12:43.145224192");
    EXPECT_EQ(Utils::formatTimestamp(system_clock::time_point::max(), format), "2262-04-11 23:47:16.854775807");
}

TEST(UtilsTime, CalendarSecondsFloorFractionsAcrossTheEpoch) {
    using namespace std::chrono;
    const ScopedTimezone tz("UTC");
    const struct {
        system_clock::time_point instant;
        std::string expected;
    } cases[] = {
        {system_clock::time_point::min(), "1677-09-21 00:12:43"},
        {system_clock::time_point{-1s}, "1969-12-31 23:59:59"},
        {system_clock::time_point{-500ms}, "1969-12-31 23:59:59"},
        {system_clock::time_point{}, "1970-01-01 00:00:00"},
        {system_clock::time_point{500ms}, "1970-01-01 00:00:00"},
    };
    for (const auto& [instant, expected] : cases) {
        SCOPED_TRACE(instant.time_since_epoch().count());
        EXPECT_EQ(Utils::formatTimestamp(instant), expected);
        EXPECT_EQ(Utils::format_utc(instant), expected + " UTC");
    }
    std::tm januaryFirst{};
    januaryFirst.tm_mday = 1;
    EXPECT_EQ(Utils::detail::resolveYearlessTime(januaryFirst, system_clock::time_point{-24h - 500ms}),
              sys_days{1969y/January/1});
}

TEST(UtilsTime, LiteralZFormatsRoundTripLocalMidnightInUtc) {
    const ScopedTimezone tz("Asia/Kathmandu");
    const auto midnight = createTimePoint(2026, 1, 1, 0, 0, 0);
    const std::string format = "%Y-%m-%dT%H:%M:%SZ";
    const auto text = Utils::formatTimestamp(midnight, format);
    EXPECT_EQ(text, "2025-12-31T18:15:00Z");
    EXPECT_EQ(Utils::parseTimeWithFormats(text, {format}), midnight);
    EXPECT_EQ(Utils::formatTimestamp(midnight, "%H:%M %%Z"), "18:15 %Z");
    EXPECT_EQ(Utils::formatTimestamp(midnight, "%H:%M %z"), "00:00 +0545");
    EXPECT_TRUE(Utils::formatTimestamp(midnight, "%H:%M %Z").starts_with("00:00 "));
}

TEST(UtilsTime, ParseUtcStrictDateValidation) {
    auto valid_tp = Utils::parse_utc("2023-10-27 10:30:00 UTC");
    std::tm tm_utc = {};
    tm_utc.tm_year = 2023 - 1900;
    tm_utc.tm_mon = 10 - 1;
    tm_utc.tm_mday = 27;
    tm_utc.tm_hour = 10;
    tm_utc.tm_min = 30;
    tm_utc.tm_sec = 0;
    auto expected_tp = std::chrono::system_clock::from_time_t(timegm(&tm_utc));
    EXPECT_EQ(valid_tp, expected_tp);

    EXPECT_THROW(Utils::parse_utc("2023-02-30 10:30:00 UTC"), std::runtime_error);
    EXPECT_THROW(Utils::parse_utc("2023-10-27 10:30:00 UTC trailing"), std::runtime_error);
}

TEST(UtilsTime, ParseUtcRequiresAllFieldsAndLiterals) {
    using namespace std::chrono;
    const ScopedTimezone tz("Asia/Kathmandu");
    const auto day = sys_days{2026y/January/1};
    for (const char* text : {"2026-01-01", "2026-01-01 12", "2026-01-01 12:34",
                             "2026-01-01 12:34:56", "2026-01-01 12:34:56 UT"}) {
        SCOPED_TRACE(text);
        EXPECT_THROW(Utils::parse_utc(text), std::runtime_error);
    }
    EXPECT_THROW(Utils::parse_utc("2026-01-01T12:34:56", "%Y-%m-%dT%H:%M:%SZ"), std::runtime_error);
    EXPECT_EQ(Utils::parse_utc("2026-01-01 12:34:56 UTC  \t"), day + 12h + 34min + 56s);
    EXPECT_EQ(Utils::parse_utc("2026-01-01", "%Y-%m-%d"), day);
    EXPECT_EQ(Utils::parse_utc("2026-01", "%Y-%m"), day);
    EXPECT_EQ(Utils::parse_utc("12:34:56", "%H:%M:%S"), std::chrono::sys_days{} + 12h + 34min + 56s);
}

TEST(UtilsTime, ParseUtcRejectsDatesOutsideTheClockRange) {
    const ScopedTimezone tz("UTC");
    for (const auto* text : {"9999-12-31 23:59:59 UTC", "1600-01-01 00:00:00 UTC"}) {
        SCOPED_TRACE(text);
        try {
            Utils::parse_utc(text);
            FAIL() << "Expected a range error";
        } catch (const std::runtime_error& error) {
            EXPECT_NE(std::string(error.what()).find("out of range"), std::string::npos) << error.what();
        }
    }
}

TEST(UtilsTime, ParseZoneChecksTheAdjustedInstantAgainstTheClockRange) {
    using namespace std::chrono;
    const ScopedTimezone tz("UTC0");
    const auto* utc = locate_zone("UTC");
    for (const auto* text : {"9999-12-31 23:59:59 UTC", "1600-01-01 00:00:00 UTC",
                             "1677-09-21 00:12:43.145224191 UTC", "2262-04-11 23:47:16.854775808 UTC"}) {
        SCOPED_TRACE(text);
        try {
            Utils::parse_zone(text, utc);
            FAIL() << "Expected a range error";
        } catch (const std::runtime_error& error) {
            EXPECT_EQ(error.what(), std::string("Timestamp out of range: ") + text);
        }
    }
    // The local time and the instant both have to be inside the range.
    EXPECT_NO_THROW(Utils::parse_zone("2262-04-10 23:00:00 +0000", utc, "%F %T %z"));
    EXPECT_NO_THROW(Utils::parse_zone("1677-09-22 01:00:00 +00:00", utc, "%F %T %Ez"));
    for (const auto* text : {"2262-04-10 23:00:00 -0100", "2262-04-10 23:00:00 -2500", "1677-09-22 01:00:00 +2500",
                             "2262-04-12 23:00:00 +5000"}) {
        SCOPED_TRACE(text);
        EXPECT_THROW(Utils::parse_zone(text, utc, "%F %T %z"), std::runtime_error);
    }
    EXPECT_THROW(Utils::parse_zone("2262-04-11 23:00:00", locate_zone("America/New_York"), "%F %T"),
                 std::runtime_error);
}

TEST(UtilsTime, ParseZoneKeepsEveryDigitOfAFractionNearBothClockLimits) {
    using namespace std::chrono;
    const ScopedTimezone tz("UTC0");
    const auto* utc = locate_zone("UTC");
    EXPECT_EQ(Utils::parse_zone("1677-09-22 01:02:03.123456789 -0100", utc, "%F %T %z"),
              sys_days{1677y/9/22} + 2h + 2min + 3s + 123456789ns);
    EXPECT_EQ(Utils::parse_zone("2262-04-10 01:02:03.123456789 +01:00", utc, "%F %T %Ez"),
              sys_days{2262y/4/10} + 2min + 3s + 123456789ns);
    EXPECT_EQ(Utils::parse_zone("1969-12-31 23:59:59.5 UTC", utc), system_clock::time_point{-500ms});
}

TEST(UtilsTime, ParseZoneResolvesRepeatedHoursAndRejectsSkippedHours) {
    using namespace std::chrono;
    const ScopedTimezone tz("UTC");
    const auto* zone = locate_zone("America/New_York");
    const auto day = sys_days{2026y/November/1};
    EXPECT_EQ(Utils::parse_zone("2026-11-01 01:30:00 EST", zone), day + 6h + 30min);
    EXPECT_EQ(Utils::parse_zone("2026-11-01 01:30:00.123456789 EST", zone), day + 6h + 30min + 123456789ns);
    EXPECT_EQ(Utils::parse_zone("2026-11-01 01:30:00 EDT", zone), day + 5h + 30min);
    EXPECT_EQ(Utils::parse_zone("2026-11-01 01:30:00", zone, "%Y-%m-%d %H:%M:%S"), day + 5h + 30min);
    EXPECT_THROW(Utils::parse_zone("2026-03-08 02:30:00 EST", zone), std::runtime_error);
    EXPECT_THROW(Utils::parse_zone("2026-03-08 02:30:00", zone, "%Y-%m-%d %H:%M:%S"), std::runtime_error);
}

TEST(UtilsTime, ParseAbsoluteTimeRespectsDstAutoDetection) {
    ScopedTimezone tz("America/New_York");

    auto parsed = Utils::parseAbsoluteTime("2023-07-01 12:00:00");
    ASSERT_TRUE(parsed.has_value());

    auto expected = createTimePoint(2023, 7, 1, 12, 0, 0);
    EXPECT_EQ(parsed.value(), expected);
}

// --- HighResTimer (public C++ API in utils/time.h) ---

// The elapsed* accessors must report the same frozen interval in consistent
// units once the timer is stopped (so the ratios are exact up to rounding).
TEST(HighResTimerTest, ElapsedUnitsAreConsistentWhenStopped) {
    Utils::HighResTimer timer;
    timer.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    timer.stop();

    const double sec = timer.elapsedSeconds();
    const double ms = timer.elapsedMilliseconds();
    const double us = timer.elapsedMicroseconds();
    const double ns = timer.elapsedNanoseconds();

    EXPECT_GT(ms, 0.0);
    EXPECT_NEAR(ms, sec * 1000.0, ms * 1e-6 + 1e-9);
    EXPECT_NEAR(us, ms * 1000.0, us * 1e-6 + 1e-9);
    EXPECT_NEAR(ns, us * 1000.0, ns * 1e-6 + 1e-9);
}

// After stop(), the reported elapsed time must not keep advancing.
TEST(HighResTimerTest, StopFreezesElapsed) {
    Utils::HighResTimer timer;
    timer.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    timer.stop();

    const double first = timer.elapsedSeconds();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const double second = timer.elapsedSeconds();

    EXPECT_DOUBLE_EQ(first, second);
}

// A timer that is still running keeps accumulating time across reads.
TEST(HighResTimerTest, RunningTimerAccumulates) {
    Utils::HighResTimer timer;
    timer.start();
    const double first = timer.elapsedMilliseconds();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const double second = timer.elapsedMilliseconds();

    EXPECT_GE(second, first);
    EXPECT_GT(second, 0.0);
}

TEST(UtilsTime, ParseFractionalSecondsAndCompactOffsets) {
    using namespace Utils;
    ScopedTimezone tz("UTC");

    std::tm tm_utc{};
    tm_utc.tm_year = 2023 - 1900;
    tm_utc.tm_mon = 10 - 1;
    tm_utc.tm_mday = 27;
    tm_utc.tm_hour = 10;
    tm_utc.tm_min = 0;
    tm_utc.tm_sec = 0;
    const auto base = std::chrono::system_clock::from_time_t(portable_timegm(&tm_utc));

    auto msDot = parseTime("2023-10-27T10:00:00.123Z");
    ASSERT_TRUE(msDot.has_value()) << msDot.error().message;
    EXPECT_EQ(*msDot, base + std::chrono::milliseconds(123));

    auto lowerTz = parseTime("2023-10-27t10:00:00.5z");
    ASSERT_TRUE(lowerTz.has_value()) << lowerTz.error().message;
    EXPECT_EQ(*lowerTz, base + std::chrono::milliseconds(500));

    auto nanoFrac = parseTime("2023-10-27T10:00:00.123456789Z");
    ASSERT_TRUE(nanoFrac.has_value()) << nanoFrac.error().message;
    EXPECT_EQ(*nanoFrac, base + std::chrono::duration_cast<std::chrono::system_clock::duration>(
                              std::chrono::nanoseconds(123456789)));

    auto commaLocal = parseTime("2023-10-27 10:00:00,123");
    ASSERT_TRUE(commaLocal.has_value()) << commaLocal.error().message;
    EXPECT_EQ(*commaLocal, base + std::chrono::milliseconds(123));

    auto compactPlus = parseTime("2023-10-27T13:00:00+0300");
    ASSERT_TRUE(compactPlus.has_value()) << compactPlus.error().message;
    EXPECT_EQ(*compactPlus, base);

    auto compactMinus = parseTime("2023-10-27T04:30:00-0530");
    ASSERT_TRUE(compactMinus.has_value()) << compactMinus.error().message;
    EXPECT_EQ(*compactMinus, base);

    auto hourOnlyPlus = parseTime("2023-10-27T13:00:00+03");
    ASSERT_TRUE(hourOnlyPlus.has_value()) << hourOnlyPlus.error().message;
    EXPECT_EQ(*hourOnlyPlus, base);

    auto hourOnlyMinus = parseTime("2023-10-27T05:00:00-05");
    ASSERT_TRUE(hourOnlyMinus.has_value()) << hourOnlyMinus.error().message;
    EXPECT_EQ(*hourOnlyMinus, base);

    // Invalid fractions and offsets
    EXPECT_FALSE(parseTime("2023-10-27T10:00:00.Z").has_value());
    EXPECT_FALSE(parseTime("2023-10-27T10:00:00.1234567890Z").has_value());
    EXPECT_FALSE(parseTime("2023-10-27T10:00:00+25").has_value());
    EXPECT_FALSE(parseTime("2023-02-30T10:00:00.123Z").has_value());
    EXPECT_FALSE(parseTime("2023-13-01T10:00:00Z").has_value());
}

TEST(UtilsTime, ParseUnixEpochsAndMinusOneInstant) {
    using namespace Utils;
    ScopedTimezone tz("UTC");

    // 13-digit millisecond epoch
    auto msEpoch = parseTime("1700000000123");
    ASSERT_TRUE(msEpoch.has_value()) << msEpoch.error().message;
    EXPECT_EQ(*msEpoch, std::chrono::system_clock::time_point(std::chrono::milliseconds(1700000000123LL)));

    // Seconds epochs including 0, -1, 946684800
    auto zeroEpoch = parseTime("0");
    ASSERT_TRUE(zeroEpoch.has_value());
    EXPECT_EQ(*zeroEpoch, std::chrono::system_clock::time_point(std::chrono::seconds(0)));

    auto minusOneEpoch = parseTime("-1");
    ASSERT_TRUE(minusOneEpoch.has_value());
    EXPECT_EQ(*minusOneEpoch, std::chrono::system_clock::time_point(std::chrono::seconds(-1)));

    auto y2kEpoch = parseTime("946684800");
    ASSERT_TRUE(y2kEpoch.has_value());
    EXPECT_EQ(*y2kEpoch, std::chrono::system_clock::time_point(std::chrono::seconds(946684800)));

    // 1969-12-31T23:59:59Z maps to time_t(-1) and must succeed
    const auto minusOneTp = std::chrono::system_clock::from_time_t(static_cast<std::time_t>(-1));
    auto isoMinusOne = parseISO8601("1969-12-31T23:59:59Z");
    ASSERT_TRUE(isoMinusOne.has_value()) << isoMinusOne.error().message;
    EXPECT_EQ(*isoMinusOne, minusOneTp);

    auto absMinusOne = parseAbsoluteTime("1969-12-31 23:59:59");
    ASSERT_TRUE(absMinusOne.has_value()) << absMinusOne.error().message;
    EXPECT_EQ(*absMinusOne, minusOneTp);

    EXPECT_EQ(parse_utc("1969-12-31 23:59:59 UTC"), minusOneTp);
}

TEST(UtilsTime, RelativeTimeAndCheckedShiftRejectOverflow) {
    using namespace Utils;

    auto agoOverflow = parseRelativeTime("200000d ago");
    ASSERT_FALSE(agoOverflow.has_value());
    EXPECT_EQ(agoOverflow.error().code, Code::ConversionError);

    auto inOverflow = parseRelativeTime("in 200000d");
    ASSERT_FALSE(inOverflow.has_value());
    EXPECT_EQ(inOverflow.error().code, Code::ConversionError);

    auto directOverflow = checkedShiftTime(
        std::chrono::system_clock::now(),
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::days(200000)),
        true);
    ASSERT_FALSE(directOverflow.has_value());
    EXPECT_EQ(directOverflow.error().code, Code::ConversionError);
}

TEST(UtilsTime, CliTimeAcceptsDateOnlyAndUnpaddedLocalTimes) {
    const ScopedTimezone tz("UTC-3");
    const auto midnight = std::chrono::sys_days{std::chrono::year{2023}/10/27};
    const auto january = std::chrono::sys_days{std::chrono::year{2023}/1/1};
    EXPECT_EQ(Utils::validateTimestampCliOption("2023-10-27"), midnight - std::chrono::hours(3));
    EXPECT_EQ(Utils::validateTimestampCliOption("2023-1-01 10:00:00"), january + std::chrono::hours(7));
}

TEST(UtilsTime, SignedEpochCountsOnlyDigitsForTheUnit) {
    using namespace std::chrono;
    EXPECT_EQ(Utils::parseTime("-1000000000000"), system_clock::time_point(seconds(-1000000000)));
    EXPECT_EQ(Utils::parseTime("+1000000000000"), system_clock::time_point(seconds(1000000000)));
    EXPECT_EQ(Utils::parseTime("+1"), system_clock::time_point(seconds(1)));
    EXPECT_FALSE(Utils::parseTime("+-1").has_value());
}

TEST(UtilsTime, FractionAndOffsetAreIncludedInClockRangeCheck) {
    using std::chrono::system_clock;
    EXPECT_EQ(Utils::validateTimestampCliOption("1677-09-21T00:12:43.145224192Z"),
              system_clock::time_point::min());
    EXPECT_EQ(Utils::parseISO8601("1677-09-21T01:12:43.145224192+01:00"),
              system_clock::time_point::min());
    const auto tooEarly = Utils::parseISO8601("1677-09-21T00:12:43.145224191Z");
    ASSERT_FALSE(tooEarly.has_value());
    EXPECT_NE(tooEarly.error().message.find("out of range"), std::string::npos);
    EXPECT_EQ(Utils::parseISO8601("2262-04-11T23:47:16.854775807Z"),
              system_clock::time_point::max());
    EXPECT_FALSE(Utils::parseISO8601("2262-04-11T23:47:16.854775808Z").has_value());
}

TEST(UtilsTime, DayRangeRejectsAnUnrepresentableEnd) {
    const ScopedTimezone tz("UTC0");
    const auto result = Utils::parseDayRange("2262-04-11");
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().message.find("out of range"), std::string::npos);
}
