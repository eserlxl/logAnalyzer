// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "core/log/json_parser_factory.h"
#include "core/log/parser.h"
#include "export/core.h"
#include "utils/core.h"
#include "utils/dedup.h"
#include "utils/string.h"
#include "config/cli.h"
#include "config/cli_helpers.h"
#include "config/utils.h"
#include "filter/concrete_filters.h"
#include "filter/condition_evaluation.h"
#include "filter/legacy.h"
#include "filter/parser.h"
#include "filter/types.h"
#include "stats/helpers.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <variant>
#include <vector>
#if defined(_WIN32)
#include <io.h>
#else
#include <atomic>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace filter;

namespace {
// Where a new file at this path would appear, or the path as written if a folder above is closed to this user.
std::filesystem::path prospectivePath(const std::filesystem::path& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto current = fs::absolute(path, ec);
    std::unordered_set<fs::path> visited;
    while (!ec) {
        // weakly_canonical resolves the parent but leaves a dangling final link in place.
        current = fs::weakly_canonical(current, ec);
        if (ec) break;
        const auto status = fs::symlink_status(current, ec);
        if (ec == std::errc::no_such_file_or_directory) return current;
        if (ec) break;
        if (!fs::is_symlink(status)) return current;
        if (!visited.insert(current).second) break;
        const auto target = fs::read_symlink(current, ec);
        current = current.parent_path() / target;
    }
    return path.lexically_normal();
}

// Whether writing to outputPath would write to the file otherPath. Devices and pipes hold no content that could be lost.
std::expected<bool, std::error_code> pathsReferToSameFile(const std::filesystem::path& otherPath,
                                                        const std::filesystem::path& outputPath) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto outputStatus = fs::status(outputPath, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) return std::unexpected(ec);
    if (fs::exists(outputStatus)) {
        if (!fs::is_regular_file(outputStatus)) return false;
        const bool same = fs::equivalent(otherPath, outputPath, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) return std::unexpected(ec);
        return same;
    }
    // A file that exists is not the new one, and a pipe behind /dev/stdin has no path to compare.
    if (fs::exists(otherPath, ec)) return false;
    return prospectivePath(otherPath) == prospectivePath(outputPath);
}

template <typename T>
bool sameRegularFile(std::FILE* stream, const T& other) {
#if defined(_WIN32)
    (void)stream;
    (void)other;
    return false;
#else
    struct stat first {}, second {};
    if (::fstat(::fileno(stream), &first) != 0 || !S_ISREG(first.st_mode)) {
        return false;
    }
    if constexpr (std::is_same_v<T, std::string>) {
        if (other.empty() || ::stat(other.c_str(), &second) != 0) return false;
    } else if (::fstat(::fileno(other), &second) != 0) {
        return false;
    }
    return S_ISREG(second.st_mode) && first.st_dev == second.st_dev && first.st_ino == second.st_ino;
#endif
}

bool isTerminal(std::FILE* stream) {
#if defined(_WIN32)
    return _isatty(_fileno(stream)) != 0;
#else
    return ::isatty(::fileno(stream)) != 0;
#endif
}

// Messages quote names and values of logs, files and settings, and a terminal would act on control characters in them.
class VisibleMessages : public std::streambuf {
public:
    VisibleMessages() : terminal_(isTerminal(stderr) ? std::cerr.rdbuf() : nullptr) {
        if (terminal_) std::cerr.rdbuf(this);
    }
    ~VisibleMessages() override {
        if (terminal_) std::cerr.rdbuf(terminal_);
    }

private:
    std::streamsize xsputn(const char* text, std::streamsize size) override {
        const auto visible = Exporter::visibleControls(std::string(text, static_cast<size_t>(size)), LogControls::Show);
        return terminal_->sputn(visible.data(), std::ssize(visible)) == std::ssize(visible) ? size : 0;
    }
    int_type overflow(int_type c) override {
        if (c == traits_type::eof()) return traits_type::not_eof(c);
        const char byte = traits_type::to_char_type(c);
        return xsputn(&byte, 1) == 1 ? c : traits_type::eof();
    }
    int sync() override { return terminal_->pubsync(); }

    std::streambuf* terminal_;
};

#if !defined(_WIN32)
CancellationToken streamInterruptToken;
static_assert(std::atomic<bool>::is_always_lock_free);
// Set before the handler is installed.
int streamInterruptNullFd = -1;
bool streamInterruptNewline = false;

// Runs in a signal handler: use only lock-free atomics and async-signal-safe calls.
void handleStreamInterrupt(int) {
    const int savedErrno = errno;
    streamInterruptToken.cancel();
    if (streamInterruptNullFd >= 0) {
        while (::dup2(streamInterruptNullFd, STDIN_FILENO) < 0 && errno == EINTR) {}
    }
    if (streamInterruptNewline) {
        // The terminal has written ^C. Do not wait for a terminal that is stopped or full: nothing could end the program then.
        pollfd terminal{STDERR_FILENO, POLLOUT, 0};
        if (::poll(&terminal, 1, 0) == 1 && (terminal.revents & POLLOUT)) (void)!::write(STDERR_FILENO, "\n", 1);
    }
    errno = savedErrno;
}

// The first Ctrl-C then ends the input, and the program still writes its results. The second one ends the program at once.
std::optional<CancellationToken*> endInputOnInterrupt(bool readFromStdin) {
    struct sigaction action {};
    if (::sigaction(SIGINT, nullptr, &action) != 0 || action.sa_handler == SIG_IGN) return std::nullopt;
    if (readFromStdin && (streamInterruptNullFd = ::open("/dev/null", O_RDONLY | O_CLOEXEC)) < 0) return std::nullopt;
    streamInterruptNewline = isTerminal(stderr);
    action = {};
    action.sa_handler = handleStreamInterrupt;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART | SA_RESETHAND;
    if (::sigaction(SIGINT, &action, nullptr) != 0) return std::nullopt;
    return &streamInterruptToken;
}
#endif

struct OutputTarget {
    std::string outputPath;
    std::ofstream outFile;
    std::ostream *outputStream = &std::cout;

    explicit OutputTarget(std::string path) : outputPath(std::move(path)) {}

    bool ensureOpen() {
        if (outputPath.empty()) {
            return true;
        }
        outFile.open(outputPath);
        if (!outFile.is_open()) {
            std::cerr << "Error: Could not open output file: " << outputPath << '\n';
            return false;
        }
        outputStream = &outFile;
        return true;
    }

    // operator<< does not throw on a failed write (disk full, broken pipe); it only
    // sets failbit/badbit. Flush and check so a truncated/failed write is reported and
    // surfaced as a non-zero exit instead of a silent success.
    bool writeOk() const {
        outputStream->flush();
        if (outputStream->good()) {
            return true;
        }
        std::cerr << "Error: failed to write output to " << (outputPath.empty() ? "standard output" : outputPath) << '\n';
        return false;
    }
};

