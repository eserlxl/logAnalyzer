// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

namespace {

std::string utcDateOffsetDays(std::time_t nowT, int dayOffset) {
    std::tm tm{};
    gmtime_r(&nowT, &tm);
    tm.tm_hour = 0;
    tm.tm_min = 0;
    tm.tm_sec = 0;
    tm.tm_mday += dayOffset;
    std::time_t shifted = timegm(&tm);
    gmtime_r(&shifted, &tm);
    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%d");
    return oss.str();
}

} // namespace

TEST(CliTimeOptionsTest, StartTodayAndYesterdayToToday) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());

    ProgramResult todayRes;
    ProgramResult yesterdayRes;
    bool sameDay = false;

    // Repeat once if UTC midnight passes between building the log and running the program.
    for (int attempt = 0; attempt < 2; ++attempt) {
        const std::time_t before = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        const std::string twoDaysAgo = utcDateOffsetDays(before, -2);
        const std::string yesterday = utcDateOffsetDays(before, -1);
        const std::string today = utcDateOffsetDays(before, 0);

        const auto logFile = tmp.write(
            "days.log",
            twoDaysAgo + " 23:59:59 INFO: two_days_ago\n" +
            yesterday + " 00:00:00 INFO: yesterday_start\n" +
            yesterday + " 23:59:59 INFO: yesterday_end\n" +
            today + " 00:00:00 INFO: today_start\n" +
            today + " 12:00:00 INFO: today_mid\n");

        todayRes = runProgram(
            {logFile, "--start", "today"},
            {.env = {"TZ=UTC"}});
        yesterdayRes = runProgram(
            {logFile, "--start", "yesterday", "--end", "today"},
            {.env = {"TZ=UTC"}});

        const std::time_t after = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        if (utcDateOffsetDays(after, 0) == today) {
            sameDay = true;
            break;
        }
    }

    ASSERT_TRUE(sameDay);
    ASSERT_EQ(todayRes.exitCode, 0) << "stderr: " << todayRes.err;
    EXPECT_EQ(todayRes.out.find("yesterday"), std::string::npos);
    EXPECT_NE(todayRes.out.find("today_start"), std::string::npos);
    EXPECT_NE(todayRes.out.find("today_mid"), std::string::npos);

    ASSERT_EQ(yesterdayRes.exitCode, 0) << "stderr: " << yesterdayRes.err;
    EXPECT_EQ(yesterdayRes.out.find("two_days_ago"), std::string::npos);
    EXPECT_NE(yesterdayRes.out.find("yesterday_start"), std::string::npos);
    EXPECT_NE(yesterdayRes.out.find("yesterday_end"), std::string::npos);
    EXPECT_EQ(yesterdayRes.out.find("today_start"), std::string::npos);
}

TEST(CliTimeOptionsTest, StartDateIncludesTheFirstEntryAfterSkippedMidnight) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const struct {
        const char* zone;
        const char* previous;
        const char* date;
    } cases[] = {
        {"Africa/Cairo", "2026-04-23", "2026-04-24"},
        {"America/Havana", "2026-03-07", "2026-03-08"},
    };
    for (const auto& [zone, previous, date] : cases) {
        SCOPED_TRACE(zone);
        const auto logFile = tmp.write("app.log",
            std::string(previous) + " 23:59:59 INFO: previous_day\n" +
            date + " 01:00:00 INFO: first_entry\n");
        const std::vector<std::string> env{std::string("TZ=") + zone, "HOME=" + tmp.path().string()};
        const auto res = runProgram({logFile, "--start", date}, {.env = env});
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_EQ(res.out.find("previous_day"), std::string::npos);
        EXPECT_NE(res.out.find("first_entry"), std::string::npos);

        const auto gap = runProgram({logFile, "--start", std::string(date) + " 00:30:00"}, {.env = env});
        EXPECT_EQ(gap.exitCode, 1);
        EXPECT_NE(gap.err.find("Unsupported time format"), std::string::npos) << gap.err;
    }
}

