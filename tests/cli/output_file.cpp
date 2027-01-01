// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <csignal>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::string readFileBytes(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        throw std::runtime_error("Failed to read file: " + path);
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

class CliOutputFileTest : public ::testing::TestWithParam<bool> {
protected:
    std::vector<std::string> withMode(std::vector<std::string> args) const {
        if (GetParam()) {
            args.emplace_back("--stream");
        }
        return args;
    }

    void expectAppend(std::vector<std::string> args, const std::string& input, const std::string& output,
                      int exitCode, const char* message = "standard output") const {
        args = withMode(std::move(args));
        SCOPED_TRACE(::testing::PrintToString(args));
        args.insert(args.begin(), LOGANALYZER_PROGRAM);
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);
        EXPECT_EXIT({
            const int in = ::open(input.c_str(), O_RDONLY | O_CLOEXEC);
            const int out = ::open(output.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
            if (in < 0 || out < 0) ::_exit(126);
            run_program_detail::redirectStdFd(in, STDIN_FILENO);
            run_program_detail::redirectStdFd(out, STDOUT_FILENO);
            ::setenv("TZ", "UTC0", 1);
            ::execv(argv[0], argv.data());
            ::_exit(127);
        }, ::testing::ExitedWithCode(exitCode), exitCode == 0 ? "" : message);
    }

    static constexpr const char* kSampleLog =
        "2026-01-01 10:00:01 INFO: First line\n"
        "2026-01-01 10:00:02 ERROR: Second line\n";
    static constexpr const char* kExistingContent = "existing report bytes\nline two\n";
};

TEST_P(CliOutputFileTest, RefusesOutputEqualToInputSameSpelling) {
    TempDir dir;
    const std::string logPath = dir.write("same.log", kSampleLog);

    const auto res = runProgram(withMode({logPath, "--output", logPath}));
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("--output cannot overwrite"), std::string::npos) << res.err;
    EXPECT_EQ(readFileBytes(logPath), kSampleLog);
}

TEST_P(CliOutputFileTest, RefusesToOverwriteBracketedInput) {
    TempDir dir;
    const auto log = dir.write("[app]", kSampleLog);
    dir.write("app", "2026-01-01 10:00:00 INFO: wrong file\n");

    const auto startDir = std::filesystem::current_path();
    std::filesystem::current_path(dir.path());
    const auto res = runProgram(withMode({"[app]", "--output", "[app]"}));
    std::filesystem::current_path(startDir);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("--output cannot overwrite"), std::string::npos) << res.err;
    EXPECT_EQ(readFileBytes(log), kSampleLog);
}

TEST_P(CliOutputFileTest, RefusesOutputEqualToInputDotSlashSpelling) {
    TempDir dir;
    const std::string logPath = dir.write("same.log", kSampleLog);
    const std::string dotSlashPath = (dir.path() / "." / "same.log").string();

    const auto res = runProgram(withMode({logPath, "--output", dotSlashPath}));
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("--output cannot overwrite"), std::string::npos) << res.err;
    EXPECT_EQ(readFileBytes(logPath), kSampleLog);
}

TEST_P(CliOutputFileTest, RefusesOutputEqualToInputViaSymlink) {
    TempDir dir;
    const std::string logPath = dir.write("same.log", kSampleLog);
    const std::string linkPath = (dir.path() / "link.log").string();
    std::filesystem::create_symlink(logPath, linkPath);

    const auto res = runProgram(withMode({logPath, "--output", linkPath}));
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("--output cannot overwrite"), std::string::npos) << res.err;
    EXPECT_EQ(readFileBytes(logPath), kSampleLog);
}

TEST_P(CliOutputFileTest, RefusesStatsOutputEqualToInput) {
    TempDir dir;
    const std::string logPath = dir.write("same.log", kSampleLog);

    const auto res = runProgram(withMode({logPath, "--stats", "unique_messages", "--stats-output", logPath}));
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("--stats-output cannot overwrite"), std::string::npos) << res.err;
    EXPECT_EQ(readFileBytes(logPath), kSampleLog);
}

TEST_P(CliOutputFileTest, RefusesOutputEqualToConfigFile) {
    TempDir dir;
    const std::string logPath = dir.write("app.log", kSampleLog);
    const std::string configPath = dir.write("config.json", "{}");

    for (const std::string option : {"--output", "--stats-output"}) {
        const auto res = runProgram(withMode(
            {logPath, "--config", configPath, "--stats", "unique_messages", option, configPath}));
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.exitCode, 1) << option;
        EXPECT_NE(res.err.find(option + " cannot overwrite"), std::string::npos) << res.err;
        EXPECT_EQ(readFileBytes(configPath), "{}") << option;
    }
}

TEST_P(CliOutputFileTest, ProtectsDirectAndNestedIncludesFromAllOutputs) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto config = dir.write("config.json", R"({"includes":["sub/settings.json"]})");
    const auto direct = dir.write("sub/settings.json", R"({"includes":["base.json"]})");
    const auto nested = dir.write("sub/base.json", R"({"version":"1.0"})");

    for (const auto& path : {direct, nested}) {
        const auto original = readFileBytes(path);
        const auto link = path + ".link";
        const auto alias = path + ".alias";
        std::filesystem::create_symlink(path, link);
        std::filesystem::create_hard_link(path, alias);
        for (const auto& target : {path, link, alias}) {
            SCOPED_TRACE(target);
            for (const std::string option : {"--output", "--stats-output"}) {
                const auto res = runProgram(withMode(
                    {log, "--config", config, "--stats", "count_by_level", option, target}));
                EXPECT_EQ(res.exitCode, 1) << option;
                EXPECT_NE(res.err.find(option + " cannot overwrite"), std::string::npos) << res.err;
                ASSERT_EQ(readFileBytes(path), original);
            }
            expectAppend({log, "--config", config, "--count"}, "/dev/null", target, 1);
            ASSERT_EQ(readFileBytes(path), original);
        }
    }
}

TEST_P(CliOutputFileTest, ProtectsRepeatedIncludeButAllowsDistinctOutputOverride) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto base = dir.write("base.json", "{}");
    const nlohmann::json settings = {{"includes", {"base.json", "./base.json"}},
                                     {"exportSettings", {{"outputPath", base}}}};
    const auto config = dir.write("config.json", settings.dump());
    const auto report = (dir.path() / "report").string();
    const auto res = runProgram(withMode({log, "--config", config, "--count", "--output", report}));
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(readFileBytes(report), "2\n");

    const auto conflict = runProgram(withMode({log, "--config", config, "--count"}));
    EXPECT_EQ(conflict.exitCode, 1);
    EXPECT_NE(conflict.err.find("--output cannot overwrite"), std::string::npos) << conflict.err;
    EXPECT_EQ(readFileBytes(base), "{}");
}