bool loadAndValidateSettings(
    LogAnalyzerSettings& cliSettings,
    const CLIConfig::CLIOptions& cliOptions,
    LogAnalyzerSettings& analyzerSettings,
    std::vector<std::string>& pathsToKeep) {
    if (!cliOptions.configPath.empty()) {
        std::set<std::string> unsetVariables;
        auto loadedSettings = LogAnalyzerSettings::fromFile(cliOptions.configPath, true, &pathsToKeep, &unsetVariables);
        for (const auto& name : unsetVariables) {
            std::cerr << "Warning: The environment variable '" << name << "' in " << cliOptions.configPath
                      << (pathsToKeep.size() > cliOptions.filePaths.size() + 1 ? " or a file that it includes" : "")
                      << " is not set. Its value is empty.\n";
        }
        if (loadedSettings) {
            analyzerSettings = std::move(*loadedSettings);
        } else {
            for (const auto& err : loadedSettings.error()) {
                std::cerr << "Configuration error in " << cliOptions.configPath << ": " << err << '\n';
            }
            return false;
        }
    }

    if (!cliOptions.fieldMaps.empty()) {
        // Mappings count the groups of a pattern, so a new pattern leaves those of the file without a meaning.
        if (cliOptions.configPath.empty() || cliOptions.parsePatternSpecified) {
            analyzerSettings.fieldMappings.clear();
        }
        // Explicit --field-map entries take precedence even when they match the built-in mappings.
        ConfigUtils::mergeFieldMappings(analyzerSettings.fieldMappings, cliSettings.fieldMappings);
        cliSettings.fieldMappings.clear();
    }
    analyzerSettings.merge(cliSettings);
    cliOptions.applyTopMessagesCount(analyzerSettings);
    if (cliOptions.parsePatternSpecified) {
        analyzerSettings.lineParsePattern = cliSettings.lineParsePattern;
    }

    {
        auto validationErrors = analyzerSettings.validate();
        if (!validationErrors.empty()) {
            for (const auto& e : validationErrors) {
                std::cerr << "Configuration error: " << e << '\n';
            }
            return false;
        }
    }
    if (cliOptions.inputFormat != "json" &&
        std::ranges::none_of(analyzerSettings.fieldMappings, [](const auto& mapping) { return mapping.groupIndex.has_value(); })) {
        std::cerr << "Configuration error: 'fieldMappings' has no 'groupIndex' for text input. Add one, or pass --input-format json if every line is JSON.\n";
        return false;
    }

    return true;
}

void prepareExportSettings(ExportSettings& exportSettings, const CLIConfig::CLIOptions& cliOptions) {
    if (cliOptions.countOnly) { // No entry is written, so none has to keep its original line.
        exportSettings.fieldsToExport.clear();
        exportSettings.textFormatString.reset();
        return;
    }
    const auto outputFormat = exportSettings.format.value_or(ExportFormat::PLAINTEXT);
    if (!exportSettings.textFormatString) {
        exportSettings.textFormatString = cliOptions.textOutputFormat;
        exportSettings.keepRecognizedText = outputFormat == ExportFormat::PLAINTEXT;
    }

    const auto& cliFields = outputFormat == ExportFormat::CSV ? cliOptions.csvFields : cliOptions.jsonFields;
    if (!cliFields.empty()) {
        exportSettings.fieldsToExport.clear();
        for (const auto& raw : cliFields) {
            const auto [field, alias] = CLIConfigHelpers::parseFieldAlias(raw);
            // The command line parser has refused names that are not valid.
            if (auto mapping = ExportFieldMapping::fromName(field, alias)) {
                exportSettings.fieldsToExport.push_back(std::move(*mapping));
            }
        }
    }
    if (cliOptions.streamMode && outputFormat == ExportFormat::CSV && exportSettings.fieldsToExport.empty()) {
        exportSettings.fieldsToExport = {
            {LogEntryField::TIMESTAMP, "Timestamp"},
            {LogEntryField::LEVEL, "Level"},
            {LogEntryField::MESSAGE, "Message"},
            {LogEntryField::SOURCE_FILE, "File"},
        };
    }
}

bool validateOutputPaths(const std::string& outputPath, const CLIConfig::CLIOptions& cliOptions,
                         const std::vector<std::string>& pathsToKeep, bool statisticsEnabled) {
    const std::string statsPath = cliOptions.statsOutputPath == "-" ? "" : cliOptions.statsOutputPath;
    const bool usesStandardOutput = outputPath.empty() || (statisticsEnabled && cliOptions.statsOutputPath == "-");
    // Refuse conflicting output paths before opening or truncating any file.
    if (usesStandardOutput && cliOptions.readFromStdin && sameRegularFile(stdout, stdin)) {
        std::cerr << "Error: standard output and standard input cannot refer to the same file\n";
        return false;
    }
    if (outputPath.empty() && statisticsEnabled && sameRegularFile(stdout, statsPath)) {
        std::cerr << "Error: standard output and --stats-output cannot refer to the same file: "
                  << statsPath << '\n';
        return false;
    }
    const auto conflict = [](const std::string& other, const std::string& path, const char* message) {
        if (other.empty() || path.empty()) return false;
        const auto same = pathsReferToSameFile(other, path);
        if (!same) {
            std::cerr << "Error: Cannot compare " << other << " and " << path << ": " << same.error().message() << '\n';
            return true;
        }
        if (*same) std::cerr << "Error: " << message << path << '\n';
        return *same;
    };
    if (conflict(outputPath, statsPath, "--output and --stats-output cannot refer to the same file: ")) {
        return false;
    }
    for (const auto& inputPath : pathsToKeep) {
        if (usesStandardOutput && sameRegularFile(stdout, inputPath)) {
            std::cerr << "Error: standard output cannot overwrite input file: " << inputPath << '\n';
            return false;
        }
        if (conflict(inputPath, outputPath, "--output cannot overwrite input file: ") ||
            conflict(inputPath, statsPath, "--stats-output cannot overwrite input file: ")) {
            return false;
        }
    }
    if (cliOptions.readFromStdin) {
        if (sameRegularFile(stdin, outputPath)) {
            std::cerr << "Error: --output cannot overwrite standard input file: " << outputPath << '\n';
            return false;
        }
        if (sameRegularFile(stdin, statsPath)) {
            std::cerr << "Error: --stats-output cannot overwrite standard input file: "
                      << statsPath << '\n';
            return false;
        }
    }
#if !defined(_WIN32)
    // The files are written last. Opening one here would empty it and give the reader of a named pipe an early end.
    const auto unusable = [](const std::string& path, const char* name) {
        if (path.empty()) return false;
        // An old container runtime answers EPERM to every call that it does not know.
        const auto writable = [](const std::filesystem::path& target, int mode) {
            return ::faccessat(AT_FDCWD, target.c_str(), mode, AT_EACCESS) == 0 || errno == EPERM;
        };
        std::filesystem::path target = path;
        std::error_code ec;
        const auto status = std::filesystem::status(target, ec);
        if (!std::filesystem::is_directory(status) && !std::filesystem::is_socket(status)) {
            if (writable(target, W_OK)) return false;
            if (errno == ENOENT) {
                // The folder of a new file decides, for a dangling link the one that the link names.
                if (std::filesystem::is_symlink(target, ec)) target = prospectivePath(target);
                if (writable(target.has_parent_path() ? target.parent_path() : ".", W_OK | X_OK)) return false;
            }
        }
        std::cerr << "Error: Could not open " << name << ": " << path << '\n';
        return true;
    };
    if (unusable(outputPath, "output file") || (statisticsEnabled && unusable(statsPath, "stats output file"))) return false;
#endif
    return true;
}

