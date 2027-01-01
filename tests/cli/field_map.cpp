// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

TEST(CliFieldMapTest, DefaultLayoutPreservesMappedBytesAndReportsEmbeddedCarriageReturn) {
    using namespace std::string_literals;
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto input = "2026-12-01 12:34:56 NOTICE: x=7\0more\t\r\n"
                       "2026-12-02 12:34:56 INFO: \n"
                       "2026-12-03 12:34:56 INFO: no\ryes\n"s;
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{"-", "--field-map", "1=clock", "--field-map", "2=module",
            "--field-map", "3=message", "--format", "ndjson", "--json-fields", "clock,module,message,x"};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, {.input = input, .env = {"HOME=" + tmp.path().string(), "TZ=UTC0"}});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out,
            R"({"MESSAGE":"x=7\u0000more\t","MODULE":"NOTICE","clock":"2026-12-01 12:34:56","x":"7\u0000more"})" "\n"
            R"({"MESSAGE":"","MODULE":"INFO","clock":"2026-12-02 12:34:56"})" "\n");
        EXPECT_TRUE(result.err.contains("line 3 in stdin")) << result.err;
        EXPECT_TRUE(result.err.contains("INFO: no\\ryes")) << result.err;
    }
}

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

TEST(CliFieldMapTest, TimestampAndLevelAlternativesWorkInEitherMappingOrder) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const ProgramOptions input{
        .input = "2026-01-01 10:00:00 ERROR: hi\n[02/Jan/2026:11:12:13] [INFO]: bye\n",
        .env = {"TZ=UTC0", "HOME=" + tmp.path().string()}};
    for (bool stream : {false, true}) {
        for (bool reverse : {false, true}) {
            for (const char* action : {"warn", "fail"}) {
                SCOPED_TRACE(::testing::Message() << stream << " " << reverse << " " << action);
                std::vector<std::string> args{"-", "--on-parse-error", action,
                    "--pattern", R"(^(?:(\d.{18})|\[([^\]]+)\]) (?:([A-Z]+)|\[([A-Z]+)\]): (.*)$)",
                    "--field-map", reverse ? "2=timestamp:%d/%b/%Y:%H:%M:%S" : "1=timestamp",
                    "--field-map", reverse ? "1=timestamp" : "2=timestamp:%d/%b/%Y:%H:%M:%S",
                    "--field-map", reverse ? "4=level" : "3=level",
                    "--field-map", reverse ? "3=level" : "4=level", "--field-map", "5=message"};
                if (stream) args.emplace_back("--stream");
                const auto result = runProgram(args, input);
                ASSERT_EQ(result.exitCode, 0) << result.err;
                EXPECT_EQ(result.out, "2026-01-01 10:00:00 ERROR: hi\n2026-01-02 11:12:13 INFO: bye\n");
                EXPECT_TRUE(result.err.empty()) << result.err;
            }
        }
    }
}

TEST(CliFieldMapTest, PaddedLevelsAndLineNumbersAreRead) {
    // The layout of %-5p and %5p in Log4j, and of %(lineno)4d in Python.
    const std::string input = "2026-03-02 09:15:01 [INFO ] [app.py:   7] start\n"
                              "2026-03-02 09:15:02 [ WARN] [app.py:  42] low disk\n"
                              "2026-03-02 09:15:03 [AUDIT ] [app.py:1042] login\n";
    std::vector<std::string> args{"-", "--pattern", R"(^(\S+ \S+) \[([^\]]+)\] \[([^:]+):([^\]]+)\] (.*)$)",
        "--field-map", "1=timestamp", "--field-map", "2=level", "--field-map", "3=source", "--field-map", "4=line",
        "--field-map", "5=message", "--map-level", "AUDIT=ERROR", "--min-level", "WARN", "--on-parse-error", "fail",
        "--format", "ndjson", "--json-fields", "level,line,message"};
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, {.input = input});
        EXPECT_EQ(result.exitCode, 0);
        EXPECT_EQ(result.err, "");
        EXPECT_EQ(result.out, "{\"LEVEL\":\"WARNING\",\"LINE_NUMBER\":42,\"MESSAGE\":\"low disk\"}\n"
                              "{\"LEVEL\":\"ERROR\",\"LINE_NUMBER\":1042,\"MESSAGE\":\"login\"}\n");
    }
}

