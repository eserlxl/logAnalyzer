// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "filter/concrete_filters.h"
#include "filter/parser.h"
#include "utils/time.h"
#include <array>
#include <cstdlib>
#include <ctime>
#include <limits>

using namespace filter;

namespace {

void expectQuery(const std::string& query, const LogEntry& entry, bool expected) {
    SCOPED_TRACE(query);
    auto expression = parseQuery(query);
    ASSERT_TRUE(expression.has_value()) << expression.error().toString();
    auto result = expression->evaluate(entry);
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    EXPECT_EQ(*result, expected);
}

} // namespace

TEST(QueryValues, TimestampRelations) {
    setenv("TZ", "EST5", 1);
    tzset();
    LogEntry entry;
    entry.timestamp = Utils::parseTime("2023-10-27T15:00:00Z").value();

    expectQuery("timestamp = '2023-10-27 10:00:00'", entry, true);
    expectQuery("timestamp != '2023-10-27 10:00:00'", entry, false);
    expectQuery("timestamp > '2023-10-27 09:59:59'", entry, true);
    expectQuery("timestamp < '2023-10-27 10:00:01'", entry, true);
    expectQuery("timestamp >= '2023-10-27 10:00:00'", entry, true);
    expectQuery("timestamp <= '2023-10-27 10:00:00'", entry, true);
    expectQuery("timestamp = '2023-10-27T17:00:00+02:00'", entry, true);

    auto wrongDate = parseQuery("timestamp > '2023-02-30 10:00:00'");
    ASSERT_FALSE(wrongDate.has_value());
    EXPECT_NE(wrongDate.error().message.find("2023-02-30"), std::string::npos);

    *entry.timestamp += std::chrono::milliseconds(500);
    expectQuery("timestamp > '2023-10-27 10:00:00'", entry, true);
    expectQuery("timestamp = '2023-10-27 10:00:00'", entry, false);
}

TEST(QueryValues, AutoTimestampBoundsUseTheSameInstantAsQueries) {
    using namespace std::chrono;
    setenv("TZ", "EST5", 1);
    tzset();
    const auto midnight = sys_days{2026y/January/1};
    const nlohmann::json bounds[] = {
        "2026-01-01T00:00:00Z", "2026-01-01T02:00:00+02:00", "2025-12-31 19:00:00",
        "1767225600", 1767225600, 1767225600000LL
    };
    for (const auto& bound : bounds) {
        SCOPED_TRACE(bound.dump());
        FilterCondition condition;
        auto parsed = from_json({{"field", "timestamp"}, {"op", "GTE"}, {"value", bound}, {"value_type", "AUTO"}}, condition);
        ASSERT_TRUE(parsed) << parsed.error().message;
        EXPECT_EQ(condition.valueType, FilterValueType::DATETIME);
        EXPECT_EQ(condition.datetimeFormat, detail::timestampFormat);
        ASSERT_TRUE(std::holds_alternative<system_clock::time_point>(condition.value));
        EXPECT_EQ(std::get<system_clock::time_point>(condition.value), midnight);
        const FilterExpression expression(condition);
        LogEntry entry;
        EXPECT_EQ(expression.evaluate(entry), false);
        for (auto offset : {-1s, 0s, 1s}) {
            entry.timestamp = midnight + offset;
            EXPECT_EQ(expression.evaluate(entry), offset >= 0s);
        }
    }
}

TEST(QueryValues, AutoTimestampRejectsInvalidBoundsDuringLoading) {
    const nlohmann::json invalid[] = {"2026-02-30", true, 0.5};
    for (const auto& bound : invalid) {
        FilterCondition condition;
        const auto result = from_json({{"field", "timestamp"}, {"op", "EQUALS"}, {"value", bound}}, condition);
        ASSERT_FALSE(result.has_value()) << bound;
        EXPECT_EQ(result.error().jsonPath, "/value");
    }
}

