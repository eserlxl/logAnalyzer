// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include <algorithm>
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
        std::string tmpl = (std::filesystem::temp_directory_path() / "loganalyzer_pf_XXXXXX").string();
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

TEST(CliParseFailuresTest, TwoLineExampleAndBadLinePositionsMatchBetweenBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());

    // Bad line last (exact two-line example)
    const auto fLast = tmp.writeFile("last.log", "2023-10-27 10:00:00 INFO: one\ngarbage\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args = {fLast.string()};
        if (stream) args.push_back("--stream");
        auto res = runCli(tmp, args, {{"TZ", "UTC"}});
        ASSERT_EQ(res.exitCode, 0) << res.stderrStr;
        EXPECT_EQ(res.stdoutStr, "2023-10-27 10:00:00 INFO: one\n");
        EXPECT_EQ(countLines(res.stderrStr), 1u) << res.stderrStr;
        EXPECT_NE(res.stderrStr.find("line 2"), std::string::npos) << res.stderrStr;
        EXPECT_NE(res.stderrStr.find("garbage"), std::string::npos) << res.stderrStr;
    }

    // Bad line first
    const auto fFirst = tmp.writeFile("first.log", "garbage\n2023-10-27 10:00:00 INFO: one\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args = {fFirst.string()};
        if (stream) args.push_back("--stream");
        auto res = runCli(tmp, args, {{"TZ", "UTC"}});
        ASSERT_EQ(res.exitCode, 0) << res.stderrStr;
        EXPECT_EQ(res.stdoutStr, "2023-10-27 10:00:00 INFO: one\n");
        EXPECT_EQ(countLines(res.stderrStr), 1u) << res.stderrStr;
        EXPECT_NE(res.stderrStr.find("line 1"), std::string::npos) << res.stderrStr;
    }

    // Bad line in the middle
    const auto fMid = tmp.writeFile(
        "mid.log",
        "2023-10-27 10:00:00 INFO: one\n"
        "garbage\n"
        "2023-10-27 10:00:01 INFO: two\n");
    for (bool stream : {false, true}) {
        std::vector<std::string> args = {fMid.string()};
        if (stream) args.push_back("--stream");
        auto res = runCli(tmp, args, {{"TZ", "UTC"}});
        ASSERT_EQ(res.exitCode, 0) << res.stderrStr;
        EXPECT_EQ(res.stdoutStr,
                  "2023-10-27 10:00:00 INFO: one\n"
                  "2023-10-27 10:00:01 INFO: two\n");
        EXPECT_EQ(countLines(res.stderrStr), 1u) << res.stderrStr;
        EXPECT_NE(res.stderrStr.find("line 2"), std::string::npos) << res.stderrStr;
    }
}

TEST(CliParseFailuresTest, SkipPrintsNoWarningInBatchAndStream) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile(
        "skip.log",
        "bad1\n"
        "2023-10-27 10:00:00 INFO: one\n"
        "bad2\n");

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile.string(), "--on-parse-error", "skip"};
        if (stream) args.push_back("--stream");
        auto res = runCli(tmp, args, {{"TZ", "UTC"}});
        ASSERT_EQ(res.exitCode, 0);
        EXPECT_EQ(res.stdoutStr, "2023-10-27 10:00:00 INFO: one\n");
        EXPECT_TRUE(res.stderrStr.empty()) << "unexpected stderr: " << res.stderrStr;
    }
}

TEST(CliParseFailuresTest, StackTraceDefaultKeepsErrorAndMultilineStartKeepsTrace) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile(
        "trace.log",
        "2023-10-27 10:00:00 ERROR: boom\n"
        "  at frame1()\n"
        "  at frame2()\n");

    // Default settings: ERROR entry is preserved, trace lines are warnings.
    auto defRes = runCli(tmp, {logFile.string()}, {{"TZ", "UTC"}});
    ASSERT_EQ(defRes.exitCode, 0);
    EXPECT_EQ(defRes.stdoutStr, "2023-10-27 10:00:00 ERROR: boom\n");
    EXPECT_EQ(countLines(defRes.stderrStr), 2u);

    // With --multiline-start-pattern '^\d{4}-': trace lines are attached to message.
    auto mlRes = runCli(
        tmp,
        {logFile.string(), "--multiline-start-pattern", R"(^\d{4}-)"},
        {{"TZ", "UTC"}});
    ASSERT_EQ(mlRes.exitCode, 0) << mlRes.stderrStr;
    EXPECT_TRUE(mlRes.stderrStr.empty()) << mlRes.stderrStr;
    EXPECT_EQ(mlRes.stdoutStr,
              "2023-10-27 10:00:00 ERROR: boom\n"
              "  at frame1()\n"
              "  at frame2()\n");
}