TEST(CliTimeOptionsTest, RepeatedHourMatchesLocalBoundsInEitherInputOrder) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const std::string before = "2026-10-25 01:59:59 INFO: before\n";
    const std::string repeated = "2026-10-25 02:00:00 INFO: repeated\n";
    for (const auto& input : {before + repeated, repeated + before}) {
        SCOPED_TRACE(input);
        const auto logFile = tmp.write("berlin.log", input);
        const auto check = [&](const char* bound, const char* time, const char* expected) {
            const auto result = runProgram({logFile, bound, time, "--text-format", "{message}"}, {.env = {"TZ=Europe/Berlin", "HOME=" + tmp.path().string()}});
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, expected) << bound << " " << time;
        };
        check("--start", "2026-10-25 02:00:00", "repeated\n");
        check("--end", "2026-10-25 02:00:00", "before\n");
        check("--start", "2026-10-25T02:00:00+02:00", "repeated\n");
        check("--start", "2026-10-25T02:00:00+01:00", "");
    }
}

TEST(CliTimeOptionsTest, ShortLocalTimesMatchWholeSecondBoundsAndTimestampFilters) {
    TempDir tmp;
    const auto logFile = tmp.write("app.log",
        "2026-01-01 00:00:59 INFO: before\n"
        "2026-01-01 00:01:00 INFO: boundary\n"
        "2026-01-01 00:01:01 INFO: after\n");
    const auto config = tmp.write("filter.json", R"({
        "filterRules": [{"field":"timestamp","op":"GTE","value":"2026-01-01 00:01"}],
        "rootFilterExpression": {"condition":{"field":"timestamp","op":"LTE","value":"2026-01-01 00:01"}}
    })");
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto check = [&](const char* option, const std::string& value, const char* expected) {
            std::vector<std::string> args{logFile, option, value, "--text-format", "{message}"};
            if (stream) args.push_back("--stream");
            const auto result = runProgram(args, {.env = {"TZ=UTC", "HOME=" + tmp.path().string()}});
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, expected) << option << " " << value;
        };
        check("--start", "2026-01-01 00:01", "boundary\nafter\n");
        check("--end", "2026-01-01 00:01", "before\n");
        check("--expression", "timestamp = '2026-01-01 00:01'", "boundary\n");
        check("--config", config, "boundary\n");
    }
}

TEST(CliTimeOptionsTest, EightDigitsMeanADateAndOtherNumbersUnixSeconds) {
    TempDir tmp;
    const auto logFile = tmp.write("app.log",
        "1970-08-23 12:00:00 INFO: seconds\n"
        "2026-01-02 23:59:59 INFO: before\n"
        "2026-01-03 00:00:00 INFO: day\n"
        "2026-01-04 00:00:00 INFO: after\n");
    const auto config = tmp.write("filter.json",
        R"({"filterRules": [{"field":"timestamp","op":"GTE","value":"20260103"}]})");
    const auto condition = tmp.write("condition.json",
        R"({"rootFilterExpression": {"condition": {"field":"timestamp","op":"GTE","value":"20260103"}}})");
    const auto numbers = tmp.write("numbers.json", R"({"rootFilterExpression": {"operator":"AND","operands":[
        {"condition": {"field":"timestamp","op":"GTE","value":-2026010}}, {"condition": {"field":"timestamp","op":"LTE","value":20260800}}]}})");
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto run = [&](std::vector<std::string> args) {
            args.insert(args.begin(), logFile);
            args.insert(args.end(), {"--text-format", "{message}"});
            if (stream) args.push_back("--stream");
            return runProgram(args, {.env = {"TZ=UTC-3", "HOME=" + tmp.path().string()}});
        };
        EXPECT_EQ(run({"--start", "20260103"}).out, "day\nafter\n");
        EXPECT_EQ(run({"--start", "20260103", "--duration", "1d"}).out, "day\n");
        EXPECT_EQ(run({"--end", "20260103"}).out, "seconds\nbefore\n");
        EXPECT_EQ(run({"--config", config}).out, "day\nafter\n");
        EXPECT_EQ(run({"--config", condition}).out, "day\nafter\n");
        EXPECT_EQ(run({"--config", numbers}).out, "seconds\n");
        EXPECT_EQ(run({"--expression", "timestamp >= 20260103 and timestamp < \"20260104\""}).out, "day\n");
        // 20260800 seconds are 1970-08-23 15:00:00 in this zone.
        for (const std::string seconds : {"+20260800", "20260800.0", "020260800"}) {
            EXPECT_EQ(run({"--end", seconds}).out, "seconds\n") << seconds;
        }
        for (const std::string seconds : {"10000000", "20260.80", "196000000"}) {
            EXPECT_EQ(run({"--start", seconds}).out, seconds.starts_with("19") ? "before\nday\nafter\n" : "seconds\nbefore\nday\nafter\n") << seconds;
        }
        // A JSON number counts seconds, a string is a date as in text.
        std::vector<std::string> json{"-", "--input-format", "json", "--text-format", "{timestamp}"};
        if (stream) json.push_back("--stream");
        std::string entries;
        for (const char* time : {"-2026010", "20260103", "20260132", "\"20260103\""}) {
            entries += std::string(R"({"timestamp":)") + time + R"(,"level":"INFO","message":"m"})" + '\n';
        }
        EXPECT_EQ(runProgram(json, {.input = entries, .env = {"TZ=UTC-3"}}).out,
                  "1969-12-08 16:13:10\n1970-08-23 14:48:23\n1970-08-23 14:48:52\n2026-01-03 00:00:00\n");
        for (const std::string wrong : {"20260230", "20261301", "19000229"}) {
            const auto result = run({"--start", wrong});
            EXPECT_EQ(result.exitCode, 1) << wrong;
            EXPECT_TRUE(result.err.contains(wrong.substr(0, 4) + '-')) << result.err;
        }
    }
}

