// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

using json = nlohmann::json;

void expectBatchMatchesStream(const std::vector<std::string>& baseArgs,
                              const ProgramOptions& input = {.env = {"TZ=UTC"}},
                              std::optional<std::string_view> expected = std::nullopt) {
    SCOPED_TRACE(::testing::PrintToString(baseArgs));
    const auto batch = runProgram(baseArgs, input);
    ASSERT_FALSE(batch.timedOut);
    ASSERT_EQ(batch.exitCode, 0) << batch.err;
    if (expected) EXPECT_EQ(batch.out, *expected);

    auto streamArgs = baseArgs;
    streamArgs.emplace_back("--stream");
    const auto stream = runProgram(streamArgs, input);
    ASSERT_FALSE(stream.timedOut);
    ASSERT_EQ(stream.exitCode, 0) << stream.err;

    EXPECT_EQ(stream.out, batch.out);
    EXPECT_EQ(stream.err, batch.err);
}

TEST(CliStreamOutputTest, RawFieldHoldsTheWholeEntry) {
    TempDir dir;
    const auto logPath = dir.write("app.log",
        "2026-01-01 10:00:00 ERROR: failed, raw=5\r\n  at main\r\n"
        "2026-01-01 10:00:01 INFO: hello\n");
    const std::vector<std::string> args{logPath, "--multiline-start-pattern", R"(^\d{4}-)"};
    const auto expect = [&](const std::string& format, const std::string& option, const std::string& fields, std::string_view expected) {
        auto all = args;
        all.insert(all.end(), {"--format", format, option, fields});
        expectBatchMatchesStream(all, {.env = {"TZ=UTC"}}, expected);
    };
    expect("csv", "--csv-fields", "raw, level", "RAW,LEVEL\n"
        "\"2026-01-01 10:00:00 ERROR: failed, raw=5\n  at main\",ERROR\n"
        "2026-01-01 10:00:01 INFO: hello,INFO\n");
    expect("ndjson", "--json-fields", "RAW as line, custom.raw",
        R"({"custom.raw":"5","line":"2026-01-01 10:00:00 ERROR: failed, raw=5\n  at main"})" "\n"
        R"({"line":"2026-01-01 10:00:01 INFO: hello"})" "\n");
}

TEST(CliStreamOutputTest, LastKeepsTheFinalMatchesInInputOrder) {
    TempDir dir;
    const ProgramOptions options{.env = {"TZ=UTC"}};
    const auto ordered = dir.write("ordered.log",
        "2026-01-01 10:00:00 INFO: a user=x\n"
        "2026-01-01 10:00:01 ERROR: b user=y\n"
        "2026-01-01 10:00:02 ERROR: c user=y\n"
        "2026-01-01 10:00:03 ERROR: d user=z\n"
        "2026-01-01 10:00:04 INFO: e user=z\n");
    for (const std::vector<std::string>& more : {std::vector<std::string>{}, {"--format", "ndjson"}, {"--count"},
             {"--format", "csv", "--csv-fields", "level,message"}, {"--dedup-field", "user", "--text-format", "{message}"}}) {
        for (const std::string last : {"1", "2", "3", "9"}) {
            std::vector<std::string> args{ordered, "--level", "ERROR", "--last", last};
            args.insert(args.end(), more.begin(), more.end());
            expectBatchMatchesStream(args, options);
        }
    }

    // Only batch mode sorts by time, here across two files.
    const auto older = dir.write("older.log", "2026-01-01 09:00:01 INFO: g\n2026-01-01 09:00:00 INFO: h\n");
    const std::vector<std::string> args{ordered, older, "--last", "3", "--text-format", "{message}"};
    EXPECT_EQ(runProgram(args, options).out, "c user=y\nd user=z\ne user=z\n");
    auto streamArgs = args;
    streamArgs.push_back("--stream");
    EXPECT_EQ(runProgram(streamArgs, options).out, "e user=z\ng\nh\n");

    // Statistics and their interval count the entries that are written.
    streamArgs.insert(streamArgs.end(), {"--stats", "count_by_level", "--stats-interval", "2"});
    const auto counted = runProgram(streamArgs, options);
    ASSERT_EQ(counted.exitCode, 0) << counted.err;
    EXPECT_EQ(counted.out, "e user=z\ng\nh\n");
    EXPECT_EQ(counted.err,
              R"({"counts":{"INFO":2},"name":"log_level_count","total_entries":2})" "\n\n--- Statistics ---\n"
              R"({"counts":{"INFO":3},"name":"log_level_count","total_entries":3})" "\n");
    streamArgs.push_back("--count");
    const auto page = runProgram(streamArgs, options);
    ASSERT_EQ(page.exitCode, 0) << page.err;
    EXPECT_EQ(page.out, "3\n");
    EXPECT_EQ(page.err, counted.err);
    expectBatchMatchesStream({ordered, "--count", "--last", "3", "--level", "ERROR", "--dedup-field", "user"}, options, "2\n");

    // After an error nobody knows which entries are the last ones.
    const auto broken = dir.write("broken.log", "2026-01-01 10:00:00 INFO: a\n!\n");
    const auto failed = runProgram({broken, "--stream", "--last", "2", "--on-parse-error", "fail"}, options);
    EXPECT_EQ(failed.exitCode, 1);
    EXPECT_EQ(failed.out, "");
    const auto late = runProgram({broken, "--stream", "--count", "--last", "1", "--on-parse-error", "fail"}, options);
    EXPECT_EQ(late.exitCode, 1);
    EXPECT_EQ(late.out, "");
    EXPECT_TRUE(late.err.contains("line 2")) << late.err;
}