bool buildFilters(
    const LogAnalyzerSettings& analyzerSettings,
    const CLIConfig::CLIOptions& cliOptions,
    CompositeFilter& rootFilter,
    std::vector<FilterExpression>& expressions) {
    for (const auto& rule : analyzerSettings.filterRules) {
        auto condition = createFilterRuleCondition(rule);
        if (!condition) {
            std::cerr << "Error: Invalid configuration filter rule: " << condition.error().toString() << '\n';
            return false;
        }
        expressions.emplace_back(std::move(*condition));
    }

    if (cliOptions.minLogLevel) rootFilter.add(std::make_shared<MinLevelFilter>(*cliOptions.minLogLevel));
    if (cliOptions.maxLogLevel) rootFilter.add(std::make_shared<MaxLevelFilter>(*cliOptions.maxLogLevel));
    if (!cliOptions.filterLevels.empty()) {
        auto levelSet = std::make_shared<CompositeFilter>(CompositeFilter::Logic::OR);
        for (auto l : cliOptions.filterLevels) levelSet->add(std::make_shared<LevelFilter>(l));
        rootFilter.add(levelSet);
    }

    const auto addTexts = [&](CompositeFilter& target, const auto& keywords, const auto& patterns, const char* kind) {
        for (const auto& keyword : keywords) target.add(std::make_shared<KeywordFilter>(keyword, cliOptions.keywordCaseSensitive));
        for (const auto& pattern : patterns) {
            auto regexFilter = RegexFilter::create(pattern, cliOptions.keywordCaseSensitive);
            if (!regexFilter) {
                std::cerr << "Error: Invalid regex pattern for " << kind << " filter: " << regexFilter.error().toString() << '\n';
                return false;
            }
            target.add(*regexFilter);
        }
        return true;
    };
    if (!cliOptions.filterKeywords.empty() || !cliOptions.regexPatterns.empty()) {
        auto included = std::make_shared<CompositeFilter>(cliOptions.filterLogic == FilterLogicalOperator::OR
            ? CompositeFilter::Logic::OR : CompositeFilter::Logic::AND);
        if (!addTexts(*included, cliOptions.filterKeywords, cliOptions.regexPatterns, "inclusion")) return false;
        rootFilter.add(included);
    }
    if (!cliOptions.excludeKeywords.empty() || !cliOptions.excludeRegexPatterns.empty()) {
        auto excluded = std::make_shared<CompositeFilter>(CompositeFilter::Logic::OR);
        if (!addTexts(*excluded, cliOptions.excludeKeywords, cliOptions.excludeRegexPatterns, "exclusion")) return false;
        rootFilter.add(std::make_shared<ExclusionFilter>(excluded));
    }

    if (cliOptions.startTime || cliOptions.endTime) {
        rootFilter.add(std::make_shared<TimeRangeFilter>(
            cliOptions.startTime.value_or(std::chrono::system_clock::time_point::min()),
            cliOptions.endTime.value_or(std::chrono::system_clock::time_point::max())
        ));
    }

    if (!cliOptions.complexFilterExpression.empty()) {
        auto expressionResult = filter::parseQuery(cliOptions.complexFilterExpression);
        if (!expressionResult) {
            // --expression status = 500
            const bool cut = cliOptions.complexFilterExpression.find_first_of(" !\"'()<=>~") == std::string::npos;
            std::cerr << "Error: Invalid --expression filter: " << expressionResult.error().toString()
                      << (cut ? ". Quote the whole expression, as in 'level = ERROR'.\n" : "\n");
            return false;
        }
        expressions.push_back(std::move(*expressionResult));
    } else if (analyzerSettings.rootFilterExpression) {
        expressions.push_back(*analyzerSettings.rootFilterExpression);
    }

    return true;
}

bool checkInputs(const CLIConfig::CLIOptions& cliOptions, bool& hasLiveInput) {
    // A pipe can deliver its next line much later, so its entries must not wait in a buffer.
    hasLiveInput = cliOptions.readFromStdin;
#if !defined(_WIN32)
    // Reading no bytes fails at once on a closed descriptor or a folder, and never waits for a line.
    if (char none; cliOptions.readFromStdin && ::read(STDIN_FILENO, &none, 0) < 0) {
        std::cerr << "Error: File not readable: stdin\n";
        return false;
    }
    if (struct stat input{}; ::fstat(STDIN_FILENO, &input) == 0 && S_ISREG(input.st_mode)) hasLiveInput = false;
#endif

    // Verify all named inputs before opening any output file.
    for (const auto& inputPath : cliOptions.filePaths) {
        std::error_code ec;
        const auto status = std::filesystem::status(inputPath, ec);
        if (ec) {
            std::cerr << "Error: Cannot access input file: " << inputPath << " (" << ec.message() << ")\n";
            return false;
        }
        if (std::filesystem::is_directory(status)) {
            std::cerr << "Error: Input path is a directory: " << inputPath << '\n';
            return false;
        }
        if (!std::filesystem::is_regular_file(status)) {
#if !defined(_WIN32)
            // Opening and closing a named pipe here would disconnect its writer.
            if (std::filesystem::is_socket(status) || ::access(inputPath.c_str(), R_OK) != 0) {
                std::cerr << "Error: File not readable: " << inputPath << '\n';
                return false;
            }
#endif
            hasLiveInput = true;
        } else if (!std::ifstream(inputPath).is_open()) {
            std::cerr << "Error: Could not open input file: " << inputPath << '\n';
            return false;
        }
    }
    return true;
}

bool writeReports(std::ostream& out, const std::map<std::string, nlohmann::json>& reports, int jsonIndent) {
    const bool terminal = (&out == &std::cerr && isTerminal(stderr)) || (&out == &std::cout && isTerminal(stdout));
    for (const auto& reportPair : reports) {
        out << dumpLogJson(reportPair.second, jsonIndent, terminal ? LogControls::Show : LogControls::Keep) << '\n';
    }
    out.flush();
    return out.good();
}

bool writeStatistics(
    const LogAnalyzer& analyzer,
    const CLIConfig::CLIOptions& cliOptions,
    int jsonIndent) {
    auto reports = analyzer.getAllStatisticReports();
    if (!cliOptions.statsOutputPath.empty()) {
        const bool standardOutput = cliOptions.statsOutputPath == "-" || sameRegularFile(stdout, cliOptions.statsOutputPath);
        std::ofstream statsFile;
        if (!standardOutput) statsFile.open(cliOptions.statsOutputPath);
        if (!standardOutput && !statsFile.is_open()) {
            std::cerr << "Error: Could not open stats output file: " << cliOptions.statsOutputPath << '\n';
            return false;
        }
        if (!writeReports(standardOutput ? std::cout : statsFile, reports, jsonIndent)) {
            std::cerr << "Error: failed to write stats output to " << (standardOutput ? "standard output" : cliOptions.statsOutputPath) << '\n';
            return false;
        }
        return true;
    }
    std::cerr << "\n--- Statistics ---\n";
    return writeReports(std::cerr, reports, jsonIndent);
}

bool isOrdering(FilterOperator op) {
    return filter::detail::isRelationalOperator(op) && op != FilterOperator::EQUALS && op != FilterOperator::NOT_EQUALS;
}

