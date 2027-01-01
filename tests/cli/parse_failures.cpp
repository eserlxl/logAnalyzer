// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <vector>

TEST(CliParseFailuresTest, TwoLineExampleAndBadLinePositionsMatchBetweenBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());

    // Bad line last (exact two-line example)
    const auto fLast = tmp.write("last.log", "2023-10-27 10:00:00 INFO: one\ngarbage\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args = {fLast};
        if (stream) args.push_back("--stream");
        auto res = runProgram(args, {.env = {"TZ=UTC"}});
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(res.out, "2023-10-27 10:00:00 INFO: one\n");
        EXPECT_EQ(countLines(res.err), 1u) << res.err;
        EXPECT_NE(res.err.find("line 2"), std::string::npos) << res.err;
        EXPECT_NE(res.err.find("garbage"), std::string::npos) << res.err;
    }

    // Bad line first
    const auto fFirst = tmp.write("first.log", "garbage\n2023-10-27 10:00:00 INFO: one\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args = {fFirst};
        if (stream) args.push_back("--stream");
        auto res = runProgram(args, {.env = {"TZ=UTC"}});
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(res.out, "2023-10-27 10:00:00 INFO: one\n");
        EXPECT_EQ(countLines(res.err), 1u) << res.err;
        EXPECT_NE(res.err.find("line 1"), std::string::npos) << res.err;
    }

    // Bad line in the middle
    const auto fMid = tmp.write(
        "mid.log",
        "2023-10-27 10:00:00 INFO: one\n"
        "garbage\n"
        "2023-10-27 10:00:01 INFO: two\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args = {fMid};
        if (stream) args.push_back("--stream");
        auto res = runProgram(args, {.env = {"TZ=UTC"}});
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(res.out,
                  "2023-10-27 10:00:00 INFO: one\n"
                  "2023-10-27 10:00:01 INFO: two\n");
        EXPECT_EQ(countLines(res.err), 1u) << res.err;
        EXPECT_NE(res.err.find("line 2"), std::string::npos) << res.err;
    }
}

TEST(CliParseFailuresTest, SkipPrintsNoWarningInBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write(
        "skip.log",
        "bad1\n"
        "2023-10-27 10:00:00 INFO: one\n"
        "bad2\n");

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile, "--on-parse-error", "skip"};
        if (stream) args.push_back("--stream");
        auto res = runProgram(args, {.env = {"TZ=UTC"}});
        ASSERT_EQ(res.exitCode, 0);
        EXPECT_EQ(res.out, "2023-10-27 10:00:00 INFO: one\n");
        EXPECT_TRUE(res.err.empty()) << "unexpected stderr: " << res.err;
    }
}

TEST(CliParseFailuresTest, EscapedQuotesKeepAssignmentsInsideNotesInBothModes) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("notes.log",
        R"(user=a note="say \"hi\" user=b now" next=yes)" "\n"
        R"(user=a note='say \'hi\' user=b now\\' next=ok)" "\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args{logFile, "--pattern", "(.*)", "--field-map", "1=msg",
            "--expression", "user = 'a'", "--text-format", "{custom.user}|{custom.note}|{custom.next}"};
        if (stream) args.push_back("--stream");
        const auto res = runProgram(args);
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(res.out, R"(a|say \"hi\" user=b now|yes)" "\n"
                                 R"(a|say \'hi\' user=b now\\|ok)" "\n");
    }
}

TEST(CliParseFailuresTest, StackTraceDefaultKeepsErrorAndMultilineStartKeepsTrace) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write(
        "trace.log",
        "2023-10-27 10:00:00 ERROR: boom\n"
        "  at frame1()\n"
        "  at frame2()\n");

    // Default settings: ERROR entry is preserved, trace lines are warnings.
    auto defRes = runProgram({logFile}, {.env = {"TZ=UTC"}});
    ASSERT_EQ(defRes.exitCode, 0);
    EXPECT_EQ(defRes.out, "2023-10-27 10:00:00 ERROR: boom\n");
    EXPECT_EQ(countLines(defRes.err), 2u);

    // With --multiline-start-pattern '^\d{4}-': trace lines are attached to message.
    auto mlRes = runProgram(
        {logFile, "--multiline-start-pattern", R"(^\d{4}-)"},
        {.env = {"TZ=UTC"}});
    ASSERT_EQ(mlRes.exitCode, 0) << mlRes.err;
    EXPECT_TRUE(mlRes.err.empty()) << mlRes.err;
    EXPECT_EQ(mlRes.out,
              "2023-10-27 10:00:00 ERROR: boom\n"
              "  at frame1()\n"
              "  at frame2()\n");
}

