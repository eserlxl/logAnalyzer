// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "filter/core.h"
#include "filter/condition.h" // Added
#include "filter/types.h" // Added
#include "filter/concrete_filters.h" // Added
#include "core/log/types.h"
#include "helper.h"
#include <chrono>
#include <map>
#include <sstream>
#include <tuple>
#include <cmath>

using namespace filter;

// Define epsilon for floating point comparisons if not already available
constexpr double EPSILON = 1e-9;

class FilterTest : public ::testing::Test {
protected:
    std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    static LogEntry entryAt(const char* time) { return createLogEntry(1, LogLevel::INFO, "msg", Utils::parseTime(time).value()); }
};

TEST_F(FilterTest, SourceFileFilterRegex) {
    SourceFileFilter filter("server.*\\.log", PatternType::Regex); // Matches server anything .log
    auto entry1 = createLogEntry(1, LogLevel::INFO, "Server started", now, {}, "server-alpha.log");
    auto entry2 = createLogEntry(2, LogLevel::INFO, "Production server log", now, {}, "production.server.log");
    auto entry3 = createLogEntry(3, LogLevel::INFO, "No match", now, {}, "server_log");
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_TRUE(filter.matches(entry2));
    EXPECT_FALSE(filter.matches(entry3));

    SourceFileFilter filter_icase("SERVER.*\\.LOG", PatternType::Regex, false);
    auto entry4 = createLogEntry(4, LogLevel::INFO, "Server started", now, {}, "Server-Alpha.log");
    EXPECT_TRUE(filter_icase.matches(entry4));
}

TEST_F(FilterTest, SourceFileFilterWildcard) {
    // New test for standardized wildcard behavior (anchored)
    SourceFileFilter filter("server*.log", PatternType::Wildcard);
    auto entry1 = createLogEntry(1, LogLevel::INFO, "Match", now, {}, "server-alpha.log");
    auto entry2 = createLogEntry(2, LogLevel::INFO, "No Match", now, {}, "production.server.log");
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_FALSE(filter.matches(entry2)); // Should not match because of anchored regex
}

TEST_F(FilterTest, FieldValueFilterRegex) {
    // Default caseSensitive is false, so it should be case-insensitive
    FieldValueFilter filter_regex("error_code", R"(ERR\d{3})", PatternType::Regex);
    auto entry3 = createLogEntry(3, LogLevel::ERROR, "DB error", now, {{"error_code", "ERR501"}}, "app.log");
    auto entry4 = createLogEntry(4, LogLevel::ERROR, "Network error", now, {{"error_code", "err200"}}, "app.log");
    EXPECT_TRUE(filter_regex.matches(entry3)); // ERR501 matches ERR\d{3} case-insensitively
    EXPECT_TRUE(filter_regex.matches(entry4)); // err200 matches ERR\d{3} case-insensitively

    FieldValueFilter filter_regex_icase_explicit("error_code", R"(ERR\d{3})", PatternType::Regex, false);
    EXPECT_TRUE(filter_regex_icase_explicit.matches(entry3)); // ERR501 matches ERR\\d{3} case-insensitively
    EXPECT_TRUE(filter_regex_icase_explicit.matches(entry4)); // err200 matches ERR\\d{3} case-insensitively
    entry3.customFields["error_code"] = "db:ERR501/retry";
    EXPECT_TRUE(filter_regex.matches(entry3));
}

TEST_F(FilterTest, FieldValueFilterRegexCaseSensitive) {
    FieldValueFilter filter_regex_cs("error_code", R"(ERR\d{3})", PatternType::Regex, true); // Explicitly case sensitive
    auto entry3 = createLogEntry(3, LogLevel::ERROR, "DB error", now, {{"error_code", "ERR501"}}, "app.log");
    auto entry4 = createLogEntry(4, LogLevel::ERROR, "Network error", now, {{"error_code", "err200"}}, "app.log");
    EXPECT_TRUE(filter_regex_cs.matches(entry3));
    EXPECT_FALSE(filter_regex_cs.matches(entry4)); // Should not match 'err'
}

