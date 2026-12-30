// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

namespace {

using json = nlohmann::json;

json parseFinalStatsReport(std::string_view stderrText) {
    constexpr std::string_view marker = "\n--- Statistics ---\n";
    const auto pos = stderrText.find(marker);
    if (pos == std::string_view::npos) {
        return {};
    }
    return json::parse(stderrText.substr(pos + marker.size()));
}

TEST(CliStreamInterruptTest, CountAndStatsAreWrittenOnInterrupt) {
    {
        ProgramOptions opts{
            .input = "2026-01-01 10:00:00 INFO: one\n"
                     "2026-01-01 10:00:01 ERROR: two\n",
            .env = {"TZ=UTC0"},
            .keepStdinOpen = true};
        RunningProgram child({"-", "--stream", "--count", "--stats", "count_by_level", "--stats-interval", "2"}, opts);
        ASSERT_TRUE(child.waitForError(R"("total_entries":2)")) << child.result().err;
        EXPECT_TRUE(child.result().out.empty());

        child.sendSignal(SIGINT);
        const auto res = child.wait();
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.termSignal, SIGINT);
        EXPECT_EQ(res.exitCode, 128 + SIGINT);
        EXPECT_EQ(res.out, "2\n");

        const auto report = parseFinalStatsReport(res.err);
        ASSERT_TRUE(report.is_object()) << res.err;
        EXPECT_EQ(report.at("total_entries"), 2);
        EXPECT_EQ(report.at("counts").at("INFO"), 1);
        EXPECT_EQ(report.at("counts").at("ERROR"), 1);
    }

    // Without --stats-interval, a parse warning shows when the prior lines have been read.
    {
        ProgramOptions opts{
            .input = "2026-01-01 10:00:00 INFO: one\n"
                     "2026-01-01 10:00:01 ERROR: two\n"
                     "not a valid log line\n",
            .env = {"TZ=UTC0"},
            .keepStdinOpen = true};
        RunningProgram child({"-", "--stream", "--count", "--stats", "count_by_level"}, opts);
        ASSERT_TRUE(child.waitForError("Failed to parse line 3")) << child.result().err;
        EXPECT_TRUE(child.result().out.empty());

        child.sendSignal(SIGINT);
        const auto res = child.wait();
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.termSignal, SIGINT);
        EXPECT_EQ(res.out, "2\n");

        const auto report = parseFinalStatsReport(res.err);
        ASSERT_TRUE(report.is_object()) << res.err;
        EXPECT_EQ(report.at("total_entries"), 2);
    }
}

TEST(CliStreamInterruptTest, LastWritesFinalEntriesOnInterrupt) {
    ProgramOptions opts{
        .input = "2026-01-01 10:00:00 INFO: one\n"
                 "2026-01-01 10:00:01 ERROR: two\n"
                 "2026-01-01 10:00:02 WARNING: three\n"
                 "sync marker\n",
        .env = {"TZ=UTC0"},
        .keepStdinOpen = true};
    RunningProgram child({"-", "--stream", "--last", "2", "--text-format", "{message}", "--stats", "count_by_level"}, opts);
    ASSERT_TRUE(child.waitForError("Failed to parse line 4")) << child.result().err;
    EXPECT_TRUE(child.result().out.empty());

    child.sendSignal(SIGINT);
    const auto res = child.wait();
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.termSignal, SIGINT);
    EXPECT_EQ(res.out, "two\nthree\n");

    const auto report = parseFinalStatsReport(res.err);
    ASSERT_TRUE(report.is_object()) << res.err;
    EXPECT_EQ(report.at("total_entries"), 2);
    EXPECT_EQ(report.at("counts").at("ERROR"), 1);
    EXPECT_EQ(report.at("counts").at("WARNING"), 1);
}

TEST(CliStreamInterruptTest, JsonWritesCompleteDocumentOnInterrupt) {
    ProgramOptions opts{
        .input = "2026-01-01 10:00:00 INFO: first\n"
                 "2026-01-01 10:00:01 ERROR: second\n",
        .env = {"TZ=UTC0"},
        .keepStdinOpen = true};
    RunningProgram child({"-", "--stream", "--format", "json", "--json-fields", "level,message"}, opts);
    ASSERT_TRUE(child.waitForOutput("second")) << child.result().out;
    EXPECT_FALSE(json::accept(child.result().out));

    child.sendSignal(SIGINT);
    const auto res = child.wait();
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.termSignal, SIGINT);
    ASSERT_TRUE(json::accept(res.out)) << res.out;

    const auto doc = json::parse(res.out);
    ASSERT_EQ(doc.at("entries").size(), 2u);
    EXPECT_EQ(doc.at("entries").at(0).at("MESSAGE"), "first");
    EXPECT_EQ(doc.at("entries").at(1).at("MESSAGE"), "second");
    EXPECT_EQ(doc.at("summary").at("count"), 2);
}