// Whether a run reads JSON or logfmt lines, which name their fields by keys.
bool readsKeys(const CLIConfig::CLIOptions& options, const LogAnalyzerSettings& settings) {
    return options.inputFormat == "json" ||
           (settings.recognizeFormats && settings.lineParsePattern == DEFAULT_LOG_REGEX_PATTERN_INTERNAL);
}

// Settings that are valid but do not do what they seem to say.
void warnAboutSettings(const LogAnalyzerSettings& settings, const CLIConfig::CLIOptions& options,
                       const FilterExpression& expression) {
    auto patterns = options.regexPatterns;
    patterns.insert(patterns.end(), options.excludeRegexPatterns.begin(), options.excludeRegexPatterns.end());
    std::set<std::string> withUnit;
    expression.visit([&](const FilterCondition& condition) {
        static const std::regex numberWithUnit(R"((?!\d{8}T\d)([+-]?(\d+(\.\d+)?|\.\d+)\s*[A-Za-z%/\x80-\xff]+\s*)+)"); // 5 %, 1h 30m, 10MB/s
        const auto* text = std::get_if<std::string>(&condition.value);
        if (!text) return;
        if (condition.op == FilterOperator::REGEX) patterns.push_back(*text);
        if (isOrdering(condition.op) && condition.comparisonType() == FilterValueType::AUTO &&
            std::regex_match(Utils::trim(*text), numberWithUnit) && withUnit.insert(*text).second) {
            std::cerr << "Warning: The filter compares '" << *text << "' as text, letter by letter, not as a number.\n";
        }
    });
    const bool readsGroups = options.inputFormat != "json";
    if (readsGroups) {
        patterns.push_back(settings.lineParsePattern);
        patterns.push_back(settings.logEntryStartPattern.value_or(""));
    }
    for (const auto& mapping : settings.fieldMappings) {
        if (!(readsGroups && mapping.groupIndex) && !(readsKeys(options, settings) && mapping.key)) continue;
        const auto* field = std::get_if<LogEntryField>(&mapping.field);
        if (field && *field == LogEntryField::STRUCTURED_FIELD) {
            patterns.insert(patterns.end(), mapping.formats.begin(), mapping.formats.end());
            continue;
        }
        for (const auto& format : mapping.formats) {
            if (!field || *field != LogEntryField::TIMESTAMP) {
                std::cerr << "Warning: The format '" << format
                          << "' has no effect. Only the fields timestamp and structured_field use one.\n";
                continue;
            }
            // Only the letters: dMYHMS for %d.%M.%Y %H:%M:%S. The month stands beside a day or a year, the minute beside an
            // hour or a second, and each of them once.
            static const std::regex other("%[nt%]|%[EO]?(.)|[^%]");
            static const std::regex mixedUp("M.*[MTR]|[TR].*M|^(?!.*[MTR]).*(m.*[mDFbB]|[DFbB].*m)|(^|[^HIklpSTRz])M(?![HIklpSTRz])|"
                                            "(^|[^aAbBdejuwyYCgGUVW])m(?![aAbBdejuwyYCgGUVW])");
            if (std::regex_search(std::regex_replace(format, other, "$1"), mixedUp)) {
                std::cerr << "Warning: The time format '" << format << "' seems to mix up %m, the month, and %M, the minute.\n";
            }
        }
    }
    // [^]]+, [^] ], [^][] or [^][:space:]], but not [^]* or ([^]) for any character
    static const std::regex closedTwice(R"(\[\^\](\[[\]:]|([^\[\]\\*+?{()|]|\\[A-Za-z])*\]))");
    std::set<std::string> warned;
    for (const auto& pattern : patterns) {
        if (std::regex_search(pattern, closedTwice) && warned.insert(pattern).second) {
            std::cerr << "Warning: [^] in the pattern '" << pattern << "' matches any character. Write [^\\]] for all but ]"
                      << (options.configPath.empty() ? ".\n" : ", or [^\\\\]] in a JSON file.\n");
        }
    }
}

// The checked options and the objects that both modes work with.
struct RunContext {
    LogAnalyzer& analyzer;
    const ExportSettings& exportSettings;
    const CLIConfig::CLIOptions& cliOptions;
    const std::vector<std::string>& inputPaths;
    const CompositeFilter& rootFilter;
    const FilterExpression& expression;
    ParserErrorAction parserErrorAction;
    const std::vector<StatisticConfig>& statisticConfigs;
    OutputTarget& output;

    // Only statistics on a page or on deduplicated entries need the sorted rows of a count.
    bool countDirectly() const {
        return cliOptions.countOnly && (statisticConfigs.empty() || (cliOptions.dedupField.empty() &&
            !cliOptions.last && !cliOptions.limit && cliOptions.offset.value_or(0) == 0));
    }
};

// For a standard field that no entry has: host=a in a message does not fill it, and neither does "tid": 7 in a JSON log.
std::string hintAboutPairs(const CLIConfig::CLIOptions& options, const std::string& spelling = "custom.NAME", bool outsideMessage = false) {
    return (outsideMessage || options.inputFormat == "json" ? " A key NAME that fills no standard field is "
                                                            : " A pair NAME=VALUE in a message is ") + spelling + '.';
}

// For a field that no entry has: a log in JSON or logfmt can hold these keys all the same, but the reader takes them for other fields.
std::string hintAboutKey(const RunContext& run, std::string key) {
    const auto settings = run.analyzer.getSettings();
    if (!readsKeys(run.cliOptions, settings)) return "";
    std::map<std::string, std::string> fields{
        {"hostname", "host"}, {"ts", "timestamp"}, {"@timestamp", "timestamp"}, {"log.level", "level"}};
    for (const auto& mapping : settings.fieldMappings) {
        if (!mapping.key) continue;
        const auto* field = std::get_if<LogEntryField>(&mapping.field);
        fields[*mapping.key] = field ? Utils::toLower(Utils::logEntryFieldToString(*field)) : std::get<std::string>(mapping.field);
    }
    if (key.starts_with("custom.")) key.erase(0, 7);
    const auto field = fields.find(key);
    if (field == fields.end()) return "";
    return " In JSON and logfmt, the key '" + key + "' is read as '" + field->second + "'.";
}

// Chooses the entries of a run. A misspelled field looks like a log without matches, so if nothing matches, a person at a
// terminal learns which fields no entry has.
class EntryFilter {
public:
    explicit EntryFilter(const RunContext& context) : run(context) {
        if (!isTerminal(stderr)) return;
        const auto& options = run.cliOptions;
        if (options.startTime || options.endTime) {
            watched.push_back({FilterCondition(LogEntryField::TIMESTAMP, FilterOperator::IS_PRESENT, {}, FilterValueType::STRING), {}, {}, false});
        }
        if (options.minLogLevel || options.maxLogLevel || !options.filterLevels.empty()) {
            const bool withoutLevel = std::ranges::contains(options.filterLevels, LogLevel::UNKNOWN);
            watched.push_back({FilterCondition(LogEntryField::LEVEL, FilterOperator::IS_PRESENT, {}, FilterValueType::STRING), {}, {}, withoutLevel});
        }
        watch(run.expression, false);
    }

    void configureMessagePairs(DefaultLogParser& parser);

