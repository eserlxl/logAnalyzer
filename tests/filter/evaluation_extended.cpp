// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"
#include "filter/condition_evaluation.h"
#include "filter/parser.h"

using namespace filter;

namespace {
    // Helper to create a FilterExpression from a JSON object
    // This is the preferred way to test conditions, as it exercises the full
    // from_json -> pre-computation -> evaluation pipeline.
    filter::FilterExpression createExprFromJson(const nlohmann::json& j) {
        filter::FilterCondition cond;
        auto result = filter::from_json(j, cond);
        if (!result) {
            // Fail the test if JSON parsing fails, to see the error.
            ADD_FAILURE() << "Failed to parse FilterCondition from JSON: " << result.error().toString();
        }
        return filter::FilterExpression::create(cond);
    }
}

// --- Extended Evaluation Tests for Iteration 2 ---

TEST_F(FilterTestFixture, EvaluateLogLevelComparison) {
    auto entryInfo = createLogEntry(LogLevel::INFO, "Info message");
    auto entryWarn = createLogEntry(LogLevel::WARNING, "Warning message");
    auto entryError = createLogEntry(LogLevel::ERROR, "Error message");

    // EQUALS
    auto exprEq = createExpr(LogEntryField::LEVEL, FilterOperator::EQUALS, "INFO", filter::FilterValueType::LOG_LEVEL);
    EXPECT_TRUE(exprEq.evaluate(entryInfo).value_or(false));
    EXPECT_FALSE(exprEq.evaluate(entryWarn).value_or(true));

    // GREATER_THAN (ERROR > WARNING)
    auto exprGt = createExpr(LogEntryField::LEVEL, FilterOperator::GREATER_THAN, "WARNING", filter::FilterValueType::LOG_LEVEL);
    EXPECT_TRUE(exprGt.evaluate(entryError).value_or(false));
    EXPECT_FALSE(exprGt.evaluate(entryWarn).value_or(true));
    EXPECT_FALSE(exprGt.evaluate(entryInfo).value_or(true));

    // LESS_THAN (INFO < WARNING)
    auto exprLt = createExpr(LogEntryField::LEVEL, FilterOperator::LESS_THAN, "WARNING", filter::FilterValueType::LOG_LEVEL);
    EXPECT_TRUE(exprLt.evaluate(entryInfo).value_or(false));
    EXPECT_FALSE(exprLt.evaluate(entryWarn).value_or(true));
    EXPECT_FALSE(exprLt.evaluate(entryError).value_or(true));

    // GREATER_THAN_OR_EQUAL
    auto exprGte = createExpr(LogEntryField::LEVEL, FilterOperator::GREATER_THAN_OR_EQUAL, "WARNING", filter::FilterValueType::LOG_LEVEL);
    EXPECT_TRUE(exprGte.evaluate(entryError).value_or(false));
    EXPECT_TRUE(exprGte.evaluate(entryWarn).value_or(false));
    EXPECT_FALSE(exprGte.evaluate(entryInfo).value_or(true));
}

TEST_F(FilterTestFixture, CaseInsensitiveEqualityRespectsTheLevelValueType) {
    const auto entry = createLogEntry(LogLevel::WARNING, "request", "app.log", {{"severity", "INFO"}});
    for (const auto op : {FilterOperator::EQUALS_I, FilterOperator::NOT_EQUALS_I}) {
        SCOPED_TRACE(toString(op));
        const bool equal = op == FilterOperator::EQUALS_I;
        const auto check = [&](const FilterCondition& condition, bool expected) {
            ASSERT_TRUE(condition.validate());
            EXPECT_EQ(evaluateCondition(condition, entry), expected);
            EXPECT_EQ(FilterExpression(condition).evaluate(entry), expected);
        };
        const auto invalid = createCondition(LogEntryField::LEVEL, op, "EROR", FilterValueType::AUTO);
        EXPECT_FALSE(invalid.validate());
        check(createCondition(LogEntryField::LEVEL, op, "warn", FilterValueType::AUTO), equal);
        check(createCondition(LogEntryField::LEVEL, op, "warn"), !equal);
        check(createCondition(LogEntryField::LEVEL, op, "warning"), equal);
        check(createCondition(LogEntryField::LEVEL, op, "foo"), !equal);
        check(createCondition(LogEntryField::CUSTOM, op, "info", FilterValueType::LOG_LEVEL, true, "severity"), equal);
    }
}

