// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "config/cli.h"
#include "filter/condition_evaluation.h"
#include "filter/concrete_filters.h"
#include "filter/parser.h"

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

TEST(AutoTyping, AddressRangeIncludesBothEndpoints) {
    const auto query = R"(src_ip >= "192.168.1.1" and src_ip <= "192.168.1.255")";
    LogEntry entry;
    for (const auto* inside : {"192.168.1.1", "192.168.1.10", "192.168.1.255"}) {
        SCOPED_TRACE(inside);
        entry.customFields["src_ip"] = inside;
        expectQuery(query, entry, true);
    }
    for (const auto* outside : {"192.168.1.0", "192.168.2.0", "unavailable"}) {
        SCOPED_TRACE(outside);
        entry.customFields["src_ip"] = outside;
        expectQuery(query, entry, false);
    }
}

TEST(AutoTyping, AddressMatchesRequireTheWholeField) {
    LogEntry entry;
    for (const std::string address : {"192.0.2.1", "::1"}) {
        entry.customFields["ip"] = address + '\0' + 'x';
        expectQuery("ip = " + address, entry, false);
        expectQuery("ip != " + address, entry, true);
        entry.customFields["ip"] = address;
        expectQuery("ip = " + address, entry, true);
    }
    entry.customFields["ip"] = "0000:0000:0000:0000:0000:0000:0000:0001";
    expectQuery("ip = ::1", entry, true);
}

TEST(AutoTyping, Ipv6UsesAddressOrderAndEquality) {
    LogEntry entry;
    entry.customFields = {{"src_ip", "2001:0db8::10"}};
    expectQuery("src_ip > '2001:db8::2'", entry, true);
    expectQuery("src_ip < '2001:db8::20'", entry, true);
    expectQuery("src_ip < '2001:db8::10'", entry, false);
    expectQuery("src_ip = '2001:db8::10'", entry, true);
    expectQuery("src_ip != '2001:db8::10'", entry, false);
}

TEST(AutoTyping, VersionAndTextUseTheirOwnOrder) {
    LogEntry entry;
    entry.customFields = {{"version", "2.0.10"}, {"word", "Zoo"}, {"latency", "n/a"}};
    expectQuery(R"(version < "2.1.0")", entry, true);
    expectQuery("version < '2.0.9'", entry, false);
    expectQuery("word < 'apple'", entry, true);
    expectQuery("word > 'Yak'", entry, true);
    expectQuery("word <= 'Zoo'", entry, true);
    expectQuery("word >= 'Zoo'", entry, true);
    expectQuery("word < 'Zoo'", entry, false);
    expectQuery("word >= 'apple'", entry, false);
    expectQuery("latency > 100", entry, false);
    expectQuery("latency > '2.1.0'", entry, false);
    expectQuery("latency > '192.168.1.1'", entry, false);
}

TEST(AutoTyping, OrderingReadsVersionTagsAndEqualityTellsThemApart) {
    LogEntry entry;
    entry.customFields = {{"tag", "v1.10.0"}, {"plain", "1.10.0"}, {"word", "vivid"}, {"twice", "vv1.10.0"},
                          {"major", "v2"}, {"minor", "v1.3"}, {"candidate", "V10-rc.1"}, {"api", "v1beta1"},
                          {"two", "3.1"}, {"one", "5"}, {"empty", ""}};
    for (const std::string field : {"tag", "plain"}) {
        for (const std::string v : {"", "v", "V"}) {
            expectQuery(field + " > '" + v + "1.9.0'", entry, true);
            expectQuery(field + " < '" + v + "1.9.0'", entry, false);
            expectQuery(field + " >= '" + v + "1.10.0'", entry, true);
            expectQuery(field + " <= '" + v + "1.10.0'", entry, true);
            expectQuery(field + " < '" + v + "1.10.0'", entry, false);
        }
    }
    expectQuery("tag = 'v1.10.0'", entry, true);
    expectQuery("tag = '1.10.0'", entry, false);
    expectQuery("tag != '1.10.0'", entry, true);
    expectQuery("plain = 'v1.10.0'", entry, false);
    expectQuery("plain != 'v1.10.0'", entry, true);
    // Missing parts are 0
    for (const std::string query : {"major > v1.10.0", "major >= v2.0.0", "major <= v2", "major < v10", "minor > v1.2.9", "minor <= 'v1.3.0'",
                                    "minor < v1.10", "candidate > v9.9", "candidate < v10", "candidate > 9.0.0", "tag > v1.9", "plain > v1.9",
                                    "two > v1.2.3", "two < v3.10", "two >= v3.1.0", "one > v1.2.3", "one < v10",
                                    "tag > 1.9", "tag >= 1.10", "tag < 1.11", "plain > 1.9", "plain <= 1.10", "major > 1", "major <= 2",
                                    "minor < 1.10", "candidate > 9.9", "candidate < 10"}) {
        expectQuery(query, entry, true);
        expectQuery("not (" + query + ")", entry, false);
    }
    expectQuery("major = v2.0.0", entry, false);
    expectQuery("plain = 1.10", entry, false);
    expectQuery("plain != 1.10", entry, true);
    expectQuery("two >= 3.10", entry, true); // Two numbers
    // What is no version is a text
    expectQuery("api > v1", entry, true);
    expectQuery("api < v1.2.3", entry, false);
    expectQuery("api > 1", entry, false);
    expectQuery("api < 1.9", entry, false);
    expectQuery("empty < v1.2.3", entry, true);
    expectQuery("two > 1.2.3", entry, false);
    expectQuery("word > v1.2.3", entry, true);
    expectQuery("word > 'velvet'", entry, true);
    expectQuery("twice > '1.9.0'", entry, false);
    expectQuery("twice <= '1.9.0'", entry, false);
}

