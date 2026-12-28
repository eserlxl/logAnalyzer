// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "core/log/json_parser.h"
#include "filter/parser.h"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <sstream>

TEST(JsonLogParserTest, ParseValidJsonLine) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    JsonLogParser parser({}, ParserErrorAction::Warn, std::nullopt);
    EXPECT_EQ(parser.getPatternString(), "json");
    const std::string line = R"({"timestamp":"2023-01-01 10:00:00","level":"INFO","message":"hello","request_id":"abc-123"})";

    auto result = parser.parseLine(line, 7, "json.log");
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    const auto& entry = result.value();
    EXPECT_TRUE(entry.id.has_value());
    ASSERT_FALSE(entry.hasParsingErrors());
    EXPECT_EQ(entry.level, LogLevel::INFO);
    EXPECT_EQ(entry.message, "hello");
    EXPECT_EQ(entry.sourceLineNumber, 7);
    EXPECT_EQ(entry.sourceFile, "json.log");
    ASSERT_TRUE(entry.customFields.contains("request_id"));
    EXPECT_EQ(entry.customFields.at("request_id"), "abc-123");
    const auto query = filter::parseQuery("request_id = 'abc-123'");
    ASSERT_TRUE(query) << query.error().toString();
    const auto matches = query->evaluate(entry);
    ASSERT_TRUE(matches) << matches.error().toString();
    EXPECT_TRUE(*matches);
    const auto json = entry.toJson();
    EXPECT_EQ(json.at("customFields").at("request_id"), "abc-123");
    EXPECT_EQ(json.at("structuredData").at("request_id"), "abc-123");
}

TEST(JsonLogParserTest, AliasesConsumeOnlyTheFirstPresentKeyForEachField) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const auto entry = parser.parseLine(
        R"({"time":1,"ts":2,"@timestamp":3,"lvl":"error","severity":"INFO","msg":"failed",)"
        R"("thread":"a","thread_id":"b","hostname":"worker","context":{"code":7}})", 8, "app.jsonl");
    ASSERT_TRUE(entry) << entry.error().message;
    EXPECT_EQ(entry->timestamp, std::chrono::system_clock::time_point(std::chrono::seconds(1)));
    EXPECT_EQ(entry->level, LogLevel::ERROR);
    EXPECT_EQ(entry->message, "failed");
    EXPECT_EQ(entry->threadId, "a");
    EXPECT_EQ(entry->host, "worker");
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{
        {"ts", "2"}, {"@timestamp", "3"}, {"severity", "INFO"}, {"thread_id", "b"}, {"context", R"({"code":7})"}}));
    ASSERT_TRUE(entry->structuredData);
    EXPECT_EQ(nlohmann::json::parse(*entry->structuredData),
              nlohmann::json::parse(R"({"ts":2,"@timestamp":3,"severity":"INFO","thread_id":"b","context":{"code":7}})"));

    const auto alternate = parser.parseLine(
        R"({"@timestamp":"1970-01-01T00:00:00Z","severity":"warn","msg":"ok","thread_id":42})",
        9, "app.jsonl");
    ASSERT_TRUE(alternate) << alternate.error().message;
    EXPECT_EQ(alternate->timestamp, std::chrono::system_clock::time_point{});
    EXPECT_EQ(alternate->level, LogLevel::WARNING);
    EXPECT_EQ(alternate->threadId, "42");
    EXPECT_TRUE(alternate->customFields.empty());
    EXPECT_FALSE(alternate->structuredData);
}

TEST(JsonLogParserTest, ReadsTheKeysThatEcsLoggersWrite) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const auto entry = parser.parseLine(
        R"({"@timestamp":"2026-01-01T10:00:00.000Z","log.level":"WARN","message":"disk","ecs.version":"1.2.0"})", 1, "app.jsonl");
    ASSERT_TRUE(entry) << entry.error().toString();
    EXPECT_EQ(entry->level, LogLevel::WARNING);
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{{"ecs.version", "1.2.0"}}));
}

