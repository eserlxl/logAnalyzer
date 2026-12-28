// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "filter/core.h"
#include "filter/condition.h" // Added
#include "filter/types.h" // Added
#include "filter/expression.h"
#include "filter/concrete_filters.h" // Added
#include "core/log/types.h"
#include "utils/version.h"
#include "utils/ip_address.h"
#include "utils/time.h"
#include <chrono>
#include <map>

using namespace filter;

class FilterIteration2Test : public ::testing::Test {
protected:
    LogEntry createEntry(const std::string& msg, const std::map<std::string, std::string>& custom = {}) {
        LogEntry entry;
        entry.level = LogLevel::INFO;
        entry.message = msg;
        entry.customFields = custom;
        entry.timestamp = std::chrono::system_clock::now();
        entry.sourceFile = "test.log";
        return entry;
    }
};

// 1. AUTO type inference tests
TEST_F(FilterIteration2Test, AutoTypeInference) {
    LogEntry entry = createEntry("test message", {{"version", "1.2.3"}, {"ip", "192.168.1.1"}, {"count", "42"}, {"price", "19.99"}, {"active", "true"}});

    // Version
    auto condVer = FilterCondition::createCustomTyped("version", FilterOperator::GREATER_THAN, "1.0.0", FilterValueType::AUTO).value();
    EXPECT_TRUE(FilterExpression(condVer).evaluate(entry).value());

    // IP Address
    auto condIp = FilterCondition::createCustomTyped("ip", FilterOperator::EQUALS, "192.168.1.1", FilterValueType::AUTO).value();
    EXPECT_TRUE(FilterExpression(condIp).evaluate(entry).value());

    // INT
    auto condInt = FilterCondition::createCustomTyped("count", FilterOperator::GREATER_THAN, "40", FilterValueType::AUTO).value();
    EXPECT_TRUE(FilterExpression(condInt).evaluate(entry).value());

    // DOUBLE
    auto condDouble = FilterCondition::createCustomTyped("price", FilterOperator::LESS_THAN, "20.0", FilterValueType::AUTO).value();
    EXPECT_TRUE(FilterExpression(condDouble).evaluate(entry).value());

    // BOOL
    auto condBool = FilterCondition::createCustomTyped("active", FilterOperator::EQUALS, "true", FilterValueType::AUTO).value();
    EXPECT_TRUE(FilterExpression(condBool).evaluate(entry).value());
}

// 2. IN and NOT_IN compare the text of the list members, also with a stated type
TEST_F(FilterIteration2Test, InNotInCompareTextOfTypedArrays) {
    LogEntry entry = createEntry("msg", {{"val", "42"}, {"flag", "false"}});
    const auto matches = [&](const char* field, FilterOperator op, const char* list, FilterValueType type) {
        return FilterExpression(FilterCondition::createCustomTyped(field, op, list, type).value()).evaluate(entry).value();
    };
    EXPECT_TRUE(matches("val", FilterOperator::IN, "[40, 41, 42, 43]", FilterValueType::INT));
    EXPECT_FALSE(matches("val", FilterOperator::IN, "[1, 2, 42.0]", FilterValueType::INT));
    EXPECT_TRUE(matches("val", FilterOperator::NOT_IN, "[1, 2, 3]", FilterValueType::INT));
    EXPECT_FALSE(matches("val", FilterOperator::NOT_IN, "[1, 42]", FilterValueType::INT));
    EXPECT_TRUE(matches("flag", FilterOperator::IN, "[false, 0]", FilterValueType::BOOL));
    EXPECT_FALSE(matches("flag", FilterOperator::IN, "[0, \"no\"]", FilterValueType::BOOL));
}

// 3. Error propagation tests
TEST_F(FilterIteration2Test, ErrorPropagation) {
    LogEntry entry = createEntry("msg", {{"bad_int", "not_a_number"}});

    auto cond = FilterCondition::createCustomTyped("CUSTOM", FilterOperator::EQUALS, "42", FilterValueType::INT).value();
    cond.customField = "bad_int";

    auto result = FilterExpression(cond).evaluate(entry);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::ConversionError);
}

// 4. DottedKey filter tests (renamed from CustomField*)
TEST_F(FilterIteration2Test, DottedKeyFilters) {
    LogEntry entry = createEntry("msg", {{"a.b.c", "target"}});

    DottedKeyFieldValueFilter filter("a.b.c", "target");
    EXPECT_TRUE(filter.matches(entry));

    DottedKeyFieldValueFilter filterFail("a.b.c", "other");
    EXPECT_FALSE(filterFail.matches(entry));
}

// 5. SourceFileFilter glob matching tests (Anchored)
TEST_F(FilterIteration2Test, SourceFileFilterGlobAnchored) {
    LogEntry entry;
    entry.sourceFile = "server.log";

    SourceFileFilter filter1("server*", PatternType::Wildcard);
    EXPECT_TRUE(filter1.matches(entry));

    SourceFileFilter filter2("*.log", PatternType::Wildcard);
    EXPECT_TRUE(filter2.matches(entry));

    entry.sourceFile = "my-server.log";
    EXPECT_FALSE(filter1.matches(entry)); // ^server.*$ does not match my-server.log
    
    SourceFileFilter filter3("*server*", PatternType::Wildcard);
    EXPECT_TRUE(filter3.matches(entry));
}
