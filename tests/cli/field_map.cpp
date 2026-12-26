// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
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