    bool matches(const LogEntry& entry) {
        if (!matched && !watched.empty()) lookAt(entry);
        const auto result = pending ? std::move(*pending) : evaluate(entry);
        pending.reset();
        if (!result && ++failures <= MAX_WARNINGS) {
            std::cerr << "Warning: Failed to evaluate filter for line " << entry.sourceLineNumber.value_or(0) << " in "
                      << entry.sourceFile << ": " << result.error().toString() << '\n';
        }
        matched |= result.value_or(false);
        return result.value_or(false);
    }

    // After an error the rest was not read.
    void report(bool complete) const {
        if (failures > MAX_WARNINGS) {
            std::cerr << "Warning: " << failures - MAX_WARNINGS << " more filter warning(s) suppressed.\n";
        }
        if (matched || seen == 0 || !complete) return;
        // In the configuration, custom.NAME is the key itself, and its rules cannot name a pair at all.
        const auto& options = run.cliOptions;
        const bool cli = !options.complexFilterExpression.empty();
        std::set<std::pair<LogEntryField, std::string>> told;
        for (const auto& field : watched) {
            const auto& [condition, sides, example, comparable, ownNamesakes, outsideMessage] = field;
            // The one warning about a field names the hidden keys of all its conditions.
            std::set<std::string> namesakes;
            for (const auto& other : watched) {
                if (other.condition.field == condition.field) namesakes.insert(other.namesakes.begin(), other.namesakes.end());
            }
            if (comparable && namesakes.empty()) continue;
            const bool custom = condition.field == LogEntryField::CUSTOM;
            auto name = custom ? *condition.customField : Utils::toLower(Utils::logEntryFieldToString(condition.field));
            if (!told.emplace(condition.field, name).second) continue;
            if (custom && (Utils::stringToLogEntryField(name) != LogEntryField::UNKNOWN ||
                           (cli && Utils::caseInsensitiveStarts(name, "custom.")))) {
                name.insert(0, "custom.");
            }
            const auto pairs = hintAboutPairs(options, !cli && !options.configPath.empty()
                ? R"("field": "CUSTOM", "customField": "NAME" in rootFilterExpression)" : "custom.NAME in --expression",
                outsideMessage || (field.canHideKey() && lastPairSearch == 0));
            if (!namesakes.empty() && (example || outsideMessage)) {
                std::string keys;
                for (const auto& key : namesakes) keys += (keys.empty() ? "'" : " or '") + key + '\'';
                std::cerr << "Warning: The filter asks for the standard field '" << name << "', not for the key " << keys
                          << " of the input." << pairs << '\n';
            } else if (example) {
                std::cerr << "Warning: The filter can compare no value of '" << name << "', for example '"
                          << Utils::formatErrorPreview(*example) << "'.\n";
            } else if (condition.field == LogEntryField::LEVEL && unknownLevels) {
                std::cerr << "Warning: No entry has a known level. Use --map-level for other names.\n";
            } else {
                std::cerr << "Warning: No entry has the field '" << name << "' that the filter asks for."
                          << ((custom ? condition.customField->starts_with("custom.") : condition.field != LogEntryField::TIMESTAMP) ? pairs : "")
                          << hintAboutKey(run, name) << '\n';
            }
        }
    }

private:
    ErrorCode::Result<bool> evaluate(const LogEntry& entry) const {
        if (!run.rootFilter.matches(entry)) return false;
        return run.expression.evaluate(entry);
    }

    struct WatchedField {
        FilterCondition condition;
        std::vector<FilterExpression> sides; // One of them accepts each entry that the condition can judge.
        std::optional<std::string> example;
        bool comparable;
        std::set<std::string> namesakes{}; // Keys of the input such as "pid" or "file", which are custom fields in spite of their names.
        bool outsideMessage = false;

        bool canHideKey() const {
            return condition.field != LogEntryField::CUSTOM && condition.field != LogEntryField::LEVEL &&
                   condition.field != LogEntryField::TIMESTAMP;
        }

        void lookAtKeys(const LogEntry& entry, bool messagePairs) {
            if (!canHideKey()) return;
            const auto op = condition.op;
            if (messagePairs && condition.field == LogEntryField::MESSAGE &&
                (op == FilterOperator::CONTAINS || op == FilterOperator::CONTAINS_I || op == FilterOperator::REGEX ||
                 op == FilterOperator::NOT_CONTAINS || op == FilterOperator::NOT_CONTAINS_I)) return;
            for (const auto& [key, value] : entry.customFields) {
                if (Utils::stringToLogEntryField(key) != condition.field) continue;
                outsideMessage |= !messagePairs;
                namesakes.insert(key);
            }
        }
    };

    void watch(const FilterExpression& expression, bool negated) {
        if (expression.isNegated()) negated = !negated;
        for (const auto& part : expression.getExpressions()) watch(part, negated);
        auto condition = expression.getCondition();
        if (!condition) return;
        // Only a negated absence test requires the field behind 'not'.
        const bool absence = condition->op == FilterOperator::IS_NULL || condition->op == FilterOperator::IS_ABSENT;
        if (negated != absence) return;
        if (negated) condition->op = FilterOperator::IS_PRESENT;
        watched.push_back({*condition, {}, {}, false});
        std::vector ops{condition->op}; // An entry without a level meets level != ERROR.
        // Text such as 950ms is neither above nor below a number.
        if (isOrdering(condition->op)) ops = {FilterOperator::LESS_THAN_OR_EQUAL, FilterOperator::GREATER_THAN_OR_EQUAL};
        for (const auto op : ops) {
            auto side = *condition;
            side.op = op;
            watched.back().sides.push_back(FilterExpression::makeCondition(std::move(side)));
        }
    }

    void lookAt(const LogEntry& entry) {
        ++seen;
        for (auto& field : watched) {
            const auto asked = field.condition.field;
            if (asked == LogEntryField::LEVEL) {
                unknownLevels |= std::ranges::contains(entry.parsingErrors, Code::MalformedLogEntry, &ErrorCode::Error::code);
            } else if (seen <= SAMPLE) {
                field.lookAtKeys(entry, lastPairSearch == seen);
            }
            if (field.comparable) continue;
            if (!field.example && (field.condition.field != LogEntryField::LEVEL || entry.level != LogLevel::UNKNOWN)) {
                field.example = getFieldValue(entry, field.condition);
            }
            field.comparable = (field.example && !isOrdering(field.condition.op)) ||
                               std::ranges::any_of(field.sides, [&](const FilterExpression& side) { return side.evaluate(entry).value_or(true); });
        }
    }

    static constexpr std::size_t MAX_WARNINGS = 10;
    static constexpr std::size_t SAMPLE = 1000;
    const RunContext& run;
    std::optional<ErrorCode::Result<bool>> pending;
    std::vector<WatchedField> watched;
    std::size_t failures = 0;
    std::size_t seen = 0;
    bool matched = false;
    bool unknownLevels = false;
    std::size_t lastPairSearch = 0;
};