TEST(CliStreamOutputTest, LastCountFitsInTwentyMiBAndWaitsForInterrupt) {
#ifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    GTEST_SKIP() << "Sanitizer shadow memory exceeds the data limit";
#endif
#endif
    ProgramOptions input{.keepStdinOpen = true, .dataLimit = 20 * 1024 * 1024};
    for (int i = 0; i < 60000; ++i) input.input += "2026-01-01 10:00:00 INFO: ready\n";
    input.input += "broken\n";
    RunningProgram child({"-", "--stream", "--count", "--last", "55000"}, input);
    ASSERT_TRUE(child.waitForError("Failed to parse line 60001")) << child.result().err;
    EXPECT_TRUE(child.result().out.empty());
    child.sendSignal(SIGINT);
    const auto result = child.wait();
    EXPECT_EQ(result.termSignal, SIGINT);
    EXPECT_EQ(result.out, "55000\n");
}

TEST(CliStreamOutputTest, TextMatchesBatchByteForByte) {
    TempDir dir;
    const auto logPath = dir.write("app.log",
        "2026-01-01 10:00:00 INFO: hello user=alice\n"
        "2026-01-01 10:00:01 CRITICAL: disk full\n"
        "2026-01-01 10:00:02 ERROR: failed user=bob\n");

    expectBatchMatchesStream({logPath});
    expectBatchMatchesStream({logPath, "--text-format", "{level}|{custom.user}|{message}"});
    expectBatchMatchesStream({logPath, "--color", "always"});

    const auto colored = runProgram({logPath, "--stream", "--color", "always"}, {.env = {"TZ=UTC"}});
    ASSERT_EQ(colored.exitCode, 0) << colored.err;
    EXPECT_NE(colored.out.find("\033[31mCRITICAL\033[0m"), std::string::npos) << colored.out;

    const auto customFmt = runProgram({logPath, "--stream", "--text-format", "<{custom.user}> {message}"},
        {.env = {"TZ=UTC"}});
    ASSERT_EQ(customFmt.exitCode, 0) << customFmt.err;
    EXPECT_EQ(customFmt.out,
        "<alice> hello user=alice\n"
        "<> disk full\n"
        "<bob> failed user=bob\n");

    // Missing timestamps emit empty text rather than N/A in both modes.
    const auto noTsLog = dir.write("nots.log", "INFO bare message\n");
    expectBatchMatchesStream({noTsLog, "--pattern", R"(^(\w+) (.*)$)",
        "--field-map", "1=level", "--field-map", "2=message"});
    const auto noTsStream = runProgram({noTsLog, "--stream", "--pattern", R"(^(\w+) (.*)$)",
        "--field-map", "1=level", "--field-map", "2=message"});
    ASSERT_EQ(noTsStream.exitCode, 0) << noTsStream.err;
    EXPECT_EQ(noTsStream.out.find("N/A"), std::string::npos) << noTsStream.out;
}

TEST(CliStreamOutputTest, TextCanDistinguishEventsInTheSameSecond) {
    const ProgramOptions input{
        .input = R"({"timestamp":"2026-01-01T00:00:00.007Z","level":"INFO","message":"first"}
{"timestamp":"2026-01-01T00:00:00.123456789Z","level":"INFO","message":"second"}
)",
        .env = {"TZ=UTC0"}};
    std::vector<std::string> args{"-", "--input-format", "json", "--text-format", "{timestamp:%H:%M:%S.%N}"};
    for (const bool stream : {false, true}) {
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, input);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "00:00:00.007000000\n00:00:00.123456789\n");
    }
}

