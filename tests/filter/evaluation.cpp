// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "count_allocations.h"
#include "helper.h"
#include "filter/concrete_filters.h"
#include "filter/condition_evaluation.h"
#include "filter/legacy.h"
#include "filter/parser.h"
#include "utils/version.h"
#include <cstdlib>
#include <ctime>
#include <limits>

using namespace filter;

// --- FilterExpression Evaluation Tests ---

TEST_F(FilterTestFixture, EvaluateStringEquals) {
    auto entry = createLogEntry(LogLevel::INFO, "User logged in", "auth.log");
    
    // Case-sensitive match
    auto expr_cs_match = createExpr(LogEntryField::LEVEL, FilterOperator::EQUALS, "INFO", FilterValueType::STRING, true);
    ASSERT_TRUE(expr_cs_match.evaluate(entry).has_value()) << expr_cs_match.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_cs_match.evaluate(entry).value_or(false));

    // Case-sensitive mismatch
    auto expr_cs_mismatch = createExpr(LogEntryField::LEVEL, FilterOperator::EQUALS, "info", FilterValueType::STRING, true);
    ASSERT_TRUE(expr_cs_mismatch.evaluate(entry).has_value()) << expr_cs_mismatch.evaluate(entry).error().toString();
    EXPECT_FALSE(expr_cs_mismatch.evaluate(entry).value_or(true));

    // Case-insensitive match
    auto expr_ci_match = createExpr(LogEntryField::LEVEL, FilterOperator::EQUALS, "info", FilterValueType::STRING, false);
    ASSERT_TRUE(expr_ci_match.evaluate(entry).has_value()) << expr_ci_match.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_ci_match.evaluate(entry).value_or(false));
}

TEST_F(FilterTestFixture, EvaluateStringContains) {
    auto entry = createLogEntry(LogLevel::DEBUG, "Processing user_id:123", "worker.log");

    // Case-sensitive contains
    auto expr_cs_match = createExpr(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "user_id", FilterValueType::STRING, true);
    ASSERT_TRUE(expr_cs_match.evaluate(entry).has_value()) << expr_cs_match.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_cs_match.evaluate(entry).value_or(false));

    // Case-sensitive no match
    auto expr_cs_mismatch = createExpr(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "User_id", FilterValueType::STRING, true);
    ASSERT_TRUE(expr_cs_mismatch.evaluate(entry).has_value()) << expr_cs_mismatch.evaluate(entry).error().toString();
    EXPECT_FALSE(expr_cs_mismatch.evaluate(entry).value_or(true));
    
    // Case-insensitive contains
    auto expr_ci_match = createExpr(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "User_id", FilterValueType::STRING, false);
    ASSERT_TRUE(expr_ci_match.evaluate(entry).has_value()) << expr_ci_match.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_ci_match.evaluate(entry).value_or(false));
}

TEST_F(FilterTestFixture, EvaluateNumericComparison) {
    auto entry = createLogEntry(LogLevel::WARNING, "Response time high", "perf.log", {{"response_time_ms", "550"}});

    auto expr_gt = createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "500", FilterValueType::INT, true, "response_time_ms");
    ASSERT_TRUE(expr_gt.evaluate(entry).has_value()) << expr_gt.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_gt.evaluate(entry).value_or(false));
    
    auto expr_lt = createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "600", FilterValueType::INT, true, "response_time_ms");
    ASSERT_TRUE(expr_lt.evaluate(entry).has_value()) << expr_lt.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_lt.evaluate(entry).value_or(false));

    auto expr_gt_fail = createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "600", FilterValueType::INT, true, "response_time_ms");
    ASSERT_TRUE(expr_gt_fail.evaluate(entry).has_value()) << expr_gt_fail.evaluate(entry).error().toString();
    EXPECT_FALSE(expr_gt_fail.evaluate(entry).value_or(true));
    
    // Test with a field that doesn't exist - should return false, not error
    auto expr_missing_field = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "100", FilterValueType::INT, true, "non_existent");
    auto result_missing_field = expr_missing_field.evaluate(entry);
    ASSERT_TRUE(result_missing_field.has_value());
    EXPECT_FALSE(result_missing_field.value());

    // Test with non-numeric value that should fail conversion
    auto entry_bad_num = createLogEntry(LogLevel::ERROR, "Bad data", "data.log", {{"value", "not_a_number"}});
    auto expr_bad_num = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "123", FilterValueType::INT, true, "value");
    ASSERT_FALSE(expr_bad_num.evaluate(entry_bad_num).has_value()); // Expecting failure due to conversion

    // Trailing characters should not be partially accepted as integers.
    auto entry_partial_num = createLogEntry(LogLevel::ERROR, "Partial int", "data.log", {{"value", "123abc"}});
    auto expr_partial_num = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "123", FilterValueType::INT, true, "value");
    ASSERT_FALSE(expr_partial_num.evaluate(entry_partial_num).has_value());

    auto expr_partial_cond = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "123abc", FilterValueType::INT, true, "response_time_ms");
    ASSERT_FALSE(expr_partial_cond.evaluate(entry).has_value());

    // Whitespace-padded integers should be rejected.
    auto entry_space_num = createLogEntry(LogLevel::ERROR, "Space padded int", "data.log", {{"value", "123 "}});
    auto expr_space_num = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "123", FilterValueType::INT, true, "value");
    ASSERT_FALSE(expr_space_num.evaluate(entry_space_num).has_value());

    auto expr_space_cond = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, " 123", FilterValueType::INT, true, "response_time_ms");
    ASSERT_FALSE(expr_space_cond.evaluate(entry).has_value());

    auto expr_plus_prefixed_cond = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "+550", FilterValueType::INT, true, "response_time_ms");
    ASSERT_FALSE(expr_plus_prefixed_cond.evaluate(entry).has_value());
}