TEST(CliFieldMapTest, WarnsAboutMappingsAndPatternsThatMeanSomethingElse) {
    TempDir tmp;
    const auto log = tmp.write("app.log", "[03.07.2026 10:15:00] one\n");
    const auto config = tmp.write("config.json", R"json({
        "lineParsePattern": "^\\[([^\\]]+)\\] (.*)$",
        "fieldMappings": [{"field": "when", "groupIndex": 1, "formats": ["%d.%m.%Y %H:%M:%S"]}, {"field": "message", "groupIndex": 2}],
        "rootFilterExpression": {"condition": {"field": "message", "op": "REGEX", "value": "^[^]]+$"}}
    })json");
    const auto warnings = [&](std::vector<std::string> args) {
        args.insert(args.begin(), log);
        const auto result = runProgram(args, {.env = {"HOME=" + tmp.path().string()}});
        EXPECT_EQ(result.exitCode, 0) << result.err;
        return result.err;
    };
    const auto map = [&](const std::string& mapping, const std::string& pattern = R"(^\[([^\]]+)\] (.*)$)") {
        return warnings({"--pattern", pattern, "--field-map", mapping, "--field-map", "2=message"});
    };
    EXPECT_EQ(map("1=timestamp:%d.%m.%Y %H:%M:%S"), "");
    EXPECT_EQ(map("1=timestamp:%d.%m.%Y %H:%M:%S.%f"), "Warning: Failed to parse line 1 in " + log +
              ": The time '03.07.2026 10:15:00' does not exist or does not match '%d.%m.%Y %H:%M:%S.%f'\n");
    EXPECT_EQ(map("1=structured_field:([0-9]+)[.]([0-9]+)"), "");
    EXPECT_TRUE(map(R"(2=structured_field:(\w+)=\[([^]]*)\])").starts_with(R"(Warning: [^] in the pattern '(\w+)=\[([^]]*)\]')"));
    EXPECT_EQ(map("1=when"), "");
    EXPECT_EQ(map("1=when:%d.%m.%Y %H:%M:%S"),
              "Warning: The format '%d.%m.%Y %H:%M:%S' has no effect. Only the fields timestamp and structured_field use one.\n");
    EXPECT_EQ(map("1=host:%d"), "Warning: The format '%d' has no effect. Only the fields timestamp and structured_field use one.\n");
    for (const std::string format : {"%d.%M.%Y %H:%M:%S", "%d.%M.%Y %T", "%d.%M.%Y", "%Y-%M-%d %T", "%e/%M %T", "%M/%y", "%d.%m.%Y %H:%m:%S",
                                     "%d.%M.%Y %H:%m:%S", "%F %I:%m %p", "%H%m%S", "%d.%m.%Y %H Uhr %m", "%d %b %Y %H:%m", "%D %T %M", "%M-%F %R",
                                     "%d.%M. %H:%M", "%d.%M. %T", "%d.%M. %R", "%H:%m %d.%m.%Y", "%H:%m %d %b %Y", "%b %d %m:%S", "%Od.%OM.%y"}) {
        EXPECT_TRUE(map("1=time:" + format).starts_with(
            "Warning: The time format '" + format + "' seems to mix up %m, the month, and %M, the minute.\n")) << format;
    }
    for (const std::string format : {"%H:%M %d.%m.%Y", "%d/%b/%Y:%H:%M:%S %z", "%Hh%M, %e %B %Y", "%OH:%OM %Od.%Om.%y", "%M:%S", "%y%m%d %H%M%S", "%F %T",
                                     "%D %I:%M %p", "%H:%M:%S %m/%d", "%Y-%jT%k:%M", "%s", "%Y년 %m월 %d일 %H시 %M분", "%d %b %Y %I %p %M", "%M %H %d %m",
                                     "%H %m/%d/%Y", "%d.%m. %H Uhr %M", "%F %H%z:%M",
                                     "%d.%m.%Y (%b) %H:%M", "%m (%b) %d %R", "%b (%m) %d %T", "%D (%B) %T", "%d%t%m%t%Y %H:%M", "%d%n%m%n%Y %H:%M", "%H%%%M %d.%m.%Y"}) {
        EXPECT_FALSE(map("1=time:" + format).contains("seems to mix up")) << format;
    }

    const auto anyCharacter = [](const std::string& pattern, const std::string& end = ".\n") {
        return "Warning: [^] in the pattern '" + pattern + "' matches any character. Write [^\\]] for all but ]" + end;
    };
    EXPECT_TRUE(map("1=when", R"(^\[([^]]+)\] (.*)$)").starts_with(anyCharacter(R"(^\[([^]]+)\] (.*)$)")));
    for (const std::string option : {"--regex", "--exclude-regex"}) {
        EXPECT_TRUE(warnings({option, "a[^]]b"}).starts_with(anyCharacter("a[^]]b"))) << option;
    }
    EXPECT_TRUE(warnings({"--multiline-start-pattern", R"(a[^]"]b)"}).starts_with(anyCharacter(R"(a[^]"]b)")));
    for (const std::string pattern : {"a[^],]b", "a[^]}]b", "a[^]\\s]b", "a[^][]b", "a[^][:space:]]b"}) {
        EXPECT_TRUE(warnings({"--regex", pattern}).starts_with(anyCharacter(pattern))) << pattern;
    }
    // Any text, also over several lines
    for (const std::string pattern : {R"(\[([^]*?)\])", R"(\[([^]*?)])", R"(a[^](b)])", R"(a[^]{1,40}\])", R"(a[^](b)\])", R"([[^](a)\])", R"(a[^][b-d]\])", R"(a[^]\])"}) {
        EXPECT_FALSE(warnings({"--regex", pattern}).contains("any character")) << pattern;
    }
    EXPECT_TRUE(warnings({"--expression", "message regex 'a[^]]b'"}).starts_with(anyCharacter("a[^]]b")));
    EXPECT_EQ(warnings({"--config", config}),
              "Warning: The format '%d.%m.%Y %H:%M:%S' has no effect. Only the fields timestamp and structured_field use one.\n" +
              anyCharacter("^[^]]+$", ", or [^\\\\]] in a JSON file.\n"));
    // JSON input does not use the pattern and the mappings.
    EXPECT_EQ(runProgram({"-", "--config", config, "--input-format", "json", "--on-parse-error", "skip"}, {.input = "{}\n"}).err,
              anyCharacter("^[^]]+$", ", or [^\\\\]] in a JSON file.\n"));
}