TEST(CliStreamInterruptTest, IncompleteLineWithoutNewlineIsDroppedOnInterrupt) {
    // Standard input is a named pipe, because its open end tells when the program has taken the fragment.
    TempDir dir;
    const std::string fifoPath = (dir.path() / "stdin.fifo").string();
    ASSERT_EQ(::mkfifo(fifoPath.c_str(), 0600), 0);
    run_program_detail::ScopedFd fifo(::open(fifoPath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC));
    ASSERT_TRUE(fifo.valid());
    const auto send = [&fifo](std::string_view text) {
        return ::write(fifo.get(), text.data(), text.size()) == static_cast<ssize_t>(text.size());
    };
    ASSERT_TRUE(send("2026-01-01 10:00:00 INFO: complete\n"));
    RunningProgram child({"-", "--stream", "--text-format", "{message}", "--stats", "count_by_level"},
                         {.stdinFile = fifoPath, .env = {"TZ=UTC0"}});
    ASSERT_TRUE(child.waitForOutput("complete\n")) << child.result().out;

    ASSERT_TRUE(send("2026-01-01 10:00:01 INFO: partial"));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (int queued = 1; queued != 0; ::poll(nullptr, 0, 5)) {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        ASSERT_EQ(::ioctl(fifo.get(), FIONREAD, &queued), 0);
    }
    child.sendSignal(SIGINT);
    const auto res = child.wait();
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.termSignal, SIGINT);
    EXPECT_EQ(res.out, "complete\n");

    const auto report = parseFinalStatsReport(res.err);
    ASSERT_TRUE(report.is_object()) << res.err;
    EXPECT_EQ(report.at("total_entries"), 1);
}

TEST(CliStreamInterruptTest, PendingMultilineEntryIsDeliveredOnInterrupt) {
    ProgramOptions opts{
        .input = "2026-01-01 10:00:00 INFO: first\n"
                 "  detail\n"
                 "2026-01-01 10:00:01 ERROR: waiting\n",
        .env = {"TZ=UTC0"},
        .keepStdinOpen = true};
    RunningProgram child({
        "-", "--stream", "--multiline-start-pattern", R"(^\d{4}-)",
        "--text-format", "{message}", "--stats", "count_by_level"}, opts);
    // The first entry is emitted only after the next header has already been buffered.
    ASSERT_TRUE(child.waitForOutput("detail\n")) << child.result().out;
    EXPECT_FALSE(child.result().out.contains("waiting"));

    child.sendSignal(SIGINT);
    const auto res = child.wait();
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.termSignal, SIGINT);
    EXPECT_EQ(res.out, "first\n  detail\nwaiting\n");

    const auto report = parseFinalStatsReport(res.err);
    ASSERT_TRUE(report.is_object()) << res.err;
    EXPECT_EQ(report.at("total_entries"), 2);
    EXPECT_EQ(report.at("counts").at("INFO"), 1);
    EXPECT_EQ(report.at("counts").at("ERROR"), 1);
}

TEST(CliStreamInterruptTest, IgnoredSigintStaysIgnored) {
    ProgramOptions opts{
        .input = "2026-01-01 10:00:00 INFO: first\n",
        .env = {"TZ=UTC0"},
        .keepStdinOpen = true,
        .ignoreSigint = true};
    RunningProgram child({"-", "--stream", "--text-format", "{message}", "--stats", "count_by_level"}, opts);
    ASSERT_TRUE(child.waitForOutput("first\n")) << child.result().out;

    child.sendSignal(SIGINT);
    child.writeInput("2026-01-01 10:00:01 INFO: second\n");
    child.closeInput();

    const auto res = child.wait();
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.termSignal, 0);
    EXPECT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(res.out, "first\nsecond\n");

    const auto report = parseFinalStatsReport(res.err);
    ASSERT_TRUE(report.is_object()) << res.err;
    EXPECT_EQ(report.at("total_entries"), 2);
}

