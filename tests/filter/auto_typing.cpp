// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "config/cli.h"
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
