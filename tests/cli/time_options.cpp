// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

struct CliResult {
    int exitCode = -1;
    std::string stdoutStr;
    std::string stderrStr;
};

std::string readWholeFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

class TempDir {
public:
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "loganalyzer_time_XXXXXX").string();
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        char* created = ::mkdtemp(buf.data());
        if (created) {
            dir_ = created;
        }
    }

    ~TempDir() {
        if (!dir_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dir_, ec);
        }
    }

    const std::filesystem::path& path() const { return dir_; }

    std::filesystem::path writeFile(const std::string& name, const std::string& content) const {
        auto filePath = dir_ / name;
        std::ofstream ofs(filePath, std::ios::binary);
        ofs << content;
        return filePath;
    }

private:
    std::filesystem::path dir_;
};

CliResult runCli(const TempDir& tmp,
                 const std::vector<std::string>& args,
                 const std::vector<std::pair<std::string, std::string>>& env = {}) {
    const auto outPath = tmp.path() / "stdout.txt";
    const auto errPath = tmp.path() / "stderr.txt";

    pid_t pid = ::fork();
    if (pid == 0) {
        int outFd = ::open(outPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int errFd = ::open(errPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (outFd >= 0) {
            ::dup2(outFd, STDOUT_FILENO);
            ::close(outFd);
        }
        if (errFd >= 0) {
            ::dup2(errFd, STDERR_FILENO);
            ::close(errFd);
        }
        for (const auto& [k, v] : env) {
            ::setenv(k.c_str(), v.c_str(), 1);
        }

        std::vector<char*> argv;
        std::string exe = LOGANALYZER_EXECUTABLE;
        argv.push_back(exe.data());
        std::vector<std::string> ownedArgs = args;
        for (auto& a : ownedArgs) {
            argv.push_back(a.data());
        }
        argv.push_back(nullptr);

        ::execv(exe.c_str(), argv.data());
        ::_exit(127);
    }

    CliResult res;
    int status = 0;
    if (pid > 0 && ::waitpid(pid, &status, 0) == pid) {
        if (WIFEXITED(status)) {
            res.exitCode = WEXITSTATUS(status);
        }
    }
    res.stdoutStr = readWholeFile(outPath);
    res.stderrStr = readWholeFile(errPath);
    return res;
}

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

    CliResult todayRes;
    CliResult yesterdayRes;
    bool sameDay = false;

    // Repeat once if UTC midnight passes between building the log and running the program.
    for (int attempt = 0; attempt < 2; ++attempt) {
        const std::time_t before = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        const std::string twoDaysAgo = utcDateOffsetDays(before, -2);
        const std::string yesterday = utcDateOffsetDays(before, -1);
        const std::string today = utcDateOffsetDays(before, 0);

        const auto logFile = tmp.writeFile(
            "days.log",
            twoDaysAgo + " 23:59:59 INFO: two_days_ago\n" +
            yesterday + " 00:00:00 INFO: yesterday_start\n" +
            yesterday + " 23:59:59 INFO: yesterday_end\n" +
            today + " 00:00:00 INFO: today_start\n" +
            today + " 12:00:00 INFO: today_mid\n");

        todayRes = runCli(
            tmp,
            {logFile.string(), "--start", "today"},
            {{"TZ", "UTC"}});
        yesterdayRes = runCli(
            tmp,
            {logFile.string(), "--start", "yesterday", "--end", "today"},
            {{"TZ", "UTC"}});

        const std::time_t after = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        if (utcDateOffsetDays(after, 0) == today) {
            sameDay = true;
            break;
        }
    }

    ASSERT_TRUE(sameDay);
    ASSERT_EQ(todayRes.exitCode, 0) << "stderr: " << todayRes.stderrStr;
    EXPECT_EQ(todayRes.stdoutStr.find("yesterday"), std::string::npos);
    EXPECT_NE(todayRes.stdoutStr.find("today_start"), std::string::npos);
    EXPECT_NE(todayRes.stdoutStr.find("today_mid"), std::string::npos);

    ASSERT_EQ(yesterdayRes.exitCode, 0) << "stderr: " << yesterdayRes.stderrStr;
    EXPECT_EQ(yesterdayRes.stdoutStr.find("two_days_ago"), std::string::npos);
    EXPECT_NE(yesterdayRes.stdoutStr.find("yesterday_start"), std::string::npos);
    EXPECT_NE(yesterdayRes.stdoutStr.find("yesterday_end"), std::string::npos);
    EXPECT_EQ(yesterdayRes.stdoutStr.find("today_start"), std::string::npos);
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
        const auto logFile = tmp.writeFile("app.log",
            std::string(previous) + " 23:59:59 INFO: previous_day\n" +
            date + " 01:00:00 INFO: first_entry\n");
        const std::vector<std::pair<std::string, std::string>> env{
            {"TZ", zone}, {"HOME", tmp.path().string()}};
        const auto res = runCli(tmp, {logFile.string(), "--start", date}, env);
        ASSERT_EQ(res.exitCode, 0) << res.stderrStr;
        EXPECT_EQ(res.stdoutStr.find("previous_day"), std::string::npos);
        EXPECT_NE(res.stdoutStr.find("first_entry"), std::string::npos);

        const auto gap = runCli(tmp, {logFile.string(), "--start", std::string(date) + " 00:30:00"}, env);
        EXPECT_EQ(gap.exitCode, 1);
        EXPECT_NE(gap.stderrStr.find("Unsupported time format"), std::string::npos) << gap.stderrStr;
    }
}