TEST(JsonLogParserTest, CanonicalKeysTakePrecedenceEvenWithAnInvalidValue) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    JsonLogParser parser({}, ParserErrorAction::Ignore);
    const auto entry = parser.parseLine(
        R"({"timestamp":0,"time":1,"level":"ERROR","lvl":"info","message":"kept","msg":"other",)"
        R"("threadId":"a","thread":"b","host":5,"hostname":"worker"})", 2, "app.jsonl");
    ASSERT_TRUE(entry);
    EXPECT_EQ(entry->timestamp, std::chrono::system_clock::time_point{});
    EXPECT_EQ(entry->level, LogLevel::ERROR);
    EXPECT_EQ(entry->message, "kept");
    EXPECT_EQ(entry->threadId, "a");
    EXPECT_FALSE(entry->host);
    ASSERT_EQ(entry->parsingErrors.size(), 1u);
    EXPECT_EQ(entry->parsingErrors.front().code, Code::JsonTypeError);
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{
        {"time", "1"}, {"lvl", "info"}, {"msg", "other"}, {"thread", "b"}, {"hostname", "worker"}}));
}

TEST(JsonLogParserTest, NamesOfTheExportComeFirst) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const auto entry = parser.parseLine(
        R"({"TIMESTAMP":0,"@timestamp":"x","LEVEL":"INFO","severity":"x","MESSAGE":"a","msg":"x","THREAD_ID":null,"thread_id":"x",)"
        R"("MODULE":"c","module":"x","HOST":"d","hostname":"x"})", 1, "app.jsonl");
    ASSERT_TRUE(entry) << entry.error().toString();
    EXPECT_FALSE(entry->threadId);
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{
        {"@timestamp", "x"}, {"severity", "x"}, {"msg", "x"}, {"thread_id", "x"}, {"module", "x"}, {"hostname", "x"}}));
    // The export writes null for an entry without a time.
    const auto undated = parser.parseLine(R"({"TIMESTAMP":null,"ts":0,"LEVEL":"INFO","MESSAGE":"a"})", 1, "app.ndjson");
    ASSERT_TRUE(undated) << undated.error().toString();
    EXPECT_FALSE(undated->timestamp);
    EXPECT_FALSE(parser.parseLine(R"({"timestamp":null,"level":"INFO","message":"a"})", 1, "app.ndjson"));
    // It expands structured data that is JSON.
    const std::pair<std::string, std::optional<std::string>> written[] = {
        {R"({"job":"a","ok":false})", R"({"job":"a","ok":false})"}, {R"("job=a")", "job=a"}, {"5", "5"}, {"null", std::nullopt}};
    for (const auto& [value, expected] : written) {
        const auto read = parser.parseLine(
            R"({"TIMESTAMP":0,"LEVEL":"INFO","MESSAGE":"a","user":"bob","STRUCTURED_FIELD":)" + value + "}", 1, "app.ndjson");
        ASSERT_TRUE(read) << read.error().toString();
        EXPECT_EQ(read->structuredData, expected);
        // The default output leaves structured data out, so the key also stays a custom field.
        std::map<std::string, std::string> custom{{"user", "bob"}};
        if (expected) custom.emplace("STRUCTURED_FIELD", *expected);
        EXPECT_EQ(read->customFields, custom);
    }
}

TEST(JsonLogParserTest, AnObjectOrArrayUnderAnOptionalKeyIsACustomField) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const auto entry = parser.parseLine(
        R"({"ts":0,"level":"INFO","msg":"a","host":{"name":"web1"},"hostname":"web2","thread":{"id":7},"thread_id":8,)"
        R"("module":["x"],"structuredData":{"k":1}})", 1, "app.jsonl");
    ASSERT_TRUE(entry) << entry.error().toString();
    EXPECT_EQ(entry->host, "web2");
    EXPECT_EQ(entry->threadId, "8");
    EXPECT_FALSE(entry->module);
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{{"host", R"({"name":"web1"})"},
        {"thread", R"({"id":7})"}, {"module", R"(["x"])"}, {"structuredData", R"({"k":1})"}}));
}

TEST(JsonLogParserTest, ANullStandardKeyIsNoExtraField) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const std::string start = R"({"ts":0,"level":"INFO","msg":"a","host":null,"structuredData":null,"MODULE":null,)"
                              R"("THREAD_ID":null,"LINE_NUMBER":null,"ID":null)";
    const auto entry = parser.parseLine(start + "}", 3, "app.jsonl");
    ASSERT_TRUE(entry) << entry.error().toString();
    EXPECT_FALSE(entry->structuredData) << *entry->structuredData;
    EXPECT_FALSE(entry->sourceLineNumber);
    EXPECT_FALSE(entry->id);
    const auto extra = parser.parseLine(start + R"(,"user":null})", 4, "app.jsonl");
    ASSERT_TRUE(extra) << extra.error().toString();
    EXPECT_EQ(extra->structuredData, R"({"user":null})");
}