TEST(CliParseFailuresTest, WarnsWhenTheStartPatternMatchesNoLineOfAnInput) {
    TempDir tmp;
    const std::string first = "2026-01-01 10:00:00 ERROR: boom\n";
    const auto one = tmp.write("one.log", first);
    const auto trace = tmp.write("trace.log", first + "  at a()\n");
    const auto two = tmp.write("two.log", first + "  at a()\n" + first);
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto run = [&](const std::string& pattern, std::vector<std::string> more = {}) {
            std::vector<std::string> args{one, trace, two, "--multiline-start-pattern", pattern, "--count", "--on-parse-error", "skip"};
            args.insert(args.end(), more.begin(), more.end());
            if (stream) args.push_back("--stream");
            const auto result = runProgram(args);
            EXPECT_EQ(result.exitCode, 0) << result.err;
            return result;
        };
        const auto right = run(R"(^\d{4}-)");
        EXPECT_EQ(right.out, "4\n");
        EXPECT_EQ(right.err, "");
        const auto wrong = run(R"(^\d{4}/)");
        const auto warning = [](const std::string& path) {
            return "Warning: No line of " + path + " matches the multi-line start pattern, so all lines form one entry.\n";
        };
        EXPECT_EQ(wrong.out, "3\n");
        EXPECT_EQ(wrong.err, warning(trace) + warning(two));
        EXPECT_EQ(run(R"(boom\s+at)").err, warning(trace) + warning(two)); // Each line is compared on its own.
        // The buffer is full behind the first line.
        EXPECT_EQ(run(R"(^\d{4}/)", {"--max-multiline-buffer", "32"}).err, warning(trace) + warning(two));
        // The first line starts an entry anyway, so a pattern that matches later lines is in use.
        EXPECT_EQ(run("^  at").err, "");
    }
}

TEST(CliParseFailuresTest, BufferLimitKeepsSurroundingEntriesAndLongStartLineWhole) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());

    const std::string longStartPayload(170, 'S');
    const std::string longCont(150, 'C');
    const auto logFile = tmp.write(
        "buf.log",
        "2023-10-27 10:00:00 INFO: before\n"
        "2023-10-27 10:00:01 ERROR: mid\n" +
        longCont + "\n"
        "2023-10-27 10:00:02 INFO: after\n"
        "2023-10-27 10:00:03 WARN: " + longStartPayload + "\n");

    auto res = runProgram(
        {logFile, "--multiline-start-pattern", R"(^\d{4}-)", "--max-multiline-buffer", "100"},
        {.env = {"TZ=UTC"}});
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(res.out, "2023-10-27 10:00:00 INFO: before\n"
                       "2023-10-27 10:00:01 ERROR: mid\n" + longCont.substr(0, 69) + "\n"
                       "2023-10-27 10:00:02 INFO: after\n"
                       "2023-10-27 10:00:03 WARNING: " + longStartPayload + "\n");
    EXPECT_EQ(res.err, "Warning: Failed to parse line 2 in " + logFile +
                       ": Multi-line log entry truncated due to buffer limit\n");
}