TEST(CliTimeOptionsTest, IsoMinutesWorkInBoundsFiltersAndBothInputFormats) {
    TempDir tmp;
    const std::vector<std::string> env{"TZ=UTC-2", "HOME=" + tmp.path().string()};
    const struct {
        std::string timestamp;
        const char* local;
    } cases[] = {
        {"2026-01-01T10:30", "2026-01-01 10:30:00\n"},
        {"2026-01-01T10:30Z", "2026-01-01 12:30:00\n"},
        {"2026-01-01T10:30+03:00", "2026-01-01 09:30:00\n"},
    };
    for (const auto& [timestamp, local] : cases) {
        SCOPED_TRACE(timestamp);
        const auto text = runProgram({
            "-", "--pattern", R"(^(\S+) (.*)$)", "--field-map", "1=timestamp", "--field-map", "2=message",
            "--start", timestamp, "--text-format", "{timestamp}", "--on-parse-error", "fail"
        }, {.input = "2026-01-01T07:29:59Z early\n" + timestamp + " match\n", .env = env});
        ASSERT_EQ(text.exitCode, 0) << text.err;
        EXPECT_EQ(text.out, local);

        const auto json = runProgram({
            "-", "--input-format", "json", "--expression", "timestamp = '" + timestamp + "'",
            "--text-format", "{timestamp}", "--on-parse-error", "fail"
        }, {.input = R"({"time":")" + timestamp + R"(","level":"INFO","msg":"match"})" "\n", .env = env});
        ASSERT_EQ(json.exitCode, 0) << json.err;
        EXPECT_EQ(json.out, local);
    }
}

TEST(CliTimeOptionsTest, PatternCapturesLocalTimesWithoutMinutesOrSeconds) {
    TempDir tmp;
    const auto logFile = tmp.write("app.log", "[2026-01-01 00] hour\n[2026-01-01 00:01] minute\n");
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{logFile, "--pattern", R"(^\[([^\]]+)\] (.*)$)",
            "--field-map", "1=timestamp", "--field-map", "2=message", "--on-parse-error", "fail",
            "--text-format", "{timestamp} {message}"};
        if (stream) args.push_back("--stream");
        const auto result = runProgram(args, {.env = {"TZ=UTC", "HOME=" + tmp.path().string()}});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "2026-01-01 00:00:00 hour\n2026-01-01 00:01:00 minute\n");
    }
}

