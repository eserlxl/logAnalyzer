// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

// Focused tests for the format-driven and CLI-facing entry points in
// src/utils/time_parser.cpp that had no direct coverage: parseTimeWithFormats
// (custom strptime-style formats, fallback chain, failure, empty-formats
// delegation) and the
// empty-input error paths of parseTime and parseDuration.

#include "gtest/gtest.h"
#include "filter/condition_evaluation.h"
#include "utils/time.h"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <format>
#include <string>
#include <thread>
#include <vector>

namespace {

// Build the time_point parseTimeWithFormats is expected to produce for a broken-
// down local time. Mirrors the code's path (std::mktime with tm_isdst = -1), so
// the comparison holds regardless of the host timezone.
std::chrono::system_clock::time_point localTimePoint(int year, int mon, int day,
                                                      int hour, int min, int sec) {
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = min;
    tm.tm_sec = sec;
    tm.tm_isdst = -1;
    return std::chrono::system_clock::from_time_t(std::mktime(&tm));
}

TEST(TimeParserWithFormats, SingleValidFormatParses) {
    auto result = Utils::parseTimeWithFormats("2023-01-15 13:05:09", {"%Y-%m-%d %H:%M:%S"});
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), localTimePoint(2023, 1, 15, 13, 5, 9));
}

TEST(TimeParserWithFormats, ABlankInAFormatMatchesAnyNumberOfBlanks) {
    using namespace std::chrono;
    setenv("TZ", "UTC", 1);
    tzset();
    const auto noon = sys_days{2026y/December/5} + 12h;
    EXPECT_EQ(Utils::parseTimeWithFormats("Dec  5 12:00:00 2026", {"%b %d %H:%M:%S %Y"}), noon);
    EXPECT_EQ(Utils::parseTimeWithFormats("2026-12-5 \t12:00:00", {"%Y-%m-%d %H:%M:%S"}), noon);
    EXPECT_EQ(Utils::parseTimeWithFormats("2026-12-05 12:00:00+03:00", {"%Y-%m-%d %H:%M:%S %z"}), noon - 3h);
}

TEST(TimeParserWithFormats, FractionBeforeAmOrPmAndAnOffset) {
    const std::vector<std::string> formats{"%Y-%m-%d %I:%M:%S %p %z"};
    for (const auto& [text, expected] : {std::pair{"2026-01-01 02:30:00.123 PM +03:00", "2026-01-01T11:30:00.123Z"},
                                         std::pair{"2026-01-01 12:00:00,5 AM +0000", "2026-01-01T00:00:00.5Z"}}) {
        const auto parsed = Utils::parseTimeWithFormats(text, formats);
        ASSERT_TRUE(parsed) << text;
        EXPECT_EQ(parsed, Utils::parseTime(expected)) << text;
    }
    EXPECT_FALSE(Utils::parseTimeWithFormats("2026-01-01 14:30:00.123 PM +03:00", formats));
}

TEST(TimeParserWithFormats, FullDateSpecifierReadsYearMonthAndDay) {
    const auto time = Utils::parseTime("2026-01-15 12:34:56").value();
    EXPECT_EQ(Utils::parseTimeWithFormats("[2026-01-15 12:34:56]", {"[%F %T]"}), time);
    EXPECT_EQ(Utils::parseTimeWithFormats("12:34:56.5 on 2026-01-15", {"%T on %F"}), time + std::chrono::milliseconds(500));
    EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-15_12-34-56.5", {"%F_%H-%M-%S"}), time + std::chrono::milliseconds(500));
    EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-15 12:34:56 UTC", {"%F %T %Z"}), Utils::parseTime("2026-01-15T12:34:56Z").value());
    EXPECT_EQ(Utils::parseTimeWithFormats("%F 2026-01-15 2026-01-15", {"%%F %F %F"}), Utils::parseTime("2026-01-15").value());
    EXPECT_FALSE(Utils::parseTimeWithFormats("2026-02-30", {"%F"}));
    EXPECT_FALSE(Utils::parseTimeWithFormats("%Y-01-15", {"%EF"}));
}

TEST(TimeParserWithFormats, TwoDigitYearsCanTouchOtherDigits) {
    const auto hdfs = Utils::parseTime("2008-11-09 20:35:18").value();
    EXPECT_EQ(Utils::parseTimeWithFormats("081109 203518", {"%y%m%d %H%M%S"}), hdfs);
    EXPECT_EQ(Utils::parseTimeWithFormats("081109 203518.5", {"%y%m%d %H%M%S"}), hdfs + std::chrono::milliseconds(500));
    EXPECT_EQ(Utils::parseTimeWithFormats("08:35:18 PM 081109", {"%I:%M:%S %p %y%m%d"}), hdfs);
    EXPECT_EQ(Utils::parseTimeWithFormats("081109 203518 +0000", {"%y%m%d %H%M%S %z"}), Utils::parseTime("2008-11-09T20:35:18Z").value());
    EXPECT_EQ(Utils::parseTimeWithFormats("680101", {"%y%m%d"}), Utils::parseTime("2068-01-01").value());
    EXPECT_EQ(Utils::parseTimeWithFormats("690101", {"%y%m%d"}), Utils::parseTime("1969-01-01").value());
    for (const auto* text : {"8", "8x1109", "x81109", "0811091", "08110", "08 1109"}) {
        EXPECT_FALSE(Utils::parseTimeWithFormats(text, {"%y%m%d"})) << text;
    }
}

TEST(TimeParserWithFormats, DayOfTheYearGivesTheDateWithOrWithoutATouchingYear) {
    const auto march = Utils::parseTime("2026-03-01 12:00:00").value();
    EXPECT_EQ(Utils::parseTimeWithFormats("26060 12:00:00", {"%y%j %H:%M:%S"}), march);
    EXPECT_EQ(Utils::parseTimeWithFormats("26060 12:00:00.5", {"%y%j %H:%M:%S"}), march + std::chrono::milliseconds(500));
    EXPECT_EQ(Utils::parseTimeWithFormats("060 26 12:00:00", {"%j %y %H:%M:%S"}), march);
    EXPECT_EQ(Utils::parseTimeWithFormats("2026060 12:00:00", {"%Y%j %H:%M:%S"}), march);
    EXPECT_EQ(Utils::parseTimeWithFormats("24366", {"%y%j"}), Utils::parseTime("2024-12-31").value());
    EXPECT_EQ(Utils::parseTimeWithFormats("060", {"%j"}), Utils::parseTime("1970-03-01").value());
    EXPECT_FALSE(Utils::parseTimeWithFormats("26366", {"%y%j"}));
    EXPECT_FALSE(Utils::parseTimeWithFormats("26000", {"%y%j"}));
}