TEST_F(FilterTestFixture, AutomaticLevelComparisonsFollowTheOrderOfLevels) {
    const auto matches = [&](LogLevel level, FilterOperator op, const std::string& value) {
        const auto condition = createCondition(LogEntryField::LEVEL, op, value, FilterValueType::AUTO);
        EXPECT_TRUE(condition.validate());
        return evaluateCondition(condition, createLogEntry(level, "request"));
    };
    EXPECT_EQ(matches(LogLevel::ERROR, FilterOperator::GREATER_THAN, "WARNING"), true);
    EXPECT_EQ(matches(LogLevel::DEBUG, FilterOperator::LESS_THAN, "INFO"), true);
    EXPECT_EQ(matches(LogLevel::WARNING, FilterOperator::EQUALS, "warn"), true);
    EXPECT_EQ(matches(LogLevel::WARNING, FilterOperator::CONTAINS, "WARN"), true);
    EXPECT_FALSE(createCondition(LogEntryField::LEVEL, FilterOperator::GREATER_THAN, "EROR", FilterValueType::AUTO).validate());
}

TEST_F(FilterTestFixture, EvaluateAutoTypeInferenceFromJson) {
    auto entryInt = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "123"}});
    auto entryDbl = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "123.45"}});
    auto entryBool = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "true"}});
    auto entryStr = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "hello"}});

    // AUTO INT
    auto exprInt = createExprFromJson({{"field", "value"}, {"op", "EQUALS"}, {"value", 123}, {"value_type", "AUTO"}});
    EXPECT_TRUE(exprInt.evaluate(entryInt).value_or(false));
    EXPECT_FALSE(exprInt.evaluate(entryDbl).value_or(true)); // Type mismatch should be false, not error

    // AUTO DOUBLE
    auto exprDbl = createExprFromJson({{"field", "value"}, {"op", "EQUALS"}, {"value", 123.45}, {"value_type", "AUTO"}});
    EXPECT_TRUE(exprDbl.evaluate(entryDbl).value_or(false));
    EXPECT_FALSE(exprDbl.evaluate(entryInt).value_or(true));

    // AUTO BOOL
    auto exprBool = createExprFromJson({{"field", "value"}, {"op", "EQUALS"}, {"value", true}, {"value_type", "AUTO"}});
    EXPECT_TRUE(exprBool.evaluate(entryBool).value_or(false));
    EXPECT_FALSE(exprBool.evaluate(entryStr).value_or(true));

    // AUTO STRING
    auto exprStr = createExprFromJson({{"field", "value"}, {"op", "EQUALS"}, {"value", "hello"}, {"value_type", "AUTO"}});
    EXPECT_TRUE(exprStr.evaluate(entryStr).value_or(false));
    EXPECT_FALSE(exprStr.evaluate(entryInt).value_or(true));
    
    // AUTO without value_type key (should default to AUTO)
    auto exprAutoDefault = createExprFromJson({{"field", "value"}, {"op", "EQUALS"}, {"value", 123}});
    EXPECT_TRUE(exprAutoDefault.evaluate(entryInt).value_or(false));
}


TEST_F(FilterTestFixture, EvaluateInOperatorWithMixedTypesFromJson) {
    auto entryStr = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "hello"}});
    auto entryInt = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "123"}});
    auto entryDbl = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "45.6"}});
    auto entryBool = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "true"}});

    auto expr = createExprFromJson({
        {"field", "value"}, 
        {"op", "IN"}, 
        {"value", {"hello", 123, 45.6, true}}, 
        {"value_type", "AUTO"}
    });

    EXPECT_TRUE(expr.evaluate(entryStr).value_or(false));
    EXPECT_TRUE(expr.evaluate(entryInt).value_or(false));
    EXPECT_TRUE(expr.evaluate(entryDbl).value_or(false));
    EXPECT_TRUE(expr.evaluate(entryBool).value_or(false));
    
    // Test a value not in the list
    auto entryNotIn = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "not_in_list"}});
    EXPECT_FALSE(expr.evaluate(entryNotIn).value_or(true));
}

