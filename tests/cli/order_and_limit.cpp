// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

class CliOrderAndLimitTest : public ::testing::Test {
protected:
    TempDir dir;

    void expectOutput(const std::vector<std::string>& args, const std::string& expected,
                      const std::string& pipeInput = {}) {
        const auto result = runProgram(args, {.input = pipeInput,
                                              .env = {"TZ=UTC", "HOME=" + dir.path().string()},
                                              .keepStdinOpen = !pipeInput.empty()});
        ASSERT_FALSE(result.timedOut);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, expected);
    }

    static std::string equalTimeLines(int begin, int end) {
        std::string lines;
        for (int i = begin; i < end; ++i) {
            lines += "2026-01-01 10:00:00 INFO: entry " + std::to_string(i) + "\n";
        }
        return lines;
    }
};

TEST_F(CliOrderAndLimitTest, CountAndSelectiveOutputFitWithoutStoringAllEntries) {
#ifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    GTEST_SKIP() << "Sanitizer shadow memory exceeds the data limit";
#endif
#endif
    std::string lines;
    for (int i = 0; i < 70000; ++i) lines += "x\n";
    const auto path = dir.write("many.log", lines + "y\n");
    const auto run = [&](std::vector<std::string> args) {
        args.insert(args.end(), {path, "--pattern", "^(.)$", "--field-map", "1=message"});
        const auto result = runProgram(args, {.env = {"HOME=" + dir.path().string()}, .dataLimit = 32 * 1024 * 1024});
        EXPECT_EQ(result.exitCode, 0) << result.err;
        return result;
    };
    EXPECT_EQ(run({"--count"}).out, "70001\n");
    EXPECT_EQ(run({"--count", "--last", "2"}).out, "2\n");
    EXPECT_EQ(run({"--count", "--expression", "message contains 'x'"}).out, "70000\n");
    EXPECT_EQ(run({"--count", "--dedup-field", "message"}).out, "2\n");
    EXPECT_EQ(run({"--dedup-field", "message", "--text-format", "{message}"}).out, "x\ny\n");
    const auto withReport = run({"--count", "--expression", "message contains 'x'", "--stats", "unique_messages"});
    EXPECT_EQ(withReport.out, "70000\n");
    EXPECT_TRUE(withReport.err.contains(R"("counts":{"x":70000})")) << withReport.err;
    EXPECT_EQ(run({"--keyword", "y", "--text-format", "{message}"}).out, "y\n");
    EXPECT_EQ(run({"--expression", "message = 'y'", "--text-format", "{message}"}).out, "y\n");
    EXPECT_EQ(run({"--expression", "message contains 'x'", "--limit", "1", "--text-format", "{message}"}).out, "x\n");

    // A count writes no entry, so none keeps its original line beside its message.
    std::string wide;
    for (int i = 0; i < 10000; ++i) wide += "2026-01-01 10:00:00 INFO: " + std::string(2000, 'x') + '\n';
    const auto widePath = dir.write("wide.log", wide);
    for (const std::vector<std::string>& output : {
             std::vector<std::string>{"--format", "csv", "--csv-fields", "raw"},
             {"--config", dir.write("fields.json", R"({"exportSettings": {"format": "csv", "fieldsToExport": [{"field": "raw"}]}})")},
             {"--config", dir.write("text.json", R"({"exportSettings": {"textFormatString": "{raw}"}})")}}) {
        std::vector<std::string> args{widePath, "--count", "--offset", "1", "--stats", "count_by_level"};
        args.insert(args.end(), output.begin(), output.end());
        const auto count = runProgram(args, {.env = {"HOME=" + dir.path().string()}, .dataLimit = 40 * 1024 * 1024});
        EXPECT_EQ(count.exitCode, 0) << count.err;
        EXPECT_EQ(count.out, "9999\n") << output.back() << count.err;
    }
}

