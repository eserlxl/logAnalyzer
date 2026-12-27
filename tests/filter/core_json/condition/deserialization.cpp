// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2024 Eser KUBALI

#include <gtest/gtest.h>
#include "filter_json_fixture.h"
#include "core/log/types.h"
#include "filter/expression.h"
#include <limits>
#include <nlohmann/json.hpp>

using namespace filter;

// Without a path the published function returned a plain optional: an old call must not get the new meaning silently.
template <typename... Args>
concept ReadsOptionalFlag = requires(Args... args) { FilterJsonUtils::getOptional<bool>(args...); };
static_assert(!ReadsOptionalFlag<nlohmann::json, std::string>);
static_assert(ReadsOptionalFlag<nlohmann::json, std::string, std::string>);

// --- from_json Deserialization Failure Tests ---

TEST_F(FilterJsonTest, FromJsonFailureMissingField) {
    nlohmann::json j = {
        {"op", "CONTAINS"},
        {"value", "warning"},
        {"value_type", "STRING"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
}

TEST_F(FilterJsonTest, FromJsonFailureEmptyField) {
    nlohmann::json j = {
        {"field", ""},
        {"op", "EQUALS"},
        {"value", "value"},
        {"value_type", "STRING"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Field name cannot be empty.");
}

TEST_F(FilterJsonTest, FromJsonFailureInvalidOp) {
    nlohmann::json j = {
        {"field", "message"},
        {"op", "INVALID_OPERATOR"},
        {"value", "value"},
        {"value_type", "STRING"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Unrecognized operator: INVALID_OPERATOR");
}


TEST_F(FilterJsonTest, FromJsonFailureMissingValue) {
    nlohmann::json j = {
        {"field", "message"},
        {"op", "CONTAINS"},
        {"value_type", "STRING"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
}

TEST_F(FilterJsonTest, FromJsonDefaultsToAutoWhenValueTypeMissing) {
    nlohmann::json j = {
        {"field", "message"},
        {"op", "CONTAINS"},
        {"value", "some_value"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(fc.valueType, FilterValueType::AUTO);
}

TEST_F(FilterJsonTest, CaseInsensitiveLevelEqualityHonorsValueType) {
    for (const char* op : {"EQUALS_I", "NOT_EQUALS_I"}) {
        SCOPED_TRACE(op);
        nlohmann::json j = {{"field", "level"}, {"op", op}, {"value", "EROR"}};
        FilterCondition condition;
        for (const char* type : {"", "AUTO", "LOG_LEVEL"}) {
            if (*type) j["value_type"] = type;
            const auto invalid = from_json(j, condition, "/condition");
            ASSERT_FALSE(invalid);
            EXPECT_EQ(invalid.error().code, Code::InvalidArgument);
            EXPECT_EQ(invalid.error().message, "Unknown log level: EROR");
            EXPECT_EQ(invalid.error().jsonPath, "/condition/value");
        }
        j["value_type"] = "STRING";
        ASSERT_TRUE(from_json(j, condition));
        EXPECT_EQ(condition.valueType, FilterValueType::STRING);
        j["value_type"] = "AUTO";
        j["value"] = "warn";
        ASSERT_TRUE(from_json(j, condition));
        EXPECT_EQ(condition.valueType, FilterValueType::LOG_LEVEL);
    }
}

TEST_F(FilterJsonTest, NumericConstantsKeepAutomaticTypingOnRoundTrip) {
    for (const auto& value : {nlohmann::json(200), nlohmann::json(200.5)}) {
        FilterCondition condition;
        ASSERT_TRUE(from_json({{"field", "status"}, {"op", "NOT_EQUALS"}, {"value", value}}, condition));
        EXPECT_EQ(condition.valueType, FilterValueType::AUTO);
        const nlohmann::json serialized = condition;
        EXPECT_EQ(serialized.at("value_type"), "AUTO");
        EXPECT_EQ(serialized.at("value"), value);
    }
}

TEST_F(FilterJsonTest, NumericSetMembersKeepTheirPrecision) {
    FilterCondition condition;
    ASSERT_TRUE(from_json({{"field", "price"}, {"op", "IN"}, {"value", {12345.67, 18446744073709551615ULL}}}, condition));
    const std::vector<std::string> expected{"12345.67", "18446744073709551615"};
    EXPECT_EQ(std::get<std::vector<std::string>>(condition.value), expected);
}

TEST_F(FilterJsonTest, FromJsonFailureInvalidValueTypeInt) {
    nlohmann::json j = {
        {"field", "message"},
        {"op", "CONTAINS"},
        {"value", "warning"},
        {"value_type", 99},
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Invalid integer for 'value_type'.");
}

TEST_F(FilterJsonTest, FromJsonFailureNonFiniteFloatValue) {
    nlohmann::json j_nan = {
        {"field", "message"},
        {"op", "EQUALS"},
        {"value", "nan"},
        {"value_type", "FLOAT"},
    };
    FilterCondition fc_nan;
    auto result_nan = from_json(j_nan, fc_nan);
    ASSERT_FALSE(result_nan.has_value());
    EXPECT_EQ(result_nan.error().code, Code::InvalidArgument);
    EXPECT_EQ(result_nan.error().message, "Invalid float value: nan");

    nlohmann::json j_inf = {
        {"field", "message"},
        {"op", "EQUALS"},
        {"value", "inf"},
        {"value_type", "DOUBLE"},
    };
    FilterCondition fc_inf;
    auto result_inf = from_json(j_inf, fc_inf);
    ASSERT_FALSE(result_inf.has_value());
    EXPECT_EQ(result_inf.error().code, Code::InvalidArgument);
    EXPECT_EQ(result_inf.error().message, "Invalid float value: inf");
}

TEST_F(FilterJsonTest, FromJsonFailureWhitespacePaddedNumericValue) {
    nlohmann::json j_int = {
        {"field", "line_number"},
        {"op", "EQUALS"},
        {"value", " 42"},
        {"value_type", "INT"},
    };
    FilterCondition fc_int;
    auto result_int = from_json(j_int, fc_int);
    ASSERT_FALSE(result_int.has_value());
    EXPECT_EQ(result_int.error().code, Code::InvalidArgument);
    EXPECT_EQ(result_int.error().message, "Type mismatch: value ' 42' is not a valid integer.");

    nlohmann::json j_float = {
        {"field", "message"},
        {"op", "EQUALS"},
        {"value", "1.23 "},
        {"value_type", "FLOAT"},
    };
    FilterCondition fc_float;
    auto result_float = from_json(j_float, fc_float);
    ASSERT_FALSE(result_float.has_value());
    EXPECT_EQ(result_float.error().code, Code::InvalidArgument);
    EXPECT_EQ(result_float.error().message, "Invalid float value: 1.23 ");
}

TEST_F(FilterJsonTest, FromJsonFailurePlusPrefixedIntValue) {
    nlohmann::json j = {
        {"field", "line_number"},
        {"op", "EQUALS"},
        {"value", "+42"},
        {"value_type", "INT"},
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Type mismatch: value '+42' is not a valid integer.");
}

// --- Additional from_json Deserialization Failure Tests ---

TEST_F(FilterJsonTest, InvalidIpAndVersionReportTheConditionValue) {
    for (const char* type : {"IP_ADDRESS", "VERSION"}) {
        SCOPED_TRACE(type);
        FilterCondition condition;
        const auto result = from_json({
            {"field", "client"}, {"op", "EQUALS"}, {"value_type", type}, {"value", "not-an-ip"}
        }, condition, "/condition");
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, Code::InvalidArgument);
        EXPECT_EQ(result.error().jsonPath, "/condition/value");
        EXPECT_NE(result.error().message.find("not-an-ip"), std::string::npos);
    }
}

TEST_F(FilterJsonTest, ValidateChecksTextValuesWithoutDeserialization) {
    for (auto type : {FilterValueType::IP_ADDRESS, FilterValueType::VERSION, FilterValueType::DATETIME,
                      FilterValueType::INT, FilterValueType::DOUBLE, FilterValueType::BOOL}) {
        SCOPED_TRACE(toString(type));
        FilterCondition condition(LogEntryField::MESSAGE, FilterOperator::EQUALS, "bad-value", type, false, "%Y-%m-%d");
        const auto result = condition.validate();
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().message.find("bad-value"), std::string::npos);
    }
}

TEST_F(FilterJsonTest, TypedFactoriesRejectInvalidConstants) {
    for (const auto& [type, text] : {std::pair{FilterValueType::INT, "1.0"},
                                     std::pair{FilterValueType::DOUBLE, "inf"},
                                     std::pair{FilterValueType::BOOL, "maybe"}}) {
        SCOPED_TRACE(text);
        const auto typed = FilterCondition::createTyped(LogEntryField::MESSAGE, FilterOperator::EQUALS, text, type);
        const auto custom = FilterCondition::createCustomTyped("x", FilterOperator::EQUALS, text, type);
        ASSERT_FALSE(typed);
        ASSERT_FALSE(custom);
        EXPECT_EQ(typed.error().code, Code::InvalidArgument);
        EXPECT_NE(typed.error().message.find(text), std::string::npos);
        EXPECT_EQ(typed.error().message, custom.error().message);
    }
}

TEST_F(FilterJsonTest, ValidateChecksNativeConstantsAgainstTheirDeclaredTypes) {
    const auto valid = [](FilterCondition::ValueVariant value, FilterValueType type) {
        return FilterCondition(LogEntryField::MESSAGE, FilterOperator::EQUALS, value, type).validate().has_value();
    };
    EXPECT_FALSE(valid(1.5, FilterValueType::INT));
    EXPECT_FALSE(valid(std::numeric_limits<double>::infinity(), FilterValueType::DOUBLE));
    EXPECT_FALSE(valid(true, FilterValueType::DOUBLE));
    EXPECT_FALSE(valid(int64_t{1}, FilterValueType::BOOL));
    EXPECT_TRUE(valid(int64_t{1}, FilterValueType::DOUBLE));
}

TEST_F(FilterJsonTest, RegexRejectsOrderingAndPrefixOrSuffixOperators) {
    for (const auto op : {FilterOperator::STARTS_WITH, FilterOperator::ENDS_WITH,
                          FilterOperator::STARTS_WITH_I, FilterOperator::ENDS_WITH_I,
                          FilterOperator::LESS_THAN, FilterOperator::GREATER_THAN,
                          FilterOperator::LESS_THAN_OR_EQUAL, FilterOperator::GREATER_THAN_OR_EQUAL}) {
        SCOPED_TRACE(toString(op));
        FilterCondition condition(LogEntryField::MESSAGE, op, "^retry$", FilterValueType::REGEX, true);
        EXPECT_FALSE(condition.validate());
        const FilterExpression expression(condition);
        EXPECT_FALSE(expression.validate());
        LogEntry entry;
        entry.message = "RETRY";
        EXPECT_FALSE(expression.evaluate(entry).has_value());
        EXPECT_FALSE(FilterCondition::createTyped(condition.field, op, "retry", condition.valueType));
        const nlohmann::json saved = condition;
        const auto loaded = from_json(saved, condition, "/condition");
        ASSERT_FALSE(loaded);
        EXPECT_EQ(loaded.error().code, Code::InvalidArgument);
        EXPECT_EQ(loaded.error().jsonPath, "/condition/op");
        EXPECT_NE(loaded.error().message.find(toString(op)), std::string::npos);
        EXPECT_NE(loaded.error().message.find("REGEX"), std::string::npos);
    }
}

TEST_F(FilterJsonTest, FromJsonFailureDatetimeNonParsableValue) {
    nlohmann::json j = {
        {"field", "timestamp"},
        {"op", "GREATER_THAN"},
        {"value", "not-a-datetime"},
        {"value_type", "DATETIME"},
        {"datetimeFormat", "%Y-%m-%d %H:%M:%S"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_TRUE(result.error().message.find("Failed to parse datetime value") != std::string::npos ||
                result.error().message.find("Invalid datetime string format") != std::string::npos);
}

TEST_F(FilterJsonTest, FromJsonFailureIntNonNumericValue) {
    nlohmann::json j = {
        {"field", "process_id"},
        {"op", "GREATER_THAN"},
        {"value", "not_an_int"},
        {"value_type", "INT"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Type mismatch: value 'not_an_int' is not a valid integer.");
}

TEST_F(FilterJsonTest, FromJsonFailureBoolNonBooleanValue) {
    nlohmann::json j = {
        {"field", "is_error"},
        {"op", "EQUALS"},
        {"value", "not_a_bool"},
        {"value_type", "BOOL"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Invalid boolean value: not_a_bool");
}

TEST_F(FilterJsonTest, FromJsonFailureDoubleNonNumericValue) {
    nlohmann::json j = {
        {"field", "latency"},
        {"op", "GREATER_THAN"},
        {"value", "not_a_double"},
        {"value_type", "DOUBLE"}
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Invalid float value: not_a_double");
}

TEST_F(FilterJsonTest, FromJsonFailureDatetimeEmptyFormat2) {
    nlohmann::json j = {
        {"field", "timestamp"},
        {"op", "LESS_THAN"},
        {"value", "2023-12-31 23:59:59"},
        {"value_type", "DATETIME"},
        {"datetimeFormat", ""} // Empty format string
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "DATETIME value_type requires a non-empty 'datetimeFormat'.");
}

TEST_F(FilterJsonTest, FromJsonFailureDatetimeNullFormat) {
    nlohmann::json j = {
        {"field", "timestamp"},
        {"op", "LESS_THAN"},
        {"value", "2023-12-31 23:59:59"},
        {"value_type", "DATETIME"},
        {"datetimeFormat", nullptr} // Explicitly null datetimeFormat
    };
    FilterCondition fc;
    auto result = from_json(j, fc);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "DATETIME value_type requires a non-empty 'datetimeFormat'.");
}

TEST_F(FilterJsonTest, FromJsonUsesExplicitCustomKey) {
    const nlohmann::json json = {
        {"field", "CUSTOM"}, {"customField", "msg"}, {"op", "EQUALS"}, {"value", "value"}
    };
    FilterCondition condition;
    ASSERT_TRUE(from_json(json, condition).has_value());
    EXPECT_EQ(condition.field, LogEntryField::CUSTOM);
    EXPECT_EQ(condition.customField, "msg");

    ASSERT_TRUE(from_json({{"field", "msg"}, {"op", "EQUALS"}, {"value", "value"}}, condition).has_value());
    EXPECT_EQ(condition.field, LogEntryField::MESSAGE);
    EXPECT_FALSE(condition.customField.has_value());
}

TEST_F(FilterJsonTest, FromJsonFailureContradictingFieldNames) {
    FilterCondition condition;
    const auto read = [&](const char* field) {
        return from_json({{"field", field}, {"customField", "msg"}, {"op", "EQUALS"}, {"value", "value"}}, condition);
    };
    for (const auto* field : {"level", "user", "MSG", ""}) {
        SCOPED_TRACE(field);
        const auto result = read(field);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, Code::InvalidArgument);
        EXPECT_EQ(result.error().jsonPath, "/customField");
    }
    for (const auto* field : {"custom", "msg"}) {
        SCOPED_TRACE(field);
        ASSERT_TRUE(read(field));
        EXPECT_EQ(condition.field, LogEntryField::CUSTOM);
        EXPECT_EQ(condition.customField, "msg");
    }
}

TEST_F(FilterJsonTest, FromJsonFailureUnknownValueType) {
    for (const nlohmann::json& type : {nlohmann::json("unknown"), nlohmann::json(0)}) {
        for (const auto* op : {"IS_PRESENT", "IN", "EQUALS"}) {
            SCOPED_TRACE(op + type.dump());
            FilterCondition condition;
            const auto result = from_json(
                {{"field", "message"}, {"op", op}, {"value", "[\"a\"]"}, {"value_type", type}}, condition);
            ASSERT_FALSE(result);
            EXPECT_EQ(result.error().code, Code::InvalidArgument);
            EXPECT_EQ(result.error().jsonPath, "/value_type");
        }
    }
}

TEST_F(FilterJsonTest, FromJsonFailureInvalidOptionalFieldTypes) {
    FilterCondition fc;
    auto badCase = from_json({
        {"field", "message"},
        {"op", "CONTAINS"},
        {"value", "warning"},
        {"value_type", "STRING"},
        {"caseSensitive", "yes"}
    }, fc);
    ASSERT_FALSE(badCase.has_value());
    EXPECT_EQ(badCase.error().code, Code::InvalidArgument);
    EXPECT_EQ(badCase.error().jsonPath, "/caseSensitive");

    auto badFormat = from_json({
        {"field", "timestamp"},
        {"op", "EQUALS"},
        {"value", "2023-12-31 23:59:59"},
        {"value_type", "DATETIME"},
        {"datetimeFormat", 123}
    }, fc);
    ASSERT_FALSE(badFormat.has_value());
    EXPECT_EQ(badFormat.error().code, Code::InvalidArgument);
    EXPECT_EQ(badFormat.error().jsonPath, "/datetimeFormat");
}

TEST_F(FilterJsonTest, PresenceOperatorsNeedNeitherValueNorFormat) {
    LogEntry entry;
    entry.timestamp = std::chrono::system_clock::now();
    for (const auto* type : {"DATETIME", "INT", "LOG_LEVEL"}) {
        FilterCondition fc;
        ASSERT_TRUE(from_json({{"field", "timestamp"}, {"op", "IS_PRESENT"}, {"value_type", type}}, fc)) << type;
        EXPECT_TRUE(FilterExpression::makeCondition(fc).evaluate(entry).value_or(false)) << type;
    }
}

TEST_F(FilterJsonTest, BooleansHaveNoOrder) {
    FilterCondition fc;
    const auto result = from_json({{"field", "flag"}, {"op", "GREATER_THAN"}, {"value", true}}, fc);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().message, "Invalid operator for BOOL: GREATER_THAN");
    EXPECT_TRUE(from_json({{"field", "flag"}, {"op", "NOT_EQUALS"}, {"value", true}}, fc));
}

TEST_F(FilterJsonTest, ValueTypeHasToBeANameOrANumber) {
    FilterCondition fc;
    const auto result = from_json({{"field", "message"}, {"op", "EQUALS"}, {"value", "a"}, {"value_type", true}}, fc);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().message, "'value_type' must be a string or an integer.");
    EXPECT_FALSE(FilterCondition::createTyped(LogEntryField::MESSAGE, FilterOperator::EQUALS, "a", FilterValueType::UNKNOWN));
}

TEST_F(FilterJsonTest, FromJsonFailureOutOfRangeValueTypeInt) {
    // The last two are unsigned and would end up as INT in the enum's eight bits.
    for (const nlohmann::json& badType : {nlohmann::json(-1), nlohmann::json(10), nlohmann::json(256), nlohmann::json(257),
                                          nlohmann::json(uint64_t{258}), nlohmann::json(uint64_t{18446744073709551362U})}) {
        SCOPED_TRACE(badType.dump());
        FilterCondition fc;
        auto result = from_json({
            {"field", "message"},
            {"op", "EQUALS"},
            {"value", "abc"},
            {"value_type", badType}
        }, fc);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, Code::InvalidArgument);
        EXPECT_EQ(result.error().jsonPath, "/value_type");
    }
}

TEST_F(FilterJsonTest, FromJsonFailureRejectedDoubleTexts) {
    for (const char* text : {" 1.23", "++1.23", "0x1p2"}) {
        SCOPED_TRACE(text);
        FilterCondition fc;
        auto result = from_json({
            {"field", "latency"},
            {"op", "EQUALS"},
            {"value", text},
            {"value_type", "DOUBLE"}
        }, fc);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, Code::InvalidArgument);
        EXPECT_EQ(result.error().jsonPath, "/value");
    }
}

TEST_F(FilterJsonTest, FromJsonRegexValueTypeAndInvalidPattern) {
    FilterCondition original(LogEntryField::MESSAGE, FilterOperator::REGEX, std::string("code=[0-9]+"), FilterValueType::REGEX, true);
    ASSERT_TRUE(original.compileRegex().has_value());

    nlohmann::json j;
    to_json(j, original);
    EXPECT_EQ(j["value_type"], "REGEX");

    FilterCondition loaded;
    auto res = from_json(j, loaded);
    ASSERT_TRUE(res.has_value()) << res.error().toString();
    EXPECT_EQ(loaded.valueType, FilterValueType::REGEX);
    EXPECT_EQ(loaded.op, FilterOperator::REGEX);
    EXPECT_TRUE(loaded.caseSensitive);
    EXPECT_EQ(std::get<std::string>(loaded.value), "code=[0-9]+");
    ASSERT_TRUE(loaded.compiledRegex.has_value());

    FilterCondition invalid;
    auto badRes = from_json({
        {"field", "message"},
        {"op", "EQUALS"},
        {"value", "[unclosed"},
        {"value_type", "REGEX"}
    }, invalid);
    ASSERT_FALSE(badRes.has_value());
    EXPECT_EQ(badRes.error().code, Code::InvalidRegex);
    EXPECT_EQ(badRes.error().jsonPath, "/value");
}

TEST_F(FilterJsonTest, FromJsonReusedConditionClearsOldFields) {
    FilterCondition fc;
    ASSERT_TRUE(from_json({
        {"field", "my_custom"},
        {"op", "REGEX"},
        {"value", "err-[0-9]+"},
        {"value_type", "REGEX"},
        {"caseSensitive", true},
        {"datetimeFormat", "%Y-%m-%d"}
    }, fc).has_value());
    ASSERT_TRUE(fc.customField.has_value());
    ASSERT_TRUE(fc.compiledRegex.has_value());
    ASSERT_TRUE(fc.datetimeFormat.has_value());
    ASSERT_TRUE(fc.caseSensitive);

    ASSERT_TRUE(from_json({
        {"field", "message"},
        {"op", "IS_PRESENT"}
    }, fc).has_value());
    EXPECT_EQ(fc.field, LogEntryField::MESSAGE);
    EXPECT_EQ(fc.op, FilterOperator::IS_PRESENT);
    EXPECT_EQ(fc.valueType, FilterValueType::AUTO);
    EXPECT_FALSE(fc.caseSensitive);
    EXPECT_FALSE(fc.customField.has_value());
    EXPECT_FALSE(fc.datetimeFormat.has_value());
    EXPECT_FALSE(fc.compiledRegex.has_value());
    EXPECT_TRUE(std::holds_alternative<std::monostate>(fc.value));
}