TEST_P(CliOutputFileTest, RefusesOutputAndStatsOutputSameNewFileTwoSpellings) {
    TempDir dir;
    const std::string logPath = dir.write("app.log", kSampleLog);

    const auto startDir = std::filesystem::current_path();
    std::filesystem::current_path(dir.path());
    const auto res = runProgram(withMode(
        {logPath, "--stats", "unique_messages", "--output", "combined.txt", "--stats-output", "./combined.txt"}));
    std::filesystem::current_path(startDir);
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("cannot refer to the same file"), std::string::npos) << res.err;
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "combined.txt"));
    EXPECT_EQ(readFileBytes(logPath), kSampleLog);
}

TEST_P(CliOutputFileTest, RefusesDanglingLinksToTheSameNewFileInEitherDirection) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto target = (dir.path() / "result").string();
    const auto latest = (dir.path() / "latest").string();
    const auto chain = (dir.path() / "links" / "chain").string();
    std::filesystem::create_directory(dir.path() / "links");
    std::filesystem::create_symlink(target, latest);
    std::filesystem::create_symlink("../next", chain);
    std::filesystem::create_symlink("./result", dir.path() / "next");

    const auto check = [&](std::vector<std::string> args) {
        SCOPED_TRACE(::testing::PrintToString(args));
        args.insert(args.end(), {log, "--stats", "count_by_level", "--count"});
        const auto res = runProgram(withMode(args));
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_NE(res.err.find("cannot refer to the same file"), std::string::npos) << res.err;
        EXPECT_FALSE(std::filesystem::exists(target));
    };
    check({"--output", target, "--stats-output", latest});
    check({"--output", latest, "--stats-output", target});
    check({"--output", target, "--stats-output", chain});
    const nlohmann::json config = {{"exportSettings", {{"outputPath", chain}}}};
    check({"--config", dir.write("config.json", config.dump()), "--stats-output", latest});
}

TEST_P(CliOutputFileTest, RefusesSymlinkLoopBeforeCreatingOtherOutput) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto output = (dir.path() / "result").string();
    const auto link = (dir.path() / "loop").string();
    std::filesystem::create_symlink("./loop", link);
    const auto res = runProgram(withMode({log, "--output", output, "--stats", "count_by_level",
                                          "--stats-output", link}));
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find(link), std::string::npos) << res.err;
    EXPECT_FALSE(std::filesystem::exists(output));
}

TEST_P(CliOutputFileTest, DistinctNewTargetsWorkAndHardLinkedOutputsConflict) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto output = (dir.path() / "result").string();
    const auto stats = (dir.path() / "stats").string();
    const auto alias = (dir.path() / "alias").string();
    std::filesystem::create_symlink("report.json", stats);
    std::vector<std::string> args{log, "--count", "--stats", "count_by_level", "--output", output, "--stats-output", stats};
    const auto res = runProgram(withMode(args));
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(readFileBytes(output), "2\n");
    EXPECT_EQ(nlohmann::json::parse(readFileBytes(stats)).at("total_entries"), 2);

    std::filesystem::create_hard_link(output, alias);
    args.back() = alias;
    const auto failed = runProgram(withMode(args));
    EXPECT_EQ(failed.exitCode, 1);
    EXPECT_NE(failed.err.find("cannot refer to the same file"), std::string::npos) << failed.err;
    EXPECT_EQ(readFileBytes(output), "2\n");
}

TEST_P(CliOutputFileTest, WritesNewFilesFromAPipe) {
    TempDir dir;
    const auto output = (dir.path() / "result").string();
    const auto stats = (dir.path() / "stats").string();
    ProgramOptions opts;
    opts.input = kSampleLog;
    const auto res = runProgram(withMode({"/dev/stdin", "--count", "--stats", "count_by_level", "--output", output,
                                          "--stats-output", stats}), opts);
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(readFileBytes(output), "2\n");
    EXPECT_EQ(nlohmann::json::parse(readFileBytes(stats)).at("total_entries"), 2);
}

TEST_P(CliOutputFileTest, RefusesOutputEqualToStdinRedirectedFile) {
    TempDir dir;
    const std::string logPath = dir.write("app.log", kSampleLog);

    ProgramOptions opts;
    opts.stdinFile = logPath;
    const auto res = runProgram(withMode({"-", "--output", logPath}), opts);
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("--output cannot overwrite standard input"), std::string::npos) << res.err;
    EXPECT_EQ(readFileBytes(logPath), kSampleLog);

    const auto stats = runProgram(withMode({"-", "--stats", "count_by_level", "--stats-output", logPath}), opts);
    EXPECT_EQ(stats.exitCode, 1) << stats.err;
    EXPECT_NE(stats.err.find("--stats-output cannot overwrite standard input"), std::string::npos) << stats.err;
    EXPECT_EQ(readFileBytes(logPath), kSampleLog);
}

pid_t startBatchWithStatistics(const std::string& log, int out, const char* statsPath) {
    const auto pid = ::fork();
    if (pid != 0) return pid;
    run_program_detail::redirectStdFd(out, STDOUT_FILENO);
    run_program_detail::redirectStdFd(out, STDERR_FILENO);
    ::signal(SIGPIPE, SIG_DFL);
    ::alarm(30);
    ::setenv("TZ", "UTC0", 1);
    ::execl(LOGANALYZER_PROGRAM, LOGANALYZER_PROGRAM, log.c_str(), "--stats", "count_by_level",
            statsPath ? "--stats-output" : nullptr, statsPath, nullptr);
    ::_exit(127);
}

TEST(CliBatchOutputTest, StatisticsSurviveAReaderClosingAfterOneRow) {
    TempDir dir;
    const std::string row = "2026-01-01 10:00:00 INFO: " + std::string(100, 'x') + "\n";
    std::string lines;
    for (int i = 0; i < 10000; ++i) lines += row;
    const auto log = dir.write("app.log", lines);
    const auto stats = (dir.path() / "stats.json").string();

    run_program_detail::ScopedFd reader, writer;
    run_program_detail::makePipe(reader, writer);
    const auto pid = startBatchWithStatistics(log, writer.get(), stats.c_str());
    ASSERT_GE(pid, 0);
    writer.close();
    std::string first;
    char ch;
    while (::read(reader.get(), &ch, 1) == 1) {
        first += ch;
        if (ch == '\n') break;
    }
    reader.close();
    int status = 0;
    ASSERT_EQ(::waitpid(pid, &status, 0), pid);
    EXPECT_EQ(first, row);
    EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGPIPE);
    ASSERT_TRUE(std::filesystem::exists(stats));
    const auto report = nlohmann::json::parse(readFileBytes(stats));
    EXPECT_EQ(report.at("total_entries"), 10000);
    EXPECT_EQ(report.at("counts").at("INFO"), 10000);
}