TEST(CliParseFailuresTest, MultilineLimitKeepsDigitsAndWarnsForStrayBytesAndSplitCharacters) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto file = tmp.write("limit.log", "X\ncode=500\x80\nX\ncode=500Z\nX\ncode=50é\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args{file, "--pattern", "(.*)", "--field-map", "1=msg",
            "--multiline-start-pattern", "^X", "--max-multiline-buffer", "10", "--on-parse-error", "warn",
            "--format", "ndjson", "--json-fields", "code"};
        if (stream) args.push_back("--stream");
        const auto res = runProgram(args);
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(res.out, "{\"code\":\"500\"}\n{\"code\":\"500\"}\n{\"code\":\"50\"}\n");
        EXPECT_EQ(countLines(res.err), 3u);
        EXPECT_TRUE(res.err.contains("line 1 in " + file + ": Multi-line log entry truncated"));
    }
}

TEST(CliParseFailuresTest, BlankLinesAndUtf8CutsPreservePhysicalStartLines) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{"-", "--pattern", "(.*)", "--field-map", "1=msg",
            "--multiline-start-pattern", "^X", "--max-multiline-buffer", "5",
            "--text-format", "{lineNumber}|{message}"};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, {.input = "X\n\néé\n\nXx\n€\n\nXend\n",
                                              .env = {"HOME=" + tmp.path().string()}});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "1|X\n\né\n5|Xx\n8|Xend\n");
        EXPECT_EQ(countLines(result.err), 2u);
        EXPECT_TRUE(result.err.contains("line 1 in stdin: Multi-line log entry truncated")) << result.err;
        EXPECT_TRUE(result.err.contains("line 5 in stdin: Multi-line log entry truncated")) << result.err;
    }
}

TEST(CliParseFailuresTest, BlankLinesAreSkippedUnlessThePatternAcceptsThem) {
    const ProgramOptions options{.input = "\n2026-01-01 10:00:00 INFO: a\n\n \t\n2026-01-01 10:00:01 INFO: b\nbad\n"};
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto run = [&](std::vector<std::string> args) {
            args.insert(args.end(), {"-", "--text-format", "{lineNumber}|{message}"});
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args, options);
            EXPECT_EQ(result.exitCode, 0) << result.err;
            return result;
        };
        const auto lines = run({});
        EXPECT_EQ(lines.out, "2|a\n5|b\n");
        EXPECT_EQ(lines.err, "Warning: Failed to parse line 6 in stdin: Line does not match log pattern: bad\n");

        const auto entries = run({"--multiline-start-pattern", "^2026", "--on-parse-error", "fail"});
        EXPECT_EQ(entries.out, "2|a\n\n \t\n5|b\nbad\n");
        EXPECT_TRUE(entries.err.empty()) << entries.err;

        EXPECT_EQ(run({"--pattern", "^(.*)$", "--field-map", "1=message", "--count"}).out, "6\n");
    }
    const auto blank = runProgram({"-", "--multiline-start-pattern", "^2026", "--on-parse-error", "fail"}, {.input = "\n\n"});
    EXPECT_EQ(blank.exitCode, 0);
    EXPECT_TRUE(blank.err.empty()) << blank.err;
    // The part that the limit has cut off may hold text.
    const auto cut = runProgram({"-", "--multiline-start-pattern", "^2026", "--max-multiline-buffer", "3"}, {.input = "\n\n  lost\n2026-01-01 10:00:00 INFO: a\n"});
    EXPECT_EQ(cut.exitCode, 0) << cut.err;
    EXPECT_EQ(cut.out, "2026-01-01 10:00:00 INFO: a\n");
    EXPECT_TRUE(cut.err.contains("line 1 in stdin: Line does not match log pattern: \\n\\n")) << cut.err;
}

TEST(CliParseFailuresTest, FailedMultilineEntryWarningNamesItsFirstLine) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write(
        "ml_bad.log",
        "2023-10-27 10:00:00 INFO: ok1\n"
        "2023-bad-entry\n"
        "  continuation line\n"
        "2023-10-27 10:00:01 INFO: ok2\n");

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile, "--multiline-start-pattern", R"(^\d{4}-)"};
        if (stream) args.push_back("--stream");
        auto res = runProgram(args, {.env = {"TZ=UTC"}});
        ASSERT_EQ(res.exitCode, 0);
        EXPECT_EQ(res.out,
                  "2023-10-27 10:00:00 INFO: ok1\n"
                  "2023-10-27 10:00:01 INFO: ok2\n");
        EXPECT_EQ(countLines(res.err), 1u) << res.err;
        EXPECT_NE(res.err.find("line 2"), std::string::npos) << res.err;
    }
}

