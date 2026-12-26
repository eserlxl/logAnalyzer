// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"
#include "analyzer/core.h"

#include <gtest/gtest.h>
#include <pty.h>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <vector>

namespace {

ProgramResult runProgramWithPtyStdin(const std::vector<std::string>& args) {
    using namespace run_program_detail;

    int masterFd = -1;
    int slaveFd = -1;
    if (::openpty(&masterFd, &slaveFd, nullptr, nullptr, nullptr) != 0) {
        throw std::runtime_error("openpty failed: " + std::string(std::strerror(errno)));
    }
    ScopedFd master(masterFd);
    ScopedFd slave(slaveFd);
    setCloexec(master.get());
    setCloexec(slave.get());

    ScopedFd outRead, outWrite;
    ScopedFd errRead, errWrite;
    makePipe(outRead, outWrite);
    makePipe(errRead, errWrite);

    std::vector<std::string> argvStorage;
    argvStorage.emplace_back(LOGANALYZER_PROGRAM);
    for (const auto& arg : args) {
        argvStorage.push_back(arg);
    }
    std::vector<char*> argv;
    for (auto& s : argvStorage) {
        argv.push_back(s.data());
    }
    argv.push_back(nullptr);

    std::vector<std::string> envStorage = buildEnvironment({});
    std::vector<char*> envp;
    for (auto& s : envStorage) {
        envp.push_back(s.data());
    }
    envp.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        throw std::runtime_error("fork failed: " + std::string(std::strerror(errno)));
    }
    if (pid == 0) {
        ::setpgid(0, 0);
        redirectStdFd(slave.get(), STDIN_FILENO);
        redirectStdFd(outWrite.get(), STDOUT_FILENO);
        redirectStdFd(errWrite.get(), STDERR_FILENO);
        ::execve(argvStorage[0].c_str(), argv.data(), envp.data());
        ::_exit(127);
    }

    ::setpgid(pid, pid);
    slave.close();
    outWrite.close();
    errWrite.close();
    setNonblock(outRead.get());
    setNonblock(errRead.get());

    ProgramResult result;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (outRead.valid() || errRead.valid()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            ::kill(-pid, SIGKILL);
            result.timedOut = true;
            break;
        }
        struct pollfd fds[2];
        nfds_t nfds = 0;
        int outIdx = -1;
        int errIdx = -1;
        if (outRead.valid()) {
            outIdx = static_cast<int>(nfds);
            fds[nfds++] = {outRead.get(), POLLIN, 0};
        }
        if (errRead.valid()) {
            errIdx = static_cast<int>(nfds);
            fds[nfds++] = {errRead.get(), POLLIN, 0};
        }
        const int ready = ::poll(fds, nfds, 100);
        if (ready < 0 && errno != EINTR) {
            break;
        }
        if (outIdx >= 0 && (fds[outIdx].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            drainPipe(outRead, result.out);
        }
        if (errIdx >= 0 && (fds[errIdx].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            drainPipe(errRead, result.err);
        }
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!result.timedOut && WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    }
    return result;
}

class FailingStreambuf : public std::streambuf {
public:
    explicit FailingStreambuf(std::string prefix) : data_(std::move(prefix)) {
        setg(data_.data(), data_.data(), data_.data() + data_.size());
    }

protected:
    int_type underflow() override {
        if (gptr() < egptr()) {
            return traits_type::to_int_type(*gptr());
        }
        throw std::runtime_error("simulated read error");
    }

private:
    std::string data_;
};

TEST(CliInputTest, PipedStdinMatchesFileInBatchAndStreamModes) {
    TempDir dir;
    const std::string content =
        "2026-01-01 10:00:00 INFO: alpha\n"
        "2026-01-01 10:00:01 ERROR: beta\n"
        "2026-01-01 10:00:02 WARNING: gamma\n";
    const auto logPath = dir.write("app.log", content);

    for (const bool stream : {false, true}) {
        std::vector<std::string> fileArgs{logPath};
        if (stream) fileArgs.emplace_back("--stream");
        const auto fileRes = runProgram(fileArgs);
        ASSERT_FALSE(fileRes.timedOut);
        ASSERT_EQ(fileRes.exitCode, 0) << fileRes.err;

        const std::vector<std::vector<std::string>> stdinVariants{
            {"-"},
            {"--stdin"},
            {},
        };
        for (auto args : stdinVariants) {
            if (stream) args.emplace_back("--stream");
            const auto piped = runProgram(args, {.input = content});
            ASSERT_FALSE(piped.timedOut);
            ASSERT_EQ(piped.exitCode, 0) << piped.err;
            EXPECT_EQ(piped.out, fileRes.out);
            EXPECT_EQ(piped.err, fileRes.err);
        }
    }
}

TEST(CliInputTest, BracketedNamesSelectLiteralFiles) {
    TempDir dir;
    dir.write("app", "2026-01-01 10:00:00 INFO: wrong file\n");
    dir.write("[app]", "2026-01-01 10:00:01 INFO: literal\n");
    dir.write("[one,two]", "2026-01-01 10:00:02 INFO: comma\n");

    const auto startDir = std::filesystem::current_path();
    std::filesystem::current_path(dir.path());
    const auto result = runProgram({"[app]", "--text-format", "{sourceFile} {message}", "--", "[one,two]"});
    std::filesystem::current_path(startDir);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, "[app] literal\n[one,two] comma\n");
}

