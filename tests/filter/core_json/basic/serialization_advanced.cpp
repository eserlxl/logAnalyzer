// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2024 Eser KUBALI

#include <gtest/gtest.h>
#include "filter/condition.h"
#include "filter/legacy.h"
#include "filter/types.h"
#include "core/log/types.h"
#include <nlohmann/json.hpp>
#include <optional>
#include "filter_json_fixture.h"

using namespace filter;

TEST_F(FilterJsonTest, SavedConditionsReadBackUnchanged) {
    for (const char* text : {
             R"({"field":"TIMESTAMP","op":"GREATER_THAN","value":"2023-01-01T00:00:00Z","value_type":"DATETIME","datetimeFormat":"%Y-%m-%dT%H:%M:%SZ"})",
             R"({"field":"MESSAGE","op":"CONTAINS","value":"error message","value_type":"STRING"})",
             R"({"field":"LINE_NUMBER","op":"GREATER_THAN","value":100,"value_type":"INT"})",
             R"({"field":"THREAD_ID","op":"EQUALS","value":12345,"value_type":"INT"})",
             R"({"field":"duration","op":"LESS_THAN","value":5.5,"value_type":"DOUBLE"})",
             R"({"field":"is_error","op":"EQUALS","value":true,"value_type":"BOOL"})",
             R"({"field":"LEVEL","op":"EQUALS","value":"ERROR","value_type":"LOG_LEVEL"})",
             R"({"field":"client_ip","op":"EQUALS","value":"127.0.0.1","value_type":"IP_ADDRESS"})",
             R"({"field":"app_version","op":"GREATER_THAN","value":"1.2.3","value_type":"VERSION"})",
             R"({"field":"MESSAGE","op":"IN","value":["value1","value2"],"value_type":"AUTO"})",
             R"({"field":"LEVEL","op":"NOT_IN","value":["debug","trace"],"value_type":"STRING"})",
             R"({"field":"HOST","op":"IS_PRESENT","value_type":"STRING"})"}) {
        SCOPED_TRACE(text);
        auto json = nlohmann::json::parse(text);
        FilterCondition condition;
        const auto result = from_json(json, condition);
        ASSERT_TRUE(result) << result.error().message;
        EXPECT_EQ(json["value_type"], toString(condition.valueType));
        json["caseSensitive"] = false;
        EXPECT_EQ(nlohmann::json(condition), json);
    }
}

TEST_F(FilterJsonTest, FilterConditionFromJson_IsNotNullOperator) {
    nlohmann::json j = { {"field", "HOST"}, {"op", "IS_PRESENT"}, {"value_type", "STRING"} };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_EQ(fc.op, FilterOperator::IS_PRESENT);

    // A false value would ask for the opposite.
    for (const nlohmann::json value : {nlohmann::json(false), nlohmann::json("false")}) {
        j["value"] = value;
        result = from_json(j, fc);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().jsonPath, "/value");
    }
    EXPECT_FALSE(createFilterRuleCondition({LogEntryField::HOST, FilterOperator::IS_PRESENT, "false"}));
    EXPECT_TRUE(createFilterRuleCondition({LogEntryField::HOST, FilterOperator::IS_PRESENT, ""}));
}