TEST_F(FilterTestFixture, EvaluateFloatPrecisionEdgeCases) {
    // Test with very small numbers
    auto entrySmall = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "0.000000001"}});
    auto exprSmall = createExprFromJson({{"field", "value"}, {"op", "EQUALS"}, {"value", 0.0000000011}, {"value_type", "DOUBLE"}});
    EXPECT_FALSE(exprSmall.evaluate(entrySmall).value_or(true));

    auto exprNotEqSmall = createExprFromJson({{"field", "value"}, {"op", "NOT_EQUALS"}, {"value", 0.0000000011}, {"value_type", "DOUBLE"}});
    EXPECT_TRUE(exprNotEqSmall.evaluate(entrySmall).value_or(false));

    // Test with very large numbers
    auto entryLarge = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "1234567890.123456"}});
    auto exprLarge = createExprFromJson({{"field", "value"}, {"op", "EQUALS"}, {"value", 1234567890.123457}, {"value_type", "DOUBLE"}});
    EXPECT_TRUE(exprLarge.evaluate(entryLarge).value_or(false)); // Should be almost equal

    auto entryAlmost = createLogEntry(LogLevel::INFO, "message", "test.log", {{"value", "1.0000000001"}});
    
    auto exprGtAlmost = createExprFromJson({{"field", "value"}, {"op", "GREATER_THAN"}, {"value", 1.0}, {"value_type", "DOUBLE"}});
    EXPECT_TRUE(exprGtAlmost.evaluate(entryAlmost).value_or(false));
    
    auto exprLtAlmost = createExprFromJson({{"field", "value"}, {"op", "LESS_THAN"}, {"value", 1.0000000002}, {"value_type", "DOUBLE"}});
    EXPECT_TRUE(exprLtAlmost.evaluate(entryAlmost).value_or(false));
    
    auto exprGteAlmost = createExprFromJson({{"field", "value"}, {"op", "GREATER_THAN_OR_EQUAL"}, {"value", 1.0}, {"value_type", "DOUBLE"}});
    EXPECT_TRUE(exprGteAlmost.evaluate(entryAlmost).value_or(false));
}

TEST_F(FilterTestFixture, ExplicitNumbersAndNumericStringsReportTheSameConversionError) {
    LogEntry entry;
    entry.customFields["status"] = "abc";
    const std::pair<const char*, nlohmann::json> cases[] = {{"INT", 200}, {"DOUBLE", 200.5}};
    for (const auto& [type, number] : cases) {
        SCOPED_TRACE(type);
        for (const auto& value : {number, nlohmann::json(number.dump())}) {
            auto expression = createExprFromJson({
                {"field", "status"}, {"op", "NOT_EQUALS"}, {"value", value}, {"value_type", type}
            });
            auto result = expression.evaluate(entry);
            ASSERT_FALSE(result.has_value());
            EXPECT_EQ(result.error().code, Code::ConversionError);
            EXPECT_THAT(result.error().message, ::testing::HasSubstr(type));
            EXPECT_THAT(result.error().message, ::testing::HasSubstr("abc"));
        }
    }
}

