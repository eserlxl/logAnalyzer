// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <set>
#include <string>
#include <vector>

namespace {

TEST(CliDedupTest, RepeatedFieldsGroupRequestsByHostAndId) {
    const ProgramOptions input{
        .input = "a 7 first\nb 7 second\na 7 third\nb 8 fourth\n",
        .env = {"TZ=UTC"}};
    std::vector<std::string> args{"-", "--pattern", R"(^(\S+) (\S+) (.*)$)", "--field-map", "1=host",
        "--field-map", "2=req", "--field-map", "3=message", "--text-format", "{message}",
        "--dedup-field", "host", "--dedup-field", "req"};
    const auto first = runProgram(args, input);
    ASSERT_EQ(first.exitCode, 0) << first.err;
    EXPECT_EQ(first.out, "first\nsecond\nfourth\n");
    args.emplace_back("--stream");
    const auto stream = runProgram(args, input);
    ASSERT_EQ(stream.exitCode, 0) << stream.err;
    EXPECT_EQ(stream.out, first.out);
    args.back() = "--dedup-keep-last";
    const auto last = runProgram(args, input);
    ASSERT_EQ(last.exitCode, 0) << last.err;
    EXPECT_EQ(last.out, "second\nthird\nfourth\n");
}

TEST(CliDedupTest, ManyEntriesKeepTheFirstOrLastOfEachKeyInOutputOrder) {
    // Batch mode drops repeated entries whenever 4,096 are waiting. The times are not in file order.
    const auto second = [](int line) { return line * 37 % 60; };
    ProgramOptions input{.env = {"TZ=UTC"}};
    std::vector<int> lines;
    for (int line = 0; line < 10000; ++line) {
        input.input += std::format("2026-01-01 10:00:{:02} INFO: {} user={}\n", second(line), line, line % 7);
        lines.push_back(line);
    }
    for (const bool descending : {false, true}) {
        for (const bool keepLast : {false, true}) {
            SCOPED_TRACE(std::format("descending {}, keep last {}", descending, keepLast));
            auto sorted = lines;
            std::ranges::stable_sort(sorted, [&](int a, int b) { return descending ? second(a) > second(b) : second(a) < second(b); });
            if (keepLast) std::ranges::reverse(sorted);
            std::set<int> seen;
            std::erase_if(sorted, [&](int line) { return !seen.insert(line % 7).second; });
            if (keepLast) std::ranges::reverse(sorted);
            std::string expected;
            for (const int line : sorted) expected += std::format("{} user={}\n", line, line % 7);

            std::vector<std::string> args{"-", "--dedup-field", "user", "--order", descending ? "desc" : "asc", "--text-format", "{message}"};
            if (keepLast) args.emplace_back("--dedup-keep-last");
            const auto result = runProgram(args, input);
            EXPECT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, expected);
        }
    }
}

TEST(CliDedupTest, SeparatorsAndMissingFieldsDoNotMergeUnrelatedEntries) {
    const ProgramOptions input{
        .input = "2026-01-01 10:00:00 INFO: x=a:b y=c\n"
                 "2026-01-01 10:00:01 INFO: x=a y=b:c\n"
                 "2026-01-01 10:00:02 INFO: x=a:b y=c\n"
                 "2026-01-01 10:00:03 INFO: x=a\n"
                 "2026-01-01 10:00:04 INFO: x=a\n"
                 "2026-01-01 10:00:05 INFO: y=c\n"
                 "2026-01-01 10:00:06 INFO: y=c\n",
        .env = {"TZ=UTC"}};
    std::vector<std::string> args{"-", "--dedup-field", "x", "--dedup-field", "y", "--count"};
    for (bool stream : {false, true}) {
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, input);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "6\n");
    }
}