TEST_F(FilterTestFixture, EvaluateDoubleComparison) {
    auto entry = createLogEntry(LogLevel::INFO, "Calculation result", "calc.log", {{"result", "123.456789"}});
    
    // Exact match (within epsilon)
    auto expr_exact = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "123.456789", FilterValueType::FLOAT, true, "result");
    ASSERT_TRUE(expr_exact.evaluate(entry).has_value()) << expr_exact.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_exact.evaluate(entry).value_or(false));

    // Close match (within epsilon)
    auto expr_close = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "123.45678900000005", FilterValueType::FLOAT, true, "result");
    ASSERT_TRUE(expr_close.evaluate(entry).has_value()) << expr_close.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_close.evaluate(entry).value_or(false));

    // Greater than
    auto expr_gt = createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "123.456", FilterValueType::FLOAT, true, "result");
    ASSERT_TRUE(expr_gt.evaluate(entry).has_value()) << expr_gt.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_gt.evaluate(entry).value_or(false));

    // Less than
    auto expr_lt = createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "123.457", FilterValueType::FLOAT, true, "result");
    ASSERT_TRUE(expr_lt.evaluate(entry).has_value()) << expr_lt.evaluate(entry).error().toString();
    EXPECT_TRUE(expr_lt.evaluate(entry).value_or(false));
    
    // Test with non-numeric value that should fail conversion
    auto entry_bad_double = createLogEntry(LogLevel::ERROR, "Bad double data", "data.log", {{"value", "not_a_double"}});
    auto expr_bad_double = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.23", FilterValueType::FLOAT, true, "value");
    ASSERT_FALSE(expr_bad_double.evaluate(entry_bad_double).has_value()); // Expecting failure due to conversion

    // Trailing characters should not be partially accepted as floats.
    auto entry_partial_double = createLogEntry(LogLevel::ERROR, "Partial double data", "data.log", {{"value", "1.23ms"}});
    auto expr_partial_double = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.23", FilterValueType::FLOAT, true, "value");
    ASSERT_FALSE(expr_partial_double.evaluate(entry_partial_double).has_value());

    auto expr_partial_double_cond = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "123.456789ms", FilterValueType::FLOAT, true, "result");
    ASSERT_FALSE(expr_partial_double_cond.evaluate(entry).has_value());

    // Whitespace-padded floating-point values should be rejected.
    auto expr_space_double_cond = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, " 123.456789", FilterValueType::FLOAT, true, "result");
    ASSERT_FALSE(expr_space_double_cond.evaluate(entry).has_value());

    auto entry_space_double = createLogEntry(LogLevel::ERROR, "Space padded double", "data.log", {{"value", "123.456 "}});
    auto expr_space_double_field = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "123.456", FilterValueType::FLOAT, true, "value");
    ASSERT_FALSE(expr_space_double_field.evaluate(entry_space_double).has_value());

    // Non-finite floating-point values should be rejected.
    auto expr_nan_cond = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "nan", FilterValueType::FLOAT, true, "result");
    ASSERT_FALSE(expr_nan_cond.evaluate(entry).has_value());

    auto expr_inf_cond = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "inf", FilterValueType::FLOAT, true, "result");
    ASSERT_FALSE(expr_inf_cond.evaluate(entry).has_value());

    auto entry_nan_value = createLogEntry(LogLevel::INFO, "NaN value", "calc.log", {{"result", "nan"}});
    auto expr_nan_field = createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0", FilterValueType::FLOAT, true, "result");
    ASSERT_FALSE(expr_nan_field.evaluate(entry_nan_value).has_value());
}


TEST_F(FilterTestFixture, NumericComparisonFilterUsesTheSameOrderForAllOperators) {
    using Op = NumericComparisonFilter::Operator;
    LogEntry entry;
    entry.customFields = {{"ts", "1700000001.5"}, {"dt", "0.0000000005"}, {"sum", "0.30000000000000004"},
                          {"count", "9007199254740993"}};
    EXPECT_FALSE(NumericComparisonFilter("ts", 1700000000, Op::EQ).matches(entry));
    EXPECT_TRUE(NumericComparisonFilter("ts", 1700000000, Op::NEQ).matches(entry));
    EXPECT_FALSE(NumericComparisonFilter("ts", 1700000000, Op::LTE).matches(entry));
    EXPECT_FALSE(NumericComparisonFilter("dt", 0, Op::EQ).matches(entry));
    EXPECT_TRUE(NumericComparisonFilter("dt", 0, Op::GT).matches(entry));
    EXPECT_TRUE(NumericComparisonFilter("sum", 0.3, Op::EQ).matches(entry));
    EXPECT_FALSE(NumericComparisonFilter("sum", 0.3, Op::GT).matches(entry));
    EXPECT_TRUE(NumericComparisonFilter("sum", 0.3, Op::LTE).matches(entry));
    EXPECT_TRUE(NumericComparisonFilter("count", 9007199254740992.0, Op::GT).matches(entry));
    entry.customFields["sum"] = "0.3";
    EXPECT_FALSE(NumericComparisonFilter("sum", 0.30000000000000004, Op::LT).matches(entry));
    EXPECT_TRUE(NumericComparisonFilter("sum", 0.30000000000000004, Op::GTE).matches(entry));
}

TEST_F(FilterTestFixture, EvaluateBoolComparison) {
    auto entry_true = createLogEntry(LogLevel::INFO, "Status is true", "status.log", {{"is_active", "true"}});
    auto entry_false = createLogEntry(LogLevel::INFO, "Status is false", "status.log", {{"is_active", "false"}});
    auto entry_zero = createLogEntry(LogLevel::INFO, "Status is zero", "status.log", {{"is_active", "0"}});
    auto entry_one = createLogEntry(LogLevel::INFO, "Status is one", "status.log", {{"is_active", "1"}});
    auto entry_invalid = createLogEntry(LogLevel::INFO, "Status invalid", "status.log", {{"is_active", "maybe"}});

    // EQUALS true
    ASSERT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "true", FilterValueType::BOOL, true, "is_active").evaluate(entry_true).has_value());
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "true", FilterValueType::BOOL, true, "is_active").evaluate(entry_true).value_or(false));
    ASSERT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1", FilterValueType::BOOL, true, "is_active").evaluate(entry_one).has_value());
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1", FilterValueType::BOOL, true, "is_active").evaluate(entry_one).value_or(false));
    ASSERT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "true", FilterValueType::BOOL, true, "is_active").evaluate(entry_false).has_value());
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "true", FilterValueType::BOOL, true, "is_active").evaluate(entry_false).value_or(true));
    ASSERT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "true", FilterValueType::BOOL, true, "is_active").evaluate(entry_zero).has_value());
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "true", FilterValueType::BOOL, true, "is_active").evaluate(entry_zero).value_or(true));
    ASSERT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "true", FilterValueType::BOOL, true, "is_active").evaluate(entry_invalid).has_value()); // Invalid conversion

    // EQUALS false
    ASSERT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "false", FilterValueType::BOOL, true, "is_active").evaluate(entry_false).has_value());
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "false", FilterValueType::BOOL, true, "is_active").evaluate(entry_false).value_or(false));
    ASSERT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "0", FilterValueType::BOOL, true, "is_active").evaluate(entry_zero).has_value());
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "0", FilterValueType::BOOL, true, "is_active").evaluate(entry_zero).value_or(false));
    ASSERT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "false", FilterValueType::BOOL, true, "is_active").evaluate(entry_true).has_value());
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "false", FilterValueType::BOOL, true, "is_active").evaluate(entry_true).value_or(true));
    ASSERT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "false", FilterValueType::BOOL, true, "is_active").evaluate(entry_one).has_value());
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "false", FilterValueType::BOOL, true, "is_active").evaluate(entry_one).value_or(true));
    ASSERT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "false", FilterValueType::BOOL, true, "is_active").evaluate(entry_invalid).has_value());
}

