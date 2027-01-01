// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"
#include "analyzer/core.h"

#include <gtest/gtest.h>
#include <fstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

class FailingStreambuf : public std::streambuf {
public:
    explicit FailingStreambuf(std::string prefix) : data_(std::move(prefix)) {
        setg(data_.data(), data_.data(), data_.data() + data_.size());
    }

protected:
    int_type underflow() override {
        if (gptr() < egptr()) {
            return traits_type::to_int_type(*gptr());
        }
        throw std::runtime_error("simulated read error");
    }

private:
    std::string data_;
};

TEST(CliInputTest, PipedStdinMatchesFileInBatchAndStreamModes) {
    TempDir dir;
    const std::string content =
        "2026-01-01 10:00:00 INFO: alpha\n"
        "2026-01-01 10:00:01 ERROR: beta\n"
        "2026-01-01 10:00:02 WARNING: gamma\n";
    const auto logPath = dir.write("app.log", content);

    for (const bool stream : {false, true}) {
        std::vector<std::string> fileArgs{logPath};
        if (stream) fileArgs.emplace_back("--stream");
        const auto fileRes = runProgram(fileArgs);
        ASSERT_FALSE(fileRes.timedOut);
        ASSERT_EQ(fileRes.exitCode, 0) << fileRes.err;
        EXPECT_EQ(fileRes.out, content);

        const std::vector<std::vector<std::string>> stdinVariants{
            {"-"},
            {"--stdin"},
            {},
        };
        for (auto args : stdinVariants) {
            if (stream) args.emplace_back("--stream");
            const auto piped = runProgram(args, {.input = content});
            ASSERT_FALSE(piped.timedOut);
            ASSERT_EQ(piped.exitCode, 0) << piped.err;
            EXPECT_EQ(piped.out, fileRes.out);
            EXPECT_EQ(piped.err, fileRes.err);
        }
    }
}

TEST(CliInputTest, BracketedNamesSelectLiteralFiles) {
    TempDir dir;
    dir.write("app", "2026-01-01 10:00:00 INFO: wrong file\n");
    dir.write("[app]", "2026-01-01 10:00:01 INFO: literal\n");
    dir.write("[one,two]", "2026-01-01 10:00:02 INFO: comma\n");

    const auto startDir = std::filesystem::current_path();
    std::filesystem::current_path(dir.path());
    const auto result = runProgram({"[app]", "--text-format", "{sourceFile} {message}", "--", "[one,two]"});
    std::filesystem::current_path(startDir);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, "[app] literal\n[one,two] comma\n");
}

TEST(CliInputTest, RepeatableOptionsLeaveFollowingFilesForInput) {
    TempDir dir;
    const auto log = dir.write("app.log",
        "2026-01-01 10:00:00 ERROR: timeout\n"
        "2026-01-01 10:00:01 INFO: ready\n");
    const std::string both = "ERROR timeout\nINFO ready\n";
    const struct {
        std::string option, first, second, singleOutput, repeatedOutput;
        std::string format = "text";
    } cases[] = {
        {"--level", "ERROR", "INFO", "ERROR timeout\n", both},
        {"--keyword", "timeout", "ready", "ERROR timeout\n", both},
        {"--regex", "^time", "^ready", "ERROR timeout\n", both},
        {"--exclude-keyword", "timeout", "ready", "INFO ready\n", ""},
        {"--exclude-regex", "^time", "^ready", "INFO ready\n", ""},
        {"--field-map", "3=message", "2=level", "UNKNOWN timeout\nUNKNOWN ready\n", both},
        {"--csv-fields", "level", "message", "LEVEL\nERROR\nINFO\n", "LEVEL,MESSAGE\nERROR,timeout\nINFO,ready\n", "csv"},
        {"--json-fields", "level", "message", "{\"LEVEL\":\"ERROR\"}\n{\"LEVEL\":\"INFO\"}\n",
         "{\"LEVEL\":\"ERROR\",\"MESSAGE\":\"timeout\"}\n{\"LEVEL\":\"INFO\",\"MESSAGE\":\"ready\"}\n", "ndjson"},
        {"--stats", "count_by_level", "unique_messages", both, both},
        {"--map-level", "ERROR=FATAL", "INFO=DEBUG", "FATAL timeout\nINFO ready\n", "FATAL timeout\nDEBUG ready\n"},
    };

    for (const auto& [option, first, second, singleOutput, repeatedOutput, format] : cases) {
        SCOPED_TRACE(option);
        const auto check = [&](std::vector<std::string> args, bool repeated = false) {
            SCOPED_TRACE(::testing::PrintToString(args));
            args.insert(args.end(), {"--logic", "OR", "--text-format", "{level} {message}", "--format", format});
            const auto result = runProgram(args);
            EXPECT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, repeated ? repeatedOutput : singleOutput);
            if (option == "--stats") {
                EXPECT_NE(result.err.find("log_level_count"), std::string::npos);
                EXPECT_EQ(result.err.contains("unique_messages"), repeated);
            }
        };
        check({option, first, log});
        check({option + "=" + first, log});
        check({log, option, first});
        check({option, first, option + "=" + second, log}, true);
    }
}