TEST(CliStreamInterruptTest, LimitFinishesOnOpenPipeWithCountAndReports) {
    ProgramOptions opts{
        .input = "2026-01-01 10:00:00 INFO: one\n"
                 "2026-01-01 10:00:01 ERROR: two\n"
                 "2026-01-01 10:00:02 WARNING: three\n",
        .env = {"TZ=UTC0"},
        .keepStdinOpen = true};
    const auto res = runProgram({"-", "--stream", "--limit", "2", "--count", "--stats", "count_by_level"}, opts);
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.termSignal, 0);
    EXPECT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(res.out, "2\n");

    const auto report = parseFinalStatsReport(res.err);
    ASSERT_TRUE(report.is_object()) << res.err;
    EXPECT_EQ(report.at("total_entries"), 2);
    EXPECT_EQ(report.at("counts").at("INFO"), 1);
    EXPECT_EQ(report.at("counts").at("ERROR"), 1);
    EXPECT_FALSE(report.at("counts").contains("WARNING"));
}

TEST(CliStreamInterruptTest, StatsIntervalReportsEveryTwoResultsOnOpenPipe) {
    ProgramOptions opts{
        .input = "2026-01-01 10:00:00 INFO: one\n"
                 "2026-01-01 10:00:01 ERROR: two\n",
        .env = {"TZ=UTC0"},
        .keepStdinOpen = true};
    RunningProgram child({"-", "--stream", "--stats", "count_by_level", "--stats-interval", "2", "--text-format", "{message}"}, opts);
    ASSERT_TRUE(child.waitForError(R"("total_entries":2)")) << child.result().err;

    child.writeInput("2026-01-01 10:00:02 INFO: three\n"
                     "2026-01-01 10:00:03 WARNING: four\n");
    ASSERT_TRUE(child.waitForError(R"("total_entries":4)")) << child.result().err;

    child.sendSignal(SIGINT);
    const auto res = child.wait();
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.termSignal, SIGINT);
    EXPECT_EQ(res.out, "one\ntwo\nthree\nfour\n");

    const auto report = parseFinalStatsReport(res.err);
    ASSERT_TRUE(report.is_object()) << res.err;
    EXPECT_EQ(report.at("total_entries"), 4);
    EXPECT_EQ(report.at("counts").at("INFO"), 2);
    EXPECT_EQ(report.at("counts").at("ERROR"), 1);
    EXPECT_EQ(report.at("counts").at("WARNING"), 1);
}

TEST(CliStreamInterruptTest, InterruptDuringTheFinalOutputDoesNotCutIt) {
    const TempDir dir;
    std::string lines;
    for (int i = 0; i < 3000; ++i) lines += "2026-01-01 10:00:00 INFO: " + std::string(1000, 'x') + '\n';
    RunningProgram child({dir.write("a.log", lines), "--stream", "--format", "json", "--last", "3000"}, {.env = {"TZ=UTC0"}});
    // --last writes after the last line was read. The entries do not fit into a pipe, so the program waits in the middle of them.
    ASSERT_TRUE(child.waitForOutput("\"MESSAGE\"")) << child.result().out;

    child.sendSignal(SIGINT);
    const auto res = child.wait();
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.termSignal, SIGINT);
    const auto document = nlohmann::json::parse(res.out, nullptr, false);
    ASSERT_FALSE(document.is_discarded()) << res.out.size();
    EXPECT_EQ(document["summary"]["count"], 3000);
    EXPECT_EQ(document["entries"].size(), 3000);
}

TEST(CliStreamInterruptTest, TerminalStderrGetsLeadingNewlineOnInterrupt) {
    const std::string warning = "Warning: Failed to parse line 2 in stdin: Unknown log level: BOGUS (Line: 2)";
    for (const bool tty : {false, true}) {
        SCOPED_TRACE(tty);
        ProgramOptions opts{
            .input = "2026-01-01 10:00:00 INFO: hello\n2026-01-01 10:00:01 BOGUS: pending\n",
            .env = {"TZ=UTC0"},
            .keepStdinOpen = true,
            .terminalErrors = tty};
        RunningProgram child({"-", "--stream", "--text-format", "{message}", "--multiline-start-pattern", "^2026"}, opts);
        ASSERT_TRUE(child.waitForOutput("hello\n")) << child.result().out;

        child.sendSignal(SIGINT);
        const auto res = child.wait();
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.termSignal, SIGINT);
        EXPECT_EQ(res.out, "hello\npending\n");
        EXPECT_EQ(res.err, tty ? "\r\n" + warning + "\r\n" : warning + "\n");
    }
}

