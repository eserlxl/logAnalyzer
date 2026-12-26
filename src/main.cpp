// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "export/core.h"
#include "utils/core.h"
#include "utils/dedup.h"
#include "utils/string.h"
#include "config/cli.h"
#include "config/cli_helpers.h"
#include "filter/concrete_filters.h"
#include "filter/parser.h"
#include "filter/types.h"
#include "stats/core.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>
#if defined(_WIN32)
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace filter;

namespace {
CompositeFilter::Logic toCompositeLogic(filter::FilterLogicalOperator op) {
    return op == filter::FilterLogicalOperator::OR
        ? CompositeFilter::Logic::OR
        : CompositeFilter::Logic::AND;
}

// Relational operators need a value type so ordering works; string/set/presence operators stay text.
ErrorCode::Result<FilterCondition> createFilterRuleCondition(const FilterRule& rule) {
    if (!filter::detail::isRelationalOperator(rule.op)) {
        return FilterCondition::createString(rule.field, rule.op, rule.value, rule.caseSensitive);
    }
    switch (rule.field) {
        case LogEntryField::ID:
        case LogEntryField::LINE_NUMBER:
            return FilterCondition::createTyped(rule.field, rule.op, rule.value, FilterValueType::INT, rule.caseSensitive);
        case LogEntryField::LEVEL:
            return FilterCondition::createTyped(rule.field, rule.op, rule.value, FilterValueType::LOG_LEVEL, rule.caseSensitive);
        case LogEntryField::TIMESTAMP:
            return FilterCondition::createDatetime(rule.field, rule.op, rule.value, filter::detail::timestampFormat);
        default:
            return FilterCondition::createTyped(rule.field, rule.op, rule.value, FilterValueType::AUTO, rule.caseSensitive);
    }
}

// Whether writing to outputPath would write to the file otherPath. Devices and pipes hold no content that could be lost.
bool pathsReferToSameFile(const std::filesystem::path& otherPath, const std::filesystem::path& outputPath) {
    std::error_code ec;
    const auto outputStatus = std::filesystem::status(outputPath, ec);
    if (std::filesystem::exists(outputStatus)) {
        return std::filesystem::is_regular_file(outputStatus) && std::filesystem::equivalent(otherPath, outputPath, ec);
    }
    // Absolute first: weakly_canonical keeps the relative path of a new file relative, "./" in front of it or not.
    const auto fullPath = [&ec](const std::filesystem::path& path) {
        return std::filesystem::weakly_canonical(std::filesystem::absolute(path), ec);
    };
    return fullPath(otherPath) == fullPath(outputPath) && !ec;
}

bool stdinMatchesOutputFile(const std::string& outputPath) {
#if defined(_WIN32)
    (void)outputPath;
    return false;
#else
    if (outputPath.empty()) {
        return false;
    }
    struct stat stdinStat {};
    struct stat outStat {};
    if (::fstat(STDIN_FILENO, &stdinStat) != 0 || ::stat(outputPath.c_str(), &outStat) != 0) {
        return false;
    }
    return S_ISREG(outStat.st_mode) && stdinStat.st_dev == outStat.st_dev && stdinStat.st_ino == outStat.st_ino;
#endif
}

struct OutputTarget {
    std::string outputPath;
    std::ofstream outFile;
    std::ostream *outputStream = &std::cout;
    bool outputOpened = true;

    explicit OutputTarget(std::string path)
        : outputPath(std::move(path)), outputOpened(outputPath.empty()) {}

