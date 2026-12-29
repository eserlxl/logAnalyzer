// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern char** environ;

struct ProgramOptions {
    std::string input;
    std::string stdinFile; // When set, standard input is this file instead of `input`.
    std::vector<std::string> env;
    std::chrono::seconds limit{20};
    bool keepStdinOpen = false;
    bool failFileWrites = false;
    rlim_t dataLimit = 0; // Bytes of memory the program may request; 0 sets no limit.
    bool terminalOutput = false; // Standard output is a terminal, which turns "\n" into "\r\n".
    bool terminalErrors = false; // The same for standard error.
    bool ignoreSigint = false;
};

struct ProgramResult {
    int exitCode = -1;
    std::string out;
    std::string err;
    bool timedOut = false;
    int termSignal = 0;
};

inline std::size_t countLines(std::string_view text) {
    return std::ranges::count(text, '\n') + (!text.empty() && text.back() != '\n');
}

class TempDir {
public:
    TempDir() {
        const char* tmpEnv = std::getenv("TMPDIR");
        std::filesystem::path base =
            (tmpEnv != nullptr && tmpEnv[0] != '\0') ? std::filesystem::path(tmpEnv) : std::filesystem::path("/tmp");
        std::error_code ec;
        std::filesystem::create_directories(base, ec);
        base = std::filesystem::canonical(base); // Messages name files by their real path. On macOS TMPDIR holds a link.

        std::string pattern = (base / "loganalyzer-test-XXXXXX").string();
        std::vector<char> buf(pattern.begin(), pattern.end());
        buf.push_back('\0');

        char* created = ::mkdtemp(buf.data());
        if (created == nullptr) {
            throw std::runtime_error("mkdtemp failed: " + std::string(std::strerror(errno)));
        }
        dir_ = created;
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    TempDir(TempDir&& other) noexcept : dir_(std::move(other.dir_)) {
        other.dir_.clear();
    }

    TempDir& operator=(TempDir&& other) noexcept {
        if (this != &other) {
            cleanup();
            dir_ = std::move(other.dir_);
            other.dir_.clear();
        }
        return *this;
    }

    ~TempDir() {
        cleanup();
    }

    const std::filesystem::path& path() const {
        return dir_;
    }

    std::string write(const std::string& name, std::string_view text) const {
        std::filesystem::path fullPath = dir_ / name;
        if (fullPath.has_parent_path()) {
            std::filesystem::create_directories(fullPath.parent_path());
        }
        std::ofstream ofs(fullPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            throw std::runtime_error("Failed to open temp file for writing: " + fullPath.string());
        }
        if (!text.empty()) {
            ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
        ofs.flush();
        if (!ofs.good()) {
            throw std::runtime_error("Failed to write temp file: " + fullPath.string());
        }
        return fullPath.string();
    }

private:
    void cleanup() noexcept {
        if (!dir_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dir_, ec);
            dir_.clear();
        }
    }

    std::filesystem::path dir_;
};

namespace run_program_detail {

class ScopedFd {
public:
    ScopedFd() = default;
    explicit ScopedFd(int fd) : fd_(fd) {}
    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;

    ~ScopedFd() {
        close();
    }

    int get() const { return fd_; }
    bool valid() const { return fd_ >= 0; }

    void reset(int fd = -1) {
        close();
        fd_ = fd;
    }

    void close() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_ = -1;
};

class ScopedSigpipeIgnore {
public:
    ScopedSigpipeIgnore() {
        struct sigaction ign{};
        ign.sa_handler = SIG_IGN;
        sigemptyset(&ign.sa_mask);
        ign.sa_flags = 0;
        if (::sigaction(SIGPIPE, &ign, &previous_) == 0) {
            active_ = true;
        }
    }

    ScopedSigpipeIgnore(const ScopedSigpipeIgnore&) = delete;
    ScopedSigpipeIgnore& operator=(const ScopedSigpipeIgnore&) = delete;