TEST_F(CliOrderAndLimitTest, SmallSortedPagesFitWithinTwentyMiB) {
#ifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    GTEST_SKIP() << "Sanitizer shadow memory exceeds the data limit";
#endif
#endif
    const std::string newest = "2026-01-01 10:00:01 ERROR: newest\n";
    const auto path = dir.write("many.log", equalTimeLines(0, 199999) + newest);
    const ProgramOptions options{.env = {"TZ=UTC0"}, .dataLimit = 20 * 1024 * 1024};
    const auto page = runProgram({path, "--order", "desc", "--limit", "20", "--offset", "10"}, options);
    ASSERT_EQ(page.exitCode, 0) << page.err;
    EXPECT_EQ(page.out, equalTimeLines(9, 29));

    const auto last = runProgram({path, "--last", "2", "--stats", "count_by_level"}, options);
    ASSERT_EQ(last.exitCode, 0) << last.err;
    EXPECT_EQ(last.out, equalTimeLines(199998, 199999) + newest);
    EXPECT_EQ(last.err, "\n--- Statistics ---\n"
                        R"({"counts":{"ERROR":1,"INFO":1},"name":"log_level_count","total_entries":2})" "\n");

    const auto distinct = runProgram({path, "--dedup-field", "message", "--limit", "20", "--offset", "10"}, options);
    EXPECT_EQ(distinct.exitCode, 0) << distinct.err;
    EXPECT_EQ(distinct.out, equalTimeLines(10, 30)) << distinct.err;
    const auto lastDistinct = runProgram({path, "--dedup-field", "message", "--dedup-keep-last", "--last", "2"}, options);
    EXPECT_EQ(lastDistinct.exitCode, 0) << lastDistinct.err;
    EXPECT_EQ(lastDistinct.out, equalTimeLines(199998, 199999) + newest) << lastDistinct.err;
}

TEST_F(CliOrderAndLimitTest, ARepeatedKeyKeepsItsPlaceInALongInput) {
    const auto path = dir.write("repeated.log", equalTimeLines(0, 10000) + equalTimeLines(0, 1));
    expectOutput({path, "--dedup-field", "message", "--last", "1"}, equalTimeLines(9999, 10000));
    expectOutput({path, "--dedup-field", "message", "--dedup-keep-last", "--limit", "1"}, equalTimeLines(1, 2));
}

TEST_F(CliOrderAndLimitTest, PagesMatchTheFullSortAcrossFilesWithTiesAndMissingTimes) {
    // A bad date leaves the entry untimed. Put one on each side of the first trim.
    const std::string untimed = "2026-02-30 10:00:00 ERROR: 2\n";
    constexpr size_t timedPerFile = 2100;
    std::string lines;
    for (size_t i = 0; i < timedPerFile; ++i) {
        lines += i % 7 ? "2026-01-01 10:00:00 INFO: " : "2026-01-01 10:00:00 ERROR: ";
        lines += std::to_string(i % 13) + "\n";
    }
    const auto first = dir.write("z.log", untimed + lines);
    const auto second = dir.write("a.log", lines + untimed);
    for (const auto* key : {"time", "level", "message", "source", "thread", "module", "host", "id", "line", "custom.ms"}) {
        for (const auto* order : {"asc", "desc"}) {
            SCOPED_TRACE(::testing::Message() << key << ' ' << order);
            std::vector<std::string> args{first, second,
                "--field-map", "1=timestamp", "--field-map", "2=level", "--field-map", "3=id",
                "--field-map", "3=thread_id", "--field-map", "3=host", "--field-map", "3=module",
                "--field-map", "3=message", "--field-map", "3=ms", "--on-parse-error", "skip",
                "--text-format", "{sourceFile} {lineNumber}", "--sort-by", key, "--order", order};
            const auto full = runProgram(args, {.env = {"TZ=UTC"}});
            ASSERT_EQ(full.exitCode, 0) << full.err;
            std::istringstream output(full.out);
            std::vector<std::string> sorted;
            for (std::string line; std::getline(output, line);) sorted.push_back(line + "\n");
            ASSERT_EQ(sorted.size(), 2 * (timedPerFile + 1));

            auto page = args;
            page.insert(page.end(), {"--offset", "1", "--limit", "2"});
            expectOutput(page, sorted[1] + sorted[2]);
            args.insert(args.end(), {"--last", "2"});
            expectOutput(args, sorted[sorted.size() - 2] + sorted.back());
        }
    }
}