TEST(JsonLogParserTest, SourceLineNumberAndIdNeedTheTypeOfTheExport) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const std::string start = R"({"ts":0,"level":"INFO","msg":"a",)";
    const auto own = parser.parseLine(start + R"("SOURCE_FILE":"a.cpp","LINE_NUMBER":12,"ID":7})", 2, "app.jsonl");
    ASSERT_TRUE(own);
    EXPECT_EQ(own->sourceFile, "a.cpp");
    EXPECT_EQ(own->sourceLineNumber, 12);
    EXPECT_EQ(own->id, 7);
    EXPECT_TRUE(own->customFields.empty());

    const auto other = parser.parseLine(start + R"("SOURCE_FILE":5,"LINE_NUMBER":-1,"ID":"a-7"})", 2, "app.jsonl");
    ASSERT_TRUE(other);
    EXPECT_EQ(other->sourceFile, "app.jsonl");
    EXPECT_EQ(other->sourceLineNumber, 2);
    EXPECT_EQ(other->customFields, (std::map<std::string, std::string>{{"SOURCE_FILE", "5"}, {"LINE_NUMBER", "-1"}, {"ID", "a-7"}}));
}

TEST(JsonLogParserTest, NumericTimestampsAndLevelsUseTheConfiguredMappingsAndClockRange) {
    using namespace std::chrono_literals;
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    JsonLogParser parser({{"30", LogLevel::INFO}, {"50", LogLevel::WARNING}}, ParserErrorAction::Throw);
    const struct {
        const char* number;
        std::chrono::nanoseconds sinceEpoch;
    } cases[] = {
        {"1700000000", 1700000000s}, {"1700000000123", 1700000000123ms},
        {"1700000000.123", 1700000000123ms}, {"-0.25", -250ms},
        {"-1700000000123", -1700000000123ms}, {"1.25e-6", 1250ns}
    };
    for (const auto& [number, sinceEpoch] : cases) {
        SCOPED_TRACE(number);
        const auto entry = parser.parseLine(
            std::string(R"({"ts":)") + number + R"(,"level":30,"message":"ok"})", 1, "app.jsonl");
        ASSERT_TRUE(entry) << entry.error().message;
        EXPECT_EQ(entry->timestamp, std::chrono::system_clock::time_point(sinceEpoch));
        EXPECT_EQ(entry->level, LogLevel::INFO);
        EXPECT_TRUE(entry->customFields.empty());
    }
    const auto mapped = parser.parseLine(R"({"time":1,"lvl":50,"msg":"ok"})", 2, "app.jsonl");
    ASSERT_TRUE(mapped);
    EXPECT_EQ(mapped->level, LogLevel::WARNING);
    for (const auto* number : {"999999999999", "18446744073709551615", "1e100"}) {
        const auto bad = parser.parseLine(
            std::string(R"({"timestamp":)") + number + R"(,"level":30,"message":"bad"})", 3, "app.jsonl");
        ASSERT_FALSE(bad) << number;
        EXPECT_EQ(bad.error().code, Code::ConversionError);
        EXPECT_EQ(bad.error().jsonPath, "3");
    }
}

TEST(JsonLogParserTest, NumericPinoLevelsHaveDefaultsAndRespectExplicitMappings) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const std::map<int, LogLevel> levels{
        {10, LogLevel::TRACE}, {20, LogLevel::DEBUG}, {30, LogLevel::INFO},
        {40, LogLevel::WARNING}, {50, LogLevel::ERROR}, {60, LogLevel::FATAL}};
    for (const auto& [level, expected] : levels) {
        const nlohmann::json input{{"time", 0}, {"level", level}, {"msg", "test"}};
        const auto entry = parser.parseLine(input.dump(), 1, "app.jsonl");
        ASSERT_TRUE(entry);
        EXPECT_EQ(entry->level, expected) << level;
    }
    JsonLogParser custom({{"30", LogLevel::UNKNOWN}, {"7.5", LogLevel::ERROR}}, ParserErrorAction::Throw);
    const auto unknown = custom.parseLine(R"({"time":0,"level":30.0,"msg":"test"})", 2, "app.jsonl");
    ASSERT_TRUE(unknown);
    EXPECT_EQ(unknown->level, LogLevel::UNKNOWN);
    const auto fraction = custom.parseLine(R"({"time":0,"level":7.5,"msg":"test"})", 3, "app.jsonl");
    ASSERT_TRUE(fraction);
    EXPECT_EQ(fraction->level, LogLevel::ERROR);
    const auto padded = custom.parseLine(R"({"time":0,"level":"WARN ","msg":"test"})", 4, "app.jsonl");
    ASSERT_TRUE(padded);
    EXPECT_EQ(padded->level, LogLevel::WARNING);
}