    bool ensureOpen() {
        if (outputOpened) {
            return true;
        }
        outFile.open(outputPath);
        if (!outFile.is_open()) {
            std::cerr << "Error: Could not open output file: " << outputPath << '\n';
            return false;
        }
        outputStream = &outFile;
        outputOpened = true;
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
        std::cerr << "Error: failed to write output"
                  << (outputPath.empty() ? "" : " to " + outputPath)
                  << '\n';
        return false;
    }
};

bool loadAndValidateSettings(
    const LogAnalyzerSettings& cliSettings,
    const CLIConfig::CLIOptions& cliOptions,
    LogAnalyzerSettings& analyzerSettings) {
    if (!cliOptions.configPath.empty()) {
        auto loadedSettings = LogAnalyzerSettings::fromFile(cliOptions.configPath);
        if (loadedSettings) {
            analyzerSettings = std::move(*loadedSettings);
        } else {
            for (const auto& err : loadedSettings.error()) {
                std::cerr << "Configuration error in " << cliOptions.configPath << ": " << err << '\n';
            }
            return false;
        }
    }

    if (cliOptions.configPath.empty() && !cliOptions.fieldMaps.empty()) {
        analyzerSettings.fieldMappings.clear();
    }
    analyzerSettings.merge(cliSettings);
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

    return true;
}

void prepareExportSettings(ExportSettings& exportSettings, const CLIConfig::CLIOptions& cliOptions) {
    const auto outputFormat = exportSettings.format.value_or(ExportFormat::PLAINTEXT);
    exportSettings.textFormatString = exportSettings.textOutputFormat.value_or(
        exportSettings.textFormatString.value_or(cliOptions.textOutputFormat));
    if (exportSettings.csvSeparator) {
        exportSettings.separator = exportSettings.csvSeparator;
    }
    if (exportSettings.prettyPrint) {
        exportSettings.jsonIndent = *exportSettings.prettyPrint ? 4 : -1;
    }

    const auto& cliFields = outputFormat == ExportFormat::CSV ? exportSettings.csvFields : exportSettings.jsonFields;
    if (!cliFields.empty() && (outputFormat == ExportFormat::CSV ||
                              outputFormat == ExportFormat::JSON || outputFormat == ExportFormat::NDJSON)) {
        exportSettings.fieldsToExport.clear();
        for (const auto& [field, alias] : cliFields) {
            // The command line parser has refused names that are not valid.
            if (auto mapping = ExportFieldMapping::fromName(field, field == alias ? "" : alias)) {
                exportSettings.fieldsToExport.push_back(std::move(*mapping));
            }
        }
    }
}

bool validateOutputPaths(const std::string& outputPath, const CLIConfig::CLIOptions& cliOptions) {
    // Refuse conflicting output paths before opening or truncating any file.
    if (!outputPath.empty() && !cliOptions.statsOutputPath.empty() &&
        pathsReferToSameFile(outputPath, cliOptions.statsOutputPath)) {
        std::cerr << "Error: --output and --stats-output cannot refer to the same file: "
                  << outputPath << '\n';
        return false;
    }
    auto pathsToKeep = cliOptions.filePaths;
    if (!cliOptions.configPath.empty()) {
        pathsToKeep.push_back(cliOptions.configPath);
    }
    for (const auto& inputPath : pathsToKeep) {
        if (!outputPath.empty() && pathsReferToSameFile(inputPath, outputPath)) {
            std::cerr << "Error: --output cannot overwrite input file: " << outputPath << '\n';
            return false;
        }
        if (!cliOptions.statsOutputPath.empty() && pathsReferToSameFile(inputPath, cliOptions.statsOutputPath)) {
            std::cerr << "Error: --stats-output cannot overwrite input file: " << cliOptions.statsOutputPath << '\n';
            return false;
        }
    }
    if (cliOptions.readFromStdin) {
        if (stdinMatchesOutputFile(outputPath)) {
            std::cerr << "Error: --output cannot overwrite standard input file: " << outputPath << '\n';
            return false;
        }
        if (stdinMatchesOutputFile(cliOptions.statsOutputPath)) {
            std::cerr << "Error: --stats-output cannot overwrite standard input file: "
                      << cliOptions.statsOutputPath << '\n';
            return false;
        }
    }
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

    if (!cliOptions.filterKeywords.empty() || !cliOptions.regexPatterns.empty()) {
        const auto inclusionLogic = toCompositeLogic(cliOptions.filterLogic.value_or(FilterLogicalOperator::AND));
        auto inclusionFilters = std::make_shared<CompositeFilter>(inclusionLogic);
        for (const auto& keyword : cliOptions.filterKeywords) {
            inclusionFilters->add(std::make_shared<KeywordFilter>(keyword, cliOptions.keywordCaseSensitive));
        }
        for (const auto& regex : cliOptions.regexPatterns) {
            auto regexFilterResult = RegexFilter::create(regex, cliOptions.keywordCaseSensitive);
            if (!regexFilterResult) {
                std::cerr << "Error: Invalid regex pattern for inclusion filter: " << regexFilterResult.error().toString() << '\n';
                return false;
            }
            inclusionFilters->add(*regexFilterResult);
        }
        rootFilter.add(inclusionFilters);
    }

    // Exclusion filters (always ANDed)
    if (!cliOptions.excludeKeywords.empty()) {
        auto exclusionSet = std::make_shared<CompositeFilter>(CompositeFilter::Logic::OR);
        for (const auto& keyword : cliOptions.excludeKeywords) exclusionSet->add(std::make_shared<KeywordFilter>(keyword, cliOptions.keywordCaseSensitive));
        rootFilter.add(std::make_shared<ExclusionFilter>(exclusionSet));
    }
    if (!cliOptions.excludeRegexPatterns.empty()) {
        auto exclusionSet = std::make_shared<CompositeFilter>(CompositeFilter::Logic::OR);
        for (const auto& regex : cliOptions.excludeRegexPatterns) {
            auto regexFilterResult = RegexFilter::create(regex, cliOptions.keywordCaseSensitive);
            if (!regexFilterResult) {
                std::cerr << "Error: Invalid regex pattern for exclusion filter: " << regexFilterResult.error().toString() << '\n';
                return false;
            }
            exclusionSet->add(*regexFilterResult);
        }
        rootFilter.add(std::make_shared<ExclusionFilter>(exclusionSet));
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
            std::cerr << "Error: Invalid --expression filter: " << expressionResult.error().toString() << '\n';
            return false;
        }
        expressions.push_back(std::move(*expressionResult));
    } else if (analyzerSettings.rootFilterExpression) {
        expressions.push_back(*analyzerSettings.rootFilterExpression);
    }