TEST(CliInputTest, DirectoryInputFailsWithMessageNamingDirectory) {
    TempDir dir;
    const std::string dirPath = dir.path().string();

    for (const bool stream : {false, true}) {
        std::vector<std::string> args{dirPath};
        if (stream) args.emplace_back("--stream");
        const auto res = runProgram(args);
        ASSERT_FALSE(res.timedOut);
        EXPECT_EQ(res.exitCode, 1);
        EXPECT_NE(res.err.find(dirPath), std::string::npos) << res.err;
    }

    LogAnalyzer analyzer;
    const auto loadRes = analyzer.loadAndReplace(dirPath, ParserErrorAction::Warn);
    ASSERT_FALSE(loadRes.has_value());
    EXPECT_EQ(loadRes.error().code, Code::FileNotReadable);

    const auto appendRes = analyzer.append(dirPath, ParserErrorAction::Warn);
    ASSERT_FALSE(appendRes.has_value());
    EXPECT_EQ(appendRes.error().code, Code::FileNotReadable);

    const auto streamRes = analyzer.analyzeStream({dirPath}, [](const LogEntry&) { return true; }, ParserErrorAction::Warn);
    ASSERT_FALSE(streamRes.has_value());
    EXPECT_EQ(streamRes.error().code, Code::FileNotReadable);
}

TEST(CliInputTest, TheWarningNamesCompressedInput) {
    TempDir dir;
    const ProgramOptions options{.input = "\x1f\x8b\x08"};
    const auto path = dir.write("app.log.1.gz", options.input);
    for (const auto& args : std::vector<std::vector<std::string>>{{path}, {"-"}, {"-", "--input-format", "json"}}) {
        const auto result = runProgram(args, options);
        EXPECT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.err.contains(": (gzip data, read it through gunzip -c) \\x1f")) << result.err;
    }
    const auto plain = runProgram({"-"}, {.input = "\x1f\x08\x8b"});
    EXPECT_EQ(plain.exitCode, 0) << plain.err;
    EXPECT_FALSE(plain.err.contains("gzip"));
}

TEST(CliInputTest, TerminalWithoutFilesStopsWithUsageError) {
    run_program_detail::ScopedFd master, slave;
    run_program_detail::makeTerminal(master, slave);
    const char* terminal = ::ttyname(slave.get());
    ASSERT_NE(terminal, nullptr);
    const auto res = runProgram({}, {.stdinFile = terminal});
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 1);
    EXPECT_NE(res.err.find("No input files provided"), std::string::npos) << res.err;
    EXPECT_NE(res.err.find("or pipe data into the program"), std::string::npos) << res.err;
}

