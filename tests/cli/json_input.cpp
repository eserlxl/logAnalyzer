// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

TEST(CliJsonInputTest, FiltersCommonJsonLogFormatsInBatchAndStream) {
    TempDir dir;
    const auto path = dir.write("app.jsonl",
        R"({"time":1700000000123,"level":50,"hostname":"web1","msg":"pino"})" "\n"
        R"({"ts":1700000001.25,"level":"error","msg":"zap"})" "\n"
        R"({"time":"2023-11-14T22:13:22Z","level":"error","msg":"logrus"})" "\n"
        R"({"@timestamp":"2023-11-14T22:13:23Z","level":"ERROR","message":"logstash"})" "\n"
        R"({"time":1700000004,"level":"info","msg":"excluded"})" "\n");
    std::vector<std::string> args{path, "--input-format", "json", "--level", "ERROR", "--format", "csv"};
    const auto batch = runProgram(args);
    ASSERT_EQ(batch.exitCode, 0) << batch.err;
    EXPECT_TRUE(batch.err.empty()) << batch.err;
    EXPECT_EQ(countLines(batch.out), 5u);
    EXPECT_TRUE(batch.out.contains(",2023-11-14 22:13:20,ERROR,pino\n"));
    EXPECT_TRUE(batch.out.contains(",2023-11-14 22:13:21,ERROR,zap\n"));
    EXPECT_TRUE(batch.out.contains(",2023-11-14 22:13:22,ERROR,logrus\n"));
    EXPECT_TRUE(batch.out.contains(",2023-11-14 22:13:23,ERROR,logstash\n"));

    args.insert(args.end(), {"--csv-fields", "timestamp,level,message"});
    const auto selected = runProgram(args);
    ASSERT_EQ(selected.exitCode, 0) << selected.err;
    EXPECT_EQ(selected.out, "TIMESTAMP,LEVEL,MESSAGE\n"
                            "2023-11-14 22:13:20,ERROR,pino\n"
                            "2023-11-14 22:13:21,ERROR,zap\n"
                            "2023-11-14 22:13:22,ERROR,logrus\n"
                            "2023-11-14 22:13:23,ERROR,logstash\n");
    args.push_back("--stream");
    const auto stream = runProgram(args);
    ASSERT_EQ(stream.exitCode, 0) << stream.err;
    EXPECT_EQ(stream.out, selected.out);
    EXPECT_TRUE(stream.err.empty()) << stream.err;
}

TEST(CliJsonInputTest, StdinSupportsMappingsTimeBoundsAndCustomFieldExpressions) {
    TempDir dir;
    const auto config = dir.write("levels.json", R"({"customLogLevelMappings":{"30":"DEBUG","50":"FATAL"}})");
    ProgramOptions options;
    options.input =
        R"({"ts":1700000000.124,"lvl":30,"msg":"early","code":501})" "\n"
        R"({"ts":1700000000.125,"lvl":30,"msg":"ready","code":502,"details":{"n":2}})" "\n"
        R"({"ts":1700000000.125,"severity":50,"msg":"changed","code":503,"details":{"n":3}})" "\n"
        R"({"ts":1700000000.125,"level":"ERROR","msg":"filtered","code":200})" "\n";
    for (bool stream : {false, true}) {
        std::vector<std::string> args{"-", "--input-format=JSON", "--config", config,
            "--map-level", "50=WARNING", "--start", "2023-11-14T22:13:20.125Z",
            "--expression", "code >= 500", "--text-format", "{level} {message} {custom.details}"};
        if (stream) args.push_back("--stream");
        const auto result = runProgram(args, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "DEBUG ready {\"n\":2}\nWARNING changed {\"n\":3}\n");
        EXPECT_TRUE(result.err.empty()) << result.err;
    }
}