    return true;
}

bool expressionMatches(const FilterExpression& expression, const LogEntry& entry) {
    auto evalResult = expression.evaluate(entry);
    if (!evalResult) {
        std::cerr << "Warning: Failed to evaluate filter for entry: " << evalResult.error().toString() << '\n';
        return false;
    }
    return *evalResult;
}

bool checkInputs(const CLIConfig::CLIOptions& cliOptions, bool& hasLiveInput) {
    // A pipe can deliver its next line much later, so its entries must not wait in a buffer.
    hasLiveInput = cliOptions.readFromStdin;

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
        // Only regular files are tried: a named pipe loses its writer when it is opened and closed.
        if (std::filesystem::is_regular_file(status) && !std::ifstream(inputPath).is_open()) {
            std::cerr << "Error: Could not open input file: " << inputPath << '\n';
            return false;
        }
        hasLiveInput = hasLiveInput || !std::filesystem::is_regular_file(status);
    }
    return true;
}

bool writeStatistics(
    const LogAnalyzer& analyzer,
    const CLIConfig::CLIOptions& cliOptions,
    int jsonIndent) {
    auto reports = analyzer.getAllStatisticReports();
    if (!cliOptions.statsOutputPath.empty()) {
        std::ofstream statsFile(cliOptions.statsOutputPath);
        if (!statsFile.is_open()) {
            std::cerr << "Error: Could not open stats output file: " << cliOptions.statsOutputPath << '\n';
            return false;
        }
        for (const auto& reportPair : reports) {
            statsFile << dumpLogJson(reportPair.second, jsonIndent) << '\n';
        }
        statsFile.flush();
        if (!statsFile.good()) {
            std::cerr << "Error: failed to write stats output to " << cliOptions.statsOutputPath << '\n';
            return false;
        }
    } else {
        std::cerr << "\n--- Statistics ---\n";
        for (const auto& reportPair : reports) {
            std::cerr << dumpLogJson(reportPair.second, jsonIndent) << '\n';
        }
    }
    return true;
}