TEST(TimeParserWithFormats, YearlessDatesUseLocalYearAndAllowOneDayAhead) {
    using namespace std::chrono;
    setenv("TZ", "UTC-3", 1);
    tzset();
    const auto now = sys_days{2025y/December/31} + 22h;
    std::tm tm{};
    tm.tm_mon = 11;
    tm.tm_mday = 26;
    tm.tm_hour = 12;
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, now), sys_days{2025y/December/26} + 9h);

    tm.tm_mon = 0;
    tm.tm_mday = 2;
    tm.tm_hour = 1;
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, now), sys_days{2026y/January/1} + 22h);
    tm.tm_sec = 1;
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, now), sys_days{2025y/January/1} + 22h + 1s);
}

TEST(TimeParserWithFormats, YearlessTimeKeepsItsZone) {
    using namespace std::chrono;
    setenv("TZ", "UTC-3", 1);
    tzset();
    for (const auto& [text, format] : {std::pair{"Jan 10 10:00:00 UTC", "%b %d %H:%M:%S %Z"},
                                       std::pair{"Jan 10 10:00:00Z", "%b %d %H:%M:%SZ"},
                                       std::pair{"Jan 10 12:00:00 +0200", "%b %d %H:%M:%S %z"}}) {
        const auto time = Utils::parseTimeWithFormats(text, {format});
        ASSERT_TRUE(time) << text;
        EXPECT_EQ(*time - floor<days>(*time), 10h) << text;
    }
}

TEST(TimeParserWithFormats, YearlessTimeCanBelongToTheNextYearOnNewYearsEve) {
    using namespace std::chrono;
    setenv("TZ", "UTC", 1);
    tzset();
    std::tm tm{};
    tm.tm_mday = 1;
    tm.tm_hour = 1;
    const auto newYear = sys_days{2027y/January/1};
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, newYear - 1h), newYear + 1h);
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, newYear - 24h), sys_days{2026y/January/1} + 1h);

    // The zone of the text decides, not the local one.
    setenv("TZ", "America/Los_Angeles", 1);
    tzset();
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, newYear - 22h, 0min), newYear + 1h);
    setenv("TZ", "Pacific/Pago_Pago", 1);
    tzset();
    tm.tm_hour = 0;
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, newYear - 13h - 30min, 14h), newYear - 14h);
    // One day ahead is still the old year in UTC and the new one in the text.
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, newYear - 35h, 14h), newYear - 14h);
}

TEST(TimeParserWithFormats, YearlessLeapDayUsesMostRecentValidYear) {
    using namespace std::chrono;
    setenv("TZ", "UTC", 1);
    tzset();
    std::tm tm{};
    tm.tm_mon = 1;
    tm.tm_mday = 29;
    tm.tm_hour = 12;
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, sys_days{2026y/March/1}),
              sys_days{2024y/February/29} + 12h);
    EXPECT_EQ(Utils::detail::resolveYearlessTime(tm, sys_days{2104y/January/1}),
              sys_days{2096y/February/29} + 12h);
    EXPECT_TRUE(Utils::parseTimeWithFormats("Feb 29 12:00:00", {"%b %d %H:%M:%S"}));
    EXPECT_FALSE(Utils::parseTimeWithFormats("Feb 30 12:00:00", {"%b %d %H:%M:%S"}));
}

TEST(TimeParserWithFormats, ZoneNameSelectsUtcAndPreservesFractions) {
    using namespace std::chrono;
    const auto day = sys_days{2026y/January/1};
    const std::vector<std::string> formats{"%Y-%m-%d %H:%M:%S %Z"};
    for (const char* zone : {"Asia/Kathmandu", "America/Los_Angeles"}) {
        SCOPED_TRACE(zone);
        setenv("TZ", zone, 1);
        tzset();
        EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-01 00:00:00.123 UTC", formats), day + 123ms);
        EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-01 00:00:00.123 GMT", formats), day + 123ms);
        EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-01 00:00:00 UTC  ", formats), day);
        EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-01 00:00:00 %Z", {"%Y-%m-%d %H:%M:%S %%Z"}), day);
        EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-01 00:00:00Z", {"%Y-%m-%d %H:%M:%SZ"}), day);
        EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-01 03:00:00 +0300", {"%Y-%m-%d %H:%M:%S %z"}), day);
        EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-01 00:00:00 +0000 UTC", {"%Y-%m-%d %H:%M:%S %z %Z"}), day);
        // The program date and some loggers write the name before the year.
        for (const std::string name : {"UTC", "GMT"}) {
            EXPECT_EQ(Utils::parseTimeWithFormats("Thu Jan  1 00:00:00 " + name + " 2026", {"%a %b %d %H:%M:%S %Z %Y"}), day);
            EXPECT_EQ(Utils::parseTimeWithFormats("[2026-01-01 00:00:00.123 " + name + "]", {"[%Y-%m-%d %H:%M:%S %Z]"}), day + 123ms);
            EXPECT_EQ(Utils::parseTimeWithFormats("UTC 2026-01-01 00:00:00.123 " + name, {"UTC %Y-%m-%d %H:%M:%S %Z"}), day + 123ms);
            EXPECT_EQ(Utils::parseTimeWithFormats("Thu Jan  1 00:00:00 " + name + " 2026 (UTC)", {"%a %b %d %H:%M:%S %Z %Y (UTC)"}), day);
            EXPECT_EQ(Utils::parseTimeWithFormats(name + " 2026-01-01 00:00:00 GMT", {"%Z %Y-%m-%d %H:%M:%S %EZ"}), day);
            EXPECT_EQ(Utils::parseTimeWithFormats(name + " 2026-01-01T00:00:00Z", {"%Z %Y-%m-%dT%H:%M:%SZ"}), day);
        }
    }
}