TEST(CliBatchOutputTest, TheReportPrecedesTheRows) {
    TempDir dir;
    const std::string row = "2026-01-01 10:00:00 INFO: ready\n";
    const auto log = dir.write("app.log", row);
    const std::string report = R"({"counts":{"INFO":1},"name":"log_level_count","total_entries":1})" "\n";
    // One FIFO preserves write order and exposes duplicate reports that a file reopen would erase.
    const auto fifo = dir.path() / "combined";
    ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
    run_program_detail::ScopedFd pipe(::open(fifo.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC));
    ASSERT_TRUE(pipe.valid());
    for (bool toFile : {true, false}) {
        const auto pid = startBatchWithStatistics(log, pipe.get(), toFile ? fifo.c_str() : nullptr);
        ASSERT_GE(pid, 0);
        int status = 0;
        ASSERT_EQ(::waitpid(pid, &status, 0), pid);
        std::string combined;
        run_program_detail::drainPipe(pipe, combined);
        EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << combined;
        EXPECT_EQ(combined, (toFile ? "" : "\n--- Statistics ---\n") + report + row);
    }
}

TEST_P(CliOutputFileTest, OpenAndWriteFailuresSetAnErrorStatus) {
    TempDir dir;
    const auto path = (dir.path() / "counts.json").string();
    std::filesystem::create_symlink("missing/report", dir.path() / "alias");
    std::filesystem::create_symlink("loop", dir.path() / "loop");
    std::vector<const char*> names{"", "missing/report", "missing/../report", "alias", "loop"};
    // macOS makes no socket with mknod.
    if (::mknod((dir.path() / "socket").c_str(), S_IFSOCK | 0600, 0) == 0) names.push_back("socket");
    for (const auto* name : names) {
        const auto unusable = (dir.path() / name).string();
        const auto open = runProgram(withMode({"-", "--stats", "count_by_level", "--stats-output", unusable}),
                                     {.input = kSampleLog});
        EXPECT_EQ(open.exitCode, 1);
        EXPECT_EQ(open.out, ""); // A stream would print its rows and then lose the report.
        EXPECT_EQ(open.err, "Error: Could not open stats output file: " + unusable + "\n");
        const auto rows = runProgram(withMode({"-", "--output", unusable}), {.input = "broken line\n"});
        EXPECT_EQ(rows.exitCode, 1);
        EXPECT_EQ(rows.err, "Error: Could not open output file: " + unusable + "\n"); // No warning: the line has not been read.
        EXPECT_EQ(runProgram(withMode({"-", "--stats-output", unusable}), {.input = kSampleLog}).exitCode, 0); // No report, no file
    }

    const auto write = runProgram(withMode({"-", "--stats", "count_by_level", "--stats-output", path}),
                                  {.input = kSampleLog, .failFileWrites = true});
    EXPECT_EQ(write.exitCode, 1) << write.err;
    EXPECT_EQ(write.out, GetParam() ? kSampleLog : "");
    EXPECT_NE(write.err.find("failed to write stats output"), std::string::npos) << write.err;
}

TEST_P(CliOutputFileTest, OnlyTheFolderOfANewFileHasToBeOpen) {
    using std::filesystem::perms;
    TempDir dir;
    const auto closed = dir.path() / "closed", open = closed / "open";
    std::filesystem::create_directories(open);
    std::filesystem::create_symlink("rows", open / "alias");
    const auto run = [&](std::vector<std::string> args, const char* input = kSampleLog) {
        args.insert(args.begin(), "-");
        return runProgram(withMode(std::move(args)), {.input = input});
    };
    const auto before = std::filesystem::current_path();
    std::filesystem::current_path(open);
    std::filesystem::permissions(closed, perms::none);
    const auto conflict = run({"--output", "rows", "--stats", "count_by_level", "--stats-output", "./rows"});
    const auto written = run({"--output", "alias", "--stats", "count_by_level", "--stats-output", "./counts"});
    std::filesystem::permissions(".", perms::owner_read | perms::owner_exec);
    const auto refused = run({"--output", "new"}, "broken line\n");
    const auto printed = run({});
    std::filesystem::permissions(".", perms::owner_all);
    std::filesystem::permissions(closed, perms::owner_all);
    std::filesystem::current_path(before);

    EXPECT_EQ(conflict.exitCode, 1);
    EXPECT_EQ(conflict.err, "Error: --output and --stats-output cannot refer to the same file: ./rows\n");
    EXPECT_EQ(written.exitCode, 0) << written.err;
    EXPECT_EQ(readFileBytes(open / "rows"), kSampleLog);
    EXPECT_NE(readFileBytes(open / "counts"), "");
    if (::geteuid() != 0) {
        EXPECT_EQ(refused.exitCode, 1);
        EXPECT_EQ(refused.err, "Error: Could not open output file: new\n");
    }
    EXPECT_EQ(printed.exitCode, 0) << printed.err;
    EXPECT_EQ(printed.err, "");
    EXPECT_EQ(printed.out, kSampleLog);
}

TEST_P(CliOutputFileTest, FailedStderrWritesAffectStatisticsButNotWarnings) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto warning = dir.write("warning.log", std::string(kSampleLog) + "invalid line\n");
    const char* mode = GetParam() ? "--stream" : nullptr;
    run_program_detail::ScopedFd full(::open("/dev/full", O_WRONLY | O_CLOEXEC));
    for (bool closed : {true, false}) {
        if (!closed && !full.valid()) continue;
        for (bool stats : {false, true}) {
            SCOPED_TRACE(::testing::Message() << "closed=" << closed << " stats=" << stats);
            const auto count = dir.write("count", "");
            EXPECT_EXIT({
                const int in = ::open((stats ? log : warning).c_str(), O_RDONLY | O_CLOEXEC);
                const int out = ::open(count.c_str(), O_WRONLY | O_CLOEXEC);
                if (in < 0 || out < 0) ::_exit(126);
                run_program_detail::redirectStdFd(in, STDIN_FILENO);
                run_program_detail::redirectStdFd(out, STDOUT_FILENO);
                if (closed) ::close(STDERR_FILENO);
                else run_program_detail::redirectStdFd(full.get(), STDERR_FILENO);
                ::setenv("TZ", "UTC0", 1);
                if (stats) {
                    ::execl(LOGANALYZER_PROGRAM, LOGANALYZER_PROGRAM, "-", "--count", "--stats", "count_by_level", mode, nullptr);
                } else {
                    ::execl(LOGANALYZER_PROGRAM, LOGANALYZER_PROGRAM, "-", "--count", "--on-parse-error", "warn", mode, nullptr);
                }
                ::_exit(127);
            }, ::testing::ExitedWithCode(stats ? 1 : 0), "");
            EXPECT_EQ(readFileBytes(count), "2\n");
        }
    }
}

