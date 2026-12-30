// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "analyzer/core.h"
#include "filter/concrete_filters.h"
#include "filter/parser.h"
#include "core/log/types.h"
#include <chrono>
#include <map>
#include <ranges>

using namespace filter;

// Test fixture for creating LogEntry objects
class FilterTest : public ::testing::Test {
protected:
    LogEntry createLogEntry(
        size_t id,
        const std::string& sourceFile,
        std::chrono::system_clock::time_point timestamp,
        LogLevel level,
        const std::string& message,
        const std::map<std::string, std::string>& customFields = {}
    ) {
        LogEntry entry;
        entry.id = id;
        entry.sourceFile = sourceFile;
        entry.timestamp = timestamp;
        entry.level = level;
        entry.message = message;
        entry.customFields = customFields;
        return entry;
    }

    std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
};

TEST_F(FilterTest, LevelFilterTest) {
    LevelFilter filter(LogLevel::INFO);
    auto entry_info = createLogEntry(1, "app.log", now, LogLevel::INFO, "Info message");
    auto entry_debug = createLogEntry(2, "app.log", now, LogLevel::DEBUG, "Debug message");
    auto entry_warning = createLogEntry(3, "app.log", now, LogLevel::WARNING, "Warning message");

    EXPECT_TRUE(filter.matches(entry_info));
    EXPECT_FALSE(filter.matches(entry_debug));
    EXPECT_FALSE(filter.matches(entry_warning));
}

TEST_F(FilterTest, MinLevelFilterTest) {
    MinLevelFilter filter(LogLevel::WARNING);
    auto entry_fatal = createLogEntry(1, "app.log", now, LogLevel::FATAL, "Fatal error");
    auto entry_error = createLogEntry(2, "app.log", now, LogLevel::ERROR, "Error occurred");
    auto entry_warning = createLogEntry(3, "app.log", now, LogLevel::WARNING, "Warning message");
    auto entry_info = createLogEntry(4, "app.log", now, LogLevel::INFO, "Info message");
    auto entry_debug = createLogEntry(5, "app.log", now, LogLevel::DEBUG, "Debug message");

    EXPECT_TRUE(filter.matches(entry_fatal));
    EXPECT_TRUE(filter.matches(entry_error));
    EXPECT_TRUE(filter.matches(entry_warning));
    EXPECT_FALSE(filter.matches(entry_info));
    EXPECT_FALSE(filter.matches(entry_debug));
}

TEST_F(FilterTest, MaxLevelFilterTest) {
    MaxLevelFilter filter(LogLevel::WARNING);
    auto entry_trace   = createLogEntry(1, "app.log", now, LogLevel::TRACE,    "Trace message");
    auto entry_debug   = createLogEntry(2, "app.log", now, LogLevel::DEBUG,    "Debug message");
    auto entry_info    = createLogEntry(3, "app.log", now, LogLevel::INFO,     "Info message");
    auto entry_warning = createLogEntry(4, "app.log", now, LogLevel::WARNING,  "Warning message");
    auto entry_error   = createLogEntry(5, "app.log", now, LogLevel::ERROR,    "Error occurred");
    auto entry_critical= createLogEntry(6, "app.log", now, LogLevel::CRITICAL, "Critical failure");
    auto entry_fatal   = createLogEntry(7, "app.log", now, LogLevel::FATAL,    "Fatal error");

    EXPECT_TRUE(filter.matches(entry_trace));
    EXPECT_TRUE(filter.matches(entry_debug));
    EXPECT_TRUE(filter.matches(entry_info));
    EXPECT_TRUE(filter.matches(entry_warning));
    EXPECT_FALSE(filter.matches(entry_error));
    EXPECT_FALSE(filter.matches(entry_critical));
    EXPECT_FALSE(filter.matches(entry_fatal));
}