TEST(TimeParserWithFormats, InvalidZoneNamesKeepTheInputAndAllowLaterFormats) {
    using namespace std::chrono;
    setenv("TZ", "UTC-3", 1);
    tzset();
    const std::string format = "%Y-%m-%d %H:%M:%S %Z";
    const std::string midnight = "2026-01-01 00:00:00.123";
    for (const char* suffix : {" CET", " utc x", " GMTx", " XUTC", ""}) {
        const auto text = midnight + suffix;
        SCOPED_TRACE(text);
        const auto result = Utils::parseTimeWithFormats(text, {format});
        ASSERT_FALSE(result);
        EXPECT_TRUE(result.error().message.contains(text)) << result.error().message;
        // Only a time without any name says that the name is missing.
        EXPECT_EQ(result.error().code == Code::ConversionError, text == midnight);
    }
    EXPECT_EQ(Utils::parseTimeWithFormats(midnight, {format}).error().message, "Missing UTC or GMT in timestamp: " + midnight);
    EXPECT_EQ(Utils::parseTimeWithFormats(midnight, {format, "%Y-%m-%d %H:%M:%S"}),
              sys_days{2026y/January/1} - 3h + 123ms);
    EXPECT_FALSE(Utils::parseTimeWithFormats("2026-01-01 00:00:00 +0000 CET", {"%Y-%m-%d %H:%M:%S %z %Z"}));
    for (const char* text : {"Thu Jan  1 00:00:00 CET 2026", "Thu Jan  1 00:00:00 2026"}) {
        EXPECT_FALSE(Utils::parseTimeWithFormats(text, {"%a %b %d %H:%M:%S %Z %Y"})) << text;
    }
    EXPECT_EQ(Utils::parseTimeWithFormats("Thu Jan  1 03:00:00 CET 2026", {"%a %b %d %H:%M:%S CET %Y"}), sys_days{2026y/January/1});
    for (const auto& [text, zoneFormat] : {std::pair{"UTC 2026-01-01 00:00:00 CET", "%Z %Y-%m-%d %H:%M:%S %Z"},
                                           std::pair{"CET 2026-01-01T00:00:00Z", "%Z %Y-%m-%dT%H:%M:%SZ"},
                                           std::pair{"UTC 2026-01-01 00:00:00 utc", "UTC %Y-%m-%d %H:%M:%S %Z"},
                                           std::pair{"UTC 2026-01-01 00:00:00 00TC", "UTC %Y-%m-%d %H:%M:%S %EZ"}}) {
        EXPECT_FALSE(Utils::parseTimeWithFormats(text, {zoneFormat})) << text;
    }
    EXPECT_EQ(Utils::parseTimeWithFormats("UTC " + midnight, {"UTC " + format}).error().message,
              "Missing UTC or GMT in timestamp: UTC " + midnight);
}

TEST(TimeParserWithFormats, NumericOffsetsOverrideLocalZoneAndRequireCompleteInput) {
    using namespace std::chrono;
    setenv("TZ", "UTC-8", 1);
    tzset();
    const auto day = sys_days{2026y/December/26};
    const std::vector<std::string> formats{"%d/%b/%Y:%H:%M:%S %z"};
    EXPECT_EQ(Utils::parseTimeWithFormats("26/Dec/2026:12:00:00 +0300", formats), day + 9h);
    EXPECT_EQ(Utils::parseTimeWithFormats("26/Dec/2026:12:00:00 +03:00", formats), day + 9h);
    EXPECT_EQ(Utils::parseTimeWithFormats("26/Dec/2026:12:00:00 -0530", formats), day + 17h + 30min);
    EXPECT_FALSE(Utils::parseTimeWithFormats("26/Dec/2026:12:00:00 +0300 junk", formats));
    EXPECT_FALSE(Utils::parseTimeWithFormats("26/Dec/2026:12:00:00 +2400", formats));
    EXPECT_FALSE(Utils::parseTimeWithFormats("29/Feb/2026:12:00:00 +0300", formats));
    const auto overflow = Utils::parseTimeWithFormats("31/Dec/9999:23:59:59 +0000", formats);
    ASSERT_FALSE(overflow);
    EXPECT_EQ(overflow.error().code, Code::ConversionError);
}

TEST(TimeParserWithFormats, NumericOffsetsRequireASignAndValidHourAndMinuteFields) {
    using namespace std::chrono;
    setenv("TZ", "UTC-8", 1);
    tzset();
    const auto day = sys_days{2026y/December/26};
    const auto noon = day + 12h;
    const std::string prefix = "26/Dec/2026:12:00:00 ";
    const std::vector<std::string> formats{"%d/%b/%Y:%H:%M:%S %z"};
    for (const auto* offset : {"+0399", "+03:60", "0300", "03:00", "+3:00", "+03:5", "+24", "-2360"}) {
        SCOPED_TRACE(offset);
        const auto result = Utils::parseTimeWithFormats(prefix + offset, formats);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, Code::TimestampParsingFailed);
    }
    EXPECT_FALSE(Utils::parseTimeWithFormats("+03:60 2026-12-26 12:00:00.25", {"%Ez %F %T"}));
    EXPECT_FALSE(Utils::parseTimeWithFormats("12:00:00 0300", {"%T %z"}));
    EXPECT_EQ(Utils::parseTimeWithFormats(prefix + "+03", formats), noon - 3h);
    EXPECT_EQ(Utils::parseTimeWithFormats(prefix + "-0000", formats), noon);
    EXPECT_EQ(Utils::parseTimeWithFormats(prefix + "-00:30", formats), noon + 30min);
    EXPECT_EQ(Utils::parseTimeWithFormats("+23:59 2026-12-26 12:00:00.25", {"%Ez %F %T"}),
              noon - 23h - 59min + 250ms);
    EXPECT_EQ(Utils::parseTimeWithFormats("2026-12-26 -0530 12:00:00", {"%F %z %T"}), noon + 5h + 30min);
}

TEST(TimeParserWithFormats, OffsetsCombineWithMissingDatesAndEscapedSpecifiers) {
    using namespace std::chrono;
    setenv("TZ", "UTC", 1);
    tzset();
    EXPECT_EQ(Utils::parseTimeWithFormats("12:34:56 +03:00", {"%H:%M:%S %z"}),
              sys_seconds{} + 9h + 34min + 56s);
    EXPECT_EQ(Utils::parseTimeWithFormats("%z 26/Dec/1970 +03:00", {"%%z %d/%b/%Y %z"}),
              sys_days{1970y/December/26} - 3h);
    EXPECT_EQ(Utils::parseTimeWithFormats("26/Dec/70 -05:30", {"%d/%b/%y %Ez"}),
              sys_days{1970y/December/26} + 5h + 30min);
    const auto leap = Utils::parseTimeWithFormats("Feb 29 12:00:00 +03:00", {"%b %d %H:%M:%S %z"});
    ASSERT_TRUE(leap);
    EXPECT_EQ(Utils::format_utc(*leap, "%m-%d %H:%M:%S"), "02-29 09:00:00");
}

TEST(TimeParserWithFormats, FallsBackThroughFormatsUntilOneMatches) {
    // The first format cannot parse a date-only string; the second can.
    auto result = Utils::parseTimeWithFormats("2023-06-20", {"%H:%M:%S", "%Y-%m-%d"});
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), localTimePoint(2023, 6, 20, 0, 0, 0));
}