TEST_F(CliOrderAndLimitTest, LargePagesAndLateFiltersKeepAllCandidates) {
    const std::string repeated = "2026-01-01 10:00:00 INFO: n=0\n";
    std::string lines;
    for (int i = 0; i < 5000; ++i) lines += repeated;
    const std::string final = "2026-01-01 10:00:01 INFO: n=1\n";
    const auto path = dir.write("all.log", final + lines);
    const auto maximum = std::to_string(std::numeric_limits<size_t>::max());
    const auto afterTwo = lines.substr(2 * repeated.size()) + final;
    expectOutput({path, "--offset", "2", "--limit", maximum}, afterTwo);
    expectOutput({path, "--last", maximum}, lines + final);
    expectOutput({path, "--offset", "2"}, afterTwo);
    expectOutput({path, "--limit", "2", "--dedup-field", "message"}, repeated + final);
    expectOutput({path, "--limit", "1", "--expression", "n > 0"}, final);

    const auto config = dir.write("filter.json", R"({
        "rootFilterExpression":{"condition":{"field":"n","op":"GREATER_THAN","value_type":"INT","value":"0"}}
    })");
    const auto errors = dir.write("errors.log", "2026-01-01 10:00:02 INFO: n=late\n" + lines +
                                               "2026-01-01 09:59:59 INFO: n=early\n" + final);
    const auto page = runProgram({errors, "--config", config, "--limit", "1"}, {.env = {"TZ=UTC0"}});
    ASSERT_EQ(page.exitCode, 0) << page.err;
    EXPECT_EQ(page.out, final);
    const auto warning = [&](int line, const std::string& value) {
        return "Warning: Failed to evaluate filter for line " + std::to_string(line) + " in " + errors +
               ": ConversionError: Field value is not a valid INT: " + value + "\n";
    };
    EXPECT_EQ(page.err, warning(1, "late") + warning(5002, "early"));
}

TEST_F(CliOrderAndLimitTest, EqualTimestampsAndLevelsKeepFileOrder) {
    const auto lines = equalTimeLines(0, 50);
    const auto path = dir.write("equal.log", lines);
    expectOutput({path}, lines);
    expectOutput({path, "--sort-by", "level"}, lines);
    expectOutput({path, "--order", "desc"}, lines);
}

TEST_F(CliOrderAndLimitTest, EqualTimestampsKeepInputFileOrder) {
    const auto firstLines = equalTimeLines(0, 25);
    const auto secondLines = equalTimeLines(25, 50);
    const std::string earlier = "2026-01-01 09:59:59 INFO: earlier\n";
    const std::string later = "2026-01-01 10:00:01 INFO: later\n";
    const auto first = dir.write("z.log", firstLines + later);
    const auto second = dir.write("a.log", earlier + secondLines);
    expectOutput({first, second}, earlier + firstLines + secondLines + later);
}

TEST_F(CliOrderAndLimitTest, InterleavedFilesKeepMissingAndTiedTimesInFileAndLineOrder) {
    const auto first = dir.write("z.log",
        "2026-01-01 10:00:02 INFO: last\n"
        "INFO: missing one\n"
        "2026-01-01 10:00:01 INFO: first user=sam\n"
        "2026-01-01 10:00:01 INFO: second\n"
        "INFO: missing two\n");
    const auto second = dir.write("a.log",
        "2026-01-01 10:00:01 INFO: third user=sam\n"
        "INFO: missing three\n"
        "2026-01-01 10:00:00 INFO: earliest\n");
    std::vector<std::string> args{first, second, "--pattern", R"(^(?:(.{19}) )?(\w+): (.*)$)",
                                  "--on-parse-error", "skip", "--text-format", "{message}"};
    const std::string missing = "missing one\nmissing two\nmissing three\n";
    const std::string tied = "first user=sam\nsecond\nthird user=sam\n";
    expectOutput(args, missing + "earliest\n" + tied + "last\n");
    auto descending = args;
    descending.insert(descending.end(), {"--order", "desc"});
    expectOutput(descending, "last\n" + tied + "earliest\n" + missing);
    args.insert(args.end(), {"--sort-by", "level", "--dedup-field", "user", "--offset", "3", "--limit", "3"});
    expectOutput(args, "earliest\nfirst user=sam\nsecond\n");
    args.push_back("--dedup-keep-last");
    expectOutput(args, "earliest\nsecond\nthird user=sam\n");
}

TEST_F(CliOrderAndLimitTest, LevelSortKeepsTimeOrderWithinEachLevel) {
    const std::string first = "2026-01-01 10:00:00 INFO: first\n";
    const std::string last = "2026-01-01 10:00:02 INFO: last\n";
    const std::string warning = "2026-01-01 10:00:01 WARNING: warning\n";
    const auto path = dir.write("levels.log", last + warning + first);
    expectOutput({path, "--sort-by", "level"}, first + last + warning);
}

