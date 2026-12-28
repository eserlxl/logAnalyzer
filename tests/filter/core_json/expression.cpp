// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "filter/core.h"
#include "core/log/types.h"
#include <nlohmann/json.hpp>

using namespace filter;

class FilterExpressionJsonTest : public ::testing::Test {
protected:
    // Generic helper for creating conditions with different value types
    template<typename T>
    static FilterCondition createCondition(LogEntryField field, FilterOperator op, T value, FilterValueType valueType) {
        FilterCondition cond;
        cond.field = field;
        cond.op = op;
        cond.value = value;
        cond.valueType = valueType;
        return cond;
    }

    // Overload for string literals to default to STRING type
    static FilterCondition createCondition(LogEntryField field, FilterOperator op, const char* value) {
        return createCondition(field, op, std::string(value), FilterValueType::STRING);
    }
};

TEST_F(FilterExpressionJsonTest, SingleConditionExpressionToJson) {
    FilterExpression expr(createCondition(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "error"));
    nlohmann::json j;
    to_json(j, expr);

    ASSERT_TRUE(j.contains("condition"));
    EXPECT_EQ(j["condition"]["field"], "MESSAGE");
    EXPECT_EQ(j["condition"]["value"].get<std::string>(), "error");
}

TEST_F(FilterExpressionJsonTest, ListsWrittenAsTextAreSavedAsArraysByEveryFactory) {
    const std::string list = R"(["ERROR", 5])";
    for (const auto& condition : {
             FilterCondition::createString(LogEntryField::MESSAGE, FilterOperator::IN, list),
             FilterCondition::createTyped(LogEntryField::MESSAGE, FilterOperator::NOT_IN, list, FilterValueType::STRING),
             FilterCondition::createCustomString("state", FilterOperator::IN, list),
             FilterCondition::createCustomTyped("state", FilterOperator::NOT_IN, list, FilterValueType::STRING)}) {
        ASSERT_TRUE(condition);
        const nlohmann::json saved = FilterExpression(*condition);
        EXPECT_EQ(saved.at("condition").at("value"), nlohmann::json::parse(R"(["ERROR", "5"])"));
        FilterExpression loaded;
        const auto result = from_json(saved, loaded);
        EXPECT_TRUE(result) << result.error().message;
    }
    EXPECT_FALSE(FilterCondition::createString(LogEntryField::MESSAGE, FilterOperator::IN, "ERROR"));
}

TEST_F(FilterExpressionJsonTest, SetRulesSaveAsArraysAndKeepCaseSensitivity) {
    const std::vector<std::string> values{"Web", "12345.67", "18446744073709551615", "true"};
    for (const auto op : {FilterOperator::IN, FilterOperator::NOT_IN}) {
        SCOPED_TRACE(toString(op));
        for (bool sensitive : {false, true}) {
            SCOPED_TRACE(sensitive);
            const auto condition = createFilterRuleCondition({
                LogEntryField::MESSAGE, op, R"(["Web",12345.67,18446744073709551615,true])", sensitive
            });
            ASSERT_TRUE(condition);
            ASSERT_TRUE(std::holds_alternative<std::vector<std::string>>(condition->value));
            EXPECT_EQ(std::get<std::vector<std::string>>(condition->value), values);
            const FilterExpression original(*condition);
            const nlohmann::json saved = original;
            EXPECT_EQ(saved.at("condition").at("value"), nlohmann::json(values));
            EXPECT_EQ(saved.at("condition").at("caseSensitive"), sensitive);
            FilterExpression loaded;
            const auto result = from_json(saved, loaded);
            ASSERT_TRUE(result) << result.error().message;
            for (const std::string message : {"Web", "web", "12345.67", "18446744073709551615", "true", "other"}) {
                LogEntry entry;
                entry.message = message;
                const bool member = message != "other" && (message != "web" || !sensitive);
                const bool expected = member == (op == FilterOperator::IN);
                EXPECT_EQ(original.evaluate(entry), expected);
                EXPECT_EQ(loaded.evaluate(entry), expected);
            }
        }
    }
}

