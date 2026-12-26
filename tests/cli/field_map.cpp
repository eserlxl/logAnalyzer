// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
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
        std::string tmpl = (std::filesystem::temp_directory_path() / "loganalyzer_cli_XXXXXX").string();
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

} // namespace

TEST(CliFieldMapTest, CustomTimestampFormatAndIsoFallbackInJsonOutput) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile(
        "app.log",
        "[27/Oct/2023:10:00:00] ERROR boom\n"
        "[2023-10-27T10:00:00Z] INFO iso-entry\n");

    const auto res = runCli(
        tmp,
        {
            logFile.string(),
            "--pattern", R"(^\[([^\]]+)\] (\w+) (.*)$)",
            "--field-map", "1=timestamp:%d/%b/%Y:%H:%M:%S",
            "--field-map", "2=level",
            "--field-map", "3=message",
            "--format", "json"
        },
        {{"TZ", "UTC"}});

    ASSERT_EQ(res.exitCode, 0) << "stderr: " << res.stderrStr;
    auto parsed = nlohmann::json::parse(res.stdoutStr);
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
    const auto logFile = tmp.writeFile("app.log", "hello\n");

    const auto res = runCli(
        tmp,
        {
            logFile.string(),
            "--pattern", R"(^(.*)$)",
            "--field-map", "0=message"
        });

    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.stderrStr.find("start at 1"), std::string::npos) << "stderr: " << res.stderrStr;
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
