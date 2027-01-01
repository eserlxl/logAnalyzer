// SPDX-License-Identifier: GPL-3.0-or-later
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

TEST(CliJsonInputTest, ReadsTheNdjsonThatTheProgramWrites) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 10:00:00 ERROR t1 disk/web1: full user=bob #7 a.cpp\n"
                                           "2026-01-01 10:00:01 INFO t2 web2: ready #8 \n"
                                           "2026-01-01 10:00:02 WARN t3 web3: time=5ms level=info msg=up thread=t9 module=net host=db #9 b.cpp\n"
                                           "2026-02-30 10:00:03 INFO t4 web4: without a time #10 c.cpp\n");
    const ProgramOptions written{.input = runProgram({path, "--pattern", R"(^(\S+ \S+) (\w+) (\w+) (?:(\w+)/)?(\w+): (.*) #(\d+) (\S*)$)",
        "--field-map", "1=timestamp", "--field-map", "2=level", "--field-map", "3=thread", "--field-map", "4=module", "--field-map", "5=host",
        "--field-map", "6=message", "--field-map", "7=id", "--field-map", "8=source", "--format", "ndjson"}).out};
    ASSERT_TRUE(written.input.contains(R"("MODULE":null,"SOURCE_FILE":"")")) << written.input;
    EXPECT_TRUE(written.input.contains(R"({"HOST":"web1","ID":7,"LEVEL":"ERROR","LINE_NUMBER":1,"MESSAGE":"full user=bob","MODULE":"disk",)"
        R"("SOURCE_FILE":"a.cpp","THREAD_ID":"t1","TIMESTAMP":"2026-01-01 10:00:00","user":"bob"})" "\n")) << written.input;
    EXPECT_EQ(countLines(written.input), 4u);

    std::vector<std::string> again{"-", "--input-format", "json", "--format", "ndjson"};
    for (const bool stream : {false, true}) {
        if (stream) again.emplace_back("--stream");
        const auto read = runProgram(again, written);
        EXPECT_EQ(read.exitCode, 0);
        EXPECT_TRUE(read.err.empty()) << read.err;
        EXPECT_EQ(read.out, written.input);
    }
}

TEST(CliJsonInputTest, NullCountsAsAMissingKey) {
    const ProgramOptions options{.input = R"({"time":null,"ts":0,"level":null,"severity":"INFO","msg":"a","host":null,"thread":null})" "\n"
                                          R"({"ts":1,"level":null,"msg":"b"})" "\n"};
    const auto result = runProgram({"-", "--input-format", "json"}, options);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.out, "1970-01-01 00:00:00 INFO: a\n1970-01-01 00:00:01 UNKNOWN: b\n");
    EXPECT_EQ(result.err, "Warning: Failed to parse line 2 in stdin: Missing 'level' field\n");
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

TEST(CliJsonInputTest, UnknownNamesAndNumbersFollowTheFieldErrorAction) {
    TempDir dir;
    const struct {
        const char* field;
        const char* preview;
    } cases[] = {
        {R"("level":"BOGUS")", "BOGUS"},
        {R"("lvl":75)", "75"},
        {R"("severity":7.5)", "7.5"},
        {R"("level":"bad\nname")", R"(bad\nname)"}
    };
    for (bool stream : {false, true}) {
        for (const auto& [field, preview] : cases) {
            SCOPED_TRACE(::testing::Message() << stream << " " << field);
            const ProgramOptions options{
                .input = std::string("\n{\"time\":1,") + field + R"(,"msg":"kept","code":42})" "\n",
                .env = {"TZ=UTC0", "HOME=" + dir.path().string()}};
            std::vector<std::string> args{"-", "--input-format", "json", "--text-format",
                                          "{lineNumber} {level} {message} {custom.code}"};
            if (stream) args.push_back("--stream");
            const std::string error = std::string("Unknown log level: ") + preview + " (Line: 2)\n";
            const auto warned = runProgram(args, options);
            ASSERT_EQ(warned.exitCode, 0) << warned.err;
            EXPECT_EQ(warned.out, "2 UNKNOWN kept 42\n");
            EXPECT_EQ(warned.err, "Warning: Failed to parse line 2 in stdin: " + error);

            args.insert(args.end(), {"--on-parse-error", "skip"});
            const auto skipped = runProgram(args, options);
            EXPECT_EQ(skipped.exitCode, 0) << skipped.err;
            EXPECT_EQ(skipped.out, warned.out);
            EXPECT_TRUE(skipped.err.empty()) << skipped.err;

            args.back() = "fail";
            const auto failed = runProgram(args, options);
            EXPECT_EQ(failed.exitCode, 1);
            EXPECT_TRUE(failed.out.empty());
            EXPECT_EQ(failed.err, "Error: stdin line 2: " + error);
        }
    }
}