bool needsMessagePairsAfterFiltering(const RunContext& run) {
    const auto& options = run.cliOptions;
    const auto& settings = run.exportSettings;

    // Dedup uses the standard names accepted by statistics. Export aliases like "msg" are custom keys here.
    const auto customKey = [](const std::string& field) {
        const auto name = stats::detail::normalizeTargetFieldName(field);
        return !name || *name == "customFields";
    };
    if (!options.dedupField.empty() &&
        (customKey(options.dedupField) || std::ranges::any_of(options.additionalDedupFields, customKey))) {
        return true;
    }

    for (const auto& config : run.statisticConfigs) {
        if (config.params.contains(std::string(config_keys::CUSTOM_FIELD_KEY))) return true;
        if (config.type == StatisticType::PERCENTILE_STATS) {
            const auto field = stats::detail::normalizeTargetFieldName(config.params.at("field"));
            if (field != "id" && field != "lineNumber") return true;
        }
    }

    if (!options.streamMode && !settings.customSortField.empty() && !run.countDirectly()) return true;
    if (options.countOnly) return false;
    if (settings.format.value_or(ExportFormat::PLAINTEXT) == ExportFormat::PLAINTEXT) {
        const auto& text = *settings.textFormatString;
        return text.contains("{customFields}") || text.contains("{custom.");
    }
    return settings.fieldsToExport.empty() || std::ranges::any_of(settings.fieldsToExport, [](const auto& column) {
        return std::holds_alternative<std::string>(column.field);
    });
}

void EntryFilter::configureMessagePairs(DefaultLogParser& parser) {
    bool customFilter = false;
    run.expression.visit([&](const FilterCondition& condition) {
        if (condition.field == LogEntryField::CUSTOM) customFilter = true;
    });
    const bool sample = std::ranges::any_of(watched, &WatchedField::canHideKey);
    if (customFilter && !sample) return parser.setMessageKvParsing(true);
    const bool after = needsMessagePairsAfterFiltering(run);
    parser.setMessageKvParsing(sample || after, [this, sample, after, customFilter](const LogEntry& entry) {
        if (sample && !matched && seen < SAMPLE) {
            // Headers and top-level logfmt keys are already present before the parser adds message pairs.
            lastPairSearch = seen + 1;
            for (auto& field : watched) field.lookAtKeys(entry, false);
            return true;
        }
        if (customFilter) return true;
        if (!after || (run.parserErrorAction == ParserErrorAction::Throw && entry.hasParsingErrors())) return false;
        // Both readers deliver this entry next. Report filter errors there, after any parsing warning.
        pending = evaluate(entry);
        return pending->value_or(false);
    });
}

// Remembers the --dedup-field key of the entry. True when an earlier entry had the same key.
bool isRepeated(const LogEntry& entry, const CLIConfig::CLIOptions& options, std::unordered_set<std::string>& seen) {
    if (options.dedupField.empty()) return false;
    auto key = Utils::getDedupKey(entry, options.dedupField, options.additionalDedupFields);
    return key && !seen.insert(std::move(*key)).second;
}

// A misspelled name would otherwise give other results than expected without a word.
void warnAboutMissingField(std::string_view effect, const RunContext& run, const std::string& field,
                           std::span<const std::string> more = {}) {
    const auto isStandard = [](const std::string& name) { return Utils::stringToLogEntryField(name) != LogEntryField::UNKNOWN; };
    std::cerr << "Warning: " << effect << ", because none has '" << field << '\'';
    for (const auto& name : more) std::cerr << " and '" << name << '\'';
    std::cerr << '.' << (isStandard(field) || std::ranges::any_of(more, isStandard) ? hintAboutPairs(run.cliOptions) : "") << hintAboutKey(run, field);
    for (const auto& name : more) std::cerr << hintAboutKey(run, name);
    std::cerr << '\n';
}

// Both modes return the number of entries that matched, or nothing after an error that they have reported.
std::optional<std::size_t> runStreamMode(const RunContext& run, EntryFilter& filter, bool hasLiveInput) {
    const auto& [analyzer, exportSettings, cliOptions, inputPaths, rootFilter, expression,
                 parserErrorAction, statisticConfigs, output] = run;
    const bool statisticsEnabled = !statisticConfigs.empty();
    Exporter exporter;
    const auto outputFormat = exportSettings.format.value_or(ExportFormat::PLAINTEXT);
    const auto jsonIndent = exportSettings.jsonIndent.value_or(-1);

    if (!cliOptions.countOnly && outputFormat != ExportFormat::PLAINTEXT && outputFormat != ExportFormat::CSV &&
        outputFormat != ExportFormat::JSON && outputFormat != ExportFormat::NDJSON) {
        std::cerr << "Error: Streaming mode only supports 'text', 'csv', 'json', or 'ndjson' output format." << '\n';
        return std::nullopt;
    }

    if (exportSettings.sortBy || !exportSettings.customSortField.empty() || exportSettings.sortOrder) {
        std::cerr << "Warning: --sort-by/--order are ignored in --stream mode (sorting requires buffering all entries).\n";
    }

    if (cliOptions.dedupKeepLast && !cliOptions.dedupField.empty()) {
        std::cerr << "Warning: --dedup-keep-last is ignored in --stream mode (keeping first; last requires buffering all entries).\n";
    }

    if (!output.ensureOpen()) {
        return std::nullopt;
    }
    std::optional<CancellationToken*> interrupted;
#if !defined(_WIN32)
    // Before the first output, so that Ctrl-C cannot cut a JSON document. A read of a named pipe given by path cannot be ended.
    if (cliOptions.readFromStdin || !hasLiveInput) interrupted = endInputOnInterrupt(cliOptions.readFromStdin);
#endif
    if (!cliOptions.countOnly && outputFormat == ExportFormat::CSV && exportSettings.includeHeader.value_or(true)) {
        exporter.exportCsvHeader(*output.outputStream, exportSettings.fieldsToExport,
                                 exportSettings.separator.value_or(','), exportSettings.logControls);
        if (!output.writeOk()) return std::nullopt;
    }
    std::optional<Exporter::JsonDocument> document;
    std::optional<Exporter::NdjsonWriter> ndjson;
    if (!cliOptions.countOnly && outputFormat == ExportFormat::JSON) {
        document.emplace(*output.outputStream, exportSettings);
        if (!output.writeOk()) return std::nullopt;
    } else if (!cliOptions.countOnly && outputFormat == ExportFormat::NDJSON) {
        ndjson.emplace(*output.outputStream, exportSettings);
    }

    size_t streamMatchCount = 0;
    size_t streamSkipCount = 0;
    bool intervalWriteFailed = false;
    std::unordered_set<std::string> streamDedupSeen;
    const auto writeEntry = [&](const LogEntry& entry) {
        ++streamMatchCount;
        const bool reportDue = statisticsEnabled && cliOptions.statsInterval &&
                               streamMatchCount % *cliOptions.statsInterval == 0;
        if (!cliOptions.countOnly) {
            if (document) {
                document->write(entry);
            } else if (ndjson) {
                ndjson->write(entry);
            } else {
                exporter.exportLogEntry(*output.outputStream, entry, exportSettings);
            }
            if (hasLiveInput || reportDue) {
                output.outputStream->flush();
            }
            if (!output.outputStream->good()) return false;
        }
        if (statisticsEnabled) {
            analyzer.processEntryForStatistics(entry);
            if (reportDue && !writeReports(std::cerr, analyzer.getAllStatisticReports(), jsonIndent)) {
                intervalWriteFailed = true;
                return false;
            }
        }
        return !cliOptions.limit || streamMatchCount < *cliOptions.limit;
    };
    std::deque<LogEntry> lastEntries; // With --last, matches wait here until the input ends.
    const auto streamEntryCallback = [&](const LogEntry& entry) {
        if (!filter.matches(entry) || isRepeated(entry, cliOptions, streamDedupSeen)) return true;
        if (cliOptions.offset && streamSkipCount < *cliOptions.offset) {
            ++streamSkipCount;
            return true;
        }
        if (!cliOptions.last) return writeEntry(entry);
        if (cliOptions.countOnly && !statisticsEnabled) {
            if (streamMatchCount < *cliOptions.last) ++streamMatchCount;
            return true;
        }
        if (lastEntries.size() == *cliOptions.last) lastEntries.pop_front();
        lastEntries.push_back(entry);
        return true;
    };

    const auto res = analyzer.analyzeStream(inputPaths, streamEntryCallback, parserErrorAction, interrupted);
    filter.report(res.has_value());
    if (!res) {
        std::cerr << "Error: " << res.error().message << '\n';
        return std::nullopt;
    }
    for (const auto& entry : lastEntries) {
        if (!writeEntry(entry)) break;
    }
    if (intervalWriteFailed) return std::nullopt;
    if (!cliOptions.dedupField.empty() && streamDedupSeen.empty() && streamMatchCount + streamSkipCount != 0) {
        warnAboutMissingField("--dedup-field kept every entry read", run, cliOptions.dedupField, cliOptions.additionalDedupFields);
    }

    if (document) document->end(); // After an error, the document stays incomplete.
    if (cliOptions.countOnly) {
        *output.outputStream << streamMatchCount << '\n';
    }

    return streamMatchCount;
}