// The checked options and the objects that both modes work with.
struct RunContext {
    LogAnalyzer& analyzer;
    ExportSettings& exportSettings;
    const CLIConfig::CLIOptions& cliOptions;
    const std::vector<std::string>& inputPaths;
    const CompositeFilter& rootFilter;
    const FilterExpression& expression;
    ParserErrorAction parserErrorAction;
    const std::vector<StatisticConfig>& statisticConfigs;
    OutputTarget& output;
};

// Both modes return the number of entries that matched, or nothing after an error that they have reported.
std::optional<std::size_t> runStreamMode(const RunContext& run, bool hasLiveInput) {
    const auto& [analyzer, exportSettings, cliOptions, inputPaths, rootFilter, expression,
                 parserErrorAction, statisticConfigs, output] = run;
    const bool statisticsEnabled = !statisticConfigs.empty();
    Exporter exporter;
    const auto outputFormat = exportSettings.format.value_or(ExportFormat::PLAINTEXT);
    const auto sortBy = exportSettings.sortBy.value_or(SortBy::TIMESTAMP);
    const auto sortOrder = exportSettings.sortOrder.value_or(SortOrder::ASCENDING);
    const auto jsonIndent = exportSettings.jsonIndent.value_or(-1);

    if (outputFormat != ExportFormat::PLAINTEXT && outputFormat != ExportFormat::CSV && outputFormat != ExportFormat::NDJSON) {
        std::cerr << "Error: Streaming mode only supports 'text', 'csv', or 'ndjson' output format." << '\n';
        return std::nullopt;
    }

    if (sortBy != SortBy::TIMESTAMP || sortOrder != SortOrder::ASCENDING) {
        std::cerr << "Warning: --sort-by/--order are ignored in --stream mode (sorting requires buffering all entries).\n";
    }

    if (cliOptions.dedupKeepLast && !cliOptions.dedupField.empty()) {
        std::cerr << "Warning: --dedup-keep-last is ignored in --stream mode (keeping first; last requires buffering all entries).\n";
    }

    if (outputFormat == ExportFormat::CSV && exportSettings.fieldsToExport.empty()) {
        exportSettings.fieldsToExport = {
            {LogEntryField::TIMESTAMP, "Timestamp"},
            {LogEntryField::LEVEL, "Level"},
            {LogEntryField::MESSAGE, "Message"},
            {LogEntryField::SOURCE_FILE, "File"},
        };
    }
    bool needCsvHeader = outputFormat == ExportFormat::CSV &&
                         !cliOptions.countOnly &&
                         exportSettings.includeHeader.value_or(true);

    size_t streamMatchCount = 0;
    size_t streamSkipCount = 0;
    bool outputOpenFailed = false;
    std::unordered_set<std::string> streamDedupSeen;
    auto streamEntryCallback = [&](const LogEntry &entry) -> bool {
        if (rootFilter.matches(entry) && expressionMatches(expression, entry)) {
            if (!cliOptions.dedupField.empty()) {
                auto key = Utils::getDedupKey(entry, cliOptions.dedupField);
                if (key && !streamDedupSeen.insert(std::move(*key)).second) return true;
            }
            if (cliOptions.offset && streamSkipCount < *cliOptions.offset) {
                ++streamSkipCount;
                return true;
            }
            ++streamMatchCount;
            if (statisticsEnabled) {
                analyzer.processEntryForStatistics(entry);
                if (cliOptions.statsInterval && streamMatchCount % *cliOptions.statsInterval == 0) {
                    auto reports = analyzer.getAllStatisticReports();
                    for (const auto& reportPair : reports) {
                        std::cerr << dumpLogJson(reportPair.second, jsonIndent) << '\n';
                    }
                }
            }
            if (!cliOptions.countOnly) {
                if (!output.ensureOpen()) {
                    outputOpenFailed = true;
                    return false;
                }
                if (needCsvHeader) {
                    exporter.exportCsvHeader(*output.outputStream, exportSettings.fieldsToExport,
                                             exportSettings.separator.value_or(','));
                    needCsvHeader = false;
                }
                exporter.exportLogEntry(*output.outputStream, entry, exportSettings);
                if (hasLiveInput) {
                    output.outputStream->flush();
                }
            }
            return !cliOptions.limit || streamMatchCount < *cliOptions.limit;
        }
        return true;
    };

    if (auto res = analyzer.analyzeStream(inputPaths, streamEntryCallback, parserErrorAction); !res) {
        std::cerr << "Error: " << res.error().message << '\n';
        return std::nullopt;
    }
    if (outputOpenFailed) {
        return std::nullopt;
    }

    if (cliOptions.countOnly) {
        if (!output.ensureOpen()) {
            return std::nullopt;
        }
        *output.outputStream << streamMatchCount << '\n';
    } else if (!output.ensureOpen()) {
        return std::nullopt;
    }
    if (needCsvHeader) {
        exporter.exportCsvHeader(*output.outputStream, exportSettings.fieldsToExport,
                                 exportSettings.separator.value_or(','));
        needCsvHeader = false;
    }

    if (statisticsEnabled) {
        if (!writeStatistics(analyzer, cliOptions, jsonIndent)) {
            return std::nullopt;
        }
    }

    return streamMatchCount;
}