TEST(CliStreamInterruptTest, BatchModeAndNamedPipeRemainUnchangedOnInterrupt) {
    // Batch mode on an open pipe exits immediately without count or final reports.
    {
        ProgramOptions opts{
            .input = "2026-01-01 10:00:00 INFO: one\n"
                     "bad line\n",
            .env = {"TZ=UTC0"},
            .keepStdinOpen = true};
        RunningProgram child({"-", "--count", "--stats", "count_by_level"}, opts);
        ASSERT_TRUE(child.waitForError("Failed to parse line 2")) << child.result().err;

        child.sendSignal(SIGINT);
        const auto res = child.wait();
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.termSignal, SIGINT);
        EXPECT_TRUE(res.out.empty()) << res.out;
        EXPECT_FALSE(res.err.contains("--- Statistics ---")) << res.err;
    }

    // A named pipe given by path leaves SIGINT at default so one Ctrl-C exits at once.
    {
        TempDir dir;
        const std::string fifoPath = (dir.path() / "live.fifo").string();
        ASSERT_EQ(::mkfifo(fifoPath.c_str(), 0600), 0);
        run_program_detail::ScopedFd fifo(::open(fifoPath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC));
        ASSERT_TRUE(fifo.valid());
        const std::string line = "2026-01-01 10:00:00 INFO: fifo\n";
        ASSERT_EQ(::write(fifo.get(), line.data(), line.size()), static_cast<ssize_t>(line.size()));

        RunningProgram child({fifoPath, "--stream", "--stats", "count_by_level", "--text-format", "{message}"},
                             {.env = {"TZ=UTC0"}});
        ASSERT_TRUE(child.waitForOutput("fifo\n")) << child.result().out;

        child.sendSignal(SIGINT);
        const auto res = child.wait();
        fifo.close();
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.termSignal, SIGINT);
        EXPECT_EQ(res.out, "fifo\n");
        EXPECT_TRUE(res.err.empty()) << res.err;
    }
}

TEST(CliStreamInterruptTest, ErrorAfterInterruptKeepsItsOwnExitStatus) {
    for (const bool exitCodeMode : {false, true}) {
        SCOPED_TRACE(exitCodeMode);
        ProgramOptions opts{
            .input = "2026-01-01 10:00:00 INFO: ok\n"
                     "2026-01-01 malformed\n",
            .env = {"TZ=UTC0"},
            .keepStdinOpen = true};
        std::vector<std::string> args{
            "-", "--stream", "--multiline-start-pattern", R"(^\d{4}-)",
            "--on-parse-error", "fail", "--text-format", "{message}"};
        if (exitCodeMode) args.emplace_back("--exit-code");

        RunningProgram child(args, opts);
        ASSERT_TRUE(child.waitForOutput("ok\n")) << child.result().out;

        child.sendSignal(SIGINT);
        const auto res = child.wait();
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.termSignal, 0);
        EXPECT_EQ(res.exitCode, exitCodeMode ? 2 : 1) << res.err;
        EXPECT_TRUE(res.err.contains("Error: stdin line 2:")) << res.err;
    }
}