TEST_F(FilterTestFixture, EvaluateDateTimeComparison) {
    setenv("TZ", "UTC0", 1);
    tzset();
    const auto now = Utils::parseTime("2023-10-27T10:00:00Z").value();
    auto entry_past = createLogEntry(LogLevel::INFO, "Event in the past", "time.log", {}, std::nullopt, now - std::chrono::hours(1));
    auto entry_future = createLogEntry(LogLevel::INFO, "Event in the future", "time.log", {}, std::nullopt, now + std::chrono::hours(1));
    auto entry_now = createLogEntry(LogLevel::INFO, "Event now", "time.log", {}, std::nullopt, now);

    // Automatic detection cannot read this layout, so the stated format has to be used.
    const std::string format = "%H.%M.%S on %d.%m.%Y";
    std::string ts_past_str = Utils::formatTimestamp(entry_past.timestamp.value(), format);
    std::string ts_future_str = Utils::formatTimestamp(entry_future.timestamp.value(), format);
    std::string ts_now_str = Utils::formatTimestamp(entry_now.timestamp.value(), format);

    // EQUALS
    EXPECT_TRUE(createExpr(LogEntryField::TIMESTAMP, FilterOperator::EQUALS, ts_past_str, FilterValueType::DATETIME, false, std::nullopt, format).evaluate(entry_past).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::TIMESTAMP, FilterOperator::EQUALS, ts_future_str, FilterValueType::DATETIME, false, std::nullopt, format).evaluate(entry_past).value_or(true));

    // GREATER_THAN
    EXPECT_TRUE(createExpr(LogEntryField::TIMESTAMP, FilterOperator::GREATER_THAN, ts_past_str, FilterValueType::DATETIME, false, std::nullopt, format).evaluate(entry_future).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::TIMESTAMP, FilterOperator::GREATER_THAN, ts_future_str, FilterValueType::DATETIME, false, std::nullopt, format).evaluate(entry_future).value_or(true));
    EXPECT_TRUE(createExpr(LogEntryField::TIMESTAMP, FilterOperator::GREATER_THAN, ts_past_str, FilterValueType::DATETIME, false, std::nullopt, format).evaluate(entry_now).value_or(false));

    // LESS_THAN_OR_EQUAL
    EXPECT_TRUE(createExpr(LogEntryField::TIMESTAMP, FilterOperator::LESS_THAN_OR_EQUAL, ts_future_str, FilterValueType::DATETIME, false, std::nullopt, format).evaluate(entry_future).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::TIMESTAMP, FilterOperator::LESS_THAN_OR_EQUAL, ts_future_str, FilterValueType::DATETIME, false, std::nullopt, format).evaluate(entry_now).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::TIMESTAMP, FilterOperator::LESS_THAN_OR_EQUAL, ts_now_str, FilterValueType::DATETIME, false, std::nullopt, format).evaluate(entry_future).value_or(true));

    // Test with invalid datetime string
    auto expr_invalid_dt = createExpr(LogEntryField::TIMESTAMP, FilterOperator::EQUALS, "not_a_datetime", FilterValueType::DATETIME, false, std::nullopt, format);
    ASSERT_FALSE(expr_invalid_dt.evaluate(entry_now).has_value());
}

TEST_F(FilterTestFixture, PresenceIgnoresTimeConstant) {
    setenv("TZ", "UTC0", 1);
    tzset();
    const auto time = getFixedTimestamp();
    for (auto op : {FilterOperator::IS_ABSENT, FilterOperator::IS_NULL, FilterOperator::IS_PRESENT, FilterOperator::IS_NOT_NULL}) {
        SCOPED_TRACE(toString(op));
        const bool whenMissing = op == FilterOperator::IS_ABSENT || op == FilterOperator::IS_NULL;
        const FilterCondition condition(LogEntryField::TIMESTAMP, op, time, FilterValueType::DATETIME);
        const FilterExpression expression(condition);
        EXPECT_TRUE(expression.validate());
        LogEntry entry;
        EXPECT_EQ(evaluateCondition(condition, entry), whenMissing);
        EXPECT_EQ(expression.evaluate(entry), whenMissing);
        entry.timestamp = time;
        EXPECT_EQ(evaluateCondition(condition, entry), !whenMissing);
        EXPECT_EQ(expression.evaluate(entry), !whenMissing);

        const FilterCondition custom(LogEntryField::CUSTOM, op, time, FilterValueType::DATETIME, false, std::nullopt, "started_at");
        EXPECT_EQ(evaluateCondition(custom, entry), whenMissing);
        entry.customFields["started_at"] = "invalid";
        EXPECT_EQ(FilterExpression(custom).evaluate(entry), !whenMissing);
    }
}

TEST_F(FilterTestFixture, PresenceAndTextComparisonsDoNotAllocate) {
    setenv("TZ", "UTC0", 1);
    tzset();
    const std::string text = std::string(16384, 'x') + '\0' + "Tail";
    const std::string key(64, 'k');
    const auto largest = std::numeric_limits<size_t>::max();
    auto entry = createLogEntry(LogLevel::UNKNOWN, text, text, {{key, text}}, largest, getFixedTimestamp(),
                                largest, text, text, text);
    entry.structuredData = text;

    const auto check = [&](const FilterCondition& condition, const LogEntry& input, bool expected) {
        SCOPED_TRACE(toString(condition.op));
        const FilterExpression expression(condition);
        const auto before = allocations;
        const auto bare = evaluateCondition(condition, input);
        const auto prepared = expression.evaluate(input);
        const auto used = allocations - before;
        EXPECT_EQ(used, 0u);
        EXPECT_EQ(bare, expected);
        EXPECT_EQ(prepared, expected);
    };
    const auto number = std::to_string(largest);
    struct Field {
        LogEntryField name;
        std::optional<std::string_view> value;
        bool alwaysPresent = false;
    };
    const Field fields[] = {
        {LogEntryField::MESSAGE, text, true}, {LogEntryField::SOURCE_FILE, text, true},
        {LogEntryField::THREAD_ID, text}, {LogEntryField::MODULE, text}, {LogEntryField::HOST, text},
        {LogEntryField::STRUCTURED_FIELD, text}, {LogEntryField::CUSTOM, text},
        {LogEntryField::ID, number}, {LogEntryField::LINE_NUMBER, number},
        {LogEntryField::TIMESTAMP, "2024-01-01 12:00:00"}, {LogEntryField::LEVEL, "UNKNOWN", true},
        {LogEntryField::UNKNOWN, std::nullopt}
    };
    for (const auto& [field, value, alwaysPresent] : fields) {
        SCOPED_TRACE(Utils::logEntryFieldToString(field));
        FilterCondition condition;
        condition.field = field;
        if (field == LogEntryField::CUSTOM) condition.customField = key;
        for (auto op : {FilterOperator::IS_PRESENT, FilterOperator::IS_NOT_NULL,
                        FilterOperator::IS_ABSENT, FilterOperator::IS_NULL}) {
            condition.op = op;
            const bool positive = op == FilterOperator::IS_PRESENT || op == FilterOperator::IS_NOT_NULL;
            check(condition, entry, positive == value.has_value());
            check(condition, LogEntry{}, positive == alwaysPresent);
        }
        EXPECT_EQ(getFieldValue(entry, condition), value);
        if (value != text) continue;
        condition.value = "Tail";
        condition.caseSensitive = true;
        condition.op = FilterOperator::CONTAINS;
        check(condition, entry, true);
        condition.op = FilterOperator::ENDS_WITH_I;
        condition.value = "tail";
        check(condition, entry, true);
        condition.op = FilterOperator::IN;
        condition.value = std::vector<std::string>{text};
        check(condition, entry, true);
    }
}