TEST(CliJsonInputTest, DefaultExportsKeepTheValueOfAnEmptyKey) {
    const ProgramOptions options{.input = R"({"time":0,"level":"INFO","msg":"x","":"e"})" "\n"};
    const auto batch = runProgram({"-", "--input-format", "json", "--format", "json"}, options);
    ASSERT_EQ(batch.exitCode, 0) << batch.err;
    EXPECT_EQ(nlohmann::json::parse(batch.out).at("entries").at(0).at(""), "e");

    for (bool stream : {false, true}) {
        std::vector<std::string> args{"-", "--input-format", "json", "--format", "ndjson"};
        if (stream) args.push_back("--stream");
        const auto result = runProgram(args, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(nlohmann::json::parse(result.out).at(""), "e");
    }

    const auto xml = runProgram({"-", "--input-format", "json", "--format", "xml"}, options);
    ASSERT_EQ(xml.exitCode, 0) << xml.err;
    EXPECT_TRUE(xml.out.contains("<_>e</_>"));
    const auto csv = runProgram({"-", "--input-format", "json", "--format", "csv"}, options);
    ASSERT_EQ(csv.exitCode, 0) << csv.err;
    EXPECT_TRUE(csv.out.starts_with("ID,TIMESTAMP,LEVEL,MESSAGE,\"\"\n"));
    EXPECT_TRUE(csv.out.ends_with(",INFO,x,e\n"));
    const auto text = runProgram({"-", "--input-format", "json"}, options);
    ASSERT_EQ(text.exitCode, 0) << text.err;
    EXPECT_EQ(text.out, "1970-01-01 00:00:00 INFO: x\n");
}

TEST(CliJsonInputTest, RawKeepsTheOriginalJsonText) {
    const std::string match = R"({ "msg":"a", "level":"error", "time":1700000000, "n":1.50 })";
    const ProgramOptions options{.input = match + "\n" R"({"msg":"b","level":"info","time":1700000001})" "\n"};
    for (const char* mode : {"--count=false", "--stream"}) {
        const auto result = runProgram({"-", "--input-format", "json", "--level", "ERROR", "--text-format", "{raw}", mode}, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, match + "\n");
    }
}

TEST(CliJsonInputTest, NonObjectsAndMalformedLinesFollowTheErrorAction) {
    ProgramOptions options;
    options.input = "\n[1,2]\n!\n" R"({"time":1,"level":"INFO","msg":"kept"})" "\n";
    for (bool stream : {false, true}) {
        std::vector<std::string> args{"-", "--input-format", "json"};
        if (stream) args.push_back("--stream");
        const auto warned = runProgram(args, options);
        ASSERT_EQ(warned.exitCode, 0) << warned.err;
        EXPECT_EQ(warned.out, "1970-01-01 00:00:01 INFO: kept\n");
        EXPECT_EQ(warned.err, "Warning: Failed to parse line 2 in stdin: Expected JSON object: [1,2]\n"
                              "Warning: Failed to parse line 3 in stdin: JSON parse error at byte 1: !\n");

        args.insert(args.end(), {"--on-parse-error", "ignore"});
        const auto ignored = runProgram(args, options);
        ASSERT_EQ(ignored.exitCode, 0) << ignored.err;
        EXPECT_EQ(ignored.out, warned.out);
        EXPECT_TRUE(ignored.err.empty()) << ignored.err;

        args.back() = "throw";
        const auto failed = runProgram(args, options);
        EXPECT_EQ(failed.exitCode, 1);
        EXPECT_TRUE(failed.out.empty());
        EXPECT_EQ(failed.err, "Error: stdin line 2: Expected JSON object: [1,2]\n");
    }
}

TEST(CliJsonInputTest, RejectsUnknownFormatsAndTextLayoutOptions) {
    const auto invalid = runProgram({"-", "--input-format", "xml"});
    EXPECT_NE(invalid.exitCode, 0);
    EXPECT_TRUE(invalid.err.contains("--input-format"));
    for (const std::string option : {"--pattern", "--field-map", "--multiline-start-pattern"}) {
        const auto result = runProgram({"-", option, option == "--field-map" ? "1=message" : "(.*)",
                                        "--input-format", "json"});
        EXPECT_NE(result.exitCode, 0);
        EXPECT_TRUE(result.err.contains("--input-format")) << result.err;
        EXPECT_TRUE(result.err.contains(option)) << result.err;
    }
}

TEST(CliJsonInputTest, TextRemainsTheDefaultEvenForJsonlFiles) {
    TempDir dir;
    const auto path = dir.write("app.jsonl", "2026-01-01 10:00:00 INFO: user=alice\n"
                                           R"({"time":1,"level":"INFO","msg":"json"})" "\n");
    std::vector<std::string> args{path, "--on-parse-error", "ignore", "--expression", "user = 'alice'"};
    const auto implicit = runProgram(args);
    ASSERT_EQ(implicit.exitCode, 0) << implicit.err;
    EXPECT_EQ(implicit.out, "2026-01-01 10:00:00 INFO: user=alice\n");
    args.insert(args.end(), {"--input-format", "text"});
    const auto explicitText = runProgram(args);
    ASSERT_EQ(explicitText.exitCode, 0) << explicitText.err;
    EXPECT_EQ(explicitText.out, implicit.out);
    EXPECT_EQ(explicitText.err, implicit.err);
}
