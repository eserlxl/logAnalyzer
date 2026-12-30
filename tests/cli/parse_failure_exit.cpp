// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

TEST(CliParseFailureExitTest, BatchCountReadsPastLimitBeforeOpeningOutput) {
    TempDir tmp;
    const auto first = tmp.write("first.log",
        "2026-01-01 10:00:00 INFO: match\n2026-01-01 10:00:01 INFO: match\n");
    const auto second = tmp.write("second.log", "2026-01-01 10:00:02 DEBUG: excluded\nbad late line\n");
    const auto output = tmp.write("count.txt", "original\n");
    const auto written = [&output] {
        std::ostringstream text;
        text << std::ifstream(output).rdbuf();
        return text.str();
    };
    std::vector<std::string> args{first, second, "--level", "INFO", "--limit", "1",
                                  "--count", "--output", output, "--on-parse-error", "fail"};
    const auto failed = runProgram(args);
    EXPECT_EQ(failed.exitCode, 1);
    EXPECT_TRUE(failed.out.empty());
    EXPECT_EQ(failed.err, "Error: " + second + " line 2: Line does not match log pattern: bad late line\n");
    EXPECT_EQ(written(), "original\n");

    args.back() = "warn";
    const auto warned = runProgram(args);
    EXPECT_EQ(warned.exitCode, 0);
    EXPECT_TRUE(warned.out.empty());
    EXPECT_EQ(warned.err, "Warning: Failed to parse line 2 in " + second +
                          ": Line does not match log pattern: bad late line\n");
    EXPECT_EQ(written(), "1\n");
}

TEST(CliParseFailureExitTest, OnlyStreamWritesCsvHeaderBeforeFirstParseFailure) {
    const ProgramOptions input{.input = "bad first line\n"};
    std::vector<std::string> args{"-", "--on-parse-error", "fail", "--format", "csv"};
    const auto batch = runProgram(args, input);
    EXPECT_EQ(batch.exitCode, 1);
    EXPECT_TRUE(batch.out.empty());

    args.emplace_back("--stream");
    const auto stream = runProgram(args, input);
    EXPECT_EQ(stream.exitCode, 1);
    EXPECT_TRUE(stream.err.contains("stdin line 1:")) << stream.err;
    EXPECT_EQ(stream.out, "Timestamp,Level,Message,File\n");
}

TEST(CliParseFailureExitTest, FailWithBadLineInMiddleBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write(
        "mid.log",
        "2023-10-27 10:00:00 INFO: one\n"
        "garbage\n"
        "2023-10-27 10:00:01 INFO: two\n");
    const auto outFile = tmp.path() / "should_not_exist.txt";

    // Batch mode: exit 1, line number on stderr, nothing on stdout, output file not created.
    auto batchRes = runProgram(
        {logFile, "--on-parse-error", "fail", "--output", outFile.string()},
        {.env = {"TZ=UTC"}});
    EXPECT_EQ(batchRes.exitCode, 1);
    EXPECT_TRUE(batchRes.out.empty());
    EXPECT_FALSE(std::filesystem::exists(outFile));
    EXPECT_NE(batchRes.err.find("Error: " + logFile + " line 2:"), std::string::npos)
        << batchRes.err;

    // Stream mode: exit 1, entry 1 printed before failure, entry 2 not printed, line 2 on stderr.
    auto streamRes = runProgram(
        {logFile, "--on-parse-error", "fail", "--stream"},
        {.env = {"TZ=UTC"}});
    EXPECT_EQ(streamRes.exitCode, 1);
    EXPECT_EQ(streamRes.out, "2023-10-27 10:00:00 INFO: one\n");
    EXPECT_NE(streamRes.err.find("line 2:"), std::string::npos) << streamRes.err;

    // Stream + --count: prints no number when stopping on error.
    auto streamCountRes = runProgram(
        {logFile, "--on-parse-error", "fail", "--stream", "--count"},
        {.env = {"TZ=UTC"}});
    EXPECT_EQ(streamCountRes.exitCode, 1);
    EXPECT_TRUE(streamCountRes.out.empty()) << streamCountRes.out;
    EXPECT_NE(streamCountRes.err.find("line 2:"), std::string::npos) << streamCountRes.err;
}