TEST_F(FilterTestFixture, TimeConstantComparesTheNamedField) {
    setenv("TZ", "UTC0", 1);
    tzset();
    const auto time = getFixedTimestamp();
    FilterCondition condition(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, time,
                              FilterValueType::DATETIME, false, std::nullopt, "started_at");
    const FilterExpression expression(condition);
    EXPECT_TRUE(expression.validate());
    LogEntry entry;
    entry.timestamp = time + std::chrono::hours(1);
    EXPECT_EQ(evaluateCondition(condition, entry), false);
    EXPECT_EQ(expression.evaluate(entry), false);
    entry.customFields["started_at"] = "2024-01-01T11:59:59Z";
    EXPECT_EQ(expression.evaluate(entry), false);
    entry.timestamp.reset();
    entry.customFields["started_at"] = "2024-01-01T12:00:00.001Z";
    EXPECT_EQ(evaluateCondition(condition, entry), true);
    EXPECT_EQ(expression.evaluate(entry), true);

    condition.datetimeFormat = "%d/%m/%Y %H:%M:%S";
    const FilterExpression formatted(condition);
    const auto invalid = formatted.evaluate(entry);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().code, Code::TimestampParsingFailed);
    entry.customFields["started_at"] = "01/01/2024 12:00:01";
    EXPECT_EQ(evaluateCondition(condition, entry), true);
    EXPECT_EQ(formatted.evaluate(entry), true);
}

TEST_F(FilterTestFixture, AutomaticTimestampComparisonsUseTimes) {
    setenv("TZ", "UTC0", 1);
    tzset();
    LogEntry entry;
    entry.timestamp = getFixedTimestamp(); // 2024-01-01T12:00:00Z
    FilterCondition condition;
    condition.field = LogEntryField::TIMESTAMP;
    condition.valueType = FilterValueType::AUTO;
    condition.op = FilterOperator::GREATER_THAN;
    for (const auto& [text, expected] : {std::pair{"2024-01-01T10:00:00Z", true}, {"2024-01-01T13:00:00+02:00", true},
                                         {"2024-01-01 12:00:00", false}, {"1704110399", true}}) {
        SCOPED_TRACE(text);
        condition.value = text;
        const FilterExpression expression(condition);
        EXPECT_TRUE(expression.validate());
        EXPECT_EQ(evaluateCondition(condition, entry), expected);
        const auto before = allocations;
        const auto prepared = expression.evaluate(entry);
        EXPECT_EQ(allocations, before);
        EXPECT_EQ(prepared, expected);
        EXPECT_EQ(expression.evaluate(LogEntry{}), false);
    }

    condition.value = "01.01.2024 11";
    EXPECT_FALSE(condition.validate());
    EXPECT_FALSE(evaluateCondition(condition, entry));
    condition.datetimeFormat = "%d.%m.%Y %H";
    EXPECT_TRUE(condition.validate());
    EXPECT_EQ(evaluateCondition(condition, entry), true);

    condition.value = int64_t{1704110399};
    EXPECT_FALSE(condition.validate());
    condition.value = getFixedTimestamp();
    EXPECT_TRUE(condition.validate());
    condition.value = "12:00";
    condition.op = FilterOperator::CONTAINS;
    EXPECT_FALSE(condition.validate()); // The format still asks for a time.
    condition.datetimeFormat.reset();
    EXPECT_TRUE(condition.validate());
    EXPECT_EQ(evaluateCondition(condition, entry), true);
}

TEST_F(FilterTestFixture, CreateSetOnlyAcceptsSetOperators) {
    LogEntry entry;
    entry.level = LogLevel::ERROR;
    for (int i = 0; i <= static_cast<int>(FilterOperator::IS_NOT_NULL); ++i) {
        const auto op = static_cast<FilterOperator>(i);
        SCOPED_TRACE(toString(op));
        const auto condition = FilterCondition::createSet(LogEntryField::LEVEL, op, {"ERROR"});
        if (op == FilterOperator::IN || op == FilterOperator::NOT_IN) {
            ASSERT_TRUE(condition);
            EXPECT_EQ(evaluateCondition(*condition, entry), op == FilterOperator::IN);
        } else {
            ASSERT_FALSE(condition);
            EXPECT_EQ(condition.error().code, Code::InvalidArgument);
        }
    }
}

TEST_F(FilterTestFixture, EvaluateInOperator) {
    auto entry_apple = createLogEntry(LogLevel::INFO, "Fruit: Apple", "fruit.log", {{"item", "Apple"}});
    auto entry_banana = createLogEntry(LogLevel::INFO, "Fruit: Banana", "fruit.log", {{"item", "Banana"}});
    auto entry_cherry = createLogEntry(LogLevel::INFO, "Fruit: Cherry", "fruit.log", {{"item", "Cherry"}});
    auto entry_date = createLogEntry(LogLevel::INFO, "Fruit: Date", "fruit.log", {{"item", "Date"}});

    // IN operator - match
    auto expr_in_match = createVectorExpr(LogEntryField::CUSTOM, FilterOperator::IN, {"Apple", "Banana"}, FilterValueType::STRING, true, "item");
    EXPECT_TRUE(expr_in_match.evaluate(entry_apple).value_or(false));
    EXPECT_TRUE(expr_in_match.evaluate(entry_banana).value_or(false));

    // IN operator - no match
    auto expr_in_no_match = createVectorExpr(LogEntryField::CUSTOM, FilterOperator::IN, {"Apple", "Banana"}, FilterValueType::STRING, true, "item");
    EXPECT_FALSE(expr_in_no_match.evaluate(entry_cherry).value_or(true));

    // IN operator - case insensitive
    auto expr_in_ci = createVectorExpr(LogEntryField::CUSTOM, FilterOperator::IN, {"apple", "banana"}, FilterValueType::STRING, false, "item");
    EXPECT_TRUE(expr_in_ci.evaluate(entry_apple).value_or(false));
    EXPECT_TRUE(expr_in_ci.evaluate(entry_banana).value_or(false));
    EXPECT_FALSE(expr_in_ci.evaluate(entry_cherry).value_or(true));

    // IN operator - empty array
    auto expr_in_empty = createVectorExpr(LogEntryField::CUSTOM, FilterOperator::IN, {}, FilterValueType::STRING, true, "item");
    EXPECT_FALSE(expr_in_empty.evaluate(entry_apple).value_or(true)); // Empty IN should never match

    // NOT_IN operator - match
    auto expr_not_in_match = createVectorExpr(LogEntryField::CUSTOM, FilterOperator::NOT_IN, {"Apple", "Banana"}, FilterValueType::STRING, true, "item");
    EXPECT_FALSE(expr_not_in_match.evaluate(entry_apple).value_or(true));
    EXPECT_FALSE(expr_not_in_match.evaluate(entry_banana).value_or(true));

    // NOT_IN operator - no match
    auto expr_not_in_no_match = createVectorExpr(LogEntryField::CUSTOM, FilterOperator::NOT_IN, {"Apple", "Banana"}, FilterValueType::STRING, true, "item");
    EXPECT_TRUE(expr_not_in_no_match.evaluate(entry_cherry).value_or(false));
    EXPECT_TRUE(expr_not_in_no_match.evaluate(entry_date).value_or(false));
}