TEST(CliStreamOutputTest, FractionalUtcColumnsLeaveDefaultTimestampsAtLocalWholeSeconds) {
    TempDir dir;
    const auto config = dir.write("export.json", R"({
        "exportSettings": {
            "textFormatString": "{timestamp:%Y-%m-%dT%H:%M:%S.%NZ}",
            "fieldsToExport": [{"field": "timestamp", "datetimeFormat": "%Y-%m-%dT%H:%M:%S.%NZ"}]
        }
    })");
    const ProgramOptions input{
        .input = R"({"timestamp":"2026-01-01T00:00:00.123456789Z","level":"INFO","message":"ready"})",
        .env = {"TZ=UTC-3"}};
    for (const char* format : {"text", "csv", "json", "ndjson", "xml"}) {
        SCOPED_TRACE(format);
        std::vector<std::string> args{"-", "--input-format", "json", "--format", format};
        const auto defaults = runProgram(args, input);
        ASSERT_EQ(defaults.exitCode, 0) << defaults.err;
        EXPECT_TRUE(defaults.out.contains("2026-01-01 03:00:00")) << defaults.out;
        EXPECT_FALSE(defaults.out.contains("03:00:00.")) << defaults.out;

        args.insert(args.end(), {"--config", config});
        const auto result = runProgram(args, input);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.out.contains("2026-01-01T00:00:00.123456789Z")) << result.out;
    }
}

TEST(CliStreamOutputTest, RawKeepsFilteredStackTraceAtNextHeaderAndEof) {
    const std::string trace = "\xEF\xBB\xBF[worker-3] ERROR write failed\r\n    at write()\r\n\tat main()  ";
    for (const bool stream : {false, true}) {
        std::vector<std::string> args{
            "-", "--pattern", R"(^\[worker-\d+\] (\w+) (.*)$)", "--field-map", "1=level",
            "--field-map", "2=message", "--multiline-start-pattern", R"(^\[worker-)",
            "--level", "ERROR", "--text-format", "{raw}", "--color", "always", "--on-parse-error", "fail"};
        if (stream) args.emplace_back("--stream");
        for (const auto* next : {"\r\n[worker-4] INFO ready\r\n  skipped\r\n", ""}) {
            SCOPED_TRACE(::testing::Message() << "stream=" << stream << " next=" << next);
            const auto result = runProgram(args, {.input = trace + next});
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, "[worker-3] ERROR write failed\n    at write()\n\tat main()  \n");
        }
    }
}

TEST(CliStreamOutputTest, ConfiguredRawIncludesOnlyBufferedText) {
    TempDir dir;
    const auto config = dir.write("raw.json", R"({"exportSettings":{"format":"text","textFormatString":"<{raw}>"}})");
    const std::string header = "2026-01-01 10:00:00 ERROR: failure";
    const ProgramOptions input{.input = header + "\r\n  abcdef\r\n  discarded\n"};
    std::vector<std::string> args{"-", "--config", config, "--multiline-start-pattern", R"(^\d{4}-)",
                                  "--max-multiline-buffer", std::to_string(header.size() + 6)};
    for (const bool stream : {false, true}) {
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, input);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "<" + header + "\n  abc>\n");
        EXPECT_TRUE(result.err.contains("truncated")) << result.err;
    }
}

TEST(CliStreamOutputTest, WarnsOnceForAnyExplicitSortAndKeepsInputOrder) {
    const std::string first = "2026-01-01 10:00:01 INFO: first\n";
    const ProgramOptions options{.input = first + "2026-01-01 10:00:00 INFO: earlier\n"};
    const auto plain = runProgram({"-", "--stream"}, options);
    ASSERT_EQ(plain.exitCode, 0) << plain.err;
    EXPECT_TRUE(plain.err.empty()) << plain.err;
    EXPECT_EQ(plain.out, options.input);

    for (auto args : {std::vector<std::string>{"--sort-by", "time"}, {"--sort-by=TIMESTAMP"},
                      {"--order", "asc"}, {"--order=ascending"}, {"--sort-by", "timestamp", "--order", "asc"},
                      {"--sort-by", "message"}, {"--sort-by", "message", "--order", "desc"}}) {
        SCOPED_TRACE(::testing::PrintToString(args));
        args.insert(args.end(), {"-", "--stream", "--limit", "1"});
        const auto result = runProgram(args, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, first);
        EXPECT_EQ(result.err, "Warning: --sort-by/--order are ignored in --stream mode "
                              "(sorting requires buffering all entries).\n");
    }
}