TEST(CliParseFailureExitTest, FailWithBadLastLineBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write(
        "last.log",
        "2023-10-27 10:00:00 INFO: one\n"
        "bad last line\n");

    auto batchRes = runProgram({logFile, "--on-parse-error", "fail"}, {.env = {"TZ=UTC"}});
    EXPECT_EQ(batchRes.exitCode, 1);
    EXPECT_TRUE(batchRes.out.empty());
    EXPECT_NE(batchRes.err.find("line 2:"), std::string::npos) << batchRes.err;

    auto streamRes = runProgram({logFile, "--on-parse-error", "fail", "--stream"}, {.env = {"TZ=UTC"}});
    EXPECT_EQ(streamRes.exitCode, 1);
    EXPECT_EQ(streamRes.out, "2023-10-27 10:00:00 INFO: one\n");
    EXPECT_NE(streamRes.err.find("line 2:"), std::string::npos) << streamRes.err;

    // Also with a multiline start pattern where the bad entry ends at EOF.
    const auto mlFile = tmp.write(
        "ml_last.log",
        "2023-10-27 10:00:00 INFO: one\n"
        "2023-bad-start\n"
        "  cont\n");
    auto mlBatch = runProgram(
        {mlFile, "--multiline-start-pattern", R"(^\d{4}-)", "--on-parse-error", "fail"},
        {.env = {"TZ=UTC"}});
    EXPECT_EQ(mlBatch.exitCode, 1);
    EXPECT_TRUE(mlBatch.out.empty());
    EXPECT_NE(mlBatch.err.find("line 2:"), std::string::npos) << mlBatch.err;

    auto mlStream = runProgram(
        {mlFile, "--multiline-start-pattern", R"(^\d{4}-)", "--on-parse-error", "fail", "--stream"},
        {.env = {"TZ=UTC"}});
    EXPECT_EQ(mlStream.exitCode, 1);
    EXPECT_EQ(mlStream.out, "2023-10-27 10:00:00 INFO: one\n");
    EXPECT_NE(mlStream.err.find("line 2:"), std::string::npos) << mlStream.err;
}

TEST(CliParseFailureExitTest, FailWithImpossibleDateAndUnknownLevelBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    for (const auto& [header, reason] : {std::pair("2023-02-30 10:00:00 INFO", "The time '2023-02-30 10:00:00' does not exist"),
                                         std::pair("2023-10-27 10:00:00 BOGUS", "Unknown log level: BOGUS")}) {
        SCOPED_TRACE(header);
        const auto logFile = tmp.write("field_err.log", "2023-10-27 10:00:00 INFO: good\n" + std::string(header) + ": impossible\n");
        const std::string error = std::string("line 2: ") + reason;

        auto batchRes = runProgram({logFile, "--on-parse-error", "fail"}, {.env = {"TZ=UTC"}});
        EXPECT_EQ(batchRes.exitCode, 1);
        EXPECT_TRUE(batchRes.out.empty());
        EXPECT_TRUE(batchRes.err.contains(error)) << batchRes.err;

        auto streamRes = runProgram({logFile, "--on-parse-error", "fail", "--stream"}, {.env = {"TZ=UTC"}});
        EXPECT_EQ(streamRes.exitCode, 1);
        EXPECT_EQ(streamRes.out, "2023-10-27 10:00:00 INFO: good\n");
        EXPECT_TRUE(streamRes.err.contains(error)) << streamRes.err;
    }
}

TEST(CliParseFailureExitTest, CleanFileExitsZeroWithFullOutput) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const std::string content =
        "2023-10-27 10:00:00 INFO: one\n"
        "2023-10-27 10:00:01 ERROR: two\n";
    const auto logFile = tmp.write("clean.log", content);

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile, "--on-parse-error", "fail"};
        if (stream) args.push_back("--stream");
        auto res = runProgram(args, {.env = {"TZ=UTC"}});
        EXPECT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(res.out, content);
        EXPECT_TRUE(res.err.empty()) << res.err;
    }
}

TEST(CliParseFailureExitTest, WarnCountsFieldErrorsTowardTenWarningCap) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    std::ostringstream oss;
    for (int i = 0; i < 15; ++i) {
        oss << (i % 2 == 0 ? "2023-02-30 10:00:00 INFO" : "2023-10-27 10:00:00 BOGUS") << ": entry " << i << "\n";
    }
    const auto logFile = tmp.write("field_warn.log", oss.str());

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile, "--on-parse-error", "warn"};
        if (stream) args.push_back("--stream");
        auto res = runProgram(args, {.env = {"TZ=UTC"}});
        EXPECT_EQ(res.exitCode, 0);
        // Entries with field errors are still kept under warn.
        EXPECT_EQ(countLines(res.out), 15u);
        // 10 warnings + 1 summary line for the remaining 5.
        EXPECT_EQ(countLines(res.err), 11u) << res.err;
        EXPECT_TRUE(res.err.contains("line 9 in " + logFile + ": The time")) << res.err;
        EXPECT_TRUE(res.err.contains("line 10 in " + logFile + ": Unknown log level")) << res.err;
        EXPECT_NE(res.err.find("5 more"), std::string::npos) << res.err;
    }
}