TEST_F(FilterTestFixture, PreparedListFindsTheSameValuesAsTheBareCondition) {
    // The list is not sorted. "_" stands between the upper and the lower case letters.
    const auto* list = R"(["b_2","Zoe","a","","B2","zoe","ab","\u00c4","A","ab","_"])";
    for (const auto& [caseSensitive, matches] : {std::pair{true, 6}, {false, 11}}) {
        const auto condition = createCondition(LogEntryField::CUSTOM, FilterOperator::IN, list, FilterValueType::STRING, caseSensitive, "item");
        const FilterExpression expression(condition);
        int found = 0;
        for (const auto* value : {"", "A", "Ab", "B_2", "ZOE", "Zoe", "_", "aB", "b", "b2", "b_", "b_2", "z", "\u00c4", "\u00e4"}) {
            SCOPED_TRACE(value);
            LogEntry entry;
            entry.customFields["item"] = value;
            const auto result = expression.evaluate(entry);
            EXPECT_EQ(result, evaluateCondition(condition, entry));
            found += result.value_or(false);
        }
        EXPECT_EQ(found, matches);
    }
}

TEST_F(FilterTestFixture, TextArrayPreservesNumbersInBareAndPreparedConditions) {
    for (const auto& [op, number, other] : {std::tuple{FilterOperator::IN, "12345.67", "12345.7"},
                                            {FilterOperator::NOT_IN, "12345.67", "12345.7"},
                                            {FilterOperator::IN, "109876543210987654321", "1.0987654321098765e+20"}}) {
        const auto condition = createCondition(LogEntryField::CUSTOM, op, "[" + std::string(number) + "]",
                                               FilterValueType::STRING, true, "price");
        const FilterExpression expression(condition);
        LogEntry entry;
        entry.customFields["price"] = number;
        EXPECT_EQ(evaluateCondition(condition, entry), op == FilterOperator::IN);
        EXPECT_EQ(expression.evaluate(entry), op == FilterOperator::IN);
        entry.customFields["price"] = other;
        EXPECT_EQ(evaluateCondition(condition, entry), op == FilterOperator::NOT_IN);
        EXPECT_EQ(expression.evaluate(entry), op == FilterOperator::NOT_IN);
    }
}

TEST_F(FilterTestFixture, LevelRulesPrintListsAndKeepTheOriginalListInErrors) {
    for (const auto op : {FilterOperator::IN, FilterOperator::NOT_IN}) {
        SCOPED_TRACE(toString(op));
        const auto levelRule = [op](const std::string& value) {
            return createFilterRuleCondition({LogEntryField::LEVEL, op, value});
        };
        for (const auto& [value, message] : {
                 std::pair{"ERROR,INFO", "Operator IN/NOT_IN requires an array value. Got ERROR,INFO"},
                 std::pair{"[null]", "Invalid type in 'value' array for IN/NOT_IN. Got [null]"},
                 std::pair{R"(["INFO","EROR"])", R"(Unknown log level: EROR in ["INFO","EROR"])"}}) {
            const auto invalid = levelRule(value);
            ASSERT_FALSE(invalid);
            EXPECT_EQ(invalid.error().code, Code::InvalidArgument);
            EXPECT_EQ(invalid.error().message, message);
        }

        const auto condition = levelRule(R"(["ERROR","WARNING"])");
        ASSERT_TRUE(condition);
        const FilterExpression original(*condition);
        EXPECT_EQ(original.toString(), "LEVEL " + toString(op) + R"q( ("ERROR", "WARNING"))q");
        const auto printed = parseQuery(original.toString());
        ASSERT_TRUE(printed) << printed.error().message;
        for (const auto level : {LogLevel::ERROR, LogLevel::WARNING, LogLevel::INFO, LogLevel::UNKNOWN}) {
            LogEntry entry;
            entry.level = level;
            const bool member = level == LogLevel::ERROR || level == LogLevel::WARNING;
            const bool expected = member == (op == FilterOperator::IN);
            EXPECT_EQ(evaluateCondition(*condition, entry), expected);
            EXPECT_EQ(original.evaluate(entry), expected);
            EXPECT_EQ(printed->evaluate(entry), expected);
        }
    }
}

TEST_F(FilterTestFixture, PrintedSetRulesPreserveCaseEscapesAndMissingFields) {
    for (const auto op : {FilterOperator::IN, FilterOperator::NOT_IN}) {
        SCOPED_TRACE(toString(op));
        for (bool sensitive : {false, true}) {
            SCOPED_TRACE(sensitive);
            const auto check = [&](const std::string& list, std::optional<std::string> host, bool member) {
                const auto condition = createFilterRuleCondition({LogEntryField::HOST, op, list, sensitive});
                ASSERT_TRUE(condition);
                const FilterExpression original(*condition);
                const auto printed = parseQuery(original.toString());
                ASSERT_TRUE(printed) << original.toString() << " " << printed.error().message;
                LogEntry entry;
                entry.host = host;
                const bool expected = host && (member == (op == FilterOperator::IN));
                EXPECT_EQ(original.evaluate(entry), expected);
                EXPECT_EQ(printed->evaluate(entry), expected);
            };
            const std::string list = R"(["Web","a,\"b\"","end\\",""])";
            check(list, "WEB", !sensitive);
            check(list, R"(a,"b")", true);
            check(list, "end\\", true);
            check(list, "", true);
            check(list, std::nullopt, false);
            check("[]", "Web", false);
            check("[]", std::nullopt, false);
        }
    }
}

