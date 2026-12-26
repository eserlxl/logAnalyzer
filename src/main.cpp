// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/log/writer.h"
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

    if (!cliOptions.configPath.empty()) {
        auto loadedSettings = LogAnalyzerSettings::fromFile(cliOptions.configPath);
        if (loadedSettings) {
            analyzerSettings = std::move(*loadedSettings);
        } else {
            for (const auto& err : loadedSettings.error()) {
                std::cerr << "Configuration error in " << cliOptions.configPath << ": " << err << '\n';
            }
            return 1;
        }
    }

    analyzerSettings.merge(cliSettings);

    {
        auto validationErrors = analyzerSettings.validate();
        if (!validationErrors.empty()) {
            for (const auto& e : validationErrors) {
                std::cerr << "Configuration error: " << e << '\n';
            }
            return 1;
        }
    }

    const bool statisticsEnabled = !analyzerSettings.statisticConfigs.empty();

    // Refuse conflicting output paths before opening or truncating any file.
    if (!cliOptions.outputPath.empty() && !cliOptions.statsOutputPath.empty() &&
        pathsReferToSameFile(cliOptions.outputPath, cliOptions.statsOutputPath)) {
        std::cerr << "Error: --output and --stats-output cannot refer to the same file: "
                  << cliOptions.outputPath << '\n';
        return 1;
    }
    for (const auto& inputPath : cliOptions.filePaths) {
        if (!cliOptions.outputPath.empty() && pathsReferToSameFile(inputPath, cliOptions.outputPath)) {
            std::cerr << "Error: --output cannot overwrite input file: " << cliOptions.outputPath << '\n';
            return 1;
        }
        if (!cliOptions.statsOutputPath.empty() && pathsReferToSameFile(inputPath, cliOptions.statsOutputPath)) {
            std::cerr << "Error: --stats-output cannot overwrite input file: " << cliOptions.statsOutputPath << '\n';
            return 1;
        }
    }
    if (cliOptions.readFromStdin) {
        if (stdinMatchesOutputFile(cliOptions.outputPath)) {
            std::cerr << "Error: --output cannot overwrite standard input file: " << cliOptions.outputPath << '\n';
            return 1;
        }
        if (stdinMatchesOutputFile(cliOptions.statsOutputPath)) {
            std::cerr << "Error: --stats-output cannot overwrite standard input file: "
                      << cliOptions.statsOutputPath << '\n';
            return 1;
        }
    }

    LogAnalyzer analyzer(analyzerSettings); // Construct with settings
    LogWriter logWriter(analyzer); // New: Create LogWriter instance

    const ParserErrorAction effectiveErrorAction =
        analyzerSettings.parserErrorAction.value_or(cliOptions.parserErrorAction);

    std::ofstream outFile;
    std::ostream *outputStream = &std::cout;
    bool outputOpened = cliOptions.outputPath.empty();
    auto ensureOutputOpen = [&]() -> bool {
        if (outputOpened) {
            return true;
        }
        outFile.open(cliOptions.outputPath);
        if (!outFile.is_open()) {
            std::cerr << "Error: Could not open output file: " << cliOptions.outputPath << '\n';
            return false;
        }
        outputStream = &outFile;
        outputOpened = true;
        return true;
    };

    // operator<< does not throw on a failed write (disk full, broken pipe); it only
    // sets failbit/badbit. Flush and check so a truncated/failed write is reported and
    // surfaced as a non-zero exit instead of a silent success.
    auto outputWriteOk = [&]() -> bool {
        outputStream->flush();
        if (outputStream->good()) {
            return true;
        }
        std::cerr << "Error: failed to write output"
                  << (cliOptions.outputPath.empty() ? "" : " to " + cliOptions.outputPath)
                  << '\n';
        return false;
    };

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
    const bool useColors = CLIConfigHelpers::shouldUseColor(
        cliOptions.colorOption, isTerminalOutput, !cliOptions.outputPath.empty(), noColor);

    auto rootFilter = std::make_shared<CompositeFilter>(CompositeFilter::Logic::AND);
    std::optional<filter::FilterExpression> parsedExpression;

    // Inclusion filters
    const CompositeFilter::Logic inclusionLogic =
        toCompositeLogic(cliOptions.filterLogic.value_or(filter::FilterLogicalOperator::AND));
    auto inclusionFilters = std::make_shared<CompositeFilter>(inclusionLogic);
    if (cliOptions.minLogLevel) inclusionFilters->add(std::make_shared<MinLevelFilter>(*cliOptions.minLogLevel));
    if (cliOptions.maxLogLevel) inclusionFilters->add(std::make_shared<MaxLevelFilter>(*cliOptions.maxLogLevel));
    if (!cliOptions.filterLevels.empty()) {
        auto levelSet = std::make_shared<CompositeFilter>(CompositeFilter::Logic::OR);
        for (auto l : cliOptions.filterLevels) levelSet->add(std::make_shared<LevelFilter>(l));
        inclusionFilters->add(levelSet);
    }
    if (!cliOptions.filterKeywords.empty()) {
        auto keywordSet = std::make_shared<CompositeFilter>(inclusionLogic);
        for (const auto& keyword : cliOptions.filterKeywords) keywordSet->add(std::make_shared<KeywordFilter>(keyword, cliOptions.keywordCaseSensitive));
        inclusionFilters->add(keywordSet);
    }
    if (!cliOptions.regexPatterns.empty()) {
        auto regexSet = std::make_shared<CompositeFilter>(inclusionLogic);
        for (const auto& regex : cliOptions.regexPatterns) {
            auto regexFilterResult = RegexFilter::create(regex);
            if (!regexFilterResult) {
                std::cerr << "Error: Invalid regex pattern for inclusion filter: " << regexFilterResult.error().toString() << '\n';
                return 1;
            }
            regexSet->add(*regexFilterResult);
        }
        inclusionFilters->add(regexSet);
    }
    rootFilter->add(inclusionFilters);

    // Exclusion filters (always ANDed)
    if (!cliOptions.excludeKeywords.empty()) {
        auto exclusionSet = std::make_shared<CompositeFilter>(CompositeFilter::Logic::OR);
        for (const auto& keyword : cliOptions.excludeKeywords) exclusionSet->add(std::make_shared<KeywordFilter>(keyword, cliOptions.keywordCaseSensitive));
        rootFilter->add(std::make_shared<ExclusionFilter>(exclusionSet));
    }
    if (!cliOptions.excludeRegexPatterns.empty()) {
        auto exclusionSet = std::make_shared<CompositeFilter>(CompositeFilter::Logic::OR);
        for (const auto& regex : cliOptions.excludeRegexPatterns) {
            auto regexFilterResult = RegexFilter::create(regex);
            if (!regexFilterResult) {
                std::cerr << "Error: Invalid regex pattern for exclusion filter: " << regexFilterResult.error().toString() << '\n';
                return 1;
            }
            exclusionSet->add(*regexFilterResult);
        }
        rootFilter->add(std::make_shared<ExclusionFilter>(exclusionSet));
    }

    if (cliOptions.startTime || cliOptions.endTime) {
        rootFilter->add(std::make_shared<TimeRangeFilter>(
            cliOptions.startTime.value_or(std::chrono::system_clock::time_point::min()),
            cliOptions.endTime.value_or(std::chrono::system_clock::time_point::max())
        ));
    }

    if (!cliOptions.complexFilterExpression.empty()) {
        auto expressionResult = filter::parseQuery(cliOptions.complexFilterExpression);
        if (!expressionResult) {
            std::cerr << "Error: Invalid --expression filter: " << expressionResult.error().toString() << '\n';
            return 1;
        }
        parsedExpression = std::move(*expressionResult);
    }

    auto expressionMatches = [&](const LogEntry& entry) {
        if (!parsedExpression) {
            return true;
        }
        auto evalResult = parsedExpression->evaluate(entry);
        if (!evalResult) {
            std::cerr << "Warning: Failed to evaluate --expression for entry: " << evalResult.error().toString() << '\n';
            return false;
        }
        return *evalResult;
    };

    // Verify all named inputs before opening any output file.
    for (const auto& inputPath : cliOptions.filePaths) {
        std::error_code ec;
        const auto status = std::filesystem::status(inputPath, ec);
        if (ec) {
            std::cerr << "Error: Cannot access input file: " << inputPath << " (" << ec.message() << ")\n";
            return 1;
        }
        if (std::filesystem::is_directory(status)) {
            std::cerr << "Error: Input path is a directory: " << inputPath << '\n';
            return 1;
        }
        // Only regular files are tried: a named pipe loses its writer when it is opened and closed.
        if (std::filesystem::is_regular_file(status) && !std::ifstream(inputPath).is_open()) {
            std::cerr << "Error: Could not open input file: " << inputPath << '\n';
            return 1;
        }
    }

    auto inputPaths = cliOptions.filePaths;
    if (cliOptions.readFromStdin) {
        inputPaths.push_back(std::string(Utils::STDIN_FILE_PATH));
    }

    // Number of entries that matched and were output; drives --exit-code.
    std::size_t matchCount = 0;

    if (cliOptions.streamMode) {
        if (cliOptions.outputFormat != "text" && cliOptions.outputFormat != "csv" && cliOptions.outputFormat != "ndjson") {
            std::cerr << "Error: Streaming mode only supports 'text', 'csv', or 'ndjson' output format." << '\n';
            return 1;
        }

        const bool nonDefaultSortBy = cliOptions.sortBy.has_value() && *cliOptions.sortBy != filter::SortBy::TIMESTAMP;
        const bool nonDefaultSortOrder = cliOptions.sortOrder.has_value() && *cliOptions.sortOrder != filter::SortOrder::ASCENDING;
        if (nonDefaultSortBy || nonDefaultSortOrder) {
            std::cerr << "Warning: --sort-by/--order are ignored in --stream mode (sorting requires buffering all entries).\n";
        }

        if (cliOptions.dedupKeepLast && !cliOptions.dedupField.empty()) {
            std::cerr << "Warning: --dedup-keep-last is ignored in --stream mode (keeping first; last requires buffering all entries).\n";
        }

        // Prepare CSV fields if needed
        std::vector<ExportFieldMapping> csvFieldsToExport;
        if (cliOptions.outputFormat == "csv") {
             if (!analyzerSettings.exportSettings.csvFields.empty()) {
                for (const auto& fieldPair : analyzerSettings.exportSettings.csvFields) {
                    ExportFieldMapping mapping;
                    LogEntryField fieldEnum = Utils::stringToLogEntryField(fieldPair.first);
                    if (fieldEnum != LogEntryField::UNKNOWN) {
                        mapping.field = fieldEnum;
                    } else {
                        mapping.field = fieldPair.first; // It's a custom field
                    }
                    
                    if (fieldPair.first != fieldPair.second) {
                        mapping.customHeader = fieldPair.second;
                    }
                    csvFieldsToExport.push_back(mapping);
                }
            } else {
                // Default CSV fields
                csvFieldsToExport.emplace_back(LogEntryField::TIMESTAMP, "Timestamp");
                csvFieldsToExport.emplace_back(LogEntryField::LEVEL, "Level");
                csvFieldsToExport.emplace_back(LogEntryField::MESSAGE, "Message");
                csvFieldsToExport.emplace_back(LogEntryField::SOURCE_FILE, "File");
            }
            
            // Print Header
            if (!ensureOutputOpen()) {
                return 1;
            }
            for (size_t i = 0; i < csvFieldsToExport.size(); ++i) {
                std::string header = csvFieldsToExport[i].customHeader;
                if (header.empty()) {
                    std::visit([&header](auto&& arg) {
                        using T = std::decay_t<decltype(arg)>;
                        if constexpr (std::is_same_v<T, LogEntryField>) {
                            header = Utils::logEntryFieldToString(arg);
                        } else if constexpr (std::is_same_v<T, std::string>) {
                            header = arg;
                        }
                    }, csvFieldsToExport[i].field);
                }
                
                // Escape header
                 *outputStream << Exporter::formatCsvField(header, cliOptions.csvSeparator);
                 
                 if (i < csvFieldsToExport.size() - 1) *outputStream << cliOptions.csvSeparator;
            }
            *outputStream << '\n';
        }

        size_t streamMatchCount = 0;
        size_t streamSkipCount = 0;
        size_t streamDedupIdx = 0;
        bool outputOpenFailed = false;
        std::unordered_set<std::string> streamDedupSeen;
        auto streamEntryCallback = [&](const LogEntry &entry) -> bool {
            if (rootFilter->matches(entry) && expressionMatches(entry)) {
                if (!cliOptions.dedupField.empty()) {
                    std::string key = Utils::getDedupKey(entry, cliOptions.dedupField, streamDedupIdx);
                    if (!streamDedupSeen.insert(key).second) return true;
                }
                if (cliOptions.offset && streamSkipCount < *cliOptions.offset) {
                    ++streamSkipCount;
                    return true;
                }
                if (cliOptions.limit && streamMatchCount >= *cliOptions.limit) {
                    return false;
                }
                ++streamMatchCount;
                if (statisticsEnabled) {
                    analyzer.processEntryForStatistics(entry);
                    if (cliOptions.statsInterval && streamMatchCount % *cliOptions.statsInterval == 0) {
                        auto reports = analyzer.getAllStatisticReports();
                        for (const auto& reportPair : reports) {
                            std::cerr << reportPair.second.dump(cliOptions.prettyPrint ? 4 : -1) << '\n';
                        }
                    }
                }
                if (!cliOptions.countOnly) {
                    if (!ensureOutputOpen()) {
                        outputOpenFailed = true;
                        return false;
                    }
                    if (cliOptions.outputFormat == "text") {
                        FormattingOptions fmtOptions;
                        fmtOptions.useColor = useColors;
                        fmtOptions.dateTimeFormat = "%Y-%m-%d %H:%M:%S";
                        *outputStream << logWriter.formatEntry(entry, fmtOptions) << '\n';
                    } else if (cliOptions.outputFormat == "ndjson") {
                        using json = nlohmann::json;
                        json entryJson;
                        entryJson["ID"] = entry.id ? json(*entry.id) : json(nullptr);
                        entryJson["TIMESTAMP"] = entry.timestamp ? json(Utils::formatTimestamp(*entry.timestamp)) : json(nullptr);
                        entryJson["LEVEL"] = Utils::logLevelToString(entry.level);
                        entryJson["MESSAGE"] = entry.message;
                        entryJson["SOURCE_FILE"] = entry.sourceFile;
                        entryJson["LINE_NUMBER"] = entry.sourceLineNumber ? json(*entry.sourceLineNumber) : json(nullptr);
                        entryJson["THREAD_ID"] = entry.threadId ? json(*entry.threadId) : json(nullptr);
                        entryJson["MODULE"] = entry.module ? json(*entry.module) : json(nullptr);
                        entryJson["HOST"] = entry.host ? json(*entry.host) : json(nullptr);
                        for (const auto& [k, v] : entry.customFields) entryJson[k] = v;
                        *outputStream << entryJson.dump() << '\n';
                    } else { // CSV
                        for (size_t i = 0; i < csvFieldsToExport.size(); ++i) {
                            const auto& fieldMapping = csvFieldsToExport[i];
                            std::string value;

                            std::visit([&](auto&& arg) {
                                using T = std::decay_t<decltype(arg)>;
                                if constexpr (std::is_same_v<T, LogEntryField>) {
                                    switch (arg) {
                                        case LogEntryField::ID: if (entry.id) value = std::to_string(*entry.id); break;
                                        case LogEntryField::TIMESTAMP: if (entry.timestamp) value = Utils::formatTimestamp(*entry.timestamp); break;
                                        case LogEntryField::LEVEL: value = Utils::logLevelToString(entry.level); break;
                                        case LogEntryField::MESSAGE: value = entry.message; break;
                                        case LogEntryField::SOURCE_FILE: value = entry.sourceFile; break;
                                        case LogEntryField::LINE_NUMBER: if (entry.sourceLineNumber) value = std::to_string(*entry.sourceLineNumber); break;
                                        case LogEntryField::THREAD_ID: if (entry.threadId) value = *entry.threadId; break;
                                        case LogEntryField::MODULE: if (entry.module) value = *entry.module; break;
                                        case LogEntryField::HOST: if (entry.host) value = *entry.host; break;
                                        default: break;
                                    }
                                } else if constexpr (std::is_same_v<T, std::string>) {
                                    if (entry.customFields.count(arg)) {
                                        value = entry.customFields.at(arg);
                                    }
                                }
                            }, fieldMapping.field);

                            *outputStream << Exporter::formatCsvField(value, cliOptions.csvSeparator);
                            if (i < csvFieldsToExport.size() - 1) *outputStream << cliOptions.csvSeparator;
                        }
                        *outputStream << '\n';
                    }
                    if (cliOptions.readFromStdin) {
                        outputStream->flush();
                    }
                }
            }
            return true;
        };

        if (auto res = analyzer.analyzeStream(inputPaths, streamEntryCallback, effectiveErrorAction); !res) {
            std::cerr << "Error: " << res.error().message << '\n';
            return 1;
        }
        if (outputOpenFailed) {
            return 1;
        }
        matchCount = streamMatchCount;

        if (cliOptions.countOnly) {
            if (!ensureOutputOpen()) {
                return 1;
            }
            *outputStream << streamMatchCount << '\n';
        } else if (!ensureOutputOpen()) {
            return 1;
        }

        if (statisticsEnabled) {
            auto reports = analyzer.getAllStatisticReports();
            if (!cliOptions.statsOutputPath.empty()) {
                std::ofstream statsFile(cliOptions.statsOutputPath);
                if (!statsFile.is_open()) {
                    std::cerr << "Error: Could not open stats output file: " << cliOptions.statsOutputPath << '\n';
                    return 1;
                }
                for (const auto& reportPair : reports) {
                    statsFile << reportPair.second.dump(cliOptions.prettyPrint ? 4 : -1) << '\n';
                }
                statsFile.flush();
                if (!statsFile.good()) {
                    std::cerr << "Error: failed to write stats output to " << cliOptions.statsOutputPath << '\n';
                    return 1;
                }
            } else {
                std::cerr << "\n--- Statistics ---\n";
                for (const auto& reportPair : reports) {
                    std::cerr << reportPair.second.dump(cliOptions.prettyPrint ? 4 : -1) << '\n';
                }
            }
        }

    } else {
        for (const auto& path : inputPaths) {
            auto res = analyzer.append(path, effectiveErrorAction);
            if (!res) {
                 std::cerr << "Error analyzing file " << path << ": " << res.error().toString() << '\n';
                 return 1;
            }
            if (effectiveErrorAction == ParserErrorAction::Throw && !res->parseErrors.empty()) {
                const auto& firstErr = res->parseErrors.front();
                const std::string displayPath = (path == Utils::STDIN_FILE_PATH ? "stdin" : path);
                std::cerr << "Error: " << displayPath << " line " << firstErr.lineNumber
                          << ": " << firstErr.message << '\n';
                return 1;
            }
        }
        std::vector<LogEntry> filteredEntries;
        const auto entriesSnapshot = analyzer.getEntriesSnapshot();
        for (const auto& entry : entriesSnapshot) {
            if (rootFilter->matches(entry) && expressionMatches(entry)) {
                filteredEntries.push_back(entry);
            }
        }

        // Sorting: treat unspecified options as defaults.
        const SortBy sortBy = cliOptions.sortBy.value_or(SortBy::TIMESTAMP);
        const SortOrder sortOrder = cliOptions.sortOrder.value_or(SortOrder::ASCENDING);
        if (sortBy != SortBy::TIMESTAMP || sortOrder != SortOrder::ASCENDING) {
            std::sort(filteredEntries.begin(), filteredEntries.end(), [&](const LogEntry& a, const LogEntry& b) {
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

        if (statisticsEnabled) {
            // Collectors are configured via parsed settings; reset them and
            // run statistics only on the final filtered entry set.
            // NOTE: This block runs before --count so that --count + --stats
            // both produce output (the early return below would otherwise skip stats).
            analyzer.resetStatisticCollectors();
            for (const auto& entry : filteredEntries) {
                analyzer.processEntryForStatistics(entry);
            }

            auto reports = analyzer.getAllStatisticReports();
            if (!cliOptions.statsOutputPath.empty()) {
                std::ofstream statsFile(cliOptions.statsOutputPath);
                if (!statsFile.is_open()) {
                    std::cerr << "Error: Could not open stats output file: " << cliOptions.statsOutputPath << '\n';
                    return 1;
                }
                for (const auto& reportPair : reports) {
                    statsFile << reportPair.second.dump(cliOptions.prettyPrint ? 4 : -1) << '\n';
                }
                statsFile.flush();
                if (!statsFile.good()) {
                    std::cerr << "Error: failed to write stats output to " << cliOptions.statsOutputPath << '\n';
                    return 1;
                }
            } else {
                std::cerr << "\n--- Statistics ---\n";
                for (const auto& reportPair : reports) {
                    std::cerr << reportPair.second.dump(cliOptions.prettyPrint ? 4 : -1) << '\n';
                }
            }
        }

        matchCount = filteredEntries.size();

        // Apply --count: print count and exit (after stats so --count + --stats both work)
        if (cliOptions.countOnly) {
            if (!ensureOutputOpen()) {
                return 1;
            }
            *outputStream << filteredEntries.size() << '\n';
            if (!outputWriteOk()) {
                return 1;
            }
            return CLIConfigHelpers::resolveExitCode(cliOptions.exitCodeMode, matchCount);
        }

        ExportSettings exportSettings;
        exportSettings.useAnsiColors = useColors;
        exportSettings.separator = cliOptions.csvSeparator;
        if (cliOptions.prettyPrint) {
            exportSettings.jsonIndent = 4;
        }

        auto convertCliFieldsToExportMappings = [&](const std::vector<std::pair<std::string, std::string>>& cliFields) {
            std::vector<ExportFieldMapping> mappings;
            for (const auto& fieldPair : cliFields) {
                ExportFieldMapping mapping;
                LogEntryField fieldEnum = Utils::stringToLogEntryField(fieldPair.first);
                if (fieldEnum != LogEntryField::UNKNOWN) {
                    mapping.field = fieldEnum;
                } else {
                    mapping.field = fieldPair.first;
                }

                if (fieldPair.first != fieldPair.second) {
                    mapping.customHeader = fieldPair.second;
                }
                mappings.push_back(mapping);
            }
            return mappings;
        };

        if (cliOptions.outputFormat == "text") {
            exportSettings.format = ExportFormat::PLAINTEXT;
            exportSettings.textFormatString = cliOptions.textOutputFormat;
            exportSettings.useAnsiColors = useColors;
        } else if (cliOptions.outputFormat == "csv") {
            exportSettings.format = ExportFormat::CSV;
            exportSettings.fieldsToExport = convertCliFieldsToExportMappings(analyzerSettings.exportSettings.csvFields);
            exportSettings.includeHeader = true; // Always include header for CSV
        } else if (cliOptions.outputFormat == "json") {
            exportSettings.format = ExportFormat::JSON;
            exportSettings.fieldsToExport = convertCliFieldsToExportMappings(analyzerSettings.exportSettings.jsonFields);
        } else if (cliOptions.outputFormat == "ndjson") {
            exportSettings.format = ExportFormat::NDJSON;
        } else if (cliOptions.outputFormat == "xml") {
            exportSettings.format = ExportFormat::XML;
        } else {
             std::cerr << "Error: Unknown output format: " << cliOptions.outputFormat << '\n';
             return 1;
        }

        if (!ensureOutputOpen()) {
            return 1;
        }

        // Use the Exporter class for all non-text outputs
        Exporter exporter;
        try {
            exporter.exportLogEntries(*outputStream, filteredEntries, exportSettings);
        } catch (const ExportException& e) {
            std::cerr << "Error exporting log entries: " << e.what() << '\n';
            return 1;
        }
}

    if (!outputWriteOk()) {
        return 1;
    }
    return CLIConfigHelpers::resolveExitCode(cliOptions.exitCodeMode, matchCount);
}