TEST_F(FilterTest, RegexFilterCaseSensitive) {
    auto filter_res_cs = RegexFilter::create("Error", true); // Using the new factory, case sensitive
    ASSERT_TRUE(filter_res_cs.has_value()) << filter_res_cs.error();
    auto filter_cs = filter_res_cs.value();

    auto entry1 = createLogEntry(1, LogLevel::INFO, "error found", now, {}, "app.log");
    auto entry2 = createLogEntry(2, LogLevel::INFO, "Error found", now, {}, "app.log");
    EXPECT_FALSE(filter_cs->matches(entry1));
    EXPECT_TRUE(filter_cs->matches(entry2));

    auto filter_res_icase = RegexFilter::create("[Ee]rror", false); // Using the new factory, case insensitive flag will be applied
    ASSERT_TRUE(filter_res_icase.has_value()) << filter_res_icase.error();
    auto filter_icase = filter_res_icase.value();

    EXPECT_TRUE(filter_icase->matches(entry1)); // Should match 'error'
    EXPECT_TRUE(filter_icase->matches(entry2)); // Should match 'Error'

    // Test with a complex regex and mixed case
    auto filter_complex_res = RegexFilter::create("^(warn|error|fatal).*$", false);
    ASSERT_TRUE(filter_complex_res.has_value()) << filter_complex_res.error();
    auto filter_complex = filter_complex_res.value();
    EXPECT_TRUE(filter_complex->matches(createLogEntry(3, LogLevel::WARNING, "Warning: Something happened", now, {}, "app.log")));
    EXPECT_TRUE(filter_complex->matches(createLogEntry(4, LogLevel::ERROR, "ERROR: Critical issue", now, {}, "app.log")));
    EXPECT_TRUE(filter_complex->matches(createLogEntry(5, LogLevel::FATAL, "fatal: System down", now, {}, "app.log")));
    EXPECT_FALSE(filter_complex->matches(createLogEntry(6, LogLevel::INFO, "info: All good", now, {}, "app.log")));
}

TEST_F(FilterTest, RegexFilterInvalidPattern) {
    auto filter_res = RegexFilter::create("["); // Invalid regex pattern
    EXPECT_FALSE(filter_res.has_value());
    EXPECT_EQ(filter_res.error().code, Code::InvalidRegex);
    // The rest of the message varies by platform and compiler.
    EXPECT_TRUE(filter_res.error().message.starts_with("Invalid regex pattern '[': ")) << filter_res.error().message;
}


TEST_F(FilterTest, NumericComparisonFilter) {
    // EQ
    NumericComparisonFilter eq_filter("status_code", 200, NumericComparisonFilter::Operator::EQ);
    auto entry_eq_match = createLogEntry(1, LogLevel::INFO, "Success", now, {{"status_code", "200"}}, "web.log");
    auto entry_eq_mismatch = createLogEntry(2, LogLevel::INFO, "Not found", now, {{"status_code", "404"}}, "web.log");
    auto entry_eq_double = createLogEntry(3, LogLevel::INFO, "Partial OK", now, {{"status_code", "200.75"}, {"response_time", "250.75"}}, "web.log");
    EXPECT_TRUE(eq_filter.matches(entry_eq_match));
    EXPECT_FALSE(eq_filter.matches(entry_eq_mismatch));
    EXPECT_FALSE(eq_filter.matches(entry_eq_double));

    // NEQ
    NumericComparisonFilter neq_filter("status_code", 200, NumericComparisonFilter::Operator::NEQ);
    EXPECT_FALSE(neq_filter.matches(entry_eq_match));
    EXPECT_TRUE(neq_filter.matches(entry_eq_mismatch));

    // Ordering against a field that is below, equal to and above the constant
    using Op = NumericComparisonFilter::Operator;
    for (const auto& [op, below, equal, above] : {std::tuple{Op::GT, false, false, true}, std::tuple{Op::LT, true, false, false},
                                                  std::tuple{Op::GTE, false, true, true}, std::tuple{Op::LTE, true, true, false}}) {
        EXPECT_EQ(NumericComparisonFilter("response_time", 300.5, op).matches(entry_eq_double), below) << static_cast<int>(op);
        EXPECT_EQ(NumericComparisonFilter("response_time", 250.75, op).matches(entry_eq_double), equal) << static_cast<int>(op);
        EXPECT_EQ(NumericComparisonFilter("response_time", 100.5, op).matches(entry_eq_double), above) << static_cast<int>(op);
        EXPECT_FALSE(NumericComparisonFilter("response_time", 100.5, op).matches(entry_eq_match)) << "no such field";
    }
    const auto entry_negative = createLogEntry(5, LogLevel::INFO, "Clock drift", now, {{"drift", "-1.5"}}, "web.log");
    EXPECT_FALSE(NumericComparisonFilter("drift", -1, Op::EQ).matches(entry_negative));

    // Field not found
    NumericComparisonFilter missing_field_filter("non_existent_field", 100, NumericComparisonFilter::Operator::EQ);
    EXPECT_FALSE(missing_field_filter.matches(entry_eq_match));

    // Non-numeric field
    NumericComparisonFilter non_numeric_filter("status_code", 100, NumericComparisonFilter::Operator::EQ);
    auto entry_non_numeric = createLogEntry(4, LogLevel::INFO, "Text status", now, {{"status_code", "OK"}}, "web.log");
    EXPECT_FALSE(non_numeric_filter.matches(entry_non_numeric));
}