TEST(CliFieldMapTest, ImpossibleCompactTimestampsFailInsteadOfBecomingUnixSeconds) {
    TempDir dir;
    const std::vector<std::string> args{"-", "--stream", "--pattern", "^(.*)$", "--field-map", "1=timestamp:%Y%m%d%H",
                                        "--on-parse-error", "fail", "--text-format", "{timestamp}"};
    const std::vector<std::string> env{"HOME=" + dir.path().string(), "TZ=Europe/Berlin"};
    for (const std::string text : {"2026032902", "2026022910"}) {
        const auto result = runProgram(args, {.input = text + "\n", .env = env});
        EXPECT_EQ(result.exitCode, 1) << text;
        EXPECT_TRUE(result.out.empty()) << result.out;
        EXPECT_TRUE(result.err.contains("line 1")) << result.err;
        EXPECT_TRUE(result.err.contains(text)) << result.err;
    }
    const auto valid = runProgram(args, {.input = "2026032901\n2026032903\n1700000000\n", .env = env});
    EXPECT_EQ(valid.exitCode, 0) << valid.err;
    EXPECT_EQ(valid.out, "2026-03-29 01:00:00\n2026-03-29 03:00:00\n2023-11-14 23:13:20\n");
}

TEST(CliFieldMapTest, ExplicitSecondsAndOrdinalDates) {
    const auto read = [](const std::string& input, const std::vector<std::string>& formats) {
        std::vector<std::string> args{"-", "--stream", "--pattern", "^(.*)$", "--on-parse-error", "fail",
                                      "--text-format", "{timestamp}"};
        for (const auto& format : formats) args.insert(args.end(), {"--field-map", "1=timestamp:" + format});
        return runProgram(args, {.input = input, .env = {"TZ=UTC0"}});
    };
    for (const auto& formats : {std::vector<std::string>{"%s"}, {"%s", "%Y%m%d%H"}, {"%Y%m%d%H", "%s"}}) {
        const auto seconds = read("1701022900\n-1\n", formats);
        EXPECT_EQ(seconds.exitCode, 0) << seconds.err;
        EXPECT_EQ(seconds.out, "2023-11-26 18:21:40\n1969-12-31 23:59:59\n");
        EXPECT_EQ(seconds.err, "");
    }
    const auto ordinal = read("2024366\n2026366\n", {"%Y%j"});
    EXPECT_EQ(ordinal.exitCode, 1);
    EXPECT_EQ(ordinal.out, "2024-12-31 00:00:00\n");
    EXPECT_TRUE(ordinal.err.contains("line 2") && ordinal.err.contains("2026366")) << ordinal.err;
}