TEST_F(FilterTestFixture, EvaluateRegexMatch) {
    auto entry_email = createLogEntry(LogLevel::INFO, "Contact: test@example.com", "contact.log");
    auto entry_phone = createLogEntry(LogLevel::INFO, "Call: +1-555-123-4567", "contact.log");

    // Regex match (case-sensitive)
    auto expr_regex_match_cs = createExpr(LogEntryField::MESSAGE, FilterOperator::REGEX, R"(\b[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}\b)", FilterValueType::STRING, true);
    EXPECT_TRUE(expr_regex_match_cs.evaluate(entry_email).value_or(false));
    EXPECT_FALSE(expr_regex_match_cs.evaluate(entry_phone).value_or(true));

    // Regex match (case-insensitive)
    auto expr_regex_match_ci = createExpr(LogEntryField::MESSAGE, FilterOperator::REGEX, R"(\b[A-Za-z0-9._%+-]+@[a-z0-9.-]+\.[a-z]{2,}\b)", FilterValueType::STRING, false);
    EXPECT_TRUE(expr_regex_match_ci.evaluate(entry_email).value_or(false));

    // Regex mismatch
    auto expr_regex_mismatch = createExpr(LogEntryField::MESSAGE, FilterOperator::REGEX, R"(\d{3}-\d{3}-\d{4})", FilterValueType::STRING, true);
    EXPECT_TRUE(expr_regex_mismatch.evaluate(entry_phone).value_or(false));
    EXPECT_FALSE(expr_regex_mismatch.evaluate(entry_email).value_or(true));
    
    // Invalid regex pattern
    auto expr_invalid_regex = createExpr(LogEntryField::MESSAGE, FilterOperator::REGEX, R"([)", FilterValueType::STRING, true);
    ASSERT_FALSE(expr_invalid_regex.evaluate(entry_email).has_value()); // Invalid regex should return error
}

TEST_F(FilterTestFixture, EvaluateIsPresentAndIsAbsent) {
    auto entry_with_id = createLogEntry(LogLevel::INFO, "Message with ID", "log.log", {{"custom_field", "value"}}, 123, std::nullopt, 45);
    
    // Manually create entry without ID to bypass helper's auto-ID generation
    LogEntry entry_without_id;
    entry_without_id.id = std::nullopt;
    entry_without_id.level = LogLevel::INFO;
    entry_without_id.message = "Message without ID";
    entry_without_id.sourceFile = "log.log";
    entry_without_id.customFields = {{"custom_field", "value"}};
    entry_without_id.sourceLineNumber = 45;

    auto entry_with_custom = createLogEntry(LogLevel::INFO, "Message with custom field", "log.log", {{"custom_field", "value"}});
    auto entry_without_custom = createLogEntry(LogLevel::INFO, "Message without custom field", "log.log", {});

    // IS_PRESENT tests for built-in fields (use default valueType and caseSensitive)
    EXPECT_TRUE(createExpr(LogEntryField::ID, FilterOperator::IS_PRESENT, "").evaluate(entry_with_id).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::ID, FilterOperator::IS_PRESENT, "").evaluate(entry_without_id).value_or(true));
    EXPECT_TRUE(createExpr(LogEntryField::LINE_NUMBER, FilterOperator::IS_PRESENT, "").evaluate(entry_with_id).value_or(false)); // Line number is set
    EXPECT_TRUE(createExpr(LogEntryField::LINE_NUMBER, FilterOperator::IS_PRESENT, "").evaluate(entry_without_id).value_or(false)); // Line number is set even if ID is not

    // IS_PRESENT tests for custom fields (correctly pass valueType, caseSensitive, and customField name)
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::IS_PRESENT, "", FilterValueType::STRING, true, "custom_field").evaluate(entry_with_custom).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::IS_PRESENT, "", FilterValueType::STRING, true, "custom_field").evaluate(entry_without_custom).value_or(true));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::IS_PRESENT, "", FilterValueType::STRING, true, "non_existent_custom").evaluate(entry_with_custom).value_or(true));

    // IS_ABSENT tests for built-in fields
    EXPECT_TRUE(createExpr(LogEntryField::ID, FilterOperator::IS_ABSENT, "").evaluate(entry_without_id).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::ID, FilterOperator::IS_ABSENT, "").evaluate(entry_with_id).value_or(true));

    // IS_ABSENT tests for custom fields (correctly pass valueType, caseSensitive, and customField name)
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::IS_ABSENT, "", FilterValueType::STRING, true, "custom_field").evaluate(entry_without_custom).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::IS_ABSENT, "", FilterValueType::STRING, true, "custom_field").evaluate(entry_with_custom).value_or(true));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::IS_ABSENT, "", FilterValueType::STRING, true, "non_existent_custom").evaluate(entry_with_custom).value_or(false));
}

TEST_F(FilterTestFixture, EvaluateStringOperatorsEdgeCases) {
    auto entry = createLogEntry(LogLevel::INFO, "  leading and trailing spaces  ", "spaces.log");

    // STARTS_WITH
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::STARTS_WITH, "  leading", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::MESSAGE, FilterOperator::STARTS_WITH, "leading", FilterValueType::STRING, true).evaluate(entry).value_or(true)); // Doesn't start with "leading"
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::STARTS_WITH, "  leading", FilterValueType::STRING, false).evaluate(entry).value_or(false)); // CI match

    // ENDS_WITH
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::ENDS_WITH, "spaces  ", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::MESSAGE, FilterOperator::ENDS_WITH, "spaces", FilterValueType::STRING, true).evaluate(entry).value_or(true)); // Doesn't end with "spaces"
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::ENDS_WITH, "SPACES  ", FilterValueType::STRING, false).evaluate(entry).value_or(false)); // CI match

    // CONTAINS
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "and trailing", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "trailing", FilterValueType::STRING, true).evaluate(entry).value_or(false)); // Contains "trailing" substring
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "TRAILING", FilterValueType::STRING, false).evaluate(entry).value_or(false)); // CI match

    // Empty string comparisons
    auto entry_empty_msg = createLogEntry(LogLevel::INFO, "", "empty.log");
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::EQUALS, "", FilterValueType::STRING, true).evaluate(entry_empty_msg).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "", FilterValueType::STRING, true).evaluate(entry_empty_msg).value_or(false)); // Empty string is contained in any string
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::STARTS_WITH, "", FilterValueType::STRING, true).evaluate(entry_empty_msg).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::ENDS_WITH, "", FilterValueType::STRING, true).evaluate(entry_empty_msg).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::MESSAGE, FilterOperator::EQUALS, "a", FilterValueType::STRING, true).evaluate(entry_empty_msg).value_or(true));
}

TEST_F(FilterTestFixture, EvaluateNumericBoundaryTests) {
    auto entry = createLogEntry(LogLevel::INFO, "Value is 100", "boundary.log", {{"count", "100"}});

    // GREATER_THAN_OR_EQUAL
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, "100", FilterValueType::INT, true, "count").evaluate(entry).value_or(false)); // Equal
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, "99", FilterValueType::INT, true, "count").evaluate(entry).value_or(false)); // Greater
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, "101", FilterValueType::INT, true, "count").evaluate(entry).value_or(true)); // Less

    // LESS_THAN_OR_EQUAL
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "100", FilterValueType::INT, true, "count").evaluate(entry).value_or(false)); // Equal
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "101", FilterValueType::INT, true, "count").evaluate(entry).value_or(false)); // Less
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "99", FilterValueType::INT, true, "count").evaluate(entry).value_or(true)); // Greater
}