TEST(CliInputTest, RepeatableOptionsLeaveFollowingFilesForInput) {
    TempDir dir;
    const auto log = dir.write("app.log",
        "2026-01-01 10:00:00 ERROR: timeout\n"
        "2026-01-01 10:00:01 INFO: ready\n");
    const std::string both = "ERROR timeout\nINFO ready\n";
    const struct {
        std::string option, first, second, singleOutput, repeatedOutput;
        std::string format = "text";
    } cases[] = {
        {"--level", "ERROR", "INFO", "ERROR timeout\n", both},
        {"--keyword", "timeout", "ready", "ERROR timeout\n", both},
        {"--regex", "^time", "^ready", "ERROR timeout\n", both},
        {"--exclude-keyword", "timeout", "ready", "INFO ready\n", ""},
        {"--exclude-regex", "^time", "^ready", "INFO ready\n", ""},
        {"--field-map", "3=message", "2=level", "UNKNOWN timeout\nUNKNOWN ready\n", both},
        {"--csv-fields", "level", "message", "LEVEL\nERROR\nINFO\n", "LEVEL,MESSAGE\nERROR,timeout\nINFO,ready\n", "csv"},
        {"--json-fields", "level", "message", "{\"LEVEL\":\"ERROR\"}\n{\"LEVEL\":\"INFO\"}\n",
         "{\"LEVEL\":\"ERROR\",\"MESSAGE\":\"timeout\"}\n{\"LEVEL\":\"INFO\",\"MESSAGE\":\"ready\"}\n", "ndjson"},
        {"--stats", "count_by_level", "unique_messages", both, both},
        {"--map-level", "ERROR=FATAL", "INFO=DEBUG", "FATAL timeout\nINFO ready\n", "FATAL timeout\nDEBUG ready\n"},
    };

    for (const auto& [option, first, second, singleOutput, repeatedOutput, format] : cases) {
        SCOPED_TRACE(option);
        const auto check = [&](std::vector<std::string> args, bool repeated = false) {
            SCOPED_TRACE(::testing::PrintToString(args));
            args.insert(args.end(), {"--logic", "OR", "--text-format", "{level} {message}", "--format", format});
            const auto result = runProgram(args);
            EXPECT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, repeated ? repeatedOutput : singleOutput);
            if (option == "--stats") {
                EXPECT_NE(result.err.find("log_level_count"), std::string::npos);
                EXPECT_EQ(result.err.contains("unique_messages"), repeated);
            }
        };
        check({option, first, log});
        check({option + "=" + first, log});
        check({log, option, first});
        check({option, first, option + "=" + second, log}, true);
    }
}

TEST(CliInputTest, DirectoryInputFailsWithMessageNamingDirectory) {
    TempDir dir;
    const std::string dirPath = dir.path().string();

    for (const bool stream : {false, true}) {
        std::vector<std::string> args{dirPath};
        if (stream) args.emplace_back("--stream");
        const auto res = runProgram(args);
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_NE(res.err.find(dirPath), std::string::npos) << res.err;
    }

    LogAnalyzer analyzer;
    const auto loadRes = analyzer.loadAndReplace(dirPath, ParserErrorAction::Warn);
    ASSERT_FALSE(loadRes.has_value());
    EXPECT_EQ(loadRes.error().code, Code::FileNotReadable);

    const auto appendRes = analyzer.append(dirPath, ParserErrorAction::Warn);
    ASSERT_FALSE(appendRes.has_value());
    EXPECT_EQ(appendRes.error().code, Code::FileNotReadable);

    const auto streamRes = analyzer.analyzeStream({dirPath}, [](const LogEntry&) { return true; }, ParserErrorAction::Warn);
    ASSERT_FALSE(streamRes.has_value());
    EXPECT_EQ(streamRes.error().code, Code::FileNotReadable);
}

TEST(CliInputTest, TerminalWithoutFilesStopsWithUsageError) {
    const auto res = runProgramWithPtyStdin({});
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("No input files provided"), std::string::npos) << res.err;
    EXPECT_NE(res.err.find("or pipe data into the program"), std::string::npos) << res.err;
}