TEST(CliDedupTest, BatchCountAppliesDeduplicationBeforePagination) {
    TempDir dir;
    const auto first = dir.write("first.log",
        "2026-01-01 10:00:02 INFO: later user=a\n"
        "2026-01-01 10:00:03 INFO: distinct user=b\n");
    const auto second = dir.write("second.log",
        "2026-01-01 10:00:00 INFO: earlier user=a\n"
        "2026-01-01 10:00:01 DEBUG: excluded user=c\n");
    std::vector<std::string> args{first, second, "--count", "--level", "INFO",
                                  "--dedup-field", "user", "--offset", "1"};
    for (bool keepLast : {false, true}) {
        if (keepLast) args.push_back("--dedup-keep-last");
        const auto result = runProgram(args, {.env = {"HOME=" + dir.path().string()}});
        EXPECT_EQ(result.exitCode, 0);
        EXPECT_EQ(result.out, "1\n");
        EXPECT_TRUE(result.err.empty()) << result.err;
    }
}

TEST(CliDedupTest, MissingFieldsAndLiteralValuesAreDistinctInBothModes) {
    TempDir directory;
    const auto path = directory.write("app.log",
        "2026-01-01 10:00:00 INFO: First missing\n"
        "2026-01-01 10:00:01 INFO: First value user=__absent__0\n"
        "2026-01-01 10:00:02 INFO: Second missing\n"
        "2026-01-01 10:00:03 INFO: Second value user=__absent__0\n");

    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{path, "--dedup-field", "user", "--text-format", "{message}"};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "First missing\nFirst value user=__absent__0\nSecond missing\n");
    }
}

TEST(CliDedupTest, WarnsWhenNoEntryHasTheField) {
    // Batch mode cuts the only entry with `late` from the page while it reads.
    ProgramOptions input{.input = "2026-01-01 10:00:01 INFO: late=1\n"};
    for (int i = 0; i < 5000; ++i) input.input += "2026-01-01 10:00:00 INFO: user=a host=h\n";

    for (const std::string mode : {"--exit-code", "--dedup-keep-last", "--stream", "--count"}) {
        SCOPED_TRACE(mode);
        const auto messages = [&](std::vector<std::string> args, const ProgramOptions& options = {}, int exitCode = 0) {
            args.insert(args.end(), {"-", "--limit", "1", mode});
            const auto result = runProgram(args, options.input.empty() ? input : options);
            EXPECT_EQ(result.exitCode, exitCode) << result.err;
            return result.err;
        };
        const std::string warning = "Warning: --dedup-field kept every entry read, because none has ";
        EXPECT_EQ(messages({"--dedup-field", "user,host"}), warning + "'user,host'.\n");
        EXPECT_EQ(messages({"--dedup-field", "user", "--dedup-field", "Host"}), warning + "'user' and 'Host'. A pair NAME=VALUE in a message is custom.NAME.\n");
        EXPECT_EQ(messages({"--dedup-field", "user", "--dedup-field", "hostname"}),
                  warning + "'user' and 'hostname'. In JSON and logfmt, the key 'hostname' is read as 'host'.\n");
        EXPECT_EQ(messages({"--dedup-field", "user", "--dedup-field", "hostname", "--input-format", "text"}), warning + "'user' and 'hostname'.\n");
        EXPECT_EQ(messages({"--input-format", "json", "--on-parse-error", "skip", "--dedup-field", "hostname", "--dedup-field", "@timestamp"},
                           {.input = R"({"hostname":"a"})" "\n"}),
                  warning + "'hostname' and '@timestamp'. In JSON and logfmt, the key 'hostname' is read as 'host'."
                            " In JSON and logfmt, the key '@timestamp' is read as 'timestamp'.\n");
        EXPECT_EQ(messages({"--dedup-field", "late"}), "");
        EXPECT_EQ(messages({"--dedup-field", "nope", "--keyword", "nothing"}, {}, mode == "--exit-code" ? 1 : 0), "");
        EXPECT_EQ(messages({}), "");
    }
}

TEST(CliDedupTest, StandardAndCustomFieldNamesInBothModes) {
    TempDir directory;
    const auto first = directory.write("first.log",
        "2026-01-01 10:00:00 INFO: One level=shared\n"
        "2026-01-01 10:00:01 INFO: Two level=other\n"
        "2026-01-01 10:00:02 ERROR: Three level=shared\n");
    const auto second = directory.write("second.log", "2026-01-01 10:00:03 ERROR: Four level=final\n");

    for (const auto& [field, expected] : {
             std::pair{"sourceFile", "One level=shared\nFour level=final\n"},
             std::pair{"LEVEL", "One level=shared\nThree level=shared\n"},
             std::pair{"custom.level", "One level=shared\nTwo level=other\nFour level=final\n"},
         }) {
        for (const bool stream : {false, true}) {
            SCOPED_TRACE(::testing::Message() << field << ' ' << stream);
            std::vector<std::string> args{first, second, "--dedup-field", field, "--text-format", "{message}"};
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args);
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, expected);
        }
    }
}