TEST_F(FilterTestFixture, EvaluateEmptyExpression) {
    auto entry = createLogEntry(LogLevel::INFO, "Any message", "any.log");
    // An empty FilterExpression is created via default construction.
    FilterExpression empty_expr; 
    
    EXPECT_TRUE(empty_expr.evaluate(entry).value_or(false)); // Empty expression should always match

    // Check if it's neither a condition nor a logical operator, implying an empty state.
    EXPECT_FALSE(empty_expr.isCondition()); 
    EXPECT_FALSE(empty_expr.isLogical());   
}

TEST_F(FilterTestFixture, EvaluateStringConversionsForNonStringTypes) {
    // As text, "100" comes before "20".
    auto entry_int = createLogEntry(LogLevel::INFO, "Int value", "int.log", {{"count", "100"}});
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "20", FilterValueType::INT, true, "count").evaluate(entry_int).value_or(false));
}

TEST_F(FilterTestFixture, CustomFieldAccess) {
    auto entry = createLogEntry(LogLevel::INFO, "Log entry", "custom.log", {{"user_id", "abc123"}, {"tenant_id", "xyz789"}});

    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "abc123", FilterValueType::STRING, true, "user_id").evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "XYZ789", FilterValueType::STRING, false, "tenant_id").evaluate(entry).value_or(false)); // Case-insensitive
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "def456", FilterValueType::STRING, true, "user_id").evaluate(entry).value_or(true));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "XYZ789", FilterValueType::STRING, true, "tenant_id").evaluate(entry).value_or(true)); // Case-sensitive mismatch
}

TEST_F(FilterTestFixture, BuiltInFieldsAccess) {
    auto entry = createLogEntry(
        LogLevel::DEBUG,
        "Application heartbeat",
        "main.cpp",
        {{"custom_field", "custom_value"}},
        101,                      // id
        std::chrono::system_clock::now(), // timestamp
        55,                       // sourceLineNumber
        "main_thread",            // threadId
        "AppModule",              // module
        "server-123"              // host
    );

    // Test standard fields
    EXPECT_TRUE(createExpr(LogEntryField::LEVEL, FilterOperator::EQUALS, "DEBUG", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::MESSAGE, FilterOperator::CONTAINS, "heartbeat", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::SOURCE_FILE, FilterOperator::EQUALS, "main.cpp", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::ID, FilterOperator::EQUALS, "101", FilterValueType::INT, true).evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::LINE_NUMBER, FilterOperator::EQUALS, "55", FilterValueType::INT, true).evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::THREAD_ID, FilterOperator::EQUALS, "main_thread", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::MODULE, FilterOperator::EQUALS, "AppModule", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::HOST, FilterOperator::EQUALS, "server-123", FilterValueType::STRING, true).evaluate(entry).value_or(false));
    
    // Test custom field when it also exists
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "custom_value", FilterValueType::STRING, true, "custom_field").evaluate(entry).value_or(false));
}