TEST(CliFieldMapTest, OneGroupAcceptsSeveralTimeFormatsInAnyOrder) {
    const ProgramOptions options{
        .input = "2026-01-01 10:00:00 ERROR: hi\n02/Jan/2026:11:12:13 INFO: bye\n2026-01-03 10:00:00 UTC INFO: end\n",
        .env = {"TZ=EST5"}};
    std::vector<std::string> formats{"%Y-%m-%d %H:%M:%S", "%Y-%m-%d %H:%M:%S %Z", "%d/%b/%Y:%H:%M:%S"};
    do {
        std::vector<std::string> args{"-", "--on-parse-error", "fail", "--pattern", R"(^(\S.*?) ([A-Z]+): (.*)$)",
            "--field-map", "2=level", "--field-map", "3=message"};
        for (const auto& format : formats) args.insert(args.end(), {"--field-map", "1=timestamp:" + format});
        SCOPED_TRACE(args.back());
        const auto result = runProgram(args, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "2026-01-01 10:00:00 ERROR: hi\n2026-01-02 11:12:13 INFO: bye\n2026-01-03 05:00:00 INFO: end\n");
    } while (std::ranges::next_permutation(formats).found);
}

TEST(CliFieldMapTest, LastTimeFormatWinsForAnAmbiguousDate) {
    const ProgramOptions options{.input = "01/02/2026 INFO: hi\n", .env = {"TZ=UTC"}};
    const auto run = [&](const char* first, const char* second) {
        return runProgram({
            "-", "--on-parse-error", "fail", "--pattern", R"(^(\S+) ([A-Z]+): (.*)$)",
            "--field-map", std::string("1=timestamp:") + first,
            "--field-map", std::string("1=timestamp:") + second,
            "--field-map", "2=level", "--field-map", "3=message",
            "--text-format", "{timestamp:%Y-%m-%d}"
        }, options);
    };
    const auto monthFirst = run("%d/%m/%Y", "%m/%d/%Y");
    ASSERT_EQ(monthFirst.exitCode, 0) << monthFirst.err;
    EXPECT_TRUE(monthFirst.err.empty()) << monthFirst.err;
    EXPECT_EQ(monthFirst.out, "2026-01-02\n");

    const auto dayFirst = run("%m/%d/%Y", "%d/%m/%Y");
    ASSERT_EQ(dayFirst.exitCode, 0) << dayFirst.err;
    EXPECT_TRUE(dayFirst.err.empty()) << dayFirst.err;
    EXPECT_EQ(dayFirst.out, "2026-02-01\n");
}

TEST(CliFieldMapTest, ConfiguredYearFormatsWorkInEitherOrder) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("dates.log", "26-12-25\n2026-12-25\n");
    const auto invalid = tmp.write("invalid.log", "9999-12-31\n");
    const std::vector<std::string> env{"TZ=UTC", "HOME=" + tmp.path().string()};
    for (const auto& formats : {nlohmann::json{"%Y-%m-%d", "%y-%m-%d"}, nlohmann::json{"%y-%m-%d", "%Y-%m-%d"}}) {
        SCOPED_TRACE(formats.dump());
        const nlohmann::json config = {
            {"lineParsePattern", "^(.+)$"},
            {"fieldMappings", {{{"field", "timestamp"}, {"groupIndex", 1}, {"formats", formats}}}},
            {"parserErrorAction", "fail"}
        };
        const auto path = tmp.write("config.json", config.dump());
        const auto result = runProgram({logFile, "--config", path, "--text-format", "{timestamp}"}, {.env = env});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "2026-12-25 00:00:00\n2026-12-25 00:00:00\n");
        const auto failed = runProgram({invalid, "--config", path}, {.env = env});
        EXPECT_EQ(failed.exitCode, 1);
        EXPECT_TRUE(failed.err.contains("out of range")) << failed.err;
    }
}

