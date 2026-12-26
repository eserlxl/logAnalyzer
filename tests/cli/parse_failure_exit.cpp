// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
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

size_t countLines(const std::string& text) {
    size_t count = 0;
    for (char c : text) {
        if (c == '\n') {
            ++count;
        }
    }
    if (!text.empty() && text.back() != '\n') {
        ++count;
    }
    return count;
}

class TempDir {
public:
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "loganalyzer_pfe_XXXXXX").string();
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
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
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

TEST(CliParseFailureExitTest, FailWithBadLineInMiddleBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile(
        "mid.log",
        "2023-10-27 10:00:00 INFO: one\n"
        "garbage\n"
        "2023-10-27 10:00:01 INFO: two\n");
    const auto outFile = tmp.path() / "should_not_exist.txt";

    // Batch mode: exit 1, line number on stderr, nothing on stdout, output file not created.
    auto batchRes = runCli(
        tmp,
        {logFile.string(), "--on-parse-error", "fail", "--output", outFile.string()},
        {{"TZ", "UTC"}});
    EXPECT_EQ(batchRes.exitCode, 1);
    EXPECT_TRUE(batchRes.stdoutStr.empty());
    EXPECT_FALSE(std::filesystem::exists(outFile));
    EXPECT_NE(batchRes.stderrStr.find("Error: " + logFile.string() + " line 2:"), std::string::npos)
        << batchRes.stderrStr;

    // Stream mode: exit 1, entry 1 printed before failure, entry 2 not printed, line 2 on stderr.
    auto streamRes = runCli(
        tmp,
        {logFile.string(), "--on-parse-error", "fail", "--stream"},
        {{"TZ", "UTC"}});
    EXPECT_EQ(streamRes.exitCode, 1);
    EXPECT_EQ(streamRes.stdoutStr, "2023-10-27 10:00:00 INFO: one\n");
    EXPECT_NE(streamRes.stderrStr.find("line 2:"), std::string::npos) << streamRes.stderrStr;

    // Stream + --count: prints no number when stopping on error.
    auto streamCountRes = runCli(
        tmp,
        {logFile.string(), "--on-parse-error", "fail", "--stream", "--count"},
        {{"TZ", "UTC"}});
    EXPECT_EQ(streamCountRes.exitCode, 1);
    EXPECT_TRUE(streamCountRes.stdoutStr.empty()) << streamCountRes.stdoutStr;
    EXPECT_NE(streamCountRes.stderrStr.find("line 2:"), std::string::npos) << streamCountRes.stderrStr;
}

TEST(CliParseFailureExitTest, FailWithBadLastLineBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile(
        "last.log",
        "2023-10-27 10:00:00 INFO: one\n"
        "bad last line\n");

    auto batchRes = runCli(tmp, {logFile.string(), "--on-parse-error", "fail"}, {{"TZ", "UTC"}});
    EXPECT_EQ(batchRes.exitCode, 1);
    EXPECT_TRUE(batchRes.stdoutStr.empty());
    EXPECT_NE(batchRes.stderrStr.find("line 2:"), std::string::npos) << batchRes.stderrStr;

    auto streamRes = runCli(tmp, {logFile.string(), "--on-parse-error", "fail", "--stream"}, {{"TZ", "UTC"}});
    EXPECT_EQ(streamRes.exitCode, 1);
    EXPECT_EQ(streamRes.stdoutStr, "2023-10-27 10:00:00 INFO: one\n");
    EXPECT_NE(streamRes.stderrStr.find("line 2:"), std::string::npos) << streamRes.stderrStr;

    // Also with a multiline start pattern where the bad entry ends at EOF.
    const auto mlFile = tmp.writeFile(
        "ml_last.log",
        "2023-10-27 10:00:00 INFO: one\n"
        "2023-bad-start\n"
        "  cont\n");
    auto mlBatch = runCli(
        tmp,
        {mlFile.string(), "--multiline-start-pattern", R"(^\d{4}-)", "--on-parse-error", "fail"},
        {{"TZ", "UTC"}});
    EXPECT_EQ(mlBatch.exitCode, 1);
    EXPECT_TRUE(mlBatch.stdoutStr.empty());
    EXPECT_NE(mlBatch.stderrStr.find("line 2:"), std::string::npos) << mlBatch.stderrStr;

    auto mlStream = runCli(
        tmp,
        {mlFile.string(), "--multiline-start-pattern", R"(^\d{4}-)", "--on-parse-error", "fail", "--stream"},
        {{"TZ", "UTC"}});
    EXPECT_EQ(mlStream.exitCode, 1);
    EXPECT_EQ(mlStream.stdoutStr, "2023-10-27 10:00:00 INFO: one\n");
    EXPECT_NE(mlStream.stderrStr.find("line 2:"), std::string::npos) << mlStream.stderrStr;
}

TEST(CliParseFailureExitTest, FailWithImpossibleDateAndUnknownLevelBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile(
        "field_err.log",
        "2023-10-27 10:00:00 INFO: good\n"
        "2023-02-30 10:00:00 BOGUS: impossible\n");

    auto batchRes = runCli(tmp, {logFile.string(), "--on-parse-error", "fail"}, {{"TZ", "UTC"}});
    EXPECT_EQ(batchRes.exitCode, 1);
    EXPECT_TRUE(batchRes.stdoutStr.empty());
    EXPECT_NE(batchRes.stderrStr.find("line 2:"), std::string::npos) << batchRes.stderrStr;

    auto streamRes = runCli(tmp, {logFile.string(), "--on-parse-error", "fail", "--stream"}, {{"TZ", "UTC"}});
    EXPECT_EQ(streamRes.exitCode, 1);
    EXPECT_EQ(streamRes.stdoutStr, "2023-10-27 10:00:00 INFO: good\n");
    EXPECT_NE(streamRes.stderrStr.find("line 2:"), std::string::npos) << streamRes.stderrStr;
}

TEST(CliParseFailureExitTest, CleanFileExitsZeroWithFullOutput) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const std::string content =
        "2023-10-27 10:00:00 INFO: one\n"
        "2023-10-27 10:00:01 ERROR: two\n";
    const auto logFile = tmp.writeFile("clean.log", content);

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile.string(), "--on-parse-error", "fail"};
        if (stream) args.push_back("--stream");
        auto res = runCli(tmp, args, {{"TZ", "UTC"}});
        EXPECT_EQ(res.exitCode, 0) << res.stderrStr;
        EXPECT_EQ(res.stdoutStr, content);
        EXPECT_TRUE(res.stderrStr.empty()) << res.stderrStr;
    }
}

TEST(CliParseFailureExitTest, WarnCountsFieldErrorsTowardTenWarningCap) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    std::ostringstream oss;
    for (int i = 0; i < 15; ++i) {
        oss << "2023-02-30 10:00:00 BOGUS: entry " << i << "\n";
    }
    const auto logFile = tmp.writeFile("field_warn.log", oss.str());

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile.string(), "--on-parse-error", "warn"};
        if (stream) args.push_back("--stream");
        auto res = runCli(tmp, args, {{"TZ", "UTC"}});
        EXPECT_EQ(res.exitCode, 0);
        // Entries with field errors are still kept under warn.
        EXPECT_EQ(countLines(res.stdoutStr), 15u);
        // 10 warnings + 1 summary line for the remaining 5.
        EXPECT_EQ(countLines(res.stderrStr), 11u) << res.stderrStr;
        EXPECT_NE(res.stderrStr.find("5 more"), std::string::npos) << res.stderrStr;
    }
}
