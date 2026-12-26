// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "core/log/json_parser.h"

#include <chrono>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr auto malformed = R"({"message":)";

TEST(JsonLogParserActionsTest, ProcessStreamReportsEntriesAndErrorsWithPhysicalLineNumbers) {
    for (const auto action : {ParserErrorAction::Ignore, ParserErrorAction::Warn, ParserErrorAction::Throw}) {
        SCOPED_TRACE(static_cast<int>(action));
        JsonLogParser parser({}, action, [](const std::string&) {});
        std::istringstream stream(
            R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"first"})" "\r\n"
            "\r\n"
            R"({"message":)" "\r\n"
            R"({"timestamp":"2023-01-01T10:00:01Z","level":"ERROR","message":"last"})");
        std::vector<ErrorCode::Result<LogEntry>> entries;
        parser.processStream(stream, [&](auto entry) { entries.push_back(std::move(entry)); }, "stream.jsonl");

        ASSERT_EQ(entries.size(), 3u);
        ASSERT_TRUE(entries[0]) << entries[0].error().toString();
        EXPECT_EQ(entries[0]->sourceFile, "stream.jsonl");
        EXPECT_EQ(entries[0]->sourceLineNumber, 1u);
        EXPECT_EQ(entries[0]->level, LogLevel::INFO);
        EXPECT_EQ(entries[0]->message, "first");
        EXPECT_FALSE(entries[0]->hasParsingErrors());

        ASSERT_FALSE(entries[1]);
        EXPECT_EQ(entries[1].error().code, Code::JsonParseError);
        EXPECT_EQ(entries[1].error().jsonPath, "3");

        ASSERT_TRUE(entries[2]) << entries[2].error().toString();
        EXPECT_EQ(entries[2]->sourceFile, "stream.jsonl");
        EXPECT_EQ(entries[2]->sourceLineNumber, 4u);
        EXPECT_EQ(entries[2]->level, LogLevel::ERROR);
        EXPECT_EQ(entries[2]->message, "last");
        EXPECT_FALSE(entries[2]->hasParsingErrors());
    }
}

TEST(JsonLogParserActionsTest, IgnoreReturnsAnErrorEntryWithoutLogging) {
    std::vector<std::string> warnings;
    JsonLogParser parser({}, ParserErrorAction::Ignore,
                         [&](const std::string& warning) { warnings.push_back(warning); });
    const auto entry = parser.parseLine(malformed, 6, "ignored.jsonl");

    ASSERT_TRUE(entry) << entry.error().toString();
    EXPECT_EQ(entry->sourceFile, "ignored.jsonl");
    EXPECT_EQ(entry->sourceLineNumber, 6u);
    EXPECT_EQ(entry->level, LogLevel::UNKNOWN);
    EXPECT_EQ(entry->message, std::string("IGNORED LINE (parse error): ") + malformed);
    ASSERT_EQ(entry->parsingErrors.size(), 1u);
    EXPECT_EQ(entry->parsingErrors.front().code, Code::JsonParseError);
    EXPECT_TRUE(warnings.empty());
}

TEST(JsonLogParserActionsTest, CloneKeepsCustomLevelNamesAndWarningLogger) {
    std::vector<std::string> warnings;
    JsonLogParser parser({{"NOTICE", LogLevel::INFO}, {"audit", LogLevel::WARNING}},
                         ParserErrorAction::Warn,
                         [&](const std::string& warning) { warnings.push_back(warning); });
    const auto clone = parser.clone();
    ASSERT_NE(clone, nullptr);

    const auto notice = clone->parseLine(
        R"({"timestamp":"2023-01-01T10:00:00Z","level":"notice","message":"started"})", 1, "clone.jsonl");
    ASSERT_TRUE(notice) << notice.error().toString();
    EXPECT_EQ(notice->level, LogLevel::INFO);
    const auto audit = clone->parseLine(
        R"({"timestamp":"2023-01-01T10:00:01Z","level":"AUDIT","message":"changed"})", 2, "clone.jsonl");
    ASSERT_TRUE(audit) << audit.error().toString();
    EXPECT_EQ(audit->level, LogLevel::WARNING);
    EXPECT_TRUE(warnings.empty());

    const auto warning = clone->parseLine(malformed, 3, "clone.jsonl");
    ASSERT_TRUE(warning) << warning.error().toString();
    EXPECT_EQ(warning->level, LogLevel::UNKNOWN);
    EXPECT_EQ(warning->message, std::string("WARNING (parse error): ") + malformed);
    ASSERT_EQ(warning->parsingErrors.size(), 1u);
    EXPECT_EQ(warning->parsingErrors.front().code, Code::JsonParseError);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_TRUE(warnings.front().starts_with("Error parsing line 3 in clone.jsonl:"));
    EXPECT_TRUE(warnings.front().ends_with(std::string(" Line content: ") + malformed));
}

TEST(JsonLogParserActionsTest, CustomFieldsPreserveJsonValueTypes) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const auto entry = parser.parseLine(
        R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"typed fields",)"
        R"("score":12.5,"active":true,"optional":null,"details":{"code":7}})",
        1, "types.jsonl");
    ASSERT_TRUE(entry) << entry.error().toString();
    ASSERT_EQ(entry->customFields.size(), 3u);
    EXPECT_EQ(entry->customFields.at("score"), "12.5");
    EXPECT_EQ(entry->customFields.at("active"), "true");
    EXPECT_FALSE(entry->customFields.contains("optional"));
    EXPECT_EQ(entry->customFields.at("details"), R"({"code":7})");
    ASSERT_TRUE(entry->structuredData);
    EXPECT_EQ(nlohmann::json::parse(*entry->structuredData),
              nlohmann::json::parse(R"({"score":12.5,"active":true,"optional":null,"details":{"code":7}})"));
}

TEST(JsonLogParserActionsTest, ParsesTimestampSpellings) {
    using namespace std::chrono_literals;
    ::setenv("TZ", "UTC0", 1);
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const struct {
        const char* spelling;
        std::chrono::milliseconds sinceEpoch;
    } cases[] = {
        {"1970-01-01 00:00:01", 1000ms},
        {"1970-01-01T00:00:01.250Z", 1250ms},
        {"1970-01-01T02:30:01.250+02:30", 1250ms},
        {"1700000000123", 1700000000123ms},
    };
    for (const auto& [spelling, sinceEpoch] : cases) {
        SCOPED_TRACE(spelling);
        const nlohmann::json line{{"timestamp", spelling}, {"level", "INFO"}, {"message", "timestamp"}};
        const auto entry = parser.parseLine(line.dump(), 1, "timestamps.jsonl");
        ASSERT_TRUE(entry) << entry.error().toString();
        ASSERT_TRUE(entry->timestamp);
        EXPECT_EQ(*entry->timestamp, std::chrono::system_clock::time_point(sinceEpoch));
    }

    const auto badDate = parser.parseLine(
        R"({"timestamp":"2023-02-30T10:00:00Z","level":"INFO","message":"invalid date"})",
        2, "timestamps.jsonl");
    ASSERT_FALSE(badDate);
    EXPECT_EQ(badDate.error().code, Code::TimestampParsingFailed);
}

} // namespace