TEST(TimeParserWithFormats, ApacheSecondsAcceptFractionsBeforeTheYear) {
    using namespace std::chrono;
    setenv("TZ", "UTC", 1);
    tzset();
    const auto base = sys_days{2026y/December/6} + 10h + 3min;
    const std::vector<std::string> formats{"%a %b %d %H:%M:%S %Y"};
    EXPECT_EQ(Utils::parseTimeWithFormats("Sun Dec 06 10:03:00.123456 2026", formats), base + 123456us);
    EXPECT_EQ(Utils::parseTimeWithFormats("Sun Dec 06 10:03:00 2026", formats), base);
    EXPECT_EQ(Utils::parseTimeWithFormats("Sun Dec 06 10:03:00,5 2026", formats), base + 500ms);
    EXPECT_EQ(Utils::parseTimeWithFormats("Sun Dec 06 10:03:00.000000001 2026", formats), base + 1ns);
    EXPECT_EQ(Utils::parseTimeWithFormats("Sun Dec 06 10:03:00.123 2026", {"%a %b %d %H:%M:%S.123 %Y"}), base);
    for (const char* text : {"Sun Dec 06 10:03:00. 2026", "Sun Dec 06 10:03:00.1234567890 2026",
                             "Sun Dec 06 10:03:00.123456", "Sun Dec 06 10:03:00.123456 2026 junk",
                             "Sun Dec 06 10:03:00 .123456 2026", "Sun Dec 06 10:03:00 2026.123456"}) {
        SCOPED_TRACE(text);
        EXPECT_FALSE(Utils::parseTimeWithFormats(text, formats));
    }
    EXPECT_FALSE(Utils::parseTimeWithFormats("2026-12-06 %S.5", {"%Y-%m-%d %%S"}));
}

TEST(TimeParserWithFormats, FractionsPreserveOffsetsAndClockLimits) {
    using namespace std::chrono;
    setenv("TZ", "Asia/Kathmandu", 1);
    tzset();
    const auto base = sys_days{2026y/December/6} + 10h + 3min;
    EXPECT_EQ(Utils::parseTimeWithFormats("06.12.2026 10:03:00.25", {"%d.%m.%Y %H:%M:%S"}),
              base - 5h - 45min + 250ms);
    EXPECT_EQ(Utils::parseTimeWithFormats("06/Dec/2026:12:03:00.25 +02:00", {"%d/%b/%Y:%H:%M:%S %z"}),
              base + 250ms);
    EXPECT_EQ(Utils::parseTimeWithFormats("+02:00 06/Dec/2026 12:03:00.25", {"%z %d/%b/%Y %T"}),
              base + 250ms);
    // Blanks around a time do not count.
    EXPECT_EQ(Utils::parseTimeWithFormats(" 06/Dec/2026:12:03:00 +02:00 ", {"%d/%b/%Y:%H:%M:%S %z"}), base);
    EXPECT_EQ(Utils::parseTimeWithFormats("\t06/Dec/2026:12:03:00.25 +02:00 ", {"%d/%b/%Y:%H:%M:%S %z"}), base + 250ms);
    EXPECT_EQ(Utils::parseTimeWithFormats(" 06/Dec/2026 +02:00 12:03:00.25", {"%d/%b/%Y %z %T"}), base + 250ms);
    const std::vector<std::string> formats{"%d/%m/%Y %H:%M:%SZ"};
    EXPECT_EQ(Utils::parseTimeWithFormats("21/09/1677 00:12:43.145224192Z", formats), system_clock::time_point::min());
    const auto overflow = Utils::parseTimeWithFormats("11/04/2262 23:47:16.854775808Z", formats);
    ASSERT_FALSE(overflow);
    EXPECT_EQ(overflow.error().code, Code::ConversionError);
    EXPECT_FALSE(Utils::parseTimeWithFormats("06/12/2026 10:03:00.123", formats));
}

TEST(TimeParserWithFormats, UsesFirstRepresentableDateAndKeepsRangeErrors) {
    using namespace std::chrono;
    setenv("TZ", "UTC", 1);
    tzset();
    const auto christmas = sys_days{2026y/December/25};
    for (const auto& formats : {std::vector<std::string>{"%Y-%m-%d", "%y-%m-%d"},
                                std::vector<std::string>{"%y-%m-%d", "%Y-%m-%d"}}) {
        SCOPED_TRACE(formats.front());
        EXPECT_EQ(Utils::parseTimeWithFormats("26-12-25", formats), christmas);
        EXPECT_EQ(Utils::parseTimeWithFormats("2026-12-25", formats), christmas);
        const auto invalid = Utils::parseTimeWithFormats("9999-12-31", formats);
        ASSERT_FALSE(invalid);
        EXPECT_EQ(invalid.error().code, Code::ConversionError);
        EXPECT_TRUE(invalid.error().message.contains("out of range"));
    }
    EXPECT_EQ(Utils::parseTimeWithFormats("26-12-25 +0200", {"%Y-%m-%d %z", "%y-%m-%d %z"}), christmas - 2h);
    EXPECT_EQ(Utils::parseTimeWithFormats("2026-01-02", {"%Y-%d-%m", "%Y-%m-%d"}), sys_days{2026y/February/1});
}

TEST(TimeParserWithFormats, OnlyMismatchedFormatsAllowUnixFallback) {
    using namespace std::chrono;
    setenv("TZ", "America/New_York", 1);
    tzset();
    const std::string format = "%Y%m%d%H";
    for (const char* text : {"2026030802", "2026022910", "1701022900"}) {
        SCOPED_TRACE(text);
        const auto result = Utils::parseMappedTime(text, {format, "%F"});
        ASSERT_FALSE(result);
        EXPECT_TRUE(result.error().message.contains(text));
        EXPECT_TRUE(result.error().message.contains(format));
    }
    EXPECT_EQ(Utils::parseMappedTime("2026030802", {format, "%Y%d%m%H"}), sys_days{2026y/August/3} + 6h);
    EXPECT_EQ(Utils::parseMappedTime("1700000000", {format, "%F"}), sys_seconds{1700000000s});
    EXPECT_EQ(Utils::parseMappedTime("1701022900", {format, "%s"}), sys_seconds{1701022900s});
    EXPECT_EQ(Utils::parseMappedTime("1701022900", {"%s", format}), sys_seconds{1701022900s});
    EXPECT_FALSE(Utils::parseMappedTime("2026366", {"%Y%j"}));
    EXPECT_EQ(Utils::parseMappedTime("2024366", {"%Y%j"}), sys_days{2024y/December/31} + 5h);
    EXPECT_EQ(Utils::parseMappedTime("2026366", {"%Y%j", "%s"}), sys_seconds{2026366s});
    EXPECT_EQ(Utils::parseMappedTime("2026366", {"%Y%jX"}), sys_seconds{2026366s});
}

