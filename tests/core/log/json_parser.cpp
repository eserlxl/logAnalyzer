// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "core/log/json_parser.h"

TEST(JsonLogParserTest, ParseValidJsonLine) {
    JsonLogParser parser({}, ParserErrorAction::Warn, std::nullopt);
    const std::string line = R"({"timestamp":"2023-01-01 10:00:00","level":"INFO","message":"hello","request_id":"abc-123"})";

    auto result = parser.parseLine(line, 7, "json.log");
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    const auto& entry = result.value();
    ASSERT_FALSE(entry.hasParsingErrors());
    EXPECT_EQ(entry.level, LogLevel::INFO);
    EXPECT_EQ(entry.message, "hello");
    EXPECT_EQ(entry.sourceLineNumber, 7);
    EXPECT_EQ(entry.sourceFile, "json.log");
    ASSERT_TRUE(entry.customFields.contains("request_id"));
    EXPECT_EQ(entry.customFields.at("request_id"), "\"abc-123\"");
}

TEST(JsonLogParserTest, WarnModeReturnsErrorEntryForMalformedJson) {
    JsonLogParser parser({}, ParserErrorAction::Warn, std::nullopt);
    const std::string line = R"({"timestamp":"2023-01-01 10:00:00","level":"INFO","message":"missing brace")";

    auto result = parser.parseLine(line, 10, "json.log");
    ASSERT_TRUE(result.has_value());
    const auto& entry = result.value();
    EXPECT_EQ(entry.level, LogLevel::UNKNOWN);
    EXPECT_TRUE(entry.hasParsingErrors());
    ASSERT_FALSE(entry.parsingErrors.empty());
    EXPECT_EQ(entry.parsingErrors.front().code, Code::JsonParseError);
}

TEST(JsonLogParserTest, ThrowModeReturnsUnexpectedForMalformedJson) {
    JsonLogParser parser({}, ParserErrorAction::Throw, std::nullopt);
    const std::string line = R"({"timestamp":"2023-01-01 10:00:00","level":"INFO","message":"missing brace")";

    auto result = parser.parseLine(line, 11, "json.log");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Code::JsonParseError);
}

TEST(JsonLogParserTest, ProcessLineReturnsErrorForNonObjectJson) {
    JsonLogParser parser({}, ParserErrorAction::Warn, std::nullopt);

    auto arrRes = parser.processLine("[1, 2, 3]", 2, "json.log");
    ASSERT_TRUE(arrRes.has_value());
    ASSERT_FALSE(arrRes->has_value());
    EXPECT_EQ(arrRes->error().code, Code::JsonTypeError);
    EXPECT_EQ(arrRes->error().jsonPath, "2");

    auto numRes = parser.processLine("42", 3, "json.log");
    ASSERT_TRUE(numRes.has_value());
    ASSERT_FALSE(numRes->has_value());
    EXPECT_EQ(numRes->error().code, Code::JsonTypeError);
}

TEST(JsonLogParserTest, ProcessLineKeepsParsedFieldsWhenOneFieldMissingOrWrongType) {
    JsonLogParser parser({}, ParserErrorAction::Warn, std::nullopt);

    // Missing timestamp, but level, message, and custom field must be kept.
    auto missingTs = parser.processLine(
        R"({"level":"ERROR","message":"disk full","host":"node-1","code":500})",
        5, "json.log");
    ASSERT_TRUE(missingTs.has_value());
    ASSERT_TRUE(missingTs->has_value());
    EXPECT_EQ(missingTs->value().level, LogLevel::ERROR);
    EXPECT_EQ(missingTs->value().message, "disk full");
    EXPECT_EQ(missingTs->value().host, "node-1");
    EXPECT_EQ(missingTs->value().customFields.at("code"), "500");
    EXPECT_FALSE(missingTs->value().timestamp.has_value());
    ASSERT_EQ(missingTs->value().parsingErrors.size(), 1u);
    EXPECT_EQ(missingTs->value().parsingErrors[0].code, Code::MissingField);

    // Wrong type for message, but timestamp and level must be kept.
    auto wrongMsg = parser.processLine(
        R"({"timestamp":"2023-01-01 10:00:00","level":"WARN","message":123})",
        6, "json.log");
    ASSERT_TRUE(wrongMsg.has_value());
    ASSERT_TRUE(wrongMsg->has_value());
    EXPECT_TRUE(wrongMsg->value().timestamp.has_value());
    EXPECT_EQ(wrongMsg->value().level, LogLevel::WARNING);
    ASSERT_EQ(wrongMsg->value().parsingErrors.size(), 1u);
    EXPECT_EQ(wrongMsg->value().parsingErrors[0].code, Code::JsonTypeError);
}

TEST(JsonLogParserTest, ProcessLineReportsWrongTypesForRecognizedOptionalFields) {
    JsonLogParser parser({}, ParserErrorAction::Warn, std::nullopt);
    auto result = parser.processLine(
        R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"kept",)"
        R"("threadId":false,"module":null,"host":0,"structuredData":[],"code":500})",
        5, "json.log");

    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    const auto& entry = **result;
    EXPECT_EQ(entry.message, "kept");
    EXPECT_EQ(entry.level, LogLevel::INFO);
    EXPECT_TRUE(entry.timestamp.has_value());
    EXPECT_FALSE(entry.threadId.has_value());
    EXPECT_FALSE(entry.module.has_value());
    EXPECT_FALSE(entry.host.has_value());
    EXPECT_EQ(entry.customFields.at("code"), "500");
    ASSERT_EQ(entry.parsingErrors.size(), 4u);
    for (const std::string field : {"threadId", "module", "host", "structuredData"}) {
        EXPECT_TRUE(std::ranges::any_of(entry.parsingErrors, [&](const auto& error) {
            return error.code == Code::JsonTypeError && error.message.find("'" + field + "'") != std::string::npos;
        })) << field;
    }
}

TEST(JsonLogParserTest, MalformedJsonDiagnosticLimitsTheLogPreview) {
    JsonLogParser parser({}, ParserErrorAction::Throw, std::nullopt);
    const std::string line = "{\"message\":\"" + std::string(210, 'a') + "TAIL\t";
    const auto result = parser.processLine(line, 7, "json.log");
    ASSERT_TRUE(result.has_value());
    ASSERT_FALSE(result->has_value());

    EXPECT_EQ(result->error().code, Code::JsonParseError);
    EXPECT_NE(result->error().message.find("byte " + std::to_string(line.size())), std::string::npos);
    EXPECT_EQ(result->error().message.find("TAIL"), std::string::npos);
    EXPECT_TRUE(result->error().message.ends_with(std::string(188, 'a') + "..."));
}