TEST_F(CliOrderAndLimitTest, CustomSortFindsTheSlowestRequestsBeforeDedupAndLimit) {
    const auto path = dir.write("requests.log",
        "2026-01-01 10:00:00 INFO: req=b ms=9007199254740992\n"
        "2026-01-01 10:00:01 INFO: req=a ms=9007199254740993\n"
        "2026-01-01 10:00:02 INFO: req=a ms=9007199254740994\n"
        "2026-01-01 10:00:03 INFO: req=c ms=99\n"
        "2026-01-01 10:00:04 INFO: req=d ms=timeout\n"
        "2026-01-01 10:00:05 INFO: req=e\n");
    std::vector<std::string> args{path, "--sort-by", "custom.ms", "--order", "desc", "--limit", "2",
                                  "--text-format", "{message}"};
    expectOutput(args, "req=a ms=9007199254740994\nreq=a ms=9007199254740993\n");
    args.insert(args.end(), {"--dedup-field", "req"});
    expectOutput(args, "req=a ms=9007199254740994\nreq=b ms=9007199254740992\n");
}

TEST_F(CliOrderAndLimitTest, CustomSortChoosesWhichEntriesCountTowardsStatistics) {
    const auto path = dir.write("requests.log",
        "2026-01-01 10:00:00 INFO: req=a ms=90\n"
        "2026-01-01 10:00:01 ERROR: req=a ms=5\n"
        "2026-01-01 10:00:02 ERROR: req=b ms=8\n");
    const auto check = [&](std::vector<std::string> args, const std::string& count, const std::string& level) {
        args.insert(args.end(), {path, "--count", "--stats", "count_by_level", "--sort-by", "custom.ms"});
        const auto result = runProgram(args);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, count + "\n");
        EXPECT_EQ(result.err, "\n--- Statistics ---\n{\"counts\":{\"" + level + "\":" + count +
                              "},\"name\":\"log_level_count\",\"total_entries\":" + count + "}\n");
    };
    check({"--limit", "1"}, "1", "ERROR");
    check({"--last", "1"}, "1", "INFO");
    check({"--offset", "2"}, "1", "INFO");
    check({"--dedup-field", "req"}, "2", "ERROR");
    check({"--dedup-field", "source"}, "1", "ERROR");
}

TEST_F(CliOrderAndLimitTest, CustomSortKeepsTimeTiesAndMissingValuesLastInBothDirections) {
    const auto path = dir.write("values.log",
        "2026-01-01 10:00:05 INFO: tag=late ms=+2.00\n"
        "2026-01-01 10:00:04 INFO: tag=missing2\n"
        "2026-01-01 10:00:03 INFO: tag=missing1\n"
        "2026-01-01 10:00:02 INFO: tag=early ms=20e-1\n"
        "2026-01-01 10:00:01 INFO: tag=small ms=-1.5\n"
        "2026-01-01 10:00:00 INFO: tag=empty ms=\"\"\n"
        "2026-01-01 10:00:00 INFO: tag=units ms=12ms\n"
        "2026-01-01 10:00:00 INFO: tag=large ms=\"  10 \"\n");
    std::vector<std::string> args{path, "--sort-by", "level", "--sort-by=custom.ms", "--text-format", "{custom.tag}"};
    expectOutput(args, "small\nearly\nlate\nlarge\nempty\nunits\nmissing1\nmissing2\n");
    args.insert(args.end(), {"--order", "desc"});
    expectOutput(args, "large\nearly\nlate\nsmall\nunits\nempty\nmissing1\nmissing2\n");
}

TEST_F(CliOrderAndLimitTest, CustomSortLeavesStandardAliasesAndDiagnosticsIntact) {
    const auto path = dir.write("sort.log",
        "2026-01-01 10:00:00 INFO: beta ms=1\n"
        "2026-01-01 10:00:01 INFO: alpha ms=2\n");
    expectOutput({path, "--sort-by", "custom.ms", "--sort-by", "MsG", "--text-format", "{message}"},
                 "alpha ms=2\nbeta ms=1\n");
    const std::string choices = "{host,id,level,line,line_number,linenumber,message,module,msg,source,source_file,sourcefile,"
                                "thread,thread_id,threadid,time,timestamp}";
    for (const std::string name : {"priority", "custom."}) {
        const auto bad = runProgram({path, "--sort-by", "custom.ms", "--sort-by", name});
        EXPECT_EQ(bad.exitCode, 1);
        EXPECT_EQ(bad.err, "--sort-by: " + name + " not in " + choices + " or custom.KEY\n"
                           "Run with --help for more information.\n\n");
    }
    const auto missing = runProgram({path, "--sort-by"});
    EXPECT_EQ(missing.exitCode, 1);
    EXPECT_EQ(missing.err, "--sort-by: 1 required TEXT:" + choices + " missing\n"
                           "Run with --help for more information.\n\n");
}

