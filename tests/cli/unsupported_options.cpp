// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>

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
    const ProgramOptions options{
        .input = "2026-01-01 10:00:00 INFO: New message\n",
        .limit = std::chrono::seconds(2),
        .keepStdinOpen = true,
    };
    const auto result = runProgram({"-", "--stream"}, options);
    ASSERT_TRUE(result.timedOut);
    EXPECT_EQ(result.out, options.input);

    TempDir dir;
    const auto path = dir.write("out.log", "");
    const auto redirected = runProgram({"-", "--stream", "--output", path}, options);
    ASSERT_TRUE(redirected.timedOut);
    std::ifstream output(path);
    const std::string contents{std::istreambuf_iterator<char>(output), {}};
    EXPECT_EQ(contents, options.input);
}