TEST(CliOutputFile, NamesOfClosedStandardStreamsAreErrors) {
    TempDir dir;
    const auto log = dir.write("app.log", "2026-01-01 10:00:00 INFO: one\n");
    const auto run = [](int closed, auto... arguments) {
        ::close(closed);
        ::execl(LOGANALYZER_PROGRAM, LOGANALYZER_PROGRAM, arguments..., nullptr);
        ::_exit(127);
    };
    EXPECT_EXIT(run(STDIN_FILENO, "-"), ::testing::ExitedWithCode(1), "not readable: stdin");
    EXPECT_EXIT(run(STDIN_FILENO, "/dev/stdin"), ::testing::ExitedWithCode(1), "/dev/stdin");
    EXPECT_EXIT(run(STDOUT_FILENO, log.c_str(), "--output", "/dev/stdout"), ::testing::ExitedWithCode(1), "/dev/stdout");
    EXPECT_EXIT(run(STDERR_FILENO, log.c_str(), "--output", "/dev/stderr"), ::testing::ExitedWithCode(1), "");
}

TEST_P(CliOutputFileTest, ClosedStderrKeepsMessagesOutOfTheOutputFile) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto warning = dir.write("warning.log", std::string(kSampleLog) + "invalid line\n");
    const char* mode = GetParam() ? "--stream" : nullptr;
    for (bool stats : {false, true}) {
        SCOPED_TRACE(stats ? "statistics" : "warning");
        const auto output = dir.write("out.log", "");
        EXPECT_EXIT({
            ::close(STDERR_FILENO);
            ::setenv("TZ", "UTC0", 1);
            if (stats) {
                ::execl(LOGANALYZER_PROGRAM, LOGANALYZER_PROGRAM, log.c_str(), "--output", output.c_str(), "--stats", "count_by_level", mode, nullptr);
            } else {
                ::execl(LOGANALYZER_PROGRAM, LOGANALYZER_PROGRAM, warning.c_str(), "--output", output.c_str(), mode, nullptr);
            }
            ::_exit(127);
        }, ::testing::ExitedWithCode(stats ? 1 : 0), "");
        EXPECT_EQ(readFileBytes(output), kSampleLog);
    }
}

TEST_P(CliOutputFileTest, RefusesStdoutAppendedToActiveStdin) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    expectAppend({"-", "--limit", "3"}, log, log, 1);
    EXPECT_EQ(readFileBytes(log), kSampleLog);
}

TEST_P(CliOutputFileTest, RefusesStdoutAppendedToAnyInputOrConfig) {
    TempDir dir;
    const auto first = dir.write("first.log", kSampleLog);
    const auto second = dir.write("second.log", kSampleLog);
    const auto alias = (dir.path() / "alias").string();
    std::filesystem::create_hard_link(second, alias);
    const auto config = dir.write("config.json", "{}");
    const std::vector<std::string> args{first, second, "--config", config, "--count"};
    expectAppend(args, "/dev/null", alias, 1);
    EXPECT_EQ(readFileBytes(second), kSampleLog);
    expectAppend(args, "/dev/null", config, 1);
    EXPECT_EQ(readFileBytes(config), "{}");
}

TEST_P(CliOutputFileTest, RefusesStdoutAppendedToActiveStatisticsFile) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto stats = dir.write("stats.json", kExistingContent);
    const auto config = dir.write("config.json", R"({"statisticConfigs":[{"type":"UNIQUE_MESSAGES"}]})");
    expectAppend({log, "--config", config, "--stats-output", stats, "--count"}, "/dev/null", stats, 1);
    EXPECT_EQ(readFileBytes(stats), kExistingContent);

    expectAppend({log, "--stats-output", stats, "--count"}, "/dev/null", stats, 0);
    EXPECT_EQ(readFileBytes(stats), std::string(kExistingContent) + "2\n");
}

TEST_P(CliOutputFileTest, HyphenAndTheNameOfStandardOutputKeepWhatIsThere) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto config = dir.write("config.json", R"({"exportSettings":{"outputPath":"-"}})");
    const std::string report = R"({"counts":{"First line":1,"Second line":1},"name":"unique_messages","total_unique_messages":2})" "\n";
    const std::vector<std::string> count{log, "--count", "--stats", "unique_messages", "--stats-output", "-"};
    EXPECT_EQ(runProgram(withMode({log, "--output", "-"})).out, kSampleLog);
    EXPECT_EQ(runProgram(withMode({log, "--config", config})).out, kSampleLog);
    EXPECT_EQ(runProgram(withMode(count)).out, GetParam() ? "2\n" + report : report + "2\n");
    // A file or folder with the name of a hyphen does not matter.
    std::filesystem::create_directory(dir.path() / "-");
    const auto startDir = std::filesystem::current_path();
    std::filesystem::current_path(dir.path());
    const auto piped = runProgram(withMode({"-", "--output", "-", "--stats", "unique_messages", "--stats-output", "-"}), {.input = kSampleLog});
    std::filesystem::current_path(startDir);
    EXPECT_EQ(piped.exitCode, 0) << piped.err;
    EXPECT_EQ(piped.out, GetParam() ? kSampleLog + report : report + kSampleLog) << piped.err;

    const auto output = dir.write("out.txt", kExistingContent);
    expectAppend({log, "--output", "/dev/stdout"}, "/dev/null", output, 0);
    EXPECT_EQ(readFileBytes(output), std::string(kExistingContent) + kSampleLog);

    const auto rows = (dir.path() / "rows.txt").string();
    const auto stats = dir.write("stats.json", kExistingContent);
    for (const char* name : {"-", "/dev/stdout"}) {
        expectAppend({log, "--output", rows, "--stats", "unique_messages", "--stats-output", name}, "/dev/null", stats, 0);
    }
    EXPECT_EQ(readFileBytes(rows), kSampleLog);
    EXPECT_EQ(readFileBytes(stats), kExistingContent + report + report);
    if (::access("/dev/full", W_OK) == 0) {
        expectAppend({log, "--output", rows, "--stats", "unique_messages", "--stats-output", "-"}, "/dev/null", "/dev/full", 1,
                     "failed to write stats output to standard output");
    }

    expectAppend({"-", "--output", "-"}, log, log, 1);
    for (const std::string input : {"-", log.c_str()}) {
        expectAppend({input, "--output", rows, "--stats", "unique_messages", "--stats-output", "-"}, log, log, 1);
        expectAppend({input, "--output", rows, "--stats-output", "-"}, log, log, 0); // No statistics, no report
    }
    EXPECT_EQ(readFileBytes(log), kSampleLog);
    expectAppend({log, "--config", config, "--output", rows, "--stats", "unique_messages", "--stats-output", "-"}, "/dev/null", config, 1);
}