TEST(CliDedupTest, PrefixedAndPlainKeysGiveDifferentCountsInBothModes) {
    const ProgramOptions input{
        .input = "2026-01-01 10:00:00 INFO: x=\"1\" custom.x=A req=a custom.req=same\n"
                 "2026-01-01 10:00:01 INFO: x=\"1\" custom.x=B req=b custom.req=same\n",
        .env = {"TZ=UTC0"}};
    for (const auto& [key, count] : {std::pair{"custom.x", "2\n"}, {"custom.req", "1\n"}, {"req", "2\n"}}) {
        std::vector<std::string> args{"-", "--count", "--dedup-field", key};
        for (bool stream : {false, true}) {
            SCOPED_TRACE(::testing::Message() << key << ' ' << stream);
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args, input);
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, count);
        }
    }
}

TEST(CliDedupTest, RepeatedLocalHourContainsDistinctInstantsInBothModes) {
    TempDir directory;
    const auto path = directory.write("clock.log",
        "2026-11-01T01:30:00-04:00 INFO: Before the change\n"
        "2026-11-01T01:30:00-05:00 INFO: After the change\n");
    const ProgramOptions options{.env = {"TZ=America/New_York", "TZDIR"}};

    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{path, "--dedup-field", "timestamp",
            "--pattern", R"(^(\S+) ([A-Z]+): (.*)$)",
            "--field-map", "1=timestamp", "--field-map", "2=level", "--field-map", "3=message",
            "--on-parse-error", "fail", "--text-format", "{timestamp} {message}"};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "2026-11-01 01:30:00 Before the change\n2026-11-01 01:30:00 After the change\n");
    }
}

TEST(CliDedupTest, KeepLastPreservesFirstLineAndFieldsAndWarnsInStreamMode) {
    TempDir directory;
    const auto path = directory.write("app.log",
        "2026-01-01 10:00:00 INFO: First line role='admin' user=alice\n"
        "2026-01-01 10:00:01 INFO: Old value role='reader' user=bob\n"
        "2026-01-01 10:00:02 INFO: No user role=guest\n"
        "2026-01-01 10:00:03 INFO: New value role='owner' user=bob\n");
    std::vector<std::string> args{path, "--format", "ndjson", "--json-fields", "message,user,role",
        "--dedup-field", "user", "--dedup-keep-last"};
    const auto last = runProgram(args);
    ASSERT_EQ(last.exitCode, 0) << last.err;
    EXPECT_EQ(last.out,
        R"({"MESSAGE":"First line role='admin' user=alice","role":"admin","user":"alice"})" "\n"
        R"({"MESSAGE":"No user role=guest","role":"guest"})" "\n"
        R"({"MESSAGE":"New value role='owner' user=bob","role":"owner","user":"bob"})" "\n");

    args.pop_back();
    const auto first = runProgram(args);
    ASSERT_EQ(first.exitCode, 0) << first.err;
    EXPECT_EQ(first.out,
        R"({"MESSAGE":"First line role='admin' user=alice","role":"admin","user":"alice"})" "\n"
        R"({"MESSAGE":"Old value role='reader' user=bob","role":"reader","user":"bob"})" "\n"
        R"({"MESSAGE":"No user role=guest","role":"guest"})" "\n");

    args.insert(args.end(), {"--stream", "--dedup-keep-last"});
    const auto streamed = runProgram(args);
    ASSERT_EQ(streamed.exitCode, 0) << streamed.err;
    EXPECT_EQ(streamed.out, first.out);
    EXPECT_NE(streamed.err.find("Warning: --dedup-keep-last is ignored in --stream mode"), std::string::npos);
}

} // namespace