TEST_F(FilterTest, KeywordFilterSingle) {
    KeywordFilter filter("error", true);
    auto entry1 = createLogEntry(1, "app.log", now, LogLevel::INFO, "An error occurred");
    auto entry2 = createLogEntry(2, "app.log", now, LogLevel::INFO, "All good");
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_FALSE(filter.matches(entry2));
}

TEST_F(FilterTest, KeywordFilterSingleCaseInsensitive) {
    KeywordFilter filter("Error", false);
    auto entry1 = createLogEntry(1, "app.log", now, LogLevel::INFO, "An error occurred");
    auto entry2 = createLogEntry(2, "app.log", now, LogLevel::INFO, "ERROR");
    auto entry3 = createLogEntry(3, "app.log", now, LogLevel::INFO, "No issues here");
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_TRUE(filter.matches(entry2));
    EXPECT_FALSE(filter.matches(entry3));
}

TEST_F(FilterTest, KeywordFilterMultiAny) {
    KeywordFilter filter({"error", "failed"}, KeywordFilter::Logic::OR);
    auto entry1 = createLogEntry(1, "app.log", now, LogLevel::INFO, "Request failed");
    auto entry2 = createLogEntry(2, "app.log", now, LogLevel::INFO, "An error was found");
    auto entry3 = createLogEntry(3, "app.log", now, LogLevel::INFO, "Success");
    auto upper = createLogEntry(4, "app.log", now, LogLevel::INFO, "ERROR occurred");
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_TRUE(filter.matches(entry2));
    EXPECT_FALSE(filter.matches(entry3));
    EXPECT_TRUE(filter.matches(upper));
    KeywordFilter sensitive({"error", "failed"}, KeywordFilter::Logic::OR, true);
    EXPECT_TRUE(sensitive.matches(entry2));
    EXPECT_FALSE(sensitive.matches(upper));
}

TEST_F(FilterTest, KeywordFilterEmptyListAny) {
    KeywordFilter filter({}, KeywordFilter::Logic::OR); // Empty list for OR (formerly ANY)
    auto entry = createLogEntry(1, "app.log", now, LogLevel::INFO, "Any message");
    EXPECT_FALSE(filter.matches(entry)); // Empty ANY list should never match
}

TEST_F(FilterTest, KeywordFilterEmptyListAll) {
    KeywordFilter filter({}, KeywordFilter::Logic::AND); // Empty list for AND (formerly ALL)
    auto entry = createLogEntry(1, "app.log", now, LogLevel::INFO, "Any message");
    EXPECT_TRUE(filter.matches(entry)); // Empty ALL list should always match (vacuously true)
}

TEST_F(FilterTest, KeywordFilterMultiAll) {
    KeywordFilter filter({"database", "connection", "failed"}, KeywordFilter::Logic::AND);
    auto entry1 = createLogEntry(1, "db.log", now, LogLevel::ERROR, "Database connection failed");
    auto entry2 = createLogEntry(2, "db.log", now, LogLevel::WARNING, "Database connection is slow");
    auto entry3 = createLogEntry(3, "db.log", now, LogLevel::ERROR, "Request failed");
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_FALSE(filter.matches(entry2));
    EXPECT_FALSE(filter.matches(entry3));
    KeywordFilter sensitive({"database", "connection", "failed"}, KeywordFilter::Logic::AND, true);
    EXPECT_FALSE(sensitive.matches(entry1));
    EXPECT_TRUE(sensitive.matches(createLogEntry(4, "db.log", now, LogLevel::ERROR, "database connection failed")));
}

TEST_F(FilterTest, KeywordFilterEmptyLogMessage) {
    KeywordFilter filter_any({"error"}, KeywordFilter::Logic::OR);
    KeywordFilter filter_all({"error"}, KeywordFilter::Logic::AND);

    auto entry_empty_msg = createLogEntry(1, "file.log", now, LogLevel::INFO, "");
    auto entry_with_msg = createLogEntry(2, "file.log", now, LogLevel::INFO, "some message");

    EXPECT_FALSE(filter_any.matches(entry_empty_msg));
    EXPECT_FALSE(filter_all.matches(entry_empty_msg));
    EXPECT_FALSE(filter_any.matches(entry_with_msg)); // "error" not in "some message"
    EXPECT_FALSE(filter_all.matches(entry_with_msg)); // "error" not in "some message"
}