TEST_P(CliOutputFileTest, AllowsSharedDevicesAndUnusedStandardStreams) {
    TempDir dir;
    const auto log = dir.write("app.log", kSampleLog);
    const auto output = dir.write("out.txt", "");
    expectAppend({"-", "--output", output}, log, log, 0);
    EXPECT_EQ(readFileBytes(log), kSampleLog);
    EXPECT_EQ(readFileBytes(output), kSampleLog);
    expectAppend({log, "--count"}, output, output, 0);
    EXPECT_EQ(readFileBytes(output), std::string(kSampleLog) + "2\n");
    expectAppend({"-", "--count", "--stats", "unique_messages", "--stats-output", "/dev/null"},
                 "/dev/null", "/dev/null", 0);
}

TEST_P(CliOutputFileTest, BadRegexPreservesExistingOutputFile) {
    TempDir dir;
    const std::string logPath = dir.write("app.log", kSampleLog);
    const std::string outPath = dir.write("old.txt", kExistingContent);

    for (const auto& [option, kind] : {std::pair{"--regex", "inclusion"}, std::pair{"--exclude-regex", "exclusion"}}) {
        SCOPED_TRACE(option);
        const auto res = runProgram(withMode({logPath, option, "[", "--output", outPath}));
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_TRUE(res.err.contains(std::string("Invalid regex pattern for ") + kind + " filter")) << res.err;
        EXPECT_EQ(readFileBytes(outPath), kExistingContent);
    }
}

TEST_P(CliOutputFileTest, BadExpressionPreservesExistingOutputFile) {
    TempDir dir;
    const std::string logPath = dir.write("app.log", kSampleLog);
    const std::string outPath = dir.write("old.txt", kExistingContent);

    const auto res = runProgram(withMode({logPath, "--expression", "(((", "--output", outPath}));
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("Invalid --expression"), std::string::npos) << res.err;
    EXPECT_EQ(readFileBytes(outPath), kExistingContent);
}

TEST_P(CliOutputFileTest, MissingInputPreservesExistingOutputFile) {
    TempDir dir;
    const std::string goodPath = dir.write("good.log", kSampleLog);
    const std::string missingPath = (dir.path() / "missing.log").string();
    const std::string outPath = dir.write("old.txt", kExistingContent);

    const auto res = runProgram(withMode({goodPath, missingPath, "--output", outPath}));
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_FALSE(res.err.empty());
    EXPECT_EQ(readFileBytes(outPath), kExistingContent);
}

TEST_P(CliOutputFileTest, DirectoryInputPreservesExistingOutputFile) {
    TempDir dir;
    const auto subDir = dir.path() / "subdir";
    std::filesystem::create_directory(subDir);
    const std::string outPath = dir.write("old.txt", kExistingContent);

    const auto res = runProgram(withMode({subDir.string(), "--output", outPath}));
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_FALSE(res.err.empty());
    EXPECT_EQ(readFileBytes(outPath), kExistingContent);
}

TEST_P(CliOutputFileTest, UnreadableInputPreservesExistingOutputFile) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root bypasses read permissions";
    TempDir dir;
    const auto pipe = (dir.path() / "pipe").string();
    ASSERT_EQ(::mkfifo(pipe.c_str(), 0200), 0);
    const auto file = dir.write("app.log", kSampleLog);
    ASSERT_EQ(::chmod(file.c_str(), 0200), 0);
    const auto output = dir.write("old.txt", kExistingContent);

    for (const auto& input : {pipe, file}) {
        const auto res = runProgram(withMode({input, "--output", output}),
                                    {.env = {"HOME=" + dir.path().string()}});
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.exitCode, 1) << res.err;
        EXPECT_TRUE(res.err.contains(input)) << res.err;
        EXPECT_EQ(readFileBytes(output), kExistingContent);
    }
}

TEST_P(CliOutputFileTest, SocketInputPreservesExistingOutputFile) {
    TempDir dir;
    const auto path = (dir.path() / "input.sock").string();
    if (::mknod(path.c_str(), S_IFSOCK | 0600, 0) != 0) GTEST_SKIP() << "Requires mknod for sockets";
    const auto log = dir.write("good.log", kSampleLog);
    const auto output = dir.write("old.txt", kExistingContent);
    const auto res = runProgram(withMode({log, path, "--output", output}), {.env = {"HOME=" + dir.path().string()}});
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1) << res.err;
    EXPECT_TRUE(res.err.contains(path)) << res.err;
    EXPECT_EQ(readFileBytes(output), kExistingContent);
}

TEST_P(CliOutputFileTest, NormalRunWritesSameBytesAsStdout) {
    TempDir dir;
    const std::string logPath = dir.write("app.log", kSampleLog);
    const std::string outPath = (dir.path() / "out.txt").string();

    const auto stdoutRes = runProgram(withMode({logPath}));
    ASSERT_FALSE(stdoutRes.timedOut);
    ASSERT_EQ(stdoutRes.exitCode, 0) << stdoutRes.err;

    // Colors for the terminal do not get into the file.
    const auto fileRes = runProgram(withMode({logPath, "--output", outPath}), {.terminalOutput = true});
    ASSERT_FALSE(fileRes.timedOut);
    ASSERT_EQ(fileRes.exitCode, 0) << fileRes.err;
    EXPECT_TRUE(fileRes.out.empty());
    EXPECT_EQ(readFileBytes(outPath), stdoutRes.out);
}

TEST_P(CliOutputFileTest, OnlyATerminalShowsControlsInMessagesAndRawLines) {
    TempDir dir;
    const std::string header = "2026-01-01 10:00:01 ERROR: ";
    const std::string message = "a \033[2Jb\177\a\n\tİstanbul, çığ\r\xc2\x80\xc2\x9b\xc2\x9f\xc2\xa0\x9b\xff\xc2";
    const std::string visible = "a ^[[2Jb^?^G\r\n\tİstanbul, çığ^M<U+0080><U+009B><U+009F>\xc2\xa0\x9b\xff\xef\xbf\xbd";
    const ProgramOptions opts{.input = header + message + "\n", .terminalOutput = true};
    auto args = withMode({"-", "--multiline-start-pattern", "^2026-", "--keyword", "\033[2J",
                          "--text-format", "{level}: {message}|{raw}"});
    const auto terminal = runProgram(args, opts);
    ASSERT_EQ(terminal.exitCode, 0) << terminal.err;
    EXPECT_EQ(terminal.out, "\033[31mERROR\033[0m: " + visible + "|" + header + visible + "\r\n");

    const auto expected = "ERROR: " + message + "|" + opts.input;
    const auto pipe = runProgram(args, {.input = opts.input});
    ASSERT_EQ(pipe.exitCode, 0) << pipe.err;
    EXPECT_EQ(pipe.out, expected);
    const auto path = (dir.path() / "rows").string();
    args.insert(args.end(), {"--output", path});
    const auto file = runProgram(args, opts);
    ASSERT_EQ(file.exitCode, 0) << file.err;
    EXPECT_EQ(readFileBytes(path), expected);
}

