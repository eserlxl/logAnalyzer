// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        lines.push_back(line);
    }
    return lines;
}

} // namespace

TEST(CliBasicsTest, DefaultTextOutputSortedByTime) {
    TempDir dir;
    const std::string logPath = dir.write("unsorted.log",
        "2026-01-01 10:00:02 INFO: Second entry\n"
        "2026-01-01 10:00:01 ERROR: First entry\n"
        "2026-01-01 10:00:03 WARNING: Third entry\n");

    const auto res = runProgram({logPath});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0], "2026-01-01 10:00:01 ERROR: First entry");
    EXPECT_EQ(lines[1], "2026-01-01 10:00:02 INFO: Second entry");
    EXPECT_EQ(lines[2], "2026-01-01 10:00:03 WARNING: Third entry");
}

TEST(CliBasicsTest, LevelFilter) {
    TempDir dir;
    const std::string logPath = dir.write("levels.log",
        "2026-01-01 10:00:01 INFO: Info msg\n"
        "2026-01-01 10:00:02 ERROR: Error msg\n"
        "2026-01-01 10:00:03 WARNING: Warn msg\n");

    const auto res = runProgram({logPath, "--level", "ERROR"});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "2026-01-01 10:00:02 ERROR: Error msg");
}

TEST(CliBasicsTest, CountOption) {
    TempDir dir;
    const std::string logPath = dir.write("count.log",
        "2026-01-01 10:00:01 INFO: One\n"
        "2026-01-01 10:00:02 ERROR: Two\n"
        "2026-01-01 10:00:03 ERROR: Three\n");

    const auto res = runProgram({logPath, "--level", "ERROR", "--count"});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(res.out, "2\n");
}

TEST(CliBasicsTest, NdjsonFormatOutputsJsonObjectsPerLine) {
    TempDir dir;
    const std::string logPath = dir.write("ndjson.log",
        "2026-01-01 10:00:01 INFO: Alpha\n"
        "2026-01-01 10:00:02 ERROR: Beta\n");

    const auto res = runProgram({logPath, "--format", "ndjson"});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_EQ(lines.size(), 2u);
    for (const auto& line : lines) {
        const auto parsed = nlohmann::json::parse(line);
        ASSERT_TRUE(parsed.is_object());
        EXPECT_TRUE(parsed.contains("LEVEL"));
        EXPECT_TRUE(parsed.contains("MESSAGE"));
    }
    EXPECT_EQ(nlohmann::json::parse(lines[0]).at("MESSAGE"), "Alpha");
    EXPECT_EQ(nlohmann::json::parse(lines[1]).at("MESSAGE"), "Beta");
}

TEST(CliBasicsTest, CsvFormatHeaderLine) {
    TempDir dir;
    const std::string logPath = dir.write("csv.log",
        "2026-01-01 10:00:01 INFO: Hello\n");

    const auto res = runProgram({logPath, "--format", "csv"});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_GE(lines.size(), 2u);
    EXPECT_EQ(lines[0], "ID,TIMESTAMP,LEVEL,MESSAGE");
}

TEST(CliBasicsTest, ExitCodeReturnsOneWhenNothingMatches) {
    TempDir dir;
    const std::string logPath = dir.write("nomatch.log",
        "2026-01-01 10:00:01 INFO: Hello\n");

    const auto noMatch = runProgram({logPath, "--level", "ERROR", "--exit-code"});
    ASSERT_FALSE(noMatch.timedOut);
    EXPECT_EQ(noMatch.exitCode, 1);

    const auto hasMatch = runProgram({logPath, "--level", "INFO", "--exit-code"});
    ASSERT_FALSE(hasMatch.timedOut);
    EXPECT_EQ(hasMatch.exitCode, 0);
}

TEST(CliBasicsTest, MissingFileExitsNonZeroWithStderr) {
    TempDir dir;
    const std::string missingPath = (dir.path() / "does_not_exist.log").string();

    const auto res = runProgram({missingPath});
    ASSERT_FALSE(res.timedOut);
    EXPECT_NE(res.exitCode, 0);
    EXPECT_FALSE(res.err.empty());
}

TEST(CliBasicsTest, HelpExitsZero) {
    const auto res = runProgram({"--help"});
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 0);
    EXPECT_NE(res.out.find("--level"), std::string::npos);
}

TEST(CliBasicsTest, StreamMatchesBatchForSmallValidFile) {
    TempDir dir;
    const std::string logPath = dir.write("sorted.log",
        "2026-01-01 10:00:01 INFO: First\n"
        "2026-01-01 10:00:02 WARNING: Second\n"
        "2026-01-01 10:00:03 ERROR: Third\n");

    const auto batchRes = runProgram({logPath});
    const auto streamRes = runProgram({logPath, "--stream"});
    ASSERT_FALSE(batchRes.timedOut);
    ASSERT_FALSE(streamRes.timedOut);
    ASSERT_EQ(batchRes.exitCode, 0) << batchRes.err;
    ASSERT_EQ(streamRes.exitCode, 0) << streamRes.err;
    EXPECT_EQ(streamRes.out, batchRes.out);
}

TEST(CliBasicsTest, StdinStreamReadsStandardInput) {
    ProgramOptions opts;
    opts.input =
        "2026-01-01 10:00:01 INFO: From stdin\n"
        "2026-01-01 10:00:02 ERROR: Stdin error\n";

    const auto res = runProgram({"-", "--stream"}, opts);
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[0], "2026-01-01 10:00:01 INFO: From stdin");
    EXPECT_EQ(lines[1], "2026-01-01 10:00:02 ERROR: Stdin error");
}

TEST(CliBasicsTest, HarnessStopsHangingProgramAtLimit) {
    ProgramOptions opts;
    opts.keepStdinOpen = true;
    opts.limit = std::chrono::seconds(1);

    const auto start = std::chrono::steady_clock::now();
    const auto res = runProgram({"-", "--stream"}, opts);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_TRUE(res.timedOut);
    EXPECT_GE(elapsed, std::chrono::milliseconds(800));
    EXPECT_LT(elapsed, std::chrono::seconds(5));
}

TEST(CliBasicsTest, HarnessHandlesLargeUnreadInputWithoutSigpipe) {
    ProgramOptions opts;
    opts.input.assign(1024 * 1024, 'x');

    const auto helpRes = runProgram({"--help"}, opts);
    ASSERT_FALSE(helpRes.timedOut);
    EXPECT_EQ(helpRes.exitCode, 0);

    TempDir dir;
    const auto missingRes = runProgram({(dir.path() / "missing.log").string()}, opts);
    ASSERT_FALSE(missingRes.timedOut);
    EXPECT_NE(missingRes.exitCode, 0);
    EXPECT_FALSE(missingRes.err.empty());
}

TEST(CliBasicsTest, TempDirRemovesDirectoryOnDestruction) {
    std::filesystem::path createdPath;
    {
        TempDir dir;
        createdPath = dir.path();
        ASSERT_TRUE(std::filesystem::exists(createdPath));
        const std::string filePath = dir.write("probe.txt", "hello");
        EXPECT_TRUE(std::filesystem::exists(filePath));
    }
    EXPECT_FALSE(std::filesystem::exists(createdPath));
}