TEST(TimeParserWithFormats, UnixSecondsRespectFormatOrderAndSign) {
    using namespace std::chrono;
    setenv("TZ", "UTC-3", 1);
    tzset();
    EXPECT_EQ(Utils::parseTimeWithFormats("20260102", {"%s", "%Y%m%d"}), sys_seconds{20260102s});
    EXPECT_EQ(Utils::parseTimeWithFormats("20260102", {"%Y%m%d", "%s"}), sys_days{2026y/January/2} - 3h);
    EXPECT_EQ(Utils::parseMappedTime("20260102", {"%s", "%Y%m%d"}), sys_seconds{20260102s});
    EXPECT_EQ(Utils::parseMappedTime("20260102", {"%Y%m%d", "%s"}), sys_days{2026y/January/2} - 3h);
    EXPECT_EQ(Utils::parseTimeWithFormats(" -1 ", {"%s"}), sys_seconds{-1s});
    EXPECT_EQ(Utils::parseTimeWithFormats("+1", {"%s"}), sys_seconds{1s});
    EXPECT_EQ(Utils::parseTimeWithFormats("-0.5", {"%s"}), sys_seconds{} - 500ms);
    EXPECT_EQ(Utils::parseTimeWithFormats("0001701022900", {"%s"}), sys_seconds{1701022900s});
    EXPECT_EQ(Utils::parseMappedTime("1701022900123", {"%s"}), sys_seconds{1701022900s} + 123ms);
    const auto overflow = Utils::parseTimeWithFormats("1701022900123", {"%s"});
    ASSERT_FALSE(overflow);
    EXPECT_EQ(overflow.error().code, Code::ConversionError);
    EXPECT_FALSE(Utils::parseTimeWithFormats("12s", {"%s"}));
    EXPECT_FALSE(Utils::parseTimeWithFormats("+-1", {"%s"}));
    EXPECT_FALSE(Utils::parseTimeWithFormats("1,5", {"%s"}));
}

TEST(TimeParserWithFormats, RepeatedHourUsesEarlierInstantAfterEitherSideOfTransition) {
    using namespace std::chrono;
    setenv("TZ", "Europe/Berlin", 1);
    tzset();
    const auto first = sys_days{2026y/October/25};
    for (const char* neighbor : {"2026-10-25 01:59:59", "2026-10-25 03:00:00"}) {
        SCOPED_TRACE(neighbor);
        ASSERT_TRUE(Utils::parseTime(neighbor));
        EXPECT_EQ(Utils::parseTime("2026-10-25 02:00:00"), first);
        ASSERT_TRUE(Utils::parseTime(neighbor));
        EXPECT_EQ(Utils::parseTimeWithFormats("25/Oct/2026 02:30", {"%d/%b/%Y %H:%M"}), first + 30min);
    }
    EXPECT_EQ(Utils::parseTime("2026-10-25T02:00:00+02:00"), first);
    EXPECT_EQ(Utils::parseTime("2026-10-25T02:00:00+01:00"), first + 1h);
    EXPECT_EQ(Utils::parseTime("2026-10-25 03:00:00"), first + 2h);
    EXPECT_FALSE(Utils::parseTime("2026-03-29 02:30:00"));
    EXPECT_FALSE(Utils::parseTimeWithFormats("29/Mar/2026 02:30", {"%d/%b/%Y %H:%M"}));
}

TEST(TimeParserWithFormats, TimesOfOneMinuteGetTheInstantsOfSingleTimes) {
    // This thread can reuse the minute of the time before. A new thread has none.
    const auto alone = [](const std::string& text) {
        std::optional<ErrorCode::Result<std::chrono::system_clock::time_point>> result;
        std::thread([&] { result = Utils::parseTime(text); }).join();
        return *result;
    };
    for (const auto& [zone, day] : {std::pair{"Europe/Berlin", "2026-03-29"}, std::pair{"Europe/Berlin", "2026-10-25"},
                                    std::pair{"Australia/Lord_Howe", "2026-04-05"}, std::pair{"Africa/Monrovia", "1972-01-07"}}) {
        setenv("TZ", zone, 1);
        tzset();
        for (int minute = 0; minute < 4 * 60; ++minute) {
            for (const char* rest : {"40", "10", "60", "40Z", "10Z"}) {
                const auto text = std::format("{}T{:02}:{:02}:{}", day, minute / 60, minute % 60, rest);
                const auto together = Utils::parseTime(text);
                const auto single = alone(text);
                ASSERT_EQ(together.has_value(), single.has_value()) << zone << ' ' << text;
                if (single) ASSERT_EQ(*together, *single) << zone << ' ' << text;
            }
        }
    }
    unsetenv("TZ");
    tzset();
    EXPECT_FALSE(alone("1900-01-00T00:00:00")); // All its fields are zero, as in a thread that has read no time yet.
    const std::string noon = "2026-12-30T12:00:00";
    EXPECT_TRUE(Utils::parseTime(noon));
    EXPECT_EQ(Utils::parseTime(noon + "Z"), std::chrono::sys_days{std::chrono::December / 30 / 2026} + std::chrono::hours(12));
}

TEST(TimeParserWithFormats, RepeatedHalfHourUsesEarlierInstant) {
    using namespace std::chrono;
    setenv("TZ", "Australia/Lord_Howe", 1);
    tzset();
    const auto day = sys_days{2026y/April/4};
    EXPECT_EQ(Utils::parseTime("2026-04-05 02:00:00"), day + 15h + 30min);
    EXPECT_EQ(Utils::parseTime("2026-04-05 01:45:00"), day + 14h + 45min);
}

TEST(TimeParserWithFormats, RepeatedHourWithoutDaylightSavingUsesEarlierInstant) {
    using namespace std::chrono;
    // Almaty went from +06 to +05 on 1 March 2024, both of them standard time.
    setenv("TZ", "Asia/Almaty", 1);
    tzset();
    const sys_seconds noon = sys_days{2024y/February/29} + 12h;
    // mktime starts from the offset of its last answer, so ask after a time on either side.
    for (const auto& [last, instant] : {std::pair{"2024-02-29 22:59:59", noon + 4h + 59min + 59s},
                                        std::pair{"2024-03-01 00:00:00", noon + 7h}}) {
        EXPECT_EQ(Utils::parseTime(last), instant);
        EXPECT_EQ(Utils::parseTime("2024-02-29 23:30:00"), noon + 5h + 30min) << last;
        EXPECT_EQ(Utils::parseTime(last), instant);
        EXPECT_EQ(Utils::parseTimeWithFormats("29/Feb/2024 23:30", {"%d/%b/%Y %H:%M"}), noon + 5h + 30min) << last;
    }
}