TEST_P(CliOutputFileTest, OnlyExplicitColorKeepsCompleteLogColors) {
    TempDir dir;
    const auto config = dir.write("color.json", R"({"exportSettings":{"useAnsiColors":true}})");
    const std::string colors = "\033[31ma\033[1;38;5;196mb\033[38:2::1:2:3mc\033[m";
    const std::string shown = "^[[31ma^[[1;38;5;196mb^[[38:2::1:2:3mc^[[m";
    const std::string input = "2026-01-01 10:00:00 INFO: " + colors + "\033[2J\033]0;x\a\033[?1m\xc2\x9b" "31m\033[31\n";
    const std::string otherCodes = "^[[2J^[]0;x^G^[[?1m<U+009B>31m^[[31\r\n";
    const auto check = [&](std::vector<std::string> args, bool keep, bool noColor = false) {
        SCOPED_TRACE(::testing::PrintToString(args));
        args.insert(args.end(), {"-", "--text-format", "{message}"});
        ProgramOptions opts{.input = input, .terminalOutput = true};
        if (noColor) opts.env = {"NO_COLOR=1"};
        const auto result = runProgram(withMode(args), opts);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, (keep ? colors : shown) + otherCodes);
    };
    check({}, false);
    check({}, false, true);
    check({"--color", "always"}, true);
    check({"--color", "always"}, true, true);
    check({"--config", config}, true);
    check({"--config", config, "--color", "auto"}, false);
    check({"--config", config, "--color", "never"}, false);

    const auto csv = runProgram(withMode({"-", "--format", "csv", "--csv-fields", "message", "--color", "always"}),
                                {.input = input, .terminalOutput = true});
    ASSERT_EQ(csv.exitCode, 0) << csv.err;
    EXPECT_EQ(csv.out, "MESSAGE\r\n" + colors + otherCodes);
}

TEST_P(CliOutputFileTest, TerminalEscapesLogFieldsAndKeepsUserFormatting) {
    const ProgramOptions opts{
        .input = R"({"time":0,"level":"INFO","msg":"a\r\bb","module":"m\u001f","host":"h\u009b","thread":"t\u0000",)"
                 R"("SOURCE_FILE":"s\u001b[2J","structuredData":"data\r","k\u0007":"v\u007f"})" "\n",
        .terminalOutput = true};
    const auto text = runProgram(withMode({"-", "--input-format", "json", "--text-format",
        "\033[1m{message}|{module}|{host}|{threadId}|{sourceFile}|{customFields}"}), opts);
    ASSERT_EQ(text.exitCode, 0) << text.err;
    EXPECT_EQ(text.out, "\033[1ma^M^Hb|m^_|h<U+009B>|t^@|s^[[2J|k^G:v^?\r\n");
    const auto args = withMode({"-", "--input-format", "json", "--format", "csv", "--csv-sep", "\037",
        "--csv-fields", "message as msg\a,structured_field,k\a as key"});
    const auto csv = runProgram(args, opts);
    ASSERT_EQ(csv.exitCode, 0) << csv.err;
    EXPECT_EQ(csv.out, "msg^G\037STRUCTURED_FIELD\037key\r\na^M^Hb\037data^M\037v^?\r\n");
    const auto pipe = runProgram(args, {.input = opts.input});
    ASSERT_EQ(pipe.exitCode, 0) << pipe.err;
    EXPECT_EQ(pipe.out, "msg\a\037STRUCTURED_FIELD\037key\n\"a\r\bb\"\037\"data\r\"\037v\177\n");
}

TEST(CliBatchOutputTest, TerminalShowsControlsInDiscoveredCsvHeadersAndXmlValues) {
    const ProgramOptions opts{
        .input = R"({"ID":9,"time":0,"level":"ERROR","msg":"a \u001b[2Jb","k\u001b":"v\u0007","x":"\u009b"})" "\n",
        .terminalOutput = true};
    const auto csv = runProgram({"-", "--input-format", "json", "--format", "csv"}, opts);
    ASSERT_EQ(csv.exitCode, 0) << csv.err;
    EXPECT_EQ(csv.out, "ID,TIMESTAMP,LEVEL,MESSAGE,k^[,x\r\n9,1970-01-01 00:00:00,ERROR,a ^[[2Jb,v^G,<U+009B>\r\n");
    const auto xml = runProgram({"-", "--input-format", "json", "--format", "xml"}, opts);
    ASSERT_EQ(xml.exitCode, 0) << xml.err;
    EXPECT_TRUE(xml.out.contains("<MESSAGE>a ^[[2Jb</MESSAGE>")) << xml.out;
    EXPECT_TRUE(xml.out.contains("<k_>v^G</k_>")) << xml.out;
    EXPECT_TRUE(xml.out.contains("<x>&lt;U+009B&gt;</x>")) << xml.out;
}

TEST_P(CliOutputFileTest, TerminalKeepsDistinctKeysWithTheSameVisibleSpelling) {
    const ProgramOptions opts{
        .input = R"({"ID":1,"time":0,"level":"INFO","msg":"a","k\u0007":"one","k^G":"two"})" "\n",
        .terminalOutput = true};
    const auto text = runProgram(withMode({"-", "--input-format", "json", "--text-format",
        "{custom.k\a}|{custom.k^G}|{customFields}"}), opts);
    ASSERT_EQ(text.exitCode, 0) << text.err;
    EXPECT_EQ(text.out, "one|two|k^G:one;k^G:two\r\n");
    if (!GetParam()) {
        const auto csv = runProgram({"-", "--input-format", "json", "--format", "csv"}, opts);
        ASSERT_EQ(csv.exitCode, 0) << csv.err;
        EXPECT_EQ(csv.out, "ID,TIMESTAMP,LEVEL,MESSAGE,k^G,k^G\r\n1,1970-01-01 00:00:00,INFO,a,one,two\r\n");
    }
}

TEST(CliBatchOutputTest, JsonFieldsChooseTheElementsOfXml) {
    const auto xml = runProgram({"-", "--format", "xml", "--json-fields", "message as text,level"},
        {.input = "2026-01-01 00:00:00 ERROR: refused\n"});
    ASSERT_EQ(xml.exitCode, 0) << xml.err;
    EXPECT_TRUE(xml.out.contains("  <entry>\n    <text>refused</text>\n    <LEVEL>ERROR</LEVEL>\n  </entry>\n")) << xml.out;
}

TEST(CliBatchOutputTest, TerminalXmlShowsControlsDecodedFromStructuredData) {
    TempDir dir;
    const auto config = dir.write("xml.json", R"({"exportSettings":{"format":"xml","fieldsToExport":[{"field":"structured_field"}]}})");
    const auto xml = runProgram({"-", "--input-format", "json", "--config", config, "--color", "always"},
        {.input = R"({"time":0,"level":"INFO","msg":"ok","structuredData":"{\"a\":[\"\\u001b[31m\\u009b\\u007f\"]}"})" "\n",
         .terminalOutput = true});
    ASSERT_EQ(xml.exitCode, 0) << xml.err;
    EXPECT_TRUE(xml.out.contains("<item>^[[31m&lt;U+009B&gt;^?</item>")) << xml.out;
}

TEST_P(CliOutputFileTest, TerminalUsesOriginalMessagesForDeduplicationStatisticsAndJson) {
    const ProgramOptions opts{.input = "2026-01-01 10:00:00 INFO: ^G\n2026-01-01 10:00:01 INFO: \a\n", .terminalOutput = true};
    auto args = withMode({"-", "--text-format", "{lineNumber}|{message}", "--dedup-field", "message", "--stats", "unique_messages"});
    if (!GetParam()) args.insert(args.end(), {"--sort-by", "message"});
    const auto text = runProgram(args, opts);
    ASSERT_EQ(text.exitCode, 0) << text.err;
    EXPECT_EQ(text.out, GetParam() ? "1|^G\r\n2|^G\r\n" : "2|^G\r\n1|^G\r\n");
    EXPECT_EQ(text.err, "\n--- Statistics ---\n"
        R"({"counts":{"\u0007":1,"^G":1},"name":"unique_messages","total_unique_messages":2})" "\n");
    for (const char* format : {"json", "ndjson"}) {
        const auto result = runProgram(withMode({"-", "--format", format, "--json-fields", "message"}), opts);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.out.contains(R"({"MESSAGE":"\u0007"})")) << result.out;
    }
}