TEST(CliFieldMapTest, SyslogLinesOfBothLayoutsPassTheStartFilter) {
    using namespace std::chrono;
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto decemberYear = [] {
        const auto now = system_clock::now();
        auto year = year_month_day{floor<days>(now)}.year();
        if (sys_days{year/December/6} + 12h > now + 24h) year -= years{1};
        return std::to_string(int(year));
    };
    const auto year = decemberYear();
    const auto logFile = tmp.write("syslog", "Dec  6 11:59:59 host sshd[41]: early\n" +
                                             year + "-12-06T14:59:59+03:00 host postfix/smtpd[41]: early\n"
                                             "Dec  6 12:00:00 host sshd[42]: x: [1]\n"
                                             "Dec  6 12:00:00 host kernel: [12.5] y\n"
                                             "Dec  6 12:00:00 host sssd[be[home]]: up\n" +
                                             year + "-12-06T15:00:02.123456+03:00 host postfix/smtpd[43]: z\n");

    const auto res = runProgram({
        logFile,
        "--pattern", R"(^(\w{3}\s+\d+ \d\d:\S+|[\d-]+T\S+) (\S+) ([^:]+?)(?:\[(\d+)\])?: (.*)$)",
        "--field-map", "1=timestamp:%b %d %H:%M:%S",
        "--field-map", "2=host", "--field-map", "3=module", "--field-map", "4=id", "--field-map", "5=message",
        "--start", year + "-12-06 12:00:00", "--text-format", "{timestamp}|{host}|{module}|{id}|{message}"
    }, {.env = {"TZ=UTC", "HOME=" + tmp.path().string()}});

    if (decemberYear() != year) GTEST_SKIP() << "The guess of the year changed while the test ran.";
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_TRUE(res.err.empty()) << res.err;
    EXPECT_EQ(res.out, year + "-12-06 12:00:00|host|sshd|42|x: [1]\n" +
                       year + "-12-06 12:00:00|host|kernel||[12.5] y\n" +
                       year + "-12-06 12:00:00|host|sssd[be[home]]||up\n" +
                       year + "-12-06 12:00:02|host|postfix/smtpd|43|z\n");
}

TEST(CliFieldMapTest, ApacheErrorFallsInExactlyOneMicrosecondInBothModes) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("error.log",
        "[Sun Dec 06 10:03:00.123456 2026] [core:error] access denied\n"
        "[Sun Dec 06 10:03:00 2026] [core:error] whole second\n");
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto check = [&](const char* start, const char* end, const char* count) {
            SCOPED_TRACE(start);
            std::vector<std::string> args{
                logFile, "--pattern", R"(^\[([^\]]+)\] \[([^:]+):(\w+)\] (.*)$)",
                "--field-map", "1=timestamp:%a %b %d %H:%M:%S %Y", "--field-map", "2=module",
                "--field-map", "3=level", "--field-map", "4=message", "--on-parse-error", "fail",
                "--start", std::string("2026-12-06T10:03:00.") + start + "Z",
                "--end", std::string("2026-12-06T10:03:00.") + end + "Z", "--count"
            };
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args, {.env = {"TZ=UTC", "HOME=" + tmp.path().string()}});
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, count);
        };
        check("123455", "123456", "0\n");
        check("123456", "123457", "1\n");
        check("123457", "123458", "0\n");
        check("000000", "000001", "1\n");
    }
}

TEST(CliFieldMapTest, PostgresZoneNamesRequireUtcOrGmt) {
    TempDir tmp;
    const std::vector<std::string> env{"TZ=Asia/Kathmandu", "HOME=" + tmp.path().string()};
    const std::vector<std::string> args{
        "-", "--pattern", R"(^\[(.+)\] (.*)$)", "--field-map", "1=timestamp:%Y-%m-%d %H:%M:%S %Z",
        "--field-map", "2=message", "--on-parse-error", "fail", "--text-format", "{message}",
        "--expression", "timestamp = '2026-01-01T00:00:00.123Z'"};
    const auto result = runProgram(args, {
        .input = "[2026-01-01 00:00:00.123 UTC] first\n[2026-01-01 00:00:00.123 GMT] second\n",
        .env = env});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, "first\nsecond\n");
    for (const char* suffix : {" CET", " utc x", ""}) {
        const auto text = std::string("2026-01-01 00:00:00.123") + suffix;
        SCOPED_TRACE(text);
        const auto invalid = runProgram(args, {.input = "[" + text + "] invalid\n", .env = env});
        EXPECT_EQ(invalid.exitCode, 1);
        EXPECT_TRUE(invalid.err.contains(text)) << invalid.err;
    }
}