TEST(CliParseFailuresTest, CrlfAndUtf8BomMatchPlainLfInBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const std::string plain =
        "2023-10-27 10:00:00 INFO: one\n"
        "2023-10-27 10:00:01 ERROR: two\n";
    const std::string crlfBom =
        "\xEF\xBB\xBF"
        "2023-10-27 10:00:00 INFO: one\r\n"
        "2023-10-27 10:00:01 ERROR: two\r\n";

    const auto fPlain = tmp.write("plain.log", plain);
    const auto fCrlfBom = tmp.write("crlf_bom.log", crlfBom);

    for (bool stream : {false, true}) {
        std::vector<std::string> plainArgs = {fPlain};
        std::vector<std::string> crlfArgs = {fCrlfBom};
        if (stream) {
            plainArgs.push_back("--stream");
            crlfArgs.push_back("--stream");
        }
        auto rPlain = runProgram(plainArgs, {.env = {"TZ=UTC"}});
        auto rCrlf = runProgram(crlfArgs, {.env = {"TZ=UTC"}});
        ASSERT_EQ(rPlain.exitCode, 0);
        ASSERT_EQ(rCrlf.exitCode, 0);
        EXPECT_EQ(rPlain.out, plain);
        EXPECT_EQ(rCrlf.out, plain);
        EXPECT_TRUE(rCrlf.err.empty()) << rCrlf.err;
    }
}

TEST(CliParseFailuresTest, BatchCountBoundsMemoryForRejectedLinesInEveryErrorMode) {
#ifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    GTEST_SKIP() << "Sanitizer shadow memory exceeds the data limit";
#endif
#endif
    TempDir tmp;
    std::string lines;
    for (int i = 0; i < 300000; ++i) lines += "progress\n";
    const auto file = tmp.write("progress.log", lines + "2026-01-01 10:00:00 INFO: ready\n");
    const auto run = [&](const char* action) {
        return runProgram({file, "--on-parse-error", action, "--count"},
                          {.env = {"TZ=UTC0", "HOME=" + tmp.path().string()}, .dataLimit = 32 * 1024 * 1024});
    };
    const auto skipped = run("skip");
    EXPECT_EQ(skipped.exitCode, 0) << skipped.err;
    EXPECT_EQ(skipped.out, "1\n");
    EXPECT_TRUE(skipped.err.empty()) << skipped.err;

    const auto warned = run("warn");
    EXPECT_EQ(warned.exitCode, 0) << warned.err;
    EXPECT_EQ(warned.out, "1\n");
    EXPECT_EQ(countLines(warned.err), 11u);
    EXPECT_TRUE(warned.err.contains("Failed to parse line 10 in " + file));
    EXPECT_TRUE(warned.err.ends_with("Warning: 299990 more parse warning(s) suppressed for " + file + ".\n"));

    const auto failed = run("fail");
    EXPECT_EQ(failed.exitCode, 1);
    EXPECT_TRUE(failed.out.empty());
    EXPECT_EQ(failed.err, "Error: " + file + " line 1: Line does not match log pattern: progress\n");
}

TEST(CliParseFailuresTest, ThousandBadLinesEmitAtMostElevenWarningLines) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    std::ostringstream oss;
    for (int i = 0; i < 1000; ++i) {
        oss << "bad line number " << i << "\n";
    }
    const auto logFile = tmp.write("many_bad.log", oss.str());

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile};
        if (stream) args.push_back("--stream");
        auto res = runProgram(args, {.env = {"TZ=UTC"}});
        ASSERT_EQ(res.exitCode, 0);
        EXPECT_TRUE(res.out.empty());
        const size_t warningLines = countLines(res.err);
        EXPECT_EQ(warningLines, 11u) << res.err;
        EXPECT_NE(res.err.find("990"), std::string::npos) << res.err;
    }
}