TEST(CliStreamOutputTest, CsvAndNdjsonMatchBatchByteForByte) {
    TempDir dir;
    const auto logPath = dir.write("app.log",
        "2026-01-01 10:00:00 INFO: alpha k=one\n"
        "2026-01-01 10:00:01 WARNING: beta, \"quoted\"\n");

    expectBatchMatchesStream({logPath, "--format", "csv",
        "--csv-fields", "timestamp,level as Severity,message,k as key"});
    expectBatchMatchesStream({logPath, "--format", "ndjson"});
    expectBatchMatchesStream({logPath, "--format", "ndjson",
        "--json-fields", "level,message as body,k as key"});

    const auto aliased = runProgram({logPath, "--stream", "--format", "ndjson",
        "--json-fields", "level,message as body,k as key"}, {.env = {"TZ=UTC"}});
    ASSERT_EQ(aliased.exitCode, 0) << aliased.err;
    std::istringstream lines(aliased.out);
    std::string line;
    ASSERT_TRUE(std::getline(lines, line));
    EXPECT_EQ(json::parse(line), (json{{"LEVEL", "INFO"}, {"body", "alpha k=one"}, {"key", "one"}}));
    ASSERT_TRUE(std::getline(lines, line));
    EXPECT_EQ(json::parse(line), (json{{"LEVEL", "WARNING"}, {"body", "beta, \"quoted\""}}));
    EXPECT_FALSE(std::getline(lines, line));

    // Stream CSV default columns remain Timestamp,Level,Message,File even with zero matches.
    const auto emptyCsv = runProgram({logPath, "--stream", "--format", "csv", "--level", "FATAL"},
        {.env = {"TZ=UTC"}});
    ASSERT_EQ(emptyCsv.exitCode, 0) << emptyCsv.err;
    EXPECT_EQ(emptyCsv.out, "Timestamp,Level,Message,File\n");
}

TEST(CliStreamOutputTest, JsonIsTheSameSingleDocumentAsInBatchMode) {
    TempDir dir;
    const std::string log = "2026-01-01 10:00:00 INFO: a user=x\n"
                            "2026-01-01 10:00:01 ERROR: \"b\" user=y\n"
                            "2026-01-01 10:00:02 ERROR: c user=x\n";
    const auto path = dir.write("app.log", log);
    const ProgramOptions options{.env = {"TZ=UTC"}};
    expectBatchMatchesStream({path, "--format", "json", "--json-fields", "level,message as text", "--level", "ERROR"}, options,
        R"({"entries":[{"LEVEL":"ERROR","text":"\"b\" user=y"},{"LEVEL":"ERROR","text":"c user=x"}],"summary":{"count":2}})" "\n");
    expectBatchMatchesStream({path, "--format", "json", "--level", "FATAL"}, options, R"({"entries":[],"summary":{"count":0}})" "\n");
    for (const std::vector<std::string>& more : {std::vector<std::string>{}, {"--include-summary=false"}, {"--level", "FATAL"},
             {"--limit", "1"}, {"--offset", "1", "--limit", "1"}, {"--last", "2"}, {"--dedup-field", "user"}}) {
        for (const bool pretty : {false, true}) {
            std::vector<std::string> args{path, "--format", "json"};
            args.insert(args.end(), more.begin(), more.end());
            if (pretty) args.push_back("--pretty");
            expectBatchMatchesStream(args, options);
        }
    }

    // An incomplete document cannot be mistaken for the whole result.
    const auto broken = dir.write("broken.log", log + "!\n");
    const auto failed = runProgram({broken, "--stream", "--format", "json", "--on-parse-error", "fail"}, options);
    EXPECT_EQ(failed.exitCode, 1);
    EXPECT_TRUE(failed.out.contains("c user=x")) << failed.out;
    EXPECT_FALSE(json::accept(failed.out));
}

TEST(CliStreamOutputTest, CountPrintsOnlyTheNumberInAllStreamFormats) {
    TempDir dir;
    const auto logPath = dir.write("app.log",
        "2026-01-01 10:00:00 INFO: first\n"
        "2026-01-01 10:00:01 ERROR: second\n");

    for (const std::string& fmt : {"text", "csv", "ndjson", "json", "xml"}) {
        const auto res = runProgram({logPath, "--stream", "--format", fmt, "--count"}, {.env = {"TZ=UTC"}});
        ASSERT_FALSE(res.timedOut);
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(res.out, "2\n") << "format=" << fmt;
    }
}