TEST_F(FilterExpressionJsonTest, SingleConditionExpressionFromJson) {
    nlohmann::json j = {
        {"condition", {
            {"field", "MESSAGE"},
            {"op", "CONTAINS"},
            {"value", "error"},
            {"value_type", "STRING"}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_TRUE(result.has_value()) << result.error().toString();

    EXPECT_TRUE(expr.isCondition());
    const auto& cond = expr.getCondition();
    ASSERT_TRUE(cond.has_value());
    EXPECT_EQ(cond->field, LogEntryField::MESSAGE);
    EXPECT_EQ(std::get<std::string>(cond->value), "error");
}

TEST_F(FilterExpressionJsonTest, AndExpressionFromJson) {
    nlohmann::json j = {
        {"operator", "AND"},
        {"operands", {
            {{"condition", {
                {"field", "LEVEL"},
                {"op", "EQUALS"},
                {"value", "ERROR"},
                {"value_type", "STRING"}
            }}},
            {{"condition", {
                {"field", "MESSAGE"},
                {"op", "CONTAINS"},
                {"value", "database"},
                {"value_type", "STRING"}
            }}}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_TRUE(result.has_value()) << result.error().toString();

    EXPECT_TRUE(expr.isLogical());
    ASSERT_TRUE(expr.getLogicalOperator().has_value());
    EXPECT_EQ(*expr.getLogicalOperator(), FilterLogicalOperator::AND);
    EXPECT_EQ(expr.getExpressions().size(), 2);
}

TEST_F(FilterExpressionJsonTest, OrMatchesInEitherOrderDespiteInvalidStatus) {
    auto j = nlohmann::json::parse(R"({
        "operator": "OR",
        "operands": [
            {"condition": {"field": "status", "op": "GREATER_THAN_OR_EQUAL", "value_type": "INT", "value": 500}},
            {"condition": {"field": "level", "op": "EQUALS", "value": "ERROR"}}
        ]
    })");
    for (bool reverse : {false, true}) {
        if (reverse) std::swap(j["operands"][0], j["operands"][1]);
        FilterExpression expr;
        ASSERT_TRUE(from_json(j, expr));
        ASSERT_TRUE(expr.validate());
        EXPECT_TRUE(expr.evaluate({.level = LogLevel::ERROR, .customFields = {{"status", "-"}}}).value_or(false));
        EXPECT_FALSE(expr.evaluate({.level = LogLevel::INFO, .customFields = {{"status", "200"}}}).value_or(true));
        EXPECT_TRUE(expr.evaluate({.level = LogLevel::WARNING, .customFields = {{"status", "502"}}}).value_or(false));
    }
}

TEST_F(FilterExpressionJsonTest, NegatedAndExpressionFromJson) {
    nlohmann::json j = {
        {"operator", "AND"},
        {"negated", true},
        {"operands", {
            {{"condition", {
                {"field", "LEVEL"},
                {"op", "EQUALS"},
                {"value", "ERROR"},
                {"value_type", "STRING"}
            }}},
            {{"condition", {
                {"field", "MESSAGE"},
                {"op", "CONTAINS"},
                {"value", "database"},
                {"value_type", "STRING"}
            }}}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    EXPECT_TRUE(expr.isLogical());
    EXPECT_TRUE(expr.isNegated());

    LogEntry matching;
    matching.level = LogLevel::ERROR;
    matching.message = "database connection lost";
    auto matchRes = expr.evaluate(matching);
    ASSERT_TRUE(matchRes.has_value()) << matchRes.error().toString();
    EXPECT_FALSE(*matchRes);

    LogEntry nonMatching;
    nonMatching.level = LogLevel::INFO;
    nonMatching.message = "database connection ok";
    auto nonMatchRes = expr.evaluate(nonMatching);
    ASSERT_TRUE(nonMatchRes.has_value()) << nonMatchRes.error().toString();
    EXPECT_TRUE(*nonMatchRes);
}

TEST_F(FilterExpressionJsonTest, NestedExpressionFromJson) {
    nlohmann::json j = {
        {"operator", "OR"},
        {"operands", {
            {{"condition", {
                {"field", "LEVEL"},
                {"op", "EQUALS"},
                {"value", "FATAL"},
                {"value_type", "STRING"}
            }}},
            {{"operator", "AND"},
             {"operands", {
                {{"condition", {
                    {"field", "MESSAGE"},
                    {"op", "CONTAINS"},
                    {"value", "timeout"},
                    {"value_type", "STRING"}
                }}},
                {
                    {"condition", {
                        {"field", "SOURCE_FILE"},
                        {"op", "EQUALS"},
                        {"value", "test_suite"},
                        {"value_type", "STRING"}
                    }},
                    {"negated", true}
                }
             }}
            }
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    
    EXPECT_TRUE(expr.isLogical());
    ASSERT_TRUE(expr.getLogicalOperator().has_value());
    EXPECT_EQ(*expr.getLogicalOperator(), FilterLogicalOperator::OR);
    EXPECT_EQ(expr.getExpressions().size(), 2);

    const auto& nestedAnd = expr.getExpressions()[1];
    EXPECT_TRUE(nestedAnd.isLogical());
    ASSERT_TRUE(nestedAnd.getLogicalOperator().has_value());
    EXPECT_EQ(*nestedAnd.getLogicalOperator(), FilterLogicalOperator::AND);
    EXPECT_EQ(nestedAnd.getExpressions().size(), 2);
}

TEST_F(FilterExpressionJsonTest, AndExpressionToJson) {
    FilterExpression expr = FilterExpression(FilterLogicalOperator::AND, {
        FilterExpression(createCondition(LogEntryField::LEVEL, FilterOperator::EQUALS, "ERROR")),
        FilterExpression(createCondition(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "database"))
    });

    nlohmann::json j;
    to_json(j, expr);

    EXPECT_EQ(j["operator"], "AND");
    ASSERT_TRUE(j["operands"].is_array());
    EXPECT_EQ(j["operands"].size(), 2);
    EXPECT_EQ(j["operands"][0]["condition"]["value"].get<std::string>(), "ERROR");
    EXPECT_EQ(j["operands"][1]["condition"]["value"].get<std::string>(), "database");
}

TEST_F(FilterExpressionJsonTest, OrExpressionToJson) {
    FilterExpression expr = FilterExpression(FilterLogicalOperator::OR, {
        FilterExpression(createCondition(LogEntryField::LEVEL, FilterOperator::EQUALS, "WARN")),
        FilterExpression(createCondition(LogEntryField::LEVEL, FilterOperator::EQUALS, "FATAL"))
    });

    nlohmann::json j;
    to_json(j, expr);

    EXPECT_EQ(j["operator"], "OR");
    ASSERT_TRUE(j["operands"].is_array());
    EXPECT_EQ(j["operands"].size(), 2);
}

TEST_F(FilterExpressionJsonTest, NotExpressionToJson) {
    FilterExpression expr(createCondition(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "success"), true); // Negated condition
    
    nlohmann::json j;
    to_json(j, expr);
    
    ASSERT_TRUE(j.contains("condition"));
    EXPECT_EQ(j["condition"]["value"].get<std::string>(), "success");
    ASSERT_TRUE(j.contains("negated"));
    EXPECT_TRUE(j["negated"].get<bool>());

    to_json(j, FilterExpression(FilterLogicalOperator::AND, {expr, expr}, true));
    FilterExpression group;
    ASSERT_TRUE(from_json(j, group));
    EXPECT_TRUE(group.isLogical());
    EXPECT_TRUE(group.isNegated());
}

TEST_F(FilterExpressionJsonTest, NotExpressionFromJson) {
    nlohmann::json j = {
        {"condition", {
            {"field", "MESSAGE"},
            {"op", "CONTAINS"},
            {"value", "success"},
            {"value_type", "STRING"}
        }},
        {"negated", true}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    EXPECT_TRUE(expr.isCondition());
    EXPECT_TRUE(expr.isNegated());
}


TEST_F(FilterExpressionJsonTest, NestedExpressionToJson) {
    FilterExpression nestedAnd(FilterLogicalOperator::AND, {
        FilterExpression(createCondition(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "timeout")),
        FilterExpression(createCondition(LogEntryField::SOURCE_FILE, FilterOperator::EQUALS, "backend"), true) // Negated
    });

    FilterExpression expr(FilterLogicalOperator::OR, {
        FilterExpression(createCondition(LogEntryField::LEVEL, FilterOperator::EQUALS, "FATAL")),
        nestedAnd
    });

    nlohmann::json j;
    to_json(j, expr);

    EXPECT_EQ(j["operator"], "OR");
    ASSERT_EQ(j["operands"].size(), 2);
    
    const auto& nested = j["operands"][1];
    EXPECT_EQ(nested["operator"], "AND");
    ASSERT_EQ(nested["operands"].size(), 2);
    EXPECT_EQ(nested["operands"][0]["condition"]["value"].get<std::string>(), "timeout");
    EXPECT_TRUE(nested["operands"][1].contains("negated"));
    EXPECT_TRUE(nested["operands"][1]["negated"].get<bool>());
}

TEST_F(FilterExpressionJsonTest, FromJsonInvalidLogicalOperator) {
    nlohmann::json j = {
        {"operator", "XOR"},
        {"operands", {
            {{"condition", {{"field", "MESSAGE"}, {"op", "CONTAINS"}, {"value", "test"}, {"value_type", "STRING"}}}}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_NE(result.error().message.find("Unknown logical operator"), std::string::npos);
    EXPECT_EQ(result.error().jsonPath, "/operator");
}

TEST_F(FilterExpressionJsonTest, FromJsonInvalidConditionOperator) {
    nlohmann::json j = {
        {"condition", {
            {"field", "MESSAGE"},
            {"op", "IS_LIKE_TOTALLY"},
            {"value", "test"},
            {"value_type", "STRING"}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().jsonPath, "/condition/op");
}

TEST_F(FilterExpressionJsonTest, RejectsUnknownKeyInNestedCondition) {
    const auto j = nlohmann::json::parse(R"({
        "operator": "AND",
        "operands": [{"condition": {"field": "message", "op": "IS_PRESENT", "casesensitive": true}}]
    })");
    FilterExpression expr;
    const auto result = from_json(j, expr);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().jsonPath, "/operands[0]/condition/casesensitive");
    EXPECT_NE(result.error().message.find("Unknown key 'casesensitive' in FilterCondition"), std::string::npos);
}

TEST_F(FilterExpressionJsonTest, FromJsonTakesAnUnknownNameAsCustomField) {
    nlohmann::json j = {
        {"condition", {
            {"field", "NOT_A_REAL_FIELD"},
            {"op", "EQUALS"},
            {"value", "test"},
            {"value_type", "STRING"}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_TRUE(result.has_value());
    const auto& cond = expr.getCondition();
    ASSERT_TRUE(cond.has_value());
    EXPECT_EQ(cond->field, LogEntryField::CUSTOM);
    ASSERT_TRUE(cond->customField.has_value());
    EXPECT_EQ(cond->customField.value(), "NOT_A_REAL_FIELD");
}

TEST_F(FilterExpressionJsonTest, FromJsonMissingOperands) {
    nlohmann::json j = {
        {"operator", "AND"}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_NE(result.error().message.find("requires 'operands' array"), std::string::npos);
    EXPECT_EQ(result.error().jsonPath, "/operands");
}

TEST_F(FilterExpressionJsonTest, FromJsonMissingConditionField) {
    nlohmann::json j = {
        {"condition", {
            {"op", "EQUALS"},
            {"value", "test"},
            {"value_type", "STRING"}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().jsonPath, "/condition/field");
}


TEST_F(FilterExpressionJsonTest, FromJsonNestedErrorPath) {
    nlohmann::json j = {
        {"operator", "AND"},
        {"operands", {
            {{"condition", {
                {"field", "LEVEL"},
                {"op", "EQUALS"},
                {"value", "ERROR"},
                {"value_type", "STRING"}
            }}},
            {{"operator", "OR"},
             {"operands", {
                {{"condition", {
                    {"field", "MESSAGE"},
                    {"op", "INVALID_OP"},
                    {"value", "timeout"},
                    {"value_type", "STRING"}
                }}}
             }}
            }
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().jsonPath, "/operands[1]/operands[0]/condition/op");
}

TEST_F(FilterExpressionJsonTest, EmptyExpressionRoundTrip) {
    FilterExpression original = FilterExpression::makeEmpty();
    nlohmann::json j;
    to_json(j, original);
    
    EXPECT_TRUE(j.is_object());
    EXPECT_TRUE(j.empty());

    FilterExpression deserialized;
    auto result = from_json(j, deserialized);
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    EXPECT_EQ(deserialized.getType(), FilterExpression::ExpressionType::EMPTY);
    EXPECT_FALSE(deserialized.isNegated());

    // Null JSON also deserializes as an empty expression
    FilterExpression fromNull;
    result = from_json(nlohmann::json(nullptr), fromNull);
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    EXPECT_EQ(fromNull.getType(), FilterExpression::ExpressionType::EMPTY);
    EXPECT_FALSE(fromNull.isNegated());

    // Test negated empty
    FilterExpression originalNegated = FilterExpression::makeEmpty(true);
    j.clear();
    to_json(j, originalNegated);
    EXPECT_TRUE(j.is_object());
    EXPECT_TRUE(j.contains("negated"));
    EXPECT_TRUE(j["negated"].get<bool>());

    FilterExpression deserializedNegated;
    result = from_json(j, deserializedNegated);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(deserializedNegated.getType(), FilterExpression::ExpressionType::EMPTY);
    EXPECT_TRUE(deserializedNegated.isNegated());
}

TEST_F(FilterExpressionJsonTest, MaxRecursionDepthIsInclusive) {
    nlohmann::json j;
    nlohmann::json* current = &j;
    for (size_t i = 0; i < MAX_JSON_RECURSION_DEPTH; ++i) {
        (*current)["operator"] = "AND";
        (*current)["operands"] = nlohmann::json::array();
        (*current)["operands"].push_back(nlohmann::json::object());
        current = &((*current)["operands"][0]);
    }
    (*current)["condition"] = {
        {"field", "MESSAGE"},
        {"op", "CONTAINS"},
        {"value", "test"},
        {"value_type", "STRING"}
    };

    FilterExpression expr;
    ASSERT_TRUE(from_json(j, expr));
    auto result = from_json({{"operator", "AND"}, {"operands", nlohmann::json::array({j})}}, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_NE(result.error().message.find("Maximum recursion depth exceeded"), std::string::npos);
}

TEST_F(FilterExpressionJsonTest, OperatorAliasesRoundTripWithTheirOriginalMeaning) {
    for (const auto& [alias, canonical] : {
             std::pair{"lte", "LESS_THAN_OR_EQUAL"},
             std::pair{"GtE", "GREATER_THAN_OR_EQUAL"},
             std::pair{"LESS_THAN_OR_EQUALS", "LESS_THAN_OR_EQUAL"},
             std::pair{"GREATER_THAN_OR_EQUALS", "GREATER_THAN_OR_EQUAL"},
             std::pair{"REGEX_MATCH", "REGEX"}}) {
        SCOPED_TRACE(alias);
        const auto op = fromStringToFilterOperator(alias);
        ASSERT_TRUE(op);
        EXPECT_EQ(toString(*op), canonical);
    }
}

TEST_F(FilterExpressionJsonTest, OnlyCanonicalNamesAndSharedAliasesAreAccepted) {
    for (int i = 0; i <= static_cast<int>(FilterOperator::IS_NOT_NULL); ++i) {
        const auto op = static_cast<FilterOperator>(i);
        EXPECT_EQ(fromStringToFilterOperator(toString(op)), op) << i;
    }
    for (const auto* word : {"", "=", "EQ", "CT", "rx", "EXISTS", "IS NOT NULL"}) {
        EXPECT_FALSE(fromStringToFilterOperator(word)) << word;
    }
    EXPECT_EQ(toString(static_cast<FilterOperator>(255)), "UNKNOWN_OPERATOR");
}

TEST_F(FilterExpressionJsonTest, IncompleteConditionsFailValidationBeforeEvaluation) {
    const auto custom = createCondition(LogEntryField::CUSTOM, FilterOperator::EQUALS, "x");
    const auto time = createCondition(LogEntryField::TIMESTAMP, FilterOperator::EQUALS,
                                      std::string("2026-01-01"), FilterValueType::DATETIME);
    EXPECT_FALSE(FilterExpression(custom).validate());
    EXPECT_FALSE(FilterExpression(time).validate());
}

TEST_F(FilterExpressionJsonTest, EmptyOperandsArrayFails) {
    nlohmann::json j = {
        {"operator", "AND"},
        {"operands", nlohmann::json::array()}
    };
    
    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_NE(result.error().message.find("'operands' array cannot be empty"), std::string::npos);
    EXPECT_EQ(result.error().jsonPath, "/operands");
}

TEST_F(FilterExpressionJsonTest, IntegerConditionFromJson) {
    nlohmann::json j = {
        {"condition", {
            {"field", "PID"},
            {"op", "GREATER_THAN"},
            {"value", 12345},
            {"value_type", "INT"}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_TRUE(result.has_value()) << result.error().toString();

    const auto& cond = expr.getCondition();
    ASSERT_TRUE(cond.has_value());
    EXPECT_EQ(cond->field, LogEntryField::ID);
    EXPECT_EQ(cond->op, FilterOperator::GREATER_THAN);
    EXPECT_EQ(std::get<int64_t>(cond->value), 12345);
}

TEST_F(FilterExpressionJsonTest, ValueTypeMismatchError) {
    nlohmann::json j = {
        {"condition", {
            {"field", "PID"},
            {"op", "EQUALS"},
            {"value", "not-a-number"},
            {"value_type", "INT"}
        }}
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_NE(result.error().message.find("mismatch"), std::string::npos);
    EXPECT_EQ(result.error().jsonPath, "/condition/value");
}

TEST_F(FilterExpressionJsonTest, NonBooleanNegatedError) {
    nlohmann::json j = {
        {"condition", {
            {"field", "MESSAGE"},
            {"op", "CONTAINS"},
            {"value", "test"},
            {"value_type", "STRING"}
        }},
        {"negated", "false"} // Invalid, should be a boolean
    };

    FilterExpression expr;
    auto result = from_json(j, expr);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().jsonPath, "/negated");
}

TEST_F(FilterExpressionJsonTest, VariousTypesRoundTrip) {
    auto ratio = createCondition(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, 3.14, FilterValueType::DOUBLE);
    ratio.customField = "ratio";
    FilterExpression expr = FilterExpression(FilterLogicalOperator::OR, {
        FilterExpression(createCondition(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "error")),
        FilterExpression(createCondition(LogEntryField::ID, FilterOperator::EQUALS, 42, FilterValueType::INT)),
        FilterExpression(ratio, true)
    });

    nlohmann::json j;
    to_json(j, expr);

    FilterExpression deserialized;
    auto result = from_json(j, deserialized);
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    
    EXPECT_TRUE(deserialized.isLogical());
    ASSERT_TRUE(deserialized.getLogicalOperator().has_value());
    EXPECT_EQ(*deserialized.getLogicalOperator(), FilterLogicalOperator::OR);
    
    const auto& operands = deserialized.getExpressions();
    ASSERT_EQ(operands.size(), 3);

    const auto& cond1 = operands[0].getCondition();
    ASSERT_TRUE(cond1.has_value());
    EXPECT_EQ(std::get<std::string>(cond1->value), "error");

    const auto& cond2 = operands[1].getCondition();
    ASSERT_TRUE(cond2.has_value());
    EXPECT_EQ(std::get<int64_t>(cond2->value), 42);

    const auto& cond3 = operands[2].getCondition();
    ASSERT_TRUE(cond3.has_value());
    EXPECT_DOUBLE_EQ(std::get<double>(cond3->value), 3.14);
    EXPECT_EQ(cond3->customField, "ratio");
    EXPECT_TRUE(operands[2].isNegated());
}

TEST_F(FilterExpressionJsonTest, MalformedExpressionsReturnErrors) {
    const nlohmann::json validCondition = {
        {"field", "MESSAGE"},
        {"op", "CONTAINS"},
        {"value", "error"},
        {"value_type", "STRING"}
    };

    // Condition that is not an object
    {
        FilterExpression expr;
        auto res = from_json({{"condition", "not-an-object"}}, expr);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, Code::InvalidArgument);
        EXPECT_EQ(res.error().jsonPath, "/condition");
        EXPECT_NE(res.error().message.find("condition"), std::string::npos);
    }

    // Numeric operator
    {
        FilterExpression expr;
        auto res = from_json({{"operator", 42}, {"operands", nlohmann::json::array({{{"condition", validCondition}}})}}, expr);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, Code::InvalidArgument);
        EXPECT_EQ(res.error().jsonPath, "/operator");
        EXPECT_NE(res.error().message.find("operator"), std::string::npos);
    }

    // Misspelt key at root and nested inside operands
    {
        FilterExpression expr;
        auto res = from_json({{"operater", "AND"}, {"operands", nlohmann::json::array({{{"condition", validCondition}}})}}, expr);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, Code::InvalidArgument);
        EXPECT_EQ(res.error().jsonPath, "/operater");
        EXPECT_NE(res.error().message.find("operater"), std::string::npos);
    }
    {
        FilterExpression expr;
        nlohmann::json nested = {
            {"operator", "AND"},
            {"operands", nlohmann::json::array({{{"operater", "OR"}}})}
        };
        auto res = from_json(nested, expr);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, Code::InvalidArgument);
        EXPECT_EQ(res.error().jsonPath, "/operands[0]/operater");
        EXPECT_NE(res.error().message.find("operater"), std::string::npos);
    }

    // Object with both condition and operator
    {
        FilterExpression expr;
        nlohmann::json both = {
            {"condition", validCondition},
            {"operator", "AND"},
            {"operands", nlohmann::json::array({{{"condition", validCondition}}})}
        };
        auto res = from_json(both, expr);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, Code::InvalidArgument);
        EXPECT_EQ(res.error().jsonPath, "/operator");
    }

    // Object with operands but no operator
    {
        FilterExpression expr;
        auto res = from_json({{"operands", nlohmann::json::array({{{"condition", validCondition}}})}}, expr);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, Code::InvalidArgument);
        EXPECT_EQ(res.error().jsonPath, "/operands");
    }

    // Non-object, non-null root value
    for (const nlohmann::json& bad : {nlohmann::json("text"), nlohmann::json(123), nlohmann::json::array()}) {
        FilterExpression expr;
        auto res = from_json(bad, expr);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, Code::InvalidArgument);
        EXPECT_EQ(res.error().jsonPath, "/");
    }
}

TEST_F(FilterExpressionJsonTest, RegexConditionExpressionRoundTrip) {
    FilterCondition cond(LogEntryField::MESSAGE, FilterOperator::REGEX, std::string("err-[0-9]+"), FilterValueType::REGEX, false);
    ASSERT_TRUE(cond.compileRegex().has_value());
    FilterExpression original(cond);

    nlohmann::json j;
    to_json(j, original);
    ASSERT_EQ(j["condition"]["value_type"], "REGEX");

    FilterExpression deserialized;
    auto res = from_json(j, deserialized);
    ASSERT_TRUE(res.has_value()) << res.error().toString();
    ASSERT_TRUE(deserialized.isCondition());
    ASSERT_TRUE(deserialized.getCondition()->compiledRegex.has_value());
    EXPECT_EQ(deserialized.getCondition()->valueType, FilterValueType::REGEX);

    LogEntry matching;
    matching.message = "Failure ERR-42 occurred";
    LogEntry nonMatching;
    nonMatching.message = "All good";
    EXPECT_TRUE(deserialized.evaluate(matching).value_or(false));
    EXPECT_FALSE(deserialized.evaluate(nonMatching).value_or(true));
}