TEST(CliJsonInputTest, OnlyUnrecognizedValuesReportAnUnknownLevel) {
    TempDir dir;
    const ProgramOptions valid{
        .input = R"({"time":1,"level":30,"msg":"pino"})" "\n"
                 R"({"time":2,"lvl":"notice","msg":"mapped"})" "\n"
                 R"({"time":3,"severity":"ALIAS","msg":"custom"})" "\n"
                 R"({"time":4,"level":75.0,"msg":"number"})" "\n"
                 R"({"time":5,"level":"UNKNOWN","msg":"literal"})" "\n"
                 R"({"time":6,"level":"unknown","msg":"lower"})" "\n",
        .env = {"TZ=UTC0", "HOME=" + dir.path().string()}};
    auto mixed = valid;
    mixed.input += R"({"time":7,"msg":"missing"})" "\n"
                   R"({"time":8,"level":"other","msg":"unmapped"})" "\n";
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{"-", "--input-format", "json", "--text-format", "{level} {message}",
            "--map-level", "NOTICE=WARNING", "--map-level", "alias=UNKNOWN", "--map-level", "75=UNKNOWN"};
        if (stream) args.push_back("--stream");
        args.insert(args.end(), {"--on-parse-error", "fail"});
        const auto accepted = runProgram(args, valid);
        ASSERT_EQ(accepted.exitCode, 0) << accepted.err;
        EXPECT_TRUE(accepted.err.empty()) << accepted.err;
        EXPECT_EQ(accepted.out, "INFO pino\nWARNING mapped\nUNKNOWN custom\nUNKNOWN number\n"
                                "UNKNOWN literal\nUNKNOWN lower\n");

        args.back() = "warn";
        const auto result = runProgram(args, mixed);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, accepted.out + "UNKNOWN missing\nUNKNOWN unmapped\n");
        EXPECT_EQ(result.err, "Warning: Failed to parse line 7 in stdin: Missing 'level' field\n"
                              "Warning: Failed to parse line 8 in stdin: Unknown log level: other (Line: 8)\n");
    }
}