#if defined(F_GETPIPE_SZ) && defined(FIONREAD)
void secondSigintEndsAtOnceWhileOutputIsBlocked(bool stoppedTerminal) {
    using namespace run_program_detail;
    ScopedFd inRead, inWrite, outRead, outWrite, errRead, errWrite;
    makePipe(inRead, inWrite);
    makePipe(outRead, outWrite);
    stoppedTerminal ? makeTerminal(errRead, errWrite) : makePipe(errRead, errWrite);
    if (stoppedTerminal) ASSERT_EQ(::tcflow(errWrite.get(), TCOOFF), 0); // The handler must not wait for it.

    const pid_t pid = ::fork();
    ASSERT_GE(pid, 0);
    if (pid == 0) {
        ::setpgid(0, 0);
        ::signal(SIGINT, SIG_DFL); // The background job of a script starts with SIGINT ignored.
        redirectStdFd(inRead.get(), STDIN_FILENO);
        redirectStdFd(outWrite.get(), STDOUT_FILENO);
        redirectStdFd(errWrite.get(), STDERR_FILENO);
        ::setenv("TZ", "UTC0", 1);
        ::execl(LOGANALYZER_PROGRAM, LOGANALYZER_PROGRAM, "-", "--stream", "--stats", "count_by_level", nullptr);
        ::_exit(127);
    }
    ::setpgid(pid, pid);
    inRead.close();
    outWrite.close();
    errWrite.close();

    struct ChildGuard {
        pid_t pid;
        bool reaped = false;
        ~ChildGuard() {
            if (!reaped && pid > 0) {
                ::kill(-pid, SIGKILL);
                int st = 0;
                while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            }
        }
    } guard{pid};

    setNonblock(inWrite.get());
    setNonblock(outRead.get());
    setNonblock(errRead.get());
    ScopedSigpipeIgnore sigpipeGuard;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    const auto remainingMs = [&]() {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        return ms <= 0 ? 1 : static_cast<int>(ms);
    };

    // Wait for the first line on stdout so the SIGINT handler is installed.
    const std::string firstLine = "2026-01-01 10:00:00 INFO: ready\n";
    ASSERT_EQ(::write(inWrite.get(), firstLine.data(), firstLine.size()), static_cast<ssize_t>(firstLine.size()));
    std::string out;
    while (!out.contains("ready\n")) {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        pollfd pfd{outRead.get(), POLLIN, 0};
        ASSERT_GT(::poll(&pfd, 1, remainingMs()), 0);
        drainPipe(outRead, out);
    }

    // Send one entry larger than the stdout pipe buffer so write(1) cannot return until stdout is drained.
    const int pipeSize = ::fcntl(outRead.get(), F_GETPIPE_SZ);
    const long pageSize = ::sysconf(_SC_PAGESIZE);
    ASSERT_GT(pipeSize, 0);
    ASSERT_GT(pageSize, 0);
    constexpr std::string_view prefix = "2026-01-01 10:00:01 INFO: ";
    const std::size_t lineLen = static_cast<std::size_t>(pipeSize) + static_cast<std::size_t>(pageSize);
    const std::string payload = std::string(prefix) + std::string(lineLen - prefix.size() - 1, 'x') + '\n';
    std::size_t offset = 0;
    for (;;) {
        int queued = 0;
        ASSERT_EQ(::ioctl(outRead.get(), FIONREAD, &queued), 0);
        if (queued >= pipeSize) break;
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        if (offset < payload.size()) {
            const ssize_t n = ::write(inWrite.get(), payload.data() + offset, payload.size() - offset);
            if (n > 0) {
                offset += static_cast<std::size_t>(n);
                continue;
            }
            ASSERT_TRUE(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
        }
        pollfd pfd{inWrite.get(), offset < payload.size() ? static_cast<short>(POLLOUT) : static_cast<short>(0), 0};
        ::poll(&pfd, 1, 5);
    }

    // First SIGINT runs the handler, closes stdin via dup2(/dev/null, 0), and restarts the blocked write.
    ASSERT_EQ(::kill(pid, SIGINT), 0);
    for (;;) {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        pollfd pfd{inWrite.get(), 0, 0};
        const int ready = ::poll(&pfd, 1, remainingMs());
        if (ready < 0 && errno == EINTR) continue;
        ASSERT_GT(ready, 0);
        if ((pfd.revents & (POLLERR | POLLHUP)) != 0) break;
    }

    int status = 0;
    EXPECT_EQ(::waitpid(pid, &status, WNOHANG), 0);

    // Second SIGINT hits the restored SIG_DFL and kills the child immediately even with stdout full.
    ASSERT_EQ(::kill(pid, SIGINT), 0);
    for (;;) {
        const pid_t waited = ::waitpid(pid, &status, WNOHANG);
        if (waited == pid) {
            guard.reaped = true;
            break;
        }
        ASSERT_GE(waited, 0);
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        pollfd pfd{errRead.get(), POLLIN, 0};
        ::poll(&pfd, 1, 50);
    }

    std::string err;
    drainPipe(errRead, err);
    EXPECT_TRUE(WIFSIGNALED(status));
    EXPECT_EQ(WTERMSIG(status), SIGINT);
    EXPECT_TRUE(err.empty()) << err;
}

TEST(CliStreamInterruptTest, SecondSigintEndsAtOnceWhileOutputIsBlocked) {
    secondSigintEndsAtOnceWhileOutputIsBlocked(false);
}

TEST(CliStreamInterruptTest, SecondSigintEndsAtOnceWhileTheTerminalIsStopped) {
    secondSigintEndsAtOnceWhileOutputIsBlocked(true);
}
#endif

} // namespace