TEST_F(FilterTest, KeywordFilterOverlappingKeywordsAny) {
    KeywordFilter filter({"apple", "apple pie"}, KeywordFilter::Logic::OR);
    auto entry1 = createLogEntry(1, "log", now, LogLevel::INFO, "I like apple");
    auto entry2 = createLogEntry(2, "log", now, LogLevel::INFO, "I like apple pie");
    auto entry3 = createLogEntry(3, "log", now, LogLevel::INFO, "I like fruit");
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_TRUE(filter.matches(entry2));
    EXPECT_FALSE(filter.matches(entry3));
}

TEST_F(FilterTest, KeywordFilterOverlappingKeywordsAll) {
    KeywordFilter filter({"apple", "apple pie"}, KeywordFilter::Logic::AND);
    auto entry1 = createLogEntry(1, "log", now, LogLevel::INFO, "I like apple and apple pie");
    auto entry2 = createLogEntry(2, "log", now, LogLevel::INFO, "I like apple"); // Only 'apple'
    auto entry3 = createLogEntry(3, "log", now, LogLevel::INFO, "I like pie"); // Neither
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_FALSE(filter.matches(entry2));
    EXPECT_FALSE(filter.matches(entry3));
}

TEST_F(FilterTest, KeywordFilterSpecialCharacters) {
    // Assuming simple string matching, not regex.
    KeywordFilter filter("error.log", true);
    auto entry1 = createLogEntry(1, "log", now, LogLevel::INFO, "Found error.log file");
    auto entry2 = createLogEntry(2, "log", now, LogLevel::INFO, "Found error log file");
    EXPECT_TRUE(filter.matches(entry1));
    EXPECT_FALSE(filter.matches(entry2));

    KeywordFilter filter_regex_like("([0-9]+) errors", true); // Should be treated as literal string
    auto entry3 = createLogEntry(3, "log", now, LogLevel::INFO, "Found 123 errors");
    auto entry4 = createLogEntry(4, "log", now, LogLevel::INFO, "Found (123) errors");
    EXPECT_FALSE(filter_regex_like.matches(entry3)); // Literal match fails
    EXPECT_FALSE(filter_regex_like.matches(entry4)); // Literal match fails (missing space? or exact content)
}

TEST_F(FilterTest, UnknownFieldEnumIsDistinctFromACustomKey) {
    const auto field = Utils::stringToLogEntryField("no-such-field");
    EXPECT_FALSE(FilterCondition::createString(field, FilterOperator::EQUALS, "ok"));
    EXPECT_FALSE(FilterCondition::createString(field, FilterOperator::IS_ABSENT, ""));
    EXPECT_FALSE(FilterCondition::createSet(field, FilterOperator::IN, {"ok"}));
    EXPECT_FALSE(FilterCondition::createSet(field, FilterOperator::NOT_IN, {"ok"}));

    auto entry = createLogEntry(1, "app.log", now, LogLevel::UNKNOWN, "ok", {{"UNKNOWN", "ok"}});
    const auto custom = FilterCondition::createCustomString("UNKNOWN", FilterOperator::EQUALS, "ok");
    ASSERT_TRUE(custom);
    const FilterExpression original(*custom);
    EXPECT_EQ(original.evaluate(entry), true);
    FilterExpression loaded;
    ASSERT_TRUE(from_json(nlohmann::json(original), loaded));
    EXPECT_EQ(loaded.evaluate(entry), true);
    const auto level = parseQuery("level = UNKNOWN");
    ASSERT_TRUE(level);
    EXPECT_EQ(level->evaluate(entry), true);
}

