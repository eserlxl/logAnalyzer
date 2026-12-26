// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

using namespace std::chrono_literals;

class CliOrderAndLimitTest : public ::testing::Test {
protected:
    std::filesystem::path dir;

    void SetUp() override {
        std::string name = (std::filesystem::temp_directory_path() / "loganalyzer_order_XXXXXX").string();
        ASSERT_NE(::mkdtemp(name.data()), nullptr);
        dir = name;
    }

    void TearDown() override {
        if (!dir.empty()) {
            std::filesystem::remove_all(dir);
        }
    }

    void expectOutput(std::vector<std::string> args, const std::string& expected,
                      const std::string& pipeInput = {}) {
        int input[2] = {-1, -1};
        if (!pipeInput.empty()) {
            ASSERT_EQ(::pipe(input), 0);
            ASSERT_EQ(::write(input[1], pipeInput.data(), pipeInput.size()),
                      static_cast<ssize_t>(pipeInput.size()));
        }

        const auto output = dir / "stdout.txt";
        std::string program = LOGANALYZER_EXECUTABLE;
        std::vector<char*> argv{program.data()};
        for (auto& arg : args) {
            argv.push_back(arg.data());
        }
        argv.push_back(nullptr);

        const pid_t pid = ::fork();
        if (pid == 0) {
            int fd = ::open(output.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0 || ::dup2(fd, STDOUT_FILENO) < 0) {
                ::_exit(126);
            }
            ::close(fd);
            if (input[0] >= 0) {
                ::close(input[1]);
                if (::dup2(input[0], STDIN_FILENO) < 0) {
                    ::_exit(126);
                }
                ::close(input[0]);
            }
            ::setenv("TZ", "UTC", 1);
            ::setenv("HOME", dir.c_str(), 1);
            ::execv(program.c_str(), argv.data());
            ::_exit(127);
        }

        if (input[0] >= 0) {
            ::close(input[0]);
        }
        int status = 0;
        pid_t waited = -1;
        if (pid > 0) {
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while ((waited = ::waitpid(pid, &status, WNOHANG)) == 0 &&
                   std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(5ms);
            }
            if (waited == 0) {
                ::kill(pid, SIGKILL);
                ::waitpid(pid, &status, 0);
            }
        }
        if (input[1] >= 0) {
            ::close(input[1]);
        }

        ASSERT_GT(pid, 0);
        ASSERT_EQ(waited, pid) << "CLI did not exit within two seconds";
        ASSERT_TRUE(WIFEXITED(status));
        ASSERT_EQ(WEXITSTATUS(status), 0);
        std::ifstream file(output);
        std::ostringstream actual;
        actual << file.rdbuf();
        EXPECT_EQ(actual.str(), expected);
    }

    static std::string equalTimeLines(int begin, int end) {
        std::string lines;
        for (int i = begin; i < end; ++i) {
            lines += "2026-01-01 10:00:00 INFO: entry " + std::to_string(i) + "\n";
        }
        return lines;
    }
};

TEST_F(CliOrderAndLimitTest, EqualTimestampsAndLevelsKeepFileOrder) {
    const auto path = (dir / "equal.log").string();
    const auto lines = equalTimeLines(0, 50);
    std::ofstream(path) << lines;
    expectOutput({path}, lines);
    expectOutput({path, "--sort-by", "level"}, lines);
    expectOutput({path, "--order", "desc"}, lines);
}

TEST_F(CliOrderAndLimitTest, EqualTimestampsKeepInputFileOrder) {
    const auto first = (dir / "z.log").string();
    const auto second = (dir / "a.log").string();
    const auto firstLines = equalTimeLines(0, 25);
    const auto secondLines = equalTimeLines(25, 50);
    const std::string earlier = "2026-01-01 09:59:59 INFO: earlier\n";
    const std::string later = "2026-01-01 10:00:01 INFO: later\n";
    std::ofstream(first) << firstLines << later;
    std::ofstream(second) << earlier << secondLines;
    expectOutput({first, second}, earlier + firstLines + secondLines + later);
}

TEST_F(CliOrderAndLimitTest, LevelSortKeepsTimeOrderWithinEachLevel) {
    const auto path = (dir / "levels.log").string();
    const std::string first = "2026-01-01 10:00:00 INFO: first\n";
    const std::string last = "2026-01-01 10:00:02 INFO: last\n";
    const std::string warning = "2026-01-01 10:00:01 WARNING: warning\n";
    std::ofstream(path) << last << warning << first;
    expectOutput({path, "--sort-by", "level"}, first + last + warning);
}

TEST_F(CliOrderAndLimitTest, ZeroPaddedPagesUseDecimalOffsetsAndLimits) {
    const auto path = (dir / "page.log").string();
    std::ofstream(path) << equalTimeLines(0, 20);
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
    const auto path = (dir / "paged.log").string();
    const std::string wanted = "2026-01-01 10:00:03 INFO: wanted\n";
    std::ofstream(path)
        << "2026-01-01 10:00:00 DEBUG: rejected\n"
        << "2026-01-01 10:00:01 INFO: repeated\n"
        << "2026-01-01 10:00:02 INFO: repeated\n"
        << wanted
        << "2026-01-01 10:00:04 INFO: extra\n";

    const std::vector<std::string> args{
        path, "--level", "INFO", "--dedup-field", "message", "--offset", "1", "--limit", "1"};
    expectOutput(args, wanted);
    auto streamArgs = args;
    streamArgs.emplace_back("--stream");
    expectOutput(streamArgs, wanted);
}

} // namespace