TEST(CliTimeOptionsTest, SubsecondDurationsGiveTheSameWindowFromEitherBound) {
    TempDir tmp;
    const ProgramOptions options{
        .input = "2026-01-01T00:00:00.749999999Z early\n"
                 "2026-01-01T00:00:00.750Z quarter\n"
                 "2026-01-01T00:00:00.999998999Z before\n"
                 "2026-01-01T00:00:00.999999Z last\n"
                 "2026-01-01T00:00:00.999999999Z inside\n"
                 "2026-01-01T00:00:01Z end\n",
        .env = {"TZ=UTC", "HOME=" + tmp.path().string()}};
    const auto check = [&](const char* bound, const char* time, const char* duration, const char* expected) {
        const auto result = runProgram({
            "-", "--pattern", R"(^(\S+) (.*)$)", "--field-map", "1=timestamp", "--field-map", "2=message",
            bound, time, "--duration", duration, "--text-format", "{message}", "--on-parse-error", "fail"
        }, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, expected) << bound << " " << time << " " << duration;
    };
    check("--start", "2026-01-01T00:00:00.999999Z", "1us", "last\ninside\n");
    check("--end", "2026-01-01T00:00:01Z", "1us", "last\ninside\n");
    check("--start", "2026-01-01T00:00:00.750Z", "250ms", "quarter\nbefore\nlast\ninside\n");
    check("--end", "2026-01-01T00:00:01Z", "250ms", "quarter\nbefore\nlast\ninside\n");
}

TEST(CliTimeOptionsTest, SubsecondSinceSetsTheLowerBoundWithAnExplicitEnd) {
    using namespace std::chrono;
    TempDir tmp;
    const auto now = floor<seconds>(system_clock::now()).time_since_epoch().count();
    const auto end = std::to_string(now + 120);
    const ProgramOptions options{
        .input = std::to_string(now - 1) + " old\n" + std::to_string(now + 60) + " match\n" + end + " end\n",
        .env = {"TZ=UTC", "HOME=" + tmp.path().string()}};
    for (const char* duration : {"350ms", "1us"}) {
        SCOPED_TRACE(duration);
        const auto result = runProgram({
            "-", "--pattern", R"(^(\S+) (.*)$)", "--field-map", "1=timestamp", "--field-map", "2=message",
            "--since", duration, "--end", end, "--text-format", "{message}", "--on-parse-error", "fail"
        }, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "match\n");
    }
}

TEST(CliTimeOptionsTest, SinceAloneKeepsFutureEntriesAndDropsOldOnes) {
    TempDir tmp;
    const auto logFile = tmp.write("app.log",
        "2020-01-01 00:00:00 INFO: old\n"
        "2099-01-01 00:00:00 INFO: future\n");
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{logFile, "--since", "1h", "--text-format", "{message}"};
        if (stream) args.emplace_back("--stream");
        const auto res = runProgram(args, {.env = {"TZ=UTC", "HOME=" + tmp.path().string()}});
        ASSERT_EQ(res.exitCode, 0) << res.err;
        EXPECT_TRUE(res.err.empty()) << res.err;
        EXPECT_EQ(res.out, "future\n");
    }
}

TEST(CliTimeOptionsTest, SubsecondOverflowAndCalendarUnitErrorsKeepTheirDiagnostics) {
    TempDir tmp;
    const ProgramOptions options{.env = {"TZ=UTC", "HOME=" + tmp.path().string()}};
    const auto check = [&](const char* duration, const char* message) {
        const auto result = runProgram({"-", "--start", "2262-04-11T23:47:16.854775807Z", "--duration", duration}, options);
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_EQ(result.err, message);
    };
    check("1mo", "--duration: Invalid duration format: 1mo (expected a duration like 30m, 2h, 1d)\n");
    check("1y", "--duration: Unsupported duration unit 'y' in 1y (expected a duration like 30m, 2h, 1d)\n");
    check("1us", "--duration: Time out of range: shifted timestamp exceeds representable range.\n");
    const auto since = runProgram({"-", "--since", "9223372036854776ms"}, options);
    EXPECT_EQ(since.exitCode, 1);
    EXPECT_EQ(since.err, "--since: Duration value out of range: 9223372036854776ms\n");
}

TEST(CliTimeOptionsTest, SinceOverflowFailsWithClearMessage) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("app.log", "2023-10-27 10:00:00 INFO: hello\n");

    const auto res = runProgram({logFile, "--since", "200000d"}, {.env = {"TZ=UTC"}});
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_FALSE(res.err.empty());
    EXPECT_EQ(res.err.find("Internal Error"), std::string::npos) << "stderr: " << res.err;
}