TEST(CliInputTest, MappedSourceGroupOnStdinIsPreservedInStreamMode) {
    const std::string content =
        "auth.log INFO first line\n"
        "db.log ERROR second line\n";
    const std::vector<std::string> baseArgs{
        "-",
        "--pattern", R"(^(\S+) (\w+) (.*)$)",
        "--field-map", "1=source_file",
        "--field-map", "2=level",
        "--field-map", "3=message",
        "--text-format", "{sourceFile} {level} {message}",
    };

    // Single-line stream mode
    auto streamArgs = baseArgs;
    streamArgs.emplace_back("--stream");
    const auto streamRes = runProgram(streamArgs, {.input = content});
    ASSERT_FALSE(streamRes.timedOut);
    ASSERT_EQ(streamRes.exitCode, 0) << streamRes.err;
    EXPECT_EQ(streamRes.out, "auth.log INFO first line\ndb.log ERROR second line\n");

    // Buffered / multiline flushRemaining path in stream mode
    auto multiArgs = streamArgs;
    multiArgs.insert(multiArgs.end(), {"--multiline-start-pattern", R"(^\S+ )"});
    const auto multiRes = runProgram(multiArgs, {.input = content});
    ASSERT_FALSE(multiRes.timedOut);
    ASSERT_EQ(multiRes.exitCode, 0) << multiRes.err;
    EXPECT_EQ(multiRes.out, "auth.log INFO first line\ndb.log ERROR second line\n");

    // Batch mode on stdin
    const auto batchRes = runProgram(baseArgs, {.input = content});
    ASSERT_FALSE(batchRes.timedOut);
    ASSERT_EQ(batchRes.exitCode, 0) << batchRes.err;
    EXPECT_EQ(batchRes.out, "auth.log INFO first line\ndb.log ERROR second line\n");
}

TEST(CliInputTest, UnreadableStdinIsAnErrorAndLeavesTheOutputAlone) {
    TempDir dir;
    const std::string output = dir.write("kept.txt", "keep me\n");
    // A directory can be opened, but every read from it fails.
    for (const std::vector<std::string>& mode : {std::vector<std::string>{}, {"-"}, {"-", "--stream"}}) {
        auto args = mode;
        args.insert(args.end(), {"--output", output});
        const auto result = runProgram(args, {.stdinFile = dir.path().string()});
        ASSERT_FALSE(result.timedOut);
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_NE(result.err.find("stdin"), std::string::npos) << result.err;
        std::string kept;
        std::getline(std::ifstream(output), kept, '\0');
        EXPECT_EQ(kept, "keep me\n");
    }
}

TEST(CliInputTest, LoaderMissingFileReturnsFileNotFoundAndReadErrorReturnsFileNotReadable) {
    TempDir dir;
    const std::string missing = (dir.path() / "does-not-exist.log").string();
    LogAnalyzer analyzer;

    const auto loadRes = analyzer.load(missing, ParserErrorAction::Warn);
    ASSERT_FALSE(loadRes.has_value());
    EXPECT_EQ(loadRes.error().code, Code::FileNotFound);

    const auto appendRes = analyzer.append(missing, ParserErrorAction::Warn);
    ASSERT_FALSE(appendRes.has_value());
    EXPECT_EQ(appendRes.error().code, Code::FileNotFound);

    FailingStreambuf failingBuf("2026-01-01 10:00:00 INFO: ok\n");
    std::istream badStream(&failingBuf);
    const auto streamInRes = analyzer.streamIn(badStream, "broken.log", ParserErrorAction::Warn);
    ASSERT_FALSE(streamInRes.has_value());
    EXPECT_EQ(streamInRes.error().code, Code::FileNotReadable);

    FailingStreambuf failingBuf2("2026-01-01 10:00:00 INFO: ok\n");
    std::istream badStream2(&failingBuf2);
    auto [parsed, report] = analyzer.parseAndReport(badStream2, "broken.log", ParserErrorAction::Warn);
    EXPECT_EQ(report.status, ParseError::FILE_ERROR);
    ASSERT_FALSE(report.parseErrors.empty());

    // The valid prefix of a failed replacement must not displace the previous entries.
    LogEntry saved;
    saved.message = "saved";
    analyzer.replaceEntries({saved});
    FailingStreambuf partial("2026-01-01 10:00:00 INFO: partial\n");
    const auto savedState = std::cin.rdstate();
    auto* original = std::cin.rdbuf(&partial);
    const auto replacement = analyzer.loadAndReplace("-", ParserErrorAction::Warn);
    std::cin.rdbuf(original);
    std::cin.clear(savedState);
    ASSERT_FALSE(replacement.has_value());
    EXPECT_EQ(replacement.error().code, Code::FileNotReadable);
    EXPECT_EQ(analyzer.getEntriesSnapshot(), std::vector<LogEntry>{saved});

    // Exercise bad() on analyzeStream via std::cin rdbuf swap (restored on exit).
    FailingStreambuf failingCinBuf("2026-01-01 10:00:00 INFO: ok\n");
    std::streambuf* savedCinBuf = std::cin.rdbuf(&failingCinBuf);
    std::cin.clear();
    const auto badStreamRes = analyzer.analyzeStream({"-"}, [](const LogEntry&) { return true; }, ParserErrorAction::Warn);
    std::cin.rdbuf(savedCinBuf);
    std::cin.clear();
    ASSERT_FALSE(badStreamRes.has_value());
    EXPECT_EQ(badStreamRes.error().code, Code::FileNotReadable);
}

} // namespace