std::optional<std::size_t> runBatchMode(const RunContext& run) {
    const auto& [analyzer, exportSettings, cliOptions, inputPaths, rootFilter, expression,
                 parserErrorAction, statisticConfigs, output] = run;
    Exporter exporter;
    const auto sortBy = exportSettings.sortBy.value_or(SortBy::TIMESTAMP);
    const auto sortOrder = exportSettings.sortOrder.value_or(SortOrder::ASCENDING);
    const auto jsonIndent = exportSettings.jsonIndent.value_or(-1);

    for (const auto& path : inputPaths) {
        auto res = analyzer.append(path, parserErrorAction);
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
    std::vector<LogEntry> filteredEntries = analyzer.takeEntries();
    std::erase_if(filteredEntries, [&](const LogEntry& entry) {
        return !(rootFilter.matches(entry) && expressionMatches(expression, entry));
    });

    if (sortBy != SortBy::TIMESTAMP || sortOrder != SortOrder::ASCENDING) {
        std::stable_sort(filteredEntries.begin(), filteredEntries.end(), [&](const LogEntry& a, const LogEntry& b) {
            // Single source of truth: delegate to the library comparator, reversing
            // argument order for descending (as src/filter/analyzer.cpp:sortEntries does).
            return sortOrder == SortOrder::ASCENDING
                ? LogAnalyzer::lessByField(a, b, sortBy)
                : LogAnalyzer::lessByField(b, a, sortBy);
        });
    }

    // Apply --dedup-field: keep first (or, with --dedup-keep-last, last) entry per unique field value
    Utils::applyDedupField(filteredEntries, cliOptions.dedupField, cliOptions.dedupKeepLast);

    // Apply --offset: skip first N matching entries
    if (cliOptions.offset && *cliOptions.offset > 0) {
        size_t skip = std::min(*cliOptions.offset, filteredEntries.size());
        filteredEntries.erase(filteredEntries.begin(), filteredEntries.begin() + static_cast<std::ptrdiff_t>(skip));
    }

    // Apply --limit: cap filtered entries
    if (cliOptions.limit && filteredEntries.size() > *cliOptions.limit) {
        filteredEntries.resize(*cliOptions.limit);
    }

    if (!statisticConfigs.empty()) {
        // Create collectors only for the final filtered entry set.
        // NOTE: This block runs before --count so that --count + --stats
        // both produce output (the early return below would otherwise skip stats).
        for (const auto& config : statisticConfigs) {
            if (auto collector = Statistics::createCollector(config)) {
                analyzer.addStatisticCollector(std::move(collector));
            }
        }
        analyzer.processEntriesForStatistics(filteredEntries);

        if (!writeStatistics(analyzer, cliOptions, jsonIndent)) {
            return std::nullopt;
        }
    }

    // Apply --count: print count and exit (after stats so --count + --stats both work)
    if (cliOptions.countOnly) {
        if (!output.ensureOpen()) {
            return std::nullopt;
        }
        *output.outputStream << filteredEntries.size() << '\n';
        return filteredEntries.size();
    }

    if (!output.ensureOpen()) {
        return std::nullopt;
    }

    try {
        exporter.exportLogEntries(*output.outputStream, filteredEntries, exportSettings);
    } catch (const ExportException& e) {
        std::cerr << "Error exporting log entries: " << e.what() << '\n';
        return std::nullopt;
    }

    return filteredEntries.size();
}
} // namespace