TEST(AutoTyping, LargeVersionComponentsKeepVersionPrecedence) {
    LogEntry entry;
    entry.customFields["v"] = "1.0.4294967296";
    expectQuery("v > 1.0.4294967295", entry, true);
    expectQuery("v < 1.0.4294967297", entry, true);
    entry.customFields["v"] = "1.0.9";
    expectQuery("v < 1.0.4294967296", entry, true);
    entry.customFields["v"] = "10000000000.0.0";
    expectQuery("v > 9999999999.9.9", entry, true);
    entry.customFields["v"] = "1.9999999999.9";
    expectQuery("v < 1.10000000000.0", entry, true);
    entry.customFields["v"] = "1.0.4294967296+one";
    expectQuery("v < 1.0.4294967296+two", entry, false);
    expectQuery("v >= 1.0.4294967296+two", entry, true);
    expectQuery("v = 1.0.4294967296+two", entry, false);
}

TEST(AutoTyping, TextOrderingRespectsTheEqualityBoundary) {
    LogEntry entry;
    const auto check = [&](FilterOperator op, const char* bound, bool sensitive, bool expected) {
        SCOPED_TRACE(toString(op));
        const FilterCondition condition(LogEntryField::MESSAGE, op, bound, FilterValueType::AUTO, sensitive);
        EXPECT_EQ(FilterExpression(condition).evaluate(entry), expected);
    };
    entry.message = "A";
    for (bool sensitive : {false, true}) {
        SCOPED_TRACE(sensitive);
        check(FilterOperator::EQUALS, "a", sensitive, !sensitive);
        check(FilterOperator::LESS_THAN, "a", sensitive, sensitive);
        check(FilterOperator::GREATER_THAN, "a", sensitive, false);
        check(FilterOperator::LESS_THAN_OR_EQUAL, "a", sensitive, true);
        check(FilterOperator::GREATER_THAN_OR_EQUAL, "a", sensitive, !sensitive);
    }
    entry.message = "aB";
    check(FilterOperator::GREATER_THAN, "Ab", false, false);
    check(FilterOperator::LESS_THAN, "Ac", false, true);
    check(FilterOperator::GREATER_THAN, "A", false, true);
    entry.message = "é";
    check(FilterOperator::GREATER_THAN, "z", false, true);
}

TEST(AutoTyping, PaddedNumbersAreTrimmedOnlyForAutomaticOrdering) {
    LogEntry entry;
    entry.customFields = {{"ms", "5"}, {"count", "18446744073709551617"}};
    expectQuery("ms < ' +10 '", entry, true);
    expectQuery("ms >= ' 10 '", entry, false);
    expectQuery("count > ' 18446744073709551616 '", entry, true);
    expectQuery("count <= ' 18446744073709551616 '", entry, false);
    expectQuery("ms = ' 5 '", entry, false);
    expectQuery("ms != ' 5 '", entry, true);
    expectQuery("ms > ' abc '", entry, true);
    const auto op = FilterOperator::GREATER_THAN;
    for (const auto type : {FilterValueType::INT, FilterValueType::DOUBLE}) {
        EXPECT_FALSE(FilterCondition::createCustomTyped("ms", op, " 10 ", type));
    }
    const auto text = FilterCondition::createCustomString("ms", op, " 10 ");
    ASSERT_TRUE(text);
    EXPECT_EQ(FilterExpression(*text).evaluate(entry), true);
}