TEST(JsonLogParserTest, RejectsBytesHiddenAfterANulButAcceptsAnEscapedNul) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const std::string line = R"({"time":0,"level":"INFO","msg":"x\u0000y"})";
    const auto malformed = parser.parseLine(line + '\0' + "junk", 4, "app.jsonl");
    ASSERT_FALSE(malformed);
    EXPECT_EQ(malformed.error().code, Code::JsonParseError);
    EXPECT_EQ(malformed.error().jsonPath, "4");
    const auto valid = parser.parseLine(line, 5, "app.jsonl");
    ASSERT_TRUE(valid);
    EXPECT_EQ(valid->message, std::string("x\0y", 3));
}

TEST(JsonLogParserTest, DecodesStringEscapesAndDistinguishesNullFromText) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const auto entry = parser.parseLine(
        R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"hello",)"
        R"("note":"a\n\"b\"","empty":"","text":"null","missing":null,"count":2,"tags":["a"],"data":{"x":1}})",
        1, "json.log");
    ASSERT_TRUE(entry) << entry.error().toString();
    EXPECT_EQ(entry->customFields.at("note"), "a\n\"b\"");
    EXPECT_EQ(entry->customFields.at("empty"), "");
    EXPECT_EQ(entry->customFields.at("text"), "null");
    EXPECT_FALSE(entry->customFields.contains("missing"));
    EXPECT_EQ(entry->customFields.at("count"), "2");
    EXPECT_EQ(entry->customFields.at("tags"), R"(["a"])");
    EXPECT_EQ(entry->customFields.at("data"), R"({"x":1})");
}

TEST(JsonLogParserTest, SkipsBlankLinesWithoutRenumberingErrors) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    EXPECT_FALSE(parser.processLine("", 1, "json.log"));
    EXPECT_FALSE(parser.processLine(" \t\r", 2, "json.log"));
    std::istringstream input("\n \t\r\nbad\n");
    std::vector<ErrorCode::Result<LogEntry>> results;
    parser.processStream(input, [&](auto result) { results.push_back(std::move(result)); }, "json.log");
    ASSERT_EQ(results.size(), 1u);
    ASSERT_FALSE(results[0]);
    EXPECT_EQ(results[0].error().code, Code::JsonParseError);
    EXPECT_EQ(results[0].error().jsonPath, "3");
}

