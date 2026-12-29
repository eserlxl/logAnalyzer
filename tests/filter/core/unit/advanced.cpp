// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "filter/concrete_filters.h"
#include "core/log/types.h"
#include "helper.h"
#include <chrono>

using namespace filter;

class FilterTest : public ::testing::Test {
protected:
    std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    static LogEntry entryAt(const char* time) { return createLogEntry(1, LogLevel::INFO, "msg", Utils::parseTime(time).value()); }
};

TEST_F(FilterTest, RegexFilterCaseSensitive) {
    auto filter_res_cs = RegexFilter::create("Error", true); // Using the new factory, case sensitive
    ASSERT_TRUE(filter_res_cs.has_value()) << filter_res_cs.error().toString();
    auto filter_cs = filter_res_cs.value();

    auto entry1 = createLogEntry(1, LogLevel::INFO, "error found", now, {}, "app.log");
    auto entry2 = createLogEntry(2, LogLevel::INFO, "Error found", now, {}, "app.log");
    EXPECT_FALSE(filter_cs->matches(entry1));
    EXPECT_TRUE(filter_cs->matches(entry2));

    auto filter_res_icase = RegexFilter::create("[Ee]rror", false); // Using the new factory, case insensitive flag will be applied
    ASSERT_TRUE(filter_res_icase.has_value()) << filter_res_icase.error().toString();
    auto filter_icase = filter_res_icase.value();

    EXPECT_TRUE(filter_icase->matches(entry1)); // Should match 'error'
    EXPECT_TRUE(filter_icase->matches(entry2)); // Should match 'Error'

    // Test with a complex regex and mixed case
    auto filter_complex_res = RegexFilter::create("^(warn|error|fatal).*$", false);
    ASSERT_TRUE(filter_complex_res.has_value()) << filter_complex_res.error().toString();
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

TEST_F(FilterTest, TimeRangeFilterMatchesHalfOpenRange) {
    const auto start = Utils::parseAbsoluteTime("2023-01-15 10:00:00").value();
    const auto end = Utils::parseAbsoluteTime("2023-01-15 11:00:00").value();
    const TimeRangeFilter filter(start, end);

    EXPECT_FALSE(filter.matches(entryAt("2023-01-15 09:59:59")));
    EXPECT_TRUE(filter.matches(entryAt("2023-01-15 10:00:00")));
    EXPECT_TRUE(filter.matches(entryAt("2023-01-15 10:30:00")));
    EXPECT_FALSE(filter.matches(entryAt("2023-01-15 11:00:00")));
    EXPECT_FALSE(filter.matches(entryAt("2023-01-15 12:00:00")));

    LogEntry withoutTimestamp;
    withoutTimestamp.level = LogLevel::INFO;
    withoutTimestamp.message = "missing";
    EXPECT_FALSE(filter.matches(withoutTimestamp));
}