TEST(TimeParserWithFormats, YesterdayStartsAtTheEarlierOfTwoMidnights) {
    using namespace std::chrono;
    const auto today = floor<days>(system_clock::now());
    const auto yesterday = today - days{1};
    const auto dayOfYear = (yesterday - sys_days{year_month_day{yesterday}.year()/January/1}).count();
    // Yesterday the clocks of this zone went back from 01:00 to 00:00, which is midnight in UTC.
    setenv("TZ", std::format("XST0XDT,{}/0,{}/1", (dayOfYear + 200) % 365, dayOfYear).c_str(), 1);
    tzset();
    // mktime starts from the offset of its last answer, which is the later one here.
    EXPECT_EQ(Utils::parseTime(std::format("{:%F} 12:00:00", today)), today + 12h);
    EXPECT_EQ(Utils::parseRelativeTime("yesterday"), yesterday - 1h);
    EXPECT_EQ(Utils::parseTime(std::format("{:%F}", yesterday)), yesterday - 1h);
    EXPECT_EQ(Utils::parseRelativeTime("today"), today);
    // In this zone a day of another year can have two midnights as well, which later tests do not expect.
    setenv("TZ", "UTC0", 1);
    tzset();
}

TEST(TimeParserWithFormats, SkippedMidnightIsValidOnlyForADate) {
    using namespace std::chrono;
    setenv("TZ", "Africa/Cairo", 1);
    tzset();
    const auto first = sys_days{2026y/April/23} + 22h;
    EXPECT_EQ(Utils::parseTime("2026-04-24"), first);
    EXPECT_EQ(Utils::parseTimeWithFormats("24/Apr/2026", {"%d/%b/%Y"}), first);
    EXPECT_EQ(Utils::parseTimeWithFormats("2026-04-24 %H", {"%Y-%m-%d %%H"}), first);
    EXPECT_FALSE(Utils::parseTime("2026-04-24 00:00:00"));
    EXPECT_FALSE(Utils::parseTimeWithFormats("24/Apr/2026 00:30", {"%d/%b/%Y %H:%M"}));
    EXPECT_FALSE(Utils::parseTimeWithFormats("2026-04-31", {"%Y-%m-%d"}));

    auto condition = filter::FilterCondition::createDatetime(
        LogEntryField::TIMESTAMP, filter::FilterOperator::EQUALS, "2026-04-24", "%Y-%m-%d");
    ASSERT_TRUE(condition);
    LogEntry entry;
    entry.timestamp = first;
    EXPECT_EQ(filter::evaluateCondition(*condition, entry), true);
    entry.timestamp = first - 1s;
    EXPECT_EQ(filter::evaluateCondition(*condition, entry), false);

    // Here the standard time changed at midnight. The time read before must not matter.
    setenv("TZ", "America/Rio_Branco", 1);
    tzset();
    for (const auto* before : {"2008-01-01", "2008-07-01"}) {
        EXPECT_TRUE(Utils::parseTime(before));
        EXPECT_EQ(Utils::parseTime("2008-06-24"), sys_days{2008y/June/24} + 5h) << before;
    }
    EXPECT_FALSE(Utils::parseTime("2008-06-24 00:30:00"));
}

TEST(TimeParserWithFormats, FindsTimesBetweenTwoCloseClockChanges) {
    using namespace std::chrono;
    // The clocks are an hour ahead on 1 July only.
    setenv("TZ", "AAA0BBB,J182/0,J183/0", 1);
    tzset();
    EXPECT_EQ(Utils::parseTime("2026-07-01 12:00:00"), sys_days{2026y/July/1} + 11h);
    EXPECT_EQ(Utils::parseTime("2026-07-02 12:00:00"), sys_days{2026y/July/2} + 12h);
    EXPECT_FALSE(Utils::parseTime("2026-07-01 00:30:00"));
}

TEST(TimeParserWithFormats, SkippedMidnightDateStartsAtTransitionAndYearlessSkipsIt) {
    using namespace std::chrono;
    setenv("TZ", "America/Havana", 1);
    tzset();
    const auto start = Utils::parseTimeWithFormats("03/08/2026", {"%m/%d/%Y"});
    ASSERT_TRUE(start) << start.error().message;
    const auto expectedStart = sys_days{2026y/March/8} + 5h;
    const auto nextMidnight = sys_days{2026y/March/9} + 4h;
    EXPECT_EQ(*start, expectedStart);
    EXPECT_FALSE(Utils::parseTime("2026-03-08 00:30:00"));

    std::tm march8{};
    march8.tm_mon = 2;
    march8.tm_mday = 8;
    EXPECT_EQ(Utils::detail::resolveYearlessTime(march8, nextMidnight, std::nullopt, true), expectedStart);
    // This year has no midnight on that day, the year before has one.
    EXPECT_EQ(Utils::detail::resolveYearlessTime(march8, nextMidnight), sys_days{2025y/March/8} + 5h);
}

TEST(TimeParserWithFormats, ReplacesADayThatTheCalendarSkipsOnlyForRelativeDays) {
    using namespace std::chrono;
    // Samoa crossed the date line and had no 30 December 2011. The invalid time read before must not matter.
    setenv("TZ", "Pacific/Apia", 1);
    tzset();
    for (const auto* before : {"1994-02-30 12:00:00", "2026-02-30 12:00:00"}) {
        (void)Utils::parseTime(before);
        EXPECT_FALSE(Utils::parseTimeWithFormats("2011-12-30", {"%Y-%m-%d"})) << before;
        const auto tomorrow = Utils::detail::localMidnightOffsetDays(sys_days{2011y/December/29} + 10h, 1);
        ASSERT_TRUE(tomorrow) << tomorrow.error().message;
        EXPECT_EQ(*tomorrow, sys_days{2011y/December/30} + 10h) << before;
    }
}

TEST(TimeParserWithFormats, AllFormatsFailReturnsError) {
    auto result = Utils::parseTimeWithFormats("not-a\tdate", {"%Y-%m-%d", "%H:%M:%S"});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message,
              "The time 'not-a\\tdate' does not exist or does not match '%Y-%m-%d', '%H:%M:%S'");
}