TEST_F(FilterTestFixture, DeclaredTypesCheckTheFieldInJsonAndFactoryConditions) {
    const auto check = [](const FilterCondition& condition, const std::string& invalid, const std::string& valid) {
        LogEntry entry;
        entry.message = invalid;
        const FilterExpression expression(condition);
        for (const auto& result : {evaluateCondition(condition, entry), expression.evaluate(entry)}) {
            ASSERT_FALSE(result.has_value());
            EXPECT_EQ(result.error().code, Code::ConversionError);
            EXPECT_THAT(result.error().message, ::testing::HasSubstr(toString(condition.valueType)));
            EXPECT_THAT(result.error().message, ::testing::HasSubstr(invalid));
        }
        entry.message = valid;
        EXPECT_EQ(evaluateCondition(condition, entry), true);
        EXPECT_EQ(expression.evaluate(entry), true);
    };

    const auto testType = [&](FilterValueType type, FilterOperator op, const nlohmann::json& value,
                              const std::string& text, const std::string& invalid, const std::string& valid) {
        SCOPED_TRACE(toString(type) + " " + invalid);
        FilterCondition condition;
        for (const auto& constant : {value, nlohmann::json(text)}) {
            ASSERT_TRUE(from_json({{"field", "message"}, {"op", toString(op)}, {"value", constant},
                                   {"value_type", toString(type)}}, condition));
            check(condition, invalid, valid);
        }
        const auto typed = FilterCondition::createTyped(LogEntryField::MESSAGE, op, text, type);
        ASSERT_TRUE(typed);
        check(*typed, invalid, valid);
    };
    for (const char* field : {"1.5", "1.0", "2e0", "18446744073709551616"}) {
        testType(FilterValueType::INT, FilterOperator::GREATER_THAN, 1, "1", field, "18446744073709551615");
    }
    testType(FilterValueType::BOOL, FilterOperator::EQUALS, true, "yes", "maybe", "1");
    testType(FilterValueType::BOOL, FilterOperator::NOT_EQUALS, false, "no", "maybe", "T");
    testType(FilterValueType::LOG_LEVEL, FilterOperator::EQUALS, "UNKNOWN", "unknown", "garbage", "Unknown");
    testType(FilterValueType::LOG_LEVEL, FilterOperator::NOT_EQUALS_I, "INFO", "info", "garbage", "warn");
}

TEST_F(FilterTestFixture, OperatorsHaveToFitTheStatedType) {
    const std::pair<FilterValueType, const char*> types[] = {
        {FilterValueType::STRING, "a"}, {FilterValueType::AUTO, "a"}, {FilterValueType::REGEX, "a"},
        {FilterValueType::INT, "1"}, {FilterValueType::DOUBLE, "1.5"}, {FilterValueType::BOOL, "true"},
        {FilterValueType::VERSION, "1.2.3"}, {FilterValueType::IP_ADDRESS, "10.0.0.1"},
        {FilterValueType::LOG_LEVEL, "INFO"}, {FilterValueType::DATETIME, "2026-01-01 10:00:00"}};
    for (const auto& [type, value] : types) {
        const auto entry = createLogEntry(LogLevel::INFO, value);
        for (int number = 0; number <= static_cast<int>(FilterOperator::ENDS_WITH_I); ++number) {
            const auto op = static_cast<FilterOperator>(number);
            if (op == FilterOperator::IN || op == FilterOperator::NOT_IN) continue;
            SCOPED_TRACE(toString(type) + " " + toString(op));
            auto condition = createCondition(LogEntryField::MESSAGE, op, value, type);
            nlohmann::json spec{{"field", "message"}, {"op", toString(op)}, {"value", value}, {"value_type", toString(type)}};
            if (type == FilterValueType::DATETIME) {
                condition.datetimeFormat = "%Y-%m-%d %H:%M:%S";
                spec["datetimeFormat"] = *condition.datetimeFormat;
            }
            const bool usable = evaluateCondition(condition, entry).has_value();
            EXPECT_EQ(condition.validate().has_value(), usable);
            const auto loaded = from_json(spec, condition);
            EXPECT_EQ(loaded.has_value(), usable);
            if (!loaded) EXPECT_EQ(loaded.error().jsonPath, "/op");
        }
    }
}