TEST(CliStreamOutputTest, StandardFieldsAndCountFitWithoutBuildingAMapForAWideMessage) {
#ifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    GTEST_SKIP() << "Sanitizer shadow memory exceeds the data limit";
#endif
#endif
    TempDir dir;
    std::string message;
    for (int i = 0; i < 250000; ++i) message += std::to_string(i) + "=x ";
    const std::string line = "2026-01-01 10:00:00 INFO: " + message + "\n";
    const ProgramOptions input{.stdinFile = dir.write("wide.log", line), .env = {"TZ=UTC0"},
                               .dataLimit = 20 * 1024 * 1024};
    expectBatchMatchesStream({"-"}, input, line);
    expectBatchMatchesStream({"-", "--format", "ndjson", "--count"}, input, "1\n");
    expectBatchMatchesStream({"-", "--count", "--stats", "percentile_stats:line"}, input, "1\n");
    expectBatchMatchesStream({"-", "--expression", "level = INFO", "--dedup-field", "level",
                              "--text-format", "{level}"}, input, "INFO\n");
    expectBatchMatchesStream({"-", "--format", "ndjson", "--json-fields", "level"}, input, "{\"LEVEL\":\"INFO\"}\n");
    const auto csv = runProgram({"-", "--stream", "--format", "csv"}, input);
    ASSERT_EQ(csv.exitCode, 0) << csv.err;
    ASSERT_TRUE(csv.err.empty()) << csv.err;
    EXPECT_EQ(csv.out, "Timestamp,Level,Message,File\n2026-01-01 10:00:00,INFO," + message + ",stdin\n");
    const auto summary = runProgram({"-", "--format", "json", "--json-fields", "level", "--include-summary"}, input);
    ASSERT_EQ(summary.exitCode, 0) << summary.err;
    EXPECT_EQ(summary.out, R"({"entries":[{"LEVEL":"INFO"}],"summary":{"count":1}})" "\n");

    const std::string error = "2026-01-01 10:00:00 ERROR: request user=ann ms=9\n";
    const ProgramOptions selected{.input = line + error, .dataLimit = input.dataLimit};
    expectBatchMatchesStream({"-", "--level", "ERROR", "--format", "json"}, selected,
        R"({"entries":[{"ID":null,"LEVEL":"ERROR","MESSAGE":"request user=ann ms=9",)"
        R"("TIMESTAMP":"2026-01-01 10:00:00","ms":"9","user":"ann"}],"summary":{"count":1}})" "\n");
    expectBatchMatchesStream({"-", "--expression", "level = ERROR", "--format", "json", "--json-fields", "level,user,ms"}, selected,
        R"({"entries":[{"LEVEL":"ERROR","ms":"9","user":"ann"}],"summary":{"count":1}})" "\n");
    const ProgramOptions repeated{.input = error + line + error, .dataLimit = input.dataLimit};
    expectBatchMatchesStream({"-", "--keyword", "request", "--count", "--dedup-field", "user"}, repeated, "1\n");
    expectBatchMatchesStream({"-", "--level", "ERROR", "--count", "--stats", "percentile_stats:ms"}, repeated, "2\n");
    const ProgramOptions terminal{.input = error + line, .dataLimit = input.dataLimit, .terminalErrors = true};
    expectBatchMatchesStream({"-", "--expression", "line = 1", "--count"}, terminal, "1\n");

    const auto tally = runProgram({"-", "--count", "--stats", "count_by_level", "--sort-by", "custom.ms"}, selected);
    ASSERT_EQ(tally.exitCode, 0) << tally.err;
    EXPECT_EQ(tally.out, "2\n");
    EXPECT_EQ(tally.err, "\n--- Statistics ---\n"
                         R"({"counts":{"ERROR":1,"INFO":1},"name":"log_level_count","total_entries":2})" "\n");
}

TEST(CliStreamOutputTest, MessagePairsInTemplatesColumnsExpressionsAndDedupKeys) {
    TempDir dir;
    const auto config = dir.write("filter.json", R"({
        "filterRules":[{"field":"level","op":"EQUALS","value":"INFO"}],
        "rootFilterExpression":{"condition":{"field":"user","op":"EQUALS","value":"ann"}}
    })");
    const ProgramOptions input{
        .input = "2026-01-01 10:00:00 INFO: user=sam msg=a\n"
                 "2026-01-01 10:00:01 INFO: user=ann msg=a\n",
        .env = {"TZ=UTC0"}};
    expectBatchMatchesStream({"-", "--text-format", "{custom.user}"}, input, "sam\nann\n");
    expectBatchMatchesStream({"-", "--text-format", "{customFields}"}, input, "msg:a;user:sam\nmsg:a;user:ann\n");
    expectBatchMatchesStream({"-", "--format", "csv", "--csv-fields", "level,user"}, input, "LEVEL,user\nINFO,sam\nINFO,ann\n");
    expectBatchMatchesStream({"-", "--format", "ndjson", "--json-fields", "custom.user as who"},
                             input, "{\"who\":\"sam\"}\n{\"who\":\"ann\"}\n");
    expectBatchMatchesStream({"-", "--count", "--config", config}, input, "1\n");
    expectBatchMatchesStream({"-", "--count", "--expression", "level = INFO and (user = sam or level = ERROR)"}, input, "1\n");
    expectBatchMatchesStream({"-", "--count", "--dedup-field", "msg"}, input, "1\n");
    expectBatchMatchesStream({"-", "--count", "--dedup-field", "level", "--dedup-field", "custom.msg"}, input, "1\n");

    expectBatchMatchesStream({"-", "--level", "ERROR", "--text-format", "{custom.user}|{custom.k}|{custom.tag}",
                              "--pattern", R"(^([A-Z]+)\|([^|]+)\|([^|]+)\|([^|]+)\|(.+)$)",
                              "--field-map", "2=message", "--field-map", "3=message", "--field-map", "1=level",
                              "--field-map", "4=user", "--field-map", "5=structured_field:(k)=(.*)"},
                             {.input = "ERROR|tag=first user=sam|user=ann k=body|mapped|k=field\n"}, "mapped|field|first\n");
    expectBatchMatchesStream({"-", "--level", "ERROR", "--text-format", "{custom.pid}|{custom.user}|{custom.k}"},
                             {.input = "ts=1 level=ERROR msg=\"user=inner k=body\" user=top\n"
                                       "Dec 29 13:07:05 host sshd[812]: error: pid=99 k=body\n"}, "|top|body\n812||body\n");
}