TEST(QueryValues, TimestampFromJsonUsesItsFormatForTheConstant) {
    setenv("TZ", "EST5", 1);
    tzset();
    const nlohmann::json json = {
        {"field", "timestamp"}, {"op", "EQUALS"}, {"value", "2023-10-27T15:00:00Z"},
        {"value_type", "DATETIME"}, {"datetimeFormat", "%Y-%m-%dT%H:%M:%SZ"}
    };
    FilterCondition condition;
    auto parsed = from_json(json, condition);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().toString();
    ASSERT_TRUE(std::holds_alternative<std::chrono::system_clock::time_point>(condition.value));

    LogEntry entry;
    entry.timestamp = Utils::parseTime("2023-10-27T15:00:00Z").value();
    EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false));

    const nlohmann::json serialized = condition;
    EXPECT_EQ(serialized.at("datetimeFormat"), "%Y-%m-%dT%H:%M:%SZ");
    EXPECT_EQ(serialized.at("value"), "2023-10-27T15:00:00Z");
    ASSERT_TRUE(from_json(serialized, condition).has_value());
    EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false));
}

TEST(QueryValues, ATimeFormatWithoutAValueTypeSelectsDatetime) {
    LogEntry february;
    february.timestamp = Utils::parseTime("2026-02-01").value();
    february.customFields = {{"created", "01/02/2026"}, {"day", "01022026"}};
    for (const auto& [field, value, format] : std::vector<std::tuple<std::string, nlohmann::json, std::string>>{
             {"timestamp", "10/01/2026", "%d/%m/%Y"}, {"created", "10/01/2026", "%d/%m/%Y"}, {"day", 10012026, "%d%m%Y"}}) {
        FilterCondition condition;
        const auto loaded = from_json({{"field", field}, {"op", "GREATER_THAN"}, {"value", value}, {"datetimeFormat", format}}, condition);
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(FilterExpression::makeCondition(condition).evaluate(february), true) << field;
        condition.valueType = FilterValueType::AUTO; // As in a condition built in code.
        EXPECT_EQ(FilterExpression::makeCondition(condition).evaluate(february), true) << field;
    }
}

TEST(QueryValues, TimestampEqualitySurvivesSavingInTokyoAndLoadingInUtc) {
    using namespace std::chrono;
    setenv("TZ", "Asia/Tokyo", 1);
    tzset();
    const auto original = parseQuery("timestamp = '2026-01-01T00:00:00Z'");
    ASSERT_TRUE(original) << original.error().message;
    LogEntry entry;
    entry.timestamp = sys_days{2026y/January/1};
    EXPECT_EQ(original->evaluate(entry), true);
    const nlohmann::json saved = *original;

    setenv("TZ", "UTC", 1);
    tzset();
    FilterExpression loaded;
    const auto parsed = from_json(saved, loaded);
    ASSERT_TRUE(parsed) << parsed.error().message;
    EXPECT_EQ(loaded.evaluate(entry), true);
    *entry.timestamp += 9h;
    EXPECT_EQ(loaded.evaluate(entry), false);
}

TEST(QueryValues, CaseInsensitiveLevelEqualityValidatesNamesDuringParsing) {
    const auto plain = parseQuery("level = EROR");
    ASSERT_FALSE(plain);
    for (const std::string op : {"equals_i", "not_equals_i"}) {
        SCOPED_TRACE(op);
        const auto invalid = parseQuery("level " + op + " EROR");
        ASSERT_FALSE(invalid);
        EXPECT_EQ(invalid.error(), plain.error());
        const auto valid = parseQuery("severity " + op + " 'warn'");
        ASSERT_TRUE(valid);
        ASSERT_TRUE(valid->getCondition());
        EXPECT_EQ(valid->getCondition()->valueType, FilterValueType::LOG_LEVEL);
        EXPECT_EQ(valid->evaluate({.level = LogLevel::WARNING}), op == "equals_i");
    }
}