TEST(CliTimeOptionsTest, SinceOverflowFailsWithClearMessage) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile("app.log", "2023-10-27 10:00:00 INFO: hello\n");

    const auto res = runCli(tmp, {logFile.string(), "--since", "200000d"}, {{"TZ", "UTC"}});
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_FALSE(res.stderrStr.empty());
    EXPECT_EQ(res.stderrStr.find("Internal Error"), std::string::npos) << "stderr: " << res.stderrStr;
}

TEST(CliTimeOptionsTest, InvalidStartShowsParserMessageWithoutInternalError) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile("app.log", "2023-10-27 10:00:00 INFO: hello\n");

    const auto res = runCli(tmp, {logFile.string(), "--start", "not-a-timestamp"}, {{"TZ", "UTC"}});
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_EQ(res.stderrStr.find("Internal Error"), std::string::npos) << "stderr: " << res.stderrStr;
    EXPECT_NE(res.stderrStr.find("Unsupported time format"), std::string::npos) << "stderr: " << res.stderrStr;
}

TEST(CliTimeOptionsTest, RelativeTimeOutOfRangeAndBadUnitMessages) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile("app.log", "2023-10-27 10:00:00 INFO: hello\n");

    for (const std::string& expr : {"in 250y", "99999999999 days ago"}) {
        SCOPED_TRACE(expr);
        const auto res = runCli(tmp, {logFile.string(), "--start", expr}, {{"TZ", "UTC"}});
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_NE(res.stderrStr.find("--start"), std::string::npos) << res.stderrStr;
        EXPECT_NE(res.stderrStr.find("out of range"), std::string::npos) << res.stderrStr;
        EXPECT_EQ(res.stderrStr.find("Unsupported time format"), std::string::npos) << res.stderrStr;
    }

    const auto badUnit = runCli(tmp, {logFile.string(), "--start", "5 foos ago"}, {{"TZ", "UTC"}});
    EXPECT_EQ(badUnit.exitCode, 1);
    EXPECT_NE(badUnit.stderrStr.find("Unsupported time format"), std::string::npos) << badUnit.stderrStr;
}