TEST(CliTimeOptionsTest, InvalidStartShowsParserMessageWithoutInternalError) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("app.log", "2023-10-27 10:00:00 INFO: hello\n");

    for (const char* text : {"not-a-timestamp", "2026-01-0112:34:56", "2026-01-010:00:00", "2026-12- 01"}) {
        SCOPED_TRACE(text);
        const auto res = runProgram({logFile, "--start", text}, {.env = {"TZ=UTC"}});
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_EQ(res.err.find("Internal Error"), std::string::npos) << "stderr: " << res.err;
        EXPECT_NE(res.err.find("Unsupported time format"), std::string::npos) << "stderr: " << res.err;
    }
}

TEST(CliTimeOptionsTest, RelativeTimeOutOfRangeAndBadUnitMessages) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("app.log", "2023-10-27 10:00:00 INFO: hello\n");

    for (const std::string& expr : {"in 250y", "99999999999 days ago"}) {
        SCOPED_TRACE(expr);
        const auto res = runProgram({logFile, "--start", expr}, {.env = {"TZ=UTC"}});
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_NE(res.err.find("--start"), std::string::npos) << res.err;
        EXPECT_NE(res.err.find("out of range"), std::string::npos) << res.err;
        EXPECT_EQ(res.err.find("Unsupported time format"), std::string::npos) << res.err;
    }

    const auto badUnit = runProgram({logFile, "--start", "5 foos ago"}, {.env = {"TZ=UTC"}});
    EXPECT_EQ(badUnit.exitCode, 1);
    EXPECT_NE(badUnit.err.find("Unsupported time format"), std::string::npos) << badUnit.err;
}

TEST(CliTimeOptionsTest, SinceDateErrorNamesStartAndAcceptedDurationForms) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("app.log", "2023-10-27 10:00:00 INFO: hello\n");

    const auto sinceRes = runProgram({logFile, "--since", "2026-12-01"}, {.env = {"TZ=UTC"}});
    EXPECT_EQ(sinceRes.exitCode, 1);
    EXPECT_NE(sinceRes.err.find("--since"), std::string::npos) << sinceRes.err;
    EXPECT_NE(sinceRes.err.find("2026-12-01"), std::string::npos) << sinceRes.err;
    EXPECT_NE(sinceRes.err.find("--start"), std::string::npos) << sinceRes.err;
    EXPECT_NE(sinceRes.err.find("30m"), std::string::npos) << sinceRes.err;
    EXPECT_NE(sinceRes.err.find("2h"), std::string::npos) << sinceRes.err;
    EXPECT_NE(sinceRes.err.find("1d"), std::string::npos) << sinceRes.err;

    const auto durRes = runProgram({logFile, "--duration", "2026-12-01"}, {.env = {"TZ=UTC"}});
    EXPECT_EQ(durRes.exitCode, 1);
    EXPECT_NE(durRes.err.find("--duration"), std::string::npos) << durRes.err;
    EXPECT_NE(durRes.err.find("2026-12-01"), std::string::npos) << durRes.err;
    EXPECT_NE(durRes.err.find("30m"), std::string::npos) << durRes.err;
    EXPECT_NE(durRes.err.find("2h"), std::string::npos) << durRes.err;
    EXPECT_NE(durRes.err.find("1d"), std::string::npos) << durRes.err;
}

TEST(CliTimeOptionsTest, UnixBoundsDistinguishMicrosecondsInTextLogs) {
    TempDir tmp;
    const auto result = runProgram({
        "-", "--pattern", R"(^(\S+) (.*)$)", "--field-map", "1=timestamp", "--field-map", "2=message",
        "--start", "1735689600.123456", "--end", "1735689600.123457", "--text-format", "{timestamp} {message}"
    }, {.input = "1735689600.123455 early\n1735689600.123456 hi\n1735689600.123457 late\n",
        .env = {"TZ=UTC", "HOME=" + tmp.path().string()}});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_TRUE(result.err.empty()) << result.err;
    EXPECT_EQ(result.out, "2025-01-01 00:00:00 hi\n");
}