TEST(JsonLogParserTest, WarnModeReturnsErrorEntryForMalformedJson) {
    JsonLogParser parser({}, ParserErrorAction::Warn, std::nullopt);
    const std::string line = R"({"timestamp":"2023-01-01 10:00:00","level":"INFO","message":"missing brace")";

    std::ostringstream warnings;
    auto* previous = std::cerr.rdbuf(warnings.rdbuf());
    auto result = parser.parseLine(line, 10, "json.log");
    std::cerr.rdbuf(previous);
    ASSERT_TRUE(result.has_value());
    const auto& entry = result.value();
    EXPECT_EQ(entry.level, LogLevel::UNKNOWN);
    EXPECT_TRUE(entry.hasParsingErrors());
    ASSERT_FALSE(entry.parsingErrors.empty());
    EXPECT_EQ(entry.parsingErrors.front().code, Code::JsonParseError);
    EXPECT_EQ(warnings.str(), "Warning: Error parsing line 10 in json.log: " +
                              entry.parsingErrors.front().message + "\n");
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

TEST(JsonLogParserTest, ProcessLineDistinguishesMissingAndMistypedRequiredFields) {
    JsonLogParser parser({}, ParserErrorAction::Warn);
    const nlohmann::json valid = {{"timestamp", "2026-01-01T10:00:00Z"}, {"level", "INFO"}, {"message", "ok"}};
    for (const auto* key : {"timestamp", "level", "message"}) {
        SCOPED_TRACE(key);
        for (const auto code : {Code::MissingField, Code::JsonTypeError}) {
            auto line = valid;
            if (code == Code::MissingField) line.erase(key);
            else line[key] = false;
            auto parsed = parser.processLine(line.dump(), 4, "events.jsonl");
            ASSERT_TRUE(parsed && *parsed);
            const auto& errors = (**parsed).parsingErrors;
            ASSERT_EQ(errors.size(), 1u);
            EXPECT_EQ(errors[0].code, code);
            EXPECT_NE(errors[0].message.find(key), std::string::npos);
        }
    }
}

TEST(JsonLogParserTest, TheEmptyLevelNameCoversAMissingLevel) {
    JsonLogParser parser({{"", LogLevel::DEBUG}}, ParserErrorAction::Throw);
    const auto parsed = parser.processLine(R"({"timestamp":"2026-01-01T10:00:00Z","message":"ok"})", 1, "events.jsonl");
    ASSERT_TRUE(parsed && *parsed);
    EXPECT_EQ((**parsed).level, LogLevel::DEBUG);
}

TEST(JsonLogParserTest, ProcessLineReportsWrongTypesForRecognizedOptionalFields) {
    JsonLogParser parser({}, ParserErrorAction::Warn, std::nullopt);
    auto result = parser.processLine(
        R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"kept",)"
        R"("threadId":false,"module":1.5,"host":0,"structuredData":7,"code":500})",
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
    EXPECT_FALSE(entry.structuredData.has_value());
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

TEST(JsonLogParserTest, Accepts256LevelsAndIgnoresBracketsInStrings) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const std::string message = "quote \" and slash \\" + std::string(300, '{');
    const auto extra = std::string(255, '[') + "0" + std::string(255, ']');
    const auto input = R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":)" +
                       nlohmann::json(message).dump() + R"(,"extra":)" + extra + '}';
    const auto entry = parser.parseLine(input, 1, "json.log");
    ASSERT_TRUE(entry) << entry.error().message;
    EXPECT_EQ(entry->message, message);
    EXPECT_EQ(entry->customFields.at("extra"), extra);
}

TEST(JsonLogParserTest, KeepsTheDigitsOfIntegersBeyond64Bits) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const std::string start = R"({"time":"2023-01-01T10:00:00Z","level":"INFO","msg":"18446744073709551616",)";
    const auto entry = parser.parseLine(start + R"("max":18446744073709551615,"above":18446744073709551616,)"
        R"("min":-9223372036854775808,"below":-9223372036854775809,"real":123456789012345678901.5,)"
        R"("nested":{"wei":[1000000000000000000001 , 18446744073709551615]},"thread":123456789012345678901})", 1, "json.log");
    ASSERT_TRUE(entry) << entry.error().message;
    EXPECT_EQ(entry->message, "18446744073709551616");
    EXPECT_EQ(entry->threadId, "123456789012345678901");
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{
        {"max", "18446744073709551615"}, {"above", "18446744073709551616"}, {"min", "-9223372036854775808"},
        {"below", "-9223372036854775809"}, {"real", "1.2345678901234568e+20"}, {"nested", R"({"wei":["1000000000000000000001",18446744073709551615]})"}}));

    for (const std::string end : {"18446744073709551616:1}", "\"a\":018446744073709551616}", "\"a\":18446744073709551616"}) {
        EXPECT_FALSE(parser.parseLine(start + end, 1, "json.log")) << end;
    }
}

TEST(JsonLogParserTest, ReportsDepthFailureUnderEachErrorAction) {
    const auto input = R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"deep","extra":)" +
                       std::string(256, '[') + "0" + std::string(256, ']') + '}';
    for (const auto action : {ParserErrorAction::Ignore, ParserErrorAction::Warn, ParserErrorAction::Throw}) {
        SCOPED_TRACE(static_cast<int>(action));
        std::vector<std::string> warnings;
        JsonLogParser parser({}, action, [&](const std::string& warning) { warnings.push_back(warning); });

        const auto processed = parser.processLine(input, 7, "json.log");
        ASSERT_TRUE(processed);
        ASSERT_FALSE(*processed);
        const auto& error = processed->error();
        EXPECT_EQ(error.code, Code::JsonParseError);
        EXPECT_EQ(error.jsonPath, "7");
        EXPECT_NE(error.message.find("256"), std::string::npos);

        const auto parsed = parser.parseLine(input, 7, "json.log");
        if (action == ParserErrorAction::Throw) {
            ASSERT_FALSE(parsed);
            EXPECT_EQ(parsed.error(), error);
        } else {
            ASSERT_TRUE(parsed);
            ASSERT_EQ(parsed->parsingErrors.size(), 1u);
            EXPECT_EQ(parsed->parsingErrors.front(), error);
            EXPECT_TRUE(parsed->message.ends_with(input));
        }
        if (action == ParserErrorAction::Warn) {
            ASSERT_EQ(warnings.size(), 1u);
            EXPECT_NE(warnings.front().find(error.message), std::string::npos);
        } else {
            EXPECT_TRUE(warnings.empty());
        }
    }
}

