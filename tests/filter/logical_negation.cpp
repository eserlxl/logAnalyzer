// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"

using namespace filter;

TEST_F(FilterTestFixture, GroupsAndNegationsFollowTheirTruthTables) {
    const auto contains = [](const char* text) {
        return FilterExpression::create(createCondition(LogEntryField::MESSAGE, FilterOperator::CONTAINS, text));
    };
    const auto a = contains("A"), b = contains("B"), c = contains("C");
    for (const char* message : {"", "A", "B", "C", "AB", "AC", "BC", "ABC"}) {
        SCOPED_TRACE(message);
        const auto entry = createLogEntry(LogLevel::INFO, message);
        const bool hasA = entry.message.contains('A'), hasB = entry.message.contains('B'), hasC = entry.message.contains('C');
        EXPECT_EQ(a.Not().Not().evaluate(entry), hasA);
        EXPECT_EQ(a.And(b).evaluate(entry), hasA && hasB);
        EXPECT_EQ(a.And(b).Not().evaluate(entry), !(hasA && hasB));
        EXPECT_EQ(a.Or(b).evaluate(entry), hasA || hasB);
        EXPECT_EQ(a.Or(b).Not().evaluate(entry), !(hasA || hasB));
        EXPECT_EQ(a.And(b.Or(c)).Not().evaluate(entry), !(hasA && (hasB || hasC)));
    }
}

TEST_F(FilterTestFixture, OrKeepsTheFirstErrorUnlessAnOperandMatches) {
    auto entry = createLogEntry(LogLevel::ERROR, "request", "access.log", {{"status", "-"}, {"size", "?"}});
    const auto status = createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL,
                                   "500", FilterValueType::INT, true, "status");
    const auto size = createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN,
                                 "0", FilterValueType::INT, true, "size");
    const auto error = createExpr(LogEntryField::LEVEL, FilterOperator::EQUALS, "ERROR");
    const auto either = status.Or(size).Or(error);
    EXPECT_TRUE(either.evaluate(entry).value_or(false));
    EXPECT_FALSE(either.Not().evaluate(entry).value_or(true));

    entry.level = LogLevel::INFO;
    for (const auto& expr : {status, status.Not(), status.And(size), either, either.Not()}) {
        const auto result = expr.evaluate(entry);
        ASSERT_FALSE(result.has_value()) << expr.toString();
        EXPECT_EQ(result.error().code, Code::ConversionError);
        EXPECT_EQ(result.error().message, "Field value is not a valid INT: -");
    }
}

TEST_F(FilterTestFixture, OneOperandDecidesAGroupNextToAnError) {
    const auto entry = createLogEntry(LogLevel::INFO, "message", "app.log", {{"status", "-"}});
    const auto error = createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "500", FilterValueType::INT, true, "status");
    const auto matches = createExpr(LogEntryField::MESSAGE, FilterOperator::EQUALS, "message");
    const auto fails = createExpr(LogEntryField::MESSAGE, FilterOperator::EQUALS, "other");
    for (const auto op : {FilterLogicalOperator::AND, FilterLogicalOperator::OR}) {
        const bool isOr = op == FilterLogicalOperator::OR;
        const auto& deciding = isOr ? matches : fails;
        const auto& open = isOr ? fails : matches;
        for (const bool negated : {false, true}) {
            SCOPED_TRACE(testing::Message() << "or " << isOr << ", negated " << negated);
            EXPECT_EQ(FilterExpression(op, {error, deciding}, negated).evaluate(entry), isOr != negated);
            EXPECT_EQ(FilterExpression(op, {deciding, error}, negated).evaluate(entry), isOr != negated);
            EXPECT_FALSE(FilterExpression(op, {error, open}, negated).evaluate(entry).has_value());
            EXPECT_FALSE(FilterExpression(op, {open, error}, negated).evaluate(entry).has_value());
        }
    }
}

TEST_F(FilterTestFixture, MissingFieldIsFalseAndItsNegationTrue) {
    // Create a log entry that specifically does NOT have a 'customField'
    LogEntry entry;
    entry.message = "Test message";
    entry.level = LogLevel::INFO;
    entry.sourceFile = "test.log";

    // Create a condition that tries to evaluate a non-existent custom field
    auto condResult = FilterCondition::createCustomString("nonExistentField", FilterOperator::EQUALS, "value");
    ASSERT_TRUE(condResult.has_value());
    FilterExpression expr_missing_field = FilterExpression::create(condResult.value());

    // --- Test direct evaluation ---
    auto evaluation_result = expr_missing_field.evaluate(entry);
    ASSERT_TRUE(evaluation_result.has_value()) << "Evaluation of missing field should not error out.";
    EXPECT_FALSE(evaluation_result.value()) << "Evaluation of missing field should return false.";

    // --- Test negated evaluation ---
    FilterExpression negated_expr_missing_field = expr_missing_field.Not();
    auto negated_evaluation_result = negated_expr_missing_field.evaluate(entry);
    // The negation of false is true.
    ASSERT_TRUE(negated_evaluation_result.has_value()) << "Negated evaluation of missing field should not error out.";
    EXPECT_TRUE(negated_evaluation_result.value()) << "Negated evaluation of missing field should return true.";
}
