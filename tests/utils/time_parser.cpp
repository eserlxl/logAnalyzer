// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

// Focused tests for the format-driven and CLI-facing entry points in
// src/utils/time_parser.cpp that had no direct coverage: parseTimeWithFormats
// (custom strptime-style formats, fallback chain, failure, empty-formats
// delegation), validateTimestampCliOption (the CLI validator wrapper), and the
// empty-input error paths of parseTime and parseDuration.

#include "gtest/gtest.h"
#include "utils/time.h"

#include <chrono>
#include <ctime>
#include <string>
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

TEST(TimeParserWithFormats, FallsBackThroughFormatsUntilOneMatches) {
    // The first format cannot parse a date-only string; the second can.
    auto result = Utils::parseTimeWithFormats("2023-06-20", {"%H:%M:%S", "%Y-%m-%d"});
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), localTimePoint(2023, 6, 20, 0, 0, 0));
}

TEST(TimeParserWithFormats, AllFormatsFailReturnsError) {
    auto result = Utils::parseTimeWithFormats("not-a-date", {"%Y-%m-%d", "%H:%M:%S"});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message,
              "Failed to parse time with provided formats: not-a-date");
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

TEST(ValidateTimestampCliOption, AcceptsValidAndRejectsInvalid) {
    EXPECT_TRUE(Utils::validateTimestampCliOption("1700000000").has_value());

    auto bad = Utils::validateTimestampCliOption("definitely not a timestamp");
    EXPECT_FALSE(bad.has_value());
}

TEST(ParseTimeEdgeCases, WhitespaceOnlyReportsEmptyValue) {
    auto result = Utils::parseTime("   ");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message, "Empty time value.");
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

    const auto unsupported = Utils::parseDuration("1w", false);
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
    const auto futureOverflow = Utils::parseTime("in 250y");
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
