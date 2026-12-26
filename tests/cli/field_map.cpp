// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

TEST(CliFieldMapTest, CustomTimestampFormatAndIsoFallbackInJsonOutput) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write(
        "app.log",
        "[27/Oct/2023:10:00:00] ERROR boom\n"
        "[2023-10-27T10:00:00Z] INFO iso-entry\n");

    const auto res = runProgram(
        {
            logFile,
            "--pattern", R"(^\[([^\]]+)\] (\w+) (.*)$)",
            "--field-map", "1=timestamp:%d/%b/%Y:%H:%M:%S",
            "--field-map", "2=level",
            "--field-map", "3=message",
            "--format", "json"
        },
        {.env = {"TZ=UTC"}});

    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << "stderr: " << res.err;
    auto parsed = nlohmann::json::parse(res.out);
    ASSERT_TRUE(parsed.contains("entries"));
    const auto& entries = parsed["entries"];
    ASSERT_TRUE(entries.is_array());
    ASSERT_EQ(entries.size(), 2u);

    EXPECT_EQ(entries[0]["TIMESTAMP"], "2023-10-27 10:00:00");
    EXPECT_EQ(entries[0]["LEVEL"], "ERROR");
    EXPECT_EQ(entries[0]["MESSAGE"], "boom");

    EXPECT_EQ(entries[1]["TIMESTAMP"], "2023-10-27 10:00:00");
    EXPECT_EQ(entries[1]["LEVEL"], "INFO");
    EXPECT_EQ(entries[1]["MESSAGE"], "iso-entry");
}

TEST(CliFieldMapTest, SyslogTimestampPassesStartFilter) {
    using namespace std::chrono;
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile("syslog", "Dec 26 12:00:00 host app: x\n");
    const auto decemberYear = [](system_clock::time_point now) {
        auto year = year_month_day{floor<days>(now)}.year();
        if (sys_days{year/December/26} + 12h > now + 24h) year -= years{1};
        return std::to_string(int(year));
    };
    const auto before = decemberYear(system_clock::now());

    const auto res = runCli(tmp, {
        logFile.string(),
        "--pattern", R"(^(\w{3}\s+\d{1,2} \d\d:\d\d:\d\d) (\S+) ([^:]+): (.*)$)",
        "--field-map", "1=timestamp:%b %d %H:%M:%S",
        "--field-map", "2=host", "--field-map", "3=module", "--field-map", "4=message",
        "--start", before + "-12-01", "--format", "json"
    }, {{"TZ", "UTC"}, {"HOME", tmp.path().string()}});

    ASSERT_EQ(res.exitCode, 0) << res.stderrStr;
    const auto entries = nlohmann::json::parse(res.stdoutStr).at("entries");
    ASSERT_EQ(entries.size(), 1u) << res.stderrStr;
    const auto after = decemberYear(system_clock::now());
    EXPECT_TRUE(entries[0]["TIMESTAMP"] == before + "-12-26 12:00:00" ||
                entries[0]["TIMESTAMP"] == after + "-12-26 12:00:00") << entries[0];
    EXPECT_EQ(entries[0]["MESSAGE"], "x");
}

TEST(CliFieldMapTest, NginxCombinedTimestampUsesNumericOffset) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile("access.log",
        "192.0.2.1 - - [26/Dec/2026:12:00:00 +0300] \"GET / HTTP/1.1\" 200 123 \"-\" \"client\"\n");

    const auto res = runCli(tmp, {
        logFile.string(),
        "--pattern", R"log(^(\S+) \S+ \S+ \[([^\]]+)\] "([^"]*)" (\d{3}) \S+ ".*" ".*"$)log",
        "--field-map", "1=host", "--field-map", "2=timestamp:%d/%b/%Y:%H:%M:%S %z",
        "--field-map", "3=message", "--field-map", "4=status", "--format", "json"
    }, {{"TZ", "UTC"}, {"HOME", tmp.path().string()}});

    ASSERT_EQ(res.exitCode, 0) << res.stderrStr;
    const auto entries = nlohmann::json::parse(res.stdoutStr).at("entries");
    ASSERT_EQ(entries.size(), 1u) << res.stderrStr;
    EXPECT_EQ(entries[0]["TIMESTAMP"], "2026-12-26 09:00:00");
    EXPECT_EQ(entries[0]["MESSAGE"], "GET / HTTP/1.1");
    EXPECT_EQ(entries[0]["status"], "200");
}

TEST(CliFieldMapTest, GroupIndexZeroRefusedOnCli) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("app.log", "hello\n");

    const auto res = runProgram(
        {
            logFile,
            "--pattern", R"(^(.*)$)",
            "--field-map", "0=message"
        });

    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("start at 1"), std::string::npos) << "stderr: " << res.err;

    // A valid mapping waits for EOF, so exercise the deadline with a short limit.
    ProgramOptions options;
    EXPECT_EQ(options.limit, std::chrono::seconds(20));
    options.limit = std::chrono::seconds(1);
    options.keepStdinOpen = true;
    const auto blocked = runProgram({"-", "--pattern", R"(^(.*)$)", "--field-map", "1=message"}, options);
    EXPECT_TRUE(blocked.timedOut);
    EXPECT_NE(blocked.exitCode, 1);
}

TEST(CliFieldMapTest, MissingHostsAreAbsentAndNotDeduplicated) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile("app.log", "first\n[web] second\nthird\n");
    const std::vector<std::string> args{
        logFile.string(), "--pattern", R"(^(?:\[(\w+)\] )?(.*)$)",
        "--field-map", "1=host", "--field-map", "2=message", "--count"};

    auto filtered = args;
    filtered.insert(filtered.end(), {"--expression", "host is present"});
    const auto present = runCli(tmp, filtered);
    ASSERT_EQ(present.exitCode, 0) << present.stderrStr;
    EXPECT_EQ(present.stdoutStr, "1\n");

    auto dedup = args;
    dedup.insert(dedup.end(), {"--dedup-field", "host"});
    const auto distinct = runCli(tmp, dedup);
    ASSERT_EQ(distinct.exitCode, 0) << distinct.stderrStr;
    EXPECT_EQ(distinct.stdoutStr, "3\n");
}

TEST(CliFieldMapTest, InvalidMappingsFailBeforeParsingInput) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile("app.log", "malformed\n");
    const auto missing = runCli(tmp, {logFile.string(), "--pattern", R"(^(\w+) (.*)$)", "--field-map", "3=user"});
    EXPECT_EQ(missing.exitCode, 1);
    EXPECT_TRUE(missing.stdoutStr.empty());
    EXPECT_TRUE(missing.stderrStr.contains("Configuration error"));
    EXPECT_TRUE(missing.stderrStr.contains("user"));
    EXPECT_TRUE(missing.stderrStr.contains("group 3"));
    EXPECT_TRUE(missing.stderrStr.contains("2 capture groups"));
    EXPECT_FALSE(missing.stderrStr.contains("malformed"));

    const auto invalid = runCli(tmp, {logFile.string(), "--field-map", "3=STRUCTURED_FIELD:[invalid"});
    EXPECT_EQ(invalid.exitCode, 1);
    EXPECT_TRUE(invalid.stdoutStr.empty());
    EXPECT_TRUE(invalid.stderrStr.contains("Invalid regex pattern for STRUCTURED_FIELD"));
    EXPECT_FALSE(invalid.stderrStr.contains("Warning"));
    EXPECT_FALSE(invalid.stderrStr.contains("malformed"));
}