TEST(CliInputTest, SourceDedupUsesCapturesForFilesAndStdinInBothModes) {
    TempDir dir;
    const std::string content = "a\nb\na\n";
    const auto path = dir.write("sources.log", content);
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{path, "--pattern", "(.)", "--dedup-field", "source",
                                      "--format", "ndjson", "--json-fields", "source"};
        if (stream) args.emplace_back("--stream");
        args.insert(args.end(), {"--field-map", "1=msg"});
        const auto unmapped = runProgram(args);
        ASSERT_EQ(unmapped.exitCode, 0) << unmapped.err;
        EXPECT_EQ(unmapped.out, "{\"SOURCE_FILE\":\"" + path + "\"}\n");

        args.back() = "1=source";
        const auto file = runProgram(args);
        ASSERT_EQ(file.exitCode, 0) << file.err;
        EXPECT_EQ(file.out, "{\"SOURCE_FILE\":\"a\"}\n{\"SOURCE_FILE\":\"b\"}\n");
        args.front() = "-";
        const auto piped = runProgram(args, {.input = content});
        ASSERT_EQ(piped.exitCode, 0) << piped.err;
        EXPECT_EQ(piped.out, file.out);

        args.front() = path;
        args.insert(args.end(), {"--field-map", "1=id"});
        const auto warning = runProgram(args);
        ASSERT_EQ(warning.exitCode, 0) << warning.err;
        EXPECT_TRUE(warning.err.contains("line 1 in " + path)) << warning.err;
    }
}

TEST(CliInputTest, EmptyAndLiteralStdinSourcesAreDistinctAfterDeduplication) {
    const std::string input = ":\nstdin:\n";
    for (bool stream : {false, true}) {
        for (bool multiline : {false, true}) {
            SCOPED_TRACE(::testing::Message() << "stream=" << stream << " multiline=" << multiline);
            std::vector<std::string> args{"-", "--pattern", "(.*):", "--format", "ndjson",
                "--json-fields", "source", "--dedup-field", "source"};
            if (stream) args.emplace_back("--stream");
            if (multiline) args.insert(args.end(), {"--multiline-start-pattern", "^"});
            args.insert(args.end(), {"--field-map", "1=source"});
            const auto mapped = runProgram(args, {.input = input});
            ASSERT_EQ(mapped.exitCode, 0) << mapped.err;
            EXPECT_EQ(mapped.out, "{\"SOURCE_FILE\":\"\"}\n{\"SOURCE_FILE\":\"stdin\"}\n");

            args.back() = "1=msg";
            const auto unmapped = runProgram(args, {.input = input});
            ASSERT_EQ(unmapped.exitCode, 0) << unmapped.err;
            EXPECT_EQ(unmapped.out, "{\"SOURCE_FILE\":\"stdin\"}\n");
        }
    }
}

TEST(CliInputTest, MappedSourceGroupOnStdinIsPreservedInStreamMode) {
    const std::string content =
        "auth.log INFO first line\n"
        "db.log ERROR second line\n";
    const std::vector<std::string> baseArgs{
        "-",
        "--pattern", R"(^(\S+) (\w+) (.*)$)",
        "--field-map", "1=source_file",
        "--field-map", "2=level",
        "--field-map", "3=message",
        "--text-format", "{sourceFile} {level} {message}",
    };

    // Single-line stream mode
    auto streamArgs = baseArgs;
    streamArgs.emplace_back("--stream");
    const auto streamRes = runProgram(streamArgs, {.input = content});
    ASSERT_FALSE(streamRes.timedOut);
    ASSERT_EQ(streamRes.exitCode, 0) << streamRes.err;
    EXPECT_EQ(streamRes.out, "auth.log INFO first line\ndb.log ERROR second line\n");

    // Buffered / multiline flushRemaining path in stream mode
    auto multiArgs = streamArgs;
    multiArgs.insert(multiArgs.end(), {"--multiline-start-pattern", R"(^\S+ )"});
    const auto multiRes = runProgram(multiArgs, {.input = content});
    ASSERT_FALSE(multiRes.timedOut);
    ASSERT_EQ(multiRes.exitCode, 0) << multiRes.err;
    EXPECT_EQ(multiRes.out, "auth.log INFO first line\ndb.log ERROR second line\n");

    // Batch mode on stdin
    const auto batchRes = runProgram(baseArgs, {.input = content});
    ASSERT_FALSE(batchRes.timedOut);
    ASSERT_EQ(batchRes.exitCode, 0) << batchRes.err;
    EXPECT_EQ(batchRes.out, "auth.log INFO first line\ndb.log ERROR second line\n");
}