TEST_F(FilterTestFixture, TextOperatorsTakeNumbersAndBooleansAsText) {
    const auto entry = createLogEntry(LogLevel::INFO, "took 42.5 ms, cached=true, id 18446744073709551616");
    const auto matches = [&](const char* op, const nlohmann::json& value) {
        return createExprFromJson({{"field", "message"}, {"op", op}, {"value", value}}).evaluate(entry);
    };
    EXPECT_EQ(matches("CONTAINS", 42), true);
    EXPECT_EQ(matches("CONTAINS", 42.5), true);
    EXPECT_EQ(matches("CONTAINS", 43), false);
    EXPECT_EQ(matches("CONTAINS", true), true);
    EXPECT_EQ(matches("NOT_CONTAINS", true), false);
    EXPECT_EQ(matches("EQUALS_I", 42), false);
    for (const auto& number : {nlohmann::json(42.5), nlohmann::json(UINT64_MAX)}) {
        FilterCondition pattern;
        EXPECT_FALSE(from_json({{"field", "message"}, {"op", "REGEX"}, {"value", number}}, pattern)) << number;
    }
}

TEST_F(FilterTestFixture, OnlyDeclaredIntegersRequireIntegerSyntax) {
    LogEntry entry;
    for (const auto& number : {nlohmann::json(1), nlohmann::json(1.0), nlohmann::json("1.0")}) {
        nlohmann::json spec = {{"field", "message"}, {"op", "EQUALS"}, {"value", number}};
        entry.message = "1.0";
        EXPECT_EQ(createExprFromJson(spec).evaluate(entry), true);
        spec["value_type"] = "DOUBLE";
        EXPECT_EQ(createExprFromJson(spec).evaluate(entry), true);
        spec["value_type"] = "INT";
        FilterCondition condition;
        if (number.is_number_integer()) {
            ASSERT_TRUE(from_json(spec, condition));
            EXPECT_FALSE(evaluateCondition(condition, entry).has_value());
        } else {
            EXPECT_FALSE(from_json(spec, condition));
        }
    }
    entry.message = "maybe";
    for (const auto* op : {"EQUALS", "NOT_EQUALS"}) {
        const auto automatic = createExprFromJson({{"field", "message"}, {"op", op}, {"value", true}});
        EXPECT_EQ(automatic.evaluate(entry), std::string_view(op) == "NOT_EQUALS");
    }
}

TEST_F(FilterTestFixture, IntegerConstantsRemainExactAcrossNumericTypes) {
    LogEntry entry;
    for (const char* type : {"AUTO", "INT", "DOUBLE"}) {
        SCOPED_TRACE(type);
        const auto expression = createExprFromJson({
            {"field", "count"}, {"op", "EQUALS"}, {"value", 9007199254740993LL}, {"value_type", type}
        });
        entry.customFields["count"] = "9007199254740993";
        EXPECT_EQ(expression.evaluate(entry), true);
        entry.customFields["count"] = "9007199254740992";
        EXPECT_EQ(expression.evaluate(entry), false);
    }
    const auto negative = createExprFromJson({{"field", "count"}, {"op", "EQUALS"}, {"value", -9007199254740994.0}});
    entry.customFields["count"] = "-9007199254740994";
    EXPECT_EQ(negative.evaluate(entry), true);
    entry.customFields["count"] = "-9007199254740993";
    EXPECT_EQ(negative.evaluate(entry), false);
}

TEST_F(FilterTestFixture, JsonTextEqualityIgnoresCaseByDefault) {
    LogEntry entry;
    entry.message = "OK";
    for (const bool sensitive : {false, true}) {
        nlohmann::json condition{{"field", "message"}, {"op", "EQUALS"}, {"value", "ok"}};
        if (sensitive) condition["caseSensitive"] = true;
        EXPECT_EQ(createExprFromJson(condition).evaluate(entry), !sensitive);
        condition["op"] = "NOT_EQUALS";
        EXPECT_EQ(createExprFromJson(condition).evaluate(entry), sensitive);
    }
}