TEST_F(FilterTestFixture, PreparedExpressionMatchesBareConditionAcrossTypesAndOperators) {
    setenv("TZ", "UTC", 1);
    tzset();

    const auto makeEntry = [&](std::optional<std::string> fieldVal, LogLevel level,
                               std::optional<std::chrono::system_clock::time_point> ts) {
        LogEntry entry;
        entry.level = level;
        entry.message = fieldVal.value_or("");
        entry.timestamp = ts;
        if (fieldVal) {
            entry.customFields["v"] = *fieldVal;
        }
        return entry;
    };

    const auto t1 = Utils::parseTime("2023-05-01 10:00:00").value();
    const auto t2 = Utils::parseTime("2023-05-01 12:00:00").value();

    const std::vector<LogEntry> table = {
        makeEntry(std::nullopt, LogLevel::INFO, std::nullopt),
        makeEntry("", LogLevel::INFO, t1),
        makeEntry("/api/v1/items", LogLevel::INFO, t1),
        makeEntry("/API/V1/ITEMS", LogLevel::WARNING, t2),
        makeEntry("prefix_mid_suffix", LogLevel::ERROR, t2),
        makeEntry("42", LogLevel::INFO, t1),
        makeEntry("-5", LogLevel::DEBUG, t1),
        makeEntry("18446744073709551615", LogLevel::INFO, t1),
        makeEntry("3.14", LogLevel::INFO, t1),
        makeEntry("true", LogLevel::INFO, t1),
        makeEntry("yes", LogLevel::INFO, t1),
        makeEntry("false", LogLevel::INFO, t1),
        makeEntry("1.2.3", LogLevel::INFO, t1),
        makeEntry("2.0.0-alpha.1", LogLevel::INFO, t1),
        makeEntry("192.168.1.10", LogLevel::INFO, t1),
        makeEntry("2001:0db8::10", LogLevel::INFO, t1),
        makeEntry("2023-05-01 10:00:00", LogLevel::INFO, t1),
        makeEntry("2023-05-01 12:00:00", LogLevel::WARNING, t2),
        makeEntry("ERROR", LogLevel::ERROR, t2),
        makeEntry("UNKNOWN", LogLevel::UNKNOWN, std::nullopt),
        makeEntry("not-a-valid-typed-value", LogLevel::INFO, t1),
    };

    const std::vector<FilterOperator> allOps = {
        FilterOperator::EQUALS,
        FilterOperator::NOT_EQUALS,
        FilterOperator::LESS_THAN,
        FilterOperator::GREATER_THAN,
        FilterOperator::LESS_THAN_OR_EQUAL,
        FilterOperator::GREATER_THAN_OR_EQUAL,
        FilterOperator::CONTAINS,
        FilterOperator::NOT_CONTAINS,
        FilterOperator::STARTS_WITH,
        FilterOperator::ENDS_WITH,
        FilterOperator::REGEX,
        FilterOperator::EQUALS_I,
        FilterOperator::NOT_EQUALS_I,
        FilterOperator::CONTAINS_I,
        FilterOperator::NOT_CONTAINS_I,
        FilterOperator::STARTS_WITH_I,
        FilterOperator::ENDS_WITH_I,
        FilterOperator::IN,
        FilterOperator::NOT_IN,
        FilterOperator::IS_PRESENT,
        FilterOperator::IS_ABSENT,
        FilterOperator::IS_NULL,
        FilterOperator::IS_NOT_NULL,
    };

    struct Spec {
        LogEntryField field;
        std::optional<std::string> custom;
        FilterCondition::ValueVariant value;
        FilterValueType valueType;
        bool caseSensitive;
        std::optional<std::string> dtFormat;
    };

    const std::vector<Spec> specs = {
        {LogEntryField::CUSTOM, "v", std::string("/api/v1/items"), FilterValueType::STRING, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("/api/v1/items"), FilterValueType::STRING, false, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("42"), FilterValueType::INT, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("bad-int"), FilterValueType::INT, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", int64_t{42}, FilterValueType::INT, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("3.14"), FilterValueType::DOUBLE, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("bad-dbl"), FilterValueType::DOUBLE, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", double{3.14}, FilterValueType::DOUBLE, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("true"), FilterValueType::BOOL, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("maybe"), FilterValueType::BOOL, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", true, FilterValueType::BOOL, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", true, FilterValueType::AUTO, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("2023-05-01 11:00:00"), FilterValueType::DATETIME, false, "%Y-%m-%d %H:%M:%S"},
        {LogEntryField::CUSTOM, "v", std::string("not-a-date"), FilterValueType::DATETIME, false, "%Y-%m-%d %H:%M:%S"},
        {LogEntryField::TIMESTAMP, std::nullopt, std::string("2023-05-01 11:00:00"), FilterValueType::DATETIME, false, "%Y-%m-%d %H:%M:%S"},
        {LogEntryField::TIMESTAMP, std::nullopt, t1, FilterValueType::DATETIME, false, "%Y-%m-%d %H:%M:%S"},
        {LogEntryField::CUSTOM, "v", std::string("1.2.3"), FilterValueType::VERSION, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("bad-ver"), FilterValueType::VERSION, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("192.168.1.10"), FilterValueType::IP_ADDRESS, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("bad-ip"), FilterValueType::IP_ADDRESS, true, std::nullopt},
        {LogEntryField::LEVEL, std::nullopt, std::string("WARNING"), FilterValueType::LOG_LEVEL, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("WARNING"), FilterValueType::LOG_LEVEL, true, std::nullopt},
        {LogEntryField::LEVEL, std::nullopt, std::string("BOGUS"), FilterValueType::LOG_LEVEL, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("v[0-9]+/items"), FilterValueType::REGEX, false, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("[unclosed"), FilterValueType::REGEX, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("/api/v1/items"), FilterValueType::AUTO, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("/api/v1/items"), FilterValueType::AUTO, false, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("1.2.3"), FilterValueType::AUTO, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("192.168.1.10"), FilterValueType::AUTO, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("42"), FilterValueType::AUTO, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("true"), FilterValueType::AUTO, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("x"), FilterValueType::UNKNOWN, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::vector<std::string>{"/api/v1/items", "42"}, FilterValueType::STRING, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::vector<std::string>{"/api/v1/items", "42"}, FilterValueType::STRING, false, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string(R"(["/api/v1/items", 42, true])"), FilterValueType::STRING, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::string("not-json"), FilterValueType::STRING, true, std::nullopt},
        {LogEntryField::LEVEL, std::nullopt, std::vector<std::string>{"WARN", "ERROR", "BOGUS"}, FilterValueType::STRING, true, std::nullopt},
        {LogEntryField::CUSTOM, "v", std::monostate{}, FilterValueType::STRING, true, std::nullopt},
    };

    for (size_t sIdx = 0; sIdx < specs.size(); ++sIdx) {
        const auto& s = specs[sIdx];
        for (const auto op : allOps) {
            // Skip time_point with non-relational operators only where invalid? No — test all ops for exact parity!
            FilterCondition cond(s.field, op, s.value, s.valueType, s.caseSensitive, s.dtFormat, s.custom);
            FilterExpression expr(cond);

            for (size_t eIdx = 0; eIdx < table.size(); ++eIdx) {
                const auto bare = evaluateCondition(cond, table[eIdx]);
                const auto prepared = expr.evaluate(table[eIdx]);
                ASSERT_EQ(prepared.has_value(), bare.has_value())
                    << "spec=" << sIdx << " op=" << toString(op) << " entry=" << eIdx;
                if (bare.has_value()) {
                    EXPECT_EQ(*prepared, *bare)
                        << "spec=" << sIdx << " op=" << toString(op) << " entry=" << eIdx;
                } else {
                    EXPECT_EQ(prepared.error().code, bare.error().code)
                        << "spec=" << sIdx << " op=" << toString(op) << " entry=" << eIdx;
                }
            }
        }
    }
}

TEST_F(FilterTestFixture, BareConditionMutationIsNeverStale) {
    LogEntry entry = createLogEntry(LogLevel::INFO, "msg", "test.log", {{"path", "/a"}});
    FilterCondition cond(LogEntryField::CUSTOM, FilterOperator::EQUALS, std::string("/a"),
                         FilterValueType::AUTO, true, std::nullopt, "path");
    ASSERT_TRUE(evaluateCondition(cond, entry).value_or(false));

    cond.value = std::string("/b");
    EXPECT_FALSE(evaluateCondition(cond, entry).value_or(true));

    cond.op = FilterOperator::IN;
    cond.value = std::string(R"(["/a", "/c"])");
    EXPECT_TRUE(evaluateCondition(cond, entry).value_or(false));

    cond.value = std::string(R"(["/x", "/y"])");
    EXPECT_FALSE(evaluateCondition(cond, entry).value_or(true));
}

TEST_F(FilterTestFixture, ParseSemanticVersionFastRejectsNonVersionStrings) {
    EXPECT_FALSE(Utils::parseSemanticVersion("").has_value());
    EXPECT_FALSE(Utils::parseSemanticVersion("/api/v1/items").has_value());
    EXPECT_FALSE(Utils::parseSemanticVersion("v1.2.3").has_value());
    EXPECT_FALSE(Utils::parseSemanticVersion("1.2").has_value());
    EXPECT_FALSE(Utils::parseSemanticVersion("12345").has_value());
    ASSERT_TRUE(Utils::parseSemanticVersion("0.0.0").has_value());
    ASSERT_TRUE(Utils::parseSemanticVersion("1.2.3-rc.1+build.4").has_value());
}

TEST_F(FilterTestFixture, ErrorsShowTheBeginningOfALongFieldOnOneLine) {
    LogEntry entry;
    entry.customFields["trace"] = "first line\nsecond line" + std::string(5000, '.');
    for (const auto& [type, value] : {std::pair{FilterValueType::INT, "1"}, {FilterValueType::DOUBLE, "1"}, {FilterValueType::BOOL, "true"},
                                      {FilterValueType::VERSION, "1.2.3"}, {FilterValueType::IP_ADDRESS, "1.2.3.4"}}) {
        const auto condition = FilterCondition::createCustomTyped("trace", FilterOperator::EQUALS, value, type);
        ASSERT_TRUE(condition) << toString(type);
        const auto result = evaluateCondition(*condition, entry);
        ASSERT_FALSE(result) << toString(type);
        EXPECT_TRUE(result.error().message.contains(R"(: first line\nsecond line.)")) << result.error().message;
        EXPECT_LT(result.error().message.size(), 300u);
    }
}