TEST(QueryValues, CaseInsensitiveLevelEqualityResolvesOnlyStandardLevelAliases) {
    LogEntry entry;
    entry.level = LogLevel::WARNING;
    entry.customFields["level"] = "WARNING";
    for (const std::string alias : {"WaRn", "wArNiNg"}) {
        expectQuery("level EqUaLs_I " + alias, entry, true);
        expectQuery("level NoT_EquALs_i " + alias, entry, false);
    }
    expectQuery("custom.level equals_i warn", entry, false);
    expectQuery("custom.level not_equals_i warn", entry, true);
    expectQuery("custom.level equals_i warning", entry, true);
    entry.level = LogLevel::INFO;
    expectQuery("level equals_i warn", entry, false);
    expectQuery("level not_equals_i warn", entry, true);
}

TEST(QueryValues, QuotedDigitsStayText) {
    LogEntry entry;
    entry.customFields = {{"code", "007"}, {"flag", "true"}};
    expectQuery("code contains '007'", entry, true);
    expectQuery("code regex '007'", entry, true);
    expectQuery("code = '007'", entry, true);
    expectQuery("code != '007'", entry, false);
    expectQuery("code = 7", entry, true);
    entry.customFields["code"] = "7";
    expectQuery("code contains '007'", entry, false);
    expectQuery("code = '007'", entry, false);
    expectQuery("code != '007'", entry, true);
    entry.customFields["flag"] = "TRUE";
    expectQuery("flag = 'true'", entry, false);
}

TEST(QueryValues, DecimalsAndWholeNumbersCompareByValue) {
    LogEntry entry;
    entry.customFields = {{"latency", "150.5"}};
    expectQuery("latency > 100", entry, true);
    expectQuery("latency >= 150.5", entry, true);
    expectQuery("latency = 150", entry, false);

    FilterCondition condition;
    ASSERT_TRUE(from_json({{"field", "latency"}, {"op", "GREATER_THAN"}, {"value", 100}}, condition));
    EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false));
}

TEST(QueryValues, NumbersMayHaveAPlusSign) {
    LogEntry entry;
    for (const std::string value : {"+100", "100", "+1e2"}) {
        SCOPED_TRACE(value);
        entry.customFields["x"] = value;
        for (const auto* query : {"x = +100", "x = 100", "x >= +2", "x > '+2'", "x != +2.5", "x < +1e3"}) {
            expectQuery(query, entry, true);
        }
        expectQuery("x <= +2.5", entry, false);
        expectQuery("x = '+100'", entry, value == "+100");
    }
    entry.customFields["x"] = "+100";
    for (const auto* type : {"DOUBLE", "AUTO"}) {
        FilterCondition condition;
        ASSERT_TRUE(from_json({{"field", "x"}, {"op", "EQUALS"}, {"value", "+100"}, {"value_type", type}}, condition)) << type;
        EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false)) << type;
    }
    for (const auto* text : {"+", "++2", "+-2", "-+2"}) {
        entry.customFields["x"] = text;
        expectQuery("x >= -5", entry, false);
    }
}

TEST(QueryValues, BlanksAroundAValueCountOnlyAsText) {
    LogEntry entry;
    entry.customFields = {{"uptime", "   67.128477"}, {"size", "42\t"}, {"big", " 18446744073709551617 "}, {"ver", " 1.10.0"},
                          {"ip", "10.0.0.1  "}, {"ok", " true "}, {"name", " web1 "}};
    for (const auto* query : {"uptime < 100", "uptime != 5", "size = 42", "size != '42'", "big > 18446744073709551616", "ver = 1.10.0",
                              "ver > 1.9.0", "ver >= v1.9", "ip = 10.0.0.1", "ip < 10.0.0.2", "ok = true", "name != web1"}) {
        expectQuery(query, entry, true);
    }
    for (const auto* query : {"uptime > 100", "size != 42", "size = '42'", "size in (42)", "big = 18446744073709551616", "ver != 1.10.0",
                              "ip != 10.0.0.1", "ok != true", "name = web1"}) {
        expectQuery(query, entry, false);
    }
    for (const nlohmann::json value : {nlohmann::json(100), nlohmann::json("100"), nlohmann::json(67.5)}) {
        SCOPED_TRACE(value.dump());
        FilterCondition condition;
        ASSERT_TRUE(from_json({{"field", "uptime"}, {"op", "LESS_THAN"}, {"value", value}}, condition));
        EXPECT_EQ(FilterExpression::makeCondition(condition).evaluate(entry), true);
    }
}