TEST(CliStreamOutputTest, ParseWarningsPrecedeFilterErrorsWhenExportNeedsPairs) {
    TempDir dir;
    const auto config = dir.write("filter.json", R"({
        "rootFilterExpression":{"condition":{"field":"message","op":"GREATER_THAN","value_type":"INT","value":"0"}}
    })");
    const ProgramOptions input{.input = "2026-01-01 00:00:00 BOGUS: bad=1\n"
                                        R"({"ts":1,"level":"INFO","msg":"next=2"})" "\n",
                               .env = {"HOME=" + dir.path().string()}};
    const std::string next = "Warning: Failed to evaluate filter for line 2 in stdin: ConversionError: Field value is not a valid INT: next=2\n";
    std::vector<std::string> args{"-", "--config", config, "--text-format", "{custom.bad}"};
    const auto warned = runProgram(args, input);
    ASSERT_EQ(warned.exitCode, 0) << warned.err;
    EXPECT_EQ(warned.err, "Warning: Failed to parse line 1 in stdin: Unknown log level: BOGUS (Line: 1)\n"
                          "Warning: Failed to evaluate filter for line 1 in stdin: ConversionError: Field value is not a valid INT: bad=1\n" + next);
    expectBatchMatchesStream(args, input, "");

    // Batch mode still evaluates later entries when the first one is dropped.
    args.insert(args.end(), {"--on-parse-error", "fail"});
    const auto failed = runProgram(args, input);
    EXPECT_EQ(failed.exitCode, 1);
    EXPECT_EQ(failed.err, next + "Error: stdin line 1: Unknown log level: BOGUS (Line: 1)\n");
}

TEST(CliStreamOutputTest, CountKeepsMessagePairsForPercentilesAndFieldCollectors) {
    TempDir dir;
    const auto output = dir.write("stats.json", "");
    const ProgramOptions input{.input = "2026-01-01 10:00:00 INFO: user=sam host=42\n"
                                        "2026-01-01 10:00:01 INFO: user=ann host=4\n", .env = {"TZ=UTC0"}};
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto report = [&](std::vector<std::string> args) {
            args.insert(args.end(), {"-", "--count", "--limit", "1", "--stats-output", output});
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args, input);
            EXPECT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, "1\n");
            return json::parse(std::ifstream(output));
        };
        EXPECT_EQ(report({"--stats", "percentile_stats:host"}).at("p50"), 42);
        EXPECT_EQ(report({"--stats", "type=field_value_count,target_field=custom,custom_field_key=user"}).at("counts"),
                  (json{{"sam", 1}}));
        EXPECT_EQ(report({"--stats", "type=top_n_field_values,target_field=custom,custom_field_key=user,top_n=1"}).at("values"),
                  (json{{{"value", "sam"}, {"count", 1}}}));
        EXPECT_EQ(report({"--stats", "type=field_value_count,target_field=line", "--sort-by", "custom.host"}).at("counts"),
                  (json{{stream ? "1" : "2", 1}}));
    }
}

TEST(CliStreamOutputTest, CsvHeaderIsVisibleOnAnIdlePipe) {
    const std::string header = "Timestamp,Level,Message,File\n";
    RunningProgram child({"-", "--stream", "--format", "csv"}, {.keepStdinOpen = true});
    EXPECT_TRUE(child.waitForOutput(header));
    child.closeInput();
    const auto result = child.wait();
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, header);
}

TEST(CliStreamOutputTest, JsonEntriesAppearOnAnOpenPipe) {
    const std::string start = R"({"entries":[{"MESSAGE":"live"})";
    RunningProgram child({"-", "--stream", "--format", "json", "--json-fields", "message"},
        {.input = "2026-01-01 10:00:01 INFO: live\n", .keepStdinOpen = true});
    EXPECT_TRUE(child.waitForOutput(start));
    child.closeInput();
    const auto result = child.wait();
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, start + R"(],"summary":{"count":1}})" "\n");
}

TEST(CliStreamOutputTest, OnlyATerminalWithoutNoColorGetsColors) {
    const auto hasColors = [](bool terminal, std::vector<std::string> env) {
        const auto result = runProgram({"-"}, {.input = "2026-01-01 10:00:00 INFO: Message\n", .env = std::move(env), .terminalOutput = terminal});
        EXPECT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.out.contains("INFO")) << result.err;
        return result.out.contains("\033[");
    };
    EXPECT_TRUE(hasColors(true, {}));
    EXPECT_TRUE(hasColors(true, {"NO_COLOR="}));
    EXPECT_FALSE(hasColors(true, {"NO_COLOR=yes"}));
    EXPECT_FALSE(hasColors(false, {}));
}