TEST(CliJsonInputTest, RawKeepsTheOriginalJsonText) {
    const std::string match = R"({ "msg":"a", "level":"error", "time":1700000000, "n":1.50 })";
    const ProgramOptions options{.input = match + "\n" R"({"msg":"b","level":"info","time":1700000001})" "\n"};
    for (const char* mode : {"--count=false", "--stream"}) {
        const auto result = runProgram({"-", "--input-format", "json", "--level", "ERROR", "--text-format", "{raw}", mode}, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, match + "\n");

        const auto field = runProgram({"-", "--input-format", "json", "--level", "ERROR", "--format", "ndjson",
                                       "--json-fields", "raw as line", mode}, options);
        ASSERT_EQ(field.exitCode, 0) << field.err;
        EXPECT_EQ(nlohmann::json::parse(field.out), nlohmann::json({{"line", match}}));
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
    EXPECT_EQ(invalid.exitCode, 1);
    EXPECT_TRUE(invalid.err.contains("--input-format"));
    for (const std::string option : {"--pattern", "--multiline-start-pattern"}) {
        const auto result = runProgram({"-", option, "(.*)", "--input-format", "json"});
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_TRUE(result.err.contains("--input-format")) << result.err;
        EXPECT_TRUE(result.err.contains(option)) << result.err;
    }
}

TEST(CliJsonInputTest, FieldMapsReadTheKeysOfOtherPrograms) {
    // Docker, journalctl, Rust's tracing and Serilog
    const auto read = [](std::vector<std::string> args, const std::string& input) {
        args.insert(args.begin(), {"-", "--input-format", "json"});
        const auto batch = runProgram(args, {.input = input});
        EXPECT_EQ(batch.exitCode, 0);
        EXPECT_EQ(batch.err, "");
        args.emplace_back("--stream");
        EXPECT_EQ(runProgram(args, {.input = input}).out, batch.out);
        return batch.out;
    };
    EXPECT_EQ(read({"--field-map", "log=message", "--field-map", "stream=level", "--map-level", "stdout=INFO", "--map-level", "stderr=ERROR"},
                   R"({"log":"up\n","stream":"stdout","time":"2026-01-01T10:00:00.123456789Z"})" "\n"
                   R"({"log":"no db\r\n","stream":"stderr","time":"2026-01-01T10:00:01Z"})" "\n"),
              "2026-01-01 10:00:00 INFO: up\n2026-01-01 10:00:01 ERROR: no db\n");
    EXPECT_EQ(read({"--field-map", "__REALTIME_TIMESTAMP=timestamp", "--field-map", "PRIORITY=level", "--field-map", "_HOSTNAME=host",
                    "--field-map", "SYSLOG_IDENTIFIER=module", "--map-level", "3=ERROR", "--min-level", "ERROR",
                    "--text-format", "{timestamp:%F %T.%6N} {level} {host} {module} {message}"},
                   R"({"__REALTIME_TIMESTAMP":"1767261600123456","PRIORITY":"3","MESSAGE":"failed","_HOSTNAME":"web1","SYSLOG_IDENTIFIER":"sshd"})" "\n"),
              "2026-01-01 10:00:00.123456 ERROR web1 sshd failed\n");
    EXPECT_EQ(read({"--field-map", "fields.message=message", "--field-map", "fields.yaks=yaks", "--expression", "yaks > 2",
                    "--format", "csv", "--csv-fields", "level,message,yaks,fields,target"},
                   R"({"timestamp":"2026-01-01T10:00:00Z","level":"INFO","fields":{"message":"shave","yaks":3,"ok":true},"target":"app"})" "\n"
                   R"({"timestamp":"2026-01-01T10:00:01Z","level":"INFO","fields":{"message":"rest","yaks":1},"target":"app"})" "\n"),
              "LEVEL,MESSAGE,yaks,fields,target\nINFO,shave,3,\"{\"\"ok\"\":true}\",app\n");
    EXPECT_EQ(read({"--field-map", "@t=timestamp", "--field-map", "@l=level", "--field-map", "@mt=message", "--map-level", "=INFO"},
                   R"({"@t":"2026-01-01T10:00:00Z","@mt":"Hello, {User}","User":"ann"})" "\n"
                   R"({"@t":"2026-01-01T10:00:01Z","@mt":"Failed","@l":"Error"})" "\n"),
              "2026-01-01 10:00:00 INFO: Hello, {User}\n2026-01-01 10:00:01 ERROR: Failed\n");
}

TEST(CliJsonInputTest, DocumentedJsonLogRecipesParseTimeLevelAndMessage) {
    TempDir dir;
    const auto journalConfig = dir.write("journal.json", R"({
        "fieldMappings": [
            {"key": "__REALTIME_TIMESTAMP", "field": "timestamp"},
            {"key": "PRIORITY", "field": "level"},
            {"key": "MESSAGE", "field": "message"},
            {"key": "_HOSTNAME", "field": "host"},
            {"key": "SYSLOG_IDENTIFIER", "field": "module"}
        ],
        "customLogLevelMappings": {
            "0": "FATAL", "1": "FATAL", "2": "CRITICAL", "3": "ERROR",
            "4": "WARNING", "5": "INFO", "6": "INFO", "7": "DEBUG"
        }
    })");

    const auto check = [&](std::vector<std::string> args, const std::string& input, const std::string& expected) {
        args.insert(args.begin(), {"-", "--input-format", "json"});
        const ProgramOptions opts{.input = input, .env = {"TZ=UTC", "HOME=" + dir.path().string()}};
        for (const bool stream : {false, true}) {
            auto runArgs = args;
            if (stream) runArgs.emplace_back("--stream");
            SCOPED_TRACE(::testing::PrintToString(runArgs));
            const auto result = runProgram(runArgs, opts);
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_TRUE(result.err.empty()) << result.err;
            EXPECT_EQ(result.out, expected);
        }
    };

    check({"--config", journalConfig, "--min-level", "ERROR",
           "--text-format", "{timestamp} {level} {host} {module} {message}"},
          R"({"__REALTIME_TIMESTAMP":"1767261600000000","PRIORITY":"6","MESSAGE":"ignored","_HOSTNAME":"web1","SYSLOG_IDENTIFIER":"sshd"})" "\n"
          R"({"__REALTIME_TIMESTAMP":"1767261600123456","PRIORITY":"3","MESSAGE":"disk full","_HOSTNAME":"web1","SYSLOG_IDENTIFIER":"kernel"})" "\n"
          R"({"__REALTIME_TIMESTAMP":"1767261601000000","PRIORITY":"2","MESSAGE":[65,10,66],"_HOSTNAME":"web1","SYSLOG_IDENTIFIER":"app"})" "\n",
          "2026-01-01 10:00:00 ERROR web1 kernel disk full\n"
          "2026-01-01 10:00:01 CRITICAL web1 app [65,10,66]\n");

    check({"--field-map", "instant.epochSecond=timestamp", "--field-map", "loggerName=module",
           "--text-format", "{timestamp} {level} {module} {message}"},
          R"({"instant":{"epochSecond":1767261600,"nanoOfSecond":0},"level":"ERROR","loggerName":"com.example.App","message":"db down"})" "\n",
          "2026-01-01 10:00:00 ERROR com.example.App db down\n");

    check({"--field-map", "event=message"},
          R"({"timestamp":"2026-01-01T10:00:00Z","level":"warning","event":"retrying","attempt":2})" "\n",
          "2026-01-01 10:00:00 WARNING: retrying\n");

    check({"--field-map", "asctime=timestamp", "--field-map", "levelname=level",
           "--text-format", "{timestamp:%F %T.%3N} {level} {message}"},
          R"({"asctime":"2026-01-01 10:00:00,250","levelname":"ERROR","message":"request failed"})" "\n",
          "2026-01-01 10:00:00.250 ERROR request failed\n");
}