TEST(QueryValues, UnsignedWholeNumbersCompareExactly) {
    LogEntry entry;
    entry.id = std::numeric_limits<uint64_t>::max();
    expectQuery("id = 18446744073709551615", entry, true);
    expectQuery("id = 18446744073709551614", entry, false);
    expectQuery("id > -1", entry, true);

    FilterCondition condition;
    for (const auto* type : {"INT", "DOUBLE", "AUTO"}) {
        SCOPED_TRACE(type);
        ASSERT_TRUE(from_json({{"field", "id"}, {"op", "EQUALS"}, {"value_type", type},
                               {"value", std::numeric_limits<uint64_t>::max()}}, condition));
        EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false));
        ASSERT_TRUE(std::holds_alternative<std::string>(condition.value));
        EXPECT_EQ(std::get<std::string>(condition.value), "18446744073709551615");
    }

    condition.field = LogEntryField::CUSTOM;
    condition.customField = "req_id";
    entry.customFields["req_id"] = "abc";
    const auto otherText = FilterExpression::makeCondition(condition).evaluate(entry);
    ASSERT_TRUE(otherText.has_value()) << otherText.error().toString();
    EXPECT_FALSE(*otherText);
}

TEST(QueryValues, IntegersBeyond64BitsCompareExactly) {
    LogEntry entry;
    for (const auto& [value, below, above] : std::vector<std::array<std::string, 3>>{
             {"20260101100000000001", "20260101100000000000", "20260101100000000010"},
             {"18446744073709551616", "18446744073709551615", "18446744073709551617"},
             {"-9223372036854775809", "-9223372036854775810", "-9223372036854775808"},
             {"100000000000000000000", "99999999999999999999", "100000000000000000001"}}) {
        entry.customFields["run"] = value;
        expectQuery("run = " + value, entry, true);
        expectQuery("run > " + below + " and run < " + above, entry, true);
        expectQuery("run <= " + below + " or run >= " + above, entry, false);
        expectQuery("run = " + below + " or run = " + above, entry, false);
        FilterCondition condition;
        ASSERT_TRUE(from_json({{"field", "run"}, {"op", "GREATER_THAN"}, {"value", below}, {"value_type", "DOUBLE"}}, condition));
        EXPECT_EQ(FilterExpression::makeCondition(condition).evaluate(entry), true);
    }
    entry.customFields["run"] = "+0020260101100000000001";
    expectQuery("run = 20260101100000000001", entry, true);
    expectQuery("run = 2.0260101100000000001e19", entry, true);
    expectQuery("run = 20260101100000000001.0", entry, true);
    expectQuery("run = 20260101100000000002", entry, false);

    FilterCondition condition;
    ASSERT_TRUE(from_json({{"field", "run"}, {"op", "EQUALS"}, {"value", 20260101100000000001.0}}, condition));
    EXPECT_EQ(FilterExpression::makeCondition(condition).evaluate(entry), true);

    entry.customFields["run"] = "-9223372036854775809";
    ASSERT_TRUE(from_json({{"field", "run"}, {"op", "LESS_THAN"}, {"value", std::numeric_limits<std::int64_t>::min()}}, condition));
    EXPECT_EQ(FilterExpression::makeCondition(condition).evaluate(entry), true);

    // A floating-point number has no digits of its own.
    entry.customFields["run"] = "18446744073709551616";
    EXPECT_TRUE(NumericComparisonFilter("run", 18446744073709549568.0, NumericComparisonFilter::Operator::EQ).matches(entry));
    ASSERT_TRUE(from_json({{"field", "run"}, {"op", "EQUALS"}, {"value", 18446744073709549568.0}}, condition));
    EXPECT_EQ(FilterExpression::makeCondition(condition).evaluate(entry), true);
}