TEST_F(FilterTestFixture, ExplicitStringBoundsAlwaysCompareText) {
    const auto check = [&](const char* field, const char* op, const char* bound, bool sensitive, bool expected) {
        SCOPED_TRACE(op);
        const auto expression = createExprFromJson({
            {"field", "message"}, {"op", op}, {"value", bound}, {"value_type", "STRING"}, {"caseSensitive", sensitive}
        });
        EXPECT_EQ(expression.evaluate(createLogEntry(LogLevel::INFO, field)), expected);
    };
    for (bool sensitive : {false, true}) {
        SCOPED_TRACE(sensitive);
        check("a", "LESS_THAN", "b", sensitive, true);
        check("10", "LESS_THAN", "2", sensitive, true);
        check("2", "GREATER_THAN", "10", sensitive, true);
        check("A", "LESS_THAN", "a", sensitive, sensitive);
        check("a", "GREATER_THAN", "A", sensitive, sensitive);
        check("a", "LTE", "A", sensitive, !sensitive);
        check("A", "GTE", "a", sensitive, !sensitive);
    }
}

TEST_F(FilterTestFixture, EvaluateExplicitCaseInsensitiveOperators) {
    auto entry = createLogEntry(LogLevel::INFO, "Hello World", "test.log");

    // EQUALS_I
    auto exprEqI = createExprFromJson({{"field", "message"}, {"op", "EQUALS_I"}, {"value", "hello world"}});
    EXPECT_TRUE(exprEqI.evaluate(entry).value_or(false));
    
    // NOT_EQUALS_I
    auto exprNotEqI = createExprFromJson({{"field", "message"}, {"op", "NOT_EQUALS_I"}, {"value", "hello world"}});
    EXPECT_FALSE(exprNotEqI.evaluate(entry).value_or(true));

    // CONTAINS_I
    auto exprContainsI = createExprFromJson({{"field", "message"}, {"op", "CONTAINS_I"}, {"value", "WORLD"}});
    EXPECT_TRUE(exprContainsI.evaluate(entry).value_or(false));

    // NOT_CONTAINS_I
    auto exprNotContainsI = createExprFromJson({{"field", "message"}, {"op", "NOT_CONTAINS_I"}, {"value", "WORLD"}});
    EXPECT_FALSE(exprNotContainsI.evaluate(entry).value_or(true));

    // STARTS_WITH_I
    auto exprStartsI = createExprFromJson({{"field", "message"}, {"op", "STARTS_WITH_I"}, {"value", "HeLLo"}});
    EXPECT_TRUE(exprStartsI.evaluate(entry).value_or(false));
    
    // ENDS_WITH_I
    auto exprEndsI = createExprFromJson({{"field", "message"}, {"op", "ENDS_WITH_I"}, {"value", "WoRlD"}});
    EXPECT_TRUE(exprEndsI.evaluate(entry).value_or(false));
}


TEST_F(FilterTestFixture, EvaluateNullAliases) {
    LogEntry entryWithHost;
    entryWithHost.host = "server-1";
    LogEntry entryWithoutHost;
    entryWithoutHost.host = std::nullopt;

    // IS_NULL (alias for IS_ABSENT)
    auto exprIsNull = createExprFromJson({{"field", "host"}, {"op", "IS_NULL"}});
    EXPECT_TRUE(exprIsNull.evaluate(entryWithoutHost).value_or(false));
    EXPECT_FALSE(exprIsNull.evaluate(entryWithHost).value_or(true));

    // IS_NOT_NULL (alias for IS_PRESENT)
    auto exprIsNotNull = createExprFromJson({{"field", "host"}, {"op", "IS_NOT_NULL"}});
    EXPECT_TRUE(exprIsNotNull.evaluate(entryWithHost).value_or(false));
    EXPECT_FALSE(exprIsNotNull.evaluate(entryWithoutHost).value_or(true));
}

