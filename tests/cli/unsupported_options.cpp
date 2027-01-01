// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <utility>

TEST(CliUnsupportedOptionsTest, TailReportsHowToFollowAFile) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 10:00:00 INFO: New message\n");
    const auto result = runProgram({path, "--tail"});
    ASSERT_FALSE(result.timedOut);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.err.find("Following a file is not implemented"), std::string::npos) << result.err;
    EXPECT_NE(result.err.find("tail -F FILE | logAnalyzer - --stream"), std::string::npos) << result.err;
    EXPECT_TRUE(result.out.empty());
}

TEST(CliUnsupportedOptionsTest, StreamPrintsWhileProducerIsStillOpen) {
    const std::string line = "2026-01-01 10:00:00 INFO: New message\n";
    RunningProgram child({"-", "--stream"}, {.input = line, .keepStdinOpen = true});
    EXPECT_TRUE(child.waitForOutput(line));
    child.closeInput();
    const auto result = child.wait();
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, line);
}

TEST(CliUnsupportedOptionsTest, PositiveIntegerOptionsReportClearMinimumAndKeepHelpLabel) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 10:00:00 INFO: New message\n");

    const std::string sizeRange = "[1 - " + std::to_string(std::numeric_limits<std::size_t>::max()) + "]";
    const std::string intRange = "[1 - " + std::to_string(std::numeric_limits<int>::max()) + "]";
    const std::pair<std::string, std::string> options[] = {
        {"--limit", sizeRange}, {"--stats-interval", sizeRange}, {"--top-n", intRange},
        {"--stats-window", intRange}, {"--find-gaps", intRange}, {"--tail-interval", intRange}};
    for (const auto& [opt, range] : options) {
        SCOPED_TRACE(opt);
        const auto res = runProgram({path, opt, "0"});
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_NE(res.err.find(opt), std::string::npos) << res.err;
        EXPECT_NE(res.err.find("Value 0 not in range " + range), std::string::npos) << res.err;
    }

    for (const std::string& bad : {"-3", "x"}) {
        SCOPED_TRACE(bad);
        const auto res = runProgram({path, "--limit", bad});
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_NE(res.err.find("--limit"), std::string::npos) << res.err;
        EXPECT_NE(res.err.find(bad), std::string::npos) << res.err;
        EXPECT_EQ(res.err.find("e-308"), std::string::npos) << res.err;
    }

    const auto help = runProgram({"--help"});
    ASSERT_FALSE(help.timedOut);
    EXPECT_EQ(help.exitCode, 0);
    for (const std::string& expected : {"--limit UINT:POSITIVE", "--top-n INT:POSITIVE",
                                        "--stats-interval UINT:POSITIVE", "--stats-window INT:POSITIVE",
                                        "--find-gaps INT:POSITIVE", "--tail-interval INT:POSITIVE"}) {
        EXPECT_NE(help.out.find(expected), std::string::npos) << expected;
    }
}

TEST(CliUnsupportedOptionsTest, StatisticsOptionsWithoutAStatisticWarn) {
    TempDir directory;
    const ProgramOptions options{.input = "2026-01-01 10:00:00 INFO: x\n"};
    for (std::vector<std::string> args : {std::vector<std::string>{"-", "--stats-output", (directory.path() / "s.json").string()},
                                          std::vector<std::string>{"-", "--stream", "--stats-interval", "1"}}) {
        SCOPED_TRACE(args.back());
        const auto alone = runProgram(args, options);
        EXPECT_EQ(alone.exitCode, 0);
        EXPECT_EQ(alone.err, "Warning: --stats-output and --stats-interval have no effect without --stats.\n");
        args.insert(args.end(), {"--stats", "entry_rate"});
        EXPECT_FALSE(runProgram(args, options).err.contains("no effect"));
    }
}