std::optional<std::size_t> runBatchMode(const RunContext& run, EntryFilter& filter, bool writeStatsFirst) {
    const auto& [analyzer, exportSettings, cliOptions, inputPaths, rootFilter, expression,
                 parserErrorAction, statisticConfigs, output] = run;
    Exporter exporter;
    const auto sortBy = exportSettings.sortBy.value_or(SortBy::TIMESTAMP);
    const auto sortOrder = exportSettings.sortOrder.value_or(SortOrder::ASCENDING);

    const auto offset = cliOptions.offset.value_or(0);
    size_t keep = cliOptions.last.value_or(0);
    if (cliOptions.limit && *cliOptions.limit <= std::numeric_limits<size_t>::max() - offset) {
        keep = offset + *cliOptions.limit;
    }
    const bool deduplicate = !cliOptions.dedupField.empty();
    // With repeated keys the cut is safe only when each key keeps its entry nearest to the end the page is taken from.
    const bool cutPage = keep != 0 && (!deduplicate || cliOptions.last.has_value() == cliOptions.dedupKeepLast);
    size_t kept = deduplicate ? 0 : keep;
    const bool countDirectly = run.countDirectly();

    size_t matchCount = 0;
    std::vector<LogEntry> filteredEntries;
    std::unordered_set<std::string> seenKeys;
    bool sortFieldFound = exportSettings.customSortField.empty() && sortBy == SortBy::TIMESTAMP;
    const FilterCondition sortField(Utils::stringToLogEntryField(Utils::sortByToString(sortBy)), FilterOperator::IS_PRESENT,
                                    {}, FilterValueType::STRING);
    bool dedupFieldFound = false;
    const auto sortAndDeduplicate = [&] {
        LogAnalyzer::sortByTimestamp(filteredEntries);
        if (!exportSettings.customSortField.empty()) {
            sortFieldFound |= LogAnalyzer::sortByCustomField(filteredEntries, exportSettings.customSortField, sortOrder);
        } else if (sortBy == SortBy::TIMESTAMP && sortOrder == SortOrder::DESCENDING) {
            // Reverse timestamp groups without reversing file and line order within ties.
            std::ranges::reverse(filteredEntries);
            const auto tied = [](const LogEntry& a, const LogEntry& b) { return a.timestamp == b.timestamp; };
            for (auto group : filteredEntries | std::views::chunk_by(tied)) {
                std::ranges::reverse(group);
            }
        } else if (sortBy != SortBy::TIMESTAMP) {
            sortFieldFound = sortFieldFound || std::ranges::any_of(filteredEntries, [&](const LogEntry& entry) {
                return getFieldValue(entry, sortField).has_value();
            });
            const auto less = [&](const LogEntry& a, const LogEntry& b) {
                return sortOrder == SortOrder::ASCENDING
                    ? LogAnalyzer::lessByField(a, b, sortBy)
                    : LogAnalyzer::lessByField(b, a, sortBy);
            };
            if (!std::ranges::is_sorted(filteredEntries, less)) std::ranges::stable_sort(filteredEntries, less);
        }
        dedupFieldFound |= Utils::applyDedupField(filteredEntries, cliOptions.dedupField, cliOptions.dedupKeepLast,
                                                  cliOptions.additionalDedupFields);
    };

    for (const auto& path : inputPaths) {
        auto res = analyzer.visitFile(path, parserErrorAction, [&](LogEntry&& entry) {
            if (!filter.matches(entry)) return;
            if (countDirectly) {
                if (isRepeated(entry, cliOptions, seenKeys)) return;
                ++matchCount;
                if (!statisticConfigs.empty()) analyzer.processEntryForStatistics(entry);
                return;
            }
            filteredEntries.push_back(std::move(entry));
            // Stable sorts keep earlier entries ahead of new ones on ties, so a cut while reading changes no result.
            if ((deduplicate || keep != 0) && filteredEntries.size() >= 4096 && filteredEntries.size() / 2 >= kept) {
                sortAndDeduplicate();
                if (cutPage && filteredEntries.size() > keep) {
                    const auto surplus = static_cast<std::ptrdiff_t>(filteredEntries.size() - keep);
                    const auto start = cliOptions.last ? filteredEntries.begin() : filteredEntries.end() - surplus;
                    filteredEntries.erase(start, start + surplus);
                }
                kept = filteredEntries.size();
            }
        });
        if (!res) {
             std::cerr << "Error analyzing file " << path << ": " << res.error().toString() << '\n';
             return std::nullopt;
        }
        if (parserErrorAction == ParserErrorAction::Throw && !res->parseErrors.empty()) {
            const auto& firstErr = res->parseErrors.front();
            const std::string displayPath = (path == Utils::STDIN_FILE_PATH ? "stdin" : path);
            std::cerr << "Error: " << displayPath << " line " << firstErr.lineNumber
                      << ": " << firstErr.message << '\n';
            return std::nullopt;
        }
    }
    filter.report(true);

    if (!countDirectly) {
        sortAndDeduplicate();
        matchCount = filteredEntries.size();
        if (matchCount != 0 && !sortFieldFound) {
            const auto& custom = exportSettings.customSortField;
            warnAboutMissingField("--sort-by left the entries in time order", run,
                                  custom.empty() ? Utils::toLower(Utils::sortByToString(sortBy)) : "custom." + custom);
        }
    }
    if (deduplicate && matchCount != 0 && !dedupFieldFound && seenKeys.empty()) {
        warnAboutMissingField("--dedup-field kept every entry read", run, cliOptions.dedupField, cliOptions.additionalDedupFields);
    }

    const auto skip = cliOptions.last ? matchCount - std::min(matchCount, *cliOptions.last)
                                      : std::min(matchCount, offset);
    const auto pageSize = std::min(matchCount - skip, cliOptions.limit.value_or(matchCount));
    if (!countDirectly) {
        filteredEntries.resize(skip + pageSize);
        filteredEntries.erase(filteredEntries.begin(), filteredEntries.begin() + static_cast<std::ptrdiff_t>(skip));
    }

    if (!output.ensureOpen()) {
        return std::nullopt;
    }
    if (!statisticConfigs.empty()) {
        if (!countDirectly) analyzer.processEntriesForStatistics(filteredEntries);
        if (writeStatsFirst && !writeStatistics(analyzer, cliOptions, exportSettings.jsonIndent.value_or(-1)) &&
            !cliOptions.statsOutputPath.empty()) {
            return std::nullopt;
        }
    }

    if (cliOptions.countOnly) {
        *output.outputStream << pageSize << '\n';
        return pageSize;
    }

    try {
        exporter.exportLogEntries(*output.outputStream, filteredEntries, exportSettings);
    } catch (const ExportException& e) {
        std::cerr << "Error exporting log entries: " << e.what() << '\n';
        return std::nullopt;
    }

    return pageSize;
}