TEST(CliInputTest, UnreadableStdinIsAnErrorAndLeavesTheOutputAlone) {
    TempDir dir;
    const std::string output = dir.write("kept.txt", "keep me\n");
    // A directory can be opened, but every read from it fails.
    for (const std::vector<std::string>& mode : {std::vector<std::string>{}, {"-"}, {"-", "--stream"}}) {
        auto args = mode;
        args.insert(args.end(), {"--output", output});
        const auto result = runProgram(args, {.stdinFile = dir.path().string()});
        ASSERT_FALSE(result.timedOut);
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_NE(result.err.find("stdin"), std::string::npos) << result.err;
        std::string kept;
        std::getline(std::ifstream(output), kept, '\0');
        EXPECT_EQ(kept, "keep me\n");
    }
}

TEST(CliInputTest, LoaderMissingFileReturnsFileNotFoundAndReadErrorReturnsFileNotReadable) {
    TempDir dir;
    const std::string missing = (dir.path() / "does-not-exist.log").string();
    LogAnalyzer analyzer;

    const auto loadRes = analyzer.load(missing, ParserErrorAction::Warn);
    ASSERT_FALSE(loadRes.has_value());
    EXPECT_EQ(loadRes.error().code, Code::FileNotFound);

    const auto appendRes = analyzer.append(missing, ParserErrorAction::Warn);
    ASSERT_FALSE(appendRes.has_value());
    EXPECT_EQ(appendRes.error().code, Code::FileNotFound);

    FailingStreambuf failingBuf("2026-01-01 10:00:00 INFO: ok\n");
    std::istream badStream(&failingBuf);
    const auto streamInRes = analyzer.streamIn(badStream, "broken.log", ParserErrorAction::Warn);
    ASSERT_FALSE(streamInRes.has_value());
    EXPECT_EQ(streamInRes.error().code, Code::FileNotReadable);

    FailingStreambuf failingBuf2("2026-01-01 10:00:00 INFO: ok\n");
    std::istream badStream2(&failingBuf2);
    auto [parsed, report] = analyzer.parseAndReport(badStream2, "broken.log", ParserErrorAction::Warn);
    EXPECT_EQ(report.status, ParseError::FILE_ERROR);

    FailingStreambuf failingInput("2026-01-01 10:00:00 INFO: ok\n");
    auto* const standardInput = std::cin.rdbuf(&failingInput);
    std::size_t visited = 0;
    const auto visitRes = analyzer.visitFile("-", ParserErrorAction::Warn, [&](LogEntry&&) { ++visited; });
    std::cin.rdbuf(standardInput);
    std::cin.clear();
    EXPECT_EQ(visited, 1u);
    ASSERT_FALSE(visitRes.has_value());
    EXPECT_EQ(visitRes.error().code, Code::FileNotReadable);
    ASSERT_FALSE(report.parseErrors.empty());

    // The valid prefix of a failed replacement must not displace the previous entries.
    LogEntry saved;
    saved.message = "saved";
    analyzer.replaceEntries({saved});
    FailingStreambuf partial("2026-01-01 10:00:00 INFO: partial\n");
    const auto savedState = std::cin.rdstate();
    auto* original = std::cin.rdbuf(&partial);
    const auto replacement = analyzer.loadAndReplace("-", ParserErrorAction::Warn);
    std::cin.rdbuf(original);
    std::cin.clear(savedState);
    ASSERT_FALSE(replacement.has_value());
    EXPECT_EQ(replacement.error().code, Code::FileNotReadable);
    EXPECT_EQ(analyzer.getEntriesSnapshot(), std::vector<LogEntry>{saved});

    // Exercise bad() on analyzeStream via std::cin rdbuf swap (restored on exit).
    FailingStreambuf failingCinBuf("2026-01-01 10:00:00 INFO: ok\n");
    std::streambuf* savedCinBuf = std::cin.rdbuf(&failingCinBuf);
    std::cin.clear();
    const auto badStreamRes = analyzer.analyzeStream({"-"}, [](const LogEntry&) { return true; }, ParserErrorAction::Warn);
    std::cin.rdbuf(savedCinBuf);
    std::cin.clear();
    ASSERT_FALSE(badStreamRes.has_value());
    EXPECT_EQ(badStreamRes.error().code, Code::FileNotReadable);
}

} // namespace