TEST_F(FilterTest, NumericComparisonFilterFloatingPointPrecision) {
    // Test EQ with values very close
    NumericComparisonFilter eq_filter("value", 100.0, NumericComparisonFilter::Operator::EQ);
    EXPECT_TRUE(eq_filter.matches(createLogEntry(1, LogLevel::INFO, "msg", now, {{"value", "100.00000000000001"}}, "log")));
    EXPECT_FALSE(eq_filter.matches(createLogEntry(1, LogLevel::INFO, "msg", now, {{"value", "100.0000000001"}}, "log")));
    EXPECT_FALSE(eq_filter.matches(createLogEntry(2, LogLevel::INFO, "msg", now, {{"value", "99.9999999999"}}, "log")));
    EXPECT_FALSE(eq_filter.matches(createLogEntry(3, LogLevel::INFO, "msg", now, {{"value", "100.000001"}}, "log")));

    // Test NEQ with values very close
    NumericComparisonFilter neq_filter("value", 100.0, NumericComparisonFilter::Operator::NEQ);
    EXPECT_FALSE(neq_filter.matches(createLogEntry(4, LogLevel::INFO, "msg", now, {{"value", "100.00000000000001"}}, "log")));
    EXPECT_TRUE(neq_filter.matches(createLogEntry(4, LogLevel::INFO, "msg", now, {{"value", "100.0000000001"}}, "log")));
    EXPECT_TRUE(neq_filter.matches(createLogEntry(5, LogLevel::INFO, "msg", now, {{"value", "99.9999999999"}}, "log")));
    EXPECT_TRUE(neq_filter.matches(createLogEntry(6, LogLevel::INFO, "msg", now, {{"value", "100.000001"}}, "log")));
}

// The dotted names are other names for the same classes. A dot in a key has no meaning of its own.
static_assert(std::is_same_v<DottedKeyFieldValueFilter, FieldValueFilter>);
static_assert(std::is_same_v<DottedKeyNumericComparisonFilter, NumericComparisonFilter>);
static_assert(std::is_same_v<DottedKeyBoolFilter, BoolFilter>);
static_assert(std::is_same_v<DottedKeyValueSetFilter, ValueSetFilter>);

TEST_F(FilterTest, KeysWithDotsAreWholeNames) {
    const auto entry = createLogEntry(1, LogLevel::INFO, "msg", now, {{"user.id", "1"}});
    for (const auto& [key, found] : {std::pair{"user.id", true}, {"account.id", false}, {"id", false}}) {
        SCOPED_TRACE(key);
        EXPECT_EQ(FieldValueFilter(key, "1").matches(entry), found);
        EXPECT_EQ(NumericComparisonFilter(key, 1, NumericComparisonFilter::Operator::EQ).matches(entry), found);
        EXPECT_EQ(BoolFilter(key, true).matches(entry), found);
        EXPECT_EQ(ValueSetFilter(key, {"1"}, true).matches(entry), found);
    }
    const DottedKeyFieldValueFilter admins = {"user.role", "admin"};
    EXPECT_TRUE(admins.matches(createLogEntry(2, LogLevel::INFO, "msg", now, {{"user.role", "Admin"}})));
}

TEST_F(FilterTest, DottedKeyFieldValueFilterWildcardSubstringMatch) {
    DottedKeyFieldValueFilter filter("request.path", "/api/*/users", PatternType::Wildcard);
    auto entry1 = createLogEntry(1, LogLevel::INFO, "msg", now, {{"request.path", "/api/v1/users"}}, "api.log");
    auto entry2 = createLogEntry(2, LogLevel::INFO, "msg", now, {{"request.path", "/api/v2/admin/users"}}, "api.log");
    auto entry3 = createLogEntry(3, LogLevel::INFO, "msg", now, {{"request.path", "/api/v1/data"}}, "api.log");
    
    // NOTE: Wildcards are now anchored to match the full string (standard glob behavior).
    // "/internal/api/v1/users" should NOT match "/api/*/users" because of the prefix.
    auto entry4 = createLogEntry(4, LogLevel::INFO, "msg", now, {{"request.path", "/internal/api/v1/users"}}, "api.log");

    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_TRUE(filter.matches(entry2));
    EXPECT_FALSE(filter.matches(entry3));
    EXPECT_FALSE(filter.matches(entry4)); // Changed expectation to FALSE
}