TEST(JsonLogParserTest, ProcessesEntriesAroundOverdeepArraysAndObjects) {
    constexpr std::size_t depth = 200'000;
    const std::string prefix = R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO",)";
    const std::string array = std::string(depth, '[') + "0" + std::string(depth, ']');
    std::string object;
    for (std::size_t i = 0; i < depth; ++i) {
        object += R"({"key":)";
    }
    object += '0';
    object.append(depth, '}');
    std::istringstream input(prefix + R"("message":"first"})" "\n" +
                             prefix + R"("message":"array","extra":)" + array + "}\n" +
                             prefix + R"("message":"object","extra":)" + object + "}\n" +
                             prefix + R"("message":"last"})" "\n");
    JsonLogParser parser({}, ParserErrorAction::Warn);
    std::vector<ErrorCode::Result<LogEntry>> results;
    parser.processStream(input, [&](auto result) { results.push_back(std::move(result)); }, "json.log");
    ASSERT_EQ(results.size(), 4u);
    ASSERT_TRUE(results.front());
    EXPECT_EQ(results.front()->message, "first");
    for (std::size_t i : {1u, 2u}) {
        ASSERT_FALSE(results[i]);
        EXPECT_EQ(results[i].error().code, Code::JsonParseError);
        EXPECT_EQ(results[i].error().jsonPath, std::to_string(i + 1));
        EXPECT_NE(results[i].error().message.find("256"), std::string::npos);
    }
    ASSERT_TRUE(results.back());
    EXPECT_EQ(results.back()->message, "last");
    EXPECT_EQ(results.back()->sourceLineNumber, 4u);
}

TEST(JsonLogParserTest, PopulatesStructuredDataAndCustomFieldsConsistently) {
    JsonLogParser parser({}, ParserErrorAction::Throw, std::nullopt);

    // Without explicit structuredData, extra fields populate both structuredData and customFields.
    const std::string implicitLine =
        R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"ok",)"
        R"("threadId":"t1","module":"auth","host":"h1","code":200,"nested":{"a":true},"tags":["x"]})";
    auto implicitRes = parser.parseLine(implicitLine, 1, "json.log");
    ASSERT_TRUE(implicitRes.has_value()) << implicitRes.error().toString();
    EXPECT_EQ(implicitRes->threadId, "t1");
    EXPECT_EQ(implicitRes->module, "auth");
    EXPECT_EQ(implicitRes->host, "h1");
    ASSERT_TRUE(implicitRes->structuredData.has_value());
    EXPECT_EQ(*implicitRes->structuredData, R"({"code":200,"nested":{"a":true},"tags":["x"]})");
    EXPECT_EQ(implicitRes->customFields.size(), 3u);
    EXPECT_EQ(implicitRes->customFields.at("code"), "200");
    EXPECT_EQ(implicitRes->customFields.at("nested"), R"({"a":true})");
    EXPECT_EQ(implicitRes->customFields.at("tags"), R"(["x"])");

    // With explicit structuredData, it is preserved while extra fields still go into customFields.
    const std::string explicitLine =
        R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"ok",)"
        R"("structuredData":"raw-structured","extra":"val"})";
    auto explicitRes = parser.parseLine(explicitLine, 2, "json.log");
    ASSERT_TRUE(explicitRes.has_value()) << explicitRes.error().toString();
    EXPECT_EQ(explicitRes->structuredData, "raw-structured");
    EXPECT_EQ(explicitRes->customFields.size(), 1u);
    EXPECT_EQ(explicitRes->customFields.at("extra"), "val");

    // With only standard fields, structuredData stays unset and customFields stays empty.
    const std::string standardOnlyLine =
        R"({"timestamp":"2023-01-01T10:00:00Z","level":"INFO","message":"only standard"})";
    auto standardRes = parser.parseLine(standardOnlyLine, 3, "json.log");
    ASSERT_TRUE(standardRes.has_value()) << standardRes.error().toString();
    EXPECT_FALSE(standardRes->structuredData.has_value());
    EXPECT_TRUE(standardRes->customFields.empty());
}