TEST(CliJsonInputTest, AConfigurationFileCanNameKeysAndGroups) {
    TempDir dir;
    const auto json = dir.write("app.jsonl", R"({"time":0,"log":"own","msg":"standard","level":"INFO","at":1})" "\n");
    const auto text = dir.write("app.log", "INFO text\n");
    const auto keys = dir.write("keys.json", R"({"fieldMappings":[{"key":"log","field":"message"},{"key":"at","field":"timestamp"}]})");
    const auto both = dir.write("both.json", R"json({"lineParsePattern":"(\\w+) (.*)","fieldMappings":[{"key":"log","field":"message"},
        {"groupIndex":1,"field":"level"},{"groupIndex":2,"field":"message"}]})json");
    const std::vector<std::string> output{"--format", "csv", "--csv-fields", "timestamp,level,message,at"};
    const auto run = [&](std::vector<std::string> args) {
        args.insert(args.end(), output.begin(), output.end());
        const auto result = runProgram(args);
        EXPECT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.err, "");
        return result.out;
    };
    const std::string header = "TIMESTAMP,LEVEL,MESSAGE,at\n";
    EXPECT_EQ(run({json, "--input-format", "json", "--config", keys}), header + "1970-01-01 00:00:01,INFO,own,\"\"\n");
    // The option replaces the mappings of its field and keeps the others.
    EXPECT_EQ(run({json, "--input-format", "json", "--config", keys, "--field-map", "msg=message"}), header + "1970-01-01 00:00:01,INFO,standard,\"\"\n");
    EXPECT_EQ(run({json, "--input-format", "json", "--config", both}), header + "1970-01-01 00:00:00,INFO,own,1\n");
    EXPECT_EQ(run({text, "--config", both}), header + "\"\",INFO,text,\"\"\n");

    const auto refused = runProgram({text, "--config", keys});
    EXPECT_EQ(refused.exitCode, 1);
    EXPECT_EQ(refused.err, "Configuration error: 'fieldMappings' has no 'groupIndex' for text input. Add one, or pass --input-format json if every line is JSON.\n");
}