int main(int argc, char *argv[]) {
    LogAnalyzerSettings analyzerSettings;

    auto expectedConfig = CLIConfig::parseCLI(argc, argv);
    if (!expectedConfig) {
        // Print the error message and exit.
        std::cerr << expectedConfig.error().message << '\n';
        return 1;
    }

    auto [cliSettings, cliOptions] = std::move(expectedConfig.value());
    if (cliOptions.exitAfterParse) {
        return 0;
    }
    if (cliOptions.tailMode) {
        std::cerr << "Error: Following a file is not implemented. Use tail -F FILE | logAnalyzer - --stream\n";
        return 1;
    }

    if (!loadAndValidateSettings(cliSettings, cliOptions, analyzerSettings)) {
        return 1;
    }

    const auto parserErrorAction = analyzerSettings.parserErrorAction.value_or(ParserErrorAction::Warn);
    auto& exportSettings = analyzerSettings.exportSettings;
    const auto outputPath = exportSettings.outputPath.value_or("");
    prepareExportSettings(exportSettings, cliOptions);

    if (!validateOutputPaths(outputPath, cliOptions)) {
        return 1;
    }

    // In batch mode, defer collector creation until after filtering so loading does not count entries twice.
    const auto statisticConfigs = analyzerSettings.statisticConfigs;
    if (!cliOptions.streamMode) {
        analyzerSettings.statisticConfigs.clear();
    }

    LogAnalyzer analyzer(analyzerSettings); // Construct with settings
    OutputTarget output(outputPath);

    const bool isTerminalOutput =
#if defined(_WIN32)
        _isatty(_fileno(stdout)) != 0;
#else
        isatty(fileno(stdout)) != 0;
#endif

    // Honor the NO_COLOR convention (no-color.org): a non-empty NO_COLOR suppresses
    // color in auto mode (an explicit --color always/never still wins).
    const char* noColorEnv = std::getenv("NO_COLOR");
    const bool noColor = (noColorEnv != nullptr && noColorEnv[0] != '\0');
    if (cliSettings.exportSettings.outputNoColor || !exportSettings.useAnsiColors) {
        exportSettings.useAnsiColors = CLIConfigHelpers::shouldUseColor(
            cliOptions.colorOption, isTerminalOutput, !outputPath.empty(), noColor);
    }

    CompositeFilter rootFilter(CompositeFilter::Logic::AND);
    std::vector<FilterExpression> expressions;
    if (!buildFilters(analyzerSettings, cliOptions, rootFilter, expressions)) {
        return 1;
    }
    const FilterExpression expression(FilterLogicalOperator::AND, std::move(expressions));

    bool hasLiveInput = false;
    if (!checkInputs(cliOptions, hasLiveInput)) {
        return 1;
    }

    auto inputPaths = cliOptions.filePaths;
    if (cliOptions.readFromStdin) {
        inputPaths.push_back(std::string(Utils::STDIN_FILE_PATH));
    }

    const RunContext run{analyzer, exportSettings, cliOptions, inputPaths, rootFilter, expression,
                         parserErrorAction, statisticConfigs, output};
    const auto matchCount = cliOptions.streamMode ? runStreamMode(run, hasLiveInput) : runBatchMode(run);
    if (!matchCount || !output.writeOk()) {
        return 1;
    }
    return CLIConfigHelpers::resolveExitCode(cliOptions.exitCodeMode, *matchCount);
}