TEST(QueryValues, NonDecimalAndNonFiniteValuesRemainText) {
    LogEntry entry;
    for (const std::string value : {"inf", "nan", "0x10"}) {
        entry.customFields["value"] = value;
        expectQuery("value contains '" + value + "'", entry, true);
        expectQuery("value = " + value, entry, true);
        expectQuery("value = 16", entry, false);
        entry.customFields["value"] = "16";
        expectQuery("value = " + value, entry, false);
    }

    NumericComparisonFilter numeric("value", 16, NumericComparisonFilter::Operator::EQ);
    for (const auto* value : {"16ms", "inf", "nan", "0x10"}) {
        entry.customFields["value"] = value;
        EXPECT_FALSE(numeric.matches(entry)) << value;
    }
    entry.customFields["value"] = "16";
    NumericComparisonFilter infinite("value", std::numeric_limits<double>::infinity(),
                                     NumericComparisonFilter::Operator::EQ);
    EXPECT_FALSE(infinite.matches(entry));
}

TEST(QueryValues, FormattedDatetimeConditionsAgreeWithEntryTimestamps) {
    setenv("TZ", "Europe/Istanbul", 1);
    tzset();
    const auto utc = Utils::parseTime("2023-10-27T10:00:00Z").value();
    const auto local = Utils::parseTime("2023-10-27T07:00:00Z").value();

    for (const bool hasZ : {true, false}) {
        SCOPED_TRACE(hasZ);
        const std::string value = hasZ ? "27/10/2023 10:00:00Z" : "27/10/2023 10:00:00";
        const std::string format = hasZ ? "%d/%m/%Y %H:%M:%SZ" : "%d/%m/%Y %H:%M:%S";
        const auto expected = hasZ ? utc : local;
        const auto other = hasZ ? local : utc;
        const nlohmann::json json = {
            {"field", "timestamp"}, {"op", "EQUALS"}, {"value", value},
            {"value_type", "DATETIME"}, {"datetimeFormat", format}
        };
        FilterCondition condition;
        auto parsed = from_json(json, condition);
        ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
        ASSERT_TRUE(std::holds_alternative<std::chrono::system_clock::time_point>(condition.value));
        EXPECT_EQ(std::get<std::chrono::system_clock::time_point>(condition.value), expected);

        auto created = FilterCondition::createDatetime(
            LogEntryField::TIMESTAMP, FilterOperator::EQUALS, value, format);
        ASSERT_TRUE(created.has_value()) << created.error().message;
        for (const auto& cond : {condition, *created}) {
            auto expression = FilterExpression::makeCondition(cond);
            LogEntry entry;
            entry.timestamp = expected;
            EXPECT_EQ(expression.evaluate(entry), true);
            entry.timestamp = other;
            EXPECT_EQ(expression.evaluate(entry), false);
        }
    }

    const nlohmann::json customJson = {
        {"field", "expires_at"}, {"op", "EQUALS"}, {"value", "27/10/2023 10:00:00Z"},
        {"value_type", "DATETIME"}, {"datetimeFormat", "%d/%m/%Y %H:%M:%SZ"}
    };
    FilterCondition customCondition;
    auto customParsed = from_json(customJson, customCondition);
    ASSERT_TRUE(customParsed.has_value()) << customParsed.error().message;
    EXPECT_TRUE(std::holds_alternative<std::string>(customCondition.value));
    const auto customExpr = FilterExpression::makeCondition(customCondition);

    LogEntry entry;
    entry.timestamp = local;
    entry.customFields["expires_at"] = "27/10/2023 10:00:00Z";
    EXPECT_EQ(customExpr.evaluate(entry), true);

    entry.timestamp = utc;
    entry.customFields["expires_at"] = "27/10/2023 07:00:00Z";
    EXPECT_EQ(customExpr.evaluate(entry), false);
}