TEST_F(FilterTest, StandardFieldsRejectLeftoverCustomKeys) {
    auto condition = FilterCondition::createCustomString("user", FilterOperator::EQUALS, "ok", true);
    ASSERT_TRUE(condition);
    EXPECT_TRUE(condition->validate());
    condition->field = LogEntryField::MESSAGE;
    const auto result = condition->validate();
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, R"('customField' needs the field "CUSTOM", not "MESSAGE".)");
    EXPECT_FALSE(FilterExpression(*condition).validate());

    auto json = nlohmann::json(*condition);
    json["customField"] = "user";
    FilterCondition loaded;
    const auto invalid = from_json(json, loaded);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().message, result.error().message);
    EXPECT_EQ(invalid.error().jsonPath, "/customField");

    condition->customField = "";
    EXPECT_TRUE(condition->validate());
    ASSERT_TRUE(from_json(nlohmann::json(*condition), loaded));
    EXPECT_TRUE(loaded.validate());
}

TEST_F(FilterTest, PresenceAndListsRejectUnknownValueTypes) {
    const auto field = LogEntryField::MESSAGE;
    EXPECT_FALSE(FilterCondition::createTyped(field, FilterOperator::IS_PRESENT, "", FilterValueType::UNKNOWN));
    EXPECT_FALSE(FilterCondition::createTyped(field, FilterOperator::IN, R"(["ok"])", FilterValueType::UNKNOWN));
    EXPECT_TRUE(FilterCondition::createTyped(field, FilterOperator::IS_PRESENT, "", FilterValueType::AUTO));
    EXPECT_TRUE(FilterCondition::createSet(field, FilterOperator::IN, {"ok"}));
}

// --- Composite and Exclusion Filters ---

TEST_F(FilterTest, SimplifyPreservesInvalidGroups) {
    LogAnalyzer analyzer;
    analyzer.replaceEntries({createLogEntry(1, "app.log", now, LogLevel::INFO, "ok")});
    const auto info = parseQuery("level = INFO").value();
    for (auto op : {FilterLogicalOperator::AND, FilterLogicalOperator::OR}) {
        const FilterExpression emptyGroup(op);
        const auto invalid = op == FilterLogicalOperator::AND
            ? FilterExpression::makeAnd({emptyGroup, info})
            : FilterExpression::makeOr({info, emptyGroup});
        EXPECT_FALSE(invalid.validate());
        EXPECT_EQ(std::ranges::distance(analyzer.streamFilteredEntries(invalid)), 0);

        const FilterExpression nested(op, {info, FilterExpression::makeEmpty()});
        const auto valid = FilterExpression(op, {nested, nested.Not()}).simplify();
        EXPECT_TRUE(valid.validate());
        ASSERT_EQ(valid.getExpressions().size(), 3u);
        EXPECT_TRUE(valid.getExpressions().back().isNegated());
    }
}

TEST_F(FilterTest, CompositeFilterAND) {
    CompositeFilter and_filter(CompositeFilter::Logic::AND);
    and_filter.add(std::make_shared<LevelFilter>(LogLevel::ERROR));
    and_filter.add(std::make_shared<KeywordFilter>("Database", true)); // Fixed case sensitivity

    auto entry1 = createLogEntry(1, "db.log", now, LogLevel::ERROR, "Database connection error");
    auto entry2 = createLogEntry(2, "app.log", now, LogLevel::ERROR, "Network error"); // Wrong keyword
    auto entry3 = createLogEntry(3, "db.log", now, LogLevel::INFO, "Database backup success"); // Wrong level
    auto entry4 = createLogEntry(4, "sys.log", now, LogLevel::FATAL, "Critical system failure");

    EXPECT_TRUE(and_filter.matches(entry1));
    EXPECT_FALSE(and_filter.matches(entry2));
    EXPECT_FALSE(and_filter.matches(entry3));
    EXPECT_FALSE(and_filter.matches(entry4));
}