// Returns the exit status, or nothing after an error that it has reported.
std::optional<int> runCommandLine(int argc, char* argv[], bool& exitCodeMode) {
    // Standard input that is shared with C streams takes a call for each letter.
    std::ios::sync_with_stdio(false);
    VisibleMessages visibleMessages; // The line above gave std::cerr a new buffer.

    LogAnalyzerSettings analyzerSettings;

    auto expectedConfig = CLIConfig::parseCLI(argc, argv);
    if (!expectedConfig) {
        // Print the error message and exit.
        std::cerr << expectedConfig.error().message << '\n';
        // An invalid command line leaves no parsed options.
        exitCodeMode = std::any_of(argv, argv + argc, [](std::string_view arg) { return arg == "--exit-code" || arg == "--exit-code=true"; });
        return std::nullopt;
    }

    auto [cliSettings, cliOptions] = std::move(expectedConfig.value());
    exitCodeMode = cliOptions.exitCodeMode;
    if (cliOptions.exitAfterParse) {
        return 0;
    }
    if (cliOptions.tailMode) {
        std::cerr << "Error: Following a file is not implemented. Use tail -F FILE | logAnalyzer - --stream\n";
        return std::nullopt;
    }

    auto pathsToKeep = cliOptions.filePaths;
    if (!loadAndValidateSettings(cliSettings, cliOptions, analyzerSettings, pathsToKeep)) {
        return std::nullopt;
    }

    const auto parserErrorAction = analyzerSettings.parserErrorAction.value_or(ParserErrorAction::Warn);
    auto& exportSettings = analyzerSettings.exportSettings;
    auto outputPath = exportSettings.outputPath.value_or("");
    // Opening the file behind standard output by its name would empty it: --output /dev/stdout >>all.txt
    if (outputPath == "-" || sameRegularFile(stdout, outputPath)) outputPath.clear();
    prepareExportSettings(exportSettings, cliOptions);

    if (!validateOutputPaths(outputPath, cliOptions, pathsToKeep, !analyzerSettings.statisticConfigs.empty())) {
        return std::nullopt;
    }

    const auto& statisticConfigs = analyzerSettings.statisticConfigs;
    if (statisticConfigs.empty() && (!cliOptions.statsOutputPath.empty() || cliOptions.statsInterval)) {
        std::cerr << "Warning: --stats-output and --stats-interval have no effect without --stats.\n";
    }

    LogAnalyzer analyzer(analyzerSettings);
    if (cliOptions.inputFormat == "json") {
        auto factory = std::make_shared<JsonLogParserFactory>();
        auto result = LogAnalyzer::registerParserFactory(factory->getFormatIdentifier(), factory);
        if (result) result = analyzer.selectParser(cliOptions.inputFormat);
        if (!result) {
            std::cerr << "Error: " << result.error().message << '\n';
            return std::nullopt;
        }
    }
    OutputTarget output(outputPath);

    const bool terminal = isTerminal(stdout);
    // Only an explicit request for colors applies to the log itself.
    if (terminal && outputPath.empty()) {
        exportSettings.logControls = exportSettings.useAnsiColors.value_or(false) ? LogControls::ShowExceptColors : LogControls::Show;
    }

    // An explicit --color auto overrides the file setting once the destination is known.
    const char* noColorEnv = std::getenv("NO_COLOR");
    const bool noColor = (noColorEnv != nullptr && noColorEnv[0] != '\0');
    if (cliOptions.colorOption == CLIConfig::ColorOption::AUTO &&
        (cliSettings.exportSettings.useAnsiColors.has_value() || !exportSettings.useAnsiColors)) {
        exportSettings.useAnsiColors = CLIConfigHelpers::shouldUseColor(
            cliOptions.colorOption, terminal, !outputPath.empty(), noColor);
    }

    CompositeFilter rootFilter(CompositeFilter::Logic::AND);
    std::vector<FilterExpression> expressions;
    if (!buildFilters(analyzerSettings, cliOptions, rootFilter, expressions)) {
        return std::nullopt;
    }
    const FilterExpression expression(FilterLogicalOperator::AND, std::move(expressions));
    warnAboutSettings(analyzerSettings, cliOptions, expression);

    bool hasLiveInput = false;
    if (!checkInputs(cliOptions, hasLiveInput)) {
        return std::nullopt;
    }

    auto inputPaths = cliOptions.filePaths;
    if (cliOptions.readFromStdin) {
        inputPaths.push_back(std::string(Utils::STDIN_FILE_PATH));
    }

    const RunContext run{analyzer, exportSettings, cliOptions, inputPaths, rootFilter, expression,
                         parserErrorAction, statisticConfigs, output};
    EntryFilter filter(run);
    if (auto* parser = dynamic_cast<DefaultLogParser*>(analyzer.getCurrentParser())) {
        filter.configureMessagePairs(*parser);
    }
    // A reader like head can close stdout before the batch finishes printing.
    const bool writeStatsFirst = !cliOptions.streamMode && outputPath.empty();
    const auto matchCount = cliOptions.streamMode ? runStreamMode(run, filter, hasLiveInput) : runBatchMode(run, filter, writeStatsFirst);
    if (!matchCount || !output.writeOk()) {
        return std::nullopt;
    }
    if (!statisticConfigs.empty() &&
        (writeStatsFirst ? cliOptions.statsOutputPath.empty() && !std::cerr
                         : !writeStatistics(analyzer, cliOptions, exportSettings.jsonIndent.value_or(-1)))) {
        return std::nullopt;
    }
    return CLIConfigHelpers::resolveExitCode(cliOptions.exitCodeMode, *matchCount);
}
} // namespace

int main(int argc, char *argv[]) {
#if !defined(_WIN32)
    // The next file to be opened would take the number of a closed standard stream, and messages would go into that file.
    // A directory fills the gap: reading, writing and names such as /dev/stdin still fail.
    for (const int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
        if (::fcntl(fd, F_GETFD) == -1) (void)::open("/", O_RDONLY);
    }
#endif

    bool exitCodeMode = false;
    if (const auto status = runCommandLine(argc, argv, exitCodeMode)) {
#if !defined(_WIN32)
        if (streamInterruptToken.isCancelled()) {
            std::cout.flush();
            std::cerr.flush();
            ::raise(SIGINT); // The first one reset the handler. A shell sees status 130.
        }
#endif
        return *status;
    }
    return exitCodeMode ? 2 : 1; // As with grep, 1 would mean that nothing matched.
}