TEST_F(CliOrderAndLimitTest, WarnsWhenNoEntryHasTheSortField) {
    // The only entry with `ms` is cut from the page of the last entry while the input is read.
    ProgramOptions input{.input = "2026-01-01 10:00:01 INFO: ms=1\n"};
    for (int i = 0; i < 5000; ++i) input.input += "2026-01-01 10:00:00 INFO: x\n";
    const auto messages = [&](std::vector<std::string> args) {
        args.insert(args.end(), {"-", "--last", "1"});
        const auto result = runProgram(args, input);
        EXPECT_EQ(result.exitCode, 0) << result.err;
        return result.err;
    };
    EXPECT_EQ(messages({"--sort-by", "custom.MS"}),
              "Warning: --sort-by left the entries in time order, because none has 'custom.MS'.\n");
    EXPECT_EQ(messages({"--sort-by", "custom.ms"}), "");
    const auto json = runProgram({"-", "--input-format", "json", "--on-parse-error", "skip", "--sort-by", "custom.ts"}, {.input = R"({"ts":5})" "\n"});
    EXPECT_EQ(json.exitCode, 0) << json.err;
    EXPECT_EQ(json.err,
              "Warning: --sort-by left the entries in time order, because none has 'custom.ts'."
              " In JSON and logfmt, the key 'ts' is read as 'timestamp'.\n");
    for (const std::string field : {"host", "module", "thread_id", "id"}) {
        EXPECT_EQ(messages({"--sort-by", field}),
                  "Warning: --sort-by left the entries in time order, because none has '" + field +
                      "'. A pair NAME=VALUE in a message is custom.NAME.\n");
    }
    for (const char* field : {"timestamp", "level", "message", "source", "line_number"}) {
        EXPECT_EQ(messages({"--sort-by", field}), "") << field;
    }
    // In descending order the only host is cut as well.
    const auto host = runProgram({"-", "--last", "1", "--sort-by", "host", "--order", "desc", "--pattern", R"(^(\S+ \S+) INFO: (?:(m)s=\d)?.*$)",
                                  "--field-map", "1=timestamp", "--field-map", "2=host", "--text-format", "<{host}>"}, input);
    EXPECT_EQ(host.exitCode, 0) << host.err;
    EXPECT_EQ(host.out, "<>\n");
    EXPECT_EQ(host.err, "");
    EXPECT_EQ(messages({"--sort-by", "custom.MS", "--count"}), "");
    EXPECT_EQ(messages({"--sort-by", "custom.MS", "--keyword", "nothing"}), "");
}

TEST_F(CliOrderAndLimitTest, StreamWarnsAndIgnoresCustomSort) {
    const std::string lines = "2026-01-01 10:00:01 INFO: ms=10\n2026-01-01 10:00:00 INFO: ms=1\n";
    const auto result = runProgram({"-", "--sort-by", "custom.ms", "--stream"}, {.input = lines});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, lines);
    EXPECT_EQ(result.err, "Warning: --sort-by/--order are ignored in --stream mode "
                          "(sorting requires buffering all entries).\n");
}

TEST_F(CliOrderAndLimitTest, ZeroPaddedPagesUseDecimalOffsetsAndLimits) {
    const auto path = dir.write("page.log", equalTimeLines(0, 20));
    expectOutput({path, "--last", "010"}, equalTimeLines(10, 20));
    for (const bool stream : {false, true}) {
        std::vector<std::string> args{path, "--offset", "08", "--limit", "010"};
        if (stream) args.emplace_back("--stream");
        expectOutput(args, equalTimeLines(8, 18));
    }
}