    ~ScopedSigpipeIgnore() {
        if (active_) {
            ::sigaction(SIGPIPE, &previous_, nullptr);
        }
    }

private:
    struct sigaction previous_{};
    bool active_ = false;
};

inline void setCloexec(int fd) {
    int flags = ::fcntl(fd, F_GETFD);
    if (flags < 0 || ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0) {
        throw std::runtime_error("fcntl(FD_CLOEXEC) failed: " + std::string(std::strerror(errno)));
    }
}

inline void setNonblock(int fd) {
    int flags = ::fcntl(fd, F_GETFL);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        throw std::runtime_error("fcntl(O_NONBLOCK) failed: " + std::string(std::strerror(errno)));
    }
}

inline void makePipe(ScopedFd& readEnd, ScopedFd& writeEnd) {
    int fds[2] = {-1, -1};
    if (::pipe(fds) != 0) {
        throw std::runtime_error("pipe failed: " + std::string(std::strerror(errno)));
    }
    readEnd.reset(fds[0]);
    writeEnd.reset(fds[1]);
    setCloexec(readEnd.get());
    setCloexec(writeEnd.get());
}

inline void makeTerminal(ScopedFd& readEnd, ScopedFd& writeEnd) {
    readEnd.reset(::posix_openpt(O_RDWR | O_NOCTTY));
    if (!readEnd.valid() || ::grantpt(readEnd.get()) != 0 || ::unlockpt(readEnd.get()) != 0) {
        throw std::runtime_error("cannot open a terminal: " + std::string(std::strerror(errno)));
    }
    setCloexec(readEnd.get());
    writeEnd.reset(::open(::ptsname(readEnd.get()), O_RDWR | O_CLOEXEC | O_NOCTTY));
}

inline void redirectStdFd(int srcFd, int targetFd) {
    if (srcFd == targetFd) {
        int flags = ::fcntl(targetFd, F_GETFD);
        if (flags >= 0) {
            ::fcntl(targetFd, F_SETFD, flags & ~FD_CLOEXEC);
        }
        return;
    }
    while (::dup2(srcFd, targetFd) < 0) {
        if (errno != EINTR) {
            ::_exit(127);
        }
    }
}

inline void drainPipe(ScopedFd& fd, std::string& out) {
    char buffer[8192];
    for (;;) {
        ssize_t n = ::read(fd.get(), buffer, sizeof(buffer));
        if (n > 0) {
            out.append(buffer, static_cast<std::size_t>(n));
            continue;
        }
        if (n == 0) {
            fd.close();
            return;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        }
        fd.close();
        return;
    }
}

inline std::vector<std::string> buildEnvironment(const std::vector<std::string>& overrides) {
    std::map<std::string, std::string> envMap;
    if (environ != nullptr) {
        for (char** p = environ; *p != nullptr; ++p) {
            std::string_view entry(*p);
            std::size_t eq = entry.find('=');
            if (eq != std::string_view::npos) {
                envMap[std::string(entry.substr(0, eq))] = std::string(entry.substr(eq + 1));
            }
        }
    }

    envMap["TZ"] = "UTC0";
    envMap["LC_ALL"] = "C";
    envMap.erase("NO_COLOR");

    for (const auto& entry : overrides) {
        std::size_t eq = entry.find('=');
        if (eq != std::string::npos) {
            envMap[entry.substr(0, eq)] = entry.substr(eq + 1);
        } else {
            envMap.erase(entry);
        }
    }

    std::vector<std::string> envStrings;
    envStrings.reserve(envMap.size());
    for (const auto& [key, val] : envMap) {
        envStrings.push_back(key + "=" + val);
    }
    return envStrings;
}

} // namespace run_program_detail