TEST(AutoTyping, PaddedAddressesAndVersionsAreTrimmedOnlyForAutomaticOrdering) {
    LogEntry entry;
    entry.customFields = {{"ip", "10.0.0.2"}, {"ipv6", "2001:db8::2"}, {"release", "1.2.0"}, {"short", "1.2"}};
    for (const std::string padding : {"", " "}) {
        for (const auto& [field, bound] : {std::pair{"ip", "10.0.0.10"}, {"ipv6", "2001:db8::10"},
                                           {"release", "1.10.0"}, {"short", "v1.10"}}) {
            const auto value = padding + bound + padding;
            expectQuery(std::string(field) + " > '" + value + "'", entry, false);
            expectQuery(std::string(field) + " < '" + value + "'", entry, true);
            const auto condition = FilterCondition::createCustomTyped(field, FilterOperator::LESS_THAN, value, FilterValueType::AUTO);
            ASSERT_TRUE(condition);
            EXPECT_EQ(evaluateCondition(*condition, entry), true) << field;
        }
    }
    expectQuery("ip = ' 10.0.0.2 '", entry, false);
    expectQuery("release != ' 1.2.0 '", entry, true);
    expectQuery("release > ' zebra '", entry, true);
}

TEST(AutoTyping, NumericQueriesAndConfiguredConditionsAgree) {
    LogEntry entry;
    entry.customFields = {{"ts", "1700000001.5"}, {"dt", "0.0000000005"}, {"price", "12345.67"},
                          {"status", "abc"}, {"sum", "0.30000000000000004"}, {"rate", "0.1"}, {"drift", "-0.30000000000000004"},
                          {"large", "1234567890.123456"}, {"count", "18446744073709551615"}};
    const auto check = [&](const char* query, const char* field, const char* op, const nlohmann::json& value, bool expected) {
        SCOPED_TRACE(query);
        expectQuery(query, entry, expected);
        const nlohmann::json config = {{"rootFilterExpression", {{"condition", {
            {"field", field}, {"op", op}, {"value", value}
        }}}}};
        const auto settings = LogAnalyzerSettings::fromJson(config.dump());
        ASSERT_TRUE(settings.has_value()) << settings.error().front();
        ASSERT_TRUE(settings->rootFilterExpression.has_value());
        EXPECT_EQ(settings->rootFilterExpression->evaluate(entry), expected);
    };

    check("ts > 1700000000", "ts", "GREATER_THAN", 1700000000, true);
    check("ts = 1700000000", "ts", "EQUALS", 1700000000, false);
    check("dt = 0", "dt", "EQUALS", 0, false);
    check("dt > 0", "dt", "GREATER_THAN", 0, true);
    check("sum = 0.3", "sum", "EQUALS", 0.3, true);
    check("drift = -0.3", "drift", "EQUALS", -0.3, true);
    check("rate = 0.1", "rate", "EQUALS", 0.1, true);
    check("large = 1234567890.123457", "large", "EQUALS", 1234567890.123457, true);
    check("large < 1234567890.1234572", "large", "LESS_THAN", 1234567890.1234572, true);
    check("count > 18446744073709551614", "count", "GREATER_THAN", 18446744073709551614ULL, true);
    check("status != 200", "status", "NOT_EQUALS", 200, true);
    check("status != 200", "status", "NOT_EQUALS", "200", true);
    check("status != 200.5", "status", "NOT_EQUALS", 200.5, true);
    check("status != 1.2.3", "status", "NOT_EQUALS", "1.2.3", true);
    check("status == 200", "status", "EQUALS", 200, false);
    check("rate == 0.1", "rate", "EQUALS", 0.1, true);
    check("status > 200", "status", "GREATER_THAN", 200, false);
    check("missing != 200", "missing", "NOT_EQUALS", 200, false);
    check("price in (12345.67)", "price", "IN", {12345.67}, true);
    entry.customFields["price"] = "12345.7";
    check("price in (12345.67)", "price", "IN", {12345.67}, false);
}

