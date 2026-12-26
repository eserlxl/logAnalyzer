// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <chrono>
#include <string>
#include <vector>

namespace {

using namespace std::chrono_literals;

class CliOrderAndLimitTest : public ::testing::Test {
protected:
    TempDir dir;

    void expectOutput(const std::vector<std::string>& args, const std::string& expected,
                      const std::string& pipeInput = {}) {
        const auto result = runProgram(args, {.input = pipeInput,
                                              .env = {"TZ=UTC", "HOME=" + dir.path().string()},
                                              .limit = 2s,
                                              .keepStdinOpen = !pipeInput.empty()});
        ASSERT_FALSE(result.timedOut) << "CLI did not exit within two seconds";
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
        return runProgram(args, {.dataLimit = 32 * 1024 * 1024});
    };
    EXPECT_EQ(run({"--count"}).out, "70001\n");
    EXPECT_EQ(run({"--keyword", "y", "--text-format", "{message}"}).out, "y\n");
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

TEST_F(CliOrderAndLimitTest, ZeroPaddedPagesUseDecimalOffsetsAndLimits) {
    const auto path = dir.write("page.log", equalTimeLines(0, 20));
    for (const bool stream : {false, true}) {
        std::vector<std::string> args{path, "--offset", "08", "--limit", "010"};
        if (stream) args.emplace_back("--stream");
        expectOutput(args, equalTimeLines(8, 18));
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