TEST(CliFieldMapTest, NginxCombinedTimestampUsesNumericOffset) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("access.log",
        "192.0.2.1 - - [26/Dec/2026:12:00:00 +0300] \"GET / HTTP/1.1\" 200 123 \"-\" \"client\"\n");

    const auto res = runProgram({
        logFile,
        "--pattern", R"log(^(\S+) \S+ \S+ \[([^\]]+)\] "([^"]*)" (\d{3}) \S+ ".*" ".*"$)log",
        "--field-map", "1=host", "--field-map", "2=timestamp:%d/%b/%Y:%H:%M:%S %z",
        "--field-map", "3=message", "--field-map", "4=status", "--format", "json"
    }, {.env = {"TZ=UTC", "HOME=" + tmp.path().string()}});

    ASSERT_EQ(res.exitCode, 0) << res.err;
    const auto entries = nlohmann::json::parse(res.out).at("entries");
    ASSERT_EQ(entries.size(), 1u) << res.err;
    EXPECT_EQ(entries[0]["TIMESTAMP"], "2026-12-26 09:00:00");
    EXPECT_EQ(entries[0]["MESSAGE"], "GET / HTTP/1.1");
    EXPECT_EQ(entries[0]["status"], "200");
}

TEST(CliFieldMapTest, NamedCaptureOverridesMessagePairInBothOrdersAndModes) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto mapped = tmp.write("mapped.log", "a=1|2\na=2|1\n");
    const auto inferred = tmp.write("message.log", "a=1 a=2\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args{"--format", "ndjson", "--json-fields", "line,a", "--expression", "a = 2"};
        if (stream) args.emplace_back("--stream");
        for (bool messageFirst : {false, true}) {
            SCOPED_TRACE(::testing::Message() << "stream=" << stream << " messageFirst=" << messageFirst);
            auto options = args;
            options.insert(options.end(), {mapped, "--pattern", R"((.*)\|(.))",
                "--field-map", messageFirst ? "1=msg" : "2=a", "--field-map", messageFirst ? "2=a" : "1=msg"});
            const auto result = runProgram(options);
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, R"({"LINE_NUMBER":1,"a":"2"})" "\n");
        }
        args.insert(args.end(), {inferred, "--pattern", "(.*)", "--field-map", "1=msg"});
        const auto result = runProgram(args);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, R"({"LINE_NUMBER":1,"a":"2"})" "\n");
    }
}

TEST(CliFieldMapTest, SeveralMappingsOfOneFieldReplaceTheConfiguredOnes) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto config = tmp.write("fields.json",
        R"({"fieldMappings":[{"field":"a","groupIndex":1},{"field":"a","groupIndex":2}]})");
    const ProgramOptions options{.input = "1|2\n3\n"};
    for (const char* mode : {"--count=false", "--stream"}) {
        std::vector<std::string> args{"-", "--pattern", R"((\d)(?:\|(\d))?)", "--field-map", "1=a",
                                      "--format", "ndjson", "--json-fields", "a", mode};
        const auto replaced = runProgram([&] { auto a = args; a.insert(a.end(), {"--config", config}); return a; }(), options);
        EXPECT_EQ(replaced.exitCode, 0) << replaced.err;
        EXPECT_EQ(replaced.out, "{\"a\":\"1\"}\n{\"a\":\"3\"}\n") << replaced.err;
        // An optional group without a match leaves the field empty, not to the configured group 1.
        const auto absent = runProgram([&] { auto a = args; a[4] = "2=a"; a.insert(a.end(), {"--config", config}); return a; }(), options);
        EXPECT_EQ(absent.exitCode, 0) << absent.err;
        EXPECT_EQ(absent.out, "{\"a\":\"2\"}\n{}\n") << absent.err;
        args.insert(args.end(), {"--field-map", "2=a"});
        const auto both = runProgram(args, options);
        EXPECT_EQ(both.exitCode, 0) << both.err;
        EXPECT_EQ(both.out, "{\"a\":\"2\"}\n{\"a\":\"3\"}\n") << both.err;
    }
}