TEST_F(CliOrderAndLimitTest, LastPreservesTiesAfterFilteringSortingAndDeduplication) {
    const auto path = dir.write("errors.log",
        "2026-01-01 10:00:00 ERROR: first\n"
        "2026-01-01 10:00:00 ERROR: second\n"
        "2026-01-01 10:00:00 ERROR: third\n"
        "2026-01-01 10:00:00 ERROR: first\n"
        "2026-01-01 10:00:00 INFO: skipped\n"
        "2026-01-01 10:00:01 ERROR: newest\n");
    expectOutput({path, "--level", "ERROR", "--order", "desc", "--dedup-field", "message",
                  "--last", "2", "--text-format", "{message}"}, "second\nthird\n");
    expectOutput({path, "--sort-by", "message", "--order", "desc", "--dedup-field", "message",
                  "--last", "2", "--text-format", "{message}"}, "newest\nfirst\n");
}

TEST_F(CliOrderAndLimitTest, LastKeepsWholeMultilineEntriesAndShortResults) {
    const std::string error = "2026-01-01 10:00:01 ERROR: failed\n  at main\n  at start\n";
    const std::string next = "2026-01-01 10:00:02 WARNING: retry\n  details\n";
    const auto path = dir.write("trace.log", "2026-01-01 10:00:00 INFO: start\n" + error + next);
    std::vector<std::string> args{path, "--multiline-start-pattern", R"(^\d+)",
                                  "--text-format", "{raw}", "--last", "02"};
    expectOutput(args, error + next);
    args.insert(args.end(), {"--level", "ERROR"});
    expectOutput(args, error);
    args.insert(args.end(), {"--keyword", "absent"});
    expectOutput(args, "");
}

TEST_F(CliOrderAndLimitTest, LastSelectsTheSamePageForEveryFormatCountAndStatistics) {
    const auto path = dir.write("page.log",
        "2026-01-01 10:00:00 INFO: first\n"
        "2026-01-01 10:00:01 WARNING: second\n"
        "2026-01-01 10:00:02 ERROR: third\n");
    const ProgramOptions options{.env = {"TZ=UTC", "HOME=" + dir.path().string()}};
    for (const auto* format : {"text", "json", "csv", "ndjson", "xml"}) {
        SCOPED_TRACE(format);
        const auto page = runProgram({path, "--format", format, "--offset", "1"}, options);
        ASSERT_EQ(page.exitCode, 0) << page.err;
        expectOutput({path, "--format", format, "--last", "+2"}, page.out);
    }
    expectOutput({path, "--last", "2", "--count"}, "2\n");
    // The first and the third line have the same module in the last case.
    for (const auto& page : {std::vector<std::string>{"--last", "2"}, {"--offset", "1"},
                             {"--dedup-field", "module", "--dedup-keep-last", "--pattern", R"(^(.{19}) (\w+): \w+?(ir|e).*$)",
                              "--field-map", "1=timestamp", "--field-map", "2=level", "--field-map", "3=module"}}) {
        std::vector<std::string> args{path, "--count", "--stats", "count_by_level"};
        args.insert(args.end(), page.begin(), page.end());
        const auto counted = runProgram(args, options);
        ASSERT_EQ(counted.exitCode, 0) << counted.err;
        EXPECT_EQ(counted.out, "2\n");
        EXPECT_EQ(counted.err, "\n--- Statistics ---\n"
                               R"({"counts":{"ERROR":1,"WARNING":1},"name":"log_level_count","total_entries":2})" "\n");
    }
}

TEST_F(CliOrderAndLimitTest, StreamExitsOnThirdMatchWhilePipeStaysOpen) {
    const auto lines = equalTimeLines(0, 3);
    expectOutput({"--stdin", "--stream", "--limit", "3"}, lines, lines);
}

TEST_F(CliOrderAndLimitTest, OffsetAndLimitSkipAfterFilterAndDedupInBothModes) {
    const std::string wanted = "2026-01-01 10:00:03 INFO: wanted\n";
    const auto path = dir.write("paged.log",
        "2026-01-01 10:00:00 DEBUG: rejected\n"
        "2026-01-01 10:00:01 INFO: repeated\n"
        "2026-01-01 10:00:02 INFO: repeated\n"
        + wanted + "2026-01-01 10:00:04 INFO: extra\n");

    const std::vector<std::string> args{
        path, "--level", "INFO", "--dedup-field", "message", "--offset", "1", "--limit", "1"};
    expectOutput(args, wanted);
    auto streamArgs = args;
    streamArgs.emplace_back("--stream");
    expectOutput(streamArgs, wanted);
}

} // namespace