TEST(CliStreamOutputTest, OutputErrorsStopBeforeReadingStdin) {
    TempDir dir;
    const auto path = dir.path().string();
    ProgramOptions opts{.keepStdinOpen = true};
    const auto open = runProgram({"-", "--stream", "--output", path}, opts);
    EXPECT_FALSE(open.timedOut);
    EXPECT_EQ(open.exitCode, 1);
    EXPECT_EQ(open.err, "Error: Could not open output file: " + path + "\n");

    const auto file = dir.write("out", "");
    opts.failFileWrites = true;
    for (const char* format : {"csv", "json"}) { // Both begin before the first entry
        const auto write = runProgram({"-", "--stream", "--format", format, "--output", file}, opts);
        EXPECT_FALSE(write.timedOut);
        EXPECT_EQ(write.exitCode, 1);
        EXPECT_EQ(write.err, "Error: failed to write output to " + file + "\n");
    }
}

TEST(CliStreamOutputTest, MappedFieldsSurviveHostSortingAndSelection) {
    const ProgramOptions input{.input = "web2 api t1\nweb1 worker t2\n"};
    const std::vector<std::string> args{
        "-", "--pattern", R"(^(\w+) (\w+) (\w+)$)",
        "--field-map", "1=host", "--field-map", "2=module", "--field-map", "3=thread_id",
        "--sort-by", "host", "--format", "json", "--json-fields", "host,module,thread_id"};
    const auto result = runProgram(args, input);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    const auto rows = json::parse(result.out).at("entries");
    EXPECT_EQ(rows, json::parse(R"([
        {"HOST":"web1","MODULE":"worker","THREAD_ID":"t2"},
        {"HOST":"web2","MODULE":"api","THREAD_ID":"t1"}
    ])"));
}

TEST(CliStreamOutputTest, CustomFieldNamedLevelDoesNotReplaceStandardLevel) {
    TempDir dir;
    const auto logPath = dir.write("app.log", "2026-01-01 10:00:00 INFO: x LEVEL=ERROR\n");

    // JSON
    const auto jsonRes = runProgram({logPath, "--format", "json"}, {.env = {"TZ=UTC"}});
    ASSERT_EQ(jsonRes.exitCode, 0) << jsonRes.err;
    const auto jsonEntry = json::parse(jsonRes.out).at("entries").at(0);
    EXPECT_EQ(jsonEntry.at("LEVEL"), "INFO");
    EXPECT_EQ(jsonEntry.at("custom.LEVEL"), "ERROR");

    // NDJSON (batch and stream)
    for (const bool stream : {false, true}) {
        std::vector<std::string> args{logPath, "--format", "ndjson"};
        if (stream) args.emplace_back("--stream");
        const auto ndjsonRes = runProgram(args, {.env = {"TZ=UTC"}});
        ASSERT_EQ(ndjsonRes.exitCode, 0) << ndjsonRes.err;
        const auto ndjsonEntry = json::parse(ndjsonRes.out);
        EXPECT_EQ(ndjsonEntry.at("LEVEL"), "INFO");
        EXPECT_EQ(ndjsonEntry.at("custom.LEVEL"), "ERROR");
    }

    // CSV
    const auto csvRes = runProgram({logPath, "--format", "csv"}, {.env = {"TZ=UTC"}});
    ASSERT_EQ(csvRes.exitCode, 0) << csvRes.err;
    EXPECT_EQ(csvRes.out,
        "ID,TIMESTAMP,LEVEL,MESSAGE,custom.LEVEL\n"
        "\"\",2026-01-01 10:00:00,INFO,x LEVEL=ERROR,ERROR\n");

    // XML
    const auto xmlRes = runProgram({logPath, "--format", "xml"}, {.env = {"TZ=UTC"}});
    ASSERT_EQ(xmlRes.exitCode, 0) << xmlRes.err;
    EXPECT_NE(xmlRes.out.find("<LEVEL>INFO</LEVEL>"), std::string::npos) << xmlRes.out;
    EXPECT_NE(xmlRes.out.find("<custom.LEVEL>ERROR</custom.LEVEL>"), std::string::npos) << xmlRes.out;
}

} // namespace

TEST(CliStreamOutputTest, FailedWriteStopsBeforeEndOfInput) {
    if (::access("/dev/full", W_OK) != 0) GTEST_SKIP() << "Requires /dev/full";
    ProgramOptions opts;
    opts.input = "2026-01-01 10:00:01 INFO: live\n";
    opts.keepStdinOpen = true;
    const auto result = runProgram({"-", "--stream", "--output", "/dev/full"}, opts);
    ASSERT_FALSE(result.timedOut);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.err, "Error: failed to write output to /dev/full\n");
}