TEST(CliFieldMapTest, StructuredCaptureExportsJsonWithoutAPattern) {
    TempDir tmp;
    const auto log = tmp.write("app.log", "2026-01-01 10:00:01 INFO: {\"x\":1}\n");
    const auto config = tmp.write("config.json",
        R"({"fieldMappings":[{"field":"structured_field","groupIndex":3}]})");
    for (const bool fromFile : {false, true}) {
        SCOPED_TRACE(fromFile);
        const auto res = runProgram({log, fromFile ? "--config" : "--field-map",
            fromFile ? config : "3=structured_field", "--format", "json", "--json-fields", "structured_field"});
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(nlohmann::json::parse(res.out).at("entries"),
                  nlohmann::json::parse(R"([{"STRUCTURED_FIELD":{"x":1}}])"));
    }
}

TEST(CliFieldMapTest, StructuredCaptureExtractsKeysOnlyWithAPattern) {
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{"-", "--format", "ndjson", "--json-fields", "structured_field,x",
                                      "--field-map", "3=structured_field"};
        if (stream) args.insert(args.begin(), "--stream");
        const ProgramOptions options{.input = "2026-01-01 10:00:01 INFO: x=1\n"};
        const auto raw = runProgram(args, options);
        ASSERT_EQ(raw.exitCode, 0) << raw.err;
        EXPECT_EQ(raw.out, R"({"STRUCTURED_FIELD":"x=1"})" "\n");

        args.back() += ":";
        const auto blank = runProgram(args, options);
        EXPECT_EQ(blank.exitCode, 1);
        EXPECT_TRUE(blank.err.contains("non-empty regex format")) << blank.err;

        args.back() += "(x)=(.)";
        const auto parsed = runProgram(args, options);
        ASSERT_EQ(parsed.exitCode, 0) << parsed.err;
        EXPECT_EQ(parsed.out, R"({"STRUCTURED_FIELD":"x=1","x":"1"})" "\n");
    }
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
}

TEST(CliFieldMapTest, MissingHostsAreAbsentAndNotDeduplicated) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("app.log", "first\n[web] second\nthird\n");
    const std::vector<std::string> args{
        logFile, "--pattern", R"(^(?:\[(\w+)\] )?(.*)$)",
        "--field-map", "1=host", "--field-map", "2=message", "--count"};

    auto filtered = args;
    filtered.insert(filtered.end(), {"--expression", "host is present"});
    const auto present = runProgram(filtered);
    ASSERT_EQ(present.exitCode, 0) << present.err;
    EXPECT_EQ(present.out, "1\n");

    auto dedup = args;
    dedup.insert(dedup.end(), {"--dedup-field", "host"});
    const auto distinct = runProgram(dedup);
    ASSERT_EQ(distinct.exitCode, 0) << distinct.err;
    EXPECT_EQ(distinct.out, "3\n");
}

TEST(CliFieldMapTest, InvalidMappingsFailBeforeParsingInput) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("app.log", "malformed\n");
    const auto missing = runProgram({logFile, "--pattern", R"(^(\w+) (.*)$)", "--field-map", "3=user"});
    EXPECT_EQ(missing.exitCode, 1);
    EXPECT_TRUE(missing.out.empty());
    EXPECT_TRUE(missing.err.contains("Configuration error"));
    EXPECT_TRUE(missing.err.contains("user"));
    EXPECT_TRUE(missing.err.contains("group 3"));
    EXPECT_TRUE(missing.err.contains("2 capture groups"));
    EXPECT_FALSE(missing.err.contains("malformed"));

    const auto invalid = runProgram({logFile, "--field-map", "3=STRUCTURED_FIELD:[invalid"});
    EXPECT_EQ(invalid.exitCode, 1);
    EXPECT_TRUE(invalid.out.empty());
    EXPECT_TRUE(invalid.err.contains("Invalid regex pattern for STRUCTURED_FIELD"));
    EXPECT_FALSE(invalid.err.contains("Warning"));
    EXPECT_FALSE(invalid.err.contains("malformed"));

    for (const std::string list : {"1=timestamp,2=level,3=message", "1=timestamp:%Y-%m-%d %H:%M:%S, 2 =level"}) {
        const auto refused = runProgram({logFile, "--field-map", list});
        EXPECT_EQ(refused.exitCode, 1);
        EXPECT_EQ(refused.err, "Invalid field map '" + list + "'. Repeat --field-map for each group.\n");
    }
}