TEST_F(FilterTest, TimeRangeFilterFromStrings) {
    // Valid case
    auto filter_res = TimeRangeFilter::fromStrings("2023-01-15 10:00:00", "2023-01-15 11:00:00");
    ASSERT_TRUE(filter_res.has_value()) << filter_res.error();
    auto filter = filter_res.value();
    
    EXPECT_TRUE(filter.matches(entryAt("2023-01-15 10:30:00")));
    EXPECT_FALSE(filter.matches(entryAt("2023-01-15 12:00:00")));

    // Invalid start time
    auto invalid_start_res = TimeRangeFilter::fromStrings("invalid-date", "2023-01-15 11:00:00");
    EXPECT_FALSE(invalid_start_res.has_value());
    EXPECT_NE(invalid_start_res.error().find("Invalid"), std::string::npos);

    // Invalid end time
    auto invalid_end_res = TimeRangeFilter::fromStrings("2023-01-15 10:00:00", "invalid-date");
    EXPECT_FALSE(invalid_end_res.has_value());
    EXPECT_NE(invalid_end_res.error().find("Invalid"), std::string::npos);
}

TEST_F(FilterTest, TimeRangeFilterForDay) {
    // Valid case YYYY-MM-DD
    auto filter_res_ymd = TimeRangeFilter::forDay("2023-03-10");
    ASSERT_TRUE(filter_res_ymd.has_value()) << filter_res_ymd.error();
    auto filter_ymd = filter_res_ymd.value();

    EXPECT_TRUE(filter_ymd.matches(entryAt("2023-03-10 08:30:00")));
    EXPECT_TRUE(filter_ymd.matches(entryAt("2023-03-10 22:15:00")));
    EXPECT_TRUE(filter_ymd.matches(entryAt("2023-03-10 23:59:59")));
    EXPECT_FALSE(filter_ymd.matches(entryAt("2023-03-09 23:59:59")));
    EXPECT_FALSE(filter_ymd.matches(entryAt("2023-03-11 00:00:00")));

    // Valid case MM/DD/YYYY
    auto filter_res_mdy = TimeRangeFilter::forDay("03/10/2023");
    ASSERT_TRUE(filter_res_mdy.has_value()) << filter_res_mdy.error();
    auto filter_mdy = filter_res_mdy.value();
    EXPECT_TRUE(filter_mdy.matches(entryAt("2023-03-10 08:30:00")));

    // Invalid date format
    auto invalid_date_res = TimeRangeFilter::forDay("not-a-date");
    EXPECT_FALSE(invalid_date_res.has_value());
    EXPECT_NE(invalid_date_res.error().find("Invalid date format"), std::string::npos);
}

TEST_F(FilterTest, TimeRangeFilterSince) {
    auto filter_res = TimeRangeFilter::since("5m ago");
    ASSERT_TRUE(filter_res.has_value()) << filter_res.error();
    auto filter = filter_res.value();
    
    // Robustness fix: Use a wider gap to avoid race conditions with multiple now() calls.
    // "5m ago" puts the start time at roughly T - 5m.
    // We test with T - 2m (should be safely inside) and T - 20m (should be safely outside).
    // Even if execution stalls for a few seconds/minutes, the gap is large enough.
    auto time_in = std::chrono::system_clock::now() - std::chrono::minutes(2);
    auto time_out = std::chrono::system_clock::now() - std::chrono::minutes(20);

    auto entry1 = createLogEntry(1, LogLevel::INFO, "In time", time_in, {}, "time.log");
    auto entry2 = createLogEntry(2, LogLevel::INFO, "Out of time", time_out, {}, "time.log");

    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_FALSE(filter.matches(entry2));

    // Invalid relative time
    auto invalid_rel_time_res = TimeRangeFilter::since("foo bar");
    EXPECT_FALSE(invalid_rel_time_res.has_value());
    EXPECT_NE(invalid_rel_time_res.error().find("Invalid relative time format"), std::string::npos);
    
    // Another invalid relative time
    auto invalid_rel_time_res2 = TimeRangeFilter::since("1 year from now");
    EXPECT_FALSE(invalid_rel_time_res2.has_value());
    EXPECT_NE(invalid_rel_time_res2.error().find("Invalid relative time format"), std::string::npos);
}