class RunningProgram {
public:
    RunningProgram(const std::vector<std::string>& args, const ProgramOptions& options = {})
        : pendingInput_(options.input),
          keepStdinOpen_(options.keepStdinOpen),
          deadline_(std::chrono::steady_clock::now() + options.limit) {
#ifndef LOGANALYZER_PROGRAM
#error "LOGANALYZER_PROGRAM must be defined for CLI end-to-end tests"
#endif
        using namespace run_program_detail;

        ScopedFd inRead;
        ScopedFd outWrite;
        ScopedFd errWrite;
        if (options.stdinFile.empty()) {
            makePipe(inRead, inWrite_);
        } else {
            inRead.reset(::open(options.stdinFile.c_str(), O_RDONLY | O_CLOEXEC | O_NOCTTY));
            if (!inRead.valid()) {
                throw std::runtime_error("cannot open " + options.stdinFile + ": " + std::strerror(errno));
            }
        }
        options.terminalOutput ? makeTerminal(outRead_, outWrite) : makePipe(outRead_, outWrite);
        options.terminalErrors ? makeTerminal(errRead_, errWrite) : makePipe(errRead_, errWrite);

        std::vector<std::string> argvStorage;
        argvStorage.reserve(args.size() + 1);
        argvStorage.emplace_back(LOGANALYZER_PROGRAM);
        for (const auto& arg : args) {
            argvStorage.push_back(arg);
        }
        std::vector<char*> argv;
        argv.reserve(argvStorage.size() + 1);
        for (auto& s : argvStorage) {
            argv.push_back(s.data());
        }
        argv.push_back(nullptr);

        std::vector<std::string> envStorage = buildEnvironment(options.env);
        std::vector<char*> envp;
        envp.reserve(envStorage.size() + 1);
        for (auto& s : envStorage) {
            envp.push_back(s.data());
        }
        envp.push_back(nullptr);

        pid_ = ::fork();
        if (pid_ < 0) {
            throw std::runtime_error("fork failed: " + std::string(std::strerror(errno)));
        }

        if (pid_ == 0) {
            // Put the child in its own process group so timeout kills the whole tree.
            ::setpgid(0, 0);
            // The background job of a script starts with SIGINT ignored, and this process would inherit that.
            if (::signal(SIGINT, options.ignoreSigint ? SIG_IGN : SIG_DFL) == SIG_ERR) {
                ::_exit(126);
            }
            if (options.failFileWrites) {
                // Keep pipes usable but make regular file writes fail after a successful open.
                const rlimit limit{0, 0};
                if (::signal(SIGXFSZ, SIG_IGN) == SIG_ERR || ::setrlimit(RLIMIT_FSIZE, &limit) != 0) {
                    ::_exit(126);
                }
            }
            if (options.dataLimit != 0) {
                const rlimit limit{options.dataLimit, options.dataLimit};
                if (::setrlimit(RLIMIT_DATA, &limit) != 0) {
                    ::_exit(126);
                }
            }
            redirectStdFd(inRead.get(), STDIN_FILENO);
            redirectStdFd(outWrite.get(), STDOUT_FILENO);
            redirectStdFd(errWrite.get(), STDERR_FILENO);
            ::execve(argvStorage[0].c_str(), argv.data(), envp.data());
            ::_exit(127);
        }

        // Also set process group from the parent to avoid a race before execve.
        ::setpgid(pid_, pid_);

        inRead.close();
        outWrite.close();
        errWrite.close();

        if (inWrite_.valid()) {
            setNonblock(inWrite_.get());
        }
        setNonblock(outRead_.get());
        setNonblock(errRead_.get());

        if (pendingInput_.empty() && !keepStdinOpen_) {
            inWrite_.close();
        }
    }

    RunningProgram(const RunningProgram&) = delete;
    RunningProgram& operator=(const RunningProgram&) = delete;