TEST(CliStreamOutputTest, OnlyALiveStandardInputIsWrittenLineByLine) {
    TempDir dir;
    const std::string lines = "2026-01-01 10:00:01 INFO: first\nsecond\n";
    for (const bool live : {true, false}) {
        SCOPED_TRACE(live);
        ProgramOptions opts;
        // Writing fails, so the program stops behind the line whose entry it writes first.
        opts.failFileWrites = true;
        if (live) opts.input = lines;
        else opts.stdinFile = dir.write("app.log", lines);
        const auto result = runProgram({"-", "--stream", "--output", dir.write("result", "")}, opts);
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_EQ(result.err.contains("Failed to parse line 2"), !live) << result.err;
        EXPECT_TRUE(result.err.contains("Error: failed to write output to ")) << result.err;
    }
}

TEST(CliStreamOutputTest, FailedIntervalReportStopsAfterCompleteRows) {
    TempDir dir;
    const std::string first = "2026-01-01 10:00:01 INFO: first\n2026-01-01 10:00:02 INFO: second\n";
    const auto log = dir.write("app.log", first + "2026-01-01 10:00:03 INFO: third\n");
    for (bool count : {false, true}) {
        SCOPED_TRACE(count);
        const auto output = dir.write("result", "");
        const auto stats = dir.write("stats.json", "original\n");
        EXPECT_EXIT({
            const int in = ::open(log.c_str(), O_RDONLY | O_CLOEXEC);
            if (in < 0) ::_exit(126);
            run_program_detail::redirectStdFd(in, STDIN_FILENO);
            // A read-only descriptor fails writes without relying on a full disk.
            run_program_detail::redirectStdFd(in, STDERR_FILENO);
            ::setenv("TZ", "UTC0", 1);
            ::execl(LOGANALYZER_PROGRAM, LOGANALYZER_PROGRAM, "-", "--stream", "--stats", "count_by_level",
                    "--stats-interval", "2", "--stats-output", stats.c_str(), "--output", output.c_str(),
                    count ? "--count" : nullptr, nullptr);
            ::_exit(127);
        }, ::testing::ExitedWithCode(1), "");
        std::ostringstream rows, report;
        rows << std::ifstream(output).rdbuf();
        report << std::ifstream(stats).rdbuf();
        EXPECT_EQ(rows.str(), count ? "" : first);
        EXPECT_EQ(report.str(), "original\n");
    }
}

TEST(CliStreamOutputTest, EntriesOfAnOpenPipeAppearAtOnce) {
    const std::string line = "2026-01-01 10:00:01 INFO: live\n";
    TempDir dir;
    const std::string pipePath = (dir.path() / "pipe").string();
    ASSERT_EQ(::mkfifo(pipePath.c_str(), 0600), 0);
    run_program_detail::ScopedFd keepOpen(::open(pipePath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC));
    ASSERT_TRUE(keepOpen.valid());
    ASSERT_EQ(::write(keepOpen.get(), line.data(), line.size()), static_cast<ssize_t>(line.size()));

    RunningProgram fromFifo({pipePath, "--stream"});
    EXPECT_TRUE(fromFifo.waitForOutput(line));
    keepOpen.close();
    const auto result = fromFifo.wait();
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, line);

    // Reading std::cin flushes std::cout by itself, but not an output file.
    const std::string outPath = (dir.path() / "out.txt").string();
    RunningProgram fromStdin({"-", "--stream", "--output", outPath}, {.input = line + "bad\n", .keepStdinOpen = true});
    // The warning about the next line shows that the entry has been handled.
    EXPECT_TRUE(fromStdin.waitForError("Failed to parse line 2")) << fromStdin.result().err;
    std::ostringstream written;
    written << std::ifstream(outPath).rdbuf();
    EXPECT_EQ(written.str(), line);
    fromStdin.closeInput();
    EXPECT_EQ(fromStdin.wait().exitCode, 0);
}

TEST(CliStreamOutputTest, XmlPreservesLegalCustomNamesAndReservedSuffixes) {
    const auto result = runProgram({"-", "--format", "xml"},
                                   {.input = "2026-01-01 10:00:00 INFO: 1=a _1=b _1_2=c\n", .env = {"TZ=UTC"}});
    ASSERT_FALSE(result.timedOut);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    const auto tag = result.out.find("<_1>");
    ASSERT_NE(tag, std::string::npos);
    EXPECT_EQ(result.out.find("<_1>b</_1>"), tag);
    EXPECT_EQ(result.out.find("<_1>", tag + 1), std::string::npos);
    EXPECT_TRUE(result.out.contains("<_1_2>c</_1_2>"));
    EXPECT_TRUE(result.out.contains("<_1_3>a</_1_3>"));
}