TEST(CliParseFailuresTest, BufferLimitKeepsSurroundingEntriesAndLongStartLineWhole) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());

    const std::string longStartPayload(170, 'S');
    const std::string longCont(150, 'C');
    const auto logFile = tmp.writeFile(
        "buf.log",
        "2023-10-27 10:00:00 INFO: before\n"
        "2023-10-27 10:00:01 ERROR: mid\n" +
        longCont + "\n"
        "2023-10-27 10:00:02 INFO: after\n"
        "2023-10-27 10:00:03 WARN: " + longStartPayload + "\n");

    auto res = runCli(
        tmp,
        {logFile.string(), "--multiline-start-pattern", R"(^\d{4}-)", "--max-multiline-buffer", "100"},
        {{"TZ", "UTC"}});
    ASSERT_EQ(res.exitCode, 0) << res.stderrStr;
    EXPECT_NE(res.stdoutStr.find("2023-10-27 10:00:00 INFO: before\n"), std::string::npos);
    EXPECT_NE(res.stdoutStr.find("2023-10-27 10:00:01 ERROR: mid\n"), std::string::npos);
    EXPECT_NE(res.stdoutStr.find("2023-10-27 10:00:02 INFO: after\n"), std::string::npos);
    EXPECT_NE(res.stdoutStr.find("2023-10-27 10:00:03 WARNING: " + longStartPayload + "\n"), std::string::npos);
}

TEST(CliParseFailuresTest, FailedMultilineEntryWarningNamesItsFirstLine) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    const auto logFile = tmp.writeFile(
        "ml_bad.log",
        "2023-10-27 10:00:00 INFO: ok1\n"
        "2023-bad-entry\n"
        "  continuation line\n"
        "2023-10-27 10:00:01 INFO: ok2\n");

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile.string(), "--multiline-start-pattern", R"(^\d{4}-)"};
        if (stream) args.push_back("--stream");
        auto res = runCli(tmp, args, {{"TZ", "UTC"}});
        ASSERT_EQ(res.exitCode, 0);
        EXPECT_EQ(res.stdoutStr,
                  "2023-10-27 10:00:00 INFO: ok1\n"
                  "2023-10-27 10:00:01 INFO: ok2\n");
        EXPECT_EQ(countLines(res.stderrStr), 1u) << res.stderrStr;
        EXPECT_NE(res.stderrStr.find("line 2"), std::string::npos) << res.stderrStr;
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

    const auto fPlain = tmp.writeFile("plain.log", plain);
    const auto fCrlfBom = tmp.writeFile("crlf_bom.log", crlfBom);

    for (bool stream : {false, true}) {
        std::vector<std::string> plainArgs = {fPlain.string()};
        std::vector<std::string> crlfArgs = {fCrlfBom.string()};
        if (stream) {
            plainArgs.push_back("--stream");
            crlfArgs.push_back("--stream");
        }
        auto rPlain = runCli(tmp, plainArgs, {{"TZ", "UTC"}});
        auto rCrlf = runCli(tmp, crlfArgs, {{"TZ", "UTC"}});
        ASSERT_EQ(rPlain.exitCode, 0);
        ASSERT_EQ(rCrlf.exitCode, 0);
        EXPECT_EQ(rCrlf.stdoutStr, rPlain.stdoutStr);
        EXPECT_TRUE(rCrlf.stderrStr.empty()) << rCrlf.stderrStr;
    }
}

TEST(CliParseFailuresTest, ThousandBadLinesEmitAtMostElevenWarningLines) {
    TempDir tmp;
    ASSERT_FALSE(tmp.path().empty());
    std::ostringstream oss;
    for (int i = 0; i < 1000; ++i) {
        oss << "bad line number " << i << "\n";
    }
    const auto logFile = tmp.writeFile("many_bad.log", oss.str());

    for (bool stream : {false, true}) {
        std::vector<std::string> args = {logFile.string()};
        if (stream) args.push_back("--stream");
        auto res = runCli(tmp, args, {{"TZ", "UTC"}});
        ASSERT_EQ(res.exitCode, 0);
        EXPECT_TRUE(res.stdoutStr.empty());
        const size_t warningLines = countLines(res.stderrStr);
        EXPECT_EQ(warningLines, 11u) << res.stderrStr;
        EXPECT_NE(res.stderrStr.find("990"), std::string::npos) << res.stderrStr;
    }
}