TEST(TimeParserWithFormats, EmptyFormatsDelegatesToParseTime) {
    // With no formats, the function falls back to the general parseTime path.
    const std::string input = "1700000000"; // unix seconds, accepted by parseTime
    auto viaFormats = Utils::parseTimeWithFormats(input, {});
    auto direct = Utils::parseTime(input);
    ASSERT_TRUE(direct.has_value());
    ASSERT_TRUE(viaFormats.has_value());
    EXPECT_EQ(viaFormats.value(), direct.value());
}

TEST(ParseTimeEdgeCases, UnixFractionsUseSignedSecondsAndRequireCompleteDigits) {
    using namespace std::chrono;
    setenv("TZ", "UTC-3", 1);
    tzset();
    const auto epoch = sys_seconds{};
    EXPECT_EQ(Utils::parseTime("1735689600.123456"), sys_days{2025y/January/1} + 123456us);
    EXPECT_EQ(Utils::parseTime("1735689600.12"), sys_days{2025y/January/1} + 120ms);
    EXPECT_EQ(Utils::parseTime("+1.000000001"), epoch + 1s + 1ns);
    EXPECT_EQ(Utils::parseTime("-0.5"), epoch - 500ms);
    EXPECT_EQ(Utils::parseTime("-1.25"), epoch - 1250ms);
    EXPECT_EQ(Utils::parseTime("0000000001000.0"), epoch + 1s);
    EXPECT_EQ(Utils::parseTime("0000000001000"), epoch + 1s);
    EXPECT_EQ(Utils::parseTime("1000"), epoch + 1000s);
    for (const char* text : {"1.", ".5", "-.5", "+-1.2", "1.2.3", "1,5", "1.1234567890", "1.5s"}) {
        SCOPED_TRACE(text);
        EXPECT_FALSE(Utils::parseTime(text));
    }
}

TEST(ParseTimeEdgeCases, TheNumberOfDigitsTellsTheUnitOfAUnixTime) {
    using namespace std::chrono;
    const auto day = sys_days{2025y/January/1};
    EXPECT_EQ(Utils::parseTime("1735689600"), day);
    EXPECT_EQ(Utils::parseTime("1735689600123"), day + 123ms);
    EXPECT_EQ(Utils::parseTime("1735689600123.4567"), day + 123456700ns);
    EXPECT_EQ(Utils::parseTime("-1735689600000.5"), sys_days{} - (day - sys_days{}) - 500us);
    EXPECT_EQ(Utils::parseTime(" 1735689600123456 "), day + 123456us);
    EXPECT_EQ(Utils::parseTime("1735689600123456789"), day + 123456789ns);
    EXPECT_EQ(Utils::parseTime("-1735689600123456"), sys_days{} - (day - sys_days{}) - 123456us);
    EXPECT_EQ(Utils::parseTime("9223372036854775807"), system_clock::time_point::max());
    EXPECT_EQ(Utils::parseTime("-9223372036854775808"), system_clock::time_point::min());
    for (const char* text : {"17356896001234", "173568960012345", "17356896001234567", "173568960012345678", "9999999999999",
                             "9999999999999999", "9223372036854775808", "17356896001234567890", "1735689600123456.5"}) {
        const auto result = Utils::parseTime(text);
        ASSERT_FALSE(result) << text;
        EXPECT_EQ(result.error().code, Code::ConversionError) << text;
    }
}

TEST(ParseTimeEdgeCases, UnixFractionsRespectBothClockLimits) {
    using namespace std::chrono;
    EXPECT_EQ(Utils::parseTime("-9223372036.854775808"), system_clock::time_point::min());
    EXPECT_EQ(Utils::parseTime("9223372036.854775807"), system_clock::time_point::max());
    for (const char* text : {"-9223372036.854775809", "9223372036.854775808", "17356896001234.5",
                             "9223372036854775808.0"}) {
        SCOPED_TRACE(text);
        const auto result = Utils::parseTime(text);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, Code::ConversionError);
        EXPECT_TRUE(result.error().message.contains(text));
    }
}

TEST(ParseTimeEdgeCases, LocalTimesCanOmitWholeTrailingFields) {
    using namespace std::chrono;
    setenv("TZ", "UTC-3", 1);
    tzset();
    const auto midnight = sys_days{2026y/January/1} - 3h;
    EXPECT_EQ(Utils::parseAbsoluteTime("2026-01-01 00"), midnight);
    EXPECT_EQ(Utils::parseAbsoluteTime("2026-01-01 00:01"), midnight + 1min);
    EXPECT_EQ(Utils::parseTime("2026-01-01 23"), midnight + 23h);
    EXPECT_EQ(Utils::parseTime("2026-01-01 23:59"), midnight + 23h + 59min);
    EXPECT_EQ(Utils::parseTime("2026-1-1\t9:5"), midnight + 9h + 5min);

    for (const char* text : {"2026-01-0110", "2026-01-0110:30", "2026-01-0112:34:56",
                             "2026-12- 01", "2026-12- 01 10", "2026-01-\n1 00:01",
                             "2026-01-01 10: 30", "2026-01-01 10 :30", "2026-01-01 1 0",
                             "2026-01-01 10:", "2026-01-01 10:30:", "2026-01-01 24",
                             "2026-01-01 10:60", "2026-02-29 10", "2026-01-01 10:30Z",
                             "2026-01-01T10"}) {
        SCOPED_TRACE(text);
        EXPECT_FALSE(Utils::parseTime(text));
    }
}

TEST(ParseTimeEdgeCases, IsoMinutesDefaultToZeroSecondsAndKeepTheZone) {
    using namespace std::chrono;
    setenv("TZ", "UTC-2", 1);
    tzset();
    const auto utc = sys_days{2026y/January/1} + 10h + 30min;
    EXPECT_EQ(Utils::parseTime("2026-01-01T10:30"), utc - 2h);
    EXPECT_EQ(Utils::parseTime("2026-01-01T10:30Z"), utc);
    EXPECT_EQ(Utils::parseISO8601("2026-01-01T10:30+03:00"), utc - 3h);
    EXPECT_EQ(Utils::parseISO8601("2026-01-01T10:30-0530"), utc + 5h + 30min);
    EXPECT_EQ(Utils::parseISO8601("2026-01-01t10:30z"), utc);
    for (const char* text : {"2026-01-01T10:30:", "2026-01-01T10:30:1", "2026-01-01T10:30.5",
                             "2026-01-01T10:30,5Z", "2026-01-01T10:3Z", "2026-01-01T10:60",
                             "2026-02-29T10:30Z", "2026-01-01T10:30+24:00", "2026-01-01T10:30-00:60",
                             "2026-01-01T10:30+03:", "2026-01-01T10:30Zx"}) {
        SCOPED_TRACE(text);
        EXPECT_FALSE(Utils::parseTime(text));
    }
}