TEST_F(FilterTestFixture, CaseInsensitiveOperatorsOverrideRegexCaseSensitivity) {
    const auto entry = createLogEntry(LogLevel::INFO, "RETRY");
    const std::pair<FilterOperator, bool> cases[] = {
        {FilterOperator::EQUALS_I, true}, {FilterOperator::NOT_EQUALS_I, false},
        {FilterOperator::CONTAINS_I, true}, {FilterOperator::NOT_CONTAINS_I, false},
        {FilterOperator::CONTAINS, false}, {FilterOperator::NOT_CONTAINS, true},
        {FilterOperator::EQUALS, false}, {FilterOperator::NOT_EQUALS, true},
    };
    for (const auto& [op, expected] : cases) {
        SCOPED_TRACE(toString(op));
        auto condition = createCondition(LogEntryField::MESSAGE, op, "^retry$", FilterValueType::REGEX, true);
        EXPECT_EQ(evaluateCondition(condition, entry), expected);
        const FilterExpression expression(condition);
        ASSERT_TRUE(expression.validate());
        EXPECT_EQ(expression.evaluate(entry), expected);
        ASSERT_TRUE(condition.compileRegex());
        EXPECT_EQ(evaluateCondition(condition, entry), expected);
    }
}

TEST_F(FilterTestFixture, NegativeRegexComparisonsInvertOnlySuccessfulMatches) {
    const auto retry = createLogEntry(LogLevel::INFO, "retry");
    const auto ok = createLogEntry(LogLevel::INFO, "ok");
    const std::pair<FilterOperator, FilterOperator> pairs[] = {
        {FilterOperator::EQUALS, FilterOperator::NOT_EQUALS},
        {FilterOperator::CONTAINS, FilterOperator::NOT_CONTAINS},
        {FilterOperator::EQUALS_I, FilterOperator::NOT_EQUALS_I},
        {FilterOperator::CONTAINS_I, FilterOperator::NOT_CONTAINS_I},
    };
    for (const auto& [positive, negative] : pairs) {
        SCOPED_TRACE(toString(negative));
        const auto include = createExpr(LogEntryField::MESSAGE, positive, "^retry$", FilterValueType::REGEX);
        const auto exclude = createExpr(LogEntryField::MESSAGE, negative, "^retry$", FilterValueType::REGEX);
        EXPECT_EQ(include.evaluate(retry), true);
        EXPECT_EQ(include.evaluate(ok), false);
        EXPECT_EQ(exclude.evaluate(retry), false);
        EXPECT_EQ(exclude.evaluate(ok), true);
        const auto missing = createExpr(LogEntryField::HOST, negative, "^retry$", FilterValueType::REGEX);
        EXPECT_EQ(missing.evaluate(ok), false);
        const auto invalid = createExpr(LogEntryField::MESSAGE, negative, "[", FilterValueType::REGEX);
        const auto result = invalid.evaluate(ok);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, Code::InvalidRegex);
    }
}

TEST_F(FilterTestFixture, EvaluateInvalidRegexError) {
    auto entry = createLogEntry(LogLevel::INFO, "any message");
    
    nlohmann::json j = {
        {"field", "message"},
        {"op", "REGEX"},
        {"value", "["} // Invalid regex pattern
    };

    filter::FilterCondition cond;
    auto result = filter::from_json(j, cond);

    // The error should be caught during parsing/pre-computation
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidRegex);
    EXPECT_THAT(result.error().message, ::testing::HasSubstr("Invalid regex pattern"));
}

TEST_F(FilterTestFixture, EvaluateRawStructuredField) {
    LogEntry withData = createLogEntry(LogLevel::INFO, "Message");
    withData.structuredData = "status=ready";
    LogEntry withoutData = createLogEntry(LogLevel::INFO, "Message");

    auto present = parseQuery("structured_field is present");
    auto absent = parseQuery("structured_field is absent");
    auto contains = parseQuery("structured_field contains 'status=ready'");
    ASSERT_TRUE(present.has_value());
    ASSERT_TRUE(absent.has_value());
    ASSERT_TRUE(contains.has_value());

    EXPECT_TRUE(present->evaluate(withData).value_or(false));
    EXPECT_FALSE(present->evaluate(withoutData).value_or(true));
    EXPECT_FALSE(absent->evaluate(withData).value_or(true));
    EXPECT_TRUE(absent->evaluate(withoutData).value_or(false));
    EXPECT_TRUE(contains->evaluate(withData).value_or(false));
    EXPECT_FALSE(contains->evaluate(withoutData).value_or(true));
}