TEST_F(FilterTest, CompositeFilterOR) {
    CompositeFilter or_filter(CompositeFilter::Logic::OR);
    or_filter.add(std::make_shared<LevelFilter>(LogLevel::ERROR));
    or_filter.add(std::make_shared<KeywordFilter>("Database", true)); // Fixed case sensitivity

    auto entry1 = createLogEntry(1, "db.log", now, LogLevel::ERROR, "Database connection error"); // Both match
    auto entry2 = createLogEntry(2, "app.log", now, LogLevel::ERROR, "Network error"); // Level matches
    auto entry3 = createLogEntry(3, "db.log", now, LogLevel::INFO, "Database backup success"); // Keyword matches
    auto entry4 = createLogEntry(4, "sys.log", now, LogLevel::DEBUG, "Debug message"); // Neither match

    EXPECT_TRUE(or_filter.matches(entry1));
    EXPECT_TRUE(or_filter.matches(entry2));
    EXPECT_TRUE(or_filter.matches(entry3));
    EXPECT_FALSE(or_filter.matches(entry4));
}

TEST_F(FilterTest, CompositeFilterEmpty) {
    CompositeFilter empty_and_filter(CompositeFilter::Logic::AND);
    EXPECT_TRUE(empty_and_filter.matches(createLogEntry(1, "any.log", now, LogLevel::INFO, "any"))); // Vacuously true

    CompositeFilter empty_or_filter(CompositeFilter::Logic::OR);
    EXPECT_FALSE(empty_or_filter.matches(createLogEntry(1, "any.log", now, LogLevel::INFO, "any"))); // Vacuously false
}

TEST_F(FilterTest, ExclusionFilter) {
    auto info_level_filter = std::make_shared<LevelFilter>(LogLevel::INFO);
    auto not_info_filter = std::make_shared<ExclusionFilter>(info_level_filter); // Create as shared_ptr directly

    auto entry_info = createLogEntry(1, "app.log", now, LogLevel::INFO, "Info message");
    auto entry_error = createLogEntry(2, "app.log", now, LogLevel::ERROR, "Error message");

    EXPECT_FALSE(not_info_filter->matches(entry_info)); // Use -> for shared_ptr
    EXPECT_TRUE(not_info_filter->matches(entry_error)); // Use -> for shared_ptr

    // Combine with another filter
    CompositeFilter and_filter(CompositeFilter::Logic::AND);
    and_filter.add(std::make_shared<KeywordFilter>("message", true));
    and_filter.add(not_info_filter); // Now this is a shared_ptr<ExclusionFilter> which implicitly converts to shared_ptr<IFilter>

    EXPECT_FALSE(and_filter.matches(entry_info)); // "message" AND NOT INFO -> false
    EXPECT_TRUE(and_filter.matches(entry_error)); // "message" AND NOT INFO -> true
    EXPECT_FALSE(and_filter.matches(createLogEntry(3, "other.log", now, LogLevel::ERROR, "Other log error")));
}

TEST_F(FilterTest, ExclusionFilterOfComposite) {
    CompositeFilter or_filter(CompositeFilter::Logic::OR);
    or_filter.add(std::make_shared<LevelFilter>(LogLevel::INFO));
    or_filter.add(std::make_shared<LevelFilter>(LogLevel::DEBUG));
    auto not_info_or_debug = std::make_shared<ExclusionFilter>(std::make_shared<CompositeFilter>(or_filter));

    auto entry_info = createLogEntry(1, "app.log", now, LogLevel::INFO, "Info message");
    auto entry_debug = createLogEntry(2, "app.log", now, LogLevel::DEBUG, "Debug message");
    auto entry_warning = createLogEntry(3, "app.log", now, LogLevel::WARNING, "Warning message");

    EXPECT_FALSE(not_info_or_debug->matches(entry_info));
    EXPECT_FALSE(not_info_or_debug->matches(entry_debug));
    EXPECT_TRUE(not_info_or_debug->matches(entry_warning));
}