TEST(ParseTimeEdgeCases, WhitespaceOnlyReportsEmptyValue) {
    auto result = Utils::parseTime("   ");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message, "Empty time value.");
}

TEST(ParseDurationEdgeCases, SubsecondUnitsUseCheckedMicrosecondsWithoutExtendedUnits) {
    using namespace std::chrono;
    EXPECT_EQ(Utils::parseDuration("1us"), 1us);
    EXPECT_EQ(Utils::parseDuration("250ms", false), 250000us);
    EXPECT_EQ(Utils::parseDuration("9223372036854775807us"), microseconds::max());
    for (const char* text : {"9223372036854775808us", "9223372036854776ms"}) {
        SCOPED_TRACE(text);
        const auto overflow = Utils::parseDuration(text);
        ASSERT_FALSE(overflow);
        EXPECT_EQ(overflow.error().code, Code::ConversionError);
        EXPECT_TRUE(overflow.error().message.contains(text));
    }
    EXPECT_FALSE(Utils::parseDuration("1M"));
    EXPECT_FALSE(Utils::parseDuration("1y"));
}

TEST(ParseDurationEdgeCases, EmptyStringReportsEmptyDuration) {
    auto result = Utils::parseDuration("", false);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message, "Empty duration string.");
}

TEST(TimeParserWithFormats, FormatWithoutDayStartsFrom19700101) {
    auto timeOnly = Utils::parseTimeWithFormats("12:34:56", {"%H:%M:%S"});
    ASSERT_TRUE(timeOnly.has_value()) << timeOnly.error().message;
    EXPECT_EQ(*timeOnly, localTimePoint(1970, 1, 1, 12, 34, 56));

    auto yearMonth = Utils::parseTimeWithFormats("2023-10", {"%Y-%m"});
    ASSERT_TRUE(yearMonth.has_value()) << yearMonth.error().message;
    EXPECT_EQ(*yearMonth, localTimePoint(2023, 10, 1, 0, 0, 0));
}

} // namespace

TEST(TimeParserWithFormats, RejectsInputThatOmitsPartOfTheFormat) {
    EXPECT_FALSE(Utils::parseTimeWithFormats("2023", {"%Y-%m-%d"}).has_value());
    EXPECT_FALSE(Utils::parseTimeWithFormats("2023-06-20", {"%Y-%m-%d %H:%M:%S"}).has_value());
}

TEST(ParseDurationErrors, InvalidAndUnsupportedDurationsShowAcceptedForms) {
    const auto invalid = Utils::parseDuration("2026-12-01", false);
    ASSERT_FALSE(invalid.has_value());
    EXPECT_EQ(invalid.error().code, Code::TimestampParsingFailed);
    EXPECT_NE(invalid.error().message.find("2026-12-01"), std::string::npos) << invalid.error().message;
    EXPECT_NE(invalid.error().message.find("30m"), std::string::npos) << invalid.error().message;
    EXPECT_NE(invalid.error().message.find("2h"), std::string::npos) << invalid.error().message;
    EXPECT_NE(invalid.error().message.find("1d"), std::string::npos) << invalid.error().message;

    const auto unsupported = Utils::parseDuration("1y", false);
    ASSERT_FALSE(unsupported.has_value());
    EXPECT_EQ(unsupported.error().code, Code::TimestampParsingFailed);
    EXPECT_NE(unsupported.error().message.find("30m"), std::string::npos) << unsupported.error().message;
    EXPECT_NE(unsupported.error().message.find("2h"), std::string::npos) << unsupported.error().message;
    EXPECT_NE(unsupported.error().message.find("1d"), std::string::npos) << unsupported.error().message;
}

TEST(ParseDurationErrors, RangeErrorsUseConversionError) {
    const auto overflow = Utils::parseDuration("99999999999 days", true);
    ASSERT_FALSE(overflow.has_value());
    EXPECT_EQ(overflow.error().code, Code::ConversionError);
    EXPECT_NE(overflow.error().message.find("out of range"), std::string::npos) << overflow.error().message;

    const auto hugeDigits = Utils::parseDuration("999999999999999999999999999s", false);
    ASSERT_FALSE(hugeDigits.has_value());
    EXPECT_EQ(hugeDigits.error().code, Code::ConversionError);
    EXPECT_NE(hugeDigits.error().message.find("out of range"), std::string::npos) << hugeDigits.error().message;
}

TEST(ParseTimeRangeErrors, RelativeTimeRangeErrorsPropagateWhileBadUnitsRemainUnsupported) {
    const auto futureOverflow = Utils::parseTime("in 300y");
    ASSERT_FALSE(futureOverflow.has_value());
    EXPECT_EQ(futureOverflow.error().code, Code::ConversionError);
    EXPECT_NE(futureOverflow.error().message.find("out of range"), std::string::npos) << futureOverflow.error().message;

    const auto pastOverflow = Utils::parseTime("99999999999 days ago");
    ASSERT_FALSE(pastOverflow.has_value());
    EXPECT_EQ(pastOverflow.error().code, Code::ConversionError);
    EXPECT_NE(pastOverflow.error().message.find("out of range"), std::string::npos) << pastOverflow.error().message;

    const auto unknownUnit = Utils::parseTime("5 foos ago");
    ASSERT_FALSE(unknownUnit.has_value());
    EXPECT_EQ(unknownUnit.error().code, Code::TimestampParsingFailed);
    EXPECT_NE(unknownUnit.error().message.find("Unsupported time format"), std::string::npos) << unknownUnit.error().message;

    const auto shiftOverflow = Utils::checkedShiftTime(
        std::chrono::system_clock::time_point::max(), std::chrono::microseconds(1), false);
    ASSERT_FALSE(shiftOverflow.has_value());
    EXPECT_EQ(shiftOverflow.error().code, Code::ConversionError);
    EXPECT_NE(shiftOverflow.error().message.find("out of range"), std::string::npos) << shiftOverflow.error().message;

    const auto shiftUnderflow = Utils::checkedShiftTime(
        std::chrono::system_clock::time_point::min(), std::chrono::microseconds(1), true);
    ASSERT_FALSE(shiftUnderflow.has_value());
    EXPECT_EQ(shiftUnderflow.error().code, Code::ConversionError);
    EXPECT_NE(shiftUnderflow.error().message.find("out of range"), std::string::npos) << shiftUnderflow.error().message;
}