TEST_P(CliOutputFileTest, OnlyTerminalJsonAndNdjsonEscapeDelAndC1Controls) {
    const std::string input = R"({"time":0,"level":"INFO","msg":"İ\u007f\u0080\u009b\u009f\u00a0","k\u009b":"\u007f"})" "\n";
    for (const char* format : {"json", "ndjson"}) {
        SCOPED_TRACE(format);
        const auto args = withMode({"-", "--input-format", "json", "--format", format, "--color", "always"});
        const auto terminal = runProgram(args, {.input = input, .terminalOutput = true});
        ASSERT_EQ(terminal.exitCode, 0) << terminal.err;
        EXPECT_TRUE(terminal.out.contains(R"(İ\u007f\u0080\u009b\u009f)" "\xc2\xa0")) << terminal.out;
        EXPECT_TRUE(terminal.out.contains(R"("k\u009b":"\u007f")")) << terminal.out;

        const auto pipe = runProgram(args, {.input = input});
        ASSERT_EQ(pipe.exitCode, 0) << pipe.err;
        EXPECT_TRUE(pipe.out.contains("İ\177\xc2\x80\xc2\x9b\xc2\x9f\xc2\xa0")) << pipe.out;
        EXPECT_TRUE(pipe.out.contains("\"k\xc2\x9b\":\"\177\"")) << pipe.out;
        EXPECT_EQ(nlohmann::json::parse(terminal.out), nlohmann::json::parse(pipe.out));
    }
}

TEST_P(CliOutputFileTest, StatisticsEscapeControlsOnlyOnTheirOwnTerminal) {
    const std::string input = "2026-01-01 10:00:00 INFO: a\177\xc2\x9b\n";
    const std::string shown = R"({"counts":{"a\u007f\u009b":1},"name":"unique_messages","total_unique_messages":1})" "\r\n";
    const std::string raw = R"({"counts":{"a)" "\177\xc2\x9b" R"(":1},"name":"unique_messages","total_unique_messages":1})" "\n";
    auto args = withMode({"-", "--count", "--stats", "unique_messages"});
    if (GetParam()) args.insert(args.end(), {"--stats-interval", "1"});
    const auto terminal = runProgram(args, {.input = input, .terminalErrors = true});
    ASSERT_EQ(terminal.exitCode, 0) << terminal.err;
    EXPECT_EQ(terminal.err, (GetParam() ? shown : "") + "\r\n--- Statistics ---\r\n" + shown);
    const auto pipe = runProgram(args, {.input = input, .terminalOutput = true});
    ASSERT_EQ(pipe.exitCode, 0) << pipe.err;
    EXPECT_EQ(pipe.err, (GetParam() ? raw : "") + "\n--- Statistics ---\n" + raw);

    TempDir dir;
    args.insert(args.end(), {"--output", (dir.path() / "count").string(), "--stats-output", "-"});
    const auto out = runProgram(args, {.input = input, .terminalOutput = true});
    ASSERT_EQ(out.exitCode, 0) << out.err;
    EXPECT_EQ(out.out, shown);
    args.back() = (dir.path() / "report").string();
    const auto file = runProgram(args, {.input = input, .terminalOutput = true, .terminalErrors = true});
    ASSERT_EQ(file.exitCode, 0) << file.err;
    EXPECT_EQ(readFileBytes(args.back()), raw);
}

TEST_P(CliOutputFileTest, MessagesShowControlsOnlyOnATerminal) {
    TempDir dir;
    const auto path = dir.write("bad\033[2J\xc2\x9b.log", "bad\033\xc2\x9b\n");
    const auto config = dir.write("filter.json", R"({"rootFilterExpression":{"condition":{
        "field":"n","op":"GREATER_THAN","value_type":"INT","value":"0"}}})");
    const std::string input = R"({"time":0,"level":"INFO","lvl\u0007":{},"msg":"x","SOURCE_FILE":"s\u001b[2J","n":"x\u009b"})" "\n";
    const auto messages = [&](bool terminal) {
        std::vector<std::string> texts;
        for (auto args : {std::vector<std::string>{path, "--color", "always"},
                          {"-", "--input-format", "json", "--config", config, "--field-map", "lvl\a=level"},
                          {"-", "--input-format", "json", "--dedup-field", "no\a"}}) {
            const auto result = runProgram(withMode(args), {.input = input, .terminalErrors = terminal});
            EXPECT_EQ(result.exitCode, 0);
            texts.push_back(result.err);
        }
        return texts;
    };
    const auto shown = messages(true);
    EXPECT_TRUE(shown[0].contains("bad^[[2J<U+009B>.log: Line does not match log pattern: bad\\x1b<U+009B>\r\n")) << shown[0];
    EXPECT_TRUE(shown[1].contains("Invalid 'lvl^G' field type\r\n")) << shown[1];
    EXPECT_TRUE(shown[1].contains(" in s^[[2J: ")) << shown[1];
    EXPECT_TRUE(shown[1].contains(": x<U+009B>\r\n")) << shown[1];
    EXPECT_TRUE(shown[2].contains("'no^G'")) << shown[2];
    const auto raw = messages(false);
    EXPECT_TRUE(raw[0].contains("bad\033[2J\xc2\x9b.log: Line does not match log pattern: bad\\x1b\xc2\x9b\n")) << raw[0];
    EXPECT_TRUE(raw[1].contains("Invalid 'lvl\a' field type\n")) << raw[1];
    EXPECT_TRUE(raw[2].contains("'no\a'")) << raw[2];
}