TEST(CliTimeOptionsTest, SinceDateErrorNamesStartAndAcceptedDurationForms) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile("app.log", "2023-10-27 10:00:00 INFO: hello\n");

    const auto sinceRes = runCli(tmp, {logFile.string(), "--since", "2026-12-01"}, {{"TZ", "UTC"}});
    EXPECT_EQ(sinceRes.exitCode, 1);
    EXPECT_NE(sinceRes.stderrStr.find("--since"), std::string::npos) << sinceRes.stderrStr;
    EXPECT_NE(sinceRes.stderrStr.find("2026-12-01"), std::string::npos) << sinceRes.stderrStr;
    EXPECT_NE(sinceRes.stderrStr.find("--start"), std::string::npos) << sinceRes.stderrStr;
    EXPECT_NE(sinceRes.stderrStr.find("30m"), std::string::npos) << sinceRes.stderrStr;
    EXPECT_NE(sinceRes.stderrStr.find("2h"), std::string::npos) << sinceRes.stderrStr;
    EXPECT_NE(sinceRes.stderrStr.find("1d"), std::string::npos) << sinceRes.stderrStr;

    const auto durRes = runCli(tmp, {logFile.string(), "--duration", "2026-12-01"}, {{"TZ", "UTC"}});
    EXPECT_EQ(durRes.exitCode, 1);
    EXPECT_NE(durRes.stderrStr.find("--duration"), std::string::npos) << durRes.stderrStr;
    EXPECT_NE(durRes.stderrStr.find("2026-12-01"), std::string::npos) << durRes.stderrStr;
    EXPECT_NE(durRes.stderrStr.find("30m"), std::string::npos) << durRes.stderrStr;
    EXPECT_NE(durRes.stderrStr.find("2h"), std::string::npos) << durRes.stderrStr;
    EXPECT_NE(durRes.stderrStr.find("1d"), std::string::npos) << durRes.stderrStr;
}

TEST(CliTimeOptionsTest, FractionalSecondsAndCompactOffsetsViaFieldMap) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile(
        "frac.log",
        "[2023-10-27T10:00:00.123Z] INFO dot_ms\n"
        "[2023-10-27 10:00:00,456] INFO comma_ms\n"
        "[2023-10-27T13:00:00+0300] WARN compact_offset\n");

    const auto res = runCli(
        tmp,
        {
            logFile.string(),
            "--pattern", R"(^\[([^\]]+)\] (\w+) (.*)$)",
            "--field-map", "1=timestamp",
            "--field-map", "2=level",
            "--field-map", "3=message",
            "--format", "json"
        },
        {{"TZ", "UTC"}});

    ASSERT_EQ(res.exitCode, 0) << "stderr: " << res.stderrStr;
    auto parsed = nlohmann::json::parse(res.stdoutStr);
    ASSERT_TRUE(parsed.contains("entries"));
    const auto& entries = parsed["entries"];
    ASSERT_EQ(entries.size(), 3u);
    EXPECT_EQ(entries[0]["TIMESTAMP"], "2023-10-27 10:00:00");
    EXPECT_EQ(entries[1]["TIMESTAMP"], "2023-10-27 10:00:00");
    EXPECT_EQ(entries[2]["TIMESTAMP"], "2023-10-27 10:00:00");

    // Verify sub-second precision is preserved by filtering between .100 and .200.
    const auto filtered = runCli(
        tmp,
        {
            logFile.string(),
            "--pattern", R"(^\[([^\]]+)\] (\w+) (.*)$)",
            "--field-map", "1=timestamp",
            "--field-map", "2=level",
            "--field-map", "3=message",
            "--start", "2023-10-27T10:00:00.100Z",
            "--end", "2023-10-27T10:00:00.200Z"
        },
        {{"TZ", "UTC"}});
    ASSERT_EQ(filtered.exitCode, 0) << "stderr: " << filtered.stderrStr;
    EXPECT_NE(filtered.stdoutStr.find("dot_ms"), std::string::npos);
    EXPECT_EQ(filtered.stdoutStr.find("comma_ms"), std::string::npos);
    EXPECT_EQ(filtered.stdoutStr.find("compact_offset"), std::string::npos);
}