TEST(AutoTyping, OnlyTrueAndFalseAreInferredAsBooleans) {
    LogEntry entry;
    entry.customFields = {{"country", "NO"}};
    expectQuery("country = 'f'", entry, false);
    expectQuery("country = 'no'", entry, false);
    expectQuery("country = 'NO'", entry, true);

    FilterCondition automatic;
    FilterCondition explicitBool;
    ASSERT_TRUE(from_json({{"field", "active"}, {"op", "EQUALS"}, {"value", true}}, automatic));
    ASSERT_TRUE(from_json({{"field", "active"}, {"op", "EQUALS"}, {"value", "yes"},
                           {"value_type", "BOOL"}}, explicitBool));
    for (const auto* value : {"true", "TRUE", "yes", "1"}) {
        SCOPED_TRACE(value);
        entry.customFields["active"] = value;
        const bool expected = Utils::caseInsensitiveEquals(value, "true");
        expectQuery("active = true", entry, expected);
        auto inferred = FilterExpression::makeCondition(automatic).evaluate(entry);
        ASSERT_TRUE(inferred.has_value());
        EXPECT_EQ(*inferred, expected);
        EXPECT_TRUE(FilterExpression::makeCondition(explicitBool).evaluate(entry).value_or(false));
    }

    entry.customFields["active"] = "FALSE";
    expectQuery("active = false", entry, true);
    entry.customFields["active"] = "no";
    expectQuery("active = false", entry, false);
}

TEST(AutoTyping, TrueAndFalseAreTextWhenOrdered) {
    LogEntry entry;
    entry.customFields["name"] = "zoe";
    expectQuery("name > true", entry, true);
    expectQuery("name <= 'false'", entry, false);
    entry.customFields["name"] = "true";
    expectQuery("name >= true", entry, true);
    expectQuery("name = true", entry, true);
}

TEST(AutoTyping, UnknownLevelRequiresAnExplicitUnknownReference) {
    const char* args[] = {"logAnalyzer", "-", "--min-level", "ERROR"};
    auto cli = CLIConfig::parseCLI(4, args);
    ASSERT_TRUE(cli.has_value()) << cli.error().toString();
    ASSERT_TRUE(cli->second.minLogLevel.has_value());
    const MinLevelFilter minimum(*cli->second.minLogLevel);
    const MaxLevelFilter maximum(LogLevel::ERROR);

    LogEntry entry;
    entry.level = LogLevel::UNKNOWN;
    EXPECT_FALSE(minimum.matches(entry));
    EXPECT_FALSE(maximum.matches(entry));
    EXPECT_TRUE(MinLevelFilter(LogLevel::UNKNOWN).matches(entry));
    EXPECT_TRUE(MaxLevelFilter(LogLevel::UNKNOWN).matches(entry));
    expectQuery("level >= ERROR", entry, false);
    expectQuery("level <= ERROR", entry, false);
    expectQuery("level > ERROR", entry, false);
    expectQuery("level < ERROR", entry, false);
    expectQuery("level = UNKNOWN", entry, true);
    expectQuery("level >= UNKNOWN", entry, true);
    expectQuery("level <= UNKNOWN", entry, true);

    entry.level = LogLevel::ERROR;
    EXPECT_TRUE(minimum.matches(entry));
    EXPECT_TRUE(maximum.matches(entry));
    expectQuery("level >= ERROR", entry, true);
    expectQuery("level = UNKNOWN", entry, false);
    expectQuery("level != UNKNOWN", entry, true);
    expectQuery("level < UNKNOWN", entry, false);
    expectQuery("level <= UNKNOWN", entry, false);
    EXPECT_FALSE(MaxLevelFilter(LogLevel::UNKNOWN).matches(entry));
}

TEST(AutoTyping, InvalidLevelNamesAreReportedInQueriesAndJson) {
    for (const auto* query : {"level = EROR", "level in ('info', 'EROR')"}) {
        auto expression = parseQuery(query);
        ASSERT_FALSE(expression.has_value());
        EXPECT_NE(expression.error().message.find("EROR"), std::string::npos);
    }

    FilterCondition condition;
    nlohmann::json json = {{"field", "level"}, {"op", "EQUALS"}, {"value", "EROR"}};
    auto implicit = from_json(json, condition);
    ASSERT_FALSE(implicit.has_value());
    EXPECT_NE(implicit.error().message.find("EROR"), std::string::npos);

    json["value_type"] = "LOG_LEVEL";
    auto explicitLevel = from_json(json, condition);
    ASSERT_FALSE(explicitLevel.has_value());
    EXPECT_NE(explicitLevel.error().message.find("EROR"), std::string::npos);

    json["value"] = "UNKNOWN";
    ASSERT_TRUE(from_json(json, condition).has_value());
    LogEntry entry;
    entry.level = LogLevel::UNKNOWN;
    EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false));
}