    ~RunningProgram() {
        if (!finished_ && pid_ > 0) {
            ::kill(-pid_, SIGKILL);
            outRead_.close();
            errRead_.close();
            inWrite_.close();
            int status = 0;
            while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
            }
        }
    }

    void writeInput(std::string_view data) {
        if (inWrite_.valid()) {
            pendingInput_.append(data);
        }
    }

    void closeInput() {
        keepStdinOpen_ = false;
        if (inWrite_.valid() && inputOffset_ == pendingInput_.size()) {
            inWrite_.close();
        }
    }

    void sendSignal(int sig) const {
        if (!finished_ && pid_ > 0) {
            ::kill(pid_, sig);
        }
    }

    const ProgramResult& result() const {
        return result_;
    }

    bool waitUntil(const std::function<bool(const ProgramResult&)>& ready) {
        using namespace run_program_detail;
        if (ready && ready(result_)) {
            return true;
        }
        ScopedSigpipeIgnore sigpipeGuard;
        while (outRead_.valid() || errRead_.valid() || (inWrite_.valid() && inputOffset_ < pendingInput_.size())) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline_) {
                killProcessGroup();
                return false;
            }

            const auto remainingMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - now).count();
            const int pollTimeout = remainingMs <= 0
                ? 1
                : static_cast<int>(std::min<long long>(remainingMs, std::numeric_limits<int>::max()));

            struct pollfd fds[3];
            nfds_t nfds = 0;
            int inIndex = -1;
            int outIndex = -1;
            int errIndex = -1;

            if (inWrite_.valid() && inputOffset_ < pendingInput_.size()) {
                inIndex = static_cast<int>(nfds);
                fds[nfds++] = {inWrite_.get(), POLLOUT, 0};
            }
            if (outRead_.valid()) {
                outIndex = static_cast<int>(nfds);
                fds[nfds++] = {outRead_.get(), POLLIN, 0};
            }
            if (errRead_.valid()) {
                errIndex = static_cast<int>(nfds);
                fds[nfds++] = {errRead_.get(), POLLIN, 0};
            }

            const int pollReady = ::poll(fds, nfds, pollTimeout);
            if (pollReady < 0) {
                if (errno == EINTR) {
                    continue;
                }
                killProcessGroup();
                return false;
            }
            if (pollReady == 0) {
                continue;
            }

            if (inIndex >= 0) {
                const short revents = fds[inIndex].revents;
                if ((revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                    inWrite_.close();
                } else if ((revents & POLLOUT) != 0) {
                    while (inputOffset_ < pendingInput_.size()) {
                        const ssize_t written = ::write(
                            inWrite_.get(),
                            pendingInput_.data() + inputOffset_,
                            pendingInput_.size() - inputOffset_);
                        if (written > 0) {
                            inputOffset_ += static_cast<std::size_t>(written);
                            continue;
                        }
                        if (written < 0 && errno == EINTR) {
                            continue;
                        }
                        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                            break;
                        }
                        // EPIPE or other write failure: child stopped reading stdin.
                        inWrite_.close();
                        break;
                    }
                    if (inWrite_.valid() && inputOffset_ == pendingInput_.size() && !keepStdinOpen_) {
                        inWrite_.close();
                    }
                }
            }

            if (outIndex >= 0) {
                const short revents = fds[outIndex].revents;
                if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
                    drainPipe(outRead_, result_.out);
                } else if ((revents & POLLNVAL) != 0) {
                    outRead_.close();
                }
            }

            if (errIndex >= 0) {
                const short revents = fds[errIndex].revents;
                if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
                    drainPipe(errRead_, result_.err);
                } else if ((revents & POLLNVAL) != 0) {
                    errRead_.close();
                }
            }

            if (ready && ready(result_)) {
                return true;
            }
        }
        return ready ? ready(result_) : true;
    }

    bool waitForOutput(std::string_view text) {
        return waitUntil([text](const ProgramResult& r) { return r.out.contains(text); });
    }

    bool waitForError(std::string_view text) {
        return waitUntil([text](const ProgramResult& r) { return r.err.contains(text); });
    }

    ProgramResult wait() {
        if (finished_) {
            return result_;
        }
        waitUntil({});
        outRead_.close();
        errRead_.close();
        if (result_.timedOut || !keepStdinOpen_) {
            inWrite_.close();
        }

        int status = 0;
        if (result_.timedOut) {
            while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
            }
        } else {
            for (;;) {
                const pid_t waited = ::waitpid(pid_, &status, WNOHANG);
                if (waited == pid_) {
                    if (WIFEXITED(status)) {
                        result_.exitCode = WEXITSTATUS(status);
                    } else if (WIFSIGNALED(status)) {
                        result_.termSignal = WTERMSIG(status);
                        result_.exitCode = 128 + result_.termSignal;
                    }
                    break;
                }
                if (waited < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    break;
                }
                if (std::chrono::steady_clock::now() >= deadline_) {
                    killProcessGroup();
                    inWrite_.close();
                    while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
                    }
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }

        inWrite_.close();
        finished_ = true;
        return result_;
    }

private:
    void killProcessGroup() {
        ::kill(-pid_, SIGKILL);
        result_.timedOut = true;
    }

    pid_t pid_ = -1;
    run_program_detail::ScopedFd inWrite_;
    run_program_detail::ScopedFd outRead_;
    run_program_detail::ScopedFd errRead_;
    std::string pendingInput_;
    std::size_t inputOffset_ = 0;
    bool keepStdinOpen_ = false;
    std::chrono::steady_clock::time_point deadline_;
    ProgramResult result_;
    bool finished_ = false;
};

inline ProgramResult runProgram(const std::vector<std::string>& args, const ProgramOptions& options = {}) {
    return RunningProgram(args, options).wait();
}
