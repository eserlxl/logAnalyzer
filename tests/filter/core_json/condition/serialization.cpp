// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2024 Eser KUBALI

#include <gtest/gtest.h>
#include "filter/core.h"
#include "filter/condition_evaluation.h"
#include "core/log/types.h"
#include <nlohmann/json.hpp>
#include "filter_json_fixture.h"
#include <array>
#include <cstdlib>
#include <ctime>

using namespace filter;

// --- to_json Serialization Tests ---

TEST_F(FilterJsonTest, ToJsonStandardField) {
    auto fcResult = FilterCondition::createDatetime(
        LogEntryField::TIMESTAMP, FilterOperator::GREATER_THAN, "2023-01-01T00:00:00Z", "%Y-%m-%dT%H:%M:%SZ"
    );
    ASSERT_TRUE(fcResult.has_value());
    FilterCondition fc = *fcResult;

    nlohmann::json j;
    to_json(j, fc);

    EXPECT_EQ(j["field"], "TIMESTAMP");
    EXPECT_EQ(j["op"], "GREATER_THAN");
    EXPECT_EQ(j["value"].get<std::string>(), "2023-01-01T00:00:00Z");
    EXPECT_EQ(j["value_type"], "DATETIME");
    EXPECT_EQ(j["caseSensitive"], false);
    EXPECT_EQ(j["datetimeFormat"], "%Y-%m-%dT%H:%M:%SZ");
    EXPECT_FALSE(j.contains("customField")); // Should not be present
}

TEST_F(FilterJsonTest, LocalTimestampTextKeepsItsFormatUntilResolved) {
    setenv("TZ", "Asia/Tokyo", 1);
    tzset();
    const auto text = FilterCondition::createDatetime(
        LogEntryField::TIMESTAMP, FilterOperator::EQUALS, "01/01/2026 09:00", "%d/%m/%Y %H:%M");
    ASSERT_TRUE(text) << text.error().message;
    const nlohmann::json local = *text;
    EXPECT_EQ(local.at("value"), "01/01/2026 09:00");
    EXPECT_EQ(local.at("datetimeFormat"), "%d/%m/%Y %H:%M");

    FilterCondition resolved;
    ASSERT_TRUE(from_json(local, resolved));
    const nlohmann::json saved = resolved;
    EXPECT_EQ(saved.at("value"), "2026-01-01T00:00:00Z");
    EXPECT_EQ(saved.at("datetimeFormat"), "%Y-%m-%dT%H:%M:%SZ");

    auto& instant = std::get<std::chrono::system_clock::time_point>(resolved.value);
    instant += std::chrono::microseconds(500250);
    const nlohmann::json fraction = resolved;
    EXPECT_EQ(fraction.at("value"), "2026-01-01T00:00:00.50025Z");
    FilterCondition loaded;
    ASSERT_TRUE(from_json(fraction, loaded));
    EXPECT_EQ(std::get<std::chrono::system_clock::time_point>(loaded.value), instant);
}

TEST_F(FilterJsonTest, SavedTimeForAnotherFieldKeepsTheFormatOfThatField) {
    using namespace std::chrono;
    FilterCondition condition(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, sys_days{2026y/January/2} + 12h,
                              FilterValueType::DATETIME, false, "%d/%m/%Y %H:%M:%S %z", "started_at");
    const nlohmann::json saved = condition;
    FilterCondition loaded;
    ASSERT_TRUE(from_json(saved, loaded));
    LogEntry entry;
    entry.customFields["started_at"] = "02/01/2026 13:59:59 +0200";
    EXPECT_EQ(evaluateCondition(loaded, entry), false);
    entry.customFields["started_at"] = "02/01/2026 14:00:01 +0200";
    EXPECT_EQ(evaluateCondition(loaded, entry), true);

    condition.datetimeFormat.reset();
    EXPECT_EQ(nlohmann::json(condition).at("value"), "2026-01-02T12:00:00Z");

    // A text that the format reads stays as it was written.
    ASSERT_TRUE(from_json({{"field", "started_at"}, {"op", "GREATER_THAN"}, {"value", "2026-01-02T12:00:00.500Z"},
                           {"datetimeFormat", "%Y-%m-%dT%H:%M:%SZ"}}, loaded));
    EXPECT_EQ(nlohmann::json(loaded).at("value"), "2026-01-02T12:00:00.500Z");
}

TEST_F(FilterJsonTest, SavedTimeForAnotherFieldIsExactInEveryFormat) {
    using namespace std::chrono;
    const char* zone = std::getenv("TZ");
    const std::string previous = zone ? zone : "";
    ::setenv("TZ", "JST-9", 1);
    ::tzset();
    for (const auto& [format, before, after] : std::vector<std::array<std::string, 3>>{
             {"%Y-%m-%dT%H:%M:%SZ", "2026-01-02T12:00:00.250Z", "2026-01-02T12:00:00.500Z"},
             {"%Y-%m-%d %H:%M:%S %Z", "2026-01-02 12:00:00 UTC", "2026-01-02 12:00:01 UTC"},
             {"%d/%m/%Y", "02/01/2026", "03/01/2026"}}) {
        const FilterCondition condition(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, sys_days{2026y/January/2} + 12h + 500ms,
                                        FilterValueType::DATETIME, false, format, "started_at");
        FilterCondition loaded;
        EXPECT_TRUE(from_json(nlohmann::json(condition), loaded)) << format;
        LogEntry entry;
        entry.customFields["started_at"] = before;
        EXPECT_EQ(evaluateCondition(loaded, entry), false) << format;
        entry.customFields["started_at"] = after;
        EXPECT_EQ(evaluateCondition(loaded, entry), true) << format;
    }
    if (zone) ::setenv("TZ", previous.c_str(), 1);
    else ::unsetenv("TZ");
    ::tzset();
}

TEST_F(FilterJsonTest, ToJsonCustomField) {
    auto fcResult = FilterCondition::createCustomString("myCustomKey", FilterOperator::EQUALS, "my_custom_value", true);
    ASSERT_TRUE(fcResult.has_value());
    FilterCondition fc = *fcResult;

    nlohmann::json j;
    to_json(j, fc);

    EXPECT_EQ(j["field"], "myCustomKey"); // Custom field name is the value of "field"
    EXPECT_EQ(j["op"], "EQUALS");
    EXPECT_EQ(j["value"].get<std::string>(), "my_custom_value");
    EXPECT_EQ(j["value_type"], "STRING");
    EXPECT_EQ(j["caseSensitive"], true);
    EXPECT_FALSE(j.contains("datetimeFormat"));
    EXPECT_FALSE(j.contains("customField")); // Redundant key should NOT be serialized
}

TEST_F(FilterJsonTest, ToJsonReplacesAnEarlierCondition) {
    const auto time = FilterCondition::createDatetime(LogEntryField::TIMESTAMP, FilterOperator::EQUALS, "2026", "%Y");
    ASSERT_TRUE(time) << time.error().message;
    FilterCondition present;
    present.field = LogEntryField::HOST;
    present.op = FilterOperator::IS_PRESENT;
    nlohmann::json json = *time;
    to_json(json, present);
    EXPECT_EQ(json, nlohmann::json(present));
}

TEST_F(FilterJsonTest, ToJsonCustomFieldWithStandardAlias) {
    auto condition = FilterCondition::createCustomString("msg", FilterOperator::EQUALS, "value");
    ASSERT_TRUE(condition.has_value());
    nlohmann::json json = *condition;
    EXPECT_EQ(json.at("field"), "CUSTOM");
    EXPECT_EQ(json.at("customField"), "msg");
}