TEST_P(CliOutputFileTest, TerminalKeepsColorsOfATimeFormatAndSplitsNoControl) {
    const auto result = runProgram(withMode({"-", "--input-format", "text", "--text-format", "{timestamp:\033[32m%H:%M\033[0m} {custom.a}{custom.b}"}),
                                   {.input = "2026-01-01 10:00:00 INFO: a=\xc2 b=\x9b" "2J\n", .terminalOutput = true});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, "\033[32m10:00\033[0m \xef\xbf\xbd\x9b" "2J\r\n");
}

TEST_P(CliOutputFileTest, RunWithoutMatchesCreatesEmptyFile) {
    TempDir dir;
    const std::string logPath = dir.write("app.log", kSampleLog);
    const std::string outPath = (dir.path() / "empty.txt").string();

    const auto res = runProgram(withMode({logPath, "--level", "FATAL", "--output", outPath}));
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;
    ASSERT_TRUE(std::filesystem::exists(outPath));
    EXPECT_TRUE(readFileBytes(outPath).empty());
}

TEST(CliStreamFileTest, PreparesOutputBeforeTheFirstLine) {
    TempDir dir;
    const auto pipe = (dir.path() / "input").string();
    ASSERT_EQ(::mkfifo(pipe.c_str(), 0600), 0);
    const std::string line = "2026-01-01 10:00:00 INFO: ready\n";
    const auto check = [&](std::vector<std::string> args, const std::string& initial, const std::string& final) {
        SCOPED_TRACE(::testing::PrintToString(args));
        const auto output = dir.write("result", "old results\n");
        args.insert(args.end(), {pipe, "--stream", "--output", output});
        std::string before;
        std::thread writer([&] {
            // Opening the FIFO waits until the reader is ready for its first line.
            std::ofstream input(pipe);
            before = readFileBytes(output);
            input << line;
        });
        const auto res = runProgram(args);
        const int release = ::open(pipe.c_str(), O_RDONLY | O_NONBLOCK);
        writer.join();
        ::close(release);
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(before, initial);
        EXPECT_EQ(readFileBytes(output), final);
    };
    check({}, "", line);
    check({"--format", "csv", "--csv-fields", "level as Severity,message", "--csv-sep", "|"},
          "Severity|MESSAGE\n", "Severity|MESSAGE\nINFO|ready\n");
    check({"--format", "csv", "--count"}, "", "1\n");
}

TEST_P(CliOutputFileTest, BothOutputsMayNameOneDevice) {
    TempDir dir;
    const std::string logPath = dir.write("app.log", kSampleLog);

    const auto res = runProgram(withMode(
        {logPath, "--stats", "unique_messages", "--output", "/dev/null", "--stats-output", "/dev/null"}));
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 0) << res.err;
}

TEST_P(CliOutputFileTest, UnopenableOutputDoesNotCreateStatistics) {
    TempDir dir;
    const auto logPath = dir.write("app.log", kSampleLog);
    const auto output = (dir.path() / "missing" / "out.txt").string();
    const auto stats = (dir.path() / "stats.json").string();

    auto args = withMode({logPath, "--output", output, "--stats", "count_by_level", "--stats-output", stats});
    if (GetParam()) args.insert(args.end(), {"--stats-interval", "1"});
    for (const bool count : {false, true}) {
        SCOPED_TRACE(count);
        if (count) args.push_back("--count");
        const auto res = runProgram(args);
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_EQ(res.err, "Error: Could not open output file: " + output + "\n");
        EXPECT_FALSE(std::filesystem::exists(stats));
    }
}

TEST_P(CliOutputFileTest, FailedOutputWriteLeavesStatisticsUntouched) {
    if (::access("/dev/full", W_OK) != 0) GTEST_SKIP() << "Requires /dev/full";
    TempDir dir;
    const auto logPath = dir.write("app.log", kSampleLog);
    const auto stats = (dir.path() / "stats.json").string();
    auto args = withMode({logPath, "--output", "/dev/full", "--stats", "count_by_level", "--stats-output", stats});

    auto entryArgs = args;
    if (GetParam()) entryArgs.insert(entryArgs.end(), {"--stats-interval", "1"});
    const auto entries = runProgram(entryArgs);
    EXPECT_EQ(entries.exitCode, 1);
    EXPECT_EQ(entries.err, "Error: failed to write output to /dev/full\n");
    EXPECT_FALSE(std::filesystem::exists(stats));

    dir.write("stats.json", kExistingContent);
    args.emplace_back("--count");
    const auto count = runProgram(args);
    EXPECT_EQ(count.exitCode, 1);
    EXPECT_EQ(count.err, "Error: failed to write output to /dev/full\n");
    EXPECT_EQ(readFileBytes(stats), kExistingContent);
}

TEST_P(CliOutputFileTest, ReadsNamedPipe) {
    TempDir dir;
    const std::string pipePath = (dir.path() / "pipe").string();
    const std::string outPath = (dir.path() / "out.txt").string();
    ASSERT_EQ(::mkfifo(pipePath.c_str(), 0600), 0);
    // Opening one end waits for the other one.
    std::thread writer([&] { std::ofstream(pipePath) << kSampleLog; });

    ProgramOptions opts;
    opts.limit = std::chrono::seconds(10);
    const auto res = runProgram(withMode({pipePath, "--output", outPath}), opts);
    const int release = ::open(pipePath.c_str(), O_RDONLY | O_NONBLOCK); // In case the program never opened the pipe.
    writer.join();
    ::close(release);

    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(readFileBytes(outPath), kSampleLog);
}

INSTANTIATE_TEST_SUITE_P(
    BatchAndStream,
    CliOutputFileTest,
    ::testing::Values(false, true),
    [](const ::testing::TestParamInfo<bool>& info) {
        return info.param ? "Stream" : "Batch";
    });

} // namespace