TEST(CliTimeOptionsTest, UnixTimestampFilterMatchesJsonStringsAndNumbers) {
    TempDir tmp;
    const auto result = runProgram({
        "-", "--input-format", "json", "--expression", "timestamp = '1735689600.125'", "--text-format", "{message}"
    }, {.input = R"({"time":"1735689600.125","level":"INFO","msg":"string"})" "\n"
                 R"({"time":1735689600.125,"level":"INFO","msg":"number"})" "\n"
                 R"({"time":1735689600125,"level":"INFO","msg":"millis"})" "\n"
                 R"({"time":1735689600,"level":"INFO","msg":"seconds"})" "\n",
        .env = {"TZ=UTC", "HOME=" + tmp.path().string()}});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_TRUE(result.err.empty()) << result.err;
    EXPECT_EQ(result.out, "string\nnumber\nmillis\n");
}

TEST(CliTimeOptionsTest, WholeSecondOutputMatchesBucketsAcrossTheEpoch) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write("epoch.log",
        "1969-12-31T23:59:59.5Z before\n"
        "1970-01-01T00:00:00.5Z after\n");
    const auto stats = tmp.path() / "stats.json";
    for (const char* format : {"text", "csv", "json", "ndjson", "xml"}) {
        SCOPED_TRACE(format);
        std::filesystem::remove(stats);
        const auto result = runProgram({
            logFile, "--pattern", R"(^(\S+) (.+)$)", "--field-map", "1=timestamp",
            "--field-map", "2=message", "--format", format, "--on-parse-error", "fail",
            "--stats", "time_bucket_histogram:1", "--stats-output", stats.string()
        }, {.env = {"TZ=UTC", "HOME=" + tmp.path().string()}});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.out.contains("1969-12-31 23:59:59")) << result.out;
        EXPECT_TRUE(result.out.contains("1970-01-01 00:00:00")) << result.out;
        const auto report = nlohmann::json::parse(std::ifstream(stats));
        EXPECT_EQ(report.at("buckets"), (nlohmann::json{
            {{"start_time", -1}, {"count", 1}}, {{"start_time", 0}, {"count", 1}}
        }));
    }
}

TEST(CliTimeOptionsTest, FractionalSecondsAndCompactOffsetsViaFieldMap) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.write(
        "frac.log",
        "[2023-10-27T10:00:00.123Z] INFO dot_ms\n"
        "[2023-10-27 10:00:00,456] INFO comma_ms\n"
        "[2023-10-27T13:00:00+0300] WARN compact_offset\n");

    const auto res = runProgram(
        {
            logFile,
            "--pattern", R"(^\[([^\]]+)\] (\w+) (.*)$)",
            "--field-map", "1=timestamp",
            "--field-map", "2=level",
            "--field-map", "3=message",
            "--format", "json"
        },
        {.env = {"TZ=UTC"}});

    ASSERT_EQ(res.exitCode, 0) << "stderr: " << res.err;
    auto parsed = nlohmann::json::parse(res.out);
    ASSERT_TRUE(parsed.contains("entries"));
    const auto& entries = parsed["entries"];
    ASSERT_EQ(entries.size(), 3u);
    EXPECT_EQ(entries[0]["TIMESTAMP"], "2023-10-27 10:00:00");
    EXPECT_EQ(entries[1]["TIMESTAMP"], "2023-10-27 10:00:00");
    EXPECT_EQ(entries[2]["TIMESTAMP"], "2023-10-27 10:00:00");

    // Verify sub-second precision is preserved by filtering between .100 and .200.
    const auto filtered = runProgram(
        {
            logFile,
            "--pattern", R"(^\[([^\]]+)\] (\w+) (.*)$)",
            "--field-map", "1=timestamp",
            "--field-map", "2=level",
            "--field-map", "3=message",
            "--start", "2023-10-27T10:00:00.100Z",
            "--end", "2023-10-27T10:00:00.200Z"
        },
        {.env = {"TZ=UTC"}});
    ASSERT_EQ(filtered.exitCode, 0) << "stderr: " << filtered.err;
    EXPECT_NE(filtered.out.find("dot_ms"), std::string::npos);
    EXPECT_EQ(filtered.out.find("comma_ms"), std::string::npos);
    EXPECT_EQ(filtered.out.find("compact_offset"), std::string::npos);
}