TEST(CliJsonInputTest, FieldMapsWithKeysAreChecked) {
    const auto errors = [](std::vector<std::string> args) {
        args.insert(args.begin(), "-");
        return runProgram(args, {.input = R"({"time":0,"level":"INFO","log":"m"})" "\n"}).err;
    };
    EXPECT_EQ(errors({"--field-map", "log=message"}), "Invalid group index in field map: log=message (a key needs --input-format json, or a configuration file if not every line is JSON)\n");
    const std::vector<std::string> json{"--input-format", "json", "--field-map"};
    const auto withMap = [&](const std::string& map) {
        auto args = json;
        args.push_back(map);
        return errors(args);
    };
    EXPECT_EQ(withMap("log=message"), "");
    EXPECT_EQ(withMap("log=message,time=when"), "Invalid field map 'log=message,time=when'. Repeat --field-map for each key.\n");
    EXPECT_EQ(withMap("log=message:%Y"), "Warning: The format '%Y' has no effect. Only the fields timestamp and structured_field use one.\n");
    EXPECT_TRUE(withMap("log=structured_field:[").contains("Invalid regex pattern for STRUCTURED_FIELD: ["));
    EXPECT_TRUE(withMap("time=timestamp:%Y-%M-%d").contains("seems to mix up %m, the month, and %M, the minute."));
}

TEST(CliJsonInputTest, WarnsAboutTimeFormatsThatTheReaderCanUse) {
    TempDir dir;
    const auto keys = dir.write("keys.json", R"({"fieldMappings":[
        {"groupIndex":3,"field":"message"},{"key":"when","field":"timestamp","formats":["%Y-%M-%d"]}]})");
    const auto pattern = dir.write("pattern.json", R"json({"includes":["keys.json"],"lineParsePattern":"(.+) (.+) (.*)"})json");
    const auto both = dir.write("both.json", R"({"fieldMappings":[
        {"groupIndex":1,"field":"timestamp","formats":["%F %T","%d.%M.%Y"]},
        {"groupIndex":3,"key":"when","field":"timestamp","formats":["%Y-%M-%d","%M/%d/%Y"]}]})");
    const std::string json = R"({"when":"2026-12-29","level":"INFO","msg":"up"})" "\n"
                             R"({"when":"2026-12-30","level":"INFO","msg":"down"})" "\n";
    const std::string text = "2026-12-29 10:00:00 INFO: up\n";
    const auto warnings = [&](const std::string& input, std::vector<std::string> args) {
        args.insert(args.begin(), {"-", "--config"});
        const auto result = runProgram(args, {.input = input, .env = {"HOME=" + dir.path().string()}});
        EXPECT_EQ(result.exitCode, 0) << result.err;
        return result.err;
    };
    const std::string warning = "Warning: The time format '%Y-%M-%d' seems to mix up %m, the month, and %M, the minute.\n";
    EXPECT_EQ(warnings(json, {keys}), warning);
    EXPECT_EQ(warnings(json, {keys, "--input-format", "json"}), warning);
    const std::string second = "Warning: The time format '%M/%d/%Y' seems to mix up %m, the month, and %M, the minute.\n";
    EXPECT_EQ(warnings(json, {both, "--input-format", "json"}), warning + second);
    EXPECT_EQ(warnings(json + "2026-12-29 10:00:00 INFO: 2026-12-29\n", {both}),
              "Warning: The time format '%d.%M.%Y' seems to mix up %m, the month, and %M, the minute.\n" + warning + second);
    EXPECT_EQ(warnings(text, {keys, "--input-format", "text"}), "");
    EXPECT_EQ(warnings(text, {keys, "--field-map", "2=level"}), "");
    EXPECT_EQ(warnings(text, {pattern}), "");
}

TEST(CliJsonInputTest, ReadsJsonLinesAlongsideTextByDefault) {
    TempDir dir;
    const std::string text = "2026-01-01 10:00:00 INFO: user=alice\n";
    const auto path = dir.write("app.jsonl", text + R"({"time":1,"level":"INFO","msg":"json"})" "\n");
    const ProgramOptions options{.env = {"HOME=" + dir.path().string()}};
    const auto implicit = runProgram({path}, options);
    ASSERT_EQ(implicit.exitCode, 0) << implicit.err;
    EXPECT_EQ(implicit.err, "");
    EXPECT_EQ(countLines(implicit.out), 2u);
    EXPECT_EQ(implicit.out, "1970-01-01 00:00:01 INFO: json\n" + text);
    const auto explicitText = runProgram({path, "--input-format", "text", "--on-parse-error", "ignore"}, options);
    ASSERT_EQ(explicitText.exitCode, 0) << explicitText.err;
    EXPECT_EQ(countLines(explicitText.out), 1u);
    EXPECT_EQ(explicitText.out, text);
    EXPECT_EQ(explicitText.err, implicit.err);
}
